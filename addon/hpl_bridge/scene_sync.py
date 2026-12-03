"""Blender scene -> host: meshes as HPBM payloads (from memory), materials -> HPL .mat + textures in the scene
folder, lamps -> HPL lights, Sun -> the host's sun, World colour -> background and ambient.

Called from the main thread (viewport) and the render thread (F12) - both with a depsgraph.
"""
import hashlib
import math
import os
import shutil
import threading
import time
import zlib

import mathutils
import numpy as np

from . import coords, hpl_formats as hf

# image files the engines load as they are; anything else is written out as TGA.
# HPL2 reads through DevIL (DDS too), HPL1 through SDL_image, which has no DDS
DIRECT_IMAGE_EXT = {
    "hpl2": {".png", ".jpg", ".jpeg", ".tga", ".dds", ".bmp"},
    "hpl1": {".png", ".jpg", ".jpeg", ".tga", ".bmp"},
}


def soft_intensity(k, knee=0.8, limit=1.2):
    """Light intensity for the LDR renderers of HPL: linear up to the knee, then eased towards the limit
    (Reinhard-like) instead of clipping - scenes lit for Filmic/AgX (Sun Strength 10 and more) come out bright but
    not burnt white."""
    if k <= knee:
        return k
    return knee + (limit - knee) * (1.0 - math.exp(-(k - knee) / (limit - knee)))


def srgb(c):
    c = max(0.0, float(c))
    return c * 12.92 if c <= 0.0031308 else 1.055 * (c ** (1.0 / 2.4)) - 0.055


def _srgb8(c):
    return int(round(min(1.0, srgb(c)) * 255))


def _oid(name):
    return zlib.crc32(name.encode("utf-8")) & 0x7FFFFFFF


def _linked_image(socket):
    """Image of an Image Texture node feeding the socket directly or through a Normal Map node."""
    if socket is None or not socket.is_linked:
        return None
    node = socket.links[0].from_node
    if node.type == "NORMAL_MAP":
        return _linked_image(node.inputs.get("Color"))
    if node.type == "TEX_IMAGE" and node.image is not None and node.image.size[0] > 0:
        return node.image
    return None


