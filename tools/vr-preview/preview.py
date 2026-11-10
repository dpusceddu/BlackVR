"""Drive the private VR preview: a second copy of the game with simulated controllers.

The preview folder (BLACK_VR_PREVIEW_DIR, default .local/weapon-preview) holds its own
black.toml and hdd (copy both from the build folder), so it never touches the installed
game's saves. The game reads controller poses from poses.toml (BLACK_VR_POSES), writes its
interaction state to state.txt (BLACK_VR_STATE) and takes weapons named in give.txt
(BLACK_VR_GIVE). Linux only: guest memory is read through /proc.

Positions are metres and rotations quaternions (x, y, z, w) in the tracking frame unless
named otherwise; "gun frame" is the tracked gun pose the state file calls drawn_aim.
"""
import math, os, shutil, signal, struct, subprocess, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DIR = Path(os.environ.get('BLACK_VR_PREVIEW_DIR', ROOT / '.local/weapon-preview'))
HEAD = (0.0, 1.65, 0.0)
POUCH = (-.24, 1.12, .10)  # left hip pouch for a level head at HEAD (see UpdateWeapon)

# Vectors and quaternions
def add(*v): return tuple(sum(c) for c in zip(*v))
def sub(a, b): return tuple(x - y for x, y in zip(a, b))
def scale(v, k): return tuple(c * k for c in v)
def dot(a, b): return sum(x * y for x, y in zip(a, b))
def cross(a, b): return (a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0])
def length(v): return math.sqrt(dot(v, v))
def unit(v): return scale(v, 1 / length(v))
def qmul(a, b):
    ax, ay, az, aw = a; bx, by, bz, bw = b
    return (aw*bx+ax*bw+ay*bz-az*by, aw*by-ax*bz+ay*bw+az*bx, aw*bz+ax*by-ay*bx+az*bw, aw*bw-ax*bx-ay*by-az*bz)
def qconj(q): return (-q[0], -q[1], -q[2], q[3])
def qrot(q, v): return qmul(qmul(q, (*v, 0.0)), qconj(q))[:3]
def qaxis(axis, degrees):
    h = math.radians(degrees) / 2; a = unit(axis); s = math.sin(h)
    return (a[0]*s, a[1]*s, a[2]*s, math.cos(h))
def qeuler(yaw=0, pitch=0, roll=0):
    """Yaw about +Y, then pitch about +X, then roll about +Z, as the pose file reads them."""
    return qmul(qmul(qaxis((0, 1, 0), yaw), qaxis((1, 0, 0), pitch)), qaxis((0, 0, 1), roll))
def qangle(a, b):
    return math.degrees(2 * math.acos(min(1.0, abs(dot(a, b)))))
def qbasis(x, y, z):
    """Quaternion of the rotation whose columns are the unit axes x, y, z."""
    m = [[x[0], y[0], z[0]], [x[1], y[1], z[1]], [x[2], y[2], z[2]]]
    t = m[0][0] + m[1][1] + m[2][2]
    if t > 0:
        s = math.sqrt(t + 1) * 2
        return ((m[2][1]-m[1][2])/s, (m[0][2]-m[2][0])/s, (m[1][0]-m[0][1])/s, s/4)
    i = max(range(3), key=lambda k: m[k][k]); j, k = (i + 1) % 3, (i + 2) % 3
    s = math.sqrt(1 + m[i][i] - m[j][j] - m[k][k]) * 2
    q = [0.0] * 4; q[i] = s / 4; q[j] = (m[j][i]+m[i][j]) / s; q[k] = (m[k][i]+m[i][k]) / s; q[3] = (m[k][j]-m[j][k]) / s
    return tuple(q)
def frame(y, z):
    """Orthonormal rotation with its Y along y and Z as close to z as allowed."""
    y = unit(y); x = unit(cross(y, z)); return qbasis(x, y, cross(x, y))

class Pose:
    def __init__(self, position, rotation=(0, 0, 0, 1)):
        self.position = tuple(position); self.rotation = tuple(rotation)
    def apply(self, p): return add(self.position, qrot(self.rotation, p))
    def local(self, p): return qrot(qconj(self.rotation), sub(p, self.position))
    def __mul__(self, other): return Pose(self.apply(other.position), qmul(self.rotation, other.rotation))
    def inverse(self):
        r = qconj(self.rotation); return Pose(scale(qrot(r, self.position), -1), r)

