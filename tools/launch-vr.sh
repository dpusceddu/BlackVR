#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
# WiVRn can launch while the PC is at its login screen; the game still needs
# an X display for its desktop window, even when rendering into the headset.
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-x11}"
export BLACK_VR_REQUIRED="${BLACK_VR_REQUIRED:-1}"
mkdir -p .local
exec ./tools/with-display.sh ./run-vr.sh --diagnostics "$@" >> .local/vr-run.log 2>&1
