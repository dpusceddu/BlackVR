#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
destination="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
mkdir -p "$destination"
cat > "$destination/black-vr.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Black VR
Comment=Play Black with Quest / OpenXR motion controls
Exec="$root/run-vr.sh" --diagnostics
Path=$root
Icon=applications-games
Terminal=false
Categories=Game;
Actions=ButtonReload;Screen;

[Desktop Action ButtonReload]
Name=Play with button reload
Exec="$root/run-vr.sh" --diagnostics --button-reload

[Desktop Action Screen]
Name=Play on virtual screen
Exec="$root/run-vr.sh" --diagnostics --screen --button-reload
EOF
echo "Installed $destination/black-vr.desktop"
