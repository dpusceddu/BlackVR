# Working on this repository

These rules apply to anyone changing this repository, human or agent.

## Scope

- Before coding, restate the request's scope in one line, for example "AK only; other guns unchanged".
- Build the option that was described first. Don't widen a change to more cases, or add a flag or an opt-in, unless asked.
- Take one request at a time: commit it before starting the next. Several requests in one working tree end in splitting diffs afterwards.

## Commits

- One change per commit.
- The subject is an imperative sentence of 72 characters or fewer.
- The body says why the change was made and what was measured. VR_PLAN.md is not a changelog.
- No AI attribution lines.
- Never push. The maintainer pushes.

## Checks

- **`tools/check-vr.sh`** before every commit. It takes seconds and runs on macOS or Linux.
- **The weapon harness.** Run `tools/vr-preview/weapons.py` (Linux, about 12 minutes per seed) when a change touches weapon interaction, hand or arm placement, grip registration, reloads, the rig or ammunition.
  - Name only the guns the change touches (`weapons.py BG1_P90 BG1_GRL`), with seed 3.
  - Run all guns on seeds 3 and 8 only before a merge or release.
  - Don't hold a turn open for it: commit once `check-vr.sh` passes, report the harness as pending, and fix up the commit if it fails.
  - When you skip it, say so.
- **Visual changes.** Look at a preview snapshot of the change.
- **Feel is settled in the headset.** Thresholds, timings and how a gesture or aim feels can only be judged in a headset. Pick a value, say why, build it, and ask the maintainer to try it, rather than tuning it in the preview.
- **No new preview scripts.** Don't add a script under `tools/vr-preview/` for one feature or question. Scripts like that cost more to keep working than they caught. To guard behaviour, add a case to `tools/vr-check.cpp`, or a step to the weapon harness when it is weapon handling. A one-off look at the preview stays in `.local/` and is not committed.
- **Reporting.** Report build and preview results apart from what has been tried in a headset. Never claim headset behaviour that only the preview has shown.
- **Status line.** End every report of finished work with one line of status:
  - the last commit, and whether anything is uncommitted or unpushed;
  - whether the test PC has that build, and in which tree or slot;
  - the harness state: passed, pending or skipped;
  - whether a preview of yours is still running.

## Building on the test PC

- Build with `tools/vr-slot.sh build` from the checkout you work in. The main checkout builds the main tree, which the headset's "Black VR" entries start. A worktree builds its own slot, a copy of the main tree that the headset lists as "Black VR · LABEL".
- On the first build, name the task: `tools/vr-slot.sh build --label "Uzi support grip"`. The label is kept for later builds. Without one, the headset shows the newest commit's subject.
- Run previews and the harness in that slot: `tools/vr-slot.sh run python3 tools/vr-preview/weapons.py BG1_P90`.
- A slot, with its previews and saves, is deleted once its worktree is gone. `tools/vr-slot.sh remove` deletes it sooner.

## Preview hygiene

The preview is a second copy of the game, in its own folder with its own `black.toml` and `hdd`.

- Never write to the player's saves or the running game's process. Only read them.
- Don't rebuild while a harness run is using the build.
- Stop every preview you start once you are done. `Preview.stop()` does this, and the weapon harness does it itself unless `--keep` is given. Check with `tools/vr-slot.sh previews` that none of yours is left.
- Other sessions' slots, previews and builds are theirs. Don't look for them, act on them or mention them.
- Previews left running overnight once filled a disk with screenshots. `XBE_SNAPSHOT` now keeps only the last 32, but an idle preview still holds the GPU.

## Documentation

| File | Contents |
| --- | --- |
| [README.md](README.md) | The port: features, requirements, building |
| [VR_README.md](VR_README.md) | Players: setup, controls, support, limitations |
| [VR_PLAN.md](VR_PLAN.md) | Workstreams, acceptance and the open-work list. Update an item's state instead of adding sections |
| [docs/vr-notes.md](docs/vr-notes.md) | How each subsystem works, with guest addresses and measurements. Rewrite the section concerned so it describes the code as it is |

Keep machine names, local paths and personal notes out of these files. `.local/` is ignored and is the place for captures, logs and private notes. Game assets and generated code never go into Git.
