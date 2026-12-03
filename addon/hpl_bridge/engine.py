"""RenderEngine "HPL (museum)": the viewport and F12 are drawn by the original HPL engine through a host (session.py)."""
import os
import time

import blf
import bpy
import gpu
import numpy as np
from gpu_extras.presets import draw_texture_2d

from . import client, coords, i18n, prefs, props, scene_sync
from . import session as session_mod
from .session import EXHIBITS, HostConfig, Session

ENGINE_ID = "HPL_BRIDGE"
ADDON_VERSION = "0.1.6"

_session = None
_texture = None
_tex_rev = 0
_new_frame = False
_sync = None             # SceneSync of the current session
_sync_dirty = True
_log_path = None


def log(msg):
    """Add-on log: runtime\\<exhibit>\\hpb_addon.log (and Blender's console)."""
    line = "%s %s" % (time.strftime("%H:%M:%S"), msg)
    print("HPL:", line)
    if _log_path:
        try:
            with open(_log_path, "a", encoding="utf-8") as f:
                f.write(line + "\n")
        except OSError:
            pass


session_mod.log = log


# --- session ------------------------------------------------------------------------------------

def build_config(context, min_size=None):
    return build_config_for(context.scene, prefs.get(context), min_size)


def build_config_for(scene, p, min_size=None):
    s = scene.hpb
    cfg = HostConfig()
    cfg.profile = s.profile
    cfg.mode = p.mode
    cfg.exe = p.exe_for(s.profile)
    cfg.game_root = p.game_for(s.profile)
    cfg.data_dir = p.data_dir(s.profile)
    d = p.exhibit_dir(s.profile)
    cfg.log_file = os.path.join(d, "hpb_host.log") if d else ""
    cfg.port = p.port
    w, h = p.screen_w, p.screen_h
    cur = _session.cfg.screen if (_session is not None and _session.cfg.profile == s.profile) else (0, 0)
    if min_size:
        w, h = max(w, min_size[0], cur[0]), max(h, min_size[1], cur[1])
    else:
        w, h = max(w, cur[0]), max(h, cur[1])          # a bigger host started for F12 stays bigger
    cfg.screen = (w, h)
    cfg.level = s.level if s.stage == "LEVEL" else ""
    cfg.show_window = p.show_window
    cfg.extra_args = p.extra_args
    cfg.options = s.start_options()
    return cfg


def _frame_ready():
    global _new_frame
    _new_frame = True       # worker thread: only a flag, the main-thread timer asks for a redraw


def _level_changed():
    global _sync_dirty, _sync
    if _sync is not None:
        _sync.objects.clear()           # a new world: everything is sent again
        _sync.lights.clear()
        _sync.sun = None
        _sync.env = None
    _sync_dirty = True


def session(context, start=True, min_size=None):
    return session_for(build_config(context, min_size), start)


def session_for(cfg, start=True):
    """Session for the settings cfg; a different engine/options restart the host."""
    global _session, _sync, _sync_dirty, _log_path
    if cfg.data_dir:
        _log_path = os.path.join(os.path.dirname(cfg.data_dir), "hpb_addon.log")
    if _session is not None and _session.cfg.key() != cfg.key():
        log("host restart: %r -> %r" % (_session.cfg.key(), cfg.key()))
        stop_session()
    if _session is None and start:
        if not cfg.data_dir:
            raise client.HpbError("set the runtime folder in the add-on preferences")
        os.makedirs(cfg.data_dir, exist_ok=True)
        log("add-on %s (%s): host %s, exhibit %s, game %s, map %r" % (ADDON_VERSION, os.path.dirname(__file__),
                                                                        cfg.exe, cfg.profile, cfg.game_root, cfg.level))
        _sync = scene_sync.SceneSync(cfg.data_dir, EXHIBITS[cfg.profile]["family"])
        _sync_dirty = True
        _session = Session(cfg)
        _session.on_frame = _frame_ready
        _session.on_level = _level_changed
        _session.start()
    elif _session is not None and cfg.level != _session.cfg.level:
        _session.set_level(cfg.level)
    return _session


