#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
export BLACK_VR="${BLACK_VR:-1}"
while [[ $# -gt 0 ]]; do
    case "$1" in
        --screen) export BLACK_VR_IMMERSIVE=0 ;;
        --button-reload) export BLACK_VR_MANUAL_RELOAD=0 ;;
        --smooth-turn) export BLACK_VR_TURN=smooth ;;
        --manual-pump) export BLACK_VR_MANUAL_PUMP=1 ;;
        --auto-pump) export BLACK_VR_MANUAL_PUMP=0 ;;
        --plane-hud) export BLACK_VR_HUD=plane ;;
        # Frame timings. The counters read the clock several times a draw, which is slow where the kernel has
        # fallen back to HPET (1.4 us a reading on the test laptop), so ordinary play leaves them off.
        --perf) export XBE_PERF=1 ;;
        --help)
            echo 'Usage: ./run-vr.sh [--screen] [--button-reload] [--manual-pump|--auto-pump] [--smooth-turn] [--plane-hud] [--perf]'
            exit 0 ;;
        *) break ;;
    esac
    shift
done
# WiVRn's runtime while its server runs, from the same install as the server, as the two must be one version: the
# Flathub app's own (which sets no active runtime), else the distribution's
if [[ -z "${XR_RUNTIME_JSON:-}" && -S "$XDG_RUNTIME_DIR/wivrn/comp_ipc" ]]; then
    runtime=/usr/share/openxr/1/openxr_wivrn.json
    if command -v flatpak >/dev/null 2>&1 && flatpak ps --columns=application 2>/dev/null | grep -qx io.github.wivrn.wivrn; then
        runtime=$(flatpak info --show-location io.github.wivrn.wivrn)/files/share/openxr/1/openxr_wivrn.json
    fi
    if [[ -f $runtime ]]; then export XR_RUNTIME_JSON=$runtime; fi
fi
# a release has the game beside this script, a build from source under out/
game=./black
[[ -x $game ]] || game=./out/build/release/black
if [[ ! -x $game ]]; then
    echo 'Build first: ./build.sh' >&2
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
if [[ "${BLACK_VR_GAMEMODE:-1}" != 0 ]] && command -v gamemoderun >/dev/null 2>&1; then
    exec gamemoderun "$game" "$@"
fi
exec "$game" "$@"
