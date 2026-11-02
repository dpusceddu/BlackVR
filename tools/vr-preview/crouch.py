"""Lower the head in the preview and check that the player's body follows it while the view stays on the head.

For each head height it prints the player's height (player+0x2E0) and the game's own, the collision
capsule built from it, and the eyes' height in the world. Lowering the head by d must lower the player's
height and the eyes by d, down to the lowest height, and leave the game's own height standing. Walking
while low must keep the feet on the floor.

    python3 tools/vr-preview/crouch.py [--keep] [--pictures DIR]
"""
import argparse, math, struct, time
from pathlib import Path
from preview import HEAD, Preview

HEIGHTS = [1.65, 1.55, 1.40, 1.20, 1.00, .80, .60, .45, 1.65]
STANDING, LOWEST = 1.65, .60  # kStandingHeight and kLowestHeight in src/game/vr.cpp

def capsule(guest, player):
    """The player's collision shape as sub_001BE010 sizes it: its centre's height and half its length."""
    shape = guest.u32(player + 0xB8)
    if guest.u32(guest.u32(shape + 0x58)) == 5: shape = guest.u32(guest.u32(shape + 0x40) + 0x30)
    return struct.unpack('<f', guest.read(shape + 0x34, 4))[0], struct.unpack('<f', guest.read(shape + 0x40, 4))[0]

def position(guest):
    """The player's feet in the world (player+0xA0)."""
    return struct.unpack('<3f', guest.read(guest.u32(0x2D45D4) + 0x30 + 0xA0, 12))

def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--keep', action='store_true', help='leave the preview running afterwards')
    parser.add_argument('--pictures', type=Path, help='copy a snapshot at each height here')
    args = parser.parse_args()
    p = Preview(); p.restart(); p.advance()
    p.give('BG1_AK1')  # waits until the player has control and the head drives the view
    failures = 0
    try:
        p.head_pitch = 0.0; s = p.step(1.0)
        eye0 = None
        for y in HEIGHTS:
            p.head = (HEAD[0], y, HEAD[2]); p.step(1.0); s = p.state()
            g = p.guest(); player = g.u32(0x2D45D4) + 0x30
            centre, half = capsule(g, player)
            # The eyes' height in the world: the camera, plus the head above the view's origin (level head).
            eye = float(s['camera_y']) + y - float(s['view_origin_y'])
            eye0 = eye if eye0 is None else eye0
            want = max(STANDING - (HEAD[1] - y), LOWEST)
            ok = abs(float(s['player_height']) - want) < .01 and abs(float(s['player_own_height']) - STANDING) < .01 \
                 and abs((eye - eye0) - (y - HEAD[1])) < .02
            failures += not ok
            print(f'{"ok  " if ok else "FAIL"} head {y:.2f}: height {s["player_height"]} (own {s["player_own_height"]}, want {want:.2f}), '
                  f'capsule centre {centre:.3f} half {half:.3f}, eyes {eye - eye0:+.3f} (want {y - HEAD[1]:+.3f})', flush=True)
            if args.pictures:
                args.pictures.mkdir(parents=True, exist_ok=True); time.sleep(2.2); p.snapshot(args.pictures / f'head-{y:.2f}.bmp')
        # Walk forward at the lowest height: the feet (the camera less the player's height) stay on the floor.
        p.head = (HEAD[0], LOWEST, HEAD[2]); s = p.step(1.0); feet = float(s['camera_y']) - float(s['player_height'])
        start = position(p.guest())
        p.left.stick_y = 1.0; p.step(1.5); p.left.stick_y = 0.0; s = p.step(1.0)
        walked = math.dist(start[::2], position(p.guest())[::2])
        dropped = float(s['camera_y']) - float(s['player_height']) - feet; ok = walked > .5 and abs(dropped) < .05; failures += not ok
        print(f'{"ok  " if ok else "FAIL"} walking at {LOWEST:.2f}: walked {walked:.2f} m, feet moved {dropped:+.3f} m', flush=True)
        p.head = HEAD; p.step(1.0)
    finally:
        if not args.keep: p.stop()
    print('crouch: passed' if not failures else f'crouch: {failures} failed')
    return 1 if failures else 0

if __name__ == '__main__':
    raise SystemExit(main())
