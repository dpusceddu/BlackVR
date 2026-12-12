#!/usr/bin/env python3
"""Pose a left-hand grasp in Blender and bring it back as the game's values.

    pose_blend.py export RECORDING.bvr SECONDS OUT.blend [--item BONE] [--mirror-gun] [--models DIR]
        the rig the game drew nearest SECONDS (from the first tracked frame) as a Blender file for rack posing: the gun
        with its item (default its *_Slide bone) back at rest, the left arm skinned to an armature that follows the item,
        the right arm for reference, and a camera at the eye. --mirror-gun mirrors the gun mesh across X=0 (for AK1).
    pose_blend.py pose IN.blend VALUES.json OUT.blend
        the hand set from a rack entry's values (JSON: rotation, palm, curl, thumb), as the game draws them
    pose_blend.py import IN.blend
        the posed hand back as a rack entry for src/vr/weapons.cpp (rotation, palm, curl, thumb, front), plus wrist bend
    pose_blend.py export-held RECORDING.bvr SECONDS OUT.blend [--item BONE] [--mirror-z Z0] [--raw-item] [--models DIR]
        the rig nearest SECONDS as a Blender file for held-item posing: the held ammo separated as 'item' (with its
        origin and axes as its object transform), left arm skinned to 'hand', gun and right arm for context, and eye.
    pose_blend.py pose-held IN.blend VALUES.json OUT.blend
        the item and fingers set from held values (JSON: rotation, position, curl, thumb) while keeping the recorded wrist
    pose_blend.py import-held IN.blend
        the posed hand and item back as item_from_hand and magazine_grasp for src/vr/weapons.cpp / src/vr/spas.h
    pose_blend.py export-suppressor RECORDING.bvr SECONDS OUT.blend [--weapon BG1_XXX] [--along M] [--thumb-forward 0|1] [--radius M] [--models DIR]
        the rig nearest SECONDS as a Blender file with the gun's suppressor static mesh (0x20680) placed in the hand
    pose_blend.py suppressor-part BG1_XXX OUT.txt [--models DIR]
        write the suppressor mesh triangles and vertex normals in gun frame for grip_fit
    pose_blend.py render IN.blend OUT.png [--span M] [--xray 1] [--hide-gun 1]
        orthographic views round the hand, M metres across, and the eye's, as one picture

Blender (BLENDER, auto-detected from PATH or macOS default) runs in the background; the rest is plain
Python. The gun frame is +X right, +Y up, -Z forward; in Blender it is X right, Y forward, Z up."""
import json, math, os, shutil, struct, subprocess, sys, glob, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
BLENDER = os.environ.get('BLENDER') or shutil.which('blender') or '/Applications/Blender.app/Contents/MacOS/Blender'
FINGERS = [f'{d}_{j}_lft' for d in ('Finger1', 'Finger2', 'Finger3', 'Finger4') for j in ('Top', 'Mid', 'Tip')]
THUMB = [f'Thumb_{j}_lft' for j in ('Top', 'Mid', 'Tip')]
HAND = ['Wrist_lft'] + FINGERS + THUMB

def dot(p, q): return sum(p[i]*q[i] for i in range(3))
def sub(p, q): return [p[i]-q[i] for i in range(3)]
def add(p, q): return [p[i]+q[i] for i in range(3)]
def scale(p, k): return [c*k for c in p]
def cross(p, q): return [p[1]*q[2]-p[2]*q[1], p[2]*q[0]-p[0]*q[2], p[0]*q[1]-p[1]*q[0]]
def unit(p): l = math.sqrt(dot(p, p)) or 1; return [c/l for c in p]

