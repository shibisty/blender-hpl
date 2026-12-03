"""Fake HPB host: the protocol of hplBridge (doc/protocol.md) without an engine.

Draws a sky and a floor grid from the Blender camera - to check the add-on (camera, frame, shared memory)
before an engine is built. Windows and Linux (on Linux the frame is a file in /dev/shm).

    python tools/fake_host.py [--port 47011]
"""
import argparse
import json
import math
import mmap
import os
import socket
import struct
import sys
import time

try:
    import numpy as np
except ImportError:      # no numpy: a flat frame
    np = None

HEADER = struct.Struct("<5I2I2I2I1I2f2I")


def read_mesh_payload(data):
    """HPBM payload of object.put (doc/protocol.md): [(material, flags, pos, nrm, uv, idx)]."""
    magic, ver, nsub = struct.unpack_from("<3I", data, 0)
    if magic != 0x4D425048 or ver != 1:
        raise ValueError("bad mesh payload")
    off, subs = 12, []
    for _ in range(nsub):
        flags, ln = struct.unpack_from("<2I", data, off)
        off += 8
        name = data[off:off + ln].decode("utf-8")
        off += ln
        n, m = struct.unpack_from("<2I", data, off)
        off += 8
        need = n * 32 + m * 4
        if off + need > len(data) or m % 3:
            raise ValueError("truncated mesh")
        pos = struct.unpack_from("<%df" % (n * 3), data, off)
        uv_off = off + n * 24
        idx = struct.unpack_from("<%dI" % m, data, uv_off + n * 8)
        if idx and max(idx) >= n:
            raise ValueError("index out of range")
        subs.append((name, flags, pos, None, None, idx))
        off += need
    return subs
MAGIC = 0x46425048


