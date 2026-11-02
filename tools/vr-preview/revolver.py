"""Open the revolver's cylinder in the preview with a flick, empty it by tipping the muzzle up and flick it shut.

Gives BG1_MGN and holds it in front of the face. From shut it flicks the gun 60 degrees to the left in a tenth of a
second, the game easing the hand between poses (turn_seconds), and as quickly back: the cylinder must open and
stay open, the last speedloader still in it. Tipped 30 degrees up the speedloader stays in; at 60 it falls out.
Last a flick to the right shuts the empty cylinder. For each it prints the reload phase, how far the drawn
cylinder stands open, whether the speedloader is in or falling and where, and the rounds, and copies a snapshot.

    python3 tools/vr-preview/revolver.py [--keep] [--pictures DIR]
"""
import argparse
from pathlib import Path
from preview import HEAD, Hand, Preview, qeuler
from weapons import REST

GUN = 'BG1_MGN'
HELD = (.06, 1.50, -.22)  # right controller close in front of the face
YAW = 80                  # the gun turned to point left, its left side (where the cylinder swings out) to the eyes
# name, muzzle pitch in degrees, roll before the state (positive to the left, flicked in a tenth of a second and
# as quickly back), seconds held, whether the cylinder must be open, whether the speedloader must be in it
STATES = (('shut', 0, 0, 1.0, False, False), ('flick-open', 0, 60, 1.0, True, True), ('up-30', 30, 0, .5, True, True),
          ('up-60', 60, 0, .15, True, False), ('emptied', 60, 0, 1.0, True, False), ('flick-shut', 0, -60, 1.0, False, False))

def flick(p, pitch, roll):
    """From a hand held still, roll the gun `roll` degrees in 0.1 s and, 0.3 s later, as quickly back."""
    p.right = Hand(HELD, qeuler(YAW, pitch)); p.step(.6)
    p.right = Hand(HELD, qeuler(YAW, pitch, roll), turn_seconds=.1); p.step(.3)
    p.right = Hand(HELD, qeuler(YAW, pitch), turn_seconds=.1); p.step(.3)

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
        for name, pitch, roll, hold, opened, kept in STATES:
            if roll: flick(p, pitch, roll)
            p.right = Hand(HELD, qeuler(YAW, pitch)); s = p.step(hold)
            in_cylinder = s.flag('spent_in')
            ok = in_cylinder == kept and opened == (s.get('reload_phase') != 'ready')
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
