#!/usr/bin/env bash
set -euo pipefail

# Container E2E verification for the Linux X11/XFCE4 backend under Xvfb + D-Bus + xfwm4 + xfce4-panel.
# Usage: linux/tests/x11_e2e_xvfb.sh <BUILD_DIR>  (or set BUILD_DIR env var)

BUILD_DIR="${1:-${BUILD_DIR:-}}"
if [[ -z "$BUILD_DIR" ]]; then
  echo "usage: $0 <BUILD_DIR>  (or set BUILD_DIR env var)" >&2
  exit 1
fi
BIN="${BUILD_DIR}/tailremote"

if [[ ! -x "$BIN" ]]; then
  echo "error: tailremote binary not found or not executable: $BIN" >&2
  exit 1
fi

PORT="${TR_E2E_PORT:-}"
if [[ -z "$PORT" ]]; then
  PORT="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()')"
fi

TMP_ROOT="$(mktemp -d /tmp/tr-x11-e2e.XXXXXX)"
XVFB_PID=""
HOST_PID=""

cleanup() {
  if [[ -n "$HOST_PID" ]]; then
    kill "$HOST_PID" 2>/dev/null || true
    wait "$HOST_PID" 2>/dev/null || true
  fi
  if [[ -n "$XVFB_PID" ]]; then
    kill "$XVFB_PID" 2>/dev/null || true
    wait "$XVFB_PID" 2>/dev/null || true
  fi
  rm -rf "$TMP_ROOT"
}
trap cleanup EXIT

export HOME="$TMP_ROOT/home"
export XDG_CONFIG_HOME="$TMP_ROOT/config"
export XDG_STATE_HOME="$TMP_ROOT/state"
export XDG_CACHE_HOME="$TMP_ROOT/cache"
export XDG_RUNTIME_DIR="$TMP_ROOT/run"
export TAILREMOTE_SETTINGS_PATH="$XDG_CONFIG_HOME/settings.json"
mkdir -p "$HOME" "$XDG_CONFIG_HOME" "$XDG_STATE_HOME" "$XDG_CACHE_HOME" "$XDG_RUNTIME_DIR"
chmod 700 "$XDG_RUNTIME_DIR"

XAUTH_FILE="$TMP_ROOT/Xauthority"
: > "$XAUTH_FILE"
chmod 600 "$XAUTH_FILE"
XAUTH_COOKIE="$(mcookie)"
DPY_FD_FILE="$TMP_ROOT/displayfd"
: > "$DPY_FD_FILE"

echo "==> Starting Xvfb with dynamic display and xauth"
Xvfb -displayfd 3 -screen 0 1280x720x24 -nolisten tcp -auth "$XAUTH_FILE" \
  +extension RANDR +extension XFIXES +extension DAMAGE +extension XTEST +extension MIT-SHM \
  >"$TMP_ROOT/xvfb.log" 2>&1 3>"$DPY_FD_FILE" &
XVFB_PID=$!

DPY_NUM=""
for _ in $(seq 1 50); do
  if ! kill -0 "$XVFB_PID" 2>/dev/null; then
    echo "FAIL: Xvfb exited prematurely" >&2
    cat "$TMP_ROOT/xvfb.log" >&2
    exit 1
  fi
  if [[ -s "$DPY_FD_FILE" ]]; then
    DPY_NUM="$(tr -d ' \r\n' < "$DPY_FD_FILE")"
    [[ "$DPY_NUM" =~ ^[0-9]+$ ]] && break
  fi
  sleep 0.1
done
if [[ ! "$DPY_NUM" =~ ^[0-9]+$ ]]; then
  echo "FAIL: Xvfb did not report display number" >&2
  cat "$TMP_ROOT/xvfb.log" >&2
  exit 1
fi
DISPLAY_NUM=":${DPY_NUM}"
printf 'add %s . %s\n' "$DISPLAY_NUM" "$XAUTH_COOKIE" | xauth -f "$XAUTH_FILE"

