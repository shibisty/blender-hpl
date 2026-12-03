"""engine.mark_updates / sync_scene: what Blender reported -> which synchronisation pass."""
import tempfile
import types
import unittest

import bpy

from helpers import addon_module, cmds, fake_host

client = addon_module("client")
engine = addon_module("engine")
scene_sync = addon_module("scene_sync")
Session = addon_module("session").Session


def upd(idt, geom=False):
    return types.SimpleNamespace(id=idt, is_updated_geometry=geom, is_updated_transform=True)


class UpdatesTest(unittest.TestCase):
    def setUp(self):
        bpy.ops.wm.read_factory_settings(use_empty=False)
        if not hasattr(bpy.types.Scene, "hpb"):
            addon_module("props").register()
        self.tmp = tempfile.TemporaryDirectory()
        self.port, self.state, self._stop = fake_host()
        self.cli = client.connect(self.port, wait=5)
        self.saved = (engine._session, engine._sync)
        engine._session = types.SimpleNamespace(state=Session.READY, cli=self.cli)
        engine._sync = scene_sync.SceneSync(self.tmp.name, "hpl2")
        self.calls = []
        real_sync, real_lights = engine._sync.sync, engine._sync.sync_lights
        engine._sync.sync = lambda cli, dg, dirty=None: (self.calls.append(("sync", dirty)), real_sync(cli, dg, dirty))[1]
        engine._sync.sync_lights = lambda cli, dg: (self.calls.append(("lights", None)), real_lights(cli, dg))[1]
        engine.sync_scene(self.dg(), force=True)                 # the first full pass
        self.calls.clear()

    def tearDown(self):
        engine._session, engine._sync = self.saved
        self.cli.close()
        self._stop()
        self.tmp.cleanup()

    def dg(self, updates=()):
        bpy.context.view_layer.update()
        real = bpy.context.evaluated_depsgraph_get()
        return types.SimpleNamespace(updates=list(updates), objects=real.objects, scene=real.scene,
                                     object_instances=real.object_instances, real=real)

    def test_light_move_takes_fast_path(self):
        bpy.data.objects["Light"].location.x += 1
        dg = self.dg([upd(bpy.data.objects["Light"]), upd(bpy.context.scene)])
        engine.mark_updates(dg)
        engine.sync_scene(dg)
        self.assertEqual(self.calls, [("lights", None)])

    def test_light_data_change_takes_fast_path(self):
        bpy.data.lights["Light"].energy = 5.0
        dg = self.dg([upd(bpy.data.lights["Light"])])
        engine.mark_updates(dg)
        engine.sync_scene(dg)
        self.assertEqual(self.calls, [("lights", None)])

    def test_object_move_syncs_matrices_without_meshes(self):
        bpy.data.objects["Cube"].location.x += 1
        dg = self.dg([upd(bpy.data.objects["Cube"])])
        engine.mark_updates(dg)
        engine.sync_scene(dg)
        self.assertEqual(self.calls, [("sync", set())])

    def test_mesh_edit_rebuilds_that_object(self):
        dg = self.dg([upd(bpy.data.objects["Cube"], geom=True)])
        engine.mark_updates(dg)
        engine.sync_scene(dg)
        self.assertEqual(self.calls, [("sync", {"Cube"})])

    def test_material_change_rechecks_all(self):
        dg = self.dg([upd(bpy.data.materials["Material"])])
        engine.mark_updates(dg)
        engine.sync_scene(dg)
        self.assertEqual(self.calls, [("sync", None)])

    def test_hidden_object_forces_full_pass(self):
        bpy.data.objects["Cube"].hide_viewport = True
        dg = self.dg([upd(bpy.context.scene)])                   # Blender sent only the scene
        engine.mark_updates(dg)
        engine.sync_scene(dg)
        self.assertEqual([c[0] for c in self.calls], ["sync"])
        self.cli.request("status")
        self.assertEqual(len(cmds(self.state, "object.remove")), 1)

    def test_force_is_full(self):
        engine.sync_scene(self.dg(), force=True)
        self.assertEqual(self.calls, [("sync", None)])


if __name__ == "__main__":
    unittest.main()
