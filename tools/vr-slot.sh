#!/usr/bin/env bash
# Build slots: one copy of the game per git worktree on the Linux test PC, so several sessions build, preview and
# play side by side.
#
#   tools/vr-slot.sh build          sync this checkout to its slot and build it
#   tools/vr-slot.sh sync           sync only
#   tools/vr-slot.sh run CMD...     run CMD in the slot's folder on the test PC (e.g. the weapon harness)
#   tools/vr-slot.sh path           print the slot's folder on the test PC
#   tools/vr-slot.sh list           list the slots
#   tools/vr-slot.sh remove [NAME]  delete a slot: its tree, build, previews, saves and headset entry
#   tools/vr-slot.sh gc             delete the slots whose worktree is gone
#
# The main checkout maps to the main tree, which WiVRn's "Black VR" entries launch. A worktree gets a slot named after
# its folder, with a headset entry of its own, "Black VR · NAME". A new slot is a btrfs reflink copy of the main tree,
# its build and saves included, so it costs little disk and its first build recompiles only what the worktree changed.
# The copied build records absolute paths, so a slot builds in a mount namespace (bwrap) that shows the slot at the
# main tree's path. Files are synced by content, not time: a changed file gets a new time and is rebuilt, an unchanged
# one keeps its time. sync, build and list also delete slots whose worktree has gone from this machine; a slot whose
# game is running is kept until it stops.
#
# The test PC is BLACK_VR_HOST, else `git config black.vr-host`. On it, BLACK_VR_TREE is the main tree
# (default ~/src/black-vr) and BLACK_VR_SLOTS the slots' folder (default ~/src/black-vr-slots).
set -euo pipefail

die() { echo "vr-slot: $*" >&2; exit 1; }

# ---------------------------------------------------------------- test PC side

remote() {
    local main=${BLACK_VR_TREE:-$HOME/src/black-vr} slots=${BLACK_VR_SLOTS:-$HOME/src/black-vr-slots}
    local apps=${XDG_DATA_HOME:-$HOME/.local/share}/applications
    local action=$1 name=$2; shift 2
    [[ $name =~ ^[a-z0-9][a-z0-9._-]*$ ]] || die "bad slot name '$name'"
    local dir=$slots/$name entry=$apps/black-vr-slot-$name.desktop
    [[ $name == main ]] && dir=$main
    shopt -s nullglob dotglob

    case $action in
    prepare) # WORKTREE BRANCH: create the slot if needed and print its folder
        if [[ ! -d $dir ]]; then
            [[ -x $main/out/build/release/black ]] || die "build the main tree first"
            mkdir -p "$slots"; rm -rf "$dir.partial"; mkdir -p "$dir.partial/out/build/release" "$dir.partial/.local"
            local e
            for e in "$main"/*; do
                case ${e##*/} in .local|out|*.zip) ;; *) cp -a --reflink=always "$e" "$dir.partial/" ;; esac
            done
            for e in "$main"/out/build/release/*; do
                case ${e##*/} in snapshots|logs) ;; *) cp -a --reflink=always "$e" "$dir.partial/out/build/release/" ;; esac
            done
            # The previews keep their own settings and saves.
            for e in "$main"/.local/{weapon,level2}-preview; do
                mkdir "$dir.partial/.local/${e##*/}"
                [[ -e $e/black.toml ]] && cp -a --reflink=always "$e/black.toml" "$dir.partial/.local/${e##*/}/"
                [[ -e $e/hdd ]] && cp -a --reflink=always "$e/hdd" "$dir.partial/.local/${e##*/}/"
            done
            printf 'name=%s\nworktree=%s\nbranch=%s\ncreated=%s\n' "$name" "$1" "$2" "$(date -Is)" > "$dir.partial/.local/slot.env"
            mv "$dir.partial" "$dir"
            echo "vr-slot: created $dir from $main" >&2
        elif [[ $name != main ]]; then
            sed -i "s|^branch=.*|branch=$2|" "$dir/.local/slot.env"
        fi
        echo "$dir" ;;

    build) # COMMIT: build, then point the headset entry at it
        [[ -d $dir ]] || die "no slot $name"
        mkdir -p "$dir/.local"
        exec 8>"$dir/.local/slot.lock"; flock -s 8
        exec 9>"$dir/.local/build.lock"; flock 9
        if [[ $name == main ]]; then
            (cd "$dir" && cmake --build --preset release)
        else
            # The check inside proves the slot, not the main tree, is at the main tree's path.
            bwrap --dev-bind / / --bind "$dir" "$main" --chdir "$main" -- \
                sh -c 'grep -qx "name=$1" .local/slot.env && exec cmake --build --preset release' sh "$name"
            local label branch
            branch=$(sed -n 's/^branch=//p' "$dir/.local/slot.env")
            mkdir -p "$apps"
            cat > "$entry.partial" <<EOF