def current_session():
    return _session


_dirty_full = True      # recheck the geometry of all objects
_dirty_geom = set()     # names of objects whose geometry changed
_dirty_other = True     # something other than lamps changed (object matrices, visibility, scene contents)


def mark_updates(depsgraph):
    """What changed according to depsgraph.updates: a move sends only matrices, a mesh edit only that object."""
    global _dirty_full, _sync_dirty, _dirty_other
    _sync_dirty = True
    for u in depsgraph.updates:
        idt = u.id
        if isinstance(idt, bpy.types.Light):
            continue                                             # lamp settings: fast pass
        if isinstance(idt, bpy.types.Object):
            if idt.type == "LIGHT":
                continue
            _dirty_other = True
            if u.is_updated_geometry:
                _dirty_geom.add(idt.name)
            continue
        if isinstance(idt, (bpy.types.Scene, bpy.types.ViewLayer, bpy.types.World)):
            continue                     # comes with almost any change; visibility is checked by sync_scene
        _dirty_other = True                                      # collections, meshes, materials: full pass
        if isinstance(idt, bpy.types.Mesh):
            orig = idt.original
            _dirty_geom.update(o.name for o in depsgraph.objects if o.type == "MESH" and o.data.original == orig)
        elif isinstance(idt, (bpy.types.Material, bpy.types.Image, bpy.types.NodeTree)):
            _dirty_full = True                                   # materials: recheck everything


def sync_scene(depsgraph, force=False):
    """Send the scene to the host (meshes, lights). Only when the host is ready. force - full recheck (F12)."""
    global _sync_dirty, _dirty_full, _dirty_other
    sess = _session
    if sess is None or sess.state != Session.READY or _sync is None or not sess.cli:
        return False
    if not (force or _sync_dirty):
        return False
    dirty = None if (force or _dirty_full or not _sync.objects) else set(_dirty_geom)
    n_obj = sum(1 for o in depsgraph.objects if o.type != "LIGHT")     # an object hidden/shown: full pass
    if dirty is not None and not dirty and not _dirty_other and n_obj == _sync.n_obj:
        _sync.sync_lights(sess.cli, depsgraph)                  # only lamps moved or changed
    else:
        _sync.sync(sess.cli, depsgraph, dirty=dirty)
        _sync.n_obj = n_obj
    _sync_dirty = False
    _dirty_full = False
    _dirty_other = False
    _dirty_geom.clear()
    return True


def stop_session():
    global _session, _texture
    if _session is not None:
        _session.stop()
    _session = None
    _texture = None


def on_settings_changed(context):
    global _sync_dirty
    _sync_dirty = True
    if _session is not None:
        try:
            session(context, start=False)
        except Exception as e:   # noqa: BLE001
            log("settings: %s" % e)
        if _session is not None:
            _session.invalidate()
    _tag_redraw()


def _tag_redraw():
    wm = bpy.context.window_manager
    if not wm:
        return
    for win in wm.windows:
        for area in win.screen.areas:
            if area.type in ("VIEW_3D", "PROPERTIES"):
                area.tag_redraw()


def _timer():
    global _new_frame
    s = _session
    if s is not None and (_new_frame or s.state != Session.READY):
        _new_frame = False
        _tag_redraw()
    return 1.0 / 30.0 if s is not None else 0.25


# --- engine -------------------------------------------------------------------------------------

