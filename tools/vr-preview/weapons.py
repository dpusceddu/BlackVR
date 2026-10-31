"""Handle every first-level weapon in the preview the way a player does.

Targets come from what the game draws (the drawn_* state fields), never from the interaction
logic's own constants, and the hands miss them by a few centimetres and degrees and keep
moving. A disagreement between the drawn gun and the logic therefore fails here instead of
in the headset.

Which bones count as ammunition is still decided by name, so a part of the ammunition the
names miss (left floating in the gun) is not caught here.

    python3 tools/vr-preview/weapons.py [--seed N] [--trials N] [--keep] [BG1_AK1 ...]
"""
import argparse, math, random, sys
from pathlib import Path
from preview import Hand, Pose, Preview, POUCH, add, cross, dot, frame, length, qangle, qaxis, qeuler, qmul, qrot, scale, sub, unit

# Every weapon type. Guns another level carries are streamed from it (see BLACK_VR_GIVE).
WEAPONS = ['BG1_PST', 'BG1_SHG', 'BG1_AK1', 'BG1_SMG', 'BG1_RPG', 'BG1_SNR', 'BG1_ASR', 'BG1_HVY', 'BG1_BNS',
           'BG1_SM3', 'BG1_P90', 'BG1_M16', 'BG1_GK1', 'BG1_MP1', 'BG1_GRL', 'BG1_MGN', 'BG1_RM1']
GRIP_TOLERANCE = .015     # drawn rear palm to the right controller
HAND_JITTER = .015        # left-hand miss while braced; at the closest the window allows it turns the aim
SUPPORT_TOLERANCE = .04   # drawn support palm from the left controller, across and along the barrel
BASE = (.18, 1.32, -.32)  # right controller for a relaxed aim straight ahead
REST = (-.30, 1.15, -.15) # left controller out of the way