[Desktop Entry]
Type=Application
Name=Black VR · $name
Comment=Build slot $name: $branch at $1, built $(date '+%Y-%m-%d %H:%M')
Exec="$dir/tools/launch-vr.sh"
Path=$dir
Icon=applications-games
Terminal=false
Categories=Game;X-WiVRn-VR;
EOF
            mv "$entry.partial" "$entry"
            command -v update-desktop-database >/dev/null && update-desktop-database "$apps"
            echo "vr-slot: headset entry 'Black VR · $name'" >&2
        fi ;;

    run) # CMD...
        [[ -d $dir ]] || die "no slot $name"
        cd "$dir"; exec 8>.local/slot.lock; flock -s 8
        exec "$@" ;;

    list)
        local d
        for d in "$slots"/*/; do
            d=${d%/}; [[ -f $d/.local/slot.env ]] || continue
            (source "$d/.local/slot.env"; printf '%s\t%s\t%s\n' "$name" "$worktree" "$branch")
        done ;;

    remove)
        [[ $name != main ]] || die "the main tree is not a slot"
        [[ -f $dir/.local/slot.env ]] || { rm -f "$entry"; die "no slot $name"; }
        exec 8>"$dir/.local/slot.lock"; flock -n 8 || die "$name is building or running a command; kept"
        # Previews run from the slot's .local and are stopped; anything else (the headset game) keeps the slot.
        local p exe cwd previews=()
        for p in /proc/[0-9]*; do
            exe=$(readlink "$p/exe" 2>/dev/null) || continue; cwd=$(readlink "$p/cwd" 2>/dev/null || true)
            exe=${exe% (deleted)}
            if [[ $exe == "$dir"/.local/* ]]; then previews+=("${p#/proc/}")
            elif [[ $exe == "$dir"/* || $cwd == "$dir" || $cwd == "$dir"/* ]]; then
                die "$name is in use by pid ${p#/proc/} ($exe); kept"
            fi
        done
        for p in "${previews[@]}"; do kill "$p" 2>/dev/null || true; done
        for p in "${previews[@]}"; do
            for _ in {1..50}; do [[ -e /proc/$p ]] || break; sleep .1; done
            kill -9 "$p" 2>/dev/null || true
        done
        rm -f "$entry"
        command -v update-desktop-database >/dev/null && update-desktop-database "$apps"
        rm -rf -- "$dir"
        echo "vr-slot: removed $name" ;;

    *) die "unknown command $action" ;;
    esac
}

if [[ ${1:-} == --remote ]]; then
    shift; exec </dev/null; remote "$@"; exit
fi

# ---------------------------------------------------------------- this machine

host=${BLACK_VR_HOST:-$(git config --get black.vr-host || true)}
[[ -n $host ]] || die "set BLACK_VR_HOST or git config black.vr-host to the test PC"
script="$(cd "$(dirname "$0")" && pwd)/$(basename "$0")"
top=$(git rev-parse --show-toplevel)
first=$(cd "$(git rev-parse --git-common-dir)/.." && pwd)
if [[ $top == "$first" ]]; then name=main
else name=$(basename "$top" | tr 'A-Z' 'a-z' | tr -c 'a-z0-9._\n-' -); fi
# ssh joins its arguments into one command line, so each is quoted for the remote shell.
on_host() { ssh "$host" "bash -s -- --remote $(printf '%q ' "$@")" < "$script"; }

gc() {
    local slot worktree branch
    on_host list "$name" | while IFS=$'\t' read -r slot worktree branch; do
        [[ -d $worktree ]] || on_host remove "$slot" || true
    done
}

sync() {
    local path
    path=$(on_host prepare "$name" "$top" "$(git -C "$top" rev-parse --abbrev-ref HEAD)")
    (cd "$top" && rsync -rlpR --checksum --delete --exclude __pycache__ \
        src sdk tools CMakeLists.txt CMakePresets.json run-vr.sh config/game.toml "$host:$path/")
    echo "vr-slot: synced $top to $host:$path" >&2
}

command=${1:-}; shift || true
case $command in
    sync) gc; sync ;;
    build)
        gc; sync
        commit=$(git -C "$top" rev-parse --short HEAD)
        git -C "$top" diff --quiet HEAD -- || commit+=" with uncommitted changes"
        on_host build "$name" "$commit" ;;
    run) [[ $# -gt 0 ]] || die "run needs a command"; on_host run "$name" "$@" ;;
    path) on_host prepare "$name" "$top" "$(git -C "$top" rev-parse --abbrev-ref HEAD)" ;;
    list) gc; on_host list "$name" ;;
    remove) on_host remove "${1:-$name}" ;;
    gc) gc ;;
    *) sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 1 ;;
esac