class HPB_RenderEngine(bpy.types.RenderEngine):
    bl_idname = ENGINE_ID
    bl_label = "HPL (museum)"
    bl_use_preview = False
    bl_use_postprocess = False
    bl_use_eevee_viewport = False

    # F12: an engine frame from the scene camera
    def render(self, depsgraph):
        scene = depsgraph.scene
        s = scene.hpb
        r = scene.render
        w = int(r.resolution_x * r.resolution_percentage / 100)
        h = int(r.resolution_y * r.resolution_percentage / 100)
        cam_ob = scene.camera
        if cam_ob is None:
            self.report({"ERROR"}, i18n.tr("The scene has no camera"))
            return
        if s.stage == "LEVEL" and not s.level:
            self.report({"ERROR"}, i18n.tr("HPL: no map selected (Render > HPL > Map)"))
            return
        try:
            p = bpy.context.preferences.addons[prefs.ADDON_ID].preferences
        except (AttributeError, KeyError):
            self.report({"ERROR"}, i18n.tr("HPL: add-on preferences not found"))
            return
        try:
            sess = session_for(build_config_for(scene, p, min_size=(w, h)))
        except Exception as e:    # noqa: BLE001
            self.report({"ERROR"}, i18n.tr("HPL: %s", i18n.err(e)))
            return
        want = s.level if s.stage == "LEVEL" else ""
        log("F12: map %r, state %s, loaded %r" % (want, sess.state, sess.loaded_level))
        while not (sess.state == Session.READY and sess.loaded_level == want) and \
                sess.state not in (Session.ERROR, Session.STOPPED):
            if self.test_break():
                return
            self.update_stats("", i18n.tr("HPL: %s", i18n.session_text(sess)))
            time.sleep(0.2)
        if sess.state != Session.READY:
            log("F12: host not ready: %s %s" % (sess.state, sess.message))
            self.report({"ERROR"}, i18n.tr("HPL: %s", i18n.session_text(sess) if sess.message else
                                           i18n.tr("the host failed to start")))
            return
        proj = cam_ob.calc_matrix_camera(depsgraph, x=w, y=h, scale_x=r.pixel_aspect_x, scale_y=r.pixel_aspect_y)
        cam = coords.camera_from_view(cam_ob.matrix_world.inverted(), proj,
                                      cam_ob.data.clip_start, cam_ob.data.clip_end)
        if cam is None:
            self.report({"ERROR"}, i18n.tr("Orthographic camera: HPL renders perspective only"))
            return
        self.update_stats("", i18n.tr("HPL: scene…"))
        try:
            sync_scene(depsgraph, force=True)
            log("F12: scene sent, objects %d" % len(_sync.objects if _sync else {}))
        except Exception as e:    # noqa: BLE001
            log("F12: sending the scene failed: %s" % e)
            self.report({"ERROR"}, i18n.tr("HPL: sending the scene: %s", i18n.err(e)))
            return
        self.update_stats("", i18n.tr("HPL: rendering %dx%d, %d frames…", w, h, s.settle_final))
        try:
            fw, fh, data = sess.render_still(w, h, cam, settle=s.settle_final)
        except Exception as e:    # noqa: BLE001
            self.report({"ERROR"}, i18n.tr("HPL: %s", i18n.err(e)))
            return
        px = np.frombuffer(data, np.float32)     # already linear (linear=1), rows bottom-up as Render Result
        if (fw, fh) != (w, h):
            self.report({"WARNING"}, i18n.tr("HPL: the engine returned a %dx%d frame instead of %dx%d", fw, fh, w, h))
        result = self.begin_result(0, 0, fw, fh)
        result.layers[0].passes["Combined"].rect.foreach_set(px)
        self.end_result(result)

    def view_update(self, context, depsgraph):
        try:
            session(context)
        except Exception as e:    # noqa: BLE001
            print("HPL:", e)
            return
        mark_updates(depsgraph)
        try:
            if sync_scene(depsgraph):
                if _session is not None:
                    _session.invalidate()
        except Exception as e:    # noqa: BLE001
            log("sending the scene: %s" % e)

    def view_draw(self, context, depsgraph):
        global _texture, _tex_rev
        region, rv3d, space = context.region, context.region_data, context.space_data
        s = context.scene.hpb
        try:
            sess = session(context)
        except Exception as e:    # noqa: BLE001
            _draw_text(i18n.tr("HPL: %s", i18n.err(e)), region)
            return

        cam = coords.camera_from_view(rv3d.view_matrix, rv3d.window_matrix, space.clip_start, space.clip_end)
        if rv3d.view_perspective == "CAMERA" and context.scene.camera and cam:
            cd = context.scene.camera.data
            cam = dict(cam, near=cd.clip_start, far=cd.clip_end)
        if sess.state == Session.READY:
            try:
                if sync_scene(depsgraph):
                    sess.invalidate()
            except Exception as e:    # noqa: BLE001
                log("sending the scene: %s" % e)
            if cam is not None:
                w = max(16, int(region.width * s.viewport_scale))
                h = max(16, int(region.height * s.viewport_scale))
                sess.request_view(w, h, cam, settle=s.settle_viewport)
            props.set_host_lists(sess.info)

        f = sess.poll_frame()
        if f is not None:
            fw, fh, mv = f
            try:
                buf = gpu.types.Buffer("FLOAT", fw * fh * 4, mv)
                _texture = gpu.types.GPUTexture((fw, fh), format="RGBA32F", data=buf)
                _tex_rev += 1
                del buf
            finally:
                del mv
                sess.release_frame()

        if _texture is not None:
            # the host sends linear values (linear=1); the Standard view transform shows exactly the game's pixels
            gpu.state.blend_set("NONE")
            self.bind_display_space_shader(context.scene)
            draw_texture_2d(_texture, (0, 0), region.width, region.height)
            self.unbind_display_space_shader()

        text = None
        if sess.state != Session.READY:
            text = i18n.tr("HPL: %s", i18n.session_text(sess))
        elif cam is None:
            text = i18n.tr("HPL: orthographic view is not supported")
        if text:
            _draw_text(text, region)