class Hand:
    """One controller: grip pose plus buttons, as the pose file takes them."""
    def __init__(self, position, rotation=(0, 0, 0, 1), grip=0.0, trigger=0.0, primary=False, secondary=False, stick_y=0.0,
                 turn_seconds=0.0, move_seconds=0.0):
        self.pose = Pose(position, rotation); self.grip = grip; self.trigger = trigger
        self.primary = primary; self.secondary = secondary; self.stick_y = stick_y
        self.turn_seconds = turn_seconds  # the game eases to this rotation over that long, from where the hand is
        self.move_seconds = move_seconds  # and to this position, at an even speed
    def toml(self, name):
        p, q = self.pose.position, self.pose.rotation
        return (f'[{name}]\nposition=[{p[0]:.5f},{p[1]:.5f},{p[2]:.5f}]\nrotation=[{q[0]:.6f},{q[1]:.6f},{q[2]:.6f},{q[3]:.6f}]\n'
                f'grip={self.grip}\ntrigger={self.trigger}\nprimary={str(self.primary).lower()}\n'
                f'secondary={str(self.secondary).lower()}\nstick_y={self.stick_y}\nturn_seconds={self.turn_seconds}\n'
                f'move_seconds={self.move_seconds}\n')

def numbers(text): return tuple(float(v) for v in text.split(','))

class State(dict):
    def vec(self, key): return numbers(self[key])
    def pose(self, key):
        v = numbers(self[key]); return Pose(v[:3], v[3:])
    def flag(self, key): return self.get(key) == '1'

class Guest:
    """The preview's guest memory, by Xbox address."""
    def __init__(self, pid): self.file = open(f'/proc/{pid}/mem', 'r+b', buffering=0)
    def read(self, address, size): self.file.seek(0x100000000 + address); return self.file.read(size)
    def write(self, address, data): self.file.seek(0x100000000 + address); self.file.write(data)
    def u32(self, address): return struct.unpack('<I', self.read(address, 4))[0]

