#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
# WiVRn can launch from its user service without the desktop's display environment.
export DISPLAY="${DISPLAY:-:0}"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-x11}"
mkdir -p .local
exec ./run-vr.sh --diagnostics "$@" >> .local/vr-run.log 2>&1