export XAUTHORITY="$XAUTH_FILE"
export DISPLAY="$DISPLAY_NUM"
export XDG_SESSION_TYPE="x11"
export XDG_CURRENT_DESKTOP="XFCE"
export TR_REQUIRE_X11_TESTS=1
unset WAYLAND_DISPLAY HYPRLAND_INSTANCE_SIGNATURE || true

for _ in $(seq 1 50); do
  if xdpyinfo -display "$DISPLAY_NUM" >/dev/null 2>&1; then
    break
  fi
  sleep 0.1
done
xdpyinfo -display "$DISPLAY_NUM" >/dev/null 2>&1

echo "==> Using DISPLAY=${DISPLAY_NUM} PORT=${PORT}"
echo "==> Running Seam H CLI --backend checks"
if "$BIN" --backend invalid >/dev/null 2>&1; then
  echo "FAIL: --backend invalid returned 0" >&2
  exit 1
fi
if "$BIN" up --backend invalid --no-serve >/dev/null 2>&1; then
  echo "FAIL: up --backend invalid returned 0" >&2
  exit 1
fi
if "$BIN" --backend >/dev/null 2>&1; then
  echo "FAIL: missing --backend value returned 0" >&2
  exit 1
fi

ver_xfce="$(TAILREMOTE_BACKEND=wayland "$BIN" --backend x11 --version)"
[[ "$ver_xfce" == *"(linux/xfce4)"* ]] || { echo "FAIL: expected linux/xfce4, got: $ver_xfce" >&2; exit 1; }

ver_x11="$(TAILREMOTE_BACKEND=wayland XDG_CURRENT_DESKTOP=generic "$BIN" --backend x11 --version)"
[[ "$ver_x11" == *"(linux/x11)"* ]] || { echo "FAIL: expected linux/x11, got: $ver_x11" >&2; exit 1; }

ver_wl="$(TAILREMOTE_BACKEND=x11 "$BIN" --backend wayland --version)"
[[ "$ver_wl" != *"(linux/x11)"* && "$ver_wl" != *"(linux/xfce4)"* ]] || {
  echo "FAIL: --backend wayland did not override TAILREMOTE_BACKEND=x11, got: $ver_wl" >&2
  exit 1
}

ver_auto="$(TAILREMOTE_BACKEND=wayland "$BIN" --backend=auto --version)"
[[ "$ver_auto" == *"(linux/xfce4)"* ]] || { echo "FAIL: --backend=auto did not select xfce4, got: $ver_auto" >&2; exit 1; }

offline_port="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()')"
status_offline="$("$BIN" status --backend x11 --port "$offline_port" || true)"
[[ "$status_offline" == *"backend=x11"* ]] || { echo "FAIL: status missing backend=x11: $status_offline" >&2; exit 1; }
[[ "$status_offline" == *"DISPLAY=${DISPLAY_NUM}"* ]] || { echo "FAIL: status missing DISPLAY: $status_offline" >&2; exit 1; }
[[ "$status_offline" == *"x11-clipboard="* ]] || { echo "FAIL: status missing x11-clipboard: $status_offline" >&2; exit 1; }
echo "    CLI checks PASS"