class Preview:
    def __init__(self, directory=DIR):
        # Resolved, as the running preview is told apart by its executable's full path.
        self.dir = Path(directory).resolve(); self.left = Hand((-.25, 1.3, -.4)); self.right = Hand((.25, 1.3, -.4))
        self.head = HEAD; self.head_yaw = 0.0; self.head_pitch = -10.0; self.sent = 0.0

    @property
    def pid(self): return int((self.dir / 'pid').read_text())

    def restart(self, binary=ROOT / 'out/build/release/black'):
        """Stop the previous preview (only if it runs the preview's own copy) and start a fresh one."""
        exe = self.dir / 'black'
        self.stop()
        for name in ('state.txt', 'pad.txt', 'give.txt', 'poses.toml'): (self.dir / name).unlink(missing_ok=True)
        shutil.copyfile(binary, exe); exe.chmod(0o755)
        self.send(wait=0)
        env = os.environ | dict(DISPLAY=os.environ.get('DISPLAY', ':0'), SDL_VIDEODRIVER='x11', SDL_AUDIO_DRIVER='dummy',
                                BLACK_VR_PREVIEW='1', BLACK_VR_POSES=str(self.dir / 'poses.toml'),
                                BLACK_VR_STATE=str(self.dir / 'state.txt'), BLACK_PAD_COMMAND=str(self.dir / 'pad.txt'),
                                BLACK_VR_GIVE=str(self.dir / 'give.txt'), XBE_CAPTURE_DIR='captures', XBE_SNAPSHOT=os.environ.get('XBE_SNAPSHOT', '2'))
        env.setdefault('XDG_RUNTIME_DIR', f'/run/user/{os.getuid()}')
        p = subprocess.Popen(['nice', '-n', '15', str(exe)], env=env, cwd=self.dir, stdin=subprocess.DEVNULL,
                             stdout=(self.dir / 'run.log').open('w'), stderr=subprocess.STDOUT, start_new_session=True)
        (self.dir / 'pid').write_text(str(p.pid))

    def stop(self):
        """Stop the preview, if it runs the preview's own copy."""
        if not (self.dir / 'pid').exists(): return
        proc = Path(f'/proc/{self.pid}/exe')
        try: running = str(proc.resolve(strict=True)).removesuffix(' (deleted)')
        except OSError: return  # already gone
        if running != str(self.dir / 'black'):
            print(f'preview: pid {self.pid} runs {running}, not this preview; left alone', file=sys.stderr); return
        # A preview stuck on the disc error screen ignores SIGTERM.
        for sig in (signal.SIGTERM, signal.SIGKILL):
            try: os.kill(self.pid, sig)
            except ProcessLookupError: return
            for _ in range(50):
                if not proc.exists(): return
                time.sleep(.1)
        raise RuntimeError(f'preview pid {self.pid} did not stop')

    def advance(self, timeout=180):
        """Press through the title, difficulty and opening notice until gameplay takes input."""
        next_press = 0; noticed = False
        for _ in range(timeout):
            s = self.state(fresh=False)
            if s.get('playing') == '1':
                if noticed or s.get('weapon_name'): return s
            command = {'PressStart': 'START', 'IntroCredits': 'A', 'blacktitlemenu2': 'A', 'Difficulty': 'A', 'FMVPlayer': 'START'}.get(s.get('page', ''))
            if command and time.monotonic() >= next_press:
                (self.dir / 'pad.txt').write_text(command + ' 250\n'); next_press = time.monotonic() + 4
            time.sleep(1)
        raise TimeoutError('the preview did not reach gameplay')

    def state(self, fresh=True, timeout=5):
        """The latest state file; with fresh, one written after the last pose was sent."""
        path = self.dir / 'state.txt'; end = time.time() + timeout
        while True:
            try:
                if not fresh or path.stat().st_mtime > self.sent + .3:
                    return State(line.split('=', 1) for line in path.read_text().splitlines() if '=' in line)
            except (FileNotFoundError, ValueError): pass
            if time.time() > end: raise TimeoutError('no fresh state')
            time.sleep(.05)

    def send(self, wait=.45):
        q = qeuler(self.head_yaw, self.head_pitch)
        # Written beside the file and renamed over it, so the game never reads half a pose file.
        (self.dir / 'poses.partial').write_text(
            f'[head]\nposition=[{self.head[0]},{self.head[1]},{self.head[2]}]\nrotation=[{q[0]:.6f},{q[1]:.6f},{q[2]:.6f},{q[3]:.6f}]\n'
            + self.left.toml('left') + self.right.toml('right'))
        os.replace(self.dir / 'poses.partial', self.dir / 'poses.toml')
        self.sent = time.time()
        if wait: time.sleep(wait)

    def step(self, wait=.45):
        self.send(wait); return self.state()

    def give(self, name, timeout=25):
        """Hand the player a weapon and wait until its rig is registered and measured."""
        (self.dir / 'give.txt').write_text(name + '\n')
        end = time.time() + timeout
        while time.time() < end:
            s = self.step(.5)
            if s.get('weapon_name') == name and s.flag('registered') and 'drawn_rear_distance' in s and int(s.get('rig_steady', '0')) >= 10:
                return s
        raise TimeoutError(f'{name} was not equipped and registered')

    def guest(self): return Guest(self.pid)

    def inventory(self):
        """Names in the preview's native weapon slots; read without changing them."""
        g = self.guest(); player = g.u32(0x2D45D4) + 0x30; inventory = player + 0x278
        slots = g.u32(inventory + 0x20); count = g.read(inventory + 0x42, 1)[0]
        table = g.u32(g.u32(0x2D12D0)); entries = g.u32(table + 4)
        names = []
        for slot in range(count):
            weapon = g.u32(slots + slot * 4)
            if not weapon: continue
            kind = g.read(weapon, 1)[0]; key = int.from_bytes(g.read(entries + kind * 0x20, 8), 'little')
            text = ''
            for _ in range(12):
                key, digit = divmod(key, 40); text = ' -/0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_'[digit] + text
            names.append(text.rstrip())
        return names

    def set_clip(self, rounds):
        """Set the held weapon's loaded rounds directly (the game reads them back each tick)."""
        g = self.guest(); player = g.u32(0x2D45D4) + 0x30; weapon = g.u32(player + 0x29C); magazine = g.u32(weapon + 0xF4)
        g.write(magazine + 0x18, struct.pack('<H', rounds))

    def snapshot(self, path, timeout=3):
        """Copy to path the first preview screenshot (taken every two seconds) after the last pose was sent."""
        end = time.time() + timeout
        while True:
            shots = sorted((self.dir / 'snapshots').glob('*.bmp'), key=lambda p: p.stat().st_mtime)
            if shots and (shots[-1].stat().st_mtime > self.sent or time.time() > end): break
            time.sleep(.1)
        if shots: shutil.copyfile(shots[-1], path)
