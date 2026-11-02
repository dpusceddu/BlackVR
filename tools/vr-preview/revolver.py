"""Open the revolver's cylinder in the preview and tip its muzzle up, as a player empties it.

Gives BG1_MGN and holds it in front of the face: shut, then opened with right A held (the last speedloader must
stay in the cylinder), tipped 30 degrees up (still in), then 60 degrees up (it falls out), then a second on. For
each it prints the reload phase, how far the drawn cylinder stands open, whether the speedloader is in or falling
and where, and the rounds, and copies a snapshot.

    python3 tools/vr-preview/revolver.py [--keep] [--pictures DIR]
"""
import argparse
from pathlib import Path
from preview import HEAD, Hand, Preview, qeuler
from weapons import REST

GUN = 'BG1_MGN'
HELD = (.06, 1.50, -.22)  # right controller close in front of the face
YAW = 80                  # the gun turned to point left, its left side (where the cylinder swings out) to the eyes
# name, muzzle pitch in degrees, seconds held, whether the speedloader must still be in the cylinder
STATES = (('shut', 0, 1.0, False), ('open', 0, 1.0, True), ('up-30', 30, .5, True), ('up-60', 60, .15, False),
          ('emptied', 60, 1.0, False))

def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--keep', action='store_true', help='leave the preview running afterwards')
    parser.add_argument('--pictures', type=Path, help='copy a snapshot of each state here')
    args = parser.parse_args()
    p = Preview(); p.restart(); p.advance()
    failures = 0
    try:
        p.left = Hand(REST); p.right = Hand(HELD, qeuler(YAW, 0)); p.head, p.head_pitch = HEAD, -30.0
        p.give(GUN)
        for name, pitch, hold, kept in STATES:
            if name == 'open':
                p.right.primary = True; p.step(.6); p.right.primary = False
            p.right = Hand(HELD, qeuler(YAW, pitch)); s = p.step(hold)
            in_cylinder = s.flag('spent_in')
            ok = in_cylinder == kept and (name == 'shut') == (s.get('reload_phase') == 'ready')
            failures += not ok
            print(f"{'ok  ' if ok else 'FAIL'} {name}: phase {s.get('reload_phase')}, cylinder "
                  f"{float(s.get('drawn_breech', 'nan')):.2f} open, speedloader in {int(in_cylinder)}, falling "
                  f"{s.get('magazine_dropping')} at {s.get('magazine_at')}, rounds {s.get('clip')}+{s.get('reserve')}", flush=True)
            if args.pictures:
                args.pictures.mkdir(parents=True, exist_ok=True); p.snapshot(args.pictures / f'{name}.bmp')
    finally:
        if not args.keep: p.stop()
    print('revolver: passed' if not failures else f'revolver: {failures} failed')
    return 1 if failures else 0

if __name__ == '__main__':
    raise SystemExit(main())
