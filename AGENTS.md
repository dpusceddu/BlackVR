# Working on this repository

These rules apply to anyone changing this repository, human or agent.

## Scope

- Before coding, restate the request's scope in one line, for example "AK only; other guns unchanged".
- Build the option that was described first. Don't widen a change to more cases, or add a flag or an opt-in, unless asked.
- Take one request at a time: commit it before starting the next. Several requests in one working tree end in splitting diffs afterwards.

## Commits

- One change per commit.
- The subject is an imperative sentence of 72 characters or fewer.
- The body says why the change was made and what was measured.
- No AI attribution lines.
- Never push. The maintainer pushes.

## Checking a change

- **It has to build.** Build the change before committing it.
- **The headset decides.** The maintainer tries each change in the headset. Say what to try and what should happen.
- **Feel is settled in the headset.** Thresholds, timings and how a gesture or aim feels can only be judged there. Pick a value, say why, build it, and ask the maintainer to try it.
- **Report honestly.** Keep what was built apart from what has been tried in a headset. Never claim headset behaviour nobody has seen.
- **Leave the player's data alone.** Never write to saves, `black.toml` or a running game's process.
- **Status line.** End every report of finished work with the last commit, and whether anything is uncommitted.

## Documentation

| File | Contents |
| --- | --- |
| [README.md](README.md) | The port: features, requirements, building |
| [VR_README.md](VR_README.md) | Players: setup, controls, support, limitations |

Keep machine names, local paths and personal notes out of these files. `.local/` is ignored and is the place for captures, logs and private notes. Game assets and generated code never go into Git.
