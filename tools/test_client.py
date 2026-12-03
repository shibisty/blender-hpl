"""Client check without Blender: python tools/fake_host.py & python tools/test_client.py [port]

Also against a real host: hplBridge -hpb_port 47011 ... (started in the game folder)."""
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "addon", "hpl_bridge"))
import client  # noqa: E402

port = int(sys.argv[1]) if len(sys.argv) > 1 else 47011
c = client.connect(port, wait=10)
print("hello:", c.hello())
c.send("camera", pos=[0, 1.7, 6], dir=[0, -0.2, -1], up=[0, 1, 0], fov=60, near=0.05, far=300)
t = time.time()
for _ in range(10):
    w, h, mv, r = c.frame(640, 360)
    del mv
print("10 frames 640x360: %.1f ms per frame, shm=%s" % ((time.time() - t) * 100, r["shm"]))
print("status:", c.request("status"))
c.close()