# ---------------------------------------------------------------- inside Blender
def blender_main(argv):
    import bpy, mathutils
    B = lambda v: mathutils.Vector((v[0], -v[2], v[1]))          # gun frame -> Blender
    G = lambda v: [v[0], v[2], -v[1]]                              # Blender -> gun frame
    if argv[0] == 'build':
        data = json.load(open(argv[1]))
        bpy.ops.wm.read_factory_settings(use_empty=True)
        scene = bpy.context.scene; scene.unit_settings.system = 'METRIC'
        def material(name, rgba):
            m = bpy.data.materials.new(name); m.diffuse_color = rgba; return m
        def add_mesh(name, part, mat):
            me = bpy.data.meshes.new(name); me.from_pydata([B(v) for v in part['verts']], [], part['tris']); me.update()
            ob = bpy.data.objects.new(name, me); scene.collection.objects.link(ob); me.materials.append(mat); return ob
        gun = add_mesh('gun', data['gun'], material('gun', (.55, .55, .58, 1)))
        gun.hide_select = True
        if data.get('item_mesh') and data['item_mesh']['verts']:
            item_ob = add_mesh('item', data['item_mesh'], material('item', (.90, .55, .16, 1)))
            ip = data['item_pose']
            X_i, Y_i, Z_i = ip['axes']
            m_it = mathutils.Matrix((B(X_i), -B(Z_i), B(Y_i))).transposed()
            item_ob.matrix_world = mathutils.Matrix.Translation(B(ip['origin'])) @ m_it.to_4x4()
        if data['right']['verts']:
            right = add_mesh('right arm', data['right'], material('right arm', (.8, .68, .5, 1))); right.hide_select = True
        left = add_mesh('left arm', data['left'], material('left arm', (.35, .5, .8, 1)))
        # the armature, its rest the drawn pose
        arm = bpy.data.armatures.new('hand'); rig = bpy.data.objects.new('hand', arm); scene.collection.objects.link(rig)
        arm.display_type = 'STICK'; rig.show_in_front = True
        bpy.context.view_layer.objects.active = rig; bpy.ops.object.mode_set(mode='EDIT')
        bones = data['bones']; wrist_y = bones['Wrist_lft']['axes'][1]
        edit = {}
        for name, b in bones.items():
            e = arm.edit_bones.new(name); head = b['head']; e.head = B(head)
            e.tail = B(add(head, scale(b['dir'], b['length'])))
            if name in FINGERS:   # the bone's X along the wrist's Y: the game's bend axis
                e.align_roll(B(cross(wrist_y, b['dir'])))
            else:
                e.align_roll(B(b['axes'][2]))
            edit[name] = e
        for name, parent in data['parents'].items():
            if name in edit and parent in edit: edit[name].parent = edit[parent]
        bpy.ops.object.mode_set(mode='OBJECT')
        for name in bones:
            pb = rig.pose.bones[name]
            if name in FINGERS:
                pb.rotation_mode = 'XYZ'; pb.lock_rotation = (False, True, True); pb.lock_location = (True, True, True)
            elif name in THUMB:
                pb.rotation_mode = 'XYZ'; pb.lock_location = (True, True, True)
            elif name == 'Wrist_lft':
                pb.rotation_mode = 'XYZ'
            else:
                pb.lock_location = (True, True, True); pb.lock_rotation = (True, True, True); pb.lock_rotation_w = True
                pb.lock_rotations_4d = True
        for name, weights in data['left']['groups'].items():
            g = left.vertex_groups.new(name=name)
            for i, w in weights: g.add([i], w, 'REPLACE')
        mod = left.modifiers.new('hand', 'ARMATURE'); mod.object = rig
        left.parent = rig
        meta = {k: data[k] for k in ('weapon', 'time', 'item', 'shift', 'recording', 'mode') if k in data}
        meta['axes'] = {n: bones[n]['axes'] for n in HAND}
        if 'forearm_dir' in data: meta['forearm_dir'] = data['forearm_dir']
        rig['game'] = json.dumps(meta)
        if data.get('eye'):
            cam = bpy.data.cameras.new('eye'); cam.lens_unit = 'FOV'; cam.angle = math.radians(90); cam.clip_start = .01
            co = bpy.data.objects.new('eye', cam); scene.collection.objects.link(co); scene.camera = co
            e = data['eye']; m = mathutils.Matrix((B(e['right']), B(e['up']), -B(e['forward']))).transposed()
            co.matrix_world = mathutils.Matrix.Translation(B(e['at'])) @ m.to_4x4()
        light = bpy.data.lights.new('light', 'SUN'); lo = bpy.data.objects.new('light', light); scene.collection.objects.link(lo)
        lo.rotation_euler = (math.radians(40), 0, math.radians(30))
        for ob in scene.objects: ob.select_set(ob is rig)
        bpy.context.view_layer.objects.active = rig
        bpy.ops.object.mode_set(mode='POSE')          # opens ready to pose, looking through the eye
        for screen in bpy.data.screens:
            for area in screen.areas:
                if area.type != 'VIEW_3D': continue
                space = area.spaces.active; space.clip_start = .005; space.clip_end = 100
                r = space.region_3d; r.view_location = B(bones['Wrist_lft']['head']); r.view_distance = .45
                if data.get('eye'): r.view_perspective = 'CAMERA'
        bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(argv[2]))
    elif argv[0] == 'read':
        bpy.ops.wm.open_mainfile(filepath=os.path.abspath(argv[1]))
        rig = bpy.data.objects['hand']; game = json.loads(rig['game']); out = {'game': game, 'bones': {}}
        for name in HAND:
            rest = rig.matrix_world @ rig.data.bones[name].matrix_local
            pose = rig.matrix_world @ rig.pose.bones[name].matrix
            turn = pose.to_3x3() @ rest.to_3x3().inverted()
            axes = [G(turn @ B(a)) for a in game['axes'][name]]
            out['bones'][name] = {'head': G(pose.translation), 'axes': [list(a) for a in axes]}
        if 'Elbow_lft' in rig.pose.bones:
            elbow_head = G((rig.matrix_world @ rig.pose.bones['Elbow_lft'].matrix).translation)
            out['elbow_head'] = elbow_head
        if 'item' in bpy.data.objects:
            mw = bpy.data.objects['item'].matrix_world
            cols = mw.to_3x3().col
            out['item_pose'] = {'origin': G(mw.translation), 'axes': [unit(G(cols[0])), unit(G(cols[2])), unit(G(-cols[1]))]}
        json.dump(out, open(argv[2], 'w'))
    elif argv[0] == 'set':
        bpy.ops.wm.open_mainfile(filepath=os.path.abspath(argv[1]))
        rig = bpy.data.objects['hand']; game = json.loads(rig['game']); target = json.load(open(argv[2]))
        bpy.context.view_layer.objects.active = rig
        if rig.mode != 'POSE': bpy.ops.object.mode_set(mode='POSE')
        bones_t = target.get('bones', target)
        for name in HAND:      # parents first: the order of HAND
            if name not in bones_t: continue
            t = bones_t[name]; rest = rig.matrix_world @ rig.data.bones[name].matrix_local
            A_rest = mathutils.Matrix([B(a) for a in game['axes'][name]]).transposed()
            A_new = mathutils.Matrix([B(a) for a in t['axes']]).transposed()
            rot = A_new @ A_rest.transposed() @ rest.to_3x3()
            m = mathutils.Matrix.Translation(B(t['head'])) @ rot.to_4x4()
            rig.pose.bones[name].matrix = rig.matrix_world.inverted() @ m
            bpy.context.view_layer.update()
        if 'item_pose' in target and 'item' in bpy.data.objects:
            ip = target['item_pose']
            X_i, Y_i, Z_i = ip['axes']
            m_it = mathutils.Matrix((B(X_i), -B(Z_i), B(Y_i))).transposed()
            bpy.data.objects['item'].matrix_world = mathutils.Matrix.Translation(B(ip['origin'])) @ m_it.to_4x4()
        bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(argv[3]))
    elif argv[0] == 'render':
        bpy.ops.wm.open_mainfile(filepath=os.path.abspath(argv[1]))
        spec = json.load(open(argv[2])); sc = bpy.context.scene
        sc.render.engine = 'BLENDER_WORKBENCH'; sc.display.shading.light = 'STUDIO'; sc.display.shading.color_type = 'MATERIAL'
        sc.display.shading.show_xray = spec.get('xray', False); sc.display.shading.xray_alpha = .6
        sc.render.resolution_x = sc.render.resolution_y = spec.get('size', 600)
        if spec.get('hide_gun') and 'gun' in bpy.data.objects:
            bpy.data.objects['gun'].hide_render = True
        rig = bpy.data.objects['hand']
        if spec.get('at'):
            at = spec['at']
        else:
            p_w = rig.matrix_world @ rig.pose.bones['Wrist_lft'].head
            p_k = rig.matrix_world @ rig.pose.bones['Finger2_Top_lft'].head
            at = G((p_w + p_k) / 2)
        cam = bpy.data.cameras.new('view'); cam.type = 'ORTHO'; cam.ortho_scale = spec.get('span', .2); cam.clip_start = .001
        co = bpy.data.objects.new('view', cam); sc.collection.objects.link(co)
        for name, (yaw, pitch) in spec['views']:
            y, p_ = math.radians(yaw), math.radians(pitch)
            d = [-math.sin(y)*math.cos(p_), math.sin(p_), math.cos(y)*math.cos(p_)]   # from the target to the camera, gun frame
            co.location = B([at[i] + d[i]*.6 for i in range(3)])
            co.rotation_euler = (B(d)).to_track_quat('Z', 'Y').to_euler()
            sc.camera = co; sc.render.filepath = os.path.join(argv[3], name + '.png'); bpy.ops.render.render(write_still=True)
        if spec.get('eye') and 'eye' in bpy.data.objects:
            sc.display.shading.show_xray = False
            sc.camera = bpy.data.objects['eye']; sc.render.filepath = os.path.join(argv[3], 'eye.png'); bpy.ops.render.render(write_still=True)