class SceneSync:
    def __init__(self, data_dir, family="hpl2"):
        self.data_dir = data_dir        # the host's resource folder for scene files (.mat, textures)
        self.family = family            # "hpl1" | "hpl2": material types differ
        self.sun = None                 # sent sun (None - off)
        self.env = None                 # sent background/ambient
        self.n_obj = -1                 # visible non-lights after a full pass (engine.sync_scene)
        self.light_inst = set()         # lights from collection instances: only a full pass sees them
        self._sun_frame = None
        self.lock = threading.Lock()    # F12 (render thread) and the viewport (main thread) do not sync together
        self.image_names = {}           # (name, path, size) -> texture file: no repeated conversion
        self.cutout = {}                # (name, path, size) -> the image's alpha really cuts holes
        self.materials = {}             # material pointer + image state -> .mat name
        self.t_tex = 0.0
        self.objects = {}               # oid -> (geom_hash, xform)
        self.lights = {}                # lid -> params
        self.new_files = False          # wrote .mat/texture files: the host must rescan the folder

    # --- textures -----------------------------------------------------------------------------

    def _image(self, img):
        key = (img.name, img.filepath_raw, tuple(img.size), getattr(img, "is_dirty", False))
        if not img.is_dirty and key in self.image_names:
            return self.image_names[key]
        name = self._image_file(img)
        self.image_names[key] = name
        return name

    def _image_file(self, img):
        """An image file in the scene folder, named by content: the original file if the engine reads its format,
        otherwise TGA from the pixels (packed, generated, EXR...)."""
        import bpy
        src = bpy.path.abspath(img.filepath_raw) if img.filepath_raw else ""
        ext = os.path.splitext(src)[1].lower()
        if src and not img.packed_file and not img.is_dirty and ext in DIRECT_IMAGE_EXT.get(self.family, DIRECT_IMAGE_EXT["hpl2"]) and os.path.isfile(src):
            st = os.stat(src)
            h = hashlib.sha1(("%s|%d|%d" % (os.path.abspath(src), st.st_size, int(st.st_mtime))).encode()).hexdigest()[:16]
            name = "hpb_t_%s%s" % (h, ext)
            dst = os.path.join(self.data_dir, name)
            if not os.path.isfile(dst):
                os.makedirs(self.data_dir, exist_ok=True)
                shutil.copyfile(src, dst + ".tmp")
                os.replace(dst + ".tmp", dst)
                self.new_files = True
            return name
        w, h = img.size
        px = np.empty(w * h * 4, np.float32)
        img.pixels.foreach_get(px)
        rgba = (np.clip(px, 0, 1) * 255 + 0.5).astype(np.uint8).tobytes()    # Blender rows are bottom-up, as TGA
        name = "hpb_t_" + hashlib.sha1(rgba).hexdigest()[:16] + ".tga"
        path = os.path.join(self.data_dir, name)
        if not os.path.isfile(path):
            hf.write_tga(path, w, h, rgba)
            self.new_files = True
        return name

    def _has_cutout(self, img):
        """True if the image's alpha has transparent texels (below 0.5) - not just an opaque alpha channel."""
        key = (img.name, img.filepath_raw, tuple(img.size))
        if key in self.cutout:
            return self.cutout[key]
        cut = False
        if img.channels >= 4 and getattr(img, "alpha_mode", "STRAIGHT") != "NONE" and img.size[0] > 0:
            w, h = img.size
            px = np.empty(w * h * 4, np.float32)
            img.pixels.foreach_get(px)
            cut = bool((px[3::4] < 0.5).any())
        self.cutout[key] = cut
        return cut

    def _solid(self, rgb):
        c = tuple(_srgb8(x) for x in rgb)
        name = "hpb_c_%02x%02x%02x.tga" % c
        path = os.path.join(self.data_dir, name)
        if not os.path.isfile(path):
            hf.write_tga(path, 4, 4, hf.solid_rgba(c))
            self.new_files = True
        return name

    # --- materials ----------------------------------------------------------------------------

    def material_for(self, mat):
        """.mat file name for a Blender material: the game's own (custom property hpl_material) or written here."""
        if mat is None:
            return self._write_mat(diffuse=self._solid((0.8, 0.8, 0.8)))
        own = mat.get("hpl_material")
        if own:
            return str(own)
        diffuse = nmap = None
        color = mat.diffuse_color[:3]
        bsdf = None
        if mat.use_nodes and mat.node_tree:
            for n in mat.node_tree.nodes:
                if n.type == "BSDF_PRINCIPLED":
                    bsdf = n
                    break
        if bsdf is not None:
            img = _linked_image(bsdf.inputs.get("Base Color"))
            if img is not None:
                diffuse = self._image(img)
            else:
                color = bsdf.inputs["Base Color"].default_value[:3]
            nimg = _linked_image(bsdf.inputs.get("Normal"))
            if nimg is not None:
                nmap = self._image(nimg)
        elif mat.use_nodes and mat.node_tree:
            for n in mat.node_tree.nodes:
                if n.type == "TEX_IMAGE" and n.image is not None and n.image.size[0] > 0:
                    diffuse = self._image(n.image)
                    break
        if diffuse is None:
            diffuse = self._solid(color)
        blend = getattr(mat, "surface_render_method", "DITHERED")
        legacy = getattr(mat, "blend_method", "OPAQUE")
        translucent = blend == "BLENDED" or legacy == "BLEND"
        # alpha test only where the alpha really has holes: scenes like Bistro link the texture alpha into every
        # material, and an alpha material neither casts stencil shadows in HPL1 nor is cheap to render
        aimg = _linked_image(bsdf.inputs.get("Alpha")) if bsdf is not None else None
        alpha_test = (legacy in ("CLIP", "HASHED") and (aimg is None or self._has_cutout(aimg))) or \
                     (blend == "DITHERED" and aimg is not None and self._has_cutout(aimg))
        return self._write_mat(diffuse=diffuse, nmap=nmap, translucent=translucent, alpha_test=alpha_test)

    def _write_mat(self, **kw):
        name, new = hf.write_material(self.data_dir, hf.material_xml(self.family, **kw))
        if new:
            self.new_files = True
        return name

    # --- meshes -------------------------------------------------------------------------------

    def mesh_subs(self, ob):
        """Submeshes of the evaluated object, one per material, in the object's own coordinates."""
        me = ob.to_mesh()
        try:
            me.calc_loop_triangles()
            nt = len(me.loop_triangles)
            if nt == 0:
                return []
            nl = len(me.loops)
            vco = np.empty(len(me.vertices) * 3, np.float32)
            me.vertices.foreach_get("co", vco)
            lv = np.empty(nl, np.int32)
            me.loops.foreach_get("vertex_index", lv)
            pos = vco.reshape(-1, 3)[lv]
            nrm = np.empty(nl * 3, np.float32)
            me.corner_normals.foreach_get("vector", nrm)
            nrm = nrm.reshape(-1, 3)
            uv = np.zeros((nl, 2), np.float32)
            if me.uv_layers.active:
                t = np.empty(nl * 2, np.float32)
                me.uv_layers.active.data.foreach_get("uv", t)
                uv = t.reshape(-1, 2).copy()
            uv[:, 1] = 1.0 - uv[:, 1]                           # HPL: v from the top (images are loaded top-down)
            tl = np.empty(nt * 3, np.int32)
            me.loop_triangles.foreach_get("loops", tl)
            tl = tl.reshape(-1, 3)[:, [0, 2, 1]]                # HPL front faces are clockwise (glFrontFace(GL_CW))
            tm = np.empty(nt, np.int32)
            me.loop_triangles.foreach_get("material_index", tm)
            subs = []
            slots = ob.material_slots
            for mi in np.unique(tm):
                loops = tl[tm == mi].reshape(-1)
                used, inv = np.unique(loops, return_inverse=True)   # only the corners of this material
                mat = slots[mi].material if mi < len(slots) else None
                t0 = time.perf_counter()
                mname = self.material_for(mat)
                self.t_tex += time.perf_counter() - t0
                flags = 1 if (mat is not None and mat.get("hpl_double_sided", 0)) else 0
                subs.append((mname, flags, pos[used], nrm[used], uv[used], inv.astype(np.uint32)))
            return subs
        finally:
            ob.to_mesh_clear()

    # --- synchronisation ----------------------------------------------------------------------

    def sync(self, cli, depsgraph, dirty=None):
        with self.lock:
            return self._sync(cli, depsgraph, dirty)

    def _sync(self, cli, depsgraph, dirty=None):
        """Send what changed. Returns the number of objects sent.

        dirty: None - recheck the geometry of every object (F12, first pass); otherwise the names of objects whose
        geometry or material Blender reported changed. Other known objects get only their matrix if it moved.
        Payloads are built first, then object.put go out as a batch without waiting for each reply."""
        from .engine import log
        t_all = time.perf_counter()
        self.t_tex = 0.0
        t_mesh = 0.0
        seen, seen_l = set(), set()
        self._sun_frame = None
        puts, by_mesh = [], {}
        tris = 0
        for inst in depsgraph.object_instances:
            ob = inst.object
            if inst.is_instance:
                key = "%s/%s/%d" % (inst.parent.name if inst.parent else "", ob.name, inst.random_id)
            else:
                key = ob.name
            if ob.type == "LIGHT":
                lid = _oid(key)
                seen_l.add(lid)
                if inst.is_instance:
                    self.light_inst.add(lid)
                self._sync_light(cli, lid, ob, inst.matrix_world)
                continue
            if ob.type not in ("MESH", "CURVE", "SURFACE", "META", "FONT"):
                continue
            oid = _oid(key)
            seen.add(oid)
            xform = coords.matrix(inst.matrix_world)
            old = self.objects.get(oid)
            if dirty is not None and old is not None and ob.name not in dirty:
                if old[1] != xform:
                    cli.send("object.xform", oid=oid, xform=xform)
                    self.objects[oid] = (old[0], xform)
                continue
            mkey = ob.data.as_pointer() if ob.type == "MESH" and not ob.modifiers else None
            if mkey is not None and mkey in by_mesh:
                payload, h = by_mesh[mkey]
            else:
                t0 = time.perf_counter()
                subs = self.mesh_subs(ob)
                payload = hf.mesh_payload(subs) if subs else None
                t_mesh += time.perf_counter() - t0
                h = hashlib.sha1(payload).digest() if payload else None
                tris += sum(len(s[5]) for s in subs) // 3
                if mkey is not None:
                    by_mesh[mkey] = (payload, h)
            if payload is None:
                continue
            cast = 1 if getattr(ob, "visible_shadow", True) else 0     # Object > Visibility > Ray Visibility > Shadow
            hc = h + bytes([cast])
            if old is None or old[0] != hc:
                puts.append((oid, payload, xform, cast))
                self.objects[oid] = (hc, xform)
            elif old[1] != xform:
                cli.send("object.xform", oid=oid, xform=xform)
                self.objects[oid] = (hc, xform)
        t_send = time.perf_counter()
        reqs = []
        for n, (oid, payload, xform, cast) in enumerate(puts):
            reqs.append(("object.put", payload, {"oid": oid, "xform": xform, "cast": cast,
                                                 "rescan": 1 if (n == 0 and self.new_files) else 0}))
        if self.new_files and not reqs:
            cli.request("rescan")
        self.new_files = False
        if reqs:
            errors = cli.pipeline(reqs, timeout=600.0)
            for e in errors[:5]:
                log("object.put: %s" % e)
        for oid in [o for o in self.objects if o not in seen]:
            cli.send("object.remove", oid=oid)
            del self.objects[oid]
        for lid in [l for l in self.lights if l not in seen_l]:
            cli.send("light.remove", lid=lid)
            del self.lights[lid]
        self.light_inst &= seen_l
        self._send_sun(cli)
        self._send_env(cli, depsgraph.scene)
        t_end = time.perf_counter()
        if puts or t_end - t_all > 1.0:
            log("sync: objects %d (sent %d, unique meshes %d, triangles %d, %.1f MB); meshes %.1f s "
                "(textures %.1f s), host %.1f s, total %.1f s" % (
                    len(seen), len(puts), len(by_mesh), tris, sum(len(p[1]) for p in puts) / 1048576.0,
                    t_mesh - self.t_tex, self.t_tex, t_end - t_send, t_end - t_all))
        return len(puts)

    def sync_lights(self, cli, depsgraph):
        """Fast pass when only lamps changed: no walk over thousands of mesh instances."""
        with self.lock:
            self._sun_frame = None
            seen = set()
            for ob in depsgraph.objects:
                if ob.type != "LIGHT":
                    continue
                lid = _oid(ob.name)
                seen.add(lid)
                self._sync_light(cli, lid, ob, ob.matrix_world)
            for lid in [l for l in self.lights if l not in seen and l not in self.light_inst]:
                cli.send("light.remove", lid=lid)
                del self.lights[lid]
            self._send_sun(cli)
            self._send_env(cli, depsgraph.scene)

    def _send_sun(self, cli):
        if self._sun_frame != self.sun:
            if self._sun_frame is None:
                cli.send("sun", off=1)
            else:
                cli.send("sun", **self._sun_frame)
            self.sun = self._sun_frame

    def _send_env(self, cli, scene):
        env = scene_env(scene)
        if env != self.env:
            cli.send("env", **env)
            self.env = env

    def _sync_light(self, cli, lid, ob, mw):
        L = ob.data
        col = [srgb(c) for c in L.color]          # HPL lights work in display (gamma) space
        if L.type == "SUN":
            if self._sun_frame is None:                              # the first visible sun of the scene
                k = soft_intensity(float(L.energy) / 3.0)             # Strength 3 -> ~0.96, 10 -> ~1.2
                self._sun_frame = {
                    "dir": coords.vec((mw.to_3x3() @ mathutils.Vector((0, 0, -1))).normalized()),
                    "color": [c * k for c in col],
                    "shadow": 1 if L.use_shadow else 0,
                }
            return
        energy = float(L.energy)
        spec = min(max(float(getattr(L, "specular_factor", 1.0)), 0.0), 1.0)
        if L.type == "AREA":
            # an area lamp becomes a box light (the ambient light of HPL levels): its size is the lamp's size and
            # the cutoff distance; colour - Power / 100 W
            k = soft_intensity(energy / 100.0)
            depth = float(L.cutoff_distance) if getattr(L, "use_custom_distance", False) else 2.0
            sx = float(L.size)
            sy = float(L.size_y) if L.shape in ("RECTANGLE", "ELLIPSE") else sx
            p = {"type": "box", "xform": coords.matrix(mw @ mathutils.Matrix.Translation((0, 0, -depth / 2))),
                 "color": [c * k for c in col] + [0.0], "size": [sx, sy, depth], "blend_add": 1, "shadow": 0}
        elif L.type in ("POINT", "SPOT"):
            k = soft_intensity(energy / 1000.0, limit=1.5)
            rng = float(L.cutoff_distance) if getattr(L, "use_custom_distance", False) else \
                4.0 * math.sqrt(max(energy, 1.0) / 100.0)
            p = {"type": "spot" if L.type == "SPOT" else "point", "xform": coords.matrix(mw),
                 "color": [c * k for c in col] + [spec], "radius": rng, "shadow": 1 if L.use_shadow else 0}
            if L.type == "SPOT":
                p["fov"] = float(L.spot_size)
                p["aspect"] = 1.0
                p["near"] = max(0.05, float(getattr(L, "shadow_soft_size", 0.1)))
            gobo = L.get("hpl_gobo")
            if gobo:
                p["gobo"] = str(gobo)
        else:
            return
        if self.lights.get(lid) != p:
            cli.send("light.put", lid=lid, **p)                     # without waiting: dragging a lamp does not wait
            self.lights[lid] = p


