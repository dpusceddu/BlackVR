"""Handle every weapon type in the preview the way a player does.

Targets come from what the game draws (the drawn_* state fields), never from the interaction
logic's own constants, and the hands miss them by a few centimetres and degrees and keep
moving. A disagreement between the drawn gun and the logic therefore fails here instead of
in the headset.

Which bones count as ammunition is still decided by name, so a part of the ammunition the
names miss (left floating in the gun) is not caught here.

    python3 tools/vr-preview/weapons.py [--seed N] [--trials N] [--keep] [BG1_AK1 ...]
"""
import argparse, math, random, struct, sys, time
from pathlib import Path
from preview import Hand, Pose, Preview, POUCH, add, cross, dot, frame, length, qangle, qaxis, qconj, qeuler, qmul, qrot, scale, sub, unit

# Every weapon type. Guns another level carries are streamed from it (see BLACK_VR_GIVE).
WEAPONS = ['BG1_PST', 'BG1_SHG', 'BG1_AK1', 'BG1_SMG', 'BG1_RPG', 'BG1_SNR', 'BG1_ASR', 'BG1_HVY', 'BG1_BNS',
           'BG1_SM3', 'BG1_P90', 'BG1_M16', 'BG1_GK1', 'BG1_MP1', 'BG1_GRL', 'BG1_MGN', 'BG1_RM1']
GRIP_TOLERANCE = .015     # drawn rear palm to the right controller
SUPPORT_TOLERANCE = .04   # drawn support palm from the gun's support palm
# Includes the pose file's 100 ms poll and the diagnostic file's 250 ms cadence.
EARLY_GRIP_RESPONSE = .75
EQUIP_CLIPS = ('_S_102', '_S_103', '_S_172', '_S_173')
# Guns whose idle flourish moves the parts the hands work: the revolver's speedloader and cylinder, a slide.
IDLE_CHECKS = ('BG1_MGN', 'BG1_ASR')
IDLE_TOLERANCE = .01      # a gun part's furthest from where it rests, against the gun, through its idle
HOLD_CHECKS = ('BG1_MGN', 'BG1_RM1') # guns whose left wrist must not turn when the hand closes on their ammunition
HOLD_TOLERANCE = 1.0      # degrees the wrist's bend from its forearm may change as it does
BASE = (.18, 1.32, -.32)  # right controller for a relaxed aim straight ahead
REST = (-.30, 1.15, -.15) # left controller out of the way
# BG1_HVY's native reload, sampled in the preview: the left hand on the box (its pivot from the wrist), and on the feed
# cover's rear edge (the edge from the wrist, and the hand's turn in the gun with the cover shut).
BOX_HOLD = Pose((.11, -.033, .01))
COVER_HOLD = (.028, .037, -.062)
COVER_TURN = (.5804, -.5761, -.3022, .4898)

