#!/usr/bin/env bash
# Build slots: one copy of the game per git worktree on the Linux test PC, so several sessions build, preview and
# play side by side.
#
#   tools/vr-slot.sh build [--label TEXT]  sync this checkout to its slot and build it
#   tools/vr-slot.sh sync [--label TEXT]   sync only
#   tools/vr-slot.sh run CMD...            run CMD in the slot's folder on the test PC (e.g. the weapon harness)
#   tools/vr-slot.sh path                  print the slot's folder on the test PC
#   tools/vr-slot.sh previews              list this slot's running previews (pid, run time, folder), no others
#   tools/vr-slot.sh list                  list the slots
#   tools/vr-slot.sh remove [SLOT]         delete a slot: its tree, build, previews, saves and headset entry
#   tools/vr-slot.sh gc                    delete the slots whose worktree is gone
#
# The main checkout maps to the main tree, which WiVRn's "Black VR" entries launch. Each worktree gets a slot of its
# own, found by the worktree's path, and a headset entry "Black VR · LABEL". The label is the one last given with
# --label, else the subject of the newest commit the worktree has and main does not, else its branch, else the slot's
# folder name.
#
# A new slot is a btrfs reflink copy of the main tree, its build and saves included, so it costs little disk and its
# first build recompiles only what the worktree changed. The copied build records absolute paths, so a slot builds in
# a mount namespace (bwrap) that shows the slot at the main tree's path. Files are synced by content, not time: a
# changed file gets a new time and is rebuilt, an unchanged one keeps its time. sync, build and list also delete the
# slots whose worktree has gone from this machine; a slot with something still running in it is kept until it stops.
#
# The test PC is BLACK_VR_HOST, else `git config black.vr-host`. On it, BLACK_VR_TREE is the main tree
# (default ~/src/black-vr) and BLACK_VR_SLOTS the slots' folder (default ~/src/black-vr-slots).
set -euo pipefail

die() { echo "vr-slot: $*" >&2; exit 1; }

# ---------------------------------------------------------------- test PC side

