"""F12 end to end: bpy.ops.render.render() with the HPL engine against the fake host (attach mode)."""
import tempfile
import unittest

import bpy
import numpy as np

from helpers import addon_module, cmds, fake_host

pkg = addon_module("engine") and __import__("hpl_bridge")
engine = addon_module("engine")
prefs = addon_module("prefs")


class RenderF12Test(unittest.TestCase):
    def setUp(self):
        import addon_utils
        bpy.ops.wm.read_factory_settings(use_empty=False)
        if hasattr(bpy.types.Scene, "hpb"):
            addon_module("props").unregister()          # registered alone by other tests
        addon_utils.enable("hpl_bridge", default_set=True)      # preferences need a real enabled add-on
        self.tmp = tempfile.TemporaryDirectory()
        self.port, self.state, self._stop = fake_host()
        p = prefs.get()
        p.mode = "attach"
        p.port = self.port
        p.runtime_dir = self.tmp.name
        scene = bpy.context.scene
        scene.render.engine = engine.ENGINE_ID
        scene.render.resolution_x, scene.render.resolution_y = 64, 48
        scene.render.resolution_percentage = 100
        scene.hpb.settle_final = 2

    def tearDown(self):
        import addon_utils
        engine.stop_session()
        addon_utils.disable("hpl_bridge", default_set=True)
        self._stop()
        self.tmp.cleanup()

    def test_render_image(self):
        bpy.ops.render.render()
        frames = cmds(self.state, "frame")
        self.assertTrue(frames)
        self.assertEqual((frames[-1]["w"], frames[-1]["h"], frames[-1]["settle"]), (64, 48, 2))
        self.assertEqual(len(cmds(self.state, "object.put")), 1)          # the cube went to the host first
        cam = cmds(self.state, "camera")[-1]
        c = bpy.context.scene.camera.matrix_world.translation
        self.assertAlmostEqual(cam["pos"][1], c.z, places=4)               # HPL y = Blender z
        img = bpy.data.images["Render Result"]
        path = self.tmp.name + "/r.exr"
        img.save_render(path)
        out = bpy.data.images.load(path)
        px = np.empty(64 * 48 * 4, np.float32)
        out.pixels.foreach_get(px)
        self.assertGreater(float(px.reshape(-1, 4)[:, 2].mean()), 0.1)    # the fake host's sky, not black


if __name__ == "__main__":
    unittest.main()
