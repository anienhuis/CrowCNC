"""Rebuild both ends of the GX12 connection with FreeCAD Python."""
import FreeCAD as App, Part, MeshPart, math, os
from pathlib import Path
V=App.Vector
here = Path(__file__).resolve().parent
outdir = out = str(here / "generated") + os.sep
os.makedirs(out,exist_ok=True)
source=App.openDocument(str(here.parent / "cad" / "CrowPanel_Master.FCStd"))
def box(x,y,z,w,d,h):
 return Part.makeBox(w,d,h,V(x,y,z))
def cyl(x,y,z,r,h):
 return Part.makeCylinder(r,h,V(x,y,z))
def rounded(x,y,z,w,d,h,r):
 a=box(x,y,z,w,d,h)
 return a.makeFillet(r,[e for e in a.Edges if e.BoundBox.ZLength>h-.01])
# Measured in mm. Nut thickness, tail and cable lengths approximate.
A,B,C,D,E=11.65,10,12.6,14.7,15.65
bore=12.2
assert A<bore<C
def port(x,y,z):
 return cyl(x,y,z,bore/2,6)
# Retain original rail bosses and screw seats. Replace XH pocket and tie slots.
hood=source.SerialHood.Shape.copy()
hood=hood.cut(box(117.5,83,40,27,17,7.5))
hood=hood.fuse(box(119,82,47.5,39,19,2.5)).removeSplitter()
hood=hood.cut(port(131,91.5,46)).removeSplitter()
# Approximate reference volumes relative to outside surface, installed from outside.
def gx(x,y,z):
 return Part.makeCompound([cyl(x,y,z-15,4.9,5),cyl(x,y,z-B,A/2,B),cyl(x,y,z,C/2,2),cyl(x,y,z+2,6,6.5)])
def nut(x,y,z):
 pts=[V(x+D/math.sqrt(3)*math.cos(i*math.pi/3),y+D/math.sqrt(3)*math.sin(i*math.pi/3),z-6.5) for i in range(6)]
 return Part.Face(Part.makePolygon(pts+[pts[0]])).extrude(V(0,0,4)).cut(cyl(x,y,z-7,A/2,5))
def lead(x,y,z):
 return Part.makeCompound([cyl(x,y,z+2,E/2,35).cut(cyl(x,y,z+1,6.2,8)),cyl(x,y,z+37,4.5,40)])
socket=gx(131,91.5,50)
hardware=nut(131,91.5,50)
cable=lead(131,91.5,50)
def saveMesh(sh,name,flip=False,count=1):
 a=sh.copy()
 if flip:a.rotate(V(),V(1,0,0),180)
 m=MeshPart.meshFromShape(Shape=a,LinearDeflection=.025,AngularDeflection=.13,Relative=False)
 b=m.BoundBox
 m.translate(-b.XMin,-b.YMin,-b.ZMin)
 print(name,m.isSolid(),m.countComponents(),m.BoundBox)
 assert m.isSolid() and m.countComponents()==count and abs(m.Volume/sh.Volume-1)<.002
 m.write(outdir+name+'.stl')

saveMesh(hood,'R17_GX12_Hood',True)
# Owner measurements A B E, C D in mm. Tail length is an estimate.
wide,wh,frontLength=12.55,6.32,6.3
narrow,nh,tailLength=10.78,5.79,7.8
depth=60
split=32
height=42
pilot=2.6
def box(x,y,z,w,d,h):return Part.makeBox(w,d,h,V(x,y,z))
def rr(x,y,z,w,d,h,r):
 b=box(x,y,z,w,d,h)
 return b.makeFillet(r,[e for e in b.Edges if e.BoundBox.ZLength>h-.01])