class Run:
    def __init__(self, preview, rng, out):
        self.p, self.rng, self.out = preview, rng, out; self.results = []
    def check(self, weapon, name, ok, detail=''):
        self.results.append((weapon, name, ok, detail))
        print(f'  {"ok  " if ok else "FAIL"} {name}{": " + detail if detail else ""}', flush=True)
        if not ok: self.p.snapshot(self.out / f'{weapon}-{name.replace(" ", "-")}.bmp')
        return ok
    def info(self, name, detail): print(f'  info {name}: {detail}', flush=True)

    # Random misses a player makes.
    def jitter(self, metres):
        v = (self.rng.gauss(0, 1), self.rng.gauss(0, 1), self.rng.gauss(0, 1))
        return scale(unit(v), self.rng.uniform(0, metres))
    def twist(self, degrees):
        return qaxis((self.rng.gauss(0, 1), self.rng.gauss(0, 1), self.rng.gauss(0, 1)), self.rng.uniform(0, degrees))
    def across(self, axis, metres):
        v = (self.rng.gauss(0, 1), self.rng.gauss(0, 1), self.rng.gauss(0, 1))
        return scale(unit(sub(v, scale(axis, dot(v, axis)))), self.rng.uniform(0, metres))

    def relax(self):
        self.p.left = Hand(REST); self.p.right = Hand(BASE); return self.p.step()

    def gun_for(self, s, right):
        """The tracked gun for a right controller pose: the rear palm sits on the grip."""
        rear = s.vec('rear_palm') if s.flag('registered') else (0, 0, 0)
        return Pose(sub(right.position, qrot(right.rotation, rear)), right.rotation)

    def grip(self, weapon):
        worst = 0.0
        for yaw, pitch in [(0, 0), (-25, 5), (20, -15), (10, 20), (-15, -25)]:
            self.p.left = Hand(REST)
            self.p.right = Hand(add(BASE, self.jitter(.03)), qeuler(yaw, pitch, self.rng.uniform(-10, 10)))
            s = self.p.step()
            worst = max(worst, float(s.get('drawn_rear_distance', 'nan')))
        self.check(weapon, 'grip on controller', worst < GRIP_TOLERANCE, f'drawn rear palm up to {worst*100:.1f} cm from the right grip')

    def support(self, weapon):
        """Brace, then aim around, shoulder the gun and slide the hand along the fore-end."""
        s = self.relax(); support = s.vec('support_palm'); right = Pose(BASE)
        back, front = min(.10, float(s['support_back']) - .015), min(.08, float(s['support_front']) - .02)
        gun = self.gun_for(s, right)
        self.p.left = Hand(gun.apply(add(support, self.jitter(.02))), qmul(right.rotation, self.twist(20)), grip=0)
        self.p.step(); self.p.left.grip = 1.0; s = self.p.step()
        if not self.check(weapon, 'support attaches', s.flag('two_handed'), f'left hand within 2 cm of the drawn support palm'):
            return
        held = True; worst_aim = worst_across = worst_along = worst_grip = 0.0
        for k in range(12):
            t = k / 11
            rotation = qeuler(25 * math.sin(2 * math.pi * t), 12 * math.sin(4 * math.pi * t), 6 * math.sin(6 * math.pi * t))
            right = Pose(add(BASE, (0, .05 * t, .15 * t), self.jitter(.01)), rotation)
            gun = self.gun_for(s, right)
            slide = (0, 0, back - (back + front) * math.sin(math.pi * t))  # along the fore-end, inside its window
            self.p.right = Hand(right.position, right.rotation)
            self.p.left = Hand(gun.apply(add(support, slide, self.jitter(.015))), qmul(rotation, self.twist(20)), grip=1.0)
            s = self.p.step()
            held = held and s.flag('two_handed')
            if not s.flag('two_handed'):
                self.check(weapon, 'support holds while aiming', False, f'let go at frame {k}'); return
            drawn = s.pose('drawn_aim')
            worst_aim = max(worst_aim, math.degrees(math.acos(max(-1, min(1, dot(qrot(drawn.rotation, (0, 0, -1)), qrot(rotation, (0, 0, -1))))))))
            worst_grip = max(worst_grip, float(s['drawn_rear_distance']))
            error = s.vec('drawn_support_error')
            worst_across = max(worst_across, math.hypot(error[0], error[1])); worst_along = max(worst_along, abs(error[2]))
        self.check(weapon, 'support holds while aiming', held, f'12 frames of aiming, shouldering and sliding {back*100:.0f} cm back to {front*100:.0f} cm forward')
        # The aim follows the line between the hands, so the left hand's miss turns it by up to
        # atan(miss / spacing) at the closest spacing reached, plus the right hand's 1 cm.
        rear = s.vec('rear_palm'); spacing = abs(support[2] - rear[2]) - back
        tolerance = math.degrees(math.atan((HAND_JITTER + .01) / spacing)) + 1
        self.check(weapon, 'grip stays on the controller while braced', worst_grip < GRIP_TOLERANCE, f'drawn rear palm up to {worst_grip*100:.1f} cm from the right grip')
        self.check(weapon, 'aim follows the hands', worst_aim < tolerance, f'up to {worst_aim:.1f} degrees off, allowed {tolerance:.1f} at {spacing*100:.0f} cm spacing')
        # A pump gun draws the hand on the pump wherever the controller holds the fore-end.
        pump = s.flag('pump')
        self.check(weapon, 'drawn support hand', worst_across < SUPPORT_TOLERANCE and (pump or worst_along < SUPPORT_TOLERANCE),
                   f'up to {worst_across*100:.1f} cm across and {worst_along*100:.1f} cm along the barrel from the left controller'
                   + (' (on the pump)' if pump else ''))
        self.p.left = Hand(REST); self.p.step()

    def take(self, weapon):
        self.p.left = Hand(POUCH, grip=0); self.p.step()
        self.p.left.grip = 1.0; s = self.p.step()
        self.check(weapon, 'take ammunition', s.get('reload_phase') == 'insert ammunition', s.get('reload_phase', ''))
        return s

    def eject(self, weapon):
        self.p.right.primary = True; self.p.step(.6); self.p.right.primary = False; s = self.p.step()
        self.check(weapon, 'eject', s.get('reload_phase') == 'take ammunition from left hip', s.get('reload_phase', ''))
        if s.flag('breech'): self.breech(weapon, s, 'open', 1)

    def breech(self, weapon, s, state, fraction):
        """The drawn barrel or cylinder stands where the logic has the breech."""
        drawn = float(s.get('drawn_breech', 'nan'))
        self.check(weapon, f'breech drawn {state}', abs(drawn - fraction) < .05, f'drawn {drawn:.2f} of fully open')

    def insert(self, weapon, trial):
        """Carry the drawn ammunition onto the drawn seat along the well and push it home."""
        s = self.p.state(); gun = s.pose('drawn_aim'); hand_now = self.p.left.pose
        if 'drawn_seat_error' in s:
            error = float(s['drawn_seat_error'])
            self.check(weapon, 'drawn seat matches the logic', error < .01, f'{error*100:.1f} cm apart')
        if 'drawn_seat' in s and 'drawn_hand' in s:
            item = Pose(s.vec('drawn_hand'), frame(s.vec('drawn_hand_y'), s.vec('drawn_hand_z')))
            seat = Pose(s.vec('drawn_seat'), frame(s.vec('drawn_seat_y'), s.vec('drawn_seat_z')))
            source = 'drawn seat'
        else:
            # Nothing is drawn inserted (a shotgun's tube), so aim the interaction's own ammunition.
            item = hand_now.inverse() * s.pose('logic_held')
            seat = Pose(s.vec('seat'), s.vec('seat_rotation')); source = 'logic seat (nothing drawn inserted)'
        if 'drawn_held_error' in s:
            error = float(s['drawn_held_error'])
            self.check(weapon, 'drawn ammunition matches the logic', 0 <= error < .01, f'{error*100:.1f} cm apart in the hand')
            rigid = float(s['drawn_rigid_error'])
            self.check(weapon, 'drawn ammunition stays in one piece', rigid < .005, f'parts {s.get("drawn_ammo")} spread {rigid*100:.1f} cm')
        open_ = s.vec('feed_open'); seated = s.vec('seat'); axis = unit(sub(seated, open_)); travel = length(sub(seated, open_))
        miss = self.twist(15); offset = self.across(axis, .012)
        captured_at = None
        for depth in (-.8, -.2, .3, .7, 1.0, 1.3):
            target = Pose(add(seat.position, scale(axis, (depth - 1) * travel), offset), qmul(miss, seat.rotation))
            hand = gun * target * item.inverse()
            self.p.left = Hand(hand.position, hand.rotation, grip=1.0); s = self.p.step()
            if captured_at is None and s.flag('captured'): captured_at = depth
            if depth == -.2: reading = s.get('socket_reading', '')
            if s.get('reload_phase') not in ('insert ammunition', 'seating ammunition'): break
        self.check(weapon, f'insert {trial}', s.get('reload_phase') in ('ready', 'operate slide / bolt'),
                   f'aimed at the {source}, {qangle(miss, (0, 0, 0, 1)):.0f} degrees and {length(offset)*100:.1f} cm off; '
                   f'captured at depth {captured_at}; ended {s.get("reload_phase")}'
                   + ('' if captured_at is not None else f'; socket read alignment,key,depth,lateral {reading} just outside'))
        self.p.left = Hand(REST); return self.p.step()

    def rack(self, weapon):
        s = self.p.state(); gun = s.pose('drawn_aim'); rest = s.vec('action'); axis = s.vec('rail_axis'); travel = float(s['rail_travel'])
        start = add(rest, self.jitter(.03))
        self.p.left = Hand(gun.apply(start), gun.rotation, grip=0); self.p.step()
        for f in (0, .4, .8, 1.25):
            self.p.left = Hand(gun.apply(add(start, scale(axis, f * travel), self.jitter(.008))), gun.rotation, grip=1.0); s = self.p.step()
        self.check(weapon, 'rack', s.flag('can_fire'), f'pulled from 3 cm off the drawn rest; ended {s.get("reload_phase")}')
        self.p.left = Hand(REST); return self.p.step()

    def load(self, weapon, trial):
        """Insert, then operate the action if the load needs it (a breech always closes)."""
        s = self.insert(weapon, trial)
        if s.get('reload_phase') == 'operate slide / bolt': s = self.rack(weapon)
        if s.flag('breech'): self.breech(weapon, self.p.step(), 'closed', 0)
        return s

    def magazine(self, weapon):
        for trial in range(self.trials):
            s = self.relax(); total = int(s['clip']) + int(s['reserve'])
            self.eject(weapon); self.take(weapon); s = self.load(weapon, f'tactical {trial + 1}')
            self.check(weapon, f'rounds {trial + 1}', int(s['clip']) + int(s['reserve']) == total, f"{s['clip']}+{s['reserve']} of {total}")
        self.p.set_clip(0); self.relax(); self.eject(weapon); self.take(weapon); self.load(weapon, 'empty')

    def shotgun(self, weapon):
        """Fire, pump while braced, then push shells into the loading gate."""
        s = self.relax(); support = s.vec('support_palm'); right = Pose(BASE); gun = self.gun_for(s, right)
        brace = Hand(gun.apply(support), right.rotation, grip=1.0)
        self.p.left = brace; self.p.step(); self.p.right.trigger = .9; self.p.step(.3); self.p.right.trigger = 0; s = self.p.step()
        self.check(weapon, 'shot needs pumping', s.get('reload_phase') == 'operate slide / bolt' and s.flag('two_handed'), s.get('reload_phase', ''))
        axis = s.vec('rail_axis'); travel = float(s['rail_travel'])
        for f in (.5, 1.15, .6, 0):
            self.p.left = Hand(gun.apply(add(support, scale(axis, f * travel), self.jitter(.01))), right.rotation, grip=1.0); s = self.p.step()
        self.check(weapon, 'pump', s.flag('can_fire') and s.flag('two_handed'), f'ended {s.get("reload_phase")}, two-handed {s.get("two_handed")}')
        for trial in range(self.trials):
            s = self.relax(); before = int(s['clip'])
            if before >= int(s['capacity']): break
            self.take(weapon); s = self.insert(weapon, f'shell {trial + 1}')
            self.check(weapon, f'shell loads {trial + 1}', int(s['clip']) == before + 1, f"{before} -> {s['clip']}")

    def launcher(self, weapon):
        for trial in range(self.trials):
            self.p.set_clip(0); s = self.relax()
            self.take(weapon); s = self.insert(weapon, f'rocket {trial + 1}')
            self.check(weapon, f'rocket loads {trial + 1}', s.get('clip') == '1', s.get('clip', ''))

    def weapon(self, weapon):
        print(weapon, flush=True)
        if weapon != 'BG1_PST': self.p.give(weapon)
        self.grip(weapon)
        if self.p.state().flag('support'): self.support(weapon)
        else: self.info('support', 'skipped: no registered support palm on the gun')
        s = self.p.state()
        if not s.flag('socketed'):
            self.info('loading', 'skipped: this weapon still loads by releasing the grip near the well'); return
        if s.flag('pump'): self.shotgun(weapon)
        else: {'BG1_RPG': self.launcher}.get(weapon, self.magazine)(weapon)

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('weapons', nargs='*', default=WEAPONS)
    parser.add_argument('--seed', type=int, default=1); parser.add_argument('--trials', type=int, default=2)
    parser.add_argument('--keep', action='store_true', help='reuse the running preview instead of restarting it')
    args = parser.parse_args()
    p = Preview(); out = p.dir / 'weapon-checks'; out.mkdir(exist_ok=True)
    if not args.keep: p.restart()
    p.advance()
    run = Run(p, random.Random(args.seed), out); run.trials = args.trials
    for weapon in args.weapons:
        try: run.weapon(weapon)
        except Exception as error: run.check(weapon, 'completed', False, f'{type(error).__name__}: {error}')
    failed = [r for r in run.results if not r[2]]
    print(f'\n{len(run.results) - len(failed)}/{len(run.results)} checks passed' + (f'; failure snapshots in {out}' if failed else ''))
    for weapon, name, _, detail in failed: print(f'  FAIL {weapon} {name}: {detail}')
    return 1 if failed else 0

if __name__ == '__main__':
    sys.exit(main())
