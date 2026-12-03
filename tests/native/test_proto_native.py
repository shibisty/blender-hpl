"""hosts/common against the add-on client: builds tests/native/hpb_proto_selftest.cpp with the C++ compiler found
(g++/c++ or cl) and talks to it. Skipped when there is no compiler."""
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import unittest

from helpers import ROOT, addon_module

client = addon_module("client")
hf = addon_module("hpl_formats")
HERE = os.path.dirname(os.path.abspath(__file__))


def _compiler():
    for c in ("g++", "c++", "clang++"):
        if shutil.which(c):
            return c
    return None


def _free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


@unittest.skipIf(sys.platform == "win32" or _compiler() is None, "no POSIX C++ compiler")
class NativeProtocolTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = os.path.join(cls.tmp.name, "selftest")
        subprocess.check_call([_compiler(), "-std=gnu++98", "-O1", "-Wall", "-I", os.path.join(ROOT, "hosts", "common"),
                               os.path.join(HERE, "hpb_proto_selftest.cpp"), "-o", cls.exe, "-lpthread", "-lrt"])
        cls.port = _free_port()
        cls.proc = subprocess.Popen([cls.exe, str(cls.port)], stdout=subprocess.PIPE, text=True)
        assert cls.proc.stdout.readline().startswith("ready")
        cls.cli = client.connect(cls.port, wait=5)

    @classmethod
    def tearDownClass(cls):
        try:
            cls.cli.request("quit", timeout=2)
        except Exception:      # noqa: BLE001
            pass
        cls.cli.close()
        cls.proc.wait(5)
        cls.tmp.cleanup()

    def test_hello_and_escaping(self):
        r = self.cli.hello()
        self.assertEqual(r["engine"], "selftest")
        self.assertEqual(r["levels"], ['maps/a "quoted".map', "maps/b.map"])

    def test_payloads_back_to_back(self):
        import numpy as np
        p = np.random.default_rng(1).random((500, 3)).astype(np.float32)
        mesh = hf.mesh_payload([("x.mat", 0, p, p, p[:, :2], np.arange(498, dtype=np.uint32))])
        xf = [1, 0, 0, 7.5, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
        reqs = [("object.put", mesh[: 100 + i], {"oid": i, "xform": xf}) for i in range(50)]
        rids = []
        for cmd, data, f in reqs:                      # pipelined: lines and payloads arrive in one stream
            rids.append(self.cli._register())
            msg = dict(f, cmd=cmd, id=rids[-1][0])
            self.cli._send(msg, data)
        for i, (rid, slot) in enumerate(rids):
            self.assertTrue(slot[0].wait(5))
            r = slot[1]
            self.assertEqual(r["size"], 100 + i)
            self.assertEqual(r["sum"], sum(mesh[: 100 + i]))
            self.assertEqual((r["xform_n"], r["x12"]), (16, 7.5))

    def test_frame_shared_memory(self):
        w, h, mv, r = self.cli.frame(64, 32)
        self.assertEqual((w, h), (64, 32))
        px = list(mv[: 4])
        self.assertAlmostEqual(px[2], 0.25)
        last = list(mv[(31 * 64 + 63) * 4:(31 * 64 + 63) * 4 + 4])
        self.assertAlmostEqual(last[0], 63 / 64, places=5)
        self.assertAlmostEqual(last[1], 31 / 32, places=5)          # rows bottom-up
        del mv
        w, h, mv, r2 = self.cli.frame(640, 480)                     # bigger: a new mapping, the client reopens
        self.assertNotEqual(r["shm"], r2["shm"])
        self.assertEqual(len(mv), 640 * 480 * 4)
        del mv


if __name__ == "__main__":
    unittest.main()