# ---------------------------------------------------------------- plain Python
def run_blender(*args):
    r = subprocess.run([BLENDER, '-b', '--factory-startup', '--python', os.path.abspath(__file__), '--', *args],
                       capture_output=True, text=True)
    if r.returncode or 'Traceback' in r.stderr + r.stdout:
        sys.exit(r.stdout[-3000:] + r.stderr[-3000:])

def read_recording(path):
    d = open(path, 'rb').read(); assert d[:8] == b'BVRREC01', 'no recording'
    at = 8; first = None; names = []; rigs = []
    while at + 8 <= len(d):
        tag = d[at:at+4]; n = struct.unpack_from('<I', d, at+4)[0]
        if at + 8 + n > len(d): break
        b = d[at+8:at+8+n]; at += 8 + n
        if tag == b'TRAK':
            t = struct.unpack_from('<d', b)[0]; first = t if first is None else first
        elif tag == b'NAME':
            k = struct.unpack_from('<H', b)[0]; p = 2; names = []
            for _ in range(k): l = b[p]; names.append(b[p+1:p+1+l].decode()); p += 1 + l
        elif tag == b'RIG ':
            t = struct.unpack_from('<d', b)[0]; l = b[8]; weapon = b[9:9+l].decode(); p = 9 + l
            k = struct.unpack_from('<H', b, p)[0]; p += 2
            bones = [struct.unpack_from('<16f', b, p + 64*i) for i in range(k)]; p += 64*k
            rigs.append((t, weapon, list(names), bones, struct.unpack_from('<16f', b, p)))
    return (first or 0), rigs

def _models_dir(models):
    path = models or os.environ.get('BLACK_MODELS', '')
    if not path: sys.exit('pass --models DIR or set BLACK_MODELS to the extracted disc folder')
    return path

def read_model(path):
    sys.path.insert(0, HERE); import model
    d = open(path, 'rb').read(); u = lambda p: struct.unpack_from('<I', d, p)[0]
    M, c, p = model._skeleton(d)
    names = [d[M+u(p+4*i):M+u(p+4*i)+24].split(b'\0')[0].decode() for i in range(c)]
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
    return names, binds, verts, tris, [model.origin(b) for b in binds]

def read_suppressor(path):
    """Static suppressor mesh at 0x20680 in item gun-frame (-x, y, -z)."""
    d = open(path, 'rb').read(); u = lambda a: struct.unpack_from('<I', d, a)[0]
    u16 = lambda a: struct.unpack_from('<H', d, a)[0]
    M = 0x20680
    rec = M + u(M + 0x1c); w = struct.unpack_from('<7I', d, rec)
    dr = rec + w[3]; stride = w[5]; vbase = rec + w[1]
    assert stride == 24, f'unexpected suppressor vertex stride {stride} in {path}'
    prim = u(dr + 0x20); icnt = u16(dr + 0x24); ix = struct.unpack_from(f'<{icnt}H', d, dr + u(dr + 0x28))
    nv = max(ix) + 1; verts = []; norms = []
    for i in range(nv):
        x, y, z, q, _, _ = struct.unpack_from('<3fIff', d, vbase + i * stride)
        verts.append((-x, y, -z))
        nx = ((q & 0x7ff) ^ 0x400) - 0x400
        ny = (((q >> 11) & 0x7ff) ^ 0x400) - 0x400
        nz = (((q >> 22) & 0x3ff) ^ 0x200) - 0x200
        norms.append(unit((-nx / 1023, ny / 1023, -nz / 511)))
    if prim == 6:
        tri = [(ix[i], ix[i+1], ix[i+2]) if i % 2 == 0 else (ix[i], ix[i+2], ix[i+1]) for i in range(icnt - 2)]
    else:
        tri = [tuple(ix[i:i+3]) for i in range(0, icnt - 2, 3)]
    tris = [list(t) for t in tri if len(set(t)) == 3]
    rad = max(math.hypot(v[0], v[1]) for v in verts)
    return verts, norms, tris, rad

