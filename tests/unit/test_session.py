"""session: a session with the fake host in attach mode - maps, viewport frames, F12, the host command line."""
import os
import tempfile
import unittest

from helpers import addon_module, cmds, fake_host, wait_for

session = addon_module("session")


def config(port, level=""):
    c = session.HostConfig()
    c.mode = "attach"
    c.port = port
    c.level = level
    return c


class SessionTest(unittest.TestCase):
    def setUp(self):
        self.port, self.state, self._stop = fake_host()
        self.s = session.Session(config(self.port))

    def tearDown(self):
        self.s.stop()
        self._stop()

    def ready(self):
        self.s.start()
        self.assertTrue(wait_for(lambda: self.s.state in (self.s.READY, self.s.ERROR), 10), self.s.state)
        self.assertEqual(self.s.state, self.s.READY, self.s.message)

    def test_start_without_map(self):
        self.ready()
        self.assertEqual(self.s.loaded_level, "")
        self.assertEqual(cmds(self.state, "stage"), [])

    def test_start_loads_map(self):
        self.s = session.Session(config(self.port, "maps/fake.map"))
        self.ready()
        self.assertEqual(self.s.loaded_level, "maps/fake.map")
        self.assertEqual([m["level"] for m in cmds(self.state, "stage")], ["maps/fake.map"])

    def test_set_level_and_back(self):
        self.ready()
        changed = []
        self.s.on_level = lambda: changed.append(1)
        self.s.set_level("maps/fake.map")
        self.assertTrue(wait_for(lambda: self.s.loaded_level == "maps/fake.map", 5))
        self.s.set_level("")
        self.assertTrue(wait_for(lambda: len(cmds(self.state, "stage")) == 2, 5))
        self.assertEqual(cmds(self.state, "stage")[-1]["level"], "")
        self.assertTrue(wait_for(lambda: len(changed) == 2, 5))

    def test_viewport_frame(self):
        self.ready()
        cam = {"pos": [0, 2, 5], "dir": [0, 0, -1], "up": [0, 1, 0], "fov": 60, "near": 0.1, "far": 100}
        self.s.request_view(80, 40, cam)
        self.assertTrue(wait_for(lambda: self.s.poll_frame() is not None, 5))
        w, h, mv = self.s.poll_frame()
        self.assertEqual((w, h, len(mv)), (80, 40, 80 * 40 * 4))
        del mv
        self.s.release_frame()
        self.assertEqual(cmds(self.state, "camera")[-1]["pos"], [0, 2, 5])

    def test_render_still(self):
        self.ready()
        cam = {"pos": [1, 2, 3], "dir": [0, 0, -1], "up": [0, 1, 0], "fov": 50, "near": 0.1, "far": 100}
        w, h, data = self.s.render_still(48, 24, cam, settle=3)
        self.assertEqual((w, h, len(data)), (48, 24, 48 * 24 * 16))
        f = cmds(self.state, "frame")[-1]
        self.assertEqual((f["w"], f["h"], f["settle"], f["linear"]), (48, 24, 3, 1))

    def test_error_message_is_translatable(self):
        orig = session.client.connect
        session.client.connect = lambda port, wait=0, process=None: orig(port, wait=0.3, process=process)
        s = session.Session(config(1))
        s.start()
        try:
            self.assertTrue(wait_for(lambda: s.state == s.ERROR, 5), s.state)
            fmt, args = s.msg
            self.assertEqual(fmt, "can't connect to host on port %d: %s")
            self.assertEqual(args[0], 1)
        finally:
            session.client.connect = orig
            s.stop()


class HostCommandTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        root = self.tmp.name
        self.game = os.path.join(root, "Amnesia The Dark Descent")
        os.makedirs(self.game)
        open(os.path.join(self.game, "resources.cfg"), "w").close()
        self.exe = os.path.join(root, "runtime", "hpl2-tdd", "bin", "hplBridge.exe")
        os.makedirs(os.path.dirname(self.exe))
        open(self.exe, "w").close()

    def tearDown(self):
        self.tmp.cleanup()

    def cfg(self):
        c = session.HostConfig()
        c.profile = "hpl2-tdd"
        c.exe = self.exe
        c.game_root = self.game
        c.data_dir = os.path.join(os.path.dirname(os.path.dirname(self.exe)), "hpb_scene")
        c.log_file = os.path.join(os.path.dirname(c.data_dir), "hpb_host.log")
        c.screen = (2560, 1440)
        c.options = {"shadow_quality": 2, "parallax": 0}
        return c

    def test_command_line(self):
        args, cwd = session.host_command(self.cfg(), 47012)
        self.assertEqual(cwd, self.game)                      # the host runs in the game folder (resources.cfg)
        self.assertEqual(args[0], self.exe)
        a = dict(zip(args[1::2], args[2::2]))
        self.assertEqual(a["-hpb_port"], "47012")
        self.assertEqual((a["-hpb_w"], a["-hpb_h"]), ("2560", "1440"))
        self.assertTrue(a["-hpb_data"].endswith("hpb_scene"))
        self.assertEqual((a["-hpb_shadow_quality"], a["-hpb_parallax"]), ("2", "0"))
        self.assertNotIn("-hpb_show", args)

    def test_missing_files(self):
        c = self.cfg()
        c.exe = c.exe + ".missing"
        with self.assertRaises(session.client.HpbError) as e:
            session.host_command(c, 1)
        self.assertEqual(e.exception.fmt, "host executable not found: %s (run build.bat)")
        c = self.cfg()
        os.remove(os.path.join(self.game, "resources.cfg"))
        with self.assertRaises(session.client.HpbError) as e:
            session.host_command(c, 1)
        self.assertEqual(e.exception.fmt, "no resources.cfg in the game folder: %s")

    def test_key(self):
        a, b = self.cfg(), self.cfg()
        b.level = "maps/x.map"
        self.assertEqual(a.key(), b.key())                    # a map changes without a restart
        b.options = {"shadow_quality": 1, "parallax": 0}
        self.assertNotEqual(a.key(), b.key())                 # renderer start options restart the host
        c = self.cfg()
        c.screen = (3840, 2160)
        self.assertNotEqual(a.key(), c.key())


if __name__ == "__main__":
    unittest.main()
