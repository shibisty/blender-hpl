"""Session with a host: start the engine process, connect, load a map, frames in the background.

Networking and waiting run in a worker thread; GPU textures are created only in Blender's main thread (poll_frame).
Without bpy: checked outside Blender.
"""
import os
import subprocess
import threading
import time

from . import client


def _print_log(msg):
    print("HPL:", msg)


log = _print_log        # engine.py swaps in the add-on log (runtime\<exhibit>\hpb_addon.log); tests - without bpy


# exhibits of the museum: engine family, host program, game, renderer
EXHIBITS = {
    "hpl1": {"family": "hpl1", "exe": "hplBridge.exe", "game": "Penumbra: Overture", "renderer": "hpl1"},
    "hpl2-tdd": {"family": "hpl2", "exe": "hplBridge.exe", "game": "Amnesia: The Dark Descent", "renderer": "deferred"},
    "hpl2-amfp": {"family": "hpl2", "exe": "hplBridge.exe", "game": "Amnesia: A Machine for Pigs", "renderer": "deferred"},
}


class HostConfig:
    """What to start and how. Filled from the add-on preferences and the scene settings (prefs.py / props.py)."""

    def __init__(self):
        self.profile = "hpl2-tdd"
        self.mode = "launch"          # launch - start the host; attach - connect to a running one
        self.exe = ""                 # runtime\<exhibit>\bin\hplBridge.exe
        self.game_root = ""           # the game folder (resources.cfg): the host runs there
        self.data_dir = ""            # scene files written by the add-on (.mat, textures): a resource folder
        self.log_file = ""
        self.port = 47011
        self.run_port = 0             # actual port of the started host (not part of key)
        self.screen = (1920, 1080)    # host window = largest frame (renderer buffers are made at this size)
        self.level = ""               # map of the game ("" - empty stand-in world)
        self.show_window = False
        self.extra_args = ""
        self.options = {}             # renderer options fixed at start (SSAO, edge smooth, shadow and parallax quality)

    def key(self):
        return (self.profile, self.mode, self.exe, self.game_root, self.data_dir, self.port, tuple(self.screen),
                self.show_window, self.extra_args, tuple(sorted(self.options.items())))


def _free_port(start):
    """First free port from start: never attach by mistake to a host left from a previous run."""
    import socket
    for port in range(start, start + 200):
        s = socket.socket()
        try:
            s.bind(("127.0.0.1", port))
            return port
        except OSError:
            continue
        finally:
            s.close()
    raise client.HpbError("no free port from %d", start)


def host_command(cfg, port):
    """(arguments, working folder) to start the host; checks the files. Without starting - for tests.

    The host runs in the game folder (its resources.cfg lists the game's resource folders) and adds the
    add-on's scene folder (-hpb_data) as one more resource folder."""
    if cfg.profile not in EXHIBITS:
        raise client.HpbError("exhibit %s is not supported", cfg.profile)
    if not cfg.exe or not os.path.isfile(cfg.exe):
        raise client.HpbError("host executable not found: %s (run build.bat)", cfg.exe or "-")
    if not cfg.game_root or not os.path.isfile(os.path.join(cfg.game_root, "resources.cfg")):
        raise client.HpbError("no resources.cfg in the game folder: %s", cfg.game_root or "-")
    if not cfg.data_dir:
        raise client.HpbError("no scene folder")
    args = [cfg.exe, "-hpb_port", str(port), "-hpb_data", os.path.abspath(cfg.data_dir),
            "-hpb_w", str(int(cfg.screen[0])), "-hpb_h", str(int(cfg.screen[1]))]
    if cfg.log_file:
        args += ["-hpb_log", os.path.abspath(cfg.log_file)]
    for k, v in sorted(cfg.options.items()):
        args += ["-hpb_" + k, str(int(v))]
    if cfg.show_window:
        args.append("-hpb_show")
    if cfg.extra_args.strip():
        args += cfg.extra_args.split()
    return args, cfg.game_root


def _launch_host(cfg):
    cfg.run_port = _free_port(cfg.port)
    args, cwd = host_command(cfg, cfg.run_port)
    os.makedirs(cfg.data_dir, exist_ok=True)
    flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    log("host: %s (cwd %s)" % (" ".join(args), cwd))
    return subprocess.Popen(args, cwd=cwd, creationflags=flags)


