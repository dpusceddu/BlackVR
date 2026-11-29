#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
if [[ $# -gt 1 || ( $# == 1 && "$1" != --wivrn ) ]]; then
    echo 'Usage: tools/install-vr-launcher.sh [--wivrn]' >&2
    exit 1
fi
configure_wivrn=0
[[ "${1:-}" == --wivrn ]] && configure_wivrn=1
destination="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
icon_dir="${XDG_DATA_HOME:-$HOME/.local/share}/icons/hicolor/512x512/apps"
mkdir -p "$destination" "$icon_dir"
cp "$root/android/res/mipmap-xxxhdpi/ic_launcher.png" "$icon_dir/black-vr.png"
cat > "$destination/black-vr.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Black VR
Comment=Play Black with Quest / OpenXR motion controls
Exec="$root/tools/launch-vr.sh"
Path=$root
Icon=black-vr
StartupWMClass=black-vr
Terminal=false
Categories=Game;X-WiVRn-VR;
Actions=ButtonReload;Screen;

[Desktop Action ButtonReload]
Name=Play with button reload
Exec="$root/tools/launch-vr.sh" --button-reload

[Desktop Action Screen]
Name=Play on virtual screen
Exec="$root/tools/launch-vr.sh" --screen --button-reload
EOF
# WiVRn's headset launcher lists only each file's main entry, so frame timings get a file of their own.
cat > "$destination/black-vr-timings.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Black VR (frame timings)
Comment=Play Black VR and log frame timings, which can slow it down
Exec="$root/tools/launch-vr.sh" --perf
Path=$root
Icon=black-vr
StartupWMClass=black-vr
Terminal=false
Categories=Game;X-WiVRn-VR;
EOF
echo "Installed $destination/black-vr.desktop and black-vr-timings.desktop"
if command -v desktop-file-validate >/dev/null 2>&1; then
    desktop-file-validate "$destination/black-vr.desktop"
    desktop-file-validate "$destination/black-vr-timings.desktop"
fi
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$destination"
fi
if [[ "$configure_wivrn" == 1 ]]; then
    python3 - "$root/tools/launch-vr.sh" <<'PY'
from pathlib import Path
import datetime,json,os,shutil,subprocess,sys
# the Flathub app keeps its settings in its own folder
flatpak=shutil.which("flatpak") and subprocess.run(["flatpak","info","io.github.wivrn.wivrn"],capture_output=True).returncode==0
config=(Path.home()/".var/app/io.github.wivrn.wivrn/config" if flatpak else
        Path(os.environ.get("XDG_CONFIG_HOME",Path.home()/".config")))/"wivrn/config.json"
config.parent.mkdir(parents=True,exist_ok=True)
data=json.loads(config.read_text()) if config.exists() else {}
if data is None: data={}
if not isinstance(data,dict): raise SystemExit("WiVRn config must be a JSON object")
application=[sys.argv[1]]
if data.get("application")!=application:
    if config.exists():
        backup=config.with_name("config.json.before-black-"+datetime.datetime.now().strftime("%Y%m%d-%H%M%S"))
        shutil.copy2(config,backup)
        print("Previous WiVRn config saved to",backup)
    data["application"]=application
    pending=config.with_name("config.json.black-new")
    pending.write_text(json.dumps(data,indent=2)+"\n")
    pending.replace(config)
# Refresh the dashboard's live property without restarting an active headset session.
if shutil.which("busctl"):
    result=subprocess.run(["busctl","--user","set-property","io.github.wivrn.Server",
        "/io/github/wivrn/Server","io.github.wivrn.Server","JsonConfiguration","s",json.dumps(data)],
        capture_output=True,text=True)
    if result.returncode: print("Config saved; WiVRn will read it on the next connection.")
print("Black VR will start when the Quest connects.")
PY
    if systemctl --user cat wivrn.service >/dev/null 2>&1; then
        systemctl --user enable --now wivrn.service
    else
        echo "Start WiVRn's server from its dashboard."
    fi
fi
