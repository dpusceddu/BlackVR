#!/usr/bin/env python3
"""Replay a headset recording (src/vr/recording.h) without a headset.

    replay.py RECORDING.bvr [--exe PATH] [--data DIR] [--from S] [--to S] [--give BG1_XXX] [--every S] [--out DIR]
      --exe PATH      built black executable (default: $BLACK_EXE, or out/build/release/black in the repo)
      --data DIR      data folder with black.toml and hdd/ (default: $BLACK_REPLAY_DATA, or .local/replay)
      --seed-hdd DIR  hdd/ directory copied into --data/hdd on first run if --data/hdd is absent
      --from S --to S stretch to play, seconds from the recording's first frame
      --give BG1_XXX  weapon to hand the player (default: the recording's weapon at --from)
      --every S       seconds between window pictures (default .1)
      --out DIR       where the replay's pictures and its own recording go (default: <data>/replays/<name>-<from>)
      --timeout S     seconds to wait for gameplay before failing (default 240)
      --no-xvfb       run directly on the active display instead of xvfb-run

Runs the game with SDL audio off, presses through the title to a new game, gives the weapon, waits for it, then plays
the stretch and stops. Nothing outside --data and --out is written, and only the started process group is stopped.
"""
import argparse, os, re, shutil, signal, struct, subprocess, sys, time
from pathlib import Path

repo = Path(__file__).resolve().parents[2]
ap = argparse.ArgumentParser()
ap.add_argument('recording')
ap.add_argument('--exe', default=os.environ.get('BLACK_EXE', str(repo / 'out/build/release/black')))
ap.add_argument('--data', default=os.environ.get('BLACK_REPLAY_DATA', str(repo / '.local/replay')))
ap.add_argument('--seed-hdd', default=None)
ap.add_argument('--from', dest='start', type=float, default=0)
ap.add_argument('--to', type=float, default=None)
ap.add_argument('--give')
ap.add_argument('--every', type=float, default=.1)
ap.add_argument('--out')
ap.add_argument('--timeout', type=float, default=240)
ap.add_argument('--no-xvfb', action='store_true')
a = ap.parse_args()

exe = Path(a.exe).resolve()
rec = Path(a.recording).resolve()
if not exe.exists(): sys.exit(f'no build at {exe} (pass --exe PATH)')
if not rec.exists(): sys.exit(f'no recording at {rec}')

def chunks(path):
    d = path.read_bytes()
    if d[:8] != b'BVRREC01': sys.exit(f'{path} is no recording')
    at = 8
    while at + 8 <= len(d):
        tag = d[at:at+4].decode('latin1'); size = struct.unpack_from('<I', d, at+4)[0]
        yield tag, d[at+8:at+8+size]; at += 8 + size

first = None; last = 0; states = []
for tag, body in chunks(rec):
    if tag in ('TRAK', 'STAT'):
        t = struct.unpack_from('<d', body)[0]
        if tag == 'TRAK':
            first = t if first is None else first; last = t
        else: states.append((t, body[8:].decode('latin1')))
if first is None: sys.exit('the recording holds no tracking')
stop = min(a.to if a.to is not None else last - first, last - first)
give = a.give
if not give:
    weapons = [(t, m.group(1)) for t, line in states if (m := re.search(r'weapon=(\S+)', line))]
    before = [w for t, w in weapons if t - first <= a.start + .001]
    give = before[-1] if before else weapons[0][1] if weapons else None
if not give: sys.exit('no weapon in the recording; pass --give')

run = Path(a.data).resolve()
run.mkdir(parents=True, exist_ok=True)
if a.seed_hdd and not (run / 'hdd').exists():
    shutil.copytree(Path(a.seed_hdd).resolve(), run / 'hdd')
# the game's code is read beside its data
game_so = exe.parent / 'Black.so'
if game_so.exists():
    (run / 'Black.so').unlink(missing_ok=True)
    (run / 'Black.so').symlink_to(game_so)
(run / 'black.toml').write_text('display_mode = "windowed"\nwidth = 1920\nheight = 1080\nfps_cap = 0\nvsync = false\n'
                                'skip_intros = true\npause_on_focus_loss = false\nhdr_output = false\n')
