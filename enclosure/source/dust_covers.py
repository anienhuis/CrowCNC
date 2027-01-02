# FreeCAD Python console: call rebuild(document, absolute_stl_path) on the CrowPanel master.
# Retain each original R9 source solid as the first feature. Review before saving.
import FreeCAD as A,Part,Mesh,MeshPart
V=A.Vector
def revise(o,back):
 s=o.Group[0].Shape
 b=s.BoundBox
 ws=Part.sortEdges(s.section(Part.makePlane(40,40,V(b.XMin-3,b.YMin-3,23.8))).Edges)
 outer,inner=sorted(ws,key=len,reverse=True)
 centers=[e.Curve.Center for e in outer if hasattr(e.Curve,'Radius')]
 x,X=min(v.x for v in centers),max(v.x for v in centers)
 y,Y=min(v.y for v in centers),max(v.y for v in centers)
 def ring(z,r):
  a=[]
  for i,(cx,cy) in enumerate([(X,Y),(x,Y),(x,y),(X,y)]):
   a.append(Part.makeCircle(r,V(cx,cy,z),V(0,0,1),90*i,90*i+90))
  return Part.Wire([e for i in range(4) for e in [a[i],Part.makeLine(a[i].Vertexes[-1].Point,a[(i+1)%4].Vertexes[0].Point)]])
 wall=Part.makeLoft([ring(z,r) for z,r in [(22.7,.8),(23.3,1.15),(24.45,1.15),(24.7,.98),(25.1,.98)]],True,True)
 void=Part.Face(Part.Wire(inner));void.translate(V(0,0,-1.2))
 wall=wall.cut(void.extrude(V(0,0,2.6)))
 for rib in s.common(back).Solids:
  bb=rib.BoundBox;c=bb.Center
  if bb.XLength>bb.YLength:
   def pt(z,r):return V(bb.XMin,(Y+r if c.y>Y else y-r),z)
   axis=V(bb.XLength,0,0)
  else:
   def pt(z,r):return V((X+r if c.x>X else x-r),bb.YMin,z)
   axis=V(0,bb.YLength,0)
  path=[pt(z,r) for z,r in [(22.95,.8),(23.6,1.55),(24.1,1.55),(24.7,.97),(24.7,.8),(22.95,.8)]]
  wall=wall.fuse(Part.Face(Part.makePolygon(path)).extrude(axis))
 flange=s.common(Part.makeBox(40,40,3,V(b.XMin-3,b.YMin-3,25.1)))
 result=flange.fuse(wall).removeSplitter()
 assert result.isValid() and len(result.Solids)==1
 hits=result.common(back).Solids
 assert len(hits)==len(s.common(back).Solids) and all(abs(min(h.BoundBox.XLength,h.BoundBox.YLength)-.05)<.001 for h in hits)
 return result.Solids[0]
def rebuild(m,path):
 names='UART0OUT UART1OUT I2C Speaker Battery UART0IN J9 Selector SD'.split()
 objs=[m.getObject('Plug'+n) for n in names]
 solids=[revise(o,m.UnifiedBack.Shape) for o in objs]
 plate=Mesh.Mesh()
 for i,s0 in enumerate(solids):
  s=s0.copy();s.rotate(V(),V(1,0,0),180)
  c=s.BoundBox.Center;s.translate(V(8.8+26*(i%3)-c.x,7.2+24*(i//3)+6*(i//6)-c.y,-s.BoundBox.ZMin))
  mesh=MeshPart.meshFromShape(Shape=s,LinearDeflection=.025,AngularDeflection=.14,Relative=False)
  assert mesh.isSolid()
  plate.addMesh(mesh)
 assert len(plate.getSeparateComponents())==9
 plate.write(path)
 m.openTransaction('R19 | Relieved dust covers')
 try:
  for o,s in zip(objs,solids):
   f=m.getObject(o.Name+'R19')
   if not f:f=o.newObject('PartDesign::Feature',o.Name+'R19')
   f.Label='R19 | Relieved collar';f.Shape=s;o.Tip=f;o.Group[0].Visibility=False;f.Visibility=True
  m.Plugs.Label='R19 | Optional dust plugs'
  m.recompute()
  assert all(o.isValid() and o.Tip.Shape.isValid() for o in objs)
  m.commitTransaction()
 except:
  m.abortTransaction();raise
 print(plate.BoundBox,len(solids))


if __name__ == "__main__":
    from pathlib import Path
    here = Path(__file__).resolve().parent
    out = here / "generated"
    out.mkdir(exist_ok=True)
    doc = A.openDocument(str(here.parent / "cad" / "CrowPanel_Master.FCStd"))
    rebuild(doc, str(out / "R19_DustPlugs.stl"))
    A.closeDocument(doc.Name)
