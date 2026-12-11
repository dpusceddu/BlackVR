#!/usr/bin/env bash
# Starts Black VR on Linux, from a terminal, a desktop entry or WiVRn's headset launcher. tools/build-linux.sh puts this
# file in the AppImage as its AppRun, beside usr/bin/black. In a source tree it starts out/build/release/black and
# appends what the game and the OpenXR loader print to .local/vr-run.log.
set -euo pipefail
HERE="$(dirname "$(readlink -f "$0")")"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
export BLACK_VR="${BLACK_VR:-1}"

if [[ -x "$HERE/usr/bin/black" ]]; then
    appimage=1
    game="$HERE/usr/bin/black"
    # where the game keeps a player's data inside an AppImage (ExeDir in sdk/runtime/app/main_linux.cpp)
    data="${BLACK_DATA_DIR:-${XDG_DATA_HOME:-$HOME/.local/share}/black-vr}"
    lock="$data/.lock"
else
    appimage=0
    root="$(dirname "$HERE")"
    game="$root/out/build/release/black"
    data="$root/.local"
    lock="$data/black-vr.lock"
    cd "$root"
    # A source build is started from the headset: without VR it closes rather than leave a game on the desktop.
    export BLACK_VR_REQUIRED="${BLACK_VR_REQUIRED:-1}"
    # A file named "record" in .local records each headset session into .local/recordings (src/vr/recording.h).
    [[ -e $data/record ]] && export BLACK_VR_RECORD="${BLACK_VR_RECORD:-$data/recordings}"
fi

install_launcher() {
    local target="${APPIMAGE:-$HERE/usr/bin/black}"
    local data_home="${XDG_DATA_HOME:-$HOME/.local/share}"
    local apps_dir="$data_home/applications"
    local icons_dir="$data_home/icons/hicolor/512x512/apps"
    mkdir -p "$apps_dir" "$icons_dir"
    if [[ -f "$HERE/black-vr.png" ]]; then
        cp -f "$HERE/black-vr.png" "$icons_dir/black-vr.png"
    fi
    local escaped="${target//\\/\\\\}"
    escaped="${escaped//\"/\\\"}"
    escaped="${escaped//\$/\\\$}"
    escaped="${escaped//\`/\\\`}"
    cat > "$apps_dir/black-vr.desktop" <<DESKTOP
[Desktop Entry]
# Managed by Black VR
Type=Application
Name=Black VR
Comment=Black (2006 Xbox) in VR
Exec="$escaped"
Icon=black-vr
StartupWMClass=black-vr
Categories=Game;ActionGame;X-WiVRn-VR;
Terminal=false
DESKTOP
    if command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database "$apps_dir" >/dev/null 2>&1 || true
    fi
    if command -v gtk-update-icon-cache >/dev/null 2>&1; then
        gtk-update-icon-cache -q -t -f "$data_home/icons/hicolor" >/dev/null 2>&1 || true
    fi
}

# The same options are read from BLACK.exe's command line on Windows (src/vr/launch_options.cpp).
while [[ $# -gt 0 ]]; do
    case "$1" in
        --install-launcher)
            if [[ $appimage != 1 ]]; then
                echo 'Only the AppImage installs a launcher.' >&2
                exit 1
            fi
            install_launcher
            echo "Installed ${XDG_DATA_HOME:-$HOME/.local/share}/applications/black-vr.desktop"
            exit 0 ;;
        --no-vr) export BLACK_VR=0 ;;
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
            echo "Usage: $([[ $appimage == 1 ]] && echo BlackVR-x86_64.AppImage || echo tools/launch-vr.sh)" \
                '[--install-launcher] [--no-vr] [--screen] [--button-reload] [--manual-pump|--auto-pump] [--smooth-turn]' \
                '[--plane-hud] [--perf]'
            exit 0 ;;
        *) break ;;
    esac
    shift
done

# Refresh Exec= if the user previously installed our managed desktop entry and later moved the AppImage.
if [[ -n "${APPIMAGE:-}" ]]; then
    MANAGED_DESKTOP="${XDG_DATA_HOME:-$HOME/.local/share}/applications/black-vr.desktop"
    if [[ -f "$MANAGED_DESKTOP" ]] && grep -q '^# Managed by Black VR$' "$MANAGED_DESKTOP"; then
        if ! grep -Fqx "Exec=\"$APPIMAGE\"" "$MANAGED_DESKTOP"; then
            install_launcher
        fi
    fi
fi

# WiVRn's user service starts apps without WAYLAND_DISPLAY or DISPLAY; find the live desktop session so SDL opens.
if [[ -z "${WAYLAND_DISPLAY:-}" && -z "${DISPLAY:-}" ]]; then
    for sock in "$XDG_RUNTIME_DIR"/wayland-[0-9]*; do
        if [[ -S "$sock" ]]; then
            export WAYLAND_DISPLAY="$(basename "$sock")"
            break
        fi
    done
    if [[ -z "${WAYLAND_DISPLAY:-}" ]]; then
        export DISPLAY=:0
    fi
fi

mkdir -p "$data"
if [[ $appimage != 1 ]]; then
    if [[ ! -x $game ]]; then
        echo 'Build first: ./build.sh' >&2
        exit 1
    fi
    # A headset launch has nowhere else to show why it failed, such as an OpenXR runtime that doesn't match WiVRn.
    exec >> "$data/vr-run.log" 2>&1
fi
if command -v flock >/dev/null 2>&1; then
    exec 9>"$lock"
    # A headset quit and immediate relaunch can overlap while the previous process finishes exiting.
    if ! flock -w 3 9; then
        echo 'Black VR is still running.' >&2
        exit 1
    fi
fi
if [[ "${BLACK_VR_GAMEMODE:-1}" != 0 ]] && command -v gamemoderun >/dev/null 2>&1; then
    exec gamemoderun "$game" "$@"
fi
exec "$game" "$@"