remote() {
    local main=${BLACK_VR_TREE:-$HOME/src/black-vr} slots=${BLACK_VR_SLOTS:-$HOME/src/black-vr-slots}
    local apps=${XDG_DATA_HOME:-$HOME/.local/share}/applications
    local action=$1 key=$2 dir="" d; shift 2
    shopt -s nullglob dotglob

    # slot.env holds name, worktree, branch, label and created, each quoted for the shell.
    field() { (source "$1/.local/slot.env"; declare -n value=$2; printf '%s' "${value:-}"); }
    update() { # DIR KEY=VALUE...
        local file=$1/.local/slot.env; shift
        (   [[ -f $file ]] && source "$file"
            local name=${name:-} worktree=${worktree:-} branch=${branch:-} label=${label:-} created=${created:-} pair
            for pair in "$@"; do printf -v "${pair%%=*}" '%s' "${pair#*=}"; done
            printf '%s=%q\n' name "$name" worktree "$worktree" branch "$branch" label "$label" created "$created" \
                > "$file.partial"
            mv "$file.partial" "$file" )
    }
    # KEY is "main", a worktree path or a slot's folder name.
    if [[ $key == main ]]; then dir=$main
    elif [[ $key == /* ]]; then
        for d in "$slots"/*/; do
            d=${d%/}; [[ -f $d/.local/slot.env && $(field "$d" worktree) == "$key" ]] && { dir=$d; break; }
        done
    elif [[ $key =~ ^[a-z0-9][a-z0-9._-]*$ && -f $slots/$key/.local/slot.env ]]; then dir=$slots/$key
    fi
    local name=${dir##*/}
    local entry=$apps/black-vr-slot-$name.desktop

    case $action in
    prepare) # NAME BRANCH LABEL: create the slot if needed and print its folder
        local want=$1 branch=$2 label=$3
        if [[ -z $dir ]]; then
            [[ $key == /* ]] || die "no slot $key"
            [[ $want =~ ^[a-z0-9][a-z0-9._-]*$ ]] || die "bad slot name '$want'"
            [[ -x $main/out/build/release/black ]] || die "build the main tree first"
            name=$want; local n=2
            while [[ -e $slots/$name ]]; do name=$want-$n; n=$((n + 1)); done
            dir=$slots/$name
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
            update "$dir.partial" name="$name" worktree="$key" created="$(date -Is)"
            mv "$dir.partial" "$dir"
            echo "vr-slot: created $dir from $main" >&2
        fi
        if [[ $key != main ]]; then
            update "$dir" branch="$branch"
            [[ -n $label ]] && update "$dir" label="$label"
        fi
        echo "$dir" ;;

    build) # COMMIT AUTOLABEL: build, then point the headset entry at it
        [[ -n $dir ]] || die "no slot for $key; sync first"
        exec 8>"$dir/.local/slot.lock"; flock -s 8
        exec 9>"$dir/.local/build.lock"; flock 9
        if [[ $key == main ]]; then
            (cd "$dir" && cmake --build --preset release)
        else
            # The check inside proves the slot, not the main tree, is at the main tree's path.
            bwrap --dev-bind / / --bind "$dir" "$main" --chdir "$main" -- \
                sh -c 'grep -qx "name=$1" .local/slot.env && exec cmake --build --preset release' sh "$name"
            local label
            label=$(field "$dir" label); label=${label:-$2}; label=${label:-$name}
            label=${label//$'\n'/ }; label=${label//\\/\\\\}
            mkdir -p "$apps"
            cat > "$entry.partial" <<EOF
[Desktop Entry]
Type=Application
Name=Black VR · $label
Comment=Build slot $name ($(field "$dir" branch) at $1), built $(date '+%Y-%m-%d %H:%M')
Exec="$dir/tools/launch-vr.sh"
Path=$dir
Icon=applications-games
Terminal=false
Categories=Game;X-WiVRn-VR;
EOF
            mv "$entry.partial" "$entry"
            command -v update-desktop-database >/dev/null && update-desktop-database "$apps"
            echo "vr-slot: headset entry 'Black VR · $label'" >&2
        fi ;;

    run) # CMD...
        [[ -n $dir ]] || die "no slot for $key; sync first"
        cd "$dir"; exec 8>.local/slot.lock; flock -s 8
        exec ./tools/with-display.sh "$@" ;;

    previews) # the previews running from this slot's .local; other slots' are not looked at
        [[ -n $dir ]] || die "no slot for $key; sync first"
        local p exe found=0
        for p in /proc/[0-9]*; do
            exe=$(readlink "$p/exe" 2>/dev/null) || continue; exe=${exe% (deleted)}
            [[ $exe == "$dir"/.local/* ]] || continue
            found=1; exe=${exe#"$dir"/.local/}
            printf '%s\t%s\t%s\n' "${p#/proc/}" "$(ps -o etime= -p "${p#/proc/}" | tr -d ' ')" "${exe%/*}"
        done
        [[ $found == 1 ]] || echo "vr-slot: no previews running in $name" ;;

    list)
        for d in "$slots"/*/; do
            d=${d%/}; [[ -f $d/.local/slot.env ]] || continue
            printf '%s\t%s\t%s\n' "${d##*/}" "$(field "$d" worktree)" "$(field "$d" label)"
        done ;;

    remove)
        [[ $key != main ]] || die "the main tree is not a slot"
        [[ -n $dir ]] || die "no slot $key"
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
key=$top folder=${top##*/}
[[ $top == "$first" ]] && key=main
# Codex keeps a worktree as <id>/<repository>, so the folder above names it there.
[[ $folder == "${first##*/}" ]] && { folder=${top%/*}; folder=${folder##*/}; }
folder=$(printf '%s' "$folder" | tr 'A-Z' 'a-z' | tr -c 'a-z0-9._-' -)
[[ $folder =~ ^[a-z0-9] ]] || folder=slot-$folder
branch=$(git -C "$top" rev-parse --abbrev-ref HEAD)
# ssh joins its arguments into one command line, so each is quoted for the remote shell.
on_host() { ssh "$host" "bash -s -- --remote $(printf '%q ' "$@")" < "$script"; }

gc() {
    local slot worktree label
    on_host list main | while IFS=$'\t' read -r slot worktree label; do
        [[ -d $worktree ]] || on_host remove "$slot" || true
    done
}

sync() { # LABEL
    local path
    path=$(on_host prepare "$key" "$folder" "$branch" "$1")
    (cd "$top" && rsync -rlpR --checksum --delete --exclude __pycache__ \
        src sdk tools CMakeLists.txt CMakePresets.json run-vr.sh config/game.toml "$host:$path/")
    echo "vr-slot: synced $top to $host:$path" >&2
}

command=${1:-}; shift || true
label=""
if [[ ${1:-} == --label ]]; then
    [[ $# -ge 2 && -n $2 ]] || die "--label needs a text"
    label=$2; shift 2
fi
case $command in
    sync) gc; sync "$label" ;;
    build)
        gc; sync "$label"
        commit=$(git -C "$top" rev-parse --short HEAD)
        git -C "$top" diff --quiet HEAD -- || commit+=" with uncommitted changes"
        auto=$(git -C "$top" log -1 --format=%s main..HEAD 2>/dev/null || true)
        [[ -z $auto && $branch != HEAD ]] && auto=${branch#*/}
        (( ${#auto} > 48 )) && auto="${auto:0:47}…"
        on_host build "$key" "$commit" "$auto" ;;
    run) [[ $# -gt 0 ]] || die "run needs a command"; on_host run "$key" "$@" ;;
    path) on_host prepare "$key" "$folder" "$branch" "$label" ;;
    previews) on_host previews "$key" ;;
    list) gc; on_host list main ;;
    remove) on_host remove "${1:-$key}" ;;
    gc) gc ;;
    *) sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 1 ;;
esac