class Shm:
    def __init__(self, prefix):
        self.prefix = prefix
        self.gen = 0
        self.mm = None
        self.capacity = 0
        self.front = 0
        self.seq = 0
        self.name = ""
        self._file = None

    def _open(self, capacity):
        if self.mm is not None:
            self.mm.close()
        self.name = "Local\\%s_%d" % (self.prefix, self.gen)
        self.gen += 1
        size = HEADER.size + 2 * capacity
        if sys.platform == "win32":
            self.mm = mmap.mmap(-1, size, tagname=self.name)
        else:
            path = "/dev/shm/" + self.name.replace("Local\\", "")
            with open(path, "w+b") as f:
                f.truncate(size)
                self.mm = mmap.mmap(f.fileno(), size)
        self.capacity = capacity
        self.front = 0
        self._write_header([0, 0], [0, 0], [0, 0], [0.0, 0.0])

    def _write_header(self, seq, w, h, ms):
        HEADER.pack_into(self.mm, 0, MAGIC, 0, HEADER.size, self.capacity, self.front,
                         seq[0], seq[1], w[0], w[1], h[0], h[1], 1, ms[0], ms[1], 0, 0)

    def publish(self, rgba_f32_bytes, w, h, ms):
        need = w * h * 16
        if need > self.capacity:
            self._open(need + need // 4)
        hdr = list(HEADER.unpack_from(self.mm, 0))
        back = 1 - hdr[4]
        off = HEADER.size + back * self.capacity
        self.mm[off:off + need] = rgba_f32_bytes
        self.seq += 1
        seq, ws, hs, mss = [hdr[5], hdr[6]], [hdr[7], hdr[8]], [hdr[9], hdr[10]], [hdr[12], hdr[13]]
        seq[back], ws[back], hs[back], mss[back] = self.seq, w, h, ms
        self.front = back
        self._write_header(seq, ws, hs, mss)
        return back


def render(cam, w, h, linear=False):
    """Sky gradient + grid on the plane y=0, rays from the camera (HPL space: Y up, right-handed)."""
    if np is None:
        return (struct.pack("<4f", 0.3, 0.4, 0.5, 1.0) * (w * h))
    pos = np.array(cam["pos"], np.float32)
    d = np.array(cam["dir"], np.float32); d /= np.linalg.norm(d)
    up = np.array(cam["up"], np.float32)
    right = np.cross(d, up); right /= np.linalg.norm(right)     # right-handed: right = dir x up
    up = np.cross(right, d)
    t = math.tan(math.radians(cam["fov"]) / 2)
    ys = (np.arange(h, dtype=np.float32) + 0.5) / h * 2 - 1      # rows bottom-up
    xs = ((np.arange(w, dtype=np.float32) + 0.5) / w * 2 - 1) * (w / h)
    X, Y = np.meshgrid(xs * t, ys * t)
    rays = d[None, None, :] + X[..., None] * right[None, None, :] + Y[..., None] * up[None, None, :]
    rays /= np.linalg.norm(rays, axis=2, keepdims=True)
    sky = np.stack([0.45 + 0.3 * rays[..., 1], 0.6 + 0.25 * rays[..., 1], 0.85 + 0.1 * rays[..., 1]], axis=2)
    img = np.clip(sky, 0, 1)
    with np.errstate(divide="ignore", invalid="ignore"):
        tt = -pos[1] / rays[..., 1]
    hit = (tt > 0) & np.isfinite(tt)
    px = pos[0] + rays[..., 0] * tt
    pz = pos[2] + rays[..., 2] * tt
    line = (np.abs(px - np.round(px)) < 0.03) | (np.abs(pz - np.round(pz)) < 0.03)
    axis_x = np.abs(pz) < 0.06          # Blender X: red
    axis_z = np.abs(px) < 0.06          # Blender Y (HPL -Z): green
    ground = np.where(line[..., None], 0.75, 0.35) * np.ones(3, np.float32)
    ground = np.where(axis_x[..., None], np.array([0.9, 0.2, 0.2], np.float32), ground)
    ground = np.where(axis_z[..., None], np.array([0.3, 0.8, 0.2], np.float32), ground)
    fog = np.exp(-np.nan_to_num(tt, nan=1e9, posinf=1e9) / 60.0)[..., None]
    ground = ground * fog + img * (1 - fog)
    img = np.where(hit[..., None], ground, img)
    if linear:
        img = np.where(img <= 0.04045, img / 12.92, ((img + 0.055) / 1.055) ** 2.4)
    rgba = np.concatenate([img, np.ones((h, w, 1), np.float32)], axis=2).astype(np.float32)
    return rgba.tobytes()


def serve(conn, shm, state):
    f = conn.makefile("rb")
    while True:
        line = f.readline()
        if not line:
            return
        msg = json.loads(line)
        data = f.read(msg["bytes"]) if msg.get("bytes") else None
        cmd, rid = msg.get("cmd"), msg.get("id")
        if "log" in state:                                   # tests: every command (without payloads)
            state["log"].append(dict(msg, _data=len(data or b"")))
        reply = {"id": rid, "ok": True}
        if cmd == "hello":
            reply.update(engine="fake", proto=0, renderer="fake", level=state["level"],
                         levels=state.get("levels", ["maps/fake.map"]), screen=[1920, 1080])
        elif cmd == "status":
            reply.update(level=state["level"], level_ready=True, frame=state["frame"],
                         w=state["w"], h=state["h"], objects=len(state["objects"]),
                         bbox=[-10, 0, -10, 10, 3, 10] if state["level"] else None)
        elif cmd == "stage":
            state["level"] = msg.get("level", "")
        elif cmd == "camera":
            for k in ("pos", "dir", "up", "fov", "near", "far"):
                if k in msg:
                    state["cam"][k] = msg[k]
        elif cmd == "frame":
            if state.get("frame_delay"):
                time.sleep(state["frame_delay"])
            t0 = time.time()
            w, h = int(msg.get("w", 640)), int(msg.get("h", 360))
            state["w"], state["h"] = w, h
            state["frame"] += 1
            buf = shm.publish(render(state["cam"], w, h, bool(msg.get("linear", 0))), w, h, 0.0)
            ms = (time.time() - t0) * 1000
            reply.update(shm=shm.name, buf=buf, w=w, h=h, seq=shm.seq, ms=ms, frame=state["frame"])
        elif cmd == "object.put":
            try:
                subs = read_mesh_payload(data or b"")
            except (ValueError, Exception) as e:                # noqa: BLE001
                reply = {"id": rid, "ok": False, "error": "object.put: %s" % e}
            else:
                state["objects"][msg.get("oid")] = [(s[0], len(s[2]), len(s[5])) for s in subs]
        elif cmd == "object.remove":
            state["objects"].pop(msg.get("oid"), None)
        elif cmd == "scene.clear":
            state["objects"].clear()
        elif cmd == "quit":
            conn.sendall((json.dumps(reply) + "\n").encode())
            sys.exit(0)
        elif cmd == "light.put":
            state.setdefault("lights", {})[msg.get("lid")] = msg
        elif cmd == "light.remove":
            state.setdefault("lights", {}).pop(msg.get("lid"), None)
        elif cmd == "sun":
            state["sun"] = None if msg.get("off") else msg
        elif cmd == "env":
            state["env"] = msg
        elif cmd in ("object.xform", "rescan"):
            pass
        else:
            reply = {"id": rid, "ok": False, "error": "unknown cmd '%s'" % cmd}
        if rid is not None:
            conn.sendall((json.dumps(reply) + "\n").encode())


def new_state(levels=("maps/fake.map",)):
    return {"level": "", "frame": 0, "w": 0, "h": 0, "objects": {}, "levels": list(levels),
            "cam": {"pos": [0, 2, 5], "dir": [0, 0, -1], "up": [0, 1, 0], "fov": 60.0}}


def _accept_loop(srv, shm, state):
    while True:
        try:
            conn, _ = srv.accept()
        except OSError:
            return                                           # socket closed (stop)
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        try:
            serve(conn, shm, state)
        except (ConnectionError, OSError, SystemExit):
            pass
        finally:
            conn.close()


def start(port=0):
    """A host in a thread of this process (tests). Returns (port, state, stop); state["log"] - every command."""
    import threading
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(4)
    port = srv.getsockname()[1]
    shm = Shm("hpb_test_%d" % port)
    state = new_state()
    state["log"] = []
    threading.Thread(target=_accept_loop, args=(srv, shm, state), daemon=True).start()

    def stop():
        srv.close()
    return port, state, stop


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=47011)
    a = ap.parse_args()
    shm = Shm("hpb_%d" % a.port)
    state = new_state()
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", a.port))
    srv.listen(1)
    print("fake HPB host on 127.0.0.1:%d" % a.port, flush=True)
    _accept_loop(srv, shm, state)


if __name__ == "__main__":
    main()