class Run:
    def __init__(self, preview, rng, out):
        self.p, self.rng, self.out = preview, rng, out; self.results = []
    def check(self, weapon, name, ok, detail=''):
        self.results.append((weapon, name, ok, detail))
        print(f'  {"ok  " if ok else "FAIL"} {name}{": " + detail if detail else ""}', flush=True)
        if not ok: self.p.snapshot(self.out / f'{weapon}-{name.replace(" ", "-")}.bmp')
        return ok
    def info(self, name, detail): print(f'  info {name}: {detail}', flush=True)

    def placed(self, s):
        return s.flag('registered') and float(s.get('drawn_rear_distance', 'inf')) < GRIP_TOLERANCE

    def visible_grip(self, s, weapon):
        return (s.get('weapon_name') == weapon and s.get('rig_generation') == s.get('weapon_generation') and
                int(s.get('rig_palm_steady', -1)) >= 3 and 'drawn_rear_distance' in s)

    def equip(self, weapon):
        """Observe the draw animation too; waiting for a settled give would hide bad placement."""
        s = self.relax(); owned = self.p.inventory()
        if s.get('weapon_name') == weapon and len(set(owned)) < 2:
            # A fresh level may have only this gun. Add a distinct switch partner
            # before returning through the real inventory button.
            partner = 'BG1_PST' if weapon != 'BG1_PST' else 'BG1_SMG'
            self.info('equipping', f'add {partner} as a switch partner')
            (self.p.dir / 'give.txt').write_text(partner + '\n')
            end = time.monotonic() + 25
            while time.monotonic() < end:
                s = self.p.step(.25)
                if s.get('weapon_name') == partner and int(s.get('rig_steady', 0)) >= 10: break
            else: raise TimeoutError(f'{partner} switch partner did not equip')
        already = s.get('weapon_name') == weapon
        if already:
            self.info('equipping', f'{weapon} is already held')
        elif weapon in self.p.inventory():
            # Giving an already-owned type can duplicate it in both slots; a
            # later name-based switch test would then never leave that type.
            self.info('equipping', f'switch to owned {weapon}')
            self.p.left.secondary = True; self.p.step(.35); self.p.left.secondary = False
        else:
            (self.p.dir / 'give.txt').write_text(weapon + '\n')
        end = time.monotonic() + 25; samples = []; animations = []
        while time.monotonic() < end:
            s = self.p.step(.25)
            if self.visible_grip(s, weapon):
                samples.append((self.placed(s), s.vec('rear_palm')))
                animations.append((s.get('weapon_state'), s.get('weapon_animation', '')))
            if s.get('weapon_name') == weapon and (s.flag('registered') or weapon == 'BG1_PST') and int(s.get('rig_steady', 0)) >= 10: break
        else: raise TimeoutError(f'{weapon} did not finish equipping')
        if not already and weapon not in ('BG1_PST', 'BG1_SHG'):
            drift = max((length(sub(rear, s.vec('rear_palm'))) for _, rear in samples), default=math.inf)
            self.check(weapon, 'grip during pickup animation', bool(samples) and all(ok for ok, _ in samples) and drift < GRIP_TOLERANCE,
                       f'{len(samples)} visible samples; grip differs from settled placement by up to {drift*100:.1f} cm')
        if not already:
            self.check(weapon, 'pickup shows idle without a draw clip', bool(animations) and
                       all(state == '0' and name and not name.endswith(EQUIP_CLIPS) for state, name in animations), str(animations))
        return s

    def level_start(self):
        """A fresh level draws its first gun about half a second into play: it must show the idle instead."""
        s = self.relax(); weapon = s.get('weapon_name'); animations = set(); end = time.monotonic() + 4
        while time.monotonic() < end:
            s = self.p.step(.2)
            if s.get('weapon_name') == weapon: animations.add(s.get('weapon_animation', ''))
        self.check(weapon, 'level start shows idle without a draw clip', bool(animations) and
                   not any(name.endswith(EQUIP_CLIPS) for name in animations), str(sorted(animations)))

    def equip_cycle(self, weapon):
        """Switch away and back with an empty magazine using the actual inventory button."""
        s = self.relax(); rounds = int(s['clip']); reserve = int(s['reserve']); rear = s.vec('rear_palm')
        self.p.set_clip(0); self.p.step()
        def switch(back):
            self.p.left.secondary = True; self.p.step(.3); self.p.left.secondary = False
            end = time.monotonic() + 15; samples = []
            while time.monotonic() < end:
                s = self.p.step(.25)
                wanted = (s.get('weapon_name') == weapon) if back else (s.get('weapon_name') != weapon)
                if back and self.visible_grip(s, weapon):
                    samples.append(self.placed(s) and length(sub(s.vec('rear_palm'), rear)) < GRIP_TOLERANCE)
                if wanted and s.get('weapon_state') == '0' and (not back or self.visible_grip(s, weapon)):
                    return s, samples
            raise TimeoutError(f'{weapon} did not switch {"back" if back else "away"}')
        switch(False); s, samples = switch(True)
        self.check(weapon, 'empty switch-back stays on the hand', bool(samples) and all(samples) and self.placed(s),
                   f'{len(samples)} visible samples; drawn palm {float(s.get("drawn_rear_distance", "inf"))*100:.1f} cm from controller')
        self.check(weapon, 'empty switch-back keeps ammunition', s['clip'] == '0' and int(s['reserve']) == reserve)
        self.p.left = Hand(s.pose('drawn_aim').apply(s.vec('support_palm')), grip=1)
        started = time.monotonic(); end = started + EARLY_GRIP_RESPONSE; attached = False
        while time.monotonic() < end:
            s = self.p.step(.15)
            if s.flag('two_handed') and s.flag('drawn_two_handed'):
                attached = True; break
        self.check(weapon, 'empty switch-back accepts an immediate support grip', attached and time.monotonic()-started < EARLY_GRIP_RESPONSE and s['clip'] == '0',
                   f'{time.monotonic()-started:.2f}s including pose/diagnostic transport; {s.get("weapon_animation", "")}')
        self.p.snapshot(self.out / f'{weapon}-empty-switch-back.bmp')
        self.p.set_clip(rounds); self.relax()

    def early_support(self, weapon):
        """Close on the fore-end during the incoming animation, then keep holding."""
        s = self.relax(); rear, support = s.vec('rear_palm'), s.vec('support_palm')
        span = sub(support, rear)
        for delay in (0, .25, .6):
            self.p.left = Hand(REST, secondary=True); self.p.step(.35); self.p.left.secondary = False
            end = time.monotonic() + 15
            while time.monotonic() < end:
                s = self.p.step(.2)
                if s.get('weapon_name') != weapon and s.get('weapon_state') == '0': break
            else: raise TimeoutError(f'{weapon} did not switch away for early support')
            # The hand is open when this weapon becomes active: this is a fresh
            # attempt during its draw, not a grip carried closed from the old gun.
            self.p.left = Hand(add(BASE, span), secondary=True); self.p.step(.35); self.p.left.secondary = False
            end = time.monotonic() + 15
            while time.monotonic() < end:
                s = self.p.step(.1)
                if s.get('weapon_name') == weapon: break
            else: raise TimeoutError(f'{weapon} did not return for early support')
            if delay: s = self.p.step(delay)
            incoming = s.get('weapon_state') != '0'
            self.p.left.grip = 1; samples = []; transitioning = 0; started = time.monotonic(); first_brace = None; end = started + 4
            while time.monotonic() < end:
                s = self.p.step(.15)
                if s.flag('two_handed'):
                    # Diagnostics publish interaction before drawing. At the
                    # attachment boundary the cached mesh can still be free.
                    if not s.flag('drawn_two_handed'):
                        transitioning += 1; continue
                    if first_brace is None: first_brace = time.monotonic() - started
                    palm = add(s.vec('drawn_support_error'), s.pose('drawn_aim').local(s.pose('drawn_left').position))
                    samples.append((s.flag('support_ready'), length(sub(palm, support)),
                                    length(s.vec('support_shift')), length(sub(s.vec('rear_palm'), rear))))
            worst = [max((v[k] for v in samples), default=math.inf) for k in range(1, 4)]
            self.check(weapon, f'early support after {delay:.2f}s', bool(samples) and all(v[0] for v in samples) and
                       worst[0] < SUPPORT_TOLERANCE and worst[1] < .005 and worst[2] < GRIP_TOLERANCE and s.flag('two_handed'),
                       f'{len(samples)} rendered braced samples; {transitioning} waiting for draw; request during draw={incoming}; '
                       f'palm/shift/rear errors {worst[0]*100:.2f}/{worst[1]*100:.2f}/{worst[2]*100:.2f} cm')
            self.check(weapon, f'early support responds after {delay:.2f}s', first_brace is not None and first_brace < EARLY_GRIP_RESPONSE,
                       f'{first_brace:.2f}s including pose/diagnostic transport' if first_brace is not None else 'no rendered attachment')
            self.p.snapshot(self.out / f'{weapon}-early-support.bmp')
            self.p.left.grip = 0; self.p.step()
        self.relax()

    # Random misses a player makes.
    def jitter(self, metres):
        v = (self.rng.gauss(0, 1), self.rng.gauss(0, 1), self.rng.gauss(0, 1))
        return scale(unit(v), self.rng.uniform(0, metres))
    def twist(self, degrees):
        return qaxis((self.rng.gauss(0, 1), self.rng.gauss(0, 1), self.rng.gauss(0, 1)), self.rng.uniform(0, degrees))
    def across(self, axis, metres):
        v = (self.rng.gauss(0, 1), self.rng.gauss(0, 1), self.rng.gauss(0, 1))
        return scale(unit(sub(v, scale(axis, dot(v, axis)))), self.rng.uniform(0, metres))

    def glide(self, left, right, steps=6):
        """Move both hands to their next poses through intermediate ones, as hands move, not in one jump."""
        def blend(a, b, t):
            qa, qb = a.pose.rotation, b.pose.rotation
            if dot(qa, qb) < 0: qb = scale(qb, -1)
            q = add(scale(qa, 1 - t), scale(qb, t)); q = scale(q, 1 / length(q))
            return add(scale(a.pose.position, 1 - t), scale(b.pose.position, t)), q
        start_left, start_right = self.p.left, self.p.right
        for k in range(1, steps):
            t = k / steps
            self.p.left = Hand(*blend(start_left, left, t), grip=left.grip)
            self.p.right = Hand(*blend(start_right, right, t))
            self.p.send(.06)
        self.p.left, self.p.right = left, right
        return self.p.step()

    def relax(self):
        self.p.left = Hand(REST); self.p.right = Hand(BASE); return self.p.step()

    def debug_give(self, weapon):
        """Use the restored GIVE GUN selector, including the pause/resume path used in the headset."""
        self.relax()
        guest = self.p.guest(); table = guest.u32(guest.u32(0x2D12D0)); entries = guest.u32(table + 4)
        types = []
        for index in range(guest.read(table + 1, 1)[0]):
            key = int.from_bytes(guest.read(entries + index * 0x20, 8), 'little'); name = ''
            for _ in range(12):
                key, digit = divmod(key, 40); name = ' -/0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_'[digit] + name
            types.append(name.rstrip())
        target = types.index(weapon)
        def press(button, wait=.5):
            (self.p.dir / 'pad.txt').write_text(button + ' 180\n'); time.sleep(wait)
        for _ in range(4):
            if self.p.state(fresh=False).get('page') == 'PauseMenu': break
            press('START', 2)
        if self.p.state(fresh=False).get('page') != 'PauseMenu': raise TimeoutError('could not pause for GIVE GUN')
        for _ in range(3): press('DOWN')
        press('A', 1.5)  # Options
        for _ in range(6): press('DOWN')
        press('A', 1.5)  # VR Settings, immediately below Recomp Settings
        press('DOWN'); press('DOWN'); press('A', 1.5)  # VR Debug; GIVE GUN is its first row
        for _ in range(target + 1): press('RIGHT')  # NONE, then the native type order
        for _ in range(4): press('B', 1)
        end = time.monotonic() + 20
        while time.monotonic() < end:
            s = self.p.step(.3)
            if s.get('weapon_name') == weapon and s.get('page') == '' and int(s.get('rig_steady', 0)) >= 10:
                return s
        raise TimeoutError(f'{weapon} was not given through VR Debug')

    def owned_give(self):
        """Re-giving the SPAS used to release its live sound data, breaking fire and a later sniper give."""
        before = self.p.state(); inventory = self.p.inventory(); held = before['weapon']
        s = self.debug_give('BG1_SHG')
        self.check('BG1_SHG', 'give held gun refills without recreating it', s['weapon'] == held and
                   self.p.inventory() == inventory and s['clip'] == s['capacity'])
        self.p.right.trigger = .9; self.p.send(.2); self.p.right.trigger = 0; s = self.p.step(.5)
        self.check('BG1_SHG', 'fires after giving held gun', int(s['clip']) == int(s['capacity']) - 1)
        partner = next(gun for gun in inventory if gun != 'BG1_SHG')
        self.debug_give(partner); s = self.debug_give('BG1_SHG')
        self.check('BG1_SHG', 'give other owned gun switches existing slots', s['weapon'] == held and self.p.inventory() == inventory)
        s = self.debug_give('BG1_SNR')
        self.p.right.trigger = .9; self.p.send(.2); self.p.right.trigger = 0; s = self.p.step(.5)
        self.check('BG1_SNR', 'sniper give and fire after repeated SPAS give', int(s['clip']) == int(s['capacity']) - 1)
        self.debug_give('BG1_SHG'); self.relax()

    def recoil_grasp(self, weapon):
        """Keep the rendered shooting grasp attached during recoil; avoid explosive impacts in the test room."""
        before = self.relax()
        if not before.flag('can_fire') or int(before['clip']) == 0:
            self.info('recoil grasp', 'skipped: gun is not ready with a loaded round'); return
        if weapon in ('BG1_RPG', 'BG1_GRL'):
            # The recoil detector reads the clip change. Exercise that draw without spawning
            # an explosive into the room where the preview stands and killing the next test's player.
            self.p.set_clip(int(before['clip']) - 1); self.p.send(0)
        else:
            self.p.right.trigger = .9; self.p.send(.15); self.p.right.trigger = 0; self.p.send(0)
        end = time.monotonic() + 3
        while time.monotonic() < end:
            s = self.p.state(fresh=False)
            if int(s['clip']) < int(before['clip']) and 'drawn_right_palm' in s: break
            time.sleep(.02)
        else: raise TimeoutError(f'{weapon} did not fire for its recoil grasp check')
        palm = length(sub(s.vec('drawn_right_palm'), before.vec('drawn_right_palm')))
        turn = qangle(frame(s.vec('drawn_right_y'), s.vec('drawn_right_z')),
                      frame(before.vec('drawn_right_y'), before.vec('drawn_right_z')))
        self.check(weapon, 'shooting grasp follows recoil', palm < .005 and turn < 2,
                   f'palm moved {palm*100:.2f} cm and wrist {turn:.2f} degrees relative to the gun')

    def gun_for(self, s, right):
        """The tracked gun for a right controller pose: the rear palm sits on the grip."""
        rear = s.vec('rear_palm') if s.flag('registered') else (0, 0, 0)
        return Pose(sub(right.position, qrot(right.rotation, rear)), right.rotation)

    def grip(self, weapon):
        worst = worst_turn = 0.0
        for yaw, pitch in [(0, 0), (-25, 5), (20, -15), (10, 20), (-15, -25)]:
            self.p.left = Hand(REST)
            self.p.right = Hand(add(BASE, self.jitter(.03)), qeuler(yaw, pitch, self.rng.uniform(-10, 10)))
            s = self.p.step()
            worst = max(worst, float(s.get('drawn_rear_distance', 'inf')))  # missing counts as a miss
            worst_turn = max(worst_turn, qangle(frame(s.vec('drawn_right_y'), s.vec('drawn_right_z')),
                                               frame(s.vec('drawn_right_reference_y'), s.vec('drawn_right_reference_z'))))
        self.check(weapon, 'shooting wrist preserves native orientation at rest', worst_turn < 2,
                   f'up to {worst_turn:.2f} degrees from the original native grip while aiming around')
        if s.flag('registered'):
            self.check(weapon, 'grip on controller', worst < GRIP_TOLERANCE, f'drawn rear palm up to {worst*100:.1f} cm from the right grip')
        else:
            self.info('grip', f'authored grasp, not registered: drawn rear palm up to {worst*100:.1f} cm from the right grip')

    def free_hand(self, weapon):
        """An empty left hand follows its own controller and opens after releasing a brace."""
        worst_wrist = worst_turn = worst_curl = 0.0
        for yaw, pitch, roll in [(0, 0, 0), (25, 15, -90), (-35, -30, 40)]:
            self.p.right = Hand(BASE, qeuler(yaw=-yaw, pitch=-pitch))
            self.p.left = Hand((-.20, 1.43, -.42), qeuler(yaw=yaw, pitch=pitch, roll=roll))
            s = self.p.step()
            worst_wrist = max(worst_wrist, length(s.vec('drawn_left_wrist_error')))
            actual = frame(s.vec('drawn_left_grip_y'), s.vec('drawn_left_grip_z'))
            expected = (s.pose('drawn_aim').inverse() * self.p.left.pose).rotation
            worst_turn = max(worst_turn, qangle(actual, expected))
            relaxed = (-math.cos(.45), 0, math.sin(.45))
            worst_curl = max(worst_curl, length(sub(s.vec('drawn_left_middle_direction'), relaxed)))
        self.check(weapon, 'free wrist follows the left controller', worst_wrist < .005 and worst_turn < 2,
                   f'{worst_wrist*100:.2f} cm and {worst_turn:.2f} degrees off while the right hand turns independently')
        self.check(weapon, 'empty left fingers relax', worst_curl < .01, f'middle-finger direction error {worst_curl:.4f}')
        self.p.snapshot(self.out / f'{weapon}-free-hand.bmp')
        self.relax()

    def support(self, weapon):
        """Brace near the support palm, then aim around, shoulder the gun and let the closed left hand
        wander well off the support palm: the hold lasts until the grip opens."""
        s = self.relax(); support = s.vec('support_palm'); rear = s.vec('rear_palm'); steer = s.flag('steer'); right = Pose(BASE)
        gun = self.gun_for(s, right)
        self.p.left = Hand(gun.apply(add(support, self.jitter(.03))), qmul(right.rotation, self.twist(20)), grip=0)
        self.p.step(); self.p.left.grip = 1.0; s = self.p.step()
        if not self.check(weapon, 'support attaches', s.flag('two_handed'), 'left hand within 3 cm of the support palm'):
            return
        # A steering hand keeps its place across the barrel; otherwise the shooting hand aims alone.
        def across(s):
            local = sub(s.pose('drawn_aim').local(s.pose('drawn_left').position), rear); return local[0], local[1]
        held_across = across(s)
        worst_aim = worst_grip = worst_drawn = 0.0
        uzi_grasp = []; uzi_arm = []
        for k in range(12):
            t = k / 11
            rotation = qeuler(25 * math.sin(2 * math.pi * t), 12 * math.sin(4 * math.pi * t), 6 * math.sin(6 * math.pi * t))
            right = Pose(add(BASE, (0, .05 * t, .15 * t), self.jitter(.01)), rotation)
            gun = self.gun_for(s, right)
            wander = (.08 * math.sin(2 * math.pi * t), .05 * math.sin(4 * math.pi * t), -.15 * math.sin(math.pi * t))
            s = self.glide(Hand(gun.apply(add(support, wander, self.jitter(.015))), qmul(rotation, self.twist(20)), grip=1.0),
                           Hand(right.position, right.rotation))
            if not s.flag('two_handed'):
                self.check(weapon, 'support holds while gripped', False,
                           f'let go at frame {k}: {s.get("reload_phase")}, can fire {s.get("can_fire")}, slide grabbed {s.get("slide_grabbed")}, clip {s.get("clip")}')
                return
            drawn = s.pose('drawn_aim')
            if steer:
                now = across(s); worst_aim = max(worst_aim, math.hypot(now[0] - held_across[0], now[1] - held_across[1]) * 100)
            else:
                worst_aim = max(worst_aim, math.degrees(math.acos(max(-1, min(1, dot(qrot(drawn.rotation, (0, 0, -1)), qrot(rotation, (0, 0, -1))))))))
            worst_grip = max(worst_grip, float(s['drawn_rear_distance']))
            # The drawn palm stays on the support palm, wherever the controller is.
            palm = add(s.vec('drawn_support_error'), drawn.local(s.pose('drawn_left').position))
            pump = s.flag('pump') and s.get('reload_phase') != 'ready'
            if not pump: worst_drawn = max(worst_drawn, length(sub(palm, support)))
            if weapon == 'BG1_SMG':
                if all(key in s for key in ('drawn_support_knuckle', 'drawn_support_tip', 'drawn_support_curl')):
                    knuckle, tip, curl = (s.vec(key) for key in ('drawn_support_knuckle', 'drawn_support_tip', 'drawn_support_curl'))
                    uzi_grasp.append(curl[1] > .95 and tip[1] - knuckle[1] > .025 and .01 < knuckle[0] < .04 and .02 < tip[0] < .05
                                     and -.20 < knuckle[2] < -.15 and -.012 < knuckle[1] < .008 and .02 < tip[1] < .07)
                else: uzi_grasp.append(False)
                forearm = s.vec('drawn_support_forearm')
                hand_axis = s.vec('drawn_support_hand_axis')
                uzi_arm.append(forearm[2] < -.65 and hand_axis[2] < -.65 and dot(forearm, hand_axis) > .93
                               and float(s['drawn_support_elbow_cos']) > .4)
        self.check(weapon, 'support holds while gripped', True, '12 frames of aiming and shouldering with the left hand up to 15 cm off the support palm')
        if s.flag('registered'):
            self.check(weapon, 'grip stays on the controller while braced', worst_grip < GRIP_TOLERANCE, f'drawn rear palm up to {worst_grip*100:.1f} cm from the right grip')
        if steer:
            self.check(weapon, 'aim follows the hands', worst_aim < .2, f'support hand up to {worst_aim:.2f} cm off its line across the barrel')
        else:
            self.check(weapon, 'shooting hand aims alone', worst_aim < 1, f'up to {worst_aim:.1f} degrees from the right controller')
        self.check(weapon, 'drawn support hand stays on the gun', worst_drawn < SUPPORT_TOLERANCE, f'drawn palm up to {worst_drawn*100:.1f} cm from the support palm')
        if weapon == 'BG1_SMG':
            self.check(weapon, 'support fingers wrap the fore-end', len(uzi_grasp) == 12 and all(uzi_grasp),
                       'drawn fingers curl up the handguard in all 12 poses, above and ahead of the trigger guard')
            self.check(weapon, 'support wrist and elbow avoid a right angle', len(uzi_arm) == 12 and all(uzi_arm),
                       'hand and forearm point forward together; wrist bend under 22 degrees and elbow bend under 66 degrees')
        self.p.left.grip = 0.0; s = self.p.step()
        self.check(weapon, 'opening the grip lets go', not s.flag('two_handed'), s.get('two_handed', ''))
        self.p.left = Hand(REST); self.p.step()

    def take(self, weapon):
        self.p.left = Hand(POUCH, grip=0); empty = self.p.step()
        self.p.left.grip = 1.0; s = self.p.step()
        self.check(weapon, 'take ammunition', s.get('reload_phase') == 'insert ammunition', s.get('reload_phase', ''))
        if weapon in HOLD_CHECKS:
            # The hand holding the ammunition follows its controller like the empty hand did.
            before, after = float(empty.get('drawn_left_bend', -99)), float(s.get('drawn_left_bend', 99))
            self.check(weapon, 'holding keeps the wrist', abs(after - before) < HOLD_TOLERANCE,
                       f'bent {before:.1f} degrees empty, {after:.1f} holding')
        return s

    def eject(self, weapon):
        s = self.p.state()
        if s.flag('sliding_barrel'):
            # A sliding barrel is pushed open by the hand bracing it, its lock released while it is loaded.
            gun = s.pose('drawn_aim'); support = s.vec('support_palm')
            def at(ahead, grip): return Hand(gun.apply(add(support, (0, 0, -ahead))), gun.rotation, grip=grip)
            self.p.left = at(.20, 0); self.p.step(); self.p.left = at(.20, 1.0); self.p.step()
            self.p.right.primary = int(s['clip']) > 0
            for m in (.03, .06, .09, .12, .13): self.p.left = at(.20 + m, 1.0); self.p.step(.15)
            self.p.right.primary = False; self.p.left = Hand(REST); s = self.p.step()
        else:
            self.p.right.primary = True; self.p.step(.6); self.p.right.primary = False; s = self.p.step()
        self.check(weapon, 'eject', s.get('reload_phase') == 'take ammunition from left hip', s.get('reload_phase', ''))
        if s.flag('breech'): self.breech(weapon, s, 'open', 1)
        if s.flag('spent_in'):
            # An opened cylinder keeps its old speedloader until the muzzle tips up: not at 30 degrees, at 60.
            right = self.p.right
            self.p.right = Hand(right.pose.position, qmul(qeuler(0, 30), right.pose.rotation)); s = self.p.step()
            kept = s.flag('spent_in')
            self.p.right = Hand(right.pose.position, qmul(qeuler(0, 60), right.pose.rotation)); s = self.p.step()
            self.check(weapon, 'tipping up empties the cylinder', kept and not s.flag('spent_in'),
                       f"in at 30 degrees up {int(kept)}, at 60 {s.get('spent_in')}")
            self.p.right = right; self.p.step()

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

    def rack(self, weapon, name='rack'):
        s = self.p.state(); gun = s.pose('drawn_aim'); rest = s.vec('action'); axis = s.vec('rail_axis'); travel = float(s['rail_travel'])
        if weapon == 'BG1_SNR': rest = add(s.vec('drawn_action'), (-.025, -.001, -.028))
        start = add(rest, self.jitter(.03))
        if weapon == 'BG1_SNR': start = sub(start, (.045, .010, -.120))
        self.p.left = Hand(gun.apply(start), gun.rotation, grip=0); self.p.step()
        trace = []; wrist = None
        for f in (0, .4, .8, 1.25):
            # The Uzi's bolt hand follows its controller whatever the wrist's roll when it took hold.
            rotation = qmul(gun.rotation, qeuler(roll=-60)) if weapon == 'BG1_SMG' and f == 0 else gun.rotation
            self.p.left = Hand(gun.apply(add(start, scale(axis, f * travel), self.jitter(.008))), rotation, grip=1.0); s = self.p.step()
            trace.append(f"{s.get('reload_phase')}/{s.get('two_handed')}/{s.get('slide_grabbed')}/{s.get('mechanism_pull')}/{s.get('clip')}")
            if weapon == 'BG1_SMG' and f == .4:
                if s.flag('slide_grabbed') and 'drawn_left_grip_y' in s:
                    actual = frame(s.vec('drawn_left_grip_y'), s.vec('drawn_left_grip_z'))
                    expected = (s.pose('drawn_aim').inverse() * self.p.left.pose).rotation
                    wrist = (length(s.vec('drawn_left_wrist_error')), qangle(actual, expected))
                self.p.snapshot(self.out / f'{weapon}-bolt-hand.bmp')
        if weapon == 'BG1_SMG':
            self.check(weapon, f'{name}: bolt hand follows its controller', wrist is not None and wrist[0] < .005 and wrist[1] < 2,
                       'no tracked wrist drawn while racking' if wrist is None else
                       f'drawn wrist {wrist[0]*100:.2f} cm and {wrist[1]:.1f} degrees from the controller after a 60-degree rolled grab')
        self.racked = trace
        self.check(weapon, name, s.flag('can_fire'), f'pulled from 3 cm off the drawn rest; ended {s.get("reload_phase")}')
        self.p.left = Hand(REST); return self.p.step()

    def flick_shut(self, weapon):
        """A loaded cylinder stands open until the still hand flicks the gun right in 0.1 s, the muzzle swinging 90
        degrees as it rolls about 55; it turns back slowly."""
        s = self.p.state(); self.breech(weapon, s, 'open while loaded', 1)
        right = self.p.right; self.p.step(.6)
        self.p.right = Hand(right.pose.position, qmul(right.pose.rotation, qeuler(yaw=-90, roll=-70)), turn_seconds=.1); s = self.p.step(.3)
        self.check(weapon, 'flick shuts the cylinder', s.flag('can_fire'), f"ended {s.get('reload_phase')}")
        self.p.right = Hand(right.pose.position, right.pose.rotation, turn_seconds=.6); self.p.step(.8)
        self.p.right = right; return self.p.step()

    def load(self, weapon, trial):
        """Insert, shut a feed cover, then operate the action if the load needs it, or flick a cylinder shut (a breech
        always closes). The gun fires only once its cover is shut, so the rack's check follows it."""
        s = self.insert(weapon, trial)
        if s.flag('cover') and float(s.get('cover_open', 0)) > 0: s = self.close_cover(weapon)
        if s.get('reload_phase') == 'operate slide / bolt': s = self.flick_shut(weapon) if s.flag('cylinder') else self.rack(weapon)
        if s.flag('breech'): self.breech(weapon, self.p.step(), 'closed', 0)
        return s

    def p90_magazine(self, weapon):
        """Take the seated magazine by its body, lift freely, and put the same rounds back.
        Check the drawn wrist and ammunition, not just the reload phase or target poses."""
        s = self.relax(); gun = s.pose('drawn_aim'); before = int(s['clip']); reserve = int(s['reserve'])
        # Middle of the measured visible body, behind the drawn front pivot.
        contact = gun.apply(add(s.vec('drawn_seat'), (0, 0, .145)))
        rotation = qmul(gun.rotation, qeuler(yaw=30, roll=-90))
        start = sub(contact, qrot(rotation, (.035, .010, -.080)))
        self.p.left = Hand(start, rotation, grip=0); self.p.step()
        self.p.left.grip = 1.0; s = self.p.step()
        if not self.check(weapon, 'body grab takes the seated magazine', s.get('reload_phase') == 'insert ammunition' and s.get('clip') == '0',
                          'palm-down hand turned 30 degrees, fist on the visible magazine body'):
            return
        worst_wrist = worst_rotation = worst_magazine = 0.0; free = True
        def measure(s):
            nonlocal worst_wrist, worst_rotation, worst_magazine, free
            free = free and not s.flag('captured')
            worst_wrist = max(worst_wrist, length(s.vec('drawn_left_wrist_error')))
            actual = frame(s.vec('drawn_left_grip_y'), s.vec('drawn_left_grip_z'))
            expected = (s.pose('drawn_aim').inverse() * self.p.left.pose).rotation
            worst_rotation = max(worst_rotation, qangle(actual, expected))
            error = float(s.get('drawn_held_error', '-1'))
            worst_magazine = max(worst_magazine, error if error >= 0 else float('inf'))
        measure(s)
        for lift in (.04, .08, .12, .11):
            self.p.left = Hand(add(start, qrot(gun.rotation, (0, lift, 0))), rotation, grip=1.0); s = self.p.step(); measure(s)
        self.check(weapon, 'extraction stays free of the loading rail', free, 'lifted 4, 8 and 12 cm, then returned 1 cm')
        self.check(weapon, 'drawn extraction wrist stays on the controller', worst_wrist < .005 and worst_rotation < 2,
                   f'wrist {worst_wrist*100:.2f} cm and {worst_rotation:.2f} degrees from the controller')
        self.check(weapon, 'drawn extracted magazine follows its held pose', worst_magazine < .01,
                   f'up to {worst_magazine*100:.2f} cm apart')
        s = self.load(weapon, 'same magazine after free extraction')
        self.check(weapon, 'same magazine keeps its rounds', int(s['clip']) == before and int(s['reserve']) == reserve,
                   f"{s['clip']}+{s['reserve']} of {before}+{reserve}")
        self.relax()

    def p90_fresh(self, weapon):
        """Check a fresh grasp before solving an insertion pose from the item itself."""
        s = self.p.state(); gun = s.pose('drawn_aim')
        self.p.left = Hand(gun.apply((-.15, .22, .10)), qmul(gun.rotation, qeuler(roll=-90)), grip=1)
        s = self.p.step()
        # A palm-down hand holds the magazine across the fingers, feed end to the left.
        # Remove the native bone basis: its Z points towards the feed end, whereas
        # the visible body runs backwards from the seated pivot along gun +Z.
        native = frame(s.vec('drawn_seat_y'), s.vec('drawn_seat_z'))
        carried = qmul(frame(s.vec('drawn_hand_y'), s.vec('drawn_hand_z')), qconj(native))
        body = qrot(carried, (0, 0, 1))
        long_axis = qrot(qeuler(roll=-90), body)
        up = qrot(qeuler(roll=-90), qrot(carried, (0, 1, 0)))
        centre = add(s.vec('drawn_hand'), scale(body, .145))
        self.check(weapon, 'fresh magazine lies flat with its feed end left',
                   long_axis[0] > .999 and up[1] > .999,
                   f'body axis {long_axis}, top {up}')
        self.check(weapon, 'fresh magazine stays centred in the fingers', length(sub(centre, (.035, .010, -.080))) < .005,
                   f'body centre in hand {centre}')
        self.p.snapshot(self.out / 'BG1_P90-fresh-grasp.bmp')
        # Reach across to the gun with the palm down, fingers right and thumb back.
        # Keep this wrist rotation throughout; translate down onto the top of the gun.
        rotation = qmul(gun.rotation, qeuler(yaw=-90, roll=-90))
        centre = gun.apply(add(s.vec('drawn_seat'), (0, 0, .145)))
        start = sub(centre, qrot(rotation, (.035, .010, -.080)))
        for lift in (.12, .08, .04, 0):
            self.p.left = Hand(add(start, qrot(gun.rotation, (0, lift, 0))), rotation, grip=1)
            s = self.p.step()
            if s.get('reload_phase') == 'ready': break
        self.check(weapon, 'fresh magazine inserts with a fixed palm-down wrist', s.get('reload_phase') == 'ready',
                   'lowered onto the gun without changing wrist rotation')
        self.p.left = Hand(REST); return self.p.step()

    def p90_charging_handle(self, weapon):
        """Reach for the drawn left-side handle rather than the internal action pivot."""
        for trial, miss in enumerate([(0, 0, 0), (-.06, 0, 0), (0, -.03, 0), (0, 0, -.03)]):
            s = self.relax(); gun = s.pose('drawn_aim'); native = s.vec('drawn_action'); before = int(s['clip'])
            contact = gun.apply(add(native, (-.025, -.035, -.050)))
            start = add(sub(contact, qrot(gun.rotation, (.035, .010, -.080))), qrot(gun.rotation, miss))
            self.p.left = Hand(start, gun.rotation); self.p.step(); self.p.left.grip = 1; s = self.p.step()
            grabbed = s.flag('slide_grabbed') and not s.flag('two_handed') and s.get('clip') == str(before)
            if trial == 0: self.p.snapshot(self.out / 'BG1_P90-handle-grasp.bmp')
            self.p.left = Hand(add(start, qrot(gun.rotation, (0, 0, .04))), gun.rotation, grip=1); s = self.p.step()
            moved = sub(s.vec('drawn_action'), native)
            drawn = length(sub(moved, (0, 0, .04))) < .01
            wrist = length(s.vec('drawn_left_wrist_error')) < .005
            if trial == 0: self.p.snapshot(self.out / 'BG1_P90-handle-pull.bmp')
            self.p.left = Hand(add(start, qrot(gun.rotation, (0, 0, .10))), gun.rotation, grip=1); s = self.p.step()
            self.check(weapon, f'outside handle rack {trial+1}', grabbed and drawn and wrist and s.flag('can_fire') and int(s['clip']) == before-1,
                       f'grasp miss {miss}; drawn half-stroke {moved}; wrist follows controller; rounds {before}->{s["clip"]}')
        self.relax()

    def p90_grip_choice(self, weapon):
        """Distinguish optional racks from bracing while both actions are available."""
        for miss in [(-.025, .025, .005), (-.04, .03, 0), (-.02, .04, .005)]:
            s = self.relax(); gun = s.pose('drawn_aim'); before = int(s['clip'])
            start = gun.apply(add(s.vec('support_palm'), miss))
            self.p.left = Hand(start, gun.rotation); self.p.step(); self.p.left.grip = 1; s = self.p.step()
            grabbed = s.flag('slide_grabbed') and not s.flag('two_handed') and s['clip'] == str(before)
            self.p.snapshot(self.out / 'BG1_P90-optional-rack-reach.bmp')
            self.p.left = Hand(add(start, qrot(gun.rotation, (0, 0, .10))), gun.rotation, grip=1); s = self.p.step()
            self.check(weapon, f'optional rack above and left {miss}', grabbed and s.flag('can_fire') and int(s['clip']) == before-1,
                       'the handle wins this reach while the foregrip is enabled; one round ejected')
        for miss in [(0, 0, 0), (-.03, 0, 0), (0, .03, 0), (-.02, .02, 0)]:
            s = self.relax(); gun = s.pose('drawn_aim'); start = gun.apply(add(s.vec('support_palm'), miss))
            self.p.left = Hand(start, gun.rotation); self.p.step(); self.p.left.grip = 1; s = self.p.step()
            self.check(weapon, f'foregrip centre stays available {miss}', s.flag('two_handed') and not s.flag('slide_grabbed'),
                       'support wins the centre and reaches up to 3 cm off it')
        self.relax()

    def cover_hand(self, gun, point, grip):
        """The left hand holding a gun-frame point at the cover's edge as the native reload does."""
        rotation = qmul(gun.rotation, COVER_TURN)
        return Hand(sub(gun.apply(point), qrot(rotation, COVER_HOLD)), rotation, grip=grip)

    def lift_cover(self, weapon):
        """Take the drawn cover by its rear edge and pull it up until it stands, following the edge as it turns."""
        s = self.p.state(); gun = s.pose('drawn_aim'); edge = s.vec('drawn_cover'); target = add(edge, self.jitter(.015))
        self.p.left = self.cover_hand(gun, target, 0); self.p.step(); self.p.left.grip = 1.0; s = self.p.step()
        held = s.flag('cover_held')
        for _ in range(10):
            if float(s.get('cover_open', 0)) > .9: break
            s = self.glide(self.cover_hand(gun, add(s.vec('drawn_cover'), (0, .05, -.01)), 1.0), self.p.right, steps=3)
        self.p.left.grip = 0.0; s = self.p.step()
        self.check(weapon, 'lift the cover', held and float(s['cover_open']) == 1 and s.vec('drawn_cover')[1] - edge[1] > .10,
                   f"held {int(held)}; open {s['cover_open']}; drawn edge rose {(s.vec('drawn_cover')[1] - edge[1]) * 100:.1f} cm")
        self.p.left = Hand(REST); return self.p.step()

    def close_cover(self, weapon):
        """Take the drawn raised cover by its edge and push it down past where it was drawn shut."""
        s = self.p.state(); gun = s.pose('drawn_aim'); edge = s.vec('drawn_cover'); shut = self.cover_shut
        self.p.left = self.cover_hand(gun, add(edge, self.jitter(.015)), 0); self.p.step(); self.p.left.grip = 1.0; s = self.p.step()
        held = s.flag('cover_held')
        for t in (.25, .5, .75, 1.0, 1.1):
            s = self.glide(self.cover_hand(gun, add(scale(edge, 1 - t), scale(shut, t)), 1.0), self.p.right, steps=3)
            if not s.flag('cover_held'): break
        self.check(weapon, 'push the cover shut', held and float(s['cover_open']) == 0 and length(sub(s.vec('drawn_cover'), shut)) < .005,
                   f"held {int(held)}; open {s['cover_open']}; drawn edge {length(sub(s.vec('drawn_cover'), shut)) * 100:.1f} cm from shut")
        self.p.left = Hand(REST); return self.p.step()

    def heavy_cover(self, weapon):
        """The box stays on under the shut cover; with the cover lifted it comes out in the native hold and goes back."""
        s = self.relax(); gun = s.pose('drawn_aim'); before = int(s['clip']); reserve = int(s['reserve'])
        def box(grip):
            hand = gun * Pose(add(s.vec('drawn_seat'), self.jitter(.02)), self.twist(15)) * BOX_HOLD.inverse()
            return Hand(hand.position, hand.rotation, grip=grip)
        self.p.left = box(0); self.p.step(); self.p.left.grip = 1.0; s = self.p.step()
        self.check(weapon, 'box stays under the shut cover', s.get('reload_phase') == 'ready' and int(s['clip']) == before,
                   f"{s.get('reload_phase')}, clip {s['clip']}")
        self.relax(); self.lift_cover(weapon); self.p.snapshot(self.out / f'{weapon}-cover-up.bmp')
        s = self.p.state(); self.p.left = box(0); self.p.step(); self.p.left.grip = 1.0; s = self.p.step()
        self.check(weapon, 'pull the box from under the cover', s.get('reload_phase') == 'insert ammunition' and s['clip'] == '0' and
                   not s.flag('two_handed'), f"{s.get('reload_phase')}, clip {s['clip']}")
        hand = self.p.left.pose
        self.p.left = Hand(add(hand.position, qrot(gun.rotation, (0, -.15, 0))), hand.rotation, grip=1.0); self.p.step()
        self.p.snapshot(self.out / f'{weapon}-box-in-hand.bmp')
        s = self.load(weapon, 'box pulled from under the cover')
        self.check(weapon, 'the box keeps its rounds', int(s['clip']) == before and int(s['reserve']) == reserve,
                   f"{s['clip']}+{s['reserve']} of {before}+{reserve}")

    def magazine(self, weapon):
        if weapon == 'BG1_HVY': self.heavy_cover(weapon)
        if weapon == 'BG1_P90': self.p90_magazine(weapon); self.p90_charging_handle(weapon); self.p90_grip_choice(weapon)
        if weapon == 'BG1_MP1':
            s = self.relax(); gun = s.pose('drawn_aim'); before = int(s['clip']); reserve = int(s['reserve'])
            contact = gun.apply(add(s.vec('drawn_seat'), (0, -.08, -.07)))
            start = sub(contact, qrot(gun.rotation, (.035, .010, -.080)))
            self.p.left = Hand(start, gun.rotation); self.p.step(); self.p.left.grip = 1; s = self.p.step()
            self.check(weapon, 'grab the visible lower magazine body', s.get('reload_phase') == 'insert ammunition' and s.get('clip') == '0' and not s.flag('two_handed'),
                       'fist on the lower curve, 8 cm below and 7 cm ahead of the seated pivot')
            self.p.snapshot(self.out / 'BG1_MP1-magazine-grab.bmp')
            self.p.left = Hand(add(start, qrot(gun.rotation, (0, -.15, 0))), gun.rotation, grip=1); self.p.step()
            s = self.load(weapon, 'manually removed magazine')
            self.check(weapon, 'manual MP5 reload keeps its rounds', int(s['clip']) == before and int(s['reserve']) == reserve,
                       f"{s['clip']}+{s['reserve']} of {before}+{reserve}")
        for trial in range(self.trials):
            s = self.relax(); total = int(s['clip']) + int(s['reserve'])
            self.eject(weapon); self.take(weapon)
            s = self.p90_fresh(weapon) if weapon == 'BG1_P90' and trial == 0 else self.load(weapon, f'tactical {trial + 1}')
            self.check(weapon, f'rounds {trial + 1}', int(s['clip']) + int(s['reserve']) == total, f"{s['clip']}+{s['reserve']} of {total}")
        self.p.set_clip(0); self.relax(); self.eject(weapon); self.take(weapon); s = self.load(weapon, 'empty')
        if s.flag('can_fire') and not s.flag('breech') and float(s['rail_travel']) > 0 and s.get('reload_phase') == 'ready':
            # Racking a loaded gun throws out the chambered round.
            before = int(s['clip']); s = self.rack(weapon, 'rack a loaded gun')
            self.check(weapon, 'racking throws out a round', int(s['clip']) == before - 1,
                       f"{before} -> {s['clip']}; phase/two-handed/grabbed/pull/clip per step {self.racked}")

    def shotgun(self, weapon):
        """Fire, pump while braced, then push shells into the loading gate."""
        s = self.relax(); support = s.vec('support_palm'); right = Pose(BASE); gun = self.gun_for(s, right)
        rest_wrist = frame(s.vec('drawn_right_y'), s.vec('drawn_right_z'))
        # Braced up to 6 cm off the pump, like a real hand that took hold near it.
        offset = self.across((0, 0, 1), .06); brace = Hand(gun.apply(add(support, offset)), right.rotation, grip=1.0)
        # Fired and pumped within the shot's own wait (1.37 s on BG1_RM1): poses are sent without waiting for state.
        self.p.left = brace; self.p.step(); self.p.right.trigger = .9; self.p.send(.15); self.p.right.trigger = 0; self.p.send(.05); s = self.p.state()
        self.check(weapon, 'shot needs pumping', s.get('reload_phase') == 'operate slide / bolt' and s.flag('two_handed'), s.get('reload_phase', ''))
        palm_error = length(sub(s.vec('drawn_right_palm'), s.vec('rear_palm')))
        wrist_turn = qangle(frame(s.vec('drawn_right_y'), s.vec('drawn_right_z')), rest_wrist)
        self.check(weapon, 'shooting grasp follows recoil', palm_error < .005 and wrist_turn < 2,
                   f'palm {palm_error*100:.2f} cm off grip, wrist {wrist_turn:.2f} degrees from its resting grasp')
        axis = s.vec('rail_axis'); travel = float(s['rail_travel'])
        # Short of the end, then 40% past it, then most of the way forward (within a hand's 1 cm miss of
        # the 30% that counts as home).
        for f in (.5, .9, 1.4, .6, .15):
            self.p.left = Hand(gun.apply(add(support, offset, scale(axis, f * travel), self.jitter(.01))), right.rotation, grip=1.0); self.p.send(.1)
        s = self.p.state()
        self.check(weapon, 'pump', s.flag('can_fire') and s.flag('two_handed'),
                   f'braced {length(offset)*100:.1f} cm off the pump, overshot by 40%; ended {s.get("reload_phase")}, two-handed {s.get("two_handed")}')
        before = int(s['clip']); self.p.right.trigger = .9; self.p.send(.2); self.p.right.trigger = 0; s = self.p.step(.1)
        self.check(weapon, 'fires again once pumped', int(s['clip']) == before - 1, f"{before} -> {s['clip']} firing straight after the stroke")
        for trial in range(self.trials):
            s = self.relax(); before = int(s['clip'])
            if before >= int(s['capacity']): break
            self.take(weapon); s = self.insert(weapon, f'shell {trial + 1}')
            self.check(weapon, f'shell loads {trial + 1}', int(s['clip']) == before + 1, f"{before} -> {s['clip']}")

    def sniper_immediate_shot(self, weapon):
        """Hold fire across selection: VR must latch the new gun before its first shot."""
        s = self.relax(); before = int(s['clip']); reserve = int(s['reserve']); sequence = int(s.get('shot_sequence', 0))
        self.p.left.secondary = True; self.p.step(.35); self.p.left.secondary = False
        end = time.monotonic() + 15
        while time.monotonic() < end:
            s = self.p.step(.2)
            if s.get('weapon_name') != weapon and s.get('weapon_state') == '0': break
        else: raise TimeoutError('sniper immediate-shot switch away')
        # This is the private preview: an empty partner lets us hold the trigger
        # before selection without firing it or changing the sniper's ammunition.
        self.p.set_clip(0); self.p.step(); self.p.right.trigger = .9
        self.p.left.secondary = True; self.p.step(.35); self.p.left.secondary = False
        end = time.monotonic() + 8
        while time.monotonic() < end:
            s = self.p.step(.2)
            if s.get('weapon_name') == weapon and int(s['clip']) < before: break
        else: raise TimeoutError('sniper did not fire after selection')
        s = self.p.step(1.8)
        self.check(weapon, 'first equipped shot is latched before firing', int(s['clip']) == before-1 and int(s['reserve']) == reserve and
                   s.get('reload_phase') == 'operate slide / bolt' and not s.flag('can_fire') and int(s.get('shot_sequence', 0)) > sequence,
                   f'{before}->{s["clip"]}; {s.get("reload_phase")}; trigger held across selection')
        self.p.right.trigger = 0; self.p.left = Hand(REST); self.p.step()
        s = self.rack(weapon, 'cycle the first equipped shot')
        self.check(weapon, 'first equipped shot costs exactly one round', s.flag('can_fire') and int(s['clip']) == before-1 and int(s['reserve']) == reserve)
        self.relax()

    def sniper_scope(self, weapon):
        """Choose zoom through real input, then leave the scope and cycle a shot."""
        self.relax(); head_pitch = self.p.head_pitch; self.p.head_pitch = 0
        s = self.p.step(); lens = s.pose('scope_eyepiece')
        self.p.right.pose.position = add(self.p.right.pose.position, sub(add(self.p.head, (.032, 0, -.07)), lens.position))
        s = self.p.step(1.8); low = float(s['zoom']); low_field = float(s['scope_field'])
        self.check(weapon, 'eye enters the scope without aim trigger', float(s['scope_at_eye']) > .9 and float(s['native_zoom']) > 1.5)
        def toggle():
            self.p.right.stick_y = .9; self.p.step(.25); self.p.right.stick_y = 0; return self.p.step(1.8)
        s = toggle(); high = float(s['zoom']); high_field = float(s['scope_field'])
        self.check(weapon, 'scope stick selects higher zoom', high > low + .1 and high_field < low_field * .9,
                   f'{low:.2f} -> {high:.2f}')
        at_eye = self.p.right.pose.position
        for attempt in range(2):
            self.p.right.pose.position = add(at_eye, (0, -.25, 0)); s = self.p.step(1.8)
            self.check(weapon, f'lowered scope keeps zoom {attempt+1}', float(s['scope_at_eye']) == 0 and abs(float(s['scope_field']) - high_field) < .0002)
            self.p.right.pose.position = at_eye; s = self.p.step(1.8)
            self.check(weapon, f'looking back restores native high zoom {attempt+1}',
                       abs(float(s['zoom']) - high) < .01 and abs(float(s['native_zoom']) - high) < .1,
                       f'picture {s["zoom"]}, native {s["native_zoom"]}')
        self.p.snapshot(self.out / f'{weapon}-scope-high.bmp')
        for distance in (.18, .20, .23):
            self.p.right.pose.position = add(at_eye, (0, 0, .07 - distance)); s = self.p.step(1.8)
            seen = float(s['scope_at_eye'])
            self.check(weapon, f'scope eye relief at {distance*100:.0f} cm',
                       (seen > .5 if distance == .18 else 0 < seen < .5 if distance == .20 else seen == 0),
                       f'visibility {seen:.3f}, zoom {s["zoom"]}')
            if distance == .18: self.p.snapshot(self.out / f'{weapon}-scope-18cm.bmp')
        self.p.right.pose.position = at_eye; s = self.p.step(1.8)
        before = int(s['clip']); self.p.right.trigger = .9; self.p.step(.3); self.p.right.trigger = 0; s = self.p.step(1.6)
        self.check(weapon, 'scoped shot keeps the selected zoom', int(s['clip']) == before-1 and abs(float(s['scope_field']) - high_field) < .0002)
        self.p.right.pose.position = add(at_eye, (0, -.25, 0)); self.p.step()
        self.rack(weapon, 'scope zoom bolt cycle')
        self.p.right.pose.position = at_eye; s = self.p.step(1.8)
        self.check(weapon, 'scope zoom survives the bolt cycle', s.flag('can_fire') and abs(float(s['zoom']) - high) < .01 and abs(float(s['native_zoom']) - high) < .1)
        s = toggle()
        self.check(weapon, 'scope stick returns to low zoom', abs(float(s['zoom']) - low) < .01 and abs(float(s['scope_field']) - low_field) < .0002)
        self.p.head_pitch = head_pitch; self.relax()

    def sniper_shots(self, weapon):
        """Fire real guest shots; waiting or holding the trigger cannot replace the bolt stroke."""
        head = self.p.head
        for trial in range(2):
            self.relax()
            # Keep the barrel off the native eye line, on either side, and exercise
            # the native scoped branch that otherwise starts its ray at the eye.
            side = 1 if trial == 0 else -1
            self.p.head = add(head, (.12 * side, 0, 0))
            self.p.right = Hand((.20 * side, 1.40, -.32), qeuler(yaw=25 * side))
            self.p.left.trigger = .9 if trial == 1 else 0
            s = self.p.step(1.6); before = int(s['clip']); sequence = int(s.get('shot_sequence', 0))
            if trial == 1:
                gun = s.pose('drawn_aim'); self.p.left = Hand(gun.apply(s.vec('support_palm')), gun.rotation, grip=1, trigger=.9); self.p.step()
            self.p.right.trigger = .9
            for _ in range(10):
                s = self.p.step(.3)
                if int(s['clip']) < before: break
            fired = s.get('reload_phase') == 'operate slide / bolt' and int(s['clip']) == before-1 and not s.flag('can_fire')
            rest = s.vec('drawn_action'); s = self.p.step(1.8)
            held = int(s['clip']) == before-1 and not s.flag('can_fire')
            drawn = length(sub(s.vec('drawn_action'), rest)) < .01
            self.check(weapon, f'shot {trial+1} needs its bolt', fired and held and drawn,
                       'trigger held past the native firing wait; bolt stays at rest until worked by hand')
            shot = int(s.get('shot_sequence', 0)) > sequence
            origin_error = length(sub(s.vec('shot_origin'), s.vec('shot_muzzle'))) if shot else math.inf
            native_offset = length(sub(s.vec('shot_native_origin'), s.vec('shot_muzzle'))) if shot else 0
            direction = dot(unit(s.vec('shot_direction')), unit(s.vec('shot_forward'))) if shot else 0
            self.check(weapon, f'shot {trial+1} starts at the barrel', shot and origin_error < .001 and (trial == 0 or native_offset > .10),
                       f'origin error {origin_error*100:.2f} cm; native origin was {native_offset*100:.1f} cm away')
            self.check(weapon, f'shot {trial+1} follows the gun while {"scoped" if trial else "unscoped"}',
                       shot and s.flag('shot_scoped') == bool(trial) and direction > (.9999 if trial else .98),
                       f'gun/shot direction cosine {direction:.6f}; native spread retained')
            self.p.snapshot(self.out / f'{weapon}-shot-needs-bolt.bmp')
            self.p.right.trigger = 0; self.p.left = Hand(REST); self.p.step()
            s = self.rack(weapon, f'cycle after shot {trial+1}')
            self.check(weapon, f'shot {trial+1} cycle keeps ammunition', s.flag('can_fire') and int(s['clip']) == before-1,
                       f'{before}->{s["clip"]}; the spent case costs no extra live round')
        self.p.head = head; self.relax()

    def sniper_contacts(self, weapon):
        s = self.relax(); gun = s.pose('drawn_aim'); before = int(s['clip']); reserve = int(s['reserve'])
        high = gun.apply(add(s.vec('drawn_seat'), (0, .04, 0)))
        self.p.left = Hand(sub(high, qrot(gun.rotation, (.035, .010, -.080))), gun.rotation); self.p.step()
        self.p.left.grip = 1; s = self.p.step()
        self.check(weapon, 'high receiver reach leaves the magazine seated', s['clip'] == str(before) and s.get('reload_phase') == 'ready')
        for miss in [(0, 0, 0), (-.03, 0, 0)]:
            s = self.relax(); gun = s.pose('drawn_aim'); before = int(s['clip'])
            handle = gun.apply(add(s.vec('drawn_action'), (-.025, -.001, -.028)))
            start = sub(add(handle, qrot(gun.rotation, miss)), qrot(gun.rotation, (.045, .010, -.120)))
            self.p.left = Hand(start, gun.rotation); self.p.step(); self.p.left.grip = 1; s = self.p.step()
            actual = frame(s.vec('drawn_left_grip_y'), s.vec('drawn_left_grip_z'))
            expected = (s.pose('drawn_aim').inverse() * self.p.left.pose).rotation
            grabbed = s.flag('slide_grabbed') and not s.flag('two_handed') and s['clip'] == str(before)
            self.check(weapon, f'fingertip bolt reach {miss}', grabbed and length(s.vec('drawn_left_wrist_error')) < .005 and
                       qangle(actual, expected) < 2 and length(sub(start, handle)) > .10,
                       'visible handle reached from outside; wrist follows its controller and magazine stays seated')
            self.p.snapshot(self.out / f'{weapon}-fingertip-bolt.bmp')
            self.p.left = Hand(add(start, qrot(gun.rotation, (0, 0, .10))), gun.rotation, grip=1); s = self.p.step()
            self.check(weapon, f'fingertip rack rounds {miss}', s.flag('can_fire') and int(s['clip']) == before-1)
        s = self.relax(); gun = s.pose('drawn_aim'); before = int(s['clip'])
        body = gun.apply(add(s.vec('drawn_seat'), (0, -.028, .004)))
        start = sub(body, qrot(gun.rotation, (.035, .010, -.080)))
        self.p.left = Hand(start, gun.rotation); self.p.step(); self.p.left.grip = 1; s = self.p.step()
        self.check(weapon, 'low magazine body reach takes the magazine', s['clip'] == '0' and s.get('reload_phase') == 'insert ammunition')
        self.p.snapshot(self.out / f'{weapon}-body-magazine.bmp')
        self.p.left = Hand(add(start, qrot(gun.rotation, (0, -.15, 0))), gun.rotation, grip=1); self.p.step()
        s = self.load(weapon, 'same magazine from body grasp')
        self.check(weapon, 'body grasp preserves ammunition', int(s['clip']) == before and int(s['reserve']) == reserve)
        self.relax()

    def idle(self, weapon):
        """Held still through a whole loop of the idle, the gun's own parts stay where they rest: the idle's flourish,
        which would rack a slide or spin a cylinder by itself, is skipped. Read from the native palette in the muzzle
        locator's frame, as the animation leaves it, before VR's draw."""
        s = self.relax(); g = self.p.guest()
        player = g.u32(0x2D45D4) + 0x30; anim = g.u32(player + 0x328); instance = g.u32(anim + 0x54)
        mesh = g.u32(g.u32(player + 0x320)); names = g.u32(mesh + 0x60)
        bones = [g.read(g.u32(names + i * 4), 32).split(b'\0')[0].decode() for i in range(g.u32(mesh + 0x5C))]
        parts = [i for i, n in enumerate(bones) if not ('_lft' in n or '_rt' in n or n in ('Joint_wrist_twist', 'World', 'Extra', 'Root'))]
        loop = struct.unpack('<f', g.read(instance + 0x1C, 4))[0] / 60
        def matrix(address): return struct.unpack('<16f', g.read(address, 64))
        def sample():
            palette, remap = g.u32(instance + 0x50), g.u32(g.u32(anim + 0x50) + 0x34)
            ref = matrix(g.u32(anim + 0x44)); out = []
            for i in parts:
                slot = g.u32(remap + i * 4)
                if slot == 0xFFFFFFFF: out.append(None); continue
                m = matrix(palette + slot * 64)
                d = [m[12 + k] - ref[12 + k] for k in range(3)]
                out.append(tuple(sum(d[j] * ref[k * 4 + j] for j in range(3)) for k in range(3)))
            return out
        samples, clips, end = [], set(), time.monotonic() + loop + 1
        while time.monotonic() < end:
            clips.add(g.read(anim + 0x5C, 16).split(b'\0')[0].decode()); samples.append(sample()); time.sleep(.05)
        # A torn read (the palette written while it is read) is one sample: the median of three removes it.
        worst, who = 0.0, ''
        for j, i in enumerate(parts):
            track = [x[j] for x in samples]
            if track[0] is None: continue
            median = lambda k: tuple(sorted((track[k - 1][c], track[k][c], track[k + 1][c]))[1] for c in range(3))
            rest = median(1)
            for k in range(1, len(track) - 1):
                if length(sub(median(k), rest)) > worst: worst, who = length(sub(median(k), rest)), bones[i]
        self.check(weapon, 'idle keeps its parts still', worst < IDLE_TOLERANCE and len(clips) == 1,
                   f'{who} {worst * 100:.1f} cm over {loop:.1f} s, clips {sorted(clips)}')

    def launcher(self, weapon):
        for trial in range(self.trials):
            self.p.set_clip(0); s = self.relax()
            self.take(weapon); s = self.insert(weapon, f'rocket {trial + 1}')
            self.check(weapon, f'rocket loads {trial + 1}', s.get('clip') == '1', s.get('clip', ''))

    def underbarrel(self, weapon):
        """The BNS's launcher loaded by hand: locked while loaded, fired with the left trigger, its barrel pushed open by
        the bracing hand, a shell from the hip pouch brought to the drawn barrel, and the barrel pulled back shut."""
        s = self.relax(); support = s.vec('support_palm'); gun = s.pose('drawn_aim')
        if 'drawn_launcher_barrel' not in s:
            self.check(weapon, 'launcher barrel drawn', False, 'no drawn barrel'); return
        rest = s.vec('drawn_launcher_barrel')
        def brace(at, grip): return Hand(gun.apply(add(at, self.jitter(.01))), qmul(gun.rotation, self.twist(10)), grip=grip)
        self.p.left = brace(support, 0); self.p.step(); self.p.left = brace(support, 1); s = self.p.step()
        if not self.check(weapon, 'launcher: braced', s.flag('two_handed'), 'left hand within 1 cm of the support palm'): return
        for m in (.04, .08, .12): self.p.left = brace(add(support, (0, 0, -m)), 1); s = self.p.step(.15)
        self.check(weapon, 'launcher: locked while loaded', s.flag('launcher_ready') and float(s['launcher_open']) == 0 and s.flag('two_handed'),
                   f"hands 12 cm further apart: barrel open {s.get('launcher_open')}, ready {s.get('launcher_ready')}")
        self.p.left = brace(support, 1); self.p.step()
        self.p.left.trigger = 1; s = self.p.step(.15); self.p.left.trigger = 0
        fired = s.get('launcher_shell') == 'spent' and s.get('launcher_count') == '0'
        s = self.p.step(.8)
        self.check(weapon, 'launcher: fires on the left trigger', fired and s.get('weapon_state') == '0' and s.get('weapon_animation', '').endswith('_001'),
                   f"spent and counted 0: {fired}; 0.95 s later weapon state {s.get('weapon_state')}, clip {s.get('weapon_animation')}")
        for m in (.03, .06, .09, .11): self.p.left = brace(add(support, (0, 0, -m)), 1); s = self.p.step(.15)
        opened = s.vec('drawn_launcher_barrel')
        self.check(weapon, 'launcher: pushed open', s.flag('launcher_opened') and not s.flag('two_handed') and s.get('launcher_shell') == 'none',
                   f"opened {s.get('launcher_opened')}, braced {s.get('two_handed')}, shell {s.get('launcher_shell')}")
        self.check(weapon, 'launcher: barrel drawn open', abs(float(s.get('drawn_launcher_open', 'nan')) - 1) < .05,
                   f"drawn {s.get('drawn_launcher_open')} of fully open, {length(sub(opened, rest))*100:.1f} cm from rest")
        self.p.left = Hand(REST); self.p.step()
        self.p.left.trigger = 1; s = self.p.step(.15); self.p.left.trigger = 0; self.p.step()
        self.check(weapon, 'launcher: open, it does not fire', s.get('launcher_count') == '0' and s.get('weapon_state') == '0',
                   f"count {s.get('launcher_count')}, weapon state {s.get('weapon_state')}")
        pouch = add(POUCH, self.jitter(.03))
        self.p.left = Hand(pouch, grip=0); self.p.step(); self.p.left = Hand(pouch, grip=1); s = self.p.step()
        if not self.check(weapon, 'launcher: shell from the pouch', s.flag('launcher_held') and s.get('reload_phase') == 'ready',
                          f"held {s.get('launcher_held')}, rifle {s.get('reload_phase')}"): return
        # To the drawn barrel's mouth, along the bore, from 6 cm behind, a little off and twisted.
        s = self.p.state(); gun = s.pose('drawn_aim'); seat = add(s.vec('drawn_launcher_barrel'), s.vec('launcher_mouth')); from_hand = Pose((0, -.015, -.06))
        miss = self.twist(15); offset = self.across((0, 0, -1), .012); worst = 0.0
        for depth in (-.5, 0, .4, .8, 1.0):
            target = Pose(add(seat, (0, 0, .06 * (1 - depth)), offset), miss)
            hand = gun * target * from_hand.inverse(); self.p.left = Hand(hand.position, hand.rotation, grip=1); s = self.p.step(.1)
            if s.flag('launcher_held') and 'drawn_shell_at' in s and 'launcher_shell_at' in s:
                worst = max(worst, length(sub(s.vec('drawn_shell_at'), s.vec('launcher_shell_at'))))
        s = self.p.step(.3)
        self.check(weapon, 'launcher: drawn shell matches the logic', worst < .01, f'{worst*100:.1f} cm apart in the hand')
        self.check(weapon, 'launcher: shell pushed in', s.get('launcher_shell') == 'live' and s.flag('launcher_opened') and not s.flag('launcher_ready'),
                   f"shell {s.get('launcher_shell')}, open {s.get('launcher_opened')}, aimed at the drawn barrel {qangle(miss, (0, 0, 0, 1)):.0f} degrees "
                   f"and {length(offset)*100:.1f} cm off")
        self.p.left = Hand(self.p.left.pose.position, self.p.left.pose.rotation, grip=0); self.p.step()
        # The hand takes the barrel where it pushed it open, and pulls it back by as far as it is drawn open.
        grab = add(support, sub(opened, rest)); back = sub(rest, opened)
        for f in (0, .4, .8, 1.15):
            self.p.left = brace(add(grab, scale(back, f)), 0 if f == 0 else 1)
            if f == 0: self.p.step(); self.p.left.grip = 1
            s = self.p.step(.15)
        self.check(weapon, 'launcher: pulled shut', s.flag('launcher_ready') and s.get('launcher_count') == '1' and
                   abs(float(s.get('drawn_launcher_open', 'nan'))) < .05 and s.flag('two_handed'),
                   f"ready {s.get('launcher_ready')}, counted {s.get('launcher_count')}, drawn {s.get('drawn_launcher_open')} open, braced {s.get('two_handed')}")
        self.p.left.trigger = 1; s = self.p.step(.15); self.p.left.trigger = 0; self.p.step(.8)
        self.check(weapon, 'launcher: fires again', s.get('launcher_shell') == 'spent', s.get('launcher_shell', ''))
        # In the preview's room this blast hurts the player, and the game pauses behind its hit-ring notice until A
        # is pressed: the switch and every later gun would wait on it.
        (self.p.dir / 'pad.txt').write_text('A 250\n'); self.p.step(1)
        self.p.left = Hand(REST); self.p.step()

    def weapon(self, weapon):
        print(weapon, flush=True)
        self.equip(weapon)
        if weapon == 'BG1_SHG': self.owned_give()
        # The first-person gun is not drawn for the first seconds of the level.
        for _ in range(60):
            if 'drawn_rear_distance' in self.relax(): break
        self.grip(weapon)
        self.support(weapon)
        if weapon != 'BG1_SHG': self.free_hand(weapon)
        if weapon == 'BG1_SNR': self.sniper_contacts(weapon)
        if weapon in IDLE_CHECKS: self.idle(weapon)
        s = self.p.state()
        if s.flag('cover'): self.cover_shut = s.vec('drawn_cover')  # where the shut cover is drawn, for shutting it again
        if not s.flag('socketed'):
            self.info('loading', 'skipped: this weapon still loads by releasing the grip near the well'); return
        if s.flag('pump'): self.shotgun(weapon)
        else: {'BG1_RPG': self.launcher}.get(weapon, self.magazine)(weapon)
        if self.p.state().flag('underbarrel'): self.underbarrel(weapon)
        if weapon == 'BG1_SNR': self.sniper_immediate_shot(weapon); self.sniper_scope(weapon); self.sniper_shots(weapon)
        if self.p.state().flag('registered') and weapon != 'BG1_SHG':
            self.equip_cycle(weapon); self.early_support(weapon)
        if not self.p.state().flag('pump'): self.recoil_grasp(weapon)

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('weapons', nargs='*', default=WEAPONS)
    parser.add_argument('--seed', type=int, default=3); parser.add_argument('--trials', type=int, default=2)
    parser.add_argument('--keep', action='store_true', help='reuse the running preview instead of restarting it, and leave it running')
    args = parser.parse_args()
    p = Preview(); out = p.dir / 'weapon-checks'; out.mkdir(exist_ok=True)
    if not args.keep: p.restart()
    try:
        p.advance()
        run = Run(p, random.Random(args.seed), out); run.trials = args.trials
        if not args.keep: run.level_start()
        for weapon in args.weapons:
            try: run.weapon(weapon)
            except Exception as error: run.check(weapon, 'completed', False, f'{type(error).__name__}: {error}')
    finally:
        # A preview left running keeps the GPU busy and its screenshots coming.
        if not args.keep: p.stop()
    failed = [r for r in run.results if not r[2]]
    print(f'\n{len(run.results) - len(failed)}/{len(run.results)} checks passed' + (f'; failure snapshots in {out}' if failed else ''))
    for weapon, name, _, detail in failed: print(f'  FAIL {weapon} {name}: {detail}')
    return 1 if failed else 0

if __name__ == '__main__':
    sys.exit(main())
