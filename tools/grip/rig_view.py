#!/usr/bin/env python3
"""Draw a recorded first-person rig (src/vr/recording.h) with the game's own gun and arms model, untextured.

    rig_view.py RECORDING.bvr list                     the recording's state lines and its rigs' times
    rig_view.py RECORDING.bvr SECONDS OUT.png [...]    the rig nearest SECONDS (from the first tracked frame) from
                                                       the eye, from the player's left and from above
      --models DIR   where levels/*/fpguns/*.db are (default: $BLACK_MODELS)
      --every S --to T   several pictures, SECONDS to T every S, as OUT-<seconds>.png
      --focus BONE --span M   side and top views centred on BONE, M metres across, the arms see-through
      --side YAW,PITCH   the side view seen from YAW degrees round from the player's left (positive towards the
                         front) and PITCH degrees from above

The side and top views are in the head's yaw frame: the player faces right in the side view and up in the top view.
The left arm is blue, the right arm sand, the gun grey and the ammunition orange. Plain Python; rsvg-convert makes
the PNG."""
import argparse, glob, math, os, struct, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import model as gripmodel

ap = argparse.ArgumentParser()
ap.add_argument('recording'); ap.add_argument('time'); ap.add_argument('out', nargs='?')
ap.add_argument('--models', default=os.environ.get('BLACK_MODELS', ''))
ap.add_argument('--every', type=float); ap.add_argument('--to', type=float)
ap.add_argument('--focus'); ap.add_argument('--span', type=float, default=1.0)
ap.add_argument('--side', default='0,0')
a = ap.parse_args()

def chunks(path):
    d = open(path, 'rb').read()
    assert d[:8] == b'BVRREC01', 'no recording'
    at = 8
    while at + 8 <= len(d):
        tag = d[at:at+4]; n = struct.unpack_from('<I', d, at+4)[0]
        if at + 8 + n > len(d): return  # cut short where the game stopped
        yield tag, d[at+8:at+8+n]; at += 8 + n

first = None; rigs = []; states = []; names = []
for tag, b in chunks(a.recording):
    if tag == b'TRAK':
        t = struct.unpack_from('<d', b)[0]; first = t if first is None else first
    elif tag == b'STAT': states.append((struct.unpack_from('<d', b)[0], b[8:].decode('latin1')))
    elif tag == b'NAME':
        n = struct.unpack_from('<H', b)[0]; at = 2; names = []
        for _ in range(n): l = b[at]; names.append(b[at+1:at+1+l].decode()); at += 1 + l
    elif tag == b'RIG ':
        t = struct.unpack_from('<d', b)[0]; l = b[8]; weapon = b[9:9+l].decode(); at = 9 + l
        n = struct.unpack_from('<H', b, at)[0]; at += 2
        bones = [struct.unpack_from('<16f', b, at + 64*i) for i in range(n)]; at += 64*n
        rigs.append((t, weapon, names, bones, struct.unpack_from('<16f', b, at)))
first = first if first is not None else 0
if a.time == 'list':
    for t, line in states: print(f'{t-first:8.2f}  {line}')
    if rigs: print(f'{len(rigs)} rigs, {rigs[0][0]-first:.2f} to {rigs[-1][0]-first:.2f} s')
    sys.exit()
if not rigs: sys.exit('the recording holds no rigs')

