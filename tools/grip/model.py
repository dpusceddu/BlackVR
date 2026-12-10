"""Read a Black first-person gun model (fpguns/*.db, extracted from the player's own disc) for fitting hands to it.

    model.py MODEL.db bones             each bone with the number of triangles it carries
    model.py MODEL.db part BONE [...]   the bones' triangles, one per line: "t" and three corners, each a position and
                                        its vertex normal, in the gun frame relative to the first bone's origin
    model.py MODEL.db hand              the left hand's 15 finger joints (index, middle, ring, little, thumb; each
                                        Top, Mid, Tip) as JSON, in the wrist's frame

The gun frame is the one the game's profiles use: +X right, +Y up, -Z forward along the bore, the model's origin at
its *_Root bone. The wrist's frame is the drawn left wrist's: the fingers along -X, the thumb towards -Y, the palm
facing +Z. Plain Python, no packages."""
import json,math,struct,sys

def _skeleton(d):
    u=lambda a:struct.unpack_from('<I',d,a)[0]
    W=d.find(b'World\x00\x00')
    for c in range(8,160):
        p=W-4*c;M=W-u(p)
        if 0<=M<len(d)-0x70 and u(M+0x5c)==c and M+u(M+0x60)==p: return M,c,p
    raise ValueError('no skeleton')

def load(path):
    """Bone names, inverse binds (16 floats each, row vectors) and the triangles: (corners, normals, bone index)."""
    d=open(path,'rb').read();u=lambda a:struct.unpack_from('<I',d,a)[0]
    M,c,p=_skeleton(d)
    names=[d[M+u(p+4*i):M+u(p+4*i)+24].split(b'\0')[0].decode() for i in range(c)]
    binds=[struct.unpack_from('<16f',d,M+u(M+0x54)+64*i) for i in range(c)]
    P=M+u(M+0x1c);tris=[]
    for k in range(u(M+0x24)):
        # Each part's vertex and draw records are relative to its own 28-byte record, the index list to its draw:
        # triangle strips (6) or lists (5).
        rec=P+28*k;w=struct.unpack_from('<7I',d,rec);dr=rec+w[3];stride=w[5]
        prim=u(dr+0x20);count=struct.unpack_from('<H',d,dr+0x24)[0];ix=struct.unpack_from(f'<{count}H',d,dr+u(dr+0x28))
        V=[];N=[];B=[]
        for i in range(max(ix)+1):
            a=rec+w[1]+stride*i
            x,y,z,*wt,r0,r1,r2=struct.unpack_from('<3f4B3H',d,a)
            # The model is turned half a turn about +Y from the gun frame.
            V.append((-x,y,-z));B.append((r0//3,r1//3,r2//3)[max(range(3),key=lambda j:wt[j])])
            q=u(a+24);nx=((q&0x7ff)^0x400)-0x400;ny=(((q>>11)&0x7ff)^0x400)-0x400;nz=(((q>>22)&0x3ff)^0x200)-0x200
            n=(-nx/1023,ny/1023,-nz/511);l=math.sqrt(sum(v*v for v in n)) or 1;N.append(tuple(v/l for v in n))
        ts=[ix[i:i+3] for i in range(0,count-2,3)] if prim==5 else [ix[i:i+3] for i in range(count-2)]
        for t in ts:
            if len(set(t))<3: continue
            tris.append(([V[i] for i in t],[N[i] for i in t],B[t[0]]))
    return names,binds,tris

def origin(bind):
    """A bone's origin in the gun frame, from its inverse bind (model = -t R^T, then turned to the gun frame)."""
    m=bind;t=(m[12],m[13],m[14]);R=[[m[0],m[1],m[2]],[m[4],m[5],m[6]],[m[8],m[9],m[10]]]
    v=[-sum(t[j]*R[i][j] for j in range(3)) for i in range(3)]
    return (-v[0],v[1],-v[2])

def hand(names,binds):
    """The left finger joints in the wrist's frame: each bone's origin through the wrist's inverse bind."""
    m=binds[names.index('Wrist_lft')]
    def local(g):
        p=(-g[0],g[1],-g[2])
        return [sum(p[j]*m[j*4+i] for j in range(3))+m[12+i] for i in range(3)]
    order=[f'{d}_{j}_lft' for d in ('Finger1','Finger2','Finger3','Finger4','Thumb') for j in ('Top','Mid','Tip')]
    return {k:local(origin(binds[names.index(k)])) for k in order if k in names}

if __name__=='__main__':
    path,mode=sys.argv[1],sys.argv[2]
    names,binds,tris=load(path)
    if mode=='bones':
        counts=[0]*len(names)
        for t in tris: counts[t[2]]+=1
        for i,n in enumerate(names): print(f'{counts[i]:6d} {n}  origin {" ".join(f"{v:+.4f}" for v in origin(binds[i]))}')
    elif mode=='part':
        wanted=[names.index(b) for b in sys.argv[3:]];o=origin(binds[wanted[0]])
        print(f'# {path.rsplit("/",1)[-1]} {" ".join(sys.argv[3:])}, relative to {sys.argv[3]}\'s origin {o[0]:+.4f} {o[1]:+.4f} {o[2]:+.4f}')
        for corners,normals,bone in tris:
            if bone not in wanted: continue
            print('t',' '.join(f'{c[i]-o[i]:.6f}' for c in corners for i in range(3)),' '.join(f'{n[i]:.4f}' for n in normals for i in range(3)))
    elif mode=='hand':
        print(json.dumps(hand(names,binds),indent=1))
    else: sys.exit(__doc__)