def hole(x,y,z,d,h):return Part.makeCylinder(d/2,h,V(x,y,z))
def port(d,y,l):return Part.makeCylinder(d/2,l,V(0,y,23),V(0,1,0))
# Bench tabs match R17. Front is Y=0.
foot=rr(-36,0,0,72,34,5,3)
wall=rr(-19,0,0,38,depth,height,4)
shell=wall.fuse(foot).cut(rr(-16.5,2.5,5,33,depth-5,36-2,2))
for side in (-1,1):
 x=27*side
 slot=box(x-3,15.3,-1,6,5.4,7)
 for dx in (-3,3):slot=slot.fuse(hole(x+dx,18,-1,5.4,7))
 shell=shell.cut(slot)
# Thickened rear seat and lid posts
shell=shell.fuse(box(-8,depth-9,5,16,8,35))
screws=[(x,y) for x in (-14,14) for y in (6,depth-6)]
for x,y in screws:shell=shell.fuse(hole(x,y,5,8.4,35))
shell=shell.cut(port(bore,-1,5))
for w,h,sy,ln in [(wide+.4,wh+.4,depth-5,6),(narrow+.4,nh+.4,depth-10,5.1)]:
 shell=shell.cut(box(-w/2,sy,split-h/2,w,ln,h))
shell=shell.removeSplitter()
body=shell.common(box(-50,-5,-1,100,depth+10,split+1))
lid=shell.common(box(-50,-5,split,100,depth+10,height-split+1))
for x,y in screws:
 body=body.cut(hole(x,y,split-10,pilot,11))
 lid=lid.cut(hole(x,y,split-1,3.5,height-split+2))
body=body.removeSplitter();lid=lid.removeSplitter()
# Measured XH-4R envelope and R17 GX12 hardware
xh=box(-wide/2,depth-5,split-wh/2,wide,frontLength,wh).fuse(box(-narrow/2,depth-5-tailLength,split-nh/2,narrow,tailLength,nh))
xh.translate(V(0,0,-.2))
items=[xh]
for a in (gx(0,23,0),nut(0,23,0),lead(0,23,0)):
 a.rotate(V(),V(0,1,0),180)
 a.rotate(V(),V(1,0,0),90)
 items.append(a.mirror(V(),V(0,1,0)))
for s in (body,lid):
 print(s.BoundBox,s.isValid(),len(s.Solids),[round(s.common(i).Volume,5) for i in items])
 assert s.isValid() and len(s.Solids)==1
print('hardware', [i.BoundBox for i in items])
print('overlap',body.common(lid).Volume)

# Two shallow lid ribs bear on the wire-end housing. Keep the mating face clear.
assert body.common(lid).Volume<1e-6
for s in (body,lid):
 for i in items:assert abs(s.common(i).Volume)<1e-6
ribs=[]
for x in [-3,3]:
 # Flat-tipped slopes, printed upward when lid is inverted
 z=split+nh/2+.2
 a=[V(x+dx,depth-8.5,z+dz) for dx,dz in [(-.85,.1),(-.3,-.45),(.3,-.45),(.85,.1),(-.85,.1)]]
 ribs.append(Part.Face(Part.makePolygon(a)).extrude(V(0,3,0)))
lid=lid.fuse(ribs).removeSplitter()
contact=lid.common(xh)
print('intentional rib contact',contact.Volume,contact.BoundBox)
assert 0<contact.Volume<.3 and contact.BoundBox.ZLength<.051
assert all(abs(lid.common(a).Volume)<1e-6 for a in items[1:]) and abs(body.common(lid).Volume)<1e-6
for name,s in [('Base',body),('Lid',lid)]:
 assert s.isValid() and len(s.Solids)==1
 a=s.copy()
 if name=='Lid':a.rotate(V(),V(1,0,0),180)
 m=MeshPart.meshFromShape(Shape=a,LinearDeflection=.025,AngularDeflection=.12,Relative=False)
 b=m.BoundBox
 m.translate(-b.XMin,-b.YMin,-b.ZMin)
 assert m.isSolid() and m.countComponents()==1 and abs(m.Volume/s.Volume-1)<.002
 print(name,m.BoundBox,m.isSolid())
 m.write(out+'R18_'+name+'.stl')