def mul(m, n): return [sum(m[r*4+k]*n[k*4+c] for k in range(4)) for r in range(4) for c in range(4)]
def point(v, m): return [v[0]*m[0]+v[1]*m[4]+v[2]*m[8]+m[12], v[0]*m[1]+v[1]*m[5]+v[2]*m[9]+m[13], v[0]*m[2]+v[1]*m[6]+v[2]*m[10]+m[14]]

def _build_bones(names, drawn, skin, gp, gv, shift):
    out_bones = {}; parents = {}
    def gbone(name):
        m = drawn[name]; return sub(gp(m[12:15]), shift), [unit(gv(m[4*k:4*k+3])) for k in range(3)]
    for name in [n for n in names if (n.endswith('_lft') or n == 'Joint_wrist_twist') and n in drawn and skin[names.index(n)]]:
        h, axes = gbone(name); out_bones[name] = {'head': h, 'axes': axes, 'dir': scale(axes[0], -1), 'length': .03}
    for chain in [FINGERS[k:k+3] for k in range(0, 12, 3)] + [THUMB]:
        for j, n in enumerate(chain):
            if n not in out_bones: continue
            b = out_bones[n]
            if j < 2 and chain[j+1] in out_bones:
                b['length'] = math.dist(b['head'], out_bones[chain[j+1]]['head'])
            else:
                b['length'] = .8 * math.dist(out_bones[chain[j-1]]['head'], b['head'])
            parents[n] = 'Wrist_lft' if j == 0 else chain[j-1]
    w = out_bones['Wrist_lft']; knuckle = out_bones['Finger2_Top_lft']['head']
    w['length'] = math.dist(w['head'], knuckle); w['dir'] = unit(sub(knuckle, w['head']))
    for a_, b_ in (('Shoulder_lft', 'Elbow_lft'), ('Elbow_lft', 'Wrist_lft')):
        if a_ in out_bones and b_ in out_bones:
            out_bones[a_]['dir'] = unit(sub(out_bones[b_]['head'], out_bones[a_]['head']))
            out_bones[a_]['length'] = math.dist(out_bones[a_]['head'], out_bones[b_]['head'])
    return out_bones, parents

def _load_frame(rec, seconds, models):
    first, rigs = read_recording(rec)
    t, weapon, rig_names, bones, head = min(rigs, key=lambda r: abs(r[0] - first - seconds))
    models = _models_dir(models)
    paths = sorted(glob.glob(os.path.join(models, 'levels', '*', 'fpguns', weapon.lower() + '.db')))
    if not paths: sys.exit(f'no {weapon.lower()}.db under {models}')
    names, binds, verts, tris, origins = read_model(paths[0])
    drawn = dict(zip(rig_names, bones))
    root = next(n for n in names if n.endswith('_Root'))
    R = drawn[root]; rows = [unit(R[0:3]), unit(R[4:7]), unit(R[8:11])]; o = R[12:15]
    gv = lambda v: (lambda l: [-l[0], l[1], -l[2]])([dot(v, rows[k]) for k in range(3)])   # model -> gun frame
    gp = lambda p: gv(sub(p, o))
    skin = []
    for b, name in enumerate(names):
        m = drawn.get(name)
        skin.append(None if m is None or all(abs(v) < 1e-9 for v in m[:12]) else mul(binds[b], m))
    eye = {'at': gp(head[12:15]), 'forward': unit(gv(head[8:11])), 'up': unit(gv(head[4:7])), 'right': unit(gv([-c for c in head[0:3]]))}
    return first, t, weapon, names, binds, verts, tris, origins, drawn, skin, gp, gv, eye

def export(rec, seconds, out, item=None, models=None, mirror_gun=False):
    first, t, weapon, names, binds, verts, tris, origins, drawn, skin, gp, gv, eye = _load_frame(rec, seconds, models)
    item = item or next(n for n in names if n.endswith('_Slide'))
    shift = sub(gp(drawn[item][12:15]), list(origins[names.index(item)]))   # how far the item is from rest
    if mirror_gun and not item.endswith('_lft'): shift[0] = -shift[0]
    moved = lambda name: name.endswith('_lft') or name == 'Joint_wrist_twist' or name == item
    parts = {'gun': {'verts': [], 'tris': []}, 'right': {'verts': [], 'tris': []}, 'left': {'verts': [], 'tris': [], 'groups': {}}}
    where = {}
    for i, (v, bs, ws) in enumerate(verts):
        acc = [0, 0, 0]; tot = 0
        for bi, wi in zip(bs, ws):
            if wi <= 0 or skin[bi] is None: continue
            q = point(v, skin[bi]); acc = [acc[k] + q[k]*wi for k in range(3)]; tot += wi
        if tot <= 0: continue
        name = names[bs[max(range(3), key=lambda j: ws[j])]]
        part = 'left' if name.endswith('_lft') or name == 'Joint_wrist_twist' else 'right' if name.endswith('_rt') else 'gun'
        p = gp([c/tot for c in acc])
        if part == 'gun' and mirror_gun: p[0] = -p[0]
        if moved(name): p = sub(p, shift)
        where[i] = (part, len(parts[part]['verts'])); parts[part]['verts'].append(p)
        if part == 'left':
            for bi, wi in zip(bs, ws):
                if wi > 0: parts['left']['groups'].setdefault(names[bi], []).append((where[i][1], wi/tot))
    for tri in tris:
        if not all(i in where for i in tri): continue
        part = where[tri[0]][0]
        if all(where[i][0] == part for i in tri):
            idx = [where[i][1] for i in tri]
            if part == 'gun' and mirror_gun: idx = [idx[0], idx[2], idx[1]]
            parts[part]['tris'].append(idx)
    out_bones, parents = _build_bones(names, drawn, skin, gp, gv, shift)
    forearm_dir = unit(sub(out_bones['Wrist_lft']['head'], out_bones['Elbow_lft']['head'])) if 'Elbow_lft' in out_bones else None
    data = dict(parts, bones=out_bones, parents=parents, eye=eye, weapon=weapon, time=t-first, item=item, shift=shift,
                recording=os.path.basename(rec), mode='rack', forearm_dir=forearm_dir)
    tmp = tempfile.NamedTemporaryFile('w', suffix='.json', delete=False); json.dump(data, tmp); tmp.close()
    run_blender('build', tmp.name, out); os.remove(tmp.name)
    print(f'{out}: {weapon} at {t-first:.2f} s, {item} moved back {math.sqrt(dot(shift, shift))*100:.1f} cm to rest')

