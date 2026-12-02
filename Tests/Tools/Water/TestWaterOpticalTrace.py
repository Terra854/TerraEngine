"""Pure optical trace regression; no renderer or GPU is simulated as acceptance.
Run: python Tests/Tools/Water/TestWaterOpticalTrace.py
Uses the engine's perspectiveRH_ZO projection and the original Plunge aligned
floor (-1.5m), camera (0,.5,0), target (0,-.6,-1.35),711x303,FOV60,.1/1000.
"""
import math,struct

def add(a,b):return tuple(x+y for x,y in zip(a,b))
def sub(a,b):return tuple(x-y for x,y in zip(a,b))
def mul(a,s):return tuple(x*s for x in a)
def dot(a,b):return sum(x*y for x,y in zip(a,b))
def norm(a):return math.sqrt(dot(a,a))
def unit(a):return mul(a,1/norm(a))
def cross(a,b):return (a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0])
def f32(x):return struct.unpack('<f',struct.pack('<f',x))[0]
def ulp(x):return struct.unpack('<f',struct.pack('<I',struct.unpack('<I',struct.pack('<f',x))[0]+1))[0]-x
W,H=711,303;camera=(0,.5,0);forward=unit((0,-1.1,-1.35));right=unit(cross(forward,(0,1,0)));up=cross(right,forward);sy=math.tan(math.pi/6);sx=sy*W/H;near,far=.1,1000.;A=far/(far-near);B=near*far/(far-near)
def ray(uv):return unit(add(forward,add(mul(right,(uv[0]*2-1)*sx),mul(up,(uv[1]*2-1)*sy))))
def project(p):
 r=sub(p,camera);z=dot(r,forward);return ((dot(r,right)/z/sx+1)/2,(dot(r,up)/z/sy+1)/2,A-B/z)
def unproject(uv,d):
 z=B/(A-d);return add(camera,add(mul(forward,z),add(mul(right,(uv[0]*2-1)*sx*z),mul(up,(uv[1]*2-1)*sy*z))))
def floor_depth(x,y,height=-1.5):
 uv=((x+.5)/W,(y+.5)/H);r=ray(uv)
 if r[1]>=0:return 1.
 p=add(camera,mul(r,(height-camera[1])/r[1]));return f32(project(p)[2])
def continuous(uv,load=floor_depth):
 raster=(uv[0]*W-.5,uv[1]*H-.5);x=max(0,min(W-2,math.floor(raster[0])));y=max(0,min(H-2,math.floor(raster[1])));fx,fy=raster[0]-x,raster[1]-y
 ds=[load(x,y),load(x+1,y),load(x,y+1),load(x+1,y+1)]
 if any(not math.isfinite(d) or d<0 or d>=.9999999 for d in ds):return None
 eps=max(8*max(ulp(d) for d in ds),1e-8)
 if abs(ds[3]-ds[1]-ds[2]+ds[0])>eps:return None
 uvs=[((x+.5)/W,(y+.5)/H),((x+1.5)/W,(y+.5)/H),((x+.5)/W,(y+1.5)/H),((x+1.5)/W,(y+1.5)/H)]
 ps=[unproject(u,d) for u,d in zip(uvs,ds)];nominal=max(norm(sub(unproject(uvs[i],ds[0]),ps[0])) for i in (1,2));span=max(norm(sub(ps[a],ps[b])) for a,b in ((0,1),(0,2),(1,3),(2,3)))
 if span>8*nominal:return None
 d=(ds[0]*(1-fx)+ds[1]*fx)*(1-fy)+(ds[2]*(1-fx)+ds[3]*fx)*fy
 return d,eps,span,unproject(uv,d)
old_hit=new_hit=count=0
# Every sample is a real flat water/floor ray; no favorable crop is selected
# from candidate pixels. This is a model, not a native-image measurement.
for py in range(30,H,3):
 for px in range(6,W-6,3):
  uv=((px+.5)/W,(py+.5)/H);incident=ray(uv)
  if incident[1]>=-.02:continue
  p=add(camera,mul(incident,-camera[1]/incident[1]))
  if abs(p[0])>=.95 or abs(p[2])>=1.4:continue
  eta=1/1.333;k=1-eta*eta*(1-incident[1]*incident[1]);refracted=(eta*incident[0],-math.sqrt(k),eta*incident[2]);direction=unit(add(mul(incident,1-.95),mul(refracted,.95)));origin=add(p,mul(direction,.002));maximum=(-1.5-origin[1])/direction[1]
  endpoint=add(origin,mul(direction,maximum));u,v,d=project(endpoint)
  if not(0<=u<1 and 0<=v<1):continue
  count+=1;hit=False
  for i in range(32):
   q=add(origin,mul(direction,maximum*((i+1)/32)**2));a,b,_=project(q)
   if not(0<=a<1 and 0<=b<1):break
   x,y=int(a*W),int(b*H);scene=unproject(((x+.5)/W,(y+.5)/H),floor_depth(x,y))
   if norm(sub(q,camera))-norm(sub(scene,camera))>=0:hit=True;break
  old_hit+=hit;c=continuous((u,v));new_hit+=bool(c and d-c[0]>=-c[1] and norm(sub(endpoint,c[3]))<=c[2]+1e-5)
assert count>100 and 0<old_hit<count,(count,old_hit)
assert new_hit==count,(count,new_hit)
# A planar depth discontinuity can have zero mixed difference; the footprint
# continuity test must still reject a foreground/floor splice.
uv=(355.9/W,201.4/H);base=math.floor(uv[0]*W-.5)
def discontinuity(x,y):return floor_depth(x,y,-1.5 if x<=base else -.3)
assert continuous(uv,discontinuity) is None
assert continuous(uv,lambda x,y:1.) is None
c=continuous(uv);assert c is not None and project(add(c[3],mul(unit(sub(camera,c[3])),.05)))[2]-c[0]<-c[1]
print(f'RH_ZO aligned-floor micromodel: old radial hit {old_hit}/{count}; coherent terminal {new_hit}/{count}')
print('Foreground discontinuity, invalid depth, and receiver5cm beyond endpoint reject;4 numeric controls PASS; no native acceptance claimed')