meshes = {}
def mesh(weapon):
    """Vertices in the model's own space with their three bones and weights, and the triangles by part."""
    if weapon in meshes: return meshes[weapon]
    if not a.models: sys.exit('pass --models DIR or set BLACK_MODELS to the extracted disc folder')
    paths = sorted(glob.glob(os.path.join(a.models, 'levels', '*', 'fpguns', weapon.lower() + '.db')))
    if not paths: sys.exit(f'no {weapon.lower()}.db under {a.models}')
    d = open(paths[0], 'rb').read(); u = lambda p: struct.unpack_from('<I', d, p)[0]
    M, c, p = gripmodel._skeleton(d)
    bone_names = [d[M+u(p+4*i):M+u(p+4*i)+24].split(b'\0')[0].decode() for i in range(c)]
    # affine: the stored W lanes are not 0, 0, 0, 1
    binds = []
    for i in range(c):
        b = list(struct.unpack_from('<16f', d, M+u(M+0x54)+64*i)); b[3] = b[7] = b[11] = 0; b[15] = 1; binds.append(b)
    P = M + u(M+0x1c); verts = []; tris = []
    for k in range(u(M+0x24)):
        rec = P + 28*k; w = struct.unpack_from('<7I', d, rec); dr = rec + w[3]; stride = w[5]
        prim = u(dr+0x20); count = struct.unpack_from('<H', d, dr+0x24)[0]
        ix = struct.unpack_from(f'<{count}H', d, dr + u(dr+0x28)); base = len(verts)
        for i in range(max(ix) + 1):
            x, y, z, *wt, r0, r1, r2 = struct.unpack_from('<3f4B3H', d, rec + w[1] + stride*i)
            verts.append(((x, y, z), (r0//3, r1//3, r2//3), [v/255 for v in wt[:3]]))
        if prim == 6: tri = [(ix[i], ix[i+1], ix[i+2]) if i % 2 == 0 else (ix[i+1], ix[i], ix[i+2]) for i in range(count-2)]
        else: tri = [tuple(ix[i:i+3]) for i in range(0, count-2, 3)]
        tris += [tuple(base + v for v in t) for t in tri if len(set(t)) == 3]
    meshes[weapon] = (bone_names, binds, verts, tris); return meshes[weapon]

def mul(m, n):
    return [sum(m[r*4+k]*n[k*4+c] for k in range(4)) for r in range(4) for c in range(4)]
def point(v, m): return [v[0]*m[0]+v[1]*m[4]+v[2]*m[8]+m[12], v[0]*m[1]+v[1]*m[5]+v[2]*m[9]+m[13], v[0]*m[2]+v[1]*m[6]+v[2]*m[10]+m[14]]
def sub(p, q): return [p[i]-q[i] for i in range(3)]
def dot(p, q): return sum(p[i]*q[i] for i in range(3))
def cross(p, q): return [p[1]*q[2]-p[2]*q[1], p[2]*q[0]-p[0]*q[2], p[0]*q[1]-p[1]*q[0]]
def unit(p): l = math.sqrt(dot(p, p)) or 1; return [c/l for c in p]

def colour(name):
    if name.endswith('_lft') or name == 'Joint_wrist_twist': return (90, 130, 200)
    if name.endswith('_rt'): return (205, 175, 130)
    if any(k in name for k in ('Magazine', 'Bullet', 'Clip', 'Shell', 'Rocket', 'Grenade', 'Lead')): return (230, 140, 40)
    return (150, 150, 155)

def draw(rig, out):
    t, weapon, rig_names, bones, head = rig
    bone_names, binds, verts, tris = mesh(weapon)
    drawn = dict(zip(rig_names, bones))
    skin = []; hidden = set()
    for b, name in enumerate(bone_names):
        m = drawn.get(name)
        if m is None or all(abs(v) < 1e-9 for v in m[:12]): skin.append(None); hidden.add(b); continue
        skin.append(mul(binds[b], m))
    # The game turns tracking poses half a turn about +Y (VrPose): the head's forward is its +Z row and its right
    # the -X row. The side and top views are in its yaw frame, up the model's +Y.
    hp = head[12:15]; ahead = head[8:11]
    fwd = unit([ahead[0], 0, ahead[2]]); up = [0, 1, 0]; right = cross(fwd, up)
    eye_fwd = unit(ahead); eye_up = unit(head[4:7]); eye_right = unit([-c for c in head[0:3]])
    P = []
    for v, bs, ws in verts:
        acc = [0, 0, 0]; tot = 0
        for bi, wi in zip(bs, ws):
            if wi <= 0 or skin[bi] is None: continue
            q = point(v, skin[bi]); acc = [acc[i] + q[i]*wi for i in range(3)]; tot += wi
        P.append(None if tot <= 0 else [c/tot for c in acc])
    faces = []
    for tri in tris:
        pts = [P[i] for i in tri]
        if any(p is None for p in pts): continue
        name = bone_names[verts[tri[0]][1][0]]
        faces.append((pts, colour(name), .35 if a.focus and (name.endswith(('_lft', '_rt')) or name == 'Joint_wrist_twist') else 1))
    light = unit([.3, .8, .5])
    def panel(project, depth, x0, y0, size, scale, label, normal_axis):
        clip = f'c{x0}'
        out_s = [f'<clipPath id="{clip}"><rect x="{x0}" y="{y0}" width="{size}" height="{size}"/></clipPath>'
                 f'<g clip-path="url(#{clip})"><rect x="{x0}" y="{y0}" width="{size}" height="{size}" fill="#f4f4f0" stroke="#999"/>'
                 f'<text x="{x0+6}" y="{y0+16}" font-size="13" font-family="Helvetica">{label}</text>']
        items = []
        for pts, col, alpha in faces:
            s = [project(p) for p in pts]
            if any(q is None for q in s): continue
            n = unit(cross(sub(pts[1], pts[0]), sub(pts[2], pts[0])))
            shade = .45 + .55 * abs(dot(n, light))
            items.append((sum(depth(p) for p in pts) / 3, s, tuple(int(c*shade) for c in col), alpha))
        items.sort(key=lambda i: -i[0])
        for _, s, col, alpha in items:
            pts_s = ' '.join(f'{x0 + size/2 + q[0]*scale:.1f},{y0 + size/2 - q[1]*scale:.1f}' for q in s)
            edge = f'stroke="rgb{col}" stroke-width=".4"' if alpha == 1 else 'stroke="none"'
            out_s.append(f'<polygon points="{pts_s}" fill="rgb{col}" fill-opacity="{alpha}" {edge}/>')
        out_s.append('</g>'); return out_s
    rel = lambda p: sub(p, hp)
    # from the eye: perspective, 100 degrees across
    def eye(p):
        r = rel(p); z = dot(r, eye_fwd)
        return None if z < .02 else (dot(r, eye_right)/z/math.tan(math.radians(50))*.5, dot(r, eye_up)/z/math.tan(math.radians(50))*.5)
    centre = [0, 0, 0]
    if a.focus and a.focus in drawn: centre = rel(drawn[a.focus][12:15])
    k = 1 / a.span
    yaw, pitch = (math.radians(float(v)) for v in a.side.split(','))
    # the camera's direction from what it looks at: the player's left, turned towards the front, then raised
    cam = [-right[i]*math.cos(yaw) + fwd[i]*math.sin(yaw) for i in range(3)]
    cam = unit([cam[i]*math.cos(pitch) + up[i]*math.sin(pitch) for i in range(3)])
    s_right = unit(cross(cam, up)); s_up = cross(s_right, cam)
    origin = centre if a.focus else [fwd[i]*.25 + up[i]*-.3 for i in range(3)]
    side = lambda p: (dot(sub(rel(p), origin), s_right) * k, dot(sub(rel(p), origin), s_up) * k)
    top = lambda p: ((dot(rel(p), right) - dot(centre, right)) * k, (dot(rel(p), fwd) - (dot(centre, fwd) if a.focus else .25)) * k)
    S = 520; svg = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{3*S+40}" height="{S+50}">',
                    f'<text x="10" y="22" font-size="16" font-family="Helvetica">{weapon} at {t-first:.2f} s</text>']
    svg += panel(eye, lambda p: dot(rel(p), eye_fwd), 10, 36, S, S, 'from the eye', None)
    side_label = "from the player's left (forward right" if a.side == '0,0' else f'turned {a.side} from the left ('
    svg += panel(side, lambda p: -dot(rel(p), cam), 20+S, 36, S, S, f"{side_label}, {a.span:g} m across)", None)
    svg += panel(top, lambda p: -dot(rel(p), up), 30+2*S, 36, S, S, f'from above (forward up, {a.span:g} m across)', None)
    # each arm's joints, shoulder to elbow to wrist to the middle knuckle, over the meshes
    for side_name, col in (() if a.focus else (('lft', '#1d3f8f'), ('rt', '#8a5a14'))):
        chain = [drawn.get(f'{j}_{side_name}') for j in ('Shoulder', 'Elbow', 'Wrist', 'Finger2_Top')]
        chain = [m[12:15] for m in chain if m is not None]
        for x0, proj in ((10, eye), (20+S, side), (30+2*S, top)):
            pts = [proj(p) for p in chain]
            if any(q is None for q in pts) or len(pts) < 2: continue
            xy = ' '.join(f'{x0+S/2+q[0]*S:.1f},{36+S/2-q[1]*S:.1f}' for q in pts)
            svg.append(f'<polyline points="{xy}" fill="none" stroke="{col}" stroke-width="3"/>')
            svg += [f'<circle cx="{x0+S/2+q[0]*S:.1f}" cy="{36+S/2-q[1]*S:.1f}" r="4" fill="{col}"/>' for q in pts]
    # the head: a dot and its forward
    for x0, proj in ((20+S, side), (30+2*S, top)):
        hx, hy = proj(hp); fx, fy = proj([hp[i] + eye_fwd[i]*.12 for i in range(3)])
        svg.append(f'<circle cx="{x0+S/2+hx*S:.1f}" cy="{36+S/2-hy*S:.1f}" r="5" fill="#c33"/>'
                   f'<line x1="{x0+S/2+hx*S:.1f}" y1="{36+S/2-hy*S:.1f}" x2="{x0+S/2+fx*S:.1f}" y2="{36+S/2-fy*S:.1f}" stroke="#c33" stroke-width="2"/>')
    svg.append('</svg>')
    svg_path = out[:-4] + '.svg'
    open(svg_path, 'w').write('\n'.join(svg))
    subprocess.run(['rsvg-convert', '-o', out, svg_path], check=True); os.remove(svg_path)
    print(out)

def nearest(s): return min(rigs, key=lambda r: abs(r[0] - first - s))
start = float(a.time)
if a.every:
    s = start
    while s <= (a.to if a.to is not None else start) + 1e-6:
        draw(nearest(s), f'{a.out[:-4]}-{s:06.2f}.png'); s += a.every
else: draw(nearest(start), a.out)