echo "==> Running X11 subsystem tests under D-Bus + xfwm4 + xfce4-panel"
dbus-run-session -- bash -euo pipefail -c '
  TMP_ROOT="$1"
  BUILD_DIR="$2"
  BIN="$3"
  DISPLAY_NUM="$4"
  PORT="$5"

  xfwm4 --display="$DISPLAY_NUM" --compositor=off >"$TMP_ROOT/xfwm4.log" 2>&1 &
  WM_PID=$!
  xfce4-panel --display="$DISPLAY_NUM" --disable-wm-check >"$TMP_ROOT/panel.log" 2>&1 &
  PANEL_PID=$!
  HOST_PID=""
  cleanup_inner() {
    if [[ -n "$HOST_PID" ]]; then
      kill "$HOST_PID" 2>/dev/null || true
      wait "$HOST_PID" 2>/dev/null || true
    fi
    kill "$PANEL_PID" "$WM_PID" 2>/dev/null || true
    wait "$PANEL_PID" "$WM_PID" 2>/dev/null || true
  }
  trap cleanup_inner EXIT

  sleep 1
  kill -0 "$WM_PID" 2>/dev/null || { cat "$TMP_ROOT/xfwm4.log" >&2; exit 1; }

  for t in \
    test_display_backend \
    test_x11_capture \
    test_x11_input \
    test_x11_clipboard \
    test_x11_drop_target \
    test_x11_panel \
    test_host_transfer_x11
  do
    test_bin="${BUILD_DIR}/${t}"
    if [[ ! -x "$test_bin" ]]; then
      echo "FAIL: missing test executable: $test_bin" >&2
      exit 1
    fi
    echo "    -> $t"
    "$test_bin"
  done

  echo "==> Starting tailremote up --no-serve --allow-local --port ${PORT} --backend x11"
  TAILREMOTE_BACKEND=wayland "$BIN" up --no-serve --allow-local --port "$PORT" --backend x11 \
    >"$TMP_ROOT/host.log" 2>&1 &
  HOST_PID=$!

  STATUS_JSON="$TMP_ROOT/status.json"
  KEY_FILE="$XDG_CONFIG_HOME/local.key"
  ok=0
  for _ in $(seq 1 50); do
    if ! kill -0 "$HOST_PID" 2>/dev/null; then
      echo "FAIL: tailremote exited prematurely" >&2
      cat "$TMP_ROOT/host.log" >&2
      exit 1
    fi
    if [[ -s "$KEY_FILE" ]]; then
      local_key="$(tr -d "\r\n" < "$KEY_FILE")"
      if printf "X-TailRemote-Local: %s\n" "$local_key" | \
         curl -fsS -H @- "http://127.0.0.1:${PORT}/api/status" -o "$STATUS_JSON" 2>/dev/null; then
        ok=1
        break
      fi
    fi
    sleep 0.1
  done
  if [[ "$ok" -ne 1 ]]; then
    echo "FAIL: /api/status did not become ready" >&2
    cat "$TMP_ROOT/host.log" >&2
    exit 1
  fi

  python3 - "$STATUS_JSON" <<'"'"'PY'"'"'
import json, sys
with open(sys.argv[1], "r", encoding="utf-8") as f:
    data = json.load(f)
assert data.get("platform") == "linux", data
displays = data.get("displays")
assert isinstance(displays, list) and len(displays) >= 1, data
assert data.get("screenRecording") is True, data
assert data.get("virtualDisplays") is False, data
assert data.get("virtualDisplayDriverInstalled") is False, data
print(f"    /api/status PASS: displays={len(displays)} screenRecording=True virtualDisplays=False first={displays[0]}")
PY

  status_live="$("$BIN" status --backend x11 --port "$PORT")"
  [[ "$status_live" == *"(linux/xfce4)"* ]] || { echo "FAIL: live status missing linux/xfce4: $status_live" >&2; exit 1; }
  [[ "$status_live" == *"Status:     Running"* ]] || { echo "FAIL: live status not running: $status_live" >&2; exit 1; }
  [[ "$status_live" == *"backend=x11"* ]] || { echo "FAIL: live status missing backend=x11: $status_live" >&2; exit 1; }
  echo "    status command PASS"

  kill -TERM "$HOST_PID"
  wait "$HOST_PID"
  HOST_PID=""
  echo "    tailremote exited cleanly"
' _ "$TMP_ROOT" "$BUILD_DIR" "$BIN" "$DISPLAY_NUM" "$PORT"

echo "x11_e2e_xvfb: PASS"