def export_held(rec, seconds, out, item=None, models=None, mirror_z=None, raw_item=False):
    first, t, weapon, names, binds, verts, tris, origins, drawn, skin, gp, gv, eye = _load_frame(rec, seconds, models)
    if not item:
        for kw in ('Shell', 'Rocket', 'Magazine', 'Clip'):
            item = next((n for n in names if n in drawn and skin[names.index(n)] and not n.endswith('_Pin') and kw in n), None)
            if item: break
    if not item or item not in drawn: sys.exit(f'no held item bone found for {weapon}')
    m_it = drawn[item]
    p_it = gp(m_it[12:15])
    it_gv = [unit(gv(m_it[4*k:4*k+3])) for k in range(3)]
    R_it = [scale(it_gv[0], -1), it_gv[1], scale(it_gv[2], -1)]   # item's +X, +Y, +Z in gun frame
    to_item_local = lambda pg: [dot(sub(pg, p_it), R_it[k]) for k in range(3)]
    is_item = lambda n: n == item or ('Bullet' in n and not raw_item)
    parts = {'gun': {'verts': [], 'tris': []}, 'right': {'verts': [], 'tris': []},
             'left': {'verts': [], 'tris': [], 'groups': {}}, 'item_mesh': {'verts': [], 'tris': []}}
    where = {}
    for i, (v, bs, ws) in enumerate(verts):
        acc = [0, 0, 0]; tot = 0
        for bi, wi in zip(bs, ws):
            if wi <= 0 or skin[bi] is None: continue
            q = point(v, skin[bi]); acc = [acc[k] + q[k]*wi for k in range(3)]; tot += wi
        if tot <= 0: continue
        name = names[bs[max(range(3), key=lambda j: ws[j])]]
        part = 'left' if name.endswith('_lft') or name == 'Joint_wrist_twist' else 'right' if name.endswith('_rt') else 'item_mesh' if is_item(name) else 'gun'
        p = gp([c/tot for c in acc])
        if part == 'item_mesh': p = to_item_local(p)
        where[i] = (part, len(parts[part]['verts'])); parts[part]['verts'].append(p)
        if part == 'left':
            for bi, wi in zip(bs, ws):
                if wi > 0: parts['left']['groups'].setdefault(names[bi], []).append((where[i][1], wi/tot))
    for tri in tris:
        if not all(i in where for i in tri): continue
        part = where[tri[0]][0]
        if all(where[i][0] == part for i in tri): parts[part]['tris'].append([where[i][1] for i in tri])
    if mirror_z is not None:
        nv = len(parts['item_mesh']['verts'])
        parts['item_mesh']['verts'] += [[v[0], v[1], 2*mirror_z - v[2]] for v in parts['item_mesh']['verts'][:nv]]
        parts['item_mesh']['tris'] += [[t[0]+nv, t[2]+nv, t[1]+nv] for t in list(parts['item_mesh']['tris'])]
    out_bones, parents = _build_bones(names, drawn, skin, gp, gv, [0, 0, 0])
    forearm_dir = unit(sub(out_bones['Wrist_lft']['head'], out_bones['Elbow_lft']['head'])) if 'Elbow_lft' in out_bones else None
    data = dict(parts, bones=out_bones, parents=parents, eye=eye, weapon=weapon, time=t-first, item=item,
                item_pose={'origin': p_it, 'axes': R_it}, shift=[0, 0, 0],
                recording=os.path.basename(rec), mode='held', forearm_dir=forearm_dir)
    tmp = tempfile.NamedTemporaryFile('w', suffix='.json', delete=False); json.dump(data, tmp); tmp.close()
    run_blender('build', tmp.name, out); os.remove(tmp.name)
    print(f'{out}: {weapon} held {item} at {t-first:.2f} s')

