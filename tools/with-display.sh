#!/usr/bin/env bash
# Give Linux launches an X display even when no desktop is logged in.
set -euo pipefail
[[ $# -gt 0 ]] || { echo 'Usage: tools/with-display.sh COMMAND [ARG...]' >&2; exit 2; }

display=${DISPLAY:-:0}
if DISPLAY="$display" timeout 3s python3 - >/dev/null 2>&1 <<'PY'
import ctypes
import sys
x11 = ctypes.CDLL('libX11.so.6')
x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
x11.XOpenDisplay.restype = ctypes.c_void_p
x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
display = x11.XOpenDisplay(None)
if not display:
    sys.exit(1)
x11.XCloseDisplay(display)
PY
then
    export DISPLAY="$display"
    exec "$@"
fi

if ! command -v xvfb-run >/dev/null || ! command -v xauth >/dev/null || ! command -v setsid >/dev/null; then
    echo 'No accessible X display. Install xvfb-run, xauth and setsid for launches without a desktop.' >&2
    exit 1
fi

# Each launch gets its own authenticated, local-only server. Keep its process
# group separate so cancellation also stops Xvfb on distributions whose
# xvfb-run only cleans up on normal exit. Vulkan selects the GPU independently.
export SDL_VIDEODRIVER=x11
child=''
cleanup() {
    if [[ -n $child ]]; then
        kill -TERM -- "-$child" 2>/dev/null || true
        wait "$child" 2>/dev/null || true
    fi
}
trap cleanup EXIT
trap 'exit 143' TERM
trap 'exit 130' INT
trap 'exit 129' HUP
setsid --wait xvfb-run --auto-servernum \
    --server-args='-screen 0 1280x720x24 -nolisten tcp' "$@" <&0 &
child=$!
status=0
wait "$child" || status=$?
exit "$status"
