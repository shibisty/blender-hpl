"""scene_sync in Blender: the factory scene (cube, light, camera) -> commands to the fake host."""
import math
import os
import tempfile
import unittest
import xml.etree.ElementTree as ET

import bpy
import numpy as np

from helpers import addon_module, cmds, fake_host

client = addon_module("client")
scene_sync = addon_module("scene_sync")
hf = addon_module("hpl_formats")
coords = addon_module("coords")


def depsgraph():
    bpy.context.view_layer.update()
    return bpy.context.evaluated_depsgraph_get()


class SceneSyncTest(unittest.TestCase):
    def setUp(self):
        bpy.ops.wm.read_factory_settings(use_empty=False)
        if not hasattr(bpy.types.Scene, "hpb"):
            addon_module("props").register()
        self.tmp = tempfile.TemporaryDirectory()
        self.port, self.state, self._stop = fake_host()
        self.cli = client.connect(self.port, wait=5)
        self.sync = scene_sync.SceneSync(self.tmp.name, "hpl2")

    def tearDown(self):
        self.cli.close()
        self._stop()
        self.tmp.cleanup()

    def flush(self):
        self.cli.request("status")          # send() has no reply: wait until the host took everything

    def last_put_mesh(self):
        """The payload of the last object.put, decoded by the add-on's reader (the fake host keeps only counts)."""
        ob = bpy.data.objects["Cube"].evaluated_get(depsgraph())
        return hf.read_mesh_payload(hf.mesh_payload(self.sync.mesh_subs(ob)))

    def test_first_sync_sends_cube_and_light(self):
        n = self.sync.sync(self.cli, depsgraph())
        self.flush()
        self.assertEqual(n, 1)
        put = cmds(self.state, "object.put")
        self.assertEqual(len(put), 1)
        self.assertEqual(put[0]["rescan"], 1)                    # a new .mat and texture were written
        cube = bpy.data.objects["Cube"]
        self.assertEqual(put[0]["xform"], coords.matrix(cube.matrix_world))
        lights = cmds(self.state, "light.put")
        self.assertEqual(len(lights), 1)
        L = lights[0]
        self.assertEqual(L["type"], "point")
        lamp = bpy.data.objects["Light"]
        self.assertEqual(L["xform"][3::4][:3], coords.vec(lamp.matrix_world.translation))
        self.assertEqual(len(L["color"]), 4)
        self.assertEqual(cmds(self.state, "sun"), [])                # no Sun: the host starts with none
        self.assertEqual(len(cmds(self.state, "env")), 1)
        mats = [f for f in os.listdir(self.tmp.name) if f.endswith(".mat")]
        self.assertEqual(len(mats), 1)
        x = ET.parse(os.path.join(self.tmp.name, mats[0])).getroot()
        self.assertEqual(x.find("Main").get("Type"), "SolidDiffuse")
        self.assertTrue(os.path.isfile(os.path.join(self.tmp.name, x.find("TextureUnits/Diffuse").get("File"))))

    def test_second_sync_sends_nothing(self):
        self.sync.sync(self.cli, depsgraph())
        self.state["log"].clear()
        self.assertEqual(self.sync.sync(self.cli, depsgraph()), 0)
        self.flush()
        self.assertEqual([m["cmd"] for m in self.state["log"]], ["status"])

    def test_move_sends_xform_only(self):
        self.sync.sync(self.cli, depsgraph())
        self.state["log"].clear()
        bpy.data.objects["Cube"].location.x += 2.0
        self.sync.sync(self.cli, depsgraph(), dirty=set())
        self.flush()
        self.assertEqual(cmds(self.state, "object.put"), [])
        xf = cmds(self.state, "object.xform")
        self.assertEqual(len(xf), 1)
        self.assertAlmostEqual(xf[0]["xform"][3], 2.0, places=5)          # HPL x = Blender x

    def test_deleted_object_removed(self):
        self.sync.sync(self.cli, depsgraph())
        oid = cmds(self.state, "object.put")[0]["oid"]
        bpy.data.objects.remove(bpy.data.objects["Cube"])
        self.sync.sync(self.cli, depsgraph())
        self.flush()
        self.assertEqual([r["oid"] for r in cmds(self.state, "object.remove")], [oid])

    def test_cube_winding_is_clockwise_from_outside(self):
        """HPL front faces are clockwise (glFrontFace(GL_CW)): in Blender's own axes the outward normal and
        the triangle's (b-a)x(c-a) point opposite ways."""
        subs = self.last_put_mesh()
        self.assertEqual(len(subs), 1)
        _, _, pos, nrm, uv, idx = subs[0]
        tri = idx.reshape(-1, 3)
        self.assertEqual(len(tri), 12)
        a, b, c = pos[tri[:, 0]], pos[tri[:, 1]], pos[tri[:, 2]]
        n = np.cross(b - a, c - a)
        self.assertTrue(np.all(np.einsum("ij,ij->i", n, nrm[tri[:, 0]]) < 0))
        self.assertEqual(len(pos), 24)                           # 6 faces x 4 corners, shared within a face

    def test_uv_v_flipped(self):
        cube = bpy.data.objects["Cube"]
        uvd = cube.data.uv_layers.active.data
        bl = np.empty(len(uvd) * 2, np.float32)
        uvd.foreach_get("uv", bl)
        subs = self.last_put_mesh()
        uv = subs[0][4]
        self.assertAlmostEqual(float(uv[:, 1].min()), 1.0 - float(bl.reshape(-1, 2)[:, 1].max()), places=5)

    def test_material_from_base_color(self):
        mat = bpy.data.materials.new("Red")
        mat.use_nodes = True
        mat.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (1, 0, 0, 1)
        bpy.data.objects["Cube"].data.materials.clear()
        bpy.data.objects["Cube"].data.materials.append(mat)
        name = self.sync.material_for(mat)
        x = ET.parse(os.path.join(self.tmp.name, name)).getroot()
        self.assertEqual(x.find("TextureUnits/Diffuse").get("File"), "hpb_c_ff0000.tga")
        self.assertEqual(self.sync.material_for(mat), name)       # same content - same file

    def test_game_material_property(self):
        mat = bpy.data.materials.new("Game")
        mat["hpl_material"] = "wood_planks.mat"
        self.assertEqual(self.sync.material_for(mat), "wood_planks.mat")

    def test_image_texture_and_normal_map(self):
        img = bpy.data.images.new("T", 8, 4, alpha=True)
        img.pixels.foreach_set(np.tile(np.array([0, 0, 1, 1], np.float32), 32))
        nimg = bpy.data.images.new("N", 4, 4)
        mat = bpy.data.materials.new("Img")
        mat.use_nodes = True
        nt = mat.node_tree
        bsdf = nt.nodes["Principled BSDF"]
        tex = nt.nodes.new("ShaderNodeTexImage")
        tex.image = img
        nt.links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
        ntex = nt.nodes.new("ShaderNodeTexImage")
        ntex.image = nimg
        nmap = nt.nodes.new("ShaderNodeNormalMap")
        nt.links.new(ntex.outputs["Color"], nmap.inputs["Color"])
        nt.links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])
        name = self.sync.material_for(mat)
        x = ET.parse(os.path.join(self.tmp.name, name)).getroot()
        d = x.find("TextureUnits/Diffuse").get("File")
        self.assertTrue(d.endswith(".tga"))
        w, h, rgba = hf.read_tga(os.path.join(self.tmp.name, d))
        self.assertEqual((w, h, rgba[:4]), (8, 4, bytes([0, 0, 255, 255])))
        self.assertIsNotNone(x.find("TextureUnits/NMap"))

    def test_spot_area_and_sun(self):
        bpy.ops.object.light_add(type="SPOT", location=(0, 0, 3))
        spot = bpy.context.active_object
        spot.data.spot_size = math.radians(60)
        bpy.ops.object.light_add(type="AREA", location=(0, 0, 4))
        bpy.ops.object.light_add(type="SUN", rotation=(0.3, 0, 0))
        self.sync.sync(self.cli, depsgraph())
        self.flush()
        types_ = sorted(m["type"] for m in cmds(self.state, "light.put"))
        self.assertEqual(types_, ["box", "point", "spot"])
        sp = [m for m in cmds(self.state, "light.put") if m["type"] == "spot"][0]
        self.assertAlmostEqual(sp["fov"], math.radians(60), places=5)
        # the spot shines along its local -Z: Blender straight down -> HPL -Y
        m = sp["xform"]
        down = [-m[2], -m[6], -m[10]]
        self.assertAlmostEqual(down[1], -1.0, places=5)
        sun = cmds(self.state, "sun")[-1]
        self.assertNotIn("off", sun)
        self.assertEqual(len(sun["dir"]), 3)

    def test_lights_fast_path(self):
        self.sync.sync(self.cli, depsgraph())
        self.state["log"].clear()
        bpy.data.objects["Light"].location.z += 1.0
        self.sync.sync_lights(self.cli, depsgraph())
        self.flush()
        self.assertEqual(len(cmds(self.state, "light.put")), 1)
        self.assertEqual(cmds(self.state, "object.put"), [])


if __name__ == "__main__":
    unittest.main()
