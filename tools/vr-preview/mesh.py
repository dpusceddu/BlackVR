"""Read a held gun's first-person mesh out of the preview, in the muzzle frame VR puts on the tracked muzzle.

Skins every vertex with the posed palette and prints, for each bone, how many vertices it carries and their bounds,
then a side profile of the gun: for each slice along the barrel, the lowest and highest vertex and the width. Last,
for each of the mesh's parts (one draw each), its vertex buffer, what it carries and the area its triangles face
left (-X), right (+X), up and down, which shows a side the model leaves open. The
muzzle frame is the locator's: +Z along the shot, +Y up, units metres. Both the palette and the locator's own matrix
([anim+0x44]) are in the model's space, so neither the world matrices nor the VR draw's locator stand-in enter.

    python3 tools/vr-preview/mesh.py [--keep] [--slice CM] [--json FILE] BG1_SNR
"""
import argparse, json, struct
from pathlib import Path
from preview import Hand, Preview
from weapons import REST, BASE

def matrix(guest, address):
    m = list(struct.unpack('<16f', guest.read(address, 64)))
    m[3] = m[7] = m[11] = 0.0; m[15] = 1.0
    return m

def apply(m, v): return tuple(v[0] * m[i] + v[1] * m[4 + i] + v[2] * m[8 + i] + m[12 + i] for i in range(3))

def inverse(m):
    """The inverse of an affine row-vector matrix."""
    r = [[m[i * 4 + j] for j in range(3)] for i in range(3)]
    det = (r[0][0] * (r[1][1] * r[2][2] - r[1][2] * r[2][1]) - r[0][1] * (r[1][0] * r[2][2] - r[1][2] * r[2][0])
           + r[0][2] * (r[1][0] * r[2][1] - r[1][1] * r[2][0]))
    inv = [[(r[(j + 1) % 3][(i + 1) % 3] * r[(j + 2) % 3][(i + 2) % 3] - r[(j + 1) % 3][(i + 2) % 3] * r[(j + 2) % 3][(i + 1) % 3]) / det
            for j in range(3)] for i in range(3)]
    t = [-sum(m[12 + k] * inv[k][j] for k in range(3)) for j in range(3)]
    return [inv[0][0], inv[0][1], inv[0][2], 0, inv[1][0], inv[1][1], inv[1][2], 0, inv[2][0], inv[2][1], inv[2][2], 0, *t, 1]

def local(frame, p):
    """A world point in a frame given by a row-vector matrix (rows are the axes, row 3 the origin)."""
    d = [p[i] - frame[12 + i] for i in range(3)]
    return tuple(sum(d[j] * frame[i * 4 + j] for j in range(3)) / sum(frame[i * 4 + j] ** 2 for j in range(3)) for i in range(3))

