"""Look through the sniper rifle's scope in the preview and measure what it costs.

Gives BG1_SNR and holds it level, then compares the rifle at rest with the right eye 7 cm behind the eyepiece,
looking down the scope, at the first zoom and after the right stick steps it to X5, then 1 cm off the scope's
axis, where the picture must still fill the lens inside its round edge. For each it prints the
renderer's draws and CPU milliseconds a frame (from XBE_PERF), how squarely the eye sits at the scope, the game's
zoom and the scope picture's field, and copies a snapshot. At the eye the game must aim (zoom over 1); at rest not.
Last it looks at the rifle from 30 cm to its right, where the model has few faces and VR mirrors its left side
(`open_side` must be on).

    python3 tools/vr-preview/scope.py [--keep] [--pictures DIR]
"""
import argparse, math, os, re, struct, time
from pathlib import Path
from preview import HEAD, Hand, Preview, qeuler, qrot, sub
from weapons import REST

GUN = 'BG1_SNR'
AIM = (.12, 1.50, -.30)  # right controller with the rifle level, its scope in front of the right eye

def perf(log, since):
    """Average per-frame host milliseconds and draws over the perf lines logged after `since` seconds."""
    host, draws = [], []
    for line in log.read_text(errors='replace').splitlines():
        m = re.match(r'\[\s*([\d.]+)\] perf: ([\d.]+) fps [\d.]+ ms/frame \| host ([\d.]+)', line)
        if m and float(m[1]) > since: host.append(float(m[3]))
        m = re.match(r'\[\s*([\d.]+)\] perf: per frame (\d+) draws', line)
        if m and float(m[1]) > since: draws.append(float(m[2]))
    mean = lambda v: sum(v) / len(v) if v else float('nan')
    return mean(host), mean(draws)

def log_clock(log):
    """The latest timestamp in the run log, the game's clock."""
    stamps = re.findall(r'^\[\s*([\d.]+)\]', log.read_text(errors='replace'), re.M)
    return float(stamps[-1]) if stamps else 0.0

def matrix(guest, address):
    m = list(struct.unpack('<16f', guest.read(address, 64)))
    m[3] = m[7] = m[11] = 0.0; m[15] = 1.0  # W lanes carry flags; these are affine
    return m

def zoom(guest):
    player = guest.u32(0x2D45D4) + 0x30; weapon = guest.u32(player + 0x29C)
    data = guest.u32(weapon + 0xEC)
    return struct.unpack('<f', guest.read(data + 0xB4, 4))[0]

def behind_eyepiece(p, s, relief=.07, off=0.0):
    """Put the head so its right eye is `relief` behind the eyepiece and `off` to the right of its axis, looking
    down the scope."""
    lens = s.pose('scope_eyepiece')
    forward = qrot(lens.rotation, (0, 0, -1))
    p.head_yaw = math.degrees(math.atan2(-forward[0], -forward[2])); p.head_pitch = math.degrees(math.asin(forward[1]))
    eye = lens.apply((off, 0, relief))
    p.head = sub(eye, qrot(qeuler(p.head_yaw, p.head_pitch), (.032, 0, 0)))

def beside(p, s, out=.30, ahead=.25):
    """Put the head `out` to the right of the eyepiece and `ahead` of it towards the muzzle, looking at the rifle."""
    lens = s.pose('scope_eyepiece')
    left = qrot(lens.rotation, (-1, 0, 0))
    p.head_yaw = math.degrees(math.atan2(-left[0], -left[2])); p.head_pitch = 0.0
    p.head = lens.apply((out, 0, -ahead))

def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--keep', action='store_true', help='leave the preview running afterwards')
    parser.add_argument('--pictures', type=Path, help='copy a snapshot of each state here')
    args = parser.parse_args()
    os.environ['XBE_PERF'] = '1'
    p = Preview(); p.restart(); p.advance()
    log = p.dir / 'run.log'
    failures = 0
    try:
        p.left = Hand(REST); p.right = Hand(AIM); p.head_pitch = 0.0; s = p.give(GUN)
        print(f'{GUN}: aim zoom {zoom(p.guest()):.2f}', flush=True)
        for name in ('rest', 'at-eye', 'at-eye-x5', 'at-eye-off', 'rest-again', 'right-side'):
            if name == 'at-eye-x5':  # still at the eye, once the first zoom has settled the right stick up steps it
                p.right.stick_y = 1.0; p.step(.5); p.right.stick_y = 0.0
            elif name == 'at-eye-off':
                behind_eyepiece(p, p.state(), off=.01)
            else:
                p.head, p.head_yaw, p.head_pitch = HEAD, 0.0, 0.0
                if name == 'at-eye': behind_eyepiece(p, p.step(1.0))
                if name == 'right-side': beside(p, p.step(1.0))
            s = p.step(2.0)
            if name.startswith('at-eye'): behind_eyepiece(p, s, off=.01 if name == 'at-eye-off' else 0); s = p.step(1.0)
            since = log_clock(log); time.sleep(4.5)
            host, draws = perf(log, since)
            s = p.state()
            at_eye, field, game_zoom = float(s['scope_at_eye']), float(s['scope_field']), float(s['zoom'])
            want = name.startswith('at-eye')
            ok = (at_eye > .5) == want and (game_zoom > 1.5) == want and (name != 'at-eye-x5' or game_zoom > 4)
            ok = ok and s['open_side'] == '1'
            failures += not ok
            print(f'{"ok  " if ok else "FAIL"} {name}: {host:.2f} ms host a frame, {draws:.0f} draws a frame; '
                  f'at eye {at_eye:.2f}, zoom {game_zoom:.2f}, picture half field {math.degrees(math.atan(field)):.1f} degrees, '
                  f'open side {s["open_side"]}', flush=True)
            if args.pictures:
                args.pictures.mkdir(parents=True, exist_ok=True); p.snapshot(args.pictures / f'{name}.bmp')
    finally:
        if not args.keep: p.stop()
    print('scope: passed' if not failures else f'scope: {failures} failed')
    return 1 if failures else 0

if __name__ == '__main__':
    raise SystemExit(main())