def _draw_text(text, region):
    font = 0
    blf.size(font, 14 * bpy.context.preferences.system.ui_scale)
    blf.color(font, 1, 1, 1, 1)
    blf.enable(font, blf.SHADOW)
    blf.shadow(font, 3, 0, 0, 0, 0.8)
    blf.position(font, 16, region.height - 60, 0)
    blf.draw(font, text)
    blf.disable(font, blf.SHADOW)


# --- Blender panels our engine also needs

_COMPAT_PANELS = ("RENDER_PT_format", "RENDER_PT_frame_range", "RENDER_PT_output", "RENDER_PT_color_management",
                  "DATA_PT_camera", "DATA_PT_lens", "DATA_PT_camera_display",
                  "DATA_PT_context_light", "DATA_PT_EEVEE_light", "DATA_PT_EEVEE_light_distance",
                  "DATA_PT_EEVEE_light_shadow", "DATA_PT_spot", "DATA_PT_area", "DATA_PT_custom_props_light",
                  "WORLD_PT_context_world", "EEVEE_WORLD_PT_surface", "WORLD_PT_viewport_display",
                  "EEVEE_WORLD_PT_mist", "MATERIAL_PT_context_material", "EEVEE_MATERIAL_PT_surface",
                  "EEVEE_MATERIAL_PT_settings", "MATERIAL_PT_custom_props")


def register():
    import atexit
    atexit.register(stop_session)          # close the host together with Blender
    bpy.utils.register_class(HPB_RenderEngine)
    for name in _COMPAT_PANELS:
        cls = getattr(bpy.types, name, None)
        if cls is not None and hasattr(cls, "COMPAT_ENGINES"):
            cls.COMPAT_ENGINES.add(ENGINE_ID)
    bpy.app.timers.register(_timer, persistent=True)


def unregister():
    if bpy.app.timers.is_registered(_timer):
        bpy.app.timers.unregister(_timer)
    stop_session()
    for name in _COMPAT_PANELS:
        cls = getattr(bpy.types, name, None)
        if cls is not None and hasattr(cls, "COMPAT_ENGINES"):
            cls.COMPAT_ENGINES.discard(ENGINE_ID)
    bpy.utils.unregister_class(HPB_RenderEngine)