out = Path(a.out).resolve() if a.out else run / 'replays' / f'{rec.stem}-{a.start:g}'
if out.exists(): shutil.rmtree(out)
(out / 'shots').mkdir(parents=True)
go, pad = run / 'go', run / 'pad.txt'
for f in (go, pad): f.unlink(missing_ok=True)

env = os.environ | dict(BLACK_DATA_DIR=str(run), BLACK_VR='0', SDL_AUDIO_DRIVER='dummy',
                        BLACK_VR_REPLAY=str(rec), BLACK_VR_REPLAY_FROM=str(a.start), BLACK_VR_REPLAY_TO=str(stop),
                        BLACK_VR_REPLAY_GO=str(go), BLACK_VR_REPLAY_PAD=str(pad), BLACK_VR_REPLAY_SHOTS=str(out / 'shots'),
                        BLACK_VR_REPLAY_EVERY=str(a.every), BLACK_VR_RECORD=str(out), BLACK_VR_GIVE=give)
env.pop('BLACK_VR_REQUIRED', None)
env.setdefault('XDG_RUNTIME_DIR', f'/run/user/{os.getuid()}')

cmd = []
if not a.no_xvfb:
    if not shutil.which('xvfb-run'): sys.exit('xvfb-run not found (install xvfb or pass --no-xvfb)')
    env['SDL_VIDEODRIVER'] = 'x11'
    cmd += ['xvfb-run', '--auto-servernum', '--server-args=-screen 0 1920x1080x24 -nolisten tcp']
if shutil.which('nice'):
    cmd += ['nice', '-n', '10']
cmd.append(str(exe))

log = (out / 'run.log').open('w')
p = subprocess.Popen(cmd, env=env, cwd=run, stdin=subprocess.DEVNULL, stdout=log,
                     stderr=subprocess.STDOUT, start_new_session=True)
print(f'replay: pid {p.pid}, {rec.name} {a.start:g}..{stop:g} s with {give}, out {out}', flush=True)

def stop_game():
    # the process group this script started: xvfb-run, its X server and the game
    for sig in (signal.SIGTERM, signal.SIGKILL):
        try: os.killpg(p.pid, sig)
        except ProcessLookupError: return
        for _ in range(50):
            if p.poll() is not None: return
            time.sleep(.1)

presses = {'PressStart': 'START', 'IntroCredits': 'A', 'blacktitlemenu2': 'A', 'Difficulty': 'A', 'FMVPlayer': 'START'}
try:
    began = time.monotonic(); next_press = 0; page = ''; given_at = None; immersive = False
    while True:
        if p.poll() is not None: sys.exit(f'the game stopped ({p.returncode}); see {out}/run.log')
        if time.monotonic() - began > a.timeout: sys.exit(f'no gameplay after {a.timeout:g} s; see {out}/run.log')
        text = (out / 'run.log').read_text(errors='replace')
        scenes = re.findall(r"VR scene: (\w+) \(.*page '([^']*)'\)", text)
        if scenes: immersive = scenes[-1][0] == 'immersive'; page = scenes[-1][1]
        if given_at is None and re.search(rf'VR give: {re.escape(give)}', text): given_at = time.monotonic()
        # the head drives the game's view once the level's opening notice is dismissed
        ready = re.findall(r'VR replay: gameplay (\d), game head (\d)', text)
        live = bool(ready) and ready[-1] == ('1', '1')
        if given_at and live and time.monotonic() - given_at > 6: break
        press = presses.get(page) if not immersive else 'A' if not live else None
        if press and time.monotonic() >= next_press:
            pad.write_text(press + ' 250\n'); next_press = time.monotonic() + 4
        time.sleep(.5)
    go.touch(); print(f'replay: playing after {time.monotonic() - began:.0f} s', flush=True)
    time.sleep(stop - a.start + 1.5)
finally:
    stop_game()
print(f'replay: {len(list((out / "shots").glob("*.bmp")))} pictures, recording {", ".join(f.name for f in out.glob("*.bvr"))}')