def read_mesh(guest):
    """Every vertex of the held first-person model in the muzzle frame, with the bone that carries most of it."""
    player = guest.u32(0x2D45D4) + 0x30; mesh = guest.u32(guest.u32(player + 0x320)); anim = guest.u32(player + 0x328)
    instance = guest.u32(anim + 0x54); palette = guest.u32(instance + 0x50)
    remap = guest.u32(guest.u32(anim + 0x50) + 0x34); names = guest.u32(mesh + 0x60); count = guest.u32(mesh + 0x5C)
    bone_names = [guest.read(guest.u32(names + i * 4), 32).split(b'\0')[0].decode() for i in range(count)]
    # A vertex's bone registers are three a bone, in the mesh's order. The mesh is in the bind pose (mesh+0x54), and
    # the palette holds each bone's posed matrix at its remapped slot, in the model's space.
    binds = guest.u32(mesh + 0x54)
    skin = [None] * count
    for i in range(count):
        slot = guest.u32(remap + i * 4)
        if slot == 0xFFFFFFFF: continue  # a bone the palette leaves out (the AK, SMG, HVY, P90 and M16 have some)
        skin[i] = (inverse(matrix(guest, binds + i * 64)), matrix(guest, palette + slot * 64))
    muzzle = matrix(guest, guest.u32(anim + 0x44))
    vertices, parts = [], []
    for part_index in range(guest.u32(mesh + 0x24)):
        part = guest.u32(mesh + 0x1C) + part_index * 28
        vb, stride, draw = guest.u32(part + 4) | 0x80000000, guest.u32(part + 20), guest.u32(part + 12)
        n = struct.unpack('<H', guest.read(draw + 0x24, 2))[0]
        used = max(struct.unpack(f'<{n}H', guest.read(guest.u32(draw + 0x28), n * 2))) + 1
        data = guest.read(vb, used * stride)
        indices = struct.unpack(f'<{n}H', guest.read(guest.u32(draw + 0x28), n * 2))
        first = len(vertices); placed = {}
        for v in range(used):
            x, y, z, w0, w1, _, _, r0, r1 = struct.unpack_from('<3f4B2H', data, v * stride)
            # Two weights and two bone registers: palette slot (register - 9) / 3
            world = [0.0, 0.0, 0.0]; total = 0
            for w, r in ((w0, r0), (w1, r1)):
                if not w or r // 3 >= count or not skin[r // 3]: continue
                bind, posed = skin[r // 3]
                p = apply(posed, apply(bind, (x, y, z)))
                world = [world[i] + p[i] * w for i in range(3)]; total += w
            if not total: continue
            heaviest = (r0 if w0 >= w1 else r1) // 3
            placed[v] = len(vertices)
            vertices.append((local(muzzle, [c / total for c in world]), bone_names[heaviest] if heaviest < count else str(heaviest)))
        parts.append({'vb': vb, 'indices': n, 'vertices': vertices[first:],
                      'triangles': triangles(indices, placed, guest.u32(draw + 0x20))})
    return vertices, parts

def triangles(indices, placed, primitive):
    """A draw's triangles as vertex numbers: a list (primitive 5) or a strip (6), whose every other triangle is
    wound the other way; degenerate ones, which join strips, are left out."""
    if primitive == 5: corners = [indices[t:t + 3] for t in range(0, len(indices) - 2, 3)]
    else: corners = [indices[t:t + 3] if t % 2 == 0 else (indices[t + 1], indices[t], indices[t + 2])
                     for t in range(len(indices) - 2)]
    return [tuple(placed[i] for i in c) for c in corners if len(set(c)) == 3 and all(i in placed for i in c)]

def facing(vertices, triangles):
    """The area of the triangles whose normal points mostly along -X, +X, +Y and -Y, in square centimetres. The
    winding is taken as clockwise front, D3D's default."""
    area = {'-x': 0.0, '+x': 0.0, '+y': 0.0, '-y': 0.0}
    for a, b, c in triangles:
        p, q, r = vertices[a][0], vertices[b][0], vertices[c][0]
        u = [q[i] - p[i] for i in range(3)]; v = [r[i] - p[i] for i in range(3)]
        # the muzzle frame is left handed as the game's are, so clockwise front gives u x v towards the viewer
        n = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
        size = sum(x * x for x in n) ** .5
        if not size: continue
        axis = max(range(3), key=lambda i: abs(n[i]))
        if axis == 2: continue
        area[('-' if n[axis] < 0 else '+') + 'xy'[axis]] += size / 2 * 1e4
    return area

def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('gun')
    parser.add_argument('--keep', action='store_true', help='leave the preview running afterwards')
    parser.add_argument('--slice', type=float, default=2.0, help='profile slice length in centimetres')
    parser.add_argument('--json', type=Path, help='write the vertices and their bones here')
    args = parser.parse_args()
    p = Preview(); p.restart(); p.advance()
    try:
        p.left = Hand(REST); p.right = Hand(BASE); p.give(args.gun)
        vertices, parts = read_mesh(p.guest())
    finally:
        if not args.keep: p.stop()
    if args.json: args.json.write_text(json.dumps([[*v, b] for v, b in vertices]))
    bones = {}
    for v, b in vertices: bones.setdefault(b, []).append(v)
    for b, vs in sorted(bones.items(), key=lambda kv: -len(kv[1])):
        lo = [min(v[i] for v in vs) for i in range(3)]; hi = [max(v[i] for v in vs) for i in range(3)]
        print(f'{b:28} {len(vs):5} x {lo[0]:+.3f}..{hi[0]:+.3f} y {lo[1]:+.3f}..{hi[1]:+.3f} z {lo[2]:+.3f}..{hi[2]:+.3f}')
    gun = [v for v, b in vertices if not any(k in b for k in ('Finger', 'Thumb', 'Wrist', 'Elbow', 'Shoulder', 'twist'))]
    step = args.slice / 100
    print('profile along the barrel (z), gun bones only: lowest and highest y, x range')
    for k in range(int(min(v[2] for v in gun) // step), int(max(v[2] for v in gun) // step) + 1):
        s = [v for v in gun if k * step <= v[2] < (k + 1) * step]
        if s: print(f'  z {k * step:+.2f} y {min(v[1] for v in s):+.3f}..{max(v[1] for v in s):+.3f} '
                    f'x {min(v[0] for v in s):+.3f}..{max(v[0] for v in s):+.3f} ({len(s)})')
    print('parts: vertex buffer, indices, vertices, bones, area facing each way (cm2)')
    for i, part in enumerate(parts):
        names = sorted({b for _, b in part['vertices']})
        area = facing(vertices, part['triangles'])
        print(f'  {i} {part["vb"]:08X} {part["indices"]:5} {len(part["vertices"]):5} '
              f'{", ".join(names[:4])}{" ..." if len(names) > 4 else ""}: '
              + ' '.join(f'{k} {v:.0f}' for k, v in area.items()))
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
