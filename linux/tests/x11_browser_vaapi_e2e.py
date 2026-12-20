#!/usr/bin/env python3
"""End-to-end verification: X11/XFCE4 -> VA-API hardware encoder -> TailRTC -> Chromium WebRTC.

Reuses tests/e2e/smoke/{cdp.py,web_harness.py}. Skips cleanly when /dev/dri/renderD128
or Chromium is unavailable unless TR_REQUIRE_HW_E2E=1.
"""

from __future__ import annotations

import argparse
import ctypes
import http.client
import json
import os
import secrets
import select
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "tests"))

from e2e.smoke.cdp import CDPClient  # noqa: E402
from e2e.smoke.web_harness import Diagnostics, find_chrome, launch_chrome  # noqa: E402

CW_BACK_PIXEL = 1 << 1
CW_OVERRIDE_REDIRECT = 1 << 9
INPUT_OUTPUT = 1
COPY_FROM_PARENT = 0


class XSetWindowAttributes(ctypes.Structure):
    _fields_ = [
        ("background_pixmap", ctypes.c_ulong),
        ("background_pixel", ctypes.c_ulong),
        ("border_pixmap", ctypes.c_ulong),
        ("border_pixel", ctypes.c_ulong),
        ("bit_gravity", ctypes.c_int),
        ("win_gravity", ctypes.c_int),
        ("backing_store", ctypes.c_int),
        ("backing_planes", ctypes.c_ulong),
        ("backing_pixel", ctypes.c_ulong),
        ("save_under", ctypes.c_int),
        ("event_mask", ctypes.c_long),
        ("do_not_propagate_mask", ctypes.c_long),
        ("override_redirect", ctypes.c_int),
        ("colormap", ctypes.c_ulong),
        ("cursor", ctypes.c_ulong),
    ]


class ColorWindow:
    """Override-redirect solid color X11 window via ctypes libX11.so.6 (no extra deps)."""

    def __init__(self, display_name: str, rgb: int) -> None:
        lib = ctypes.CDLL("libX11.so.6")
        lib.XOpenDisplay.argtypes = [ctypes.c_char_p]
        lib.XOpenDisplay.restype = ctypes.c_void_p
        lib.XDefaultScreen.argtypes = [ctypes.c_void_p]
        lib.XDefaultScreen.restype = ctypes.c_int
        lib.XRootWindow.argtypes = [ctypes.c_void_p, ctypes.c_int]
        lib.XRootWindow.restype = ctypes.c_ulong
        lib.XDisplayWidth.argtypes = [ctypes.c_void_p, ctypes.c_int]
        lib.XDisplayWidth.restype = ctypes.c_int
        lib.XDisplayHeight.argtypes = [ctypes.c_void_p, ctypes.c_int]
        lib.XDisplayHeight.restype = ctypes.c_int
        lib.XCreateWindow.argtypes = [
            ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int,
            ctypes.c_uint, ctypes.c_uint, ctypes.c_uint, ctypes.c_int,
            ctypes.c_uint, ctypes.c_void_p, ctypes.c_ulong,
            ctypes.POINTER(XSetWindowAttributes),
        ]
        lib.XCreateWindow.restype = ctypes.c_ulong
        lib.XMapWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        lib.XRaiseWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        lib.XSetWindowBackground.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong]
        lib.XClearWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        lib.XFlush.argtypes = [ctypes.c_void_p]
        lib.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
        lib.XDestroyWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        lib.XCloseDisplay.argtypes = [ctypes.c_void_p]

        self._lib = lib
        self._dpy = lib.XOpenDisplay(display_name.encode("utf-8"))
        if not self._dpy:
            raise RuntimeError(f"XOpenDisplay({display_name}) failed")
        scr = lib.XDefaultScreen(self._dpy)
        root = lib.XRootWindow(self._dpy, scr)
        w = lib.XDisplayWidth(self._dpy, scr)
        h = lib.XDisplayHeight(self._dpy, scr)
        attrs = XSetWindowAttributes()
        attrs.background_pixel = rgb
        attrs.override_redirect = 1
        self._win = lib.XCreateWindow(
            self._dpy, root, 0, 0, w, h, 0, COPY_FROM_PARENT,
            INPUT_OUTPUT, None, CW_BACK_PIXEL | CW_OVERRIDE_REDIRECT, ctypes.byref(attrs),
        )
        if not self._win:
            lib.XCloseDisplay(self._dpy)
            self._dpy = None
            raise RuntimeError("XCreateWindow failed")
        lib.XMapWindow(self._dpy, self._win)
        lib.XRaiseWindow(self._dpy, self._win)
        lib.XSync(self._dpy, 0)

    def set_color(self, rgb: int) -> None:
        self._lib.XSetWindowBackground(self._dpy, self._win, rgb)
        self._lib.XClearWindow(self._dpy, self._win)
        self._lib.XRaiseWindow(self._dpy, self._win)
        self._lib.XSync(self._dpy, 0)

    def close(self) -> None:
        if self._dpy:
            if self._win:
                self._lib.XDestroyWindow(self._dpy, self._win)
                self._win = 0
            self._lib.XCloseDisplay(self._dpy)
            self._dpy = None


