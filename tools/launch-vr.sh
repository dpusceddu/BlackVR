#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
# WiVRn starts this from its user service, which has no DISPLAY: the game still opens a desktop window on the
# session's X display while it draws into the headset.
export DISPLAY="${DISPLAY:-:0}"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-x11}"
export BLACK_VR_REQUIRED="${BLACK_VR_REQUIRED:-1}"
mkdir -p .local
exec ./run-vr.sh "$@" >> .local/vr-run.log 2>&1