def scene_env(scene):
    """Background and ambient from the World colour, renderer switches from the scene settings."""
    s = scene.hpb
    bg = (0.0, 0.0, 0.0)
    w = scene.world
    if w is not None:
        bg = tuple(w.color[:3])
        if w.use_nodes and w.node_tree:
            for n in w.node_tree.nodes:
                if n.type == "BACKGROUND":
                    if n.inputs["Color"].is_linked:
                        # an HDRI / sky texture: the socket's own value (0.8 grey by default) is not what is seen,
                        # take the World's viewport colour (World > Viewport Display) instead
                        break
                    c = n.inputs["Color"].default_value
                    st = n.inputs["Strength"].default_value
                    bg = (c[0] * st, c[1] * st, c[2] * st)
                    break
    amb = [srgb(c) * s.ambient for c in bg] if s.ambient_from_world else [srgb(c) for c in s.ambient_color]
    env = {"background": [srgb(c) for c in bg] if s.background_from_world else [0.0, 0.0, 0.0],
           "ambient": amb,
           "ssao": int(s.ssao), "edge_smooth": int(s.edge_smooth), "shadows": int(s.shadows),
           "bloom": int(s.bloom), "reflection": int(s.reflection)}
    if w is not None and w.mist_settings and s.fog:
        ms = w.mist_settings
        env.update({"fog": 1, "fog_range": [float(ms.start), float(ms.start + ms.depth)],
                    "fog_color": [srgb(c) for c in bg]})
    else:
        env["fog"] = 0
    return env
