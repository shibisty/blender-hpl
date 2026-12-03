"""client: запросы, пачки, ошибки, параллельные команды при ожидании кадра (поддельный хост)."""
import threading
import time
import unittest

from helpers import addon_module, cmds, fake_host

client = addon_module("client")


class ClientTest(unittest.TestCase):
    def setUp(self):
        self.port, self.state, self._stop = fake_host()
        self.cli = client.connect(self.port, wait=5)

    def tearDown(self):
        self.cli.close()
        self._stop()

    def test_hello(self):
        r = self.cli.hello()
        self.assertTrue(r["ok"])
        self.assertEqual(r["levels"], ["maps/fake.map"])

    def test_error_keeps_msgid(self):
        with self.assertRaises(client.HpbError) as cm:
            self.cli.request("no_such_cmd")
        self.assertIn("no_such_cmd", str(cm.exception))

    def test_hpb_error_format(self):
        e = client.HpbError("loading map %s…", "l01")
        self.assertEqual(str(e), "loading map l01…")
        self.assertEqual((e.fmt, e.fargs), ("loading map %s…", ("l01",)))

    def test_pipeline_sends_all(self):
        import numpy as np
        hf = addon_module("hpl_formats")
        p = np.zeros((40, 3), np.float32)
        mesh = hf.mesh_payload([("a.mat", 0, p, p, np.zeros((40, 2), np.float32), np.arange(39, dtype=np.uint32))])
        reqs = [("object.put", mesh, {"oid": i, "xform": [0] * 16}) for i in range(300)]
        self.assertEqual(self.cli.pipeline(reqs), [])
        puts = cmds(self.state, "object.put")
        self.assertEqual([m["oid"] for m in puts], list(range(300)))
        self.assertTrue(all(m["_data"] == len(mesh) for m in puts))
        self.assertEqual(self.cli.pipeline([("object.put", b"x" * 100, {"oid": 1, "xform": [0] * 16})]),
                         ["object.put: bad mesh payload"])
        self.assertEqual(len(self.state["objects"]), 300)

    def test_pipeline_collects_errors(self):
        errs = self.cli.pipeline([("hello", None, {}), ("bogus", None, {}), ("status", None, {})])
        self.assertEqual(len(errs), 1)

    def test_frame(self):
        w, h, mv, r = self.cli.frame(64, 32)
        self.assertEqual((w, h), (64, 32))
        self.assertEqual(len(mv), 64 * 32 * 4)
        del mv

    def test_send_does_not_wait_for_pending_frame(self):
        self.state["frame_delay"] = 0.6
        done = []
        t = threading.Thread(target=lambda: done.append(self.cli.frame(32, 32)[:2]))
        t.start()
        time.sleep(0.1)                         # кадр уже ждёт ответа
        t0 = time.time()
        self.cli.send("light.put", lid=1, type="point", pos=[0, 0, 0])
        self.assertLess(time.time() - t0, 0.2)
        r = self.cli.request("status")          # ответ придёт после кадра, но без взаимной блокировки
        self.assertTrue(r["ok"])
        t.join(5)
        self.assertEqual(done, [(32, 32)])
        self.assertIn(1, self.state["lights"])

    def test_closed_connection(self):
        self.cli.close()
        with self.assertRaises(client.HpbError):
            self.cli.request("hello", timeout=2)

    def test_connect_timeout(self):
        with self.assertRaises(client.HpbError):
            client.connect(1, wait=0.3)


if __name__ == "__main__":
    unittest.main()
