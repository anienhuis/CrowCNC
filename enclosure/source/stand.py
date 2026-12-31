"""Rebuild the stand and hardware using FreeCAD Python."""
import FreeCAD as A, Part, Mesh, MeshPart, math
from pathlib import Path
from FreeCAD import Vector as V
here = Path(__file__).resolve().parent
out = here / "generated"
out.mkdir(exist_ok=True)
inputs = A.openDocument(str(here / "Inputs.FCStd"))
def get(name):
    return inputs.getObject(name).Shape.copy()

from math import sin,cos,pi
T=12.25
gap=0.20
front=98.0 # positive Y toward operator
footD=13
footDepth=.8
shoulder=22.0
head=6.0
Z=V(0,0,1)
def box(x,y,z,w,d,h):return Part.makeBox(w,d,h,V(x,y,z))
def cyl(r,h,z=0):return Part.makeCylinder(r,h,V(0,0,z))
def save(n,s):
 s=s.Solids[0] if len(s.Solids)==1 else s
 print(n,len(s.Solids),s.isValid(),s.BoundBox,flush=True)
 assert s.isValid() and len(s.Solids)==1
 m=MeshPart.meshFromShape(Shape=s,LinearDeflection=.035,AngularDeflection=.14,Relative=False)
 print(n,m.CountFacets,m.isSolid(),m.Volume,flush=True)
 assert m.isSolid()
 m.write(str(out/(n+'.stl')))
 o=doc.addObject('Part::Feature',n);o.Shape=s
 return o
doc=A.newDocument('R16')
old=get('TallStand')
# Preserve rear edge, mounting holes, left indexed pocket and both horizontal bore roofs.
base=old.common(box(0,-70,-1,180,160,9))
extension=box(3.7,48,0,170,front-48,8)
extension=extension.makeFillet(10,[e for e in extension.Edges if e.BoundBox.ZLength>7 and e.BoundBox.YMin>front-.1])
base=base.fuse(extension).removeSplitter()
for x in (15.7,161.7):
 for y in (-50,front-12):
  base=base.cut(Part.makeCylinder(footD/2,footDepth+1,V(x,y,-1)))
l=old.common(box(20,-50,8,40,100,145))
l.translate(V(gap-.25,0,0))
r=old.common(box(120,-50,8,40,100,145))
# Extend the flat outer cheeks, including the original support-free pivot holes.
faces=[f for f in r.Faces if abs(f.BoundBox.XMin-145.1)<.001 and f.BoundBox.XLength<.001]
r=r.fuse([f.extrude(V(T-10.2,0,0)) for f in faces]).removeSplitter()
r.translate(V(147.4-gap-T-134.9,0,0))
stand=base.fuse([l,r]).removeSplitter()
save('R16_Stand',stand)
def grip(R,H,rows,N):
 # Shallow diamond facets bounded by smooth cylindrical lands.
 def ring(rad,h):
  return [V(rad(j) if callable(rad) else rad,0,h) for j in range(2*N)]
 def turn(points):
  return [V(p.x*cos(j*pi/N),p.x*sin(j*pi/N),p.z) for j,p in enumerate(points)]
 rings=[ring(R-.85,0),ring(R-.35,.5),ring(R-.35,1)]
 for i in range(rows+1):
  rings.append(ring(lambda j:R if (i+j)%2 else R-.55,1.4+i*(H-2.8)/rows))
 rings.extend([ring(R-.35,H-1),ring(R-.35,H-.5),ring(R-.85,H)])
 rings=list(map(turn,rings))
 def face(ps):return Part.Face(Part.makePolygon(ps+[ps[0]]))
 fs=[face(rings[0][::-1]),face(rings[-1])]
 for i,(a,b) in enumerate(zip(rings,rings[1:])):
  for j in range(2*N):
   p,q,u,v=a[j-1],a[j],b[j],b[j-1]
   if i in (0,1,len(rings)-3,len(rings)-2):fs.append(face([p,q,u,v]))
   elif (i+j)%2:fs.extend([face([p,q,u]),face([p,u,v])])
   else:fs.extend([face([p,q,v]),face([q,u,v])])
 s=Part.makeSolid(Part.makeShell(fs))
 assert s.isValid() and s.Volume>0
 return s
shaft=get('LeftThumbScrewSolid').common(cyl(7,40,27.95-shoulder))
shaft.translate(V(0,0,head+shoulder-27.95))
bolt=grip(11.7,head,3,26).fuse(shaft)
bo=save('R16_Bolt',bolt);bo.Placement=A.Placement(V(65,0,8),A.Rotation())
inside=get('LeftThumbNutSolid').common(cyl(8,12,-1))
nut=grip(12.5,8.6,5,28).cut(cyl(8,12,-1)).fuse(inside).removeSplitter()
# Remove the incomplete thread at both ends, giving a reversible nut.
for z0,direction in [(0,1),(8.6,-1)]:
 axis=V(0,0,direction)
 lead=Part.makeCylinder(5.7,2.4,V(0,0,z0-direction),axis).fuse(Part.makeCone(5.7,4.6,1.1,V(0,0,z0+direction*1.4),axis))
 nut=nut.cut(lead)
no=save('R16_Nut',nut);no.Placement=A.Placement(V(105,0,8),A.Rotation())
doc.recompute()
doc.saveAs(str(out/'R16_Parts.FCStd'))
