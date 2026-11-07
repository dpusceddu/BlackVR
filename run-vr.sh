#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
export BLACK_VR="${BLACK_VR:-1}"
diagnostics=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        --preview)
            export BLACK_VR_PREVIEW=1
            mkdir -p .local
            [[ -f .local/vr-preview.toml ]] || cp tools/vr-preview.toml .local/vr-preview.toml
            export BLACK_VR_POSES="${BLACK_VR_POSES:-$PWD/.local/vr-preview.toml}"
            ;;
        --screen) export BLACK_VR_IMMERSIVE=0 ;;
        --button-reload) export BLACK_VR_MANUAL_RELOAD=0 ;;
        --smooth-turn) export BLACK_VR_TURN=smooth ;;
        --hand-movement) export BLACK_VR_MOVE=hand ;;
        --manual-pump) export BLACK_VR_MANUAL_PUMP=1 ;;
        --auto-pump) export BLACK_VR_MANUAL_PUMP=0 ;;
        --plane-hud) export BLACK_VR_HUD=plane ;;
        --diagnostics)
            diagnostics=1
            ;;
        # Frame timings. The counters read the clock several times a draw, which is slow where the kernel has
        # fallen back to HPET (1.4 us a reading on the test laptop), so ordinary play leaves them off.
        --perf) export XBE_PERF=1 ;;
        --help)
            echo 'Usage: ./run-vr.sh [--preview] [--screen] [--button-reload] [--manual-pump|--auto-pump] [--smooth-turn] [--hand-movement] [--plane-hud] [--diagnostics] [--perf]'
            exit 0 ;;
        *) break ;;
    esac
    shift
done
if [[ -z "${XR_RUNTIME_JSON:-}" && -S "$XDG_RUNTIME_DIR/wivrn/comp_ipc" && -f /usr/share/openxr/1/openxr_wivrn.json ]]; then
    export XR_RUNTIME_JSON=/usr/share/openxr/1/openxr_wivrn.json
fi
if [[ ! -x ./out/build/release/black ]]; then
    echo 'Build first: cmake --preset release && cmake --build --preset release -j2' >&2
    exit 1
fi
if command -v flock >/dev/null 2>&1; then
    mkdir -p .local
    exec 9>.local/black-vr.lock
    # A headset quit and immediate relaunch can overlap while the previous process finishes exiting.
    if ! flock -w 3 9; then
        echo 'Black VR is still running. Quit it in WiVRn before launching again.' >&2
        exit 1
    fi
fi
if [[ "$diagnostics" == 1 ]]; then
    mkdir -p .local
    export BLACK_VR_STATE="$PWD/.local/game-state.txt" BLACK_PAD_COMMAND="$PWD/.local/pad-command"
    rm -f .local/game-state.txt .local/pad-command
fi
if [[ "${BLACK_VR_GAMEMODE:-1}" != 0 ]] && command -v gamemoderun >/dev/null 2>&1; then
    exec gamemoderun ./out/build/release/black "$@"
fi
exec ./out/build/release/black "$@"
