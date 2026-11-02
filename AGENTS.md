# Working on this repository

These rules apply to anyone changing this repository, human or agent.

## Commits

- One change per commit.
- The subject is an imperative sentence of 72 characters or fewer.
- The body says why the change was made and what was measured. VR_PLAN.md is not a changelog.
- No AI attribution lines.
- Never push. The maintainer pushes.

## Checks

- **`tools/check-vr.sh`** before every commit. It takes seconds and runs on macOS or Linux.
- **The weapon harness.** Run `tools/vr-preview/weapons.py` (Linux, about 12 minutes per seed) when a change touches weapon interaction, hand or arm placement, grip registration, reloads, the rig or ammunition. Seed 3 is enough for a change. Run seeds 3 and 8 before a merge or release. When you skip it, say so.
- **Visual changes.** Look at preview snapshots of the change.
- **Reporting.** Report build and preview results apart from what has been tried in a headset. Never claim headset behaviour that only the preview has shown.

## Preview hygiene

The preview is a second copy of the game, in its own folder with its own `black.toml` and `hdd`.

- Never write to the player's installed game, its saves or its running process. Only read them.
- Don't rebuild while a harness run is using the build.
- Stop every preview you start once you are done. `Preview.stop()` does this, and the weapon harness does it itself unless `--keep` is given. Check with `pgrep -af preview/black` that none is left.
- Previews left running overnight once filled a disk with screenshots. `XBE_SNAPSHOT` now keeps only the last 32, but an idle preview still holds the GPU.

## Documentation

| File | Contents |
| --- | --- |
| [README.md](README.md) | The port: features, requirements, building |
| [VR_README.md](VR_README.md) | Players: setup, controls, support, limitations |
| [VR_PLAN.md](VR_PLAN.md) | Workstreams, acceptance and the open-work list. Update an item's state instead of adding sections |
| [docs/vr-notes.md](docs/vr-notes.md) | How each subsystem works, with guest addresses and measurements. Rewrite the section concerned so it describes the code as it is |

Keep machine names, local paths and personal notes out of these files. `.local/` is ignored and is the place for captures, logs and private notes. Game assets and generated code never go into Git.