def export_suppressor(rec, seconds, out, weapon_override=None, along=.075, thumb_forward=True, radius=None, models=None):
    first, t, weapon, names, binds, verts, tris, origins, drawn, skin, gp, gv, eye = _load_frame(rec, seconds, models)
    models_dir = _models_dir(models)
    w_sup = (weapon_override or weapon).lower()
    spaths = sorted(glob.glob(os.path.join(models_dir, 'levels', '*', 'fpguns', w_sup + '.db')))
    if not spaths: sys.exit(f'no {w_sup}.db under {models_dir}')
    s_verts, _, s_tris, s_rad = read_suppressor(spaths[0])
    r = radius if radius is not None else s_rad
    parts = {'gun': {'verts': [], 'tris': []}, 'right': {'verts': [], 'tris': []},
             'left': {'verts': [], 'tris': [], 'groups': {}}, 'item_mesh': {'verts': s_verts, 'tris': s_tris}}
    where = {}
    for i, (v, bs, ws) in enumerate(verts):
        acc = [0, 0, 0]; tot = 0
        for bi, wi in zip(bs, ws):
            if wi <= 0 or skin[bi] is None: continue
            q = point(v, skin[bi]); acc = [acc[k] + q[k]*wi for k in range(3)]; tot += wi
        if tot <= 0: continue
        name = names[bs[max(range(3), key=lambda j: ws[j])]]
        part = 'left' if name.endswith('_lft') or name == 'Joint_wrist_twist' else 'right' if name.endswith('_rt') else 'gun'
        p = gp([c/tot for c in acc])
        where[i] = (part, len(parts[part]['verts'])); parts[part]['verts'].append(p)
        if part == 'left':
            for bi, wi in zip(bs, ws):
                if wi > 0: parts['left']['groups'].setdefault(names[bi], []).append((where[i][1], wi/tot))
    for tri in tris:
        if not all(i in where for i in tri): continue
        part = where[tri[0]][0]
        if all(where[i][0] == part for i in tri): parts[part]['tris'].append([where[i][1] for i in tri])
    out_bones, parents = _build_bones(names, drawn, skin, gp, gv, [0, 0, 0])
    W = out_bones['Wrist_lft']; wx, wy, wz = [unit(a) for a in W['axes']]
    R_ctrl = [wz, scale(wy, -1), wx]
    from_ctrl = lambda k: [k[0]*R_ctrl[0][i] + k[1]*R_ctrl[1][i] + k[2]*R_ctrl[2][i] for i in range(3)]
    h = .70710678
    turn = [h, 0, 0, h] if thumb_forward else [-h, 0, 0, h]
    Xc, Yc, Zc = rot_cols(turn)
    middle = [.0177 + (r if r > 0 else .015), .0022, -.0726]
    pos_in_ctrl = add(middle, scale(Zc, along))
    item_pose = {'origin': add(W['head'], from_ctrl(pos_in_ctrl)),
                 'axes': [from_ctrl(Xc), from_ctrl(Yc), from_ctrl(Zc)]}
    forearm_dir = unit(sub(out_bones['Wrist_lft']['head'], out_bones['Elbow_lft']['head'])) if 'Elbow_lft' in out_bones else None
    data = dict(parts, bones=out_bones, parents=parents, eye=eye, weapon=w_sup.upper(), time=t-first, item='Suppressor',
                item_pose=item_pose, shift=[0, 0, 0], recording=os.path.basename(rec), mode='held', forearm_dir=forearm_dir)
    tmp = tempfile.NamedTemporaryFile('w', suffix='.json', delete=False); json.dump(data, tmp); tmp.close()
    run_blender('build', tmp.name, out); os.remove(tmp.name)
    print(f'{out}: {weapon} (suppressor {w_sup.upper()}, r={r*100:.2f}cm, along={along*100:.1f}cm, thumb_fwd={thumb_forward}) at {t-first:.2f} s')

def suppressor_part(weapon_or_db, out_path, models=None):
    if os.path.exists(weapon_or_db):
        path = weapon_or_db
    else:
        models_dir = _models_dir(models)
        paths = sorted(glob.glob(os.path.join(models_dir, 'levels', '*', 'fpguns', weapon_or_db.lower() + '.db')))
        if not paths: sys.exit(f'no {weapon_or_db.lower()}.db under {models_dir}')
        path = paths[0]
    verts, norms, tris, rad = read_suppressor(path)
    with open(out_path, 'w') as fh:
        fh.write(f'# {os.path.basename(path)} Suppressor (r={rad*100:.2f} cm) origin +0.0000 +0.0000 +0.0000\n')
        for a, b, c in tris:
            fh.write('t ' + ' '.join(f'{verts[k][i]:.6f}' for k in (a, b, c) for i in range(3)) + ' ' +
                     ' '.join(f'{norms[k][i]:.4f}' for k in (a, b, c) for i in range(3)) + '\n')
    print(f'{out_path}: {len(tris)} tris, r={rad*100:.2f} cm')

def quat(cols):
    X, Y, Z = cols; m = [[X[0], Y[0], Z[0]], [X[1], Y[1], Z[1]], [X[2], Y[2], Z[2]]]; tr = m[0][0]+m[1][1]+m[2][2]
    if tr > 0:
        s = math.sqrt(tr+1)*2; q = [(m[2][1]-m[1][2])/s, (m[0][2]-m[2][0])/s, (m[1][0]-m[0][1])/s, s/4]
    else:
        i = max(range(3), key=lambda k: m[k][k]); j = (i+1) % 3; k = (i+2) % 3
        s = math.sqrt(1+m[i][i]-m[j][j]-m[k][k])*2; q = [0, 0, 0, 0]
        q[i] = s/4; q[j] = (m[j][i]+m[i][j])/s; q[k] = (m[k][i]+m[i][k])/s; q[3] = (m[k][j]-m[j][k])/s
    return q if q[3] >= 0 else [-c for c in q]

def rot_cols(q):
    x, y, z, w = q
    return ([1-2*(y*y+z*z), 2*(x*y+z*w), 2*(x*z-y*w)],
            [2*(x*y-z*w), 1-2*(x*x+z*z), 2*(y*z+x*w)],
            [2*(x*z+y*w), 2*(y*z-x*w), 1-2*(x*x+y*y)])

def read_fingers(b, wx, wy, wz):
    local = lambda v: [dot(v, wx), dot(v, wy), dot(v, wz)]
    curl = []; warn = []
    for f in range(4):
        row = []
        for j in range(3):
            n = FINGERS[f*3+j]; d = local(scale(b[n]['axes'][0], -1))
            if abs(d[1]) > .05: warn.append(f'{n} is turned {math.degrees(math.asin(max(-1, min(1, d[1])))):.0f} degrees out of the bend plane; the game drops that')
            a = math.atan2(d[2], -d[0]); before = row[-1] if row else 0
            while a < before - math.pi: a += 2*math.pi
            row.append(a)
        curl.append(row)
    thumb = [unit(local(scale(b[n]['axes'][0], -1))) for n in THUMB]
    return curl, thumb, warn

def grasp(posed):
    """The rack entry's values from the posed bones (gun frame)."""
    b = posed['bones']; W = b['Wrist_lft']; wx, wy, wz = [unit(a) for a in W['axes']]
    curl, thumb, warn = read_fingers(b, wx, wy, wz)
    rotation = quat([wz, scale(wy, -1), wx])
    palm = scale(add(W['head'], b['Finger2_Top_lft']['head']), .5)
    return rotation, palm, curl, thumb, warn