class Session:
    STOPPED, STARTING, LOADING, READY, ERROR = "stopped", "starting", "loading", "ready", "error"

    def __init__(self, cfg):
        self.cfg = cfg
        self.state = self.STOPPED
        self.message = ""
        self.msg = ("", ())
        self.info = {}                # hello reply
        self.loaded_level = ""        # map loaded by the host
        self.process = None
        self.cli = None
        self._lock = threading.Lock()
        self._frame_lock = threading.Lock()
        self._wake = threading.Event()
        self._stop = False
        self._thread = None
        # view request (main thread -> worker)
        self._want = None             # dict(w, h, cam, settle)
        self._want_rev = 0
        self._busy_until = 0.0
        # ready frame (worker -> main thread)
        self._frame = None            # (w, h, memoryview, reply)
        self._frame_rev = 0
        self._consumed = True
        self.on_frame = None          # called from the worker thread when a frame is ready
        self._still = False
        self._level_pending = None

    # --- control

    def start(self):
        if self._thread:
            return
        self._stop = False
        self._set(self.STARTING, "starting host…")
        self._thread = threading.Thread(target=self._run, name="hpb-session", daemon=True)
        self._thread.start()

    def stop(self):
        self._stop = True
        self._wake.set()
        cli = self.cli
        if cli is not None:
            try:
                if self.cfg.mode == "launch":
                    cli.request("quit", timeout=2.0)
            except Exception:
                pass
            cli.close()
        if self._thread:
            self._thread.join(3.0)
        self._thread = None
        if self.process is not None and self.process.poll() is None:
            try:
                self.process.wait(5.0)
            except subprocess.TimeoutExpired:
                self.process.kill()
        self.process = None
        self.cli = None
        self.state = self.STOPPED

    def alive(self):
        return self._thread is not None and self.state not in (self.STOPPED, self.ERROR)

    # --- main thread

    def request_view(self, w, h, cam, settle=1):
        """Request a frame with camera cam (dict pos/dir/up/fov/near/far in HPL space)."""
        want = {"w": int(w), "h": int(h), "cam": cam, "settle": settle}
        with self._lock:
            if want != self._want:
                self._want = want
                self._want_rev += 1
                self._busy_until = time.time() + 0.5
        self._wake.set()

    def invalidate(self):
        """The scene changed (not the camera): request new frames."""
        with self._lock:
            self._want_rev += 1
            self._busy_until = time.time() + 0.5
        self._wake.set()

    def poll_frame(self):
        """New frame (w, h, memoryview float32 RGBA) or None. The caller must call release_frame()."""
        with self._lock:
            if self._frame is None or self._consumed:
                return None
            return self._frame[:3]

    def release_frame(self):
        with self._lock:
            self._consumed = True
        self._wake.set()

    def call(self, cmd, **fields):
        """Synchronous command from the main thread (UI buttons)."""
        if not self.cli:
            raise client.HpbError("no connection to the host")
        return self.cli.request(cmd, **fields)

    # --- worker thread

    def _set(self, state, fmt="", *args):
        """message - English text (log); msg - (msgid, args) to translate in the UI (i18n.session_text)."""
        self.msg = (str(fmt), args)
        self.state = state
        self.message = (fmt % args) if args else str(fmt)

    def _run(self):
        try:
            if self.cfg.mode == "launch":
                self.process = _launch_host(self.cfg)
            self._set(self.STARTING, "connecting…")
            self.cli = client.connect(self.cfg.run_port or self.cfg.port, wait=180.0, process=self.process)
            self.info = self.cli.hello()
            if self.cfg.level != self.info.get("level", ""):
                self._load_level(self.cfg.level)
            else:
                self.loaded_level = self.info.get("level", "")
            self._set(self.READY, "")
            self._loop()
        except Exception as e:      # noqa: BLE001 - any error is shown in the UI
            if not self._stop:
                if isinstance(e, client.HpbError):
                    self._set(self.ERROR, e.fmt, *e.fargs)
                else:
                    self._set(self.ERROR, "%s", str(e))
                try:
                    log("host: error: %s" % e)
                except Exception:   # noqa: BLE001
                    pass

    def _load_level(self, level):
        if level:
            self._set(self.LOADING, "loading map %s…", level)
        self.cli.request("stage", level=level, timeout=600.0)     # the host replies when the map is loaded
        with self._lock:
            self._busy_until = time.time() + 0.5
        self.loaded_level = level
        self._set(self.READY, "")

    def set_level(self, level):
        """Change the map without restarting the host."""
        self.cfg.level = level
        if level:
            self._set(self.LOADING, "loading map %s…", level)
        with self._lock:
            self._level_pending = level if level else "\0"
        self._wake.set()

    def _loop(self):
        sent_rev = -1
        while not self._stop:
            self._wake.wait(0.1)
            self._wake.clear()
            if self.process is not None and self.process.poll() is not None:
                raise client.HpbError("the host exited (code %s)", self.process.returncode)
            with self._lock:
                want, rev, busy = self._want, self._want_rev, time.time() < self._busy_until
                consumed = self._consumed
                level, self._level_pending = self._level_pending, None
            if level is not None:
                with self._frame_lock:
                    self._load_level("" if level == "\0" else level)
                if self.on_level:
                    self.on_level()
                continue
            if want is None or not consumed or self._still:
                continue
            if rev == sent_rev and not busy:
                continue
            with self._frame_lock:                   # viewport and F12 frames do not interleave
                if self._still:
                    continue
                self.cli.send("camera", **want["cam"])
                w, h, mv, reply = self.cli.frame(want["w"], want["h"], settle=want["settle"])
            with self._lock:
                self._frame = (w, h, mv, reply)
                self._frame_rev += 1
                self._consumed = False
            sent_rev = rev
            cb = self.on_frame
            if cb:
                cb()

    on_level = None                   # called from the worker thread after a map change (scene must be resent)

    # --- F12 frame (synchronous, in Blender's render thread)

    def render_still(self, w, h, cam, settle=8):
        """Frame for F12 through the same connection (the host serves one client). Returns (w, h, bytes)."""
        if not self.cli or self.state != self.READY:
            raise client.HpbError("host not ready: %s", self.message or self.state)
        self._still = True
        try:
            with self._frame_lock:
                self.cli.send("camera", **cam)
                fw, fh, mv, _ = self.cli.frame(w, h, settle=settle, timeout=300.0)
                data = bytes(mv)
                del mv
                return fw, fh, data
        finally:
            self._still = False
            with self._lock:
                self._busy_until = time.time() + 0.5     # viewport: restore its camera and size
            self._wake.set()
