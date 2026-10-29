#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
export BLACK_VR="${BLACK_VR:-1}"
if [[ -z "${XR_RUNTIME_JSON:-}" && -S "$XDG_RUNTIME_DIR/wivrn/comp_ipc" && -f /usr/share/openxr/1/openxr_wivrn.json ]]; then
    export XR_RUNTIME_JSON=/usr/share/openxr/1/openxr_wivrn.json
fi
exec ./out/build/release/black "$@"