def _fmt(v): return f'{v:.4f}f'.replace('0.', '.', 1) if v >= 0 else f'{v:.4f}f'.replace('-0.', '-.', 1)

def import_(path):
    tmp = tempfile.NamedTemporaryFile(suffix='.json', delete=False); tmp.close()
    run_blender('read', path, tmp.name); posed = json.load(open(tmp.name)); os.remove(tmp.name)
    rotation, palm, curl, thumb, warn = grasp(posed)
    b = posed['bones']
    wrist_bend = None
    if 'elbow_head' in posed:
        fore = unit(sub(b['Wrist_lft']['head'], posed['elbow_head']))
        hand_ax = unit(sub(b['Finger2_Top_lft']['head'], b['Wrist_lft']['head']))
        wrist_bend = math.degrees(math.acos(max(-1, min(1, dot(fore, hand_ax)))))
    print(f"# {posed['game']['weapon']}, posed from {posed['game']['recording']} at {posed['game']['time']:.2f} s" +
          (f", wrist bend {wrist_bend:.1f} deg" if wrist_bend is not None else ""))
    print('{' + ','.join(_fmt(v) for v in rotation) + '},{' + ','.join(_fmt(v) for v in palm) + '},{' +
          ','.join('{' + ','.join(_fmt(v) for v in row) + '}' for row in curl) + '},')
    print(' {' + ','.join('{' + ','.join(_fmt(v) for v in d) + '}' for d in thumb) + '},' + _fmt(palm[2] - .035) + '},')
    for w in warn: print('warning:', w)

def import_held(path):
    tmp = tempfile.NamedTemporaryFile(suffix='.json', delete=False); tmp.close()
    run_blender('read', path, tmp.name); posed = json.load(open(tmp.name)); os.remove(tmp.name)
    b = posed['bones']; W = b['Wrist_lft']; wx, wy, wz = [unit(a) for a in W['axes']]
    R_ctrl = [wz, scale(wy, -1), wx]
    curl, thumb, warn = read_fingers(b, wx, wy, wz)
    ip = posed['item_pose']
    R_it = [unit(a) for a in ip['axes']]
    dp = sub(ip['origin'], W['head'])
    pos_in_ctrl = [dot(dp, R_ctrl[k]) for k in range(3)]
    cols = [[dot(R_it[j], R_ctrl[i]) for i in range(3)] for j in range(3)]
    rot = quat(cols)
    print(f"# {posed['game']['weapon']} held {posed['game']['item']}, from {posed['game']['recording']} at {posed['game']['time']:.2f} s")
    print('item_from_hand {{' + ','.join(_fmt(v) for v in rot) + '},{' + ','.join(_fmt(v) for v in pos_in_ctrl) + '},true};')
    print('curl {' + ','.join('{' + ','.join(_fmt(v) for v in row) + '}' for row in curl) + '};')
    print('thumb {' + ','.join('{' + ','.join(_fmt(v) for v in d) + '}' for d in thumb) + '};')
    print('grip_fit: held=' + ','.join(f'{v:.4f}' for v in (*rot, *pos_in_ctrl)) +
          ' curl=' + ','.join(f'{v:.4f}' for row in curl for v in row) +
          ' thumbs=' + ','.join(f'{v:.4f}' for d in thumb for v in d))
    for w in warn: print('warning:', w)

def _pose_digits(cur, head, nw, cw, curl, thumb):
    to_w = lambda p, axes: [dot(p, a) for a in axes]
    from_w = lambda k: [k[0]*nw[0][i] + k[1]*nw[1][i] + k[2]*nw[2][i] for i in range(3)]
    def turn_to(d0, d1):
        c = dot(d0, d1); ax = cross(d0, d1); s_ = math.sqrt(dot(ax, ax))
        if s_ < 1e-9: return lambda u: u if c > 0 else scale(u, -1)
        ax = scale(ax, 1/s_); a = math.atan2(s_, c)
        return lambda u: add(add(scale(u, math.cos(a)), scale(cross(ax, u), math.sin(a))), scale(ax, dot(ax, u)*(1-math.cos(a))))
    target = {}
    chains = [(FINGERS[f*3:f*3+3], [[-math.cos(t), 0, math.sin(t)] for t in curl[f]]) for f in range(4)] + [(THUMB, [unit(d) for d in thumb])]
    for names, dirs in chains:
        at = add(head, from_w(to_w(sub(cur[names[0]]['head'], cur['Wrist_lft']['head']), cw)))
        for j, n in enumerate(names):
            axes_w = [to_w(a, cw) for a in cur[n]['axes']]
            d0 = unit(scale(axes_w[0], -1)); f = turn_to(d0, unit(dirs[j]))
            target[n] = {'head': at, 'axes': [from_w(f(a)) for a in axes_w]}
            if j < 2: at = add(at, scale(from_w(unit(dirs[j])), math.dist(cur[n]['head'], cur[names[j+1]]['head'])))
    return target

def pose(path, values, out):
    """Pose the hand from a rack entry's values (JSON: rotation, palm, curl, thumb) as the game draws them."""
    v = json.load(open(values)) if isinstance(values, str) else values
    tmp = tempfile.NamedTemporaryFile(suffix='.json', delete=False); tmp.close()
    run_blender('read', path, tmp.name); cur = json.load(open(tmp.name))['bones']
    W = cur['Wrist_lft']; cw = [unit(a) for a in W['axes']]
    to_w = lambda p, axes: [dot(p, a) for a in axes]
    Xc, Yc, Zc = rot_cols(v['rotation'])   # the hand's axes in the gun frame: +X into the palm, +Y the thumb, +Z back up the fingers
    nw = [Zc, scale(Yc, -1), Xc]
    from_w = lambda k: [k[0]*nw[0][i] + k[1]*nw[1][i] + k[2]*nw[2][i] for i in range(3)]
    knuckle = to_w(sub(cur['Finger2_Top_lft']['head'], W['head']), cw)
    head = sub(v['palm'], scale(from_w(knuckle), .5))
    target = {'Wrist_lft': {'head': head, 'axes': nw}}
    target.update(_pose_digits(cur, head, nw, cw, v['curl'], v['thumb']))
    with open(tmp.name, 'w') as fh: json.dump({'bones': target}, fh)
    run_blender('set', path, tmp.name, out); os.remove(tmp.name)

