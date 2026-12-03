"""Registration of the add-on in Blender: render engine, panels, scene settings, translations."""
import os
import tempfile
import types
import unittest

import bpy

from helpers import addon_module

pkg = addon_module("engine") and __import__("hpl_bridge")
engine = addon_module("engine")
i18n = addon_module("i18n")
prefs = addon_module("prefs")


def setUpModule():
    pkg.register()


def tearDownModule():
    pkg.unregister()


class AddonTest(unittest.TestCase):
    def test_render_engine_selectable(self):
        bpy.context.scene.render.engine = engine.ENGINE_ID
        self.assertEqual(bpy.context.scene.render.engine, engine.ENGINE_ID)

    def test_scene_settings(self):
        s = bpy.context.scene.hpb
        self.assertEqual(s.profile, "hpl2-tdd")
        self.assertEqual(s.start_options(), {"shadow_quality": 2, "parallax": 1})
        for p in ("hpl1", "hpl2-amfp", "hpl2-tdd"):
            s.profile = p
            self.assertEqual(s.profile, p)

    def test_env_from_world(self):
        scene_sync = addon_module("scene_sync")
        scene = bpy.context.scene
        if scene.world is None:
            scene.world = bpy.data.worlds.new("W")
        scene.world.use_nodes = True
        bg = scene.world.node_tree.nodes["Background"]
        bg.inputs["Color"].default_value = (0.5, 0.25, 0.0, 1.0)
        bg.inputs["Strength"].default_value = 1.0
        env = scene_sync.SceneSync.__dict__ and scene_sync.scene_env(scene)
        self.assertAlmostEqual(env["background"][0], scene_sync.srgb(0.5), places=5)
        self.assertAlmostEqual(env["ambient"][0], scene_sync.srgb(0.5) * scene.hpb.ambient, places=5)
        self.assertEqual((env["ssao"], env["bloom"], env["fog"]), (1, 1, 0))

    def test_paths_from_runtime_folder(self):
        with tempfile.TemporaryDirectory() as d:
            ex = os.path.join(d, "hpl2-amfp")
            os.makedirs(ex)
            with open(os.path.join(ex, "game_path.txt"), "w", encoding="utf-8") as f:
                f.write("C:\\Games\\AMFP\n")
            p = types.SimpleNamespace(runtime_dir=d, game_hpl1="", game_tdd="", game_amfp="")
            P = prefs.HPB_Preferences
            self.assertEqual(P.exe_for(types.SimpleNamespace(exhibit_dir=lambda pr: P.exhibit_dir(p, pr)), "hpl2-amfp"),
                             os.path.join(ex, "bin", "hplBridge.exe"))
            p.exhibit_dir = lambda pr: P.exhibit_dir(p, pr)
            self.assertEqual(P.game_for(p, "hpl2-amfp"), "C:\\Games\\AMFP")
            self.assertEqual(P.data_dir(p, "hpl2-amfp"), os.path.join(ex, "hpb_scene"))
            p.game_amfp = d
            self.assertEqual(P.game_for(p, "hpl2-amfp"), os.path.normpath(d))

    def test_panels_for_our_engine(self):
        for name in ("DATA_PT_EEVEE_light", "DATA_PT_spot", "DATA_PT_camera", "RENDER_PT_format"):
            cls = getattr(bpy.types, name, None)
            if cls is None:
                continue                                  # panel renamed in this Blender version
            self.assertIn(engine.ENGINE_ID, cls.COMPAT_ENGINES, name)
        self.assertTrue(hasattr(bpy.types, "HPB_PT_render"))
        self.assertTrue(hasattr(bpy.types, "HPB_PT_material"))

    def test_translation_registered(self):
        view = bpy.context.preferences.view
        if not bpy.app.build_options.international:
            self.skipTest("Blender without translations")
        old = (view.language, view.use_translate_interface)
        try:
            view.language = "ru_RU"
            view.use_translate_interface = True
            got = bpy.app.translations.pgettext_iface("Viewport scale")
            if got == "Viewport scale" and bpy.app.translations.locale != "ru_RU":
                self.skipTest("ru_RU is not available in this build")
            self.assertEqual(got, "Масштаб вьюпорта")
            self.assertEqual(i18n.tr("loading map %s…", "m"), "загрузка карты m…")
        finally:
            view.language, view.use_translate_interface = old


if __name__ == "__main__":
    unittest.main()
