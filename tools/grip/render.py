"""Draw a hand fitted by grip_fit (its out= file) on the parts it holds, in three views of the item's frame, as SVG.

    render.py draw.txt out.svg "title"

The item is dark grey, obstacles light grey, both cut to 4 cm round the hand; the fingers are index blue, middle
orange, ring green, little red and thumb purple, each phalanx as wide as its skin; the palm's skin is dotted and the
wrist starred. Plain Python, no packages."""
import sys
src,out,title=sys.argv[1],sys.argv[2],sys.argv[3]
segs=[];palm=[];wrist=None;parts=[]
for line in open(src):
    t=line.split()
    if t[0] in ('part','obstacle'):
        shift=list(map(float,t[2:5]));tris=[]
        for l in open(t[1]):
            if not l.startswith('t '): continue
            v=list(map(float,l.split()[1:10]));tris.append([[v[3*k+i]+shift[i] for i in range(3)] for k in range(3)])
        parts.append((t[0],tris))
    elif t[0]=='s': segs.append((int(t[1]),list(map(float,t[2:5])),list(map(float,t[5:8]))))
    elif t[0]=='p': palm.append(list(map(float,t[1:])))
    elif t[0]=='w': wrist=list(map(float,t[1:]))
hand=[p for _,a,b in segs for p in (a,b)]+palm+[wrist]
lo=[min(p[i] for p in hand)-.04 for i in range(3)];hi=[max(p[i] for p in hand)+.04 for i in range(3)]
near=lambda tri:all(min(c[i] for c in tri)<hi[i] and max(c[i] for c in tri)>lo[i] for i in range(3))
cols=['#1f77b4','#ff7f0e','#2ca02c','#d62728','#9467bd']
# Each view: the two axes drawn (right, up) and the axis towards the eye, with its sign.
views=[(0,1,2,1,'from behind: x right, y up'),(2,1,0,-1,'from the left: z right (back), y up'),(0,2,1,1,'from above: x right, z down (back)')]
W=380;pad=16;o=[]
# Two views a row: the picture stays square.
corner=lambda k:(10+(k%2)*(W+10),40+(k//2)*(W+30))
o.append(f'<svg xmlns="http://www.w3.org/2000/svg" width="{2*W+30}" height="{2*W+90}" font-family="Helvetica" font-size="13">'
         '<rect width="100%" height="100%" fill="white"/>')
o.append(f'<text x="10" y="18">{title}</text>')
for k,(i,j,depth,toward,name) in enumerate(views):
    flip=-1 if (k==2) else 1  # from above, +z runs down the picture
    span=max(hi[i]-lo[i],hi[j]-lo[j]);sc=(W-2*pad)/span;left,top=corner(k);ox=left+W/2;oy=top+W/2
    cx,cy=(lo[i]+hi[i])/2,(lo[j]+hi[j])/2
    X=lambda v:ox+(v[i]-cx)*sc;Y=lambda v:oy-flip*(v[j]-cy)*sc
    o.append(f'<text x="{left+8}" y="{top-6}">{name}</text>')
    o.append(f'<clipPath id="c{k}"><rect x="{left}" y="{top}" width="{W}" height="{W}"/></clipPath><g clip-path="url(#c{k})">')
    # Painter's order: the farthest first; the hand's phalanges among the triangles by their middles.
    items=[]
    for kind,tris in parts:
        fill='#777' if kind=='part' else '#ccc'
        for tri in tris:
            if not near(tri): continue
            d=sum(c[depth] for c in tri)/3*toward
            pts=' '.join(f'{X(c):.1f},{Y(c):.1f}' for c in tri)
            items.append((d,f'<polygon points="{pts}" fill="{fill}" stroke="{fill}" stroke-width=".4" fill-opacity=".85"/>'))
    for s,a,b in segs:
        d=(a[depth]+b[depth])/2*toward;w=(.018 if s<12 else .022)*sc
        items.append((d,f'<line x1="{X(a):.1f}" y1="{Y(a):.1f}" x2="{X(b):.1f}" y2="{Y(b):.1f}" stroke="{cols[s//3]}" '
                        f'stroke-opacity=".75" stroke-width="{w:.1f}" stroke-linecap="round"/>'))
    items.sort(key=lambda t:t[0])
    o+=[t[1] for t in items]
    for p in palm: o.append(f'<circle cx="{X(p):.1f}" cy="{Y(p):.1f}" r="1.4" fill="black"/>')
    o.append(f'<text x="{X(wrist)-6:.1f}" y="{Y(wrist)+6:.1f}" font-size="18">&#9733;</text></g>')
    o.append(f'<rect x="{left}" y="{top}" width="{W}" height="{W}" fill="none" stroke="#bbb"/>')
left,top=corner(3)
for n,(c,label) in enumerate(zip(cols,('index','middle','ring','little','thumb'))):
    o.append(f'<line x1="{left+20}" y1="{top+30+n*24}" x2="{left+60}" y2="{top+30+n*24}" stroke="{c}" stroke-width="10" stroke-linecap="round"/>'
             f'<text x="{left+75}" y="{top+35+n*24}">{label}</text>')
o.append(f'<rect x="{left+20}" y="{top+150}" width="40" height="14" fill="#777"/><text x="{left+75}" y="{top+162}">the item</text>'
         f'<rect x="{left+20}" y="{top+174}" width="40" height="14" fill="#ccc"/><text x="{left+75}" y="{top+186}">obstacles</text>'
         f'<text x="{left+20}" y="{top+216}">dots: the palm\'s skin; star: the wrist</text>')
o.append('</svg>');open(out,'w').write('\n'.join(o))