def pose_held(path, values, out):
    """Pose the held item and fingers from item_from_hand (rotation, position) and curl/thumb, keeping Wrist_lft."""
    v = json.load(open(values)) if isinstance(values, str) else values
    tmp = tempfile.NamedTemporaryFile(suffix='.json', delete=False); tmp.close()
    run_blender('read', path, tmp.name); cur = json.load(open(tmp.name))['bones']
    W = cur['Wrist_lft']; cw = [unit(a) for a in W['axes']]
    R_ctrl = [cw[2], scale(cw[1], -1), cw[0]]
    from_ctrl = lambda k: [k[0]*R_ctrl[0][i] + k[1]*R_ctrl[1][i] + k[2]*R_ctrl[2][i] for i in range(3)]
    Xc, Yc, Zc = rot_cols(v['rotation'])
    item_pose = {'origin': add(W['head'], from_ctrl(v['position'])),
                 'axes': [from_ctrl(Xc), from_ctrl(Yc), from_ctrl(Zc)]}
    target = {'Wrist_lft': W}
    target.update(_pose_digits(cur, W['head'], cw, cw, v['curl'], v['thumb']))
    with open(tmp.name, 'w') as fh: json.dump({'bones': target, 'item_pose': item_pose}, fh)
    run_blender('set', path, tmp.name, out); os.remove(tmp.name)

def render(path, out, views, span=.2, xray=False, eye=True, hide_gun=False):
    """A sheet of orthographic views round the hand (name, yaw from behind towards the left, pitch up), and the eye's."""
    d = tempfile.mkdtemp(); spec = os.path.join(d, 'spec.json')
    json.dump({'views': views, 'span': span, 'xray': xray, 'eye': eye, 'hide_gun': hide_gun, 'size': 520}, open(spec, 'w'))
    run_blender('render', path, spec, d)
    import base64
    names = [v[0] for v in views] + (['eye'] if eye else [])
    cells = []
    for i, n in enumerate(names):
        b = base64.b64encode(open(os.path.join(d, n + '.png'), 'rb').read()).decode()
        x = (i % 3) * 530; y = (i // 3) * 560
        cells.append(f'<text x="{x+8}" y="{y+20}" font-family="Helvetica" font-size="16">{n}</text>'
                     f'<image x="{x}" y="{y+28}" width="520" height="520" href="data:image/png;base64,{b}"/>')
    rows = (len(names) + 2) // 3
    svg = os.path.join(d, 'sheet.svg')
    open(svg, 'w').write(f'<svg xmlns="http://www.w3.org/2000/svg" width="1590" height="{rows*560}"><rect width="100%" height="100%" fill="white"/>' + ''.join(cells) + '</svg>')
    subprocess.run(['rsvg-convert', svg, '-o', out], check=True)

VIEWS = [('behind', (0, 15)), ('left', (90, 10)), ('above', (0, 89)), ('behind left', (45, 30)), ('front left', (135, 25))]

if __name__ == '__main__':
    if '--' in sys.argv:
        blender_main(sys.argv[sys.argv.index('--')+1:])
    else:
        args = sys.argv[1:]
        flags = {'mirror-gun', 'raw-item', 'hide-gun', 'xray'}
        opt = {}; pos = []; i = 0
        while i < len(args):
            a = args[i]
            if a.startswith('--'):
                k = a[2:]
                if k in flags and (i + 1 >= len(args) or args[i+1].startswith('--') or args[i+1] not in ('0', '1')):
                    opt[k] = '1'; i += 1
                else:
                    opt[k] = args[i+1]; i += 2
            else:
                pos.append(a); i += 1
        if pos[:1] == ['export'] and len(pos) == 4:
            export(pos[1], float(pos[2]), pos[3], opt.get('item'), opt.get('models'), 'mirror-gun' in opt and opt['mirror-gun'] != '0')
        elif pos[:1] == ['import'] and len(pos) == 2: import_(pos[1])
        elif pos[:1] == ['pose'] and len(pos) == 4: pose(pos[1], pos[2], pos[3])
        elif pos[:1] == ['export-held'] and len(pos) == 4:
            mz = float(opt['mirror-z']) if 'mirror-z' in opt else None
            export_held(pos[1], float(pos[2]), pos[3], opt.get('item'), opt.get('models'), mz, 'raw-item' in opt and opt['raw-item'] != '0')
        elif pos[:1] == ['import-held'] and len(pos) == 2: import_held(pos[1])
        elif pos[:1] == ['pose-held'] and len(pos) == 4: pose_held(pos[1], pos[2], pos[3])
        elif pos[:1] == ['export-suppressor'] and len(pos) == 4:
            tf = opt.get('thumb-forward', '1') != '0'
            rad = float(opt['radius']) if 'radius' in opt else None
            export_suppressor(pos[1], float(pos[2]), pos[3], opt.get('weapon'), float(opt.get('along', .075)), tf, rad, opt.get('models'))
        elif pos[:1] == ['suppressor-part'] and len(pos) == 3:
            suppressor_part(pos[1], pos[2], opt.get('models'))
        elif pos[:1] == ['render'] and len(pos) == 3:
            render(pos[1], pos[2], VIEWS, float(opt.get('span', .2)), 'xray' in opt and opt['xray'] != '0', hide_gun=('hide-gun' in opt and opt['hide-gun'] != '0'))
        else: sys.exit(__doc__)