def require_hw_e2e() -> bool:
    val = os.environ.get("TR_REQUIRE_HW_E2E", "")
    return bool(val) and val != "0"


def pick_free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def http_json(
    port: int,
    method: str,
    path: str,
    *,
    headers: dict[str, str] | None = None,
    body: dict[str, Any] | None = None,
    timeout: float = 5.0,
) -> tuple[int, str]:
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout)
    try:
        hdrs = dict(headers or {})
        raw: bytes | None = None
        if body is not None:
            raw = json.dumps(body).encode("utf-8")
            hdrs.setdefault("Content-Type", "application/json")
        conn.request(method, path, body=raw, headers=hdrs)
        resp = conn.getresponse()
        data = resp.read().decode("utf-8", errors="replace")
        return resp.status, data
    finally:
        conn.close()


def wait_for_x11(display: str, timeout: float = 5.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        rc = subprocess.call(
            ["xdpyinfo", "-display", display],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        if rc == 0:
            return
        time.sleep(0.1)
    raise RuntimeError(f"Xvfb {display} did not become ready")


def list_shm_ids() -> set[int]:
    try:
        out = subprocess.check_output(["ipcs", "-m"], text=True, stderr=subprocess.DEVNULL)
    except (OSError, subprocess.CalledProcessError):
        return set()
    ids: set[int] = set()
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[1].isdigit():
            ids.add(int(parts[1]))
    return ids


def terminate_proc(proc: subprocess.Popen[Any] | None, name: str, timeout: float = 8.0) -> int:
    if proc is None:
        return 0
    if proc.poll() is not None:
        return proc.returncode
    try:
        proc.send_signal(signal.SIGTERM)
        return proc.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait(timeout=5.0)
        raise RuntimeError(f"{name} did not exit cleanly on SIGTERM")


def sample_video_rgb(cdp: CDPClient, sid: str) -> dict[str, Any]:
    expr = """
    (() => {
      const v = document.getElementById('screen');
      if (!v || !v.videoWidth || !v.videoHeight) return { ready: false };
      const c = document.createElement('canvas');
      c.width = 32;
      c.height = 18;
      const ctx = c.getContext('2d', { willReadFrequently: true });
      ctx.drawImage(v, 0, 0, 32, 18);
      const px = ctx.getImageData(16, 9, 1, 1).data;
      const q = v.getVideoPlaybackQuality ? v.getVideoPlaybackQuality() : null;
      return {
        ready: true,
        w: v.videoWidth,
        h: v.videoHeight,
        r: px[0], g: px[1], b: px[2], a: px[3],
        totalVideoFrames: q ? q.totalVideoFrames : -1,
      };
    })()
    """
    return cdp.evaluate(expr, sid, await_promise=False) or {"ready": False}


def read_rtc_stats(cdp: CDPClient, sid: str) -> dict[str, Any]:
    expr = """
    (async () => {
      const pcs = window.__trE2ePcs || [];
      let best = { pcCount: pcs.length, framesDecoded: 0, width: 0, height: 0, codec: '', decoder: '', state: '' };
      for (const pc of pcs) {
        best.state = pc.connectionState || best.state;
        const stats = await pc.getStats();
        const codecs = new Map();
        stats.forEach((r) => {
          if (r.type === 'codec') codecs.set(r.id, r.mimeType || '');
        });
        stats.forEach((r) => {
          if (r.type === 'inbound-rtp' && r.kind === 'video') {
            if ((r.framesDecoded || 0) >= best.framesDecoded) {
              best.framesDecoded = r.framesDecoded || 0;
              best.width = r.frameWidth || 0;
              best.height = r.frameHeight || 0;
              best.decoder = r.decoderImplementation || '';
              best.codec = codecs.get(r.codecId) || '';
              best.bytesReceived = r.bytesReceived || 0;
            }
          }
        });
      }
      return best;
    })()
    """
    return cdp.evaluate(expr, sid, await_promise=True) or {}


def wait_for_video_color(
    cdp: CDPClient,
    sid: str,
    label: str,
    pred: Any,
    timeout: float = 10.0,
) -> dict[str, Any]:
    deadline = time.monotonic() + timeout
    last: dict[str, Any] = {}
    while time.monotonic() < deadline:
        last = sample_video_rgb(cdp, sid)
        if last.get("ready") and pred(last):
            return last
        time.sleep(0.15)
    raise AssertionError(f"Timed out waiting for video color {label}; last sample={last}")


def check_spoofed_proxy_rejected(host_bin: Path, web_dir: Path, env: dict[str, str], log_dir: Path) -> None:
    port = pick_free_port()
    log_path = log_dir / "spoof-host.log"
    with log_path.open("wb") as log_f:
        proc = subprocess.Popen(
            [str(host_bin), "up", "--no-serve", "--port", str(port), "--web-dir", str(web_dir), "--backend", "x11"],
            env=env,
            stdin=subprocess.DEVNULL,
            stdout=log_f,
            stderr=subprocess.STDOUT,
        )
        try:
            deadline = time.monotonic() + 5.0
            ready = False
            while time.monotonic() < deadline:
                if proc.poll() is not None:
                    raise RuntimeError(f"Default-mode host exited early: {log_path.read_text(errors='replace')}")
                try:
                    code, _ = http_json(
                        port,
                        "GET",
                        "/api/status",
                        headers={"Host": "fake.ts.net:7443", "X-Forwarded-For": "100.64.0.1"},
                        timeout=1.0,
                    )
                    if code == 403:
                        ready = True
                        break
                    raise AssertionError(f"Expected 403 for spoofed loopback proxy, got HTTP {code}")
                except OSError:
                    time.sleep(0.1)
            if not ready:
                raise TimeoutError("Default-mode host did not accept HTTP connection")
            print(f"    spoofed loopback proxy security check PASS: HTTP 403")
        finally:
            rc = terminate_proc(proc, "spoof-check host")
            if rc != 0:
                raise RuntimeError(f"spoof-check host exited with rc={rc}: {log_path.read_text(errors='replace')}")


def start_xvfb(base_env: dict[str, str], tmp_root: Path) -> tuple[subprocess.Popen[bytes], str, Path]:
    xauth_file = tmp_root / "Xauthority"
    xauth_file.touch(mode=0o600)
    xauth_file.chmod(0o600)
    cookie = subprocess.check_output(["mcookie"], text=True).strip()
    r_fd, w_fd = os.pipe()
    try:
        with (tmp_root / "xvfb.log").open("wb") as xvfb_log:
            proc = subprocess.Popen(
                [
                    "Xvfb", "-displayfd", str(w_fd), "-screen", "0", "1280x720x24",
                    "-nolisten", "tcp", "-auth", str(xauth_file),
                    "+extension", "RANDR", "+extension", "XFIXES",
                    "+extension", "DAMAGE", "+extension", "XTEST", "+extension", "MIT-SHM",
                ],
                env=base_env,
                stdin=subprocess.DEVNULL,
                stdout=xvfb_log,
                stderr=subprocess.STDOUT,
                pass_fds=(w_fd,),
            )
    finally:
        os.close(w_fd)

    raw = b""
    deadline = time.monotonic() + 5.0
    try:
        while time.monotonic() < deadline and b"\n" not in raw:
            ready, _, _ = select.select([r_fd], [], [], 0.2)
            if ready:
                chunk = os.read(r_fd, 64)
                if not chunk:
                    break
                raw += chunk
            elif proc.poll() is not None:
                break
    finally:
        os.close(r_fd)

    num = raw.decode("ascii", errors="replace").strip()
    if not num.isdigit():
        try:
            terminate_proc(proc, "Xvfb")
        except Exception:
            pass
        raise RuntimeError(f"Xvfb failed to report displayfd: {(tmp_root / 'xvfb.log').read_text(errors='replace')}")

    display = f":{num}"
    subprocess.run(
        ["xauth", "-f", str(xauth_file)],
        input=f"add {display} . {cookie}\n",
        text=True,
        check=True,
    )
    return proc, display, xauth_file


def spawn_secret_clipboard_owner(env: dict[str, str], secret_text: str) -> subprocess.Popen[str]:
    """Run a tiny X11 CLIPBOARD owner advertising x-kde-passwordManagerHint."""
    script = r"""
import ctypes, os, signal, sys

secret = sys.argv[1].encode("utf-8")
lib = ctypes.CDLL("libX11.so.6")
lib.XOpenDisplay.argtypes = [ctypes.c_char_p]
lib.XOpenDisplay.restype = ctypes.c_void_p
lib.XDefaultScreen.argtypes = [ctypes.c_void_p]
lib.XRootWindow.argtypes = [ctypes.c_void_p, ctypes.c_int]
lib.XRootWindow.restype = ctypes.c_ulong
lib.XCreateSimpleWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int,
                                    ctypes.c_uint, ctypes.c_uint, ctypes.c_uint, ctypes.c_ulong, ctypes.c_ulong]
lib.XCreateSimpleWindow.restype = ctypes.c_ulong
lib.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
lib.XInternAtom.restype = ctypes.c_ulong
lib.XSetSelectionOwner.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
lib.XGetSelectionOwner.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
lib.XGetSelectionOwner.restype = ctypes.c_ulong
lib.XFlush.argtypes = [ctypes.c_void_p]
lib.XNextEvent.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
lib.XChangeProperty.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong,
                                ctypes.c_int, ctypes.c_int, ctypes.c_void_p, ctypes.c_int]
lib.XSendEvent.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_long, ctypes.c_void_p]

class XSelectionRequestEvent(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send_event", ctypes.c_int),
        ("display", ctypes.c_void_p), ("owner", ctypes.c_ulong), ("requestor", ctypes.c_ulong),
        ("selection", ctypes.c_ulong), ("target", ctypes.c_ulong), ("property", ctypes.c_ulong),
        ("time", ctypes.c_ulong),
    ]

class XSelectionEvent(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send_event", ctypes.c_int),
        ("display", ctypes.c_void_p), ("requestor", ctypes.c_ulong), ("selection", ctypes.c_ulong),
        ("target", ctypes.c_ulong), ("property", ctypes.c_ulong), ("time", ctypes.c_ulong),
    ]

class XEvent(ctypes.Union):
    _fields_ = [("type", ctypes.c_int), ("xselectionrequest", XSelectionRequestEvent),
                ("xselection", XSelectionEvent), ("pad", ctypes.c_long * 24)]

dpy = lib.XOpenDisplay(None)
assert dpy
root = lib.XRootWindow(dpy, lib.XDefaultScreen(dpy))
win = lib.XCreateSimpleWindow(dpy, root, 0, 0, 1, 1, 0, 0, 0)
a_clip = lib.XInternAtom(dpy, b"CLIPBOARD", 0)
a_targets = lib.XInternAtom(dpy, b"TARGETS", 0)
a_ts = lib.XInternAtom(dpy, b"TIMESTAMP", 0)
a_utf8 = lib.XInternAtom(dpy, b"UTF8_STRING", 0)
a_hint = lib.XInternAtom(dpy, b"x-kde-passwordManagerHint", 0)
a_atom = 4
a_integer = 19

lib.XSetSelectionOwner(dpy, a_clip, win, 0)
lib.XFlush(dpy)
assert lib.XGetSelectionOwner(dpy, a_clip) == win
print("READY", flush=True)

ev = XEvent()
while True:
    lib.XNextEvent(dpy, ctypes.byref(ev))
    if ev.type != 30:  # SelectionRequest
        continue
    req = ev.xselectionrequest
    prop = req.property if req.property else req.target
    out_prop = 0
    if req.target == a_targets:
        arr = (ctypes.c_ulong * 4)(a_targets, a_ts, a_utf8, a_hint)
        lib.XChangeProperty(dpy, req.requestor, prop, a_atom, 32, 0, arr, 4)
        out_prop = prop
    elif req.target == a_ts:
        ts = (ctypes.c_ulong * 1)(4242)
        lib.XChangeProperty(dpy, req.requestor, prop, a_integer, 32, 0, ts, 1)
        out_prop = prop
    elif req.target == a_utf8:
        buf = ctypes.create_string_buffer(secret, len(secret))
        lib.XChangeProperty(dpy, req.requestor, prop, a_utf8, 8, 0, buf, len(secret))
        out_prop = prop
    resp = XEvent()
    resp.xselection.type = 31  # SelectionNotify
    resp.xselection.display = dpy
    resp.xselection.requestor = req.requestor
    resp.xselection.selection = req.selection
    resp.xselection.target = req.target
    resp.xselection.property = out_prop
    resp.xselection.time = req.time
    lib.XSendEvent(dpy, req.requestor, 0, 0, ctypes.byref(resp))
    lib.XFlush(dpy)
"""
    proc = subprocess.Popen(
        [sys.executable, "-c", script, secret_text],
        env=env,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    assert proc.stdout is not None
    line = proc.stdout.readline().strip()
    if line != "READY":
        err = proc.stderr.read() if proc.stderr else ""
        terminate_proc(proc, "secret-clip-owner")
        raise RuntimeError(f"secret clipboard owner failed: line={line!r} err={err}")
    return proc


def run_e2e(host_bin: Path, web_dir: Path) -> None:
    render_node = Path("/dev/dri/renderD128")
    if not render_node.exists() or not os.access(render_node, os.R_OK | os.W_OK):
        msg = "SKIP: /dev/dri/renderD128 unavailable or not rw"
        if require_hw_e2e():
            raise RuntimeError(f"FAIL (TR_REQUIRE_HW_E2E=1): {msg}")
        print(msg)
        return

    try:
        chrome_path = find_chrome()
    except FileNotFoundError as exc:
        if require_hw_e2e():
            raise RuntimeError(f"FAIL (TR_REQUIRE_HW_E2E=1): {exc}") from exc
        print(f"SKIP: {exc}")
        return

    tmp_root = Path(tempfile.mkdtemp(prefix="tr-hw-e2e-"))
    xvfb_proc: subprocess.Popen[bytes] | None = None
    dbus_proc: subprocess.Popen[bytes] | None = None
    host_proc: subprocess.Popen[bytes] | None = None
    chrome_proc: subprocess.Popen[bytes] | None = None
    secret_owner_proc: subprocess.Popen[str] | None = None
    cdp: CDPClient | None = None
    color_win: ColorWindow | None = None
    shm_before = list_shm_ids()

    try:
        cfg_dir = tmp_root / "config"
        state_dir = tmp_root / "state"
        cache_dir = tmp_root / "cache"
        run_dir = tmp_root / "run"
        chrome_dir = tmp_root / "chrome"
        for d in (cfg_dir, state_dir, cache_dir, run_dir, chrome_dir):
            d.mkdir(parents=True, exist_ok=True)
        run_dir.chmod(0o700)

        base_env = os.environ.copy()
        base_env.update({
            "HOME": str(tmp_root / "home"),
            "XDG_CONFIG_HOME": str(cfg_dir),
            "XDG_STATE_HOME": str(state_dir),
            "XDG_CACHE_HOME": str(cache_dir),
            "XDG_RUNTIME_DIR": str(run_dir),
            "TAILREMOTE_SETTINGS_PATH": str(cfg_dir / "settings.json"),
            "XDG_SESSION_TYPE": "x11",
            "XDG_CURRENT_DESKTOP": "XFCE",
            "TAILREMOTE_BACKEND": "wayland",  # Ensure CLI --backend x11 overrides env
        })
        Path(base_env["HOME"]).mkdir(parents=True, exist_ok=True)
        base_env.pop("WAYLAND_DISPLAY", None)
        base_env.pop("HYPRLAND_INSTANCE_SIGNATURE", None)

        print("==> Starting Xvfb (dynamic -displayfd + xauth) + D-Bus + xfwm4 + xfce4-panel")
        xvfb_proc, display, xauth_file = start_xvfb(base_env, tmp_root)
        base_env["DISPLAY"] = display
        base_env["XAUTHORITY"] = str(xauth_file)
        os.environ["XAUTHORITY"] = str(xauth_file)
        wait_for_x11(display)

        # Start a session D-Bus + xfwm4 + xfce4-panel and capture DBUS_SESSION_BUS_ADDRESS.
        dbus_script = (
            "xfwm4 --display=\"$DISPLAY\" --compositor=off >\"$1/xfwm4.log\" 2>&1 & "
            "WP=$!; "
            "xfce4-panel --display=\"$DISPLAY\" --disable-wm-check >\"$1/panel.log\" 2>&1 & "
            "PP=$!; "
            "trap 'kill $PP $WP 2>/dev/null || true; wait $PP $WP 2>/dev/null || true' EXIT TERM INT; "
            "printf 'DBUS=%s\\n' \"$DBUS_SESSION_BUS_ADDRESS\"; "
            "wait $WP"
        )
        dbus_proc = subprocess.Popen(
            ["dbus-run-session", "--", "bash", "-c", dbus_script, "_", str(tmp_root)],
            env=base_env,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
        )
        assert dbus_proc.stdout is not None
        dbus_line = dbus_proc.stdout.readline().strip()
        if dbus_line.startswith("DBUS="):
            base_env["DBUS_SESSION_BUS_ADDRESS"] = dbus_line[5:]
        time.sleep(1.0)

        # Paint solid RED before browser connects so initial frames are deterministic.
        color_win = ColorWindow(display, 0xFF0000)

        # Security negative check on default (non-direct) mode before main streaming session.
        check_spoofed_proxy_rejected(host_bin, web_dir, base_env, tmp_root)

        port = pick_free_port()
        token = secrets.token_hex(16)
        origin = f"http://127.0.0.1:{port}"
        auth_headers = {"Cookie": f"tr_auth={token}", "Origin": origin}
        host_log = tmp_root / "host.log"

        print(f"==> Starting tailremote up --direct --port {port} --backend x11")
        with host_log.open("wb") as hf:
            host_proc = subprocess.Popen(
                [
                    str(host_bin), "up", "--direct", "--no-serve",
                    "--port", str(port), "--token", token,
                    "--web-dir", str(web_dir), "--backend", "x11",
                ],
                env=base_env,
                stdin=subprocess.DEVNULL,
                stdout=hf,
                stderr=subprocess.STDOUT,
            )

        status: dict[str, Any] = {}
        deadline = time.monotonic() + 8.0
        while time.monotonic() < deadline:
            if host_proc.poll() is not None:
                raise RuntimeError(f"tailremote exited early:\n{host_log.read_text(errors='replace')}")
            try:
                code, raw = http_json(port, "GET", "/api/status", headers=auth_headers, timeout=1.0)
                if code == 200:
                    status = json.loads(raw)
                    break
            except OSError:
                pass
            time.sleep(0.1)

        if not status:
            raise TimeoutError(f"/api/status did not respond:\n{host_log.read_text(errors='replace')}")

        codecs = status.get("codecs") or []
        displays = status.get("displays") or []
        assert "H264" in codecs, f"Expected H264 in codecs, got {codecs}"
        assert "H265" in codecs, f"Expected H265 in codecs, got {codecs}"
        assert len(displays) >= 1, f"Expected non-empty displays, got {displays}"
        assert status.get("screenRecording") is True, status
        assert status.get("virtualDisplays") is False, status
        assert status.get("virtualDisplayDriverInstalled") is False, status
        print(f"    /api/status PASS: codecs={codecs} displays={len(displays)} virtualDisplays=False")

        # Launch Chromium 159 via shared web_harness.
        print(f"==> Launching Chromium ({chrome_path})")
        chrome_proc, ws_url = launch_chrome(chrome_path, chrome_dir)
        cdp = CDPClient(ws_url, timeout=20.0)
        diag = Diagnostics()
        cdp.on_event(diag.handle_event)

        tid = cdp.call("Target.createTarget", {"url": "about:blank"})["targetId"]
        sid = cdp.call("Target.attachToTarget", {"targetId": tid, "flatten": True})["sessionId"]
        cdp.call("Page.enable", session_id=sid)
        cdp.call("Runtime.enable", session_id=sid)
        cdp.call("Network.enable", session_id=sid)
        cdp.call(
            "Page.addScriptToEvaluateOnNewDocument",
            {
                "source": (
                    "window.__trE2ePcs = [];"
                    "window.__trE2eDcMsgs = [];"
                    "function __trHookDc(ch) {"
                    "  if (!ch || ch.__trHooked) return;"
                    "  ch.__trHooked = true;"
                    "  ch.addEventListener('message', (ev) => {"
                    "    if (typeof ev.data === 'string') window.__trE2eDcMsgs.push(ev.data);"
                    "  });"
                    "}"
                    "const _OrigPC = window.RTCPeerConnection;"
                    "window.RTCPeerConnection = function(...args) {"
                    "  const pc = new _OrigPC(...args);"
                    "  const _origCreateDc = pc.createDataChannel.bind(pc);"
                    "  pc.createDataChannel = function(...dargs) {"
                    "    const ch = _origCreateDc(...dargs);"
                    "    __trHookDc(ch);"
                    "    return ch;"
                    "  };"
                    "  pc.addEventListener('datachannel', (ev) => __trHookDc(ev.channel));"
                    "  window.__trE2ePcs.push(pc);"
                    "  return pc;"
                    "};"
                    "window.RTCPeerConnection.prototype = _OrigPC.prototype;"
                    "Object.setPrototypeOf(window.RTCPeerConnection, _OrigPC);"
                )
            },
            session_id=sid,
        )

        url = f"{origin}/?token={token}"
        print(f"==> Navigating Chromium to {origin}/?token=<redacted>")
        cdp.call("Page.navigate", {"url": url}, session_id=sid)

        session_id = ""
        host_stats: dict[str, Any] = {}
        rtc_stats: dict[str, Any] = {}
        deadline = time.monotonic() + 25.0
        while time.monotonic() < deadline:
            if host_proc.poll() is not None:
                raise RuntimeError(f"tailremote crashed:\n{host_log.read_text(errors='replace')}")
            code, raw = http_json(port, "GET", "/api/status", headers=auth_headers, timeout=2.0)
            if code == 200:
                st = json.loads(raw)
                sessions = st.get("sessions") or []
                if sessions:
                    s0 = sessions[0]
                    session_id = s0.get("id", "")
                    if session_id:
                        sc, sr = http_json(
                            port, "GET", f"/api/sessions/{session_id}/stats",
                            headers=auth_headers, timeout=2.0,
                        )
                        if sc == 200:
                            host_stats = json.loads(sr)
                    rtc_stats = read_rtc_stats(cdp, sid)
                    if (
                        s0.get("connectionState") == "connected"
                        and (host_stats.get("framesEncoded") or 0) > 0
                        and (rtc_stats.get("framesDecoded") or 0) > 0
                        and (rtc_stats.get("width") or 0) > 0
                        and (rtc_stats.get("height") or 0) > 0
                    ):
                        break
            time.sleep(0.25)

        if not session_id:
            raise AssertionError(
                f"No WebRTC session established. host_log={host_log.read_text(errors='replace')} "
                f"page_errors={diag.page_errors} console_errors={diag.console_errors} http_errors={diag.http_errors}"
            )
        enc_impl = str(host_stats.get("encoderImplementation") or "")
        frames_enc = int(host_stats.get("framesEncoded") or 0)
        frames_dec = int(rtc_stats.get("framesDecoded") or 0)
        assert "vaapi" in enc_impl.lower(), f"Expected VA-API encoder, got stats={host_stats}"
        assert frames_enc > 0, f"Expected framesEncoded > 0, got stats={host_stats}"
        assert frames_dec > 0, f"Expected framesDecoded > 0, got rtc_stats={rtc_stats}"
        print(
            f"    WebRTC + VA-API PASS: encoder={enc_impl} framesEncoded={frames_enc} "
            f"framesDecoded={frames_dec} size={rtc_stats.get('width')}x{rtc_stats.get('height')} "
            f"codec={rtc_stats.get('codec')} decoder={rtc_stats.get('decoder')}"
        )

        # Verify actual screen pixel change from RED -> GREEN through VA-API + WebRTC -> <video>.
        red = wait_for_video_color(cdp, sid, "RED", lambda p: p["r"] > 180 and p["g"] < 80 and p["b"] < 80)
        color_win.set_color(0x00FF00)
        green = wait_for_video_color(cdp, sid, "GREEN", lambda p: p["g"] > 180 and p["r"] < 80 and p["b"] < 80)
        print(
            f"    video pixel roundtrip PASS: RED=({red['r']},{red['g']},{red['b']}) -> "
            f"GREEN=({green['r']},{green['g']},{green['b']}) "
            f"totalVideoFrames={green['totalVideoFrames']}"
        )

        # End-to-end Direct HTTP clipboard roundtrip against Xvfb xclip.
        probe_text = f"tailremote-hw-e2e-{secrets.token_hex(6)}"
        cc, cr = http_json(port, "POST", "/api/clipboard", headers=auth_headers, body={"text": probe_text})
        assert cc == 200, f"POST /api/clipboard failed: {cc} {cr}"
        gc, gr = http_json(port, "GET", "/api/clipboard", headers=auth_headers)
        assert gc == 200 and json.loads(gr).get("text") == probe_text, f"GET /api/clipboard mismatch: {gc} {gr}"
        xclip_val = subprocess.check_output(
            ["xclip", "-selection", "clipboard", "-o"],
            env=base_env,
            text=True,
            timeout=5.0,
        )
        assert xclip_val == probe_text, f"xclip mismatch: got {xclip_val!r}"
        print("    clipboard roundtrip PASS (HTTP POST/GET + xclip)")

        # Outbound X11 clipboard push over real WebRTC DataChannel (text + password-hint block).
        before_dc = list(cdp.evaluate("window.__trE2eDcMsgs.slice()", sid, await_promise=False) or [])
        push_text = f"tr-push-e2e-{secrets.token_hex(6)}"
        subprocess.run(
            ["xclip", "-selection", "clipboard", "-i"],
            input=push_text.encode("utf-8"),
            env=base_env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=True,
            timeout=5.0,
        )
        pushed_msg: dict[str, Any] | None = None
        deadline = time.monotonic() + 3.5
        while time.monotonic() < deadline:
            msgs = cdp.evaluate("window.__trE2eDcMsgs.slice()", sid, await_promise=False) or []
            for raw_msg in msgs[len(before_dc):]:
                try:
                    parsed = json.loads(raw_msg)
                except ValueError:
                    continue
                if parsed.get("type") == "clipboard-text" and parsed.get("text") == push_text:
                    pushed_msg = parsed
                    break
            if pushed_msg is not None:
                break
            time.sleep(0.1)
        if pushed_msg is None:
            msgs = cdp.evaluate("window.__trE2eDcMsgs.slice()", sid, await_promise=False) or []
            raise AssertionError(f"Did not receive outbound clipboard-text over DataChannel; msgs={msgs[len(before_dc):]}")
        toast_info = cdp.evaluate(
            "(() => { const el = document.getElementById('transferToast'); return el ? { hidden: el.hidden, text: el.textContent || '' } : null; })()",
            sid, await_promise=False,
        )
        print(f"    outbound clipboard-text DataChannel push PASS (toast={toast_info})")

        # Password-manager hint must NOT push clipboard-text, clipboard-rich, or fetch:true.
        before_secret = list(cdp.evaluate("window.__trE2eDcMsgs.slice()", sid, await_promise=False) or [])
        secret_text = f"tr-secret-never-push-{secrets.token_hex(6)}"
        secret_owner_proc = spawn_secret_clipboard_owner(base_env, secret_text)
        time.sleep(1.5)
        after_secret = cdp.evaluate("window.__trE2eDcMsgs.slice()", sid, await_promise=False) or []
        new_msgs = after_secret[len(before_secret):]
        for raw_msg in new_msgs:
            if secret_text in raw_msg:
                raise AssertionError("Secret clipboard text leaked over DataChannel!")
            try:
                parsed = json.loads(raw_msg)
            except ValueError:
                continue
            if parsed.get("type") in ("clipboard-text", "clipboard-rich"):
                raise AssertionError(f"Password-manager clipboard leaked event: {parsed}")
        toast_after = cdp.evaluate(
            "(() => { const el = document.getElementById('transferToast'); return el ? (el.textContent || '') : ''; })()",
            sid, await_promise=False,
        ) or ""
        assert secret_text not in toast_after, "Secret clipboard text leaked into toast!"
        terminate_proc(secret_owner_proc, "secret-clip-owner")
        secret_owner_proc = None
        print("    password-manager hint suppression over DataChannel PASS")

        # Close Chromium cleanly and stop host gracefully.
        cdp.close()
        cdp = None
        terminate_proc(chrome_proc, "chromium")
        chrome_proc = None

        rc = terminate_proc(host_proc, "tailremote")
        host_proc = None
        if rc != 0:
            raise RuntimeError(f"tailremote exited with rc={rc}:\n{host_log.read_text(errors='replace')}")
        if diag.page_errors:
            raise AssertionError(f"Unexpected browser page errors: {diag.page_errors}")
        print("    tailremote exited cleanly (rc=0)")
    finally:
        if color_win is not None:
            try:
                color_win.close()
            except Exception:
                pass
        if cdp is not None:
            try:
                cdp.close()
            except Exception:
                pass
        for proc, name in (
            (secret_owner_proc, "secret-clip-owner"),
            (chrome_proc, "chromium"),
            (host_proc, "tailremote"),
            (dbus_proc, "dbus-run-session"),
            (xvfb_proc, "Xvfb"),
        ):
            try:
                terminate_proc(proc, name)
            except Exception as exc:
                print(f"warning: cleanup {name} failed: {exc}", file=sys.stderr)
        shutil.rmtree(tmp_root, ignore_errors=True)

    # Check for newly leaked large capture SHM segments (WM/panel may create small 512KB segments).
    shm_after = list_shm_ids()
    leaked = sorted(shm_after - shm_before)
    if leaked:
        out = subprocess.check_output(["ipcs", "-m"], text=True, stderr=subprocess.DEVNULL)
        big_leaks = []
        for line in out.splitlines():
            parts = line.split()
            if len(parts) >= 5 and parts[1].isdigit() and int(parts[1]) in leaked:
                if int(parts[4]) >= 1024 * 1024:
                    big_leaks.append(line)
        if big_leaks:
            raise AssertionError(f"Residual capture SysV SHM segments: {big_leaks}")
    print("x11_browser_vaapi_e2e: PASS")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("build_dir", nargs="?", default=os.environ.get("BUILD_DIR", ""))
    parser.add_argument("--web-dir", default=str(REPO_ROOT / "web"))
    args = parser.parse_args()

    if not args.build_dir:
        raise SystemExit("usage: x11_browser_vaapi_e2e.py <BUILD_DIR> (or set BUILD_DIR env var)")
    host_bin = Path(args.build_dir) / "tailremote"
    if not host_bin.is_file() or not os.access(host_bin, os.X_OK):
        raise SystemExit(f"error: tailremote binary not found or not executable: {host_bin}")
    run_e2e(host_bin, Path(args.web_dir))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
