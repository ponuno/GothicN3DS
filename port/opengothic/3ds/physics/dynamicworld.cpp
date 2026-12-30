#include "dynamicworld.h"

#include "collisionworld.h"
#include "physicmeshshape.h"
#include "physicvbo.h"
#include "graphics/mesh/skeleton.h"

#include <algorithm>
#include <cmath>
#include <cassert>
#include <cstddef>
#include <limits>
#include <new>

#include "graphics/mesh/submesh/packedmesh.h"
#include "world/objects/item.h"
#include "world/bullet.h"
#include "world/world.h"

#include "utils/dbgpainter.h"

#ifdef __3DS__
// ARMv6 VFP has no round-to-integral instruction; libm floorf/ceilf calls
// are expensive in the collision inner loops. Coordinates are well inside
// the int32 range here.
static inline int g3dsFloorI(float x) {
	int i = int(x);
	return i - (x < float(i) ? 1 : 0);
	}
static inline int g3dsCeilI(float x) {
	int i = int(x);
	return i + (x > float(i) ? 1 : 0);
	}
#define G3DS_FLOOR_CEIL_HELPERS 1
#endif

#ifdef __3DS__
#include <3ds.h>
#include "og_diag.h"
#include "og_collision.h"
#include "og_vob_collision.h"
#include "sys.h"

extern "C" {
extern uint64_t gOgNpcStageCycles[32];
extern uint32_t gOgNpcStageCalls[32];
extern uint64_t gOgNpcCounters[32];
extern uint32_t gOgNpcProfOn;
extern uint32_t gOgNpcProfThis;
double   gOgDynRayMs = 0.0;
double   gOgDynRayCacheMs = 0.0;
double   gOgDynRayVobMs = 0.0;
uint32_t gOgDynRayCalls = 0;
double   gOgDynCamRayMs = 0.0;
uint32_t gOgDynCamRayCalls = 0;
double   gOgColCacheCapMs = 0.0;
double   gOgColVobCapMs = 0.0;
double   gOgColRayDownCacheMs = 0.0;
double   gOgColRayDownVobMs = 0.0;
double   gOgColRayDownObjMs = 0.0;
}
struct OgStage final {
  int id;
  uint64_t t0;
  explicit OgStage(int i):id(i),t0((gOgNpcProfOn && gOgNpcProfThis)?uint64_t(svcGetSystemTick()):0) {}
  ~OgStage() {
    if(t0!=0) {
      gOgNpcStageCycles[id] += uint64_t(svcGetSystemTick()) - t0;
      ++gOgNpcStageCalls[id];
      }
    }
  };
#endif

const float DynamicWorld::worldHeight = 20000; //TODO: remove

#ifdef __3DS__
namespace {
inline float vdot(const float*a,const float*b){ return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
inline void vcross(const float*a,const float*b,float*out){
  out[0]=a[1]*b[2]-a[2]*b[1];
  out[1]=a[2]*b[0]-a[0]*b[2];
  out[2]=a[0]*b[1]-a[1]*b[0];
  }
inline float clamp01(float v){ return v<0.f?0.f:(v>1.f?1.f:v); }

// Real-Time Collision Detection closest point on triangle.
inline void closestPointTri(const float p[3], const float a[3], const float b[3], const float c[3], float out[3]) {
  float ab[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
  float ac[3]={c[0]-a[0],c[1]-a[1],c[2]-a[2]};
  float ap[3]={p[0]-a[0],p[1]-a[1],p[2]-a[2]};
  float d1=vdot(ab,ap), d2=vdot(ac,ap);
  if(d1<=0.f && d2<=0.f){ out[0]=a[0];out[1]=a[1];out[2]=a[2]; return; }
  float bp[3]={p[0]-b[0],p[1]-b[1],p[2]-b[2]};
  float d3=vdot(ab,bp), d4=vdot(ac,bp);
  if(d3>=0.f && d4<=d3){ out[0]=b[0];out[1]=b[1];out[2]=b[2]; return; }
  float vc=d1*d4-d3*d2;
  if(vc<=0.f && d1>=0.f && d3<=0.f){
    float v=d1/(d1-d3);
    out[0]=a[0]+ab[0]*v; out[1]=a[1]+ab[1]*v; out[2]=a[2]+ab[2]*v;
    return;
    }
  float cp[3]={p[0]-c[0],p[1]-c[1],p[2]-c[2]};
  float d5=vdot(ab,cp), d6=vdot(ac,cp);
  if(d6>=0.f && d5<=d6){ out[0]=c[0];out[1]=c[1];out[2]=c[2]; return; }
  float vb=d5*d2-d1*d6;
  if(vb<=0.f && d2>=0.f && d6<=0.f){
    float w=d2/(d2-d6);
    out[0]=a[0]+ac[0]*w; out[1]=a[1]+ac[1]*w; out[2]=a[2]+ac[2]*w;
    return;
    }
  float va=d3*d6-d5*d4;
  if(va<=0.f && (d4-d3)>=0.f && (d5-d6)>=0.f){
    float w=(d4-d3)/((d4-d3)+(d5-d6));
    out[0]=b[0]+(c[0]-b[0])*w;
    out[1]=b[1]+(c[1]-b[1])*w;
    out[2]=b[2]+(c[2]-b[2])*w;
    return;
    }
  float denom=1.f/(va+vb+vc);
  float v=vb*denom, w=vc*denom;
  out[0]=a[0]+ab[0]*v+ac[0]*w;
  out[1]=a[1]+ab[1]*v+ac[1]*w;
  out[2]=a[2]+ab[2]*v+ac[2]*w;
  }

inline void closestSegSeg(const float p1[3],const float q1[3],const float p2[3],const float q2[3],
                          float c1[3],float c2[3]) {
  float d1[3]={q1[0]-p1[0],q1[1]-p1[1],q1[2]-p1[2]};
  float d2[3]={q2[0]-p2[0],q2[1]-p2[1],q2[2]-p2[2]};
  float r[3]={p1[0]-p2[0],p1[1]-p2[1],p1[2]-p2[2]};
  float a=vdot(d1,d1), e=vdot(d2,d2), f=vdot(d2,r);
  float s=0.f, t=0.f;
  if(a>1e-10f && e>1e-10f) {
    float c=vdot(d1,r), b=vdot(d1,d2);
    float denom=a*e-b*b;
    s = denom>1e-10f ? clamp01((b*f-c*e)/denom) : 0.f;
    t = (b*s+f)/e;
    if(t<0.f){ t=0.f; s=clamp01(-c/a); }
    else if(t>1.f){ t=1.f; s=clamp01((b-c)/a); }
    }
  else if(a>1e-10f) {
    s=clamp01(-vdot(d1,r)/a);
    }
  else if(e>1e-10f) {
    t=clamp01(f/e);
    }
  for(int k=0;k<3;++k) {
    c1[k]=p1[k]+d1[k]*s;
    c2[k]=p2[k]+d2[k]*t;
    }
  }

inline bool capsuleTri(const float cx,const float cy,const float cz,const float lo,const float hi,const float R,
                       const float* a,const float* b,const float* c,float out[3]) {
  float ab[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
  float ac[3]={c[0]-a[0],c[1]-a[1],c[2]-a[2]};
  float n[3]; vcross(ab,ac,n);
  float nl2=vdot(n,n);
  if(nl2<1e-12f) return false;
  float invn=1.f/std::sqrt(nl2);
  n[0]*=invn; n[1]*=invn; n[2]*=invn;
  const float d0 = n[0]*(cx-a[0]) + n[1]*(lo-a[1]) + n[2]*(cz-a[2]);
  const float d1 = n[0]*(cx-a[0]) + n[1]*(hi-a[1]) + n[2]*(cz-a[2]);
  if((d0>R && d1>R) || (d0<-R && d1<-R))
    return false;
  const float seg0[3]={cx,lo,cz};
  const float seg1[3]={cx,hi,cz};
  if(std::fabs(n[1])>1e-5f) {
    float y = a[1] - (n[0]*(cx-a[0])+n[2]*(cz-a[2]))/n[1];
    if(y>=lo && y<=hi) {
      const float p[3]={cx,y,cz};
      float a0[3]={a[0]-p[0],a[1]-p[1],a[2]-p[2]};
      float b0[3]={b[0]-p[0],b[1]-p[1],b[2]-p[2]};
      float c0[3]={c[0]-p[0],c[1]-p[1],c[2]-p[2]};
      float cp0[3],cp1[3],cp2[3];
      vcross(a0,b0,cp0); vcross(b0,c0,cp1); vcross(c0,a0,cp2);
      float tol=-1e-4f*std::sqrt(nl2);
      if(vdot(cp0,n)>=tol && vdot(cp1,n)>=tol && vdot(cp2,n)>=tol) {
        float s=n[0]*(cx-a[0])+n[1]*(cy-a[1])+n[2]*(cz-a[2]);
        float sg=s>=0.f?1.f:-1.f;
        out[0]=n[0]*sg; out[1]=n[1]*sg; out[2]=n[2]*sg;
        return true;
        }
      }
    }
  float best=R*R;
  float bx=0.f,by=0.f,bz=0.f;
  bool has=false;
  auto consider=[&](float sx,float sy,float sz,float tx,float ty,float tz){
    float dx=sx-tx, dy=sy-ty, dz=sz-tz;
    float d2=dx*dx+dy*dy+dz*dz;
    if(d2<best){ best=d2; bx=dx; by=dy; bz=dz; has=true; }
    };
  float q[3];
  closestPointTri(seg0,a,b,c,q); consider(cx,lo,cz,q[0],q[1],q[2]);
  closestPointTri(seg1,a,b,c,q); consider(cx,hi,cz,q[0],q[1],q[2]);
  float sp[3],tp[3];
  closestSegSeg(seg0,seg1,a,b,sp,tp); consider(sp[0],sp[1],sp[2],tp[0],tp[1],tp[2]);
  closestSegSeg(seg0,seg1,b,c,sp,tp); consider(sp[0],sp[1],sp[2],tp[0],tp[1],tp[2]);
  closestSegSeg(seg0,seg1,c,a,sp,tp); consider(sp[0],sp[1],sp[2],tp[0],tp[1],tp[2]);
  if(std::fabs(n[1])<1e-3f) {
    float nh=std::sqrt(n[0]*n[0]+n[2]*n[2]);
    if(nh>1e-5f) {
      float d=(n[0]*(cx-a[0])+n[2]*(cz-a[2]))/nh;
      if(std::fabs(d)<R) {
        float footx=cx - n[0]*d/nh;
        float footz=cz - n[2]*d/nh;
        float ux=-n[2]/nh, uz=n[0]/nh;
        float ta=0.f;
        float tb=ux*(b[0]-a[0])+uz*(b[2]-a[2]);
        float tc=ux*(c[0]-a[0])+uz*(c[2]-a[2]);
        float tq=ux*(footx-a[0])+uz*(footz-a[2]);
        float ymin=1e30f,ymax=-1e30f;
        bool any=false;
        auto edgeY=[&](float t1,float y1,float t2,float y2){
          if(t1==t2) {
            if(std::fabs(t1-tq)<1e-5f) {
              float ya=y1<y2?y1:y2, yb=y1<y2?y2:y1;
              if(!any){ymin=ya;ymax=yb;any=true;}
              else {if(ya<ymin)ymin=ya;if(yb>ymax)ymax=yb;}
              }
            return;
            }
          if((t1-tq)*(t2-tq)<=0.f) {
            float y=y1+(y2-y1)*(tq-t1)/(t2-t1);
            if(!any){ymin=y;ymax=y;any=true;}
            else {if(y<ymin)ymin=y;if(y>ymax)ymax=y;}
            }
          };
        edgeY(ta,a[1],tb,b[1]);
        edgeY(tb,b[1],tc,c[1]);
        edgeY(tc,c[1],ta,a[1]);
        if(any && ymax>=lo && ymin<=hi) {
          float sy=lo>ymin?lo:ymin; if(sy>hi) sy=hi;
          consider(cx,sy,cz,footx,sy,footz);
          }
        }
      }
    }
  if(has) {
    float len=std::sqrt(best);
    if(len>1e-5f) {
      out[0]=bx/len; out[1]=by/len; out[2]=bz/len;
      }
    else {
      float s=n[0]*(cx-a[0])+n[1]*(cy-a[1])+n[2]*(cz-a[2]);
      float sg=s>=0.f?1.f:-1.f;
      out[0]=n[0]*sg; out[1]=n[1]*sg; out[2]=n[2]*sg;
      }
    return true;
    }
  return false;
  }
} // namespace


struct WaterGrid3ds final {
  const std::vector<btVector3>* srcVerts=nullptr;
  const PhysicVbo* mesh=nullptr;
  float minX=0.f, minZ=0.f, invCell=1.f/128.f;
  int nx=0, nz=0;
  uint32_t triCount=0;
  float    maxWaterY=-1e30f;
  std::vector<uint32_t> cellStart, entries;
  bool built=false;

  int cellCoordX(float x) const { return g3dsFloorI((x-minX)*invCell); }
  int cellCoordZ(float z) const { return g3dsFloorI((z-minZ)*invCell); }
  inline void vert(uint32_t i, float out[3]) const {
    const btVector3& v=(*srcVerts)[i];
    out[0]=v.x()*100.f; out[1]=v.y()*100.f; out[2]=v.z()*100.f;
    }
  inline void tri(uint32_t t, uint32_t& i0, uint32_t& i1, uint32_t& i2) const {
    i0=mesh->indexAt(size_t(t)*3+0); i1=mesh->indexAt(size_t(t)*3+1); i2=mesh->indexAt(size_t(t)*3+2);
    }

  void build(const std::vector<btVector3>& vbo, const PhysicVbo* waterMesh,
             float mnx,float mnz,float mxx,float mxz) {
    srcVerts=&vbo; mesh=waterMesh; minX=mnx; minZ=mnz;
    built=true;
    nx=nz=0;
    if(mesh==nullptr) return;
    triCount=uint32_t(mesh->indexCount()/3);
    if(triCount==0) return;
    float cell=512.f;
    for(;;) {
      int cx=int((mxx-mnx)/cell)+1;
      int cz=int((mxz-mnz)/cell)+1;
      if((long long)cx*cz<=6000 || cell>=4096.f) { nx=cx; nz=cz; invCell=1.f/cell; break; }
      cell*=2.f;
      }
    if(nx<1) nx=1; if(nz<1) nz=1;
    std::vector<uint32_t> counts(size_t(nx)*size_t(nz),0);
    for(uint32_t t=0;t<triCount;++t) {
      uint32_t ia,ib,ic; tri(t,ia,ib,ic);
      float a[3],b[3],c[3]; vert(ia,a); vert(ib,b); vert(ic,c);
      if(a[1]>maxWaterY) maxWaterY=a[1];
      if(b[1]>maxWaterY) maxWaterY=b[1];
      if(c[1]>maxWaterY) maxWaterY=c[1];
      float x0=std::min(a[0],std::min(b[0],c[0])), x1=std::max(a[0],std::max(b[0],c[0]));
      float z0=std::min(a[2],std::min(b[2],c[2])), z1=std::max(a[2],std::max(b[2],c[2]));
      int c0x=cellCoordX(x0), c1x=cellCoordX(x1), c0z=cellCoordZ(z0), c1z=cellCoordZ(z1);
      if(c0x<0)c0x=0; if(c0z<0)c0z=0; if(c1x>=nx)c1x=nx-1; if(c1z>=nz)c1z=nz-1;
      for(int cx=c0x;cx<=c1x;++cx)
        for(int cz=c0z;cz<=c1z;++cz)
          ++counts[size_t(cx)*nz+size_t(cz)];
      }
    cellStart.assign(size_t(nx)*size_t(nz)+1,0);
    for(size_t i=0;i<counts.size();++i) cellStart[i+1]=cellStart[i]+counts[i];
    entries.resize(cellStart.back());
    std::vector<uint32_t> cursor(cellStart.begin(),cellStart.end()-1);
    for(uint32_t t=0;t<triCount;++t) {
      uint32_t ia,ib,ic; tri(t,ia,ib,ic);
      float a[3],b[3],c[3]; vert(ia,a); vert(ib,b); vert(ic,c);
      float x0=std::min(a[0],std::min(b[0],c[0])), x1=std::max(a[0],std::max(b[0],c[0]));
      float z0=std::min(a[2],std::min(b[2],c[2])), z1=std::max(a[2],std::max(b[2],c[2]));
      int c0x=cellCoordX(x0), c1x=cellCoordX(x1), c0z=cellCoordZ(z0), c1z=cellCoordZ(z1);
      if(c0x<0)c0x=0; if(c0z<0)c0z=0; if(c1x>=nx)c1x=nx-1; if(c1z>=nz)c1z=nz-1;
      for(int cx=c0x;cx<=c1x;++cx)
        for(int cz=c0z;cz<=c1z;++cz) {
          size_t ci=size_t(cx)*nz+size_t(cz);
          entries[cursor[ci]++]=t;
          }
      }
    PortEngine::ogDiag("world watergrid tris=%u cells=%dx%d entries=%u cell=%.0f",unsigned(triCount),nx,nz,unsigned(entries.size()),cell);
    }

  bool rayUp(float fx,float fy,float fz,float stepHeight,float& outY) const {
    if(nx<=0||nz<=0||entries.empty()) return false;
    int cx=cellCoordX(fx), cz=cellCoordZ(fz);
    if(cx<0||cz<0||cx>=nx||cz>=nz) return false;
    size_t ci=size_t(cx)*nz+size_t(cz);
    uint32_t e0=cellStart[ci], e1=cellStart[ci+1];
    if(e0==e1) return false;
    const float sy=fy-stepHeight, ty=fy+20000.f;
    bool found=false; float bestY=1e30f;
    for(uint32_t e=e0;e<e1;++e) {
      uint32_t t=entries[e];
      float a[3],b[3],c[3];
      uint32_t ia,ib,ic; tri(t,ia,ib,ic); vert(ia,a); vert(ib,b); vert(ic,c);
      float ymin=std::min(a[1],std::min(b[1],c[1]));
      float ymax=std::max(a[1],std::max(b[1],c[1]));
      if(ymin>ty || ymax<sy) continue;
      float ab[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
      float ac[3]={c[0]-a[0],c[1]-a[1],c[2]-a[2]};
      float n[3]; vcross(ab,ac,n);
      if(std::fabs(n[1])<1e-9f) continue;
      float y=a[1]-(n[0]*(fx-a[0])+n[2]*(fz-a[2]))/n[1];
      if(y<sy || y>ty || y>=bestY) continue;
      float da=n[0]*(fx-a[0])+n[1]*(sy-a[1])+n[2]*(fz-a[2]);
      if(da<=0.f) continue;
      const float pt[3]={fx,y,fz};
      float a0[3]={a[0]-pt[0],a[1]-pt[1],a[2]-pt[2]};
      float b0[3]={b[0]-pt[0],b[1]-pt[1],b[2]-pt[2]};
      float c0[3]={c[0]-pt[0],c[1]-pt[1],c[2]-pt[2]};
      float cp0[3],cp1[3],cp2[3];
      vcross(a0,b0,cp0); vcross(b0,c0,cp1); vcross(c0,a0,cp2);
      float nl2=vdot(n,n); float tol=-1e-4f*nl2;
      if(vdot(cp0,n)<tol || vdot(cp1,n)<tol || vdot(cp2,n)<tol) continue;
      bestY=y; found=true;
      }
    if(!found) return false;
    outY=bestY;
    return true;
    }
};

struct StaticObjGrid final {
  struct Obj {
    btCollisionObject* co=nullptr;
    float minx=0,miny=0,minz=0,maxx=0,maxy=0,maxz=0;
    };
  float minX=0.f, minZ=0.f, invCell=1.f/512.f;
  int   nx=0, nz=0;
  std::vector<Obj>      objs;
  std::vector<Obj>      movObjs;
  std::vector<uint32_t> cellStart, entries, stamp;
  uint32_t stampGen=0;

  static bool calcAabb(btCollisionObject* co, Obj& o) {
    if(co==nullptr) return false;
    const btCollisionShape* shape=co->getCollisionShape();
    if(shape==nullptr) return false;
    btVector3 mn,mx;
    shape->getAabb(co->getWorldTransform(),mn,mx);
    o.co=co;
    o.minx=mn.x()*100.f; o.miny=mn.y()*100.f; o.minz=mn.z()*100.f;
    o.maxx=mx.x()*100.f; o.maxy=mx.y()*100.f; o.maxz=mx.z()*100.f;
    return true;
    }
  void addMovable(btCollisionObject* co) {
    Obj o;
    if(calcAabb(co,o)) { movObjs.push_back(o); movDirty=true; }
    }
  void removeMovable(btCollisionObject* co) {
    for(size_t i=0;i<movObjs.size();++i)
      if(movObjs[i].co==co) { movObjs[i]=movObjs.back(); movObjs.pop_back(); movDirty=true; return; }
    }
  void updateMovable(btCollisionObject* co) {
    for(auto& o:movObjs)
      if(o.co==co) { if(calcAabb(co,o)) movDirty=true; return; }
    }

  int cellCoordX(float x) const { return g3dsFloorI((x-minX)*invCell); }
  int cellCoordZ(float z) const { return g3dsFloorI((z-minZ)*invCell); }

  bool movDirty=false;
  void clear() {
    objs.clear(); cellStart.clear(); entries.clear(); stamp.clear(); nx=nz=0;
    }

  void build(btCollisionObject* const* src, uint32_t nsrc) {
    clear();
    movDirty=false;
    if(nsrc==0 && movObjs.empty()) return;
    objs.reserve(size_t(nsrc)+movObjs.size());
    float mnx=1e30f,mxx=-1e30f,mnz=1e30f,mxz=-1e30f;
    for(uint32_t i=0;i<nsrc;++i) {
      btCollisionObject* co=src[i];
      Obj o;
      if(!calcAabb(co,o)) continue;
      if(o.minx<mnx) mnx=o.minx; if(o.maxx>mxx) mxx=o.maxx;
      if(o.minz<mnz) mnz=o.minz; if(o.maxz>mxz) mxz=o.maxz;
      objs.push_back(o);
      }
    for(auto& o:movObjs) {
      if(o.minx<mnx) mnx=o.minx; if(o.maxx>mxx) mxx=o.maxx;
      if(o.minz<mnz) mnz=o.minz; if(o.maxz>mxz) mxz=o.maxz;
      objs.push_back(o);
      }
    if(objs.empty()) return;
    float cell=512.f;
    for(;;) {
      int cx=int((mxx-mnx)/cell)+1;
      int cz=int((mxz-mnz)/cell)+1;
      if((long long)cx*cz<=150000 || cell>=2048.f) { nx=cx; nz=cz; break; }
      cell*=2.f;
      }
    minX=mnx; minZ=mnz; invCell=1.f/cell;
    if(nx<1) nx=1; if(nz<1) nz=1;
    std::vector<uint32_t> counts(size_t(nx)*size_t(nz),0);
    for(auto& o:objs) {
      int c0x=cellCoordX(o.minx), c1x=cellCoordX(o.maxx);
      int c0z=cellCoordZ(o.minz), c1z=cellCoordZ(o.maxz);
      if(c0x<0)c0x=0; if(c0z<0)c0z=0; if(c1x>=nx)c1x=nx-1; if(c1z>=nz)c1z=nz-1;
      for(int cx=c0x;cx<=c1x;++cx)
        for(int cz=c0z;cz<=c1z;++cz)
          ++counts[size_t(cx)*nz+size_t(cz)];
      }
    cellStart.assign(size_t(nx)*size_t(nz)+1,0);
    for(size_t i=0;i<counts.size();++i) cellStart[i+1]=cellStart[i]+counts[i];
    entries.resize(cellStart.back());
    std::vector<uint32_t> cursor(cellStart.begin(),cellStart.end()-1);
    for(uint32_t oi=0;oi<objs.size();++oi) {
      const Obj& o=objs[oi];
      int c0x=cellCoordX(o.minx), c1x=cellCoordX(o.maxx);
      int c0z=cellCoordZ(o.minz), c1z=cellCoordZ(o.maxz);
      if(c0x<0)c0x=0; if(c0z<0)c0z=0; if(c1x>=nx)c1x=nx-1; if(c1z>=nz)c1z=nz-1;
      for(int cx=c0x;cx<=c1x;++cx)
        for(int cz=c0z;cz<=c1z;++cz) {
          size_t ci=size_t(cx)*nz+size_t(cz);
          entries[cursor[ci]++]=oi;
          }
      }
    stamp.assign(objs.size(),0);
    PortEngine::ogDiag("world objgrid objs=%u cells=%dx%d entries=%u cell=%.0f",
                       unsigned(objs.size()),nx,nz,unsigned(entries.size()),cell);
    }

  bool capsuleOne(const Obj& o,float cx,float cy,float cz,float lo,float hi,float R,float outN[3], Interactive** outVob) {
    const btCollisionObject* co=o.co;
    if(co==nullptr) return false;
    const btCollisionShape* shape=co->getCollisionShape();
    if(shape==nullptr || shape->getShapeType()!=TRIANGLE_MESH_SHAPE_PROXYTYPE) return false;
    const btBvhTriangleMeshShape* bvh=static_cast<const btBvhTriangleMeshShape*>(shape);
    const btTransform tr=co->getWorldTransform();
    const btTransform inv=tr.inverse();
    btVector3 lmn(1e30f,1e30f,1e30f), lmx(-1e30f,-1e30f,-1e30f);
    const float ax0=cx-R, ax1=cx+R, ay0=lo-R, ay1=hi+R, az0=cz-R, az1=cz+R;
    for(int k=0;k<8;++k) {
      btVector3 wp((k&1)?ax1:ax0, (k&2)?ay1:ay0, (k&4)?az1:az0);
      btVector3 lp=inv*(wp*0.01f);
      lmn.setMin(lp); lmx.setMax(lp);
      }
    struct Cb : btTriangleCallback {
      const btTransform& tr;
      float cx,cy,cz,lo,hi,R;
      bool hit=false;
      float n[3]={0,0,0};
      Cb(const btTransform& t,float cx,float cy,float cz,float lo,float hi,float R)
        :tr(t),cx(cx),cy(cy),cz(cz),lo(lo),hi(hi),R(R) {}
      void processTriangle(btVector3* tri,int partId,int triIndex) override {
        if(hit) return;
        float p[9];
        for(int k=0;k<3;++k) {
          btVector3 w=tr*tri[k];
          p[k*3+0]=w.x()*100.f; p[k*3+1]=w.y()*100.f; p[k*3+2]=w.z()*100.f;
          }
        if(capsuleTri(cx,cy,cz,lo,hi,R,p,p+3,p+6,n)) hit=true;
        }
      };
    Cb cb(tr,cx,cy,cz,lo,hi,R);
    bvh->processAllTriangles(&cb,lmn,lmx);
    if(!cb.hit) return false;
    outN[0]=cb.n[0]; outN[1]=cb.n[1]; outN[2]=cb.n[2];
    if(outVob!=nullptr)
      *outVob=reinterpret_cast<Interactive*>(co->getUserPointer());
    return true;
    }

  bool rayOne(const Obj& o, const btVector3& wf, const btVector3& wt, float fy, float ty,
              float& best, float bestN[3], zenkit::MaterialGroup& bestMat, Interactive*& bestVob, bool& bestMovable, bool& found) const {
    btCollisionObject* co=o.co;
    if(co==nullptr) return false;
    const btCollisionShape* shape=co->getCollisionShape();
    if(shape==nullptr || shape->getShapeType()!=TRIANGLE_MESH_SHAPE_PROXYTYPE) return false;
    btBvhTriangleMeshShape* bvh=const_cast<btBvhTriangleMeshShape*>(static_cast<const btBvhTriangleMeshShape*>(shape));
    const btTransform tr=co->getWorldTransform();
    const btTransform inv=tr.inverse();
    const btVector3 lf=inv*wf, lt=inv*wt;
    struct Cb : btTriangleRaycastCallback {
      btVector3 n={0,0,0};
      int part=-1;
      Cb(const btVector3& a,const btVector3& b)
        :btTriangleRaycastCallback(a,b,btTriangleRaycastCallback::kF_KeepUnflippedNormal|btTriangleRaycastCallback::kF_FilterBackfaces) {}
      btScalar reportHit(const btVector3& hitNormalLocal, btScalar hitFraction, int partId, int triIndex) override {
        m_hitFraction=hitFraction; n=hitNormalLocal; part=partId; return hitFraction;
        }
      };
    Cb cb(lf,lt);
    cb.m_hitFraction=best;
    bvh->performRaycast(&cb,lf,lt);
    if(cb.part<0 || cb.m_hitFraction<=1e-6f || cb.m_hitFraction>=best) return false;
    best=cb.m_hitFraction;
    btVector3 wn=tr.getBasis()*cb.n;
    float len=wn.length();
    if(len>1e-8f) wn/=len;
    bestN[0]=wn.x(); bestN[1]=wn.y(); bestN[2]=wn.z();
    const btStridingMeshInterface* mi=bvh->getMeshInterface();
    const PhysicVbo* pv=static_cast<const PhysicVbo*>(mi);
    bestMat=pv->materialId(size_t(cb.part));
    bestVob=reinterpret_cast<Interactive*>(co->getUserPointer());
    bestMovable=(co->getUserIndex()==DynamicWorld::C_Movable);
    found=true;
    return true;
    }

  bool capsule(float cx,float cy,float cz,float R,float halfH,float outN[3], Interactive** outVob) {
    if(entries.empty()) return false;
    const float lo=cy-halfH, hi=cy+halfH;
    const float ax0=cx-R, ax1=cx+R, az0=cz-R, az1=cz+R, ay0=lo-R, ay1=hi+R;
    if(!entries.empty()) {
      int c0x=cellCoordX(ax0), c1x=cellCoordX(ax1);
      int c0z=cellCoordZ(az0), c1z=cellCoordZ(az1);
      if(c0x<0)c0x=0; if(c0z<0)c0z=0; if(c1x>=nx)c1x=nx-1; if(c1z>=nz)c1z=nz-1;
      if(c0x<=c1x && c0z<=c1z) {
        ++stampGen;
        if(stampGen==0){ std::fill(stamp.begin(),stamp.end(),0u); stampGen=1; }
        const uint32_t sg=stampGen;
        for(int gx=c0x;gx<=c1x;++gx) {
          for(int gz=c0z;gz<=c1z;++gz) {
            size_t ci=size_t(gx)*nz+size_t(gz);
            uint32_t e0=cellStart[ci], e1=cellStart[ci+1];
            for(uint32_t e=e0;e<e1;++e) {
              uint32_t oi=entries[e];
              if(oi>=objs.size() || stamp[oi]==sg) continue;
              stamp[oi]=sg;
              const Obj& o=objs[oi];
              if(o.maxx<ax0 || o.minx>ax1 || o.maxy<ay0 || o.miny>ay1 || o.maxz<az0 || o.minz>az1)
                continue;
              if(capsuleOne(o,cx,cy,cz,lo,hi,R,outN,outVob))
                return true;
              }
            }
          }
        }
      }

    return false;
    }

  bool rayDown(const Tempest::Vec3& from, const Tempest::Vec3& to, DynamicWorld::RayLandResult& out) {
    if(entries.empty()) return false;
    bool found=false;
    float best=2.f;
    float bestN[3]={0,0,0};
    zenkit::MaterialGroup bestMat=zenkit::MaterialGroup::UNDEFINED;
    Interactive* bestVob=nullptr;
    bool bestMovable=false;
    const float fy=from.y, ty=to.y;
    const btVector3 wf=CollisionWorld::toMeters(from), wt=CollisionWorld::toMeters(to);
    if(!entries.empty()) {
      int gx=cellCoordX(from.x), gz=cellCoordZ(from.z);
      if(gx>=0 && gz>=0 && gx<nx && gz<nz) {
        size_t ci=size_t(gx)*nz+size_t(gz);
        uint32_t e0=cellStart[ci], e1=cellStart[ci+1];
        if(e0!=e1) {
          ++stampGen;
          if(stampGen==0){ std::fill(stamp.begin(),stamp.end(),0u); stampGen=1; }
          const uint32_t sg=stampGen;
          for(uint32_t e=e0;e<e1;++e) {
            uint32_t oi=entries[e];
            if(oi>=objs.size() || stamp[oi]==sg) continue;
            stamp[oi]=sg;
            const Obj& o=objs[oi];
            if(from.x<o.minx || from.x>o.maxx || from.z<o.minz || from.z>o.maxz) continue;
            if(o.maxy<ty || o.miny>fy) continue;
            rayOne(o,wf,wt,fy,ty,best,bestN,bestMat,bestVob,bestMovable,found);
            }
          }
        }
      }

    if(!found) return false;
    float y=fy+(ty-fy)*best;
    out.v={from.x,y,from.z};
    out.surfaceNormal={bestN[0],bestN[1],bestN[2]};
    out.n={0,0,0};
    out.mat=bestMat;
    out.hasCol=true; out.movable=bestMovable;
    out.hitFraction=best;
    out.sector=nullptr;
    out.vob=bestVob;
    out.uptr=nullptr;
    return true;
    }
};

struct DynamicWorld::LandGrid3ds final {
  struct RayCache final {
    uint32_t key[6] = {};
    uint32_t ver    = 0;
    DynamicWorld::RayLandResult out;
    bool valid = false;
    bool has   = false;
    };
  mutable RayCache rayCache[32] = {};
  struct BlockedCache final {
    uint32_t key[6] = {};
    uint32_t ver    = 0;
    bool valid = false;
    bool has   = false;
    };
  mutable BlockedCache blockedCache[32] = {};
  float minX=0.f, minZ=0.f, maxX=0.f, maxZ=0.f, invCell=1.f/128.f;
  int   nx=0, nz=0;
  const std::vector<btVector3>* srcVerts=nullptr;
  const PhysicVbo* mesh=nullptr;
  const PhysicVbo* waterMesh=nullptr;
  PortEngine::WorldCollisionCache* cache=nullptr;
  const PortEngine::StaticVobCollision* vobCache=nullptr;
  WaterGrid3ds  waterGrid;
  std::vector<uint32_t> cellStart;
  std::vector<uint32_t> entries;
  std::vector<int16_t>  triMinY, triMaxY;
  uint32_t triCount=0;
  bool landBuilt=false;
  StaticObjGrid objGrid;
  btCollisionObject** staticObjs=nullptr;
  uint32_t staticCount=0, staticCap=0;
  bool objDirty=true;

  bool hasCache() const { return cache!=nullptr; }

  ~LandGrid3ds() { if(staticObjs!=nullptr) linearFree(staticObjs); }
  void addStatic(btCollisionObject* o) {
    if(o==nullptr) return;
    if(staticCount==staticCap) {
      uint32_t nc=staticCap?staticCap*2:256;
      btCollisionObject** np=static_cast<btCollisionObject**>(linearAlloc(size_t(nc)*sizeof(btCollisionObject*)));
      if(np==nullptr) return;
      if(staticObjs!=nullptr) {
        std::memcpy(np,staticObjs,size_t(staticCount)*sizeof(btCollisionObject*));
        linearFree(staticObjs);
        }
      staticObjs=np; staticCap=nc;
      }
    staticObjs[staticCount++]=o;
    objDirty=true;
    }
  void removeStatic(btCollisionObject* o) {
    for(uint32_t i=0;i<staticCount;++i)
      if(staticObjs[i]==o) { staticObjs[i]=staticObjs[--staticCount]; objDirty=true; break; }
    }
  void markStaticDirty() { objDirty=true; }
  void ensureObj() {
    if(!objDirty && !objGrid.movDirty) return;
    objDirty=false;
    objGrid.build(staticObjs,staticCount);
    }
  inline void landVert(uint32_t i, float out[3]) const {
    const btVector3& v=(*srcVerts)[i];
    out[0]=v.x()*100.f; out[1]=v.y()*100.f; out[2]=v.z()*100.f;
    }
  inline void landTri(uint32_t t, uint32_t& i0, uint32_t& i1, uint32_t& i2) const {
    i0=mesh->indexAt(size_t(t)*3+0);
    i1=mesh->indexAt(size_t(t)*3+1);
    i2=mesh->indexAt(size_t(t)*3+2);
    }
  inline bool landInfo(uint32_t t, zenkit::MaterialGroup& mat, const char*& sector) const {
    if(mesh==nullptr) return false;
    const size_t idx=size_t(t)*3;
    const size_t sc=mesh->segmentCount();
    size_t lo=0, hi=sc;
    while(lo+1<hi) {
      size_t mid=(lo+hi)/2;
      if(mesh->segmentOffset(mid)<=idx) lo=mid; else hi=mid;
      }
    if(sc==0) return false;
    const size_t off=mesh->segmentOffset(lo);
    const size_t sz=mesh->segmentSize(lo);
    if(idx<off || idx>=off+sz*3) return false;
    mat=mesh->materialId(lo);
    sector=mesh->sectorName(lo);
    return true;
    }
  void ensureLand() {
    if(landBuilt) return;
    landBuilt=true;
    if(cache!=nullptr) return;
    const size_t nt=triCount;
    if(nt==0 || nx<=0 || nz<=0) return;
    std::vector<uint32_t> counts(size_t(nx)*size_t(nz),0);
    triMinY.resize(nt);
    triMaxY.resize(nt);
    for(size_t t=0;t<nt;++t) {
      uint32_t ia,ib,ic; landTri(uint32_t(t),ia,ib,ic);
      float a[3],b[3],c[3];
      landVert(ia,a); landVert(ib,b); landVert(ic,c);
      float x0=std::min(a[0],std::min(b[0],c[0]));
      float x1=std::max(a[0],std::max(b[0],c[0]));
      float z0=std::min(a[2],std::min(b[2],c[2]));
      float z1=std::max(a[2],std::max(b[2],c[2]));
      float y0=std::min(a[1],std::min(b[1],c[1]));
      float y1=std::max(a[1],std::max(b[1],c[1]));
      int y0i=int(std::max(-32000.f,std::min(32000.f,y0)));
      int y1i=int(std::max(-32000.f,std::min(32000.f,y1)));
      triMinY[t]=int16_t(y0i);
      triMaxY[t]=int16_t(y1i);
      int c0x=cellCoordX(x0), c1x=cellCoordX(x1), c0z=cellCoordZ(z0), c1z=cellCoordZ(z1);
      if(c0x<0)c0x=0; if(c0z<0)c0z=0; if(c1x>=nx)c1x=nx-1; if(c1z>=nz)c1z=nz-1;
      for(int cx=c0x;cx<=c1x;++cx)
        for(int cz=c0z;cz<=c1z;++cz)
          ++counts[size_t(cx)*nz+size_t(cz)];
      }
    cellStart.assign(size_t(nx)*size_t(nz)+1,0);
    for(size_t i=0;i<counts.size();++i) cellStart[i+1]=cellStart[i]+counts[i];
    entries.resize(cellStart.back());
    std::vector<uint32_t> cursor(cellStart.begin(),cellStart.end()-1);
    for(size_t t=0;t<nt;++t) {
      uint32_t ia,ib,ic; landTri(uint32_t(t),ia,ib,ic);
      float a[3],b[3],c[3];
      landVert(ia,a); landVert(ib,b); landVert(ic,c);
      float x0=std::min(a[0],std::min(b[0],c[0]));
      float x1=std::max(a[0],std::max(b[0],c[0]));
      float z0=std::min(a[2],std::min(b[2],c[2]));
      float z1=std::max(a[2],std::max(b[2],c[2]));
      int c0x=cellCoordX(x0), c1x=cellCoordX(x1), c0z=cellCoordZ(z0), c1z=cellCoordZ(z1);
      if(c0x<0)c0x=0; if(c0z<0)c0z=0; if(c1x>=nx)c1x=nx-1; if(c1z>=nz)c1z=nz-1;
      for(int cx=c0x;cx<=c1x;++cx)
        for(int cz=c0z;cz<=c1z;++cz) {
          size_t ci=size_t(cx)*nz+size_t(cz);
          entries[cursor[ci]++]=uint32_t(t);
          }
      }
    PortEngine::ogDiag("world landgrid tris=%u cells=%dx%d entries=%u",unsigned(nt),nx,nz,unsigned(entries.size()));
    }

  int cellCoordX(float x) const { return g3dsFloorI((x-minX)*invCell); }
  int cellCoordZ(float z) const { return g3dsFloorI((z-minZ)*invCell); }

  void build(const PackedMesh& pkg, const std::vector<btVector3>& vbo, const PhysicVbo* landMesh, const PhysicVbo* waterM) {
    srcVerts=&vbo;
    mesh=landMesh;
    waterMesh=waterM;
    const size_t nv=pkg.vertices.size();
    if(nv==0 || mesh==nullptr) return;
    float mnx=1e30f,mxx=-1e30f,mnz=1e30f,mxz=-1e30f;
    for(size_t i=0;i<nv;++i) {
      const auto& p=pkg.vertices[i].pos;
      if(p[0]<mnx) mnx=p[0]; if(p[0]>mxx) mxx=p[0];
      if(p[2]<mnz) mnz=p[2]; if(p[2]>mxz) mxz=p[2];
      }
    triCount=uint32_t(mesh->indexCount()/3);
    if(triCount==0) return;
    float cell=128.f;
    for(;;) {
      int cx=int((mxx-mnx)/cell)+1;
      int cz=int((mxz-mnz)/cell)+1;
      if((long long)cx*cz<=200000 || cell>=2048.f) { nx=cx; nz=cz; break; }
      cell*=2.f;
      }
    minX=mnx; minZ=mnz; maxX=mxx; maxZ=mxz; invCell=1.f/cell;
    if(nx<1) nx=1; if(nz<1) nz=1;
    landBuilt=false;
    if(waterMesh!=nullptr)
      waterGrid.build(vbo,waterMesh,minX,minZ,maxX,maxZ);
    PortEngine::ogDiag("world landgrid init verts=%u tris=%u cells=%dx%d cell=%.0f bounds=%.0f..%.0f x %.0f..%.0f",
                       unsigned(nv),unsigned(triCount),nx,nz,cell,mnx,mxx,mnz,mxz);
    }

  void hitToResult(const PortEngine::CollisionHit& hit, DynamicWorld::RayLandResult& out) const {
    out.v={hit.v[0],hit.v[1],hit.v[2]};
    out.surfaceNormal={hit.n[0],hit.n[1],hit.n[2]};
    out.n={hit.n[0],hit.n[1],hit.n[2]};
    out.mat=hit.mat;
    out.hasCol=true;
    out.movable=hit.movable;
    out.hitFraction=hit.hitFraction;
    out.sector=hit.sector;
    out.vob=nullptr;
    out.uptr=nullptr;
    }

  bool capsule(float cx,float cy,float cz,float R,float halfH,float out[3], Interactive** outVob=nullptr) {
#ifdef __3DS__
    OgStage ogLandCap(23);
    ++gOgNpcCounters[18];
#endif
    ensureObj();
    ensureLand();
    bool landHit=false;
    float landN[3]={0,0,0};
    if(cache!=nullptr) {
#ifdef __3DS__
      OgProf _p(38);
      OgStage ogCacheCap(24);
      ++gOgNpcCounters[22];
      const double t0 = g3::sys::timeMs();
#endif
      if(cache->capsule(cx,cy,cz,R,halfH,landN))
        landHit=true;
#ifdef __3DS__
      gOgColCacheCapMs += g3::sys::timeMs() - t0;
#endif
      } else
    if(nx>0 && nz>0 && !entries.empty()) {
    float lo=cy-halfH, hi=cy+halfH;
    int c0x=cellCoordX(cx-R), c1x=cellCoordX(cx+R);
    int c0z=cellCoordZ(cz-R), c1z=cellCoordZ(cz+R);
    if(c0x<0)c0x=0; if(c0z<0)c0z=0;
    if(c1x>=nx)c1x=nx-1; if(c1z>=nz)c1z=nz-1;
    if(c0x>c1x || c0z>c1z) return false;
    const size_t nt=triCount;
    for(int cx0=c0x;cx0<=c1x;++cx0) {
      for(int cz0=c0z;cz0<=c1z;++cz0) {
        size_t ci=size_t(cx0)*nz+size_t(cz0);
        uint32_t e0=cellStart[ci], e1=cellStart[ci+1];
        for(uint32_t e=e0;e<e1;++e) {
          uint32_t t=entries[e];
          if(t>=nt) continue;
          if(float(triMaxY[t])+R < lo || float(triMinY[t])-R > hi) continue;
          uint32_t ia,ib,ic; landTri(t,ia,ib,ic);
          float a[3],b[3],c[3];
          landVert(ia,a); landVert(ib,b); landVert(ic,c);
          const float minx=std::min(a[0],std::min(b[0],c[0]));
          const float maxx=std::max(a[0],std::max(b[0],c[0]));
          const float minz=std::min(a[2],std::min(b[2],c[2]));
          const float maxz=std::max(a[2],std::max(b[2],c[2]));
          if(maxx<cx-R || minx>cx+R || maxz<cz-R || minz>cz+R) continue;
          // Cheap plane-side reject before capsuleTri's normalisation: most
          // candidates (flat ground under the feet) fail here.
          const float abx=b[0]-a[0], aby=b[1]-a[1], abz=b[2]-a[2];
          const float acx=c[0]-a[0], acy=c[1]-a[1], acz=c[2]-a[2];
          const float nx=aby*acz-abz*acy, ny=abz*acx-abx*acz, nz=abx*acy-aby*acx;
          const float nl2=nx*nx+ny*ny+nz*nz;
          if(nl2<1e-12f) continue;
          const float rdx=cx-a[0], rdz=cz-a[2];
          const float dLo=nx*rdx+ny*(lo-a[1])+nz*rdz;
          const float dHi=nx*rdx+ny*(hi-a[1])+nz*rdz;
          const float rr=R*R*nl2;
          if(((dLo>0.f && dHi>0.f)||(dLo<0.f && dHi<0.f)) && dLo*dLo>rr && dHi*dHi>rr) continue;
          if(capsuleTri(cx,cy,cz,lo,hi,R,a,b,c,landN)) {
            landHit = true;
            break;
            }
          }
        if(landHit) break;
        }
      if(landHit) break;
      }
    } // land grid block
    float objN[3]={0,0,0};
    Interactive* objVob=nullptr;
#ifdef __3DS__
    bool objHit=false;
    { OgProf _p(39); OgStage ogObjCap(25); ++gOgNpcCounters[23]; objHit=objGrid.capsule(cx,cy,cz,R,halfH,objN,&objVob); }
#else
    bool objHit=objGrid.capsule(cx,cy,cz,R,halfH,objN,&objVob);
#endif
    bool vobHit=false;
    float vobN[3]={0,0,0};
#ifdef __3DS__
    {
      OgStage ogVobCap(26); ++gOgNpcCounters[24];
      if(vobCache!=nullptr) {
        const double t0 = g3::sys::timeMs();
        vobHit=vobCache->capsule(cx,cy,cz,R,halfH,vobN);
        gOgColVobCapMs += g3::sys::timeMs() - t0;
      }
    }
#else
    if(vobCache!=nullptr)
      vobHit=vobCache->capsule(cx,cy,cz,R,halfH,vobN);
#endif
    bool any=false;
    float sumN[3]={0,0,0};
    if(landHit) { for(int k=0;k<3;++k) sumN[k]+=landN[k]; any=true; }
    if(vobHit)  { for(int k=0;k<3;++k) sumN[k]+=vobN[k];  any=true; }
    if(objHit)  { for(int k=0;k<3;++k) sumN[k]+=objN[k];  any=true; }
    if(!any) return false;
    out[0]=sumN[0]; out[1]=sumN[1]; out[2]=sumN[2];
    if(objHit && outVob!=nullptr) *outVob=objVob;
    return true;
    }

  bool rayVertical(const Tempest::Vec3& from, const Tempest::Vec3& to, const std::vector<std::string>& sectors, DynamicWorld::RayLandResult& out) {
    ensureObj();
    ensureLand();
    DynamicWorld::RayLandResult landRes;
    bool landHit = rayDownLand(from,to,sectors,landRes);
    DynamicWorld::RayLandResult vobRes;
    bool vobHit = false;
    if(vobCache!=nullptr) {
      const float f[3]={from.x,from.y,from.z};
      const float t[3]={to.x,to.y,to.z};
      PortEngine::CollisionHit hit;
      if(vobCache->rayDown(f,t,false,hit)) { hitToResult(hit,vobRes); vobHit=true; }
      }
    DynamicWorld::RayLandResult objRes;
    bool objHit = objGrid.rayDown(from,to,objRes);
    bool have=false;
    DynamicWorld::RayLandResult best;
    if(landHit) { best=landRes; have=true; }
    if(vobHit && (!have || vobRes.hitFraction<best.hitFraction)) { best=vobRes; have=true; }
    if(objHit && (!have || objRes.hitFraction<best.hitFraction)) { best=objRes; have=true; }
    if(!have) return false;
    out=best;
    return true;
    }

  float maxWaterY() const {
    if(cache!=nullptr) return cache->maxWaterY();
    return waterGrid.maxWaterY;
    }

  bool waterSurface(const Tempest::Vec3& from, float stepHeight, float& outY) {
#ifdef __3DS__
    OgStage ogWaterSurf(29);
    ++gOgNpcCounters[20];
#endif
    ensureLand();
    if(cache!=nullptr) {
      if(!cache->hasWater()) return false;
      return cache->waterSurface(from.x,from.y,from.z,stepHeight,outY);
      }
    if(!waterGrid.built)
      waterGrid.build(*srcVerts,waterMesh,minX,minZ,maxX,maxZ);
    return waterGrid.rayUp(from.x,from.y,from.z,stepHeight,outY);
    }

  int waterCrossings(const Tempest::Vec3& from, const Tempest::Vec3& to) const {
    if(cache==nullptr) return 0;
    const float f[3]={from.x,from.y,from.z};
    const float t[3]={to.x,to.y,to.z};
    return cache->rayCrossings(f,t,true);
    }

  bool raySegment(const Tempest::Vec3& from, const Tempest::Vec3& to, DynamicWorld::RayLandResult& out) const {
    if(cache==nullptr && vobCache==nullptr) return false;
#ifdef __3DS__
    auto bits = [](float v) {
      uint32_t u = 0;
      std::memcpy(&u,&v,sizeof(u));
      return u;
      };
    const uint32_t key[6] = {bits(from.x),bits(from.y),bits(from.z),
                             bits(to.x),bits(to.y),bits(to.z)};
    uint32_t h = key[0] ^ (key[1]*0x9e3779b1u) ^ (key[2]*0x85ebca77u) ^
                 (key[3]*0xc2b2ae3du) ^ (key[4]*0x27d4eb2fu) ^ (key[5]*0x165667b1u);
    const uint32_t ver = vobCache!=nullptr ? vobCache->dynamicVersion() : 0u;
    auto& slot = rayCache[h & 31u];
    if(slot.valid && slot.ver==ver && std::memcmp(slot.key,key,sizeof(key))==0) {
      if(slot.has)
        out = slot.out;
      return slot.has;
      }
    const double rt0 = g3::sys::timeMs();
    ++gOgDynRayCalls;
#endif
    const float f[3]={from.x,from.y,from.z};
    const float t[3]={to.x,to.y,to.z};
    bool have=false;
    PortEngine::CollisionHit hit;
    if(cache!=nullptr) {
#ifdef __3DS__
      const double rc0 = g3::sys::timeMs();
#endif
      if(cache->ray(f,t,false,hit)) {
        hitToResult(hit,out);
        have=true;
        }
#ifdef __3DS__
      gOgDynRayCacheMs += g3::sys::timeMs() - rc0;
#endif
      }
    if(vobCache!=nullptr) {
      PortEngine::CollisionHit vh;
#ifdef __3DS__
      const double rv0 = g3::sys::timeMs();
#endif
      if(vobCache->ray(f,t,false,vh) && (!have || vh.hitFraction<out.hitFraction)) {
        hitToResult(vh,out);
        have=true;
        }
#ifdef __3DS__
      gOgDynRayVobMs += g3::sys::timeMs() - rv0;
#endif
      }
#ifdef __3DS__
    gOgDynRayMs += g3::sys::timeMs() - rt0;
    std::memcpy(slot.key,key,sizeof(key));
    slot.ver   = ver;
    slot.has   = have;
    slot.valid = true;
    if(have)
      slot.out = out;
#endif
    return have;
    }

  bool rayBlocked(const Tempest::Vec3& from, const Tempest::Vec3& to) const {
    if(cache==nullptr && vobCache==nullptr) return false;
#ifdef __3DS__
    auto bits = [](float v) {
      uint32_t u = 0;
      std::memcpy(&u,&v,sizeof(u));
      return u;
      };
    const uint32_t key[6] = {bits(from.x),bits(from.y),bits(from.z),
                             bits(to.x),bits(to.y),bits(to.z)};
    uint32_t h = key[0] ^ (key[1]*0x9e3779b1u) ^ (key[2]*0x85ebca77u) ^
                 (key[3]*0xc2b2ae3du) ^ (key[4]*0x27d4eb2fu) ^ (key[5]*0x165667b1u);
    const uint32_t ver = vobCache!=nullptr ? vobCache->dynamicVersion() : 0u;
    auto& slot = blockedCache[h & 31u];
    if(slot.valid && slot.ver==ver && std::memcmp(slot.key,key,sizeof(key))==0)
      return slot.has;
#endif
    const float f[3]={from.x,from.y,from.z};
    const float t[3]={to.x,to.y,to.z};
    bool have=false;
    PortEngine::CollisionHit hit;
    if(cache!=nullptr && cache->ray(f,t,false,hit))
      have=true;
    else if(vobCache!=nullptr && vobCache->ray(f,t,false,hit))
      have=true;
#ifdef __3DS__
    std::memcpy(slot.key,key,sizeof(key));
    slot.ver   = ver;
    slot.has   = have;
    slot.valid = true;
#endif
    return have;
    }

  bool rayDown(const Tempest::Vec3& from, const Tempest::Vec3& to, const std::vector<std::string>& sectors, DynamicWorld::RayLandResult& out,
               bool /*terrainFirst*/ = false) {
#ifdef __3DS__
    OgStage ogRayDown(28);
    ++gOgNpcCounters[25];
#endif
    ensureObj();
    ensureLand();
    DynamicWorld::RayLandResult landRes;
#ifdef __3DS__
    const double td0 = g3::sys::timeMs();
#endif
    bool landHit = rayDownLand(from,to,sectors,landRes);
#ifdef __3DS__
    gOgColRayDownCacheMs += g3::sys::timeMs() - td0;
#endif
    // Query every layer even when the terrain is close below the feet: a low
    // static object (table, dock edge) or mover can still be the nearest hit.
    DynamicWorld::RayLandResult vobRes;
    bool vobHit=false;
    if(vobCache!=nullptr) {
      const float f[3]={from.x,from.y,from.z};
      const float t[3]={to.x,to.y,to.z};
      PortEngine::CollisionHit hit;
#ifdef __3DS__
      const double tv0 = g3::sys::timeMs();
#endif
      if(vobCache->rayDown(f,t,false,hit)) { hitToResult(hit,vobRes); vobHit=true; }
#ifdef __3DS__
      gOgColRayDownVobMs += g3::sys::timeMs() - tv0;
#endif
      }
    DynamicWorld::RayLandResult objRes;
#ifdef __3DS__
    const double to0 = g3::sys::timeMs();
#endif
    bool objHit = objGrid.rayDown(from,to,objRes);
#ifdef __3DS__
    gOgColRayDownObjMs += g3::sys::timeMs() - to0;
#endif
    bool have=false;
    DynamicWorld::RayLandResult best;
    if(landHit) { best=landRes; have=true; }
    if(vobHit && (!have || vobRes.hitFraction<best.hitFraction)) { best=vobRes; have=true; }
    if(objHit && (!have || objRes.hitFraction<best.hitFraction)) { best=objRes; have=true; }
    if(!have) return false;
    out=best;
    return true;
    }
  bool rayDownTerrainFirst(const Tempest::Vec3& from, const Tempest::Vec3& to, const std::vector<std::string>& sectors,
                           DynamicWorld::RayLandResult& out) {
    return rayDown(from,to,sectors,out,true);
    }

  bool rayDownLand(const Tempest::Vec3& from, const Tempest::Vec3& to, const std::vector<std::string>& sectors, DynamicWorld::RayLandResult& out) const {
    if(cache!=nullptr) {
      const float f[3]={from.x,from.y,from.z};
      const float t[3]={to.x,to.y,to.z};
      PortEngine::CollisionHit hit;
      if(!cache->rayDown(f,t,false,hit)) return false;
      hitToResult(hit,out);
      return true;
      }
    if(nx<=0 || nz<=0 || entries.empty()) return false;
    int cx=cellCoordX(from.x), cz=cellCoordZ(from.z);
    if(cx<0||cz<0||cx>=nx||cz>=nz) return false;
    size_t ci=size_t(cx)*nz+size_t(cz);
    uint32_t e0=cellStart[ci], e1=cellStart[ci+1];
    if(e0==e1) return false;
    bool found=false;
    const float fy=from.y, ty=to.y;
    const bool up = ty>fy;
    const float yLo = up ? fy : ty;
    const float yHi = up ? ty : fy;
    float bestY= up ? std::numeric_limits<float>::infinity() : -std::numeric_limits<float>::infinity();
    float bn[3]={0,1,0};
    uint32_t btri=0;
    const float dx=from.x, dz=from.z;
    for(uint32_t e=e0;e<e1;++e) {
      uint32_t t=entries[e];
      if(t>=triCount) continue;
      const int16_t tymin=triMinY.empty() ? -32000 : triMinY[t];
      const int16_t tymax=triMaxY.empty() ?  32000 : triMaxY[t];
      if(float(tymin)>yHi || float(tymax)<yLo) continue;
      uint32_t ia,ib,ic; landTri(t,ia,ib,ic);
      float a[3],b[3],c[3];
      landVert(ia,a); landVert(ib,b); landVert(ic,c);
      float ab[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
      float ac[3]={c[0]-a[0],c[1]-a[1],c[2]-a[2]};
      float n[3]; vcross(ab,ac,n);
      if(std::fabs(n[1])<1e-9f) continue;
      float y = a[1] - (n[0]*(dx-a[0])+n[2]*(dz-a[2]))/n[1];
      if(y>yHi || y<yLo) continue;
      if(up ? y>=bestY : y<=bestY) continue;
      float da=n[0]*(dx-a[0])+n[1]*(fy-a[1])+n[2]*(dz-a[2]);
      if(da<=0.f) continue;
      const float p[3]={dx,y,dz};
      float a0[3]={a[0]-p[0],a[1]-p[1],a[2]-p[2]};
      float b0[3]={b[0]-p[0],b[1]-p[1],b[2]-p[2]};
      float c0[3]={c[0]-p[0],c[1]-p[1],c[2]-p[2]};
      float cp0[3],cp1[3],cp2[3];
      vcross(a0,b0,cp0); vcross(b0,c0,cp1); vcross(c0,a0,cp2);
      float nl2=vdot(n,n);
      float tol=-1e-4f*nl2;
      if(vdot(cp0,n)<tol || vdot(cp1,n)<tol || vdot(cp2,n)<tol) continue;
      bestY=y; bn[0]=n[0]; bn[1]=n[1]; bn[2]=n[2]; btri=t; found=true;
      }
    if(!found) return false;
    float inv=1.f/std::sqrt(vdot(bn,bn));
    out.v={dx,bestY,dz};
    out.surfaceNormal={bn[0]*inv,bn[1]*inv,bn[2]*inv};
    out.n=out.surfaceNormal;
    zenkit::MaterialGroup mat=zenkit::MaterialGroup::UNDEFINED;
    const char* sec=nullptr;
    landInfo(btri,mat,sec);
    out.mat=mat;
    out.hasCol=true;
    out.movable=false;
    out.hitFraction=(ty!=fy)?(fy-bestY)/(fy-ty):0.f;
    out.sector=sec;
    out.vob=nullptr; out.uptr=nullptr;
    return true;
    }
};
#endif


static DynamicWorld::RayLandResult toResult(btCollisionWorld::ClosestRayResultCallback& cb, const Tempest::Vec3& to, zenkit::MaterialGroup matId, const char* sector) {
  DynamicWorld::RayLandResult ret = {};
  ret.hasCol      = cb.hasHit();
  ret.v           = to;
  ret.hitFraction = cb.m_closestHitFraction;

  if(!cb.hasHit()) {
    ret.v.y = -std::numeric_limits<float>::infinity();
    return ret;
    }
  if(cb.m_collisionObject==nullptr) {
    ret.v = CollisionWorld::toCentimeters(cb.m_hitPointWorld);
    return ret;
    }

  const auto colCat = DynamicWorld::Category(cb.m_collisionObject->getUserIndex());
  ret.surfaceNormal = {cb.m_hitNormalWorld.x(), cb.m_hitNormalWorld.y(), cb.m_hitNormalWorld.z()};
  if(colCat==DynamicWorld::C_Landscape) {
    ret.n = ret.surfaceNormal;
    }
  else if(colCat==DynamicWorld::C_Object || colCat==DynamicWorld::C_Movable) {
    // ignore normal, for sake of sliding
    }
  ret.v      = CollisionWorld::toCentimeters(cb.m_hitPointWorld);
  ret.mat    = matId;
  ret.sector = sector;
  if(cb.m_collisionObject->getUserIndex2()==DynamicWorld::P_Editor) {
    ret.uptr = cb.m_collisionObject->getUserPointer();
    }
  else if(colCat==DynamicWorld::C_Object || colCat==DynamicWorld::C_Movable) {
    ret.vob = reinterpret_cast<Interactive*>(cb.m_collisionObject->getUserPointer());
    }
  ret.movable = (colCat == DynamicWorld::C_Movable);
  return ret;
  }

struct DynamicWorld::HumShape:btCapsuleShape {
  //NOTE: total height is height+2*radius
  HumShape(btScalar radius, btScalar height):btCapsuleShape(CollisionWorld::toMeters(radius),
                                                            CollisionWorld::toMeters(height)) {}

  // "human" object mush have identyty scale/rotation matrix. Only translation allowed.
  void getAabb(const btTransform& t, btVector3& aabbMin, btVector3& aabbMax) const override {
    const btScalar rad = getRadius();
    btVector3      extent(rad,rad,rad);
    extent[m_upAxis]  = getHalfHeight() + rad;
    btVector3  center = t.getOrigin();

    aabbMin = center - extent;
    aabbMax = center + extent;
    }
  };

struct DynamicWorld::NpcBody : btRigidBody {
  NpcBody(btCollisionShape* shape):btRigidBody(0,nullptr,shape){}
  ~NpcBody() { delete m_collisionShape; }

  Tempest::Vec3 pos      = {};
  float         h        = 0;
  float         gPadd    = 0.f;
  float         stepSz   = 0.f;
  bool          enable   = true;
  size_t        frozen   = size_t(-1);
  uint64_t      lastMove = 0;

  // relevant for npc-to-npc collison
  float         angle    = 0;
  Tempest::Vec3 bboxCen  = {};
  Tempest::Vec3 bboxSize = {};
  float         maxRXZ   = 0;
  float         maxRY    = 0;

  float         maxR     = 0;

  // spatial grid links (body list only, updated with final moves)
  uint32_t      bodyOrder = 0;
  int32_t       gridCX    = 0;
  int32_t       gridCZ    = 0;
  NpcBody*      gridPrev  = nullptr;
  NpcBody*      gridNext  = nullptr;
  bool          inGrid    = false;

  Tempest::Vec3 offsetCenter(float c, float s) const {
    auto off = bboxCen;
    return Tempest::Vec3(off.x*c - off.z*s,
                         off.y,
                         off.x*s + off.z*c);
    }

  float ellipsoidRadius(Tempest::Vec3 dir, float c, float s) const {
    s = -s; // need to cancel object rotation

    Tempest::Vec3 radius = bboxSize;
    dir = Tempest::Vec3(dir.x*c - dir.z*s,
                        dir.y,
                        dir.x*s + dir.z*c);
    return (dir * radius).length();
    }

  Npc* toNpc() {
    return reinterpret_cast<Npc*>(getUserPointer());
    }

  auto groundOffset() const {
    const float extPadding = 15.f; // Khorinis port hack
    return h*0.5f + gPadd*0.5f + extPadding;
    }

  auto centerPosition() const {
    float padd = groundOffset();
    return Tempest::Vec3(pos.x, pos.y+padd, pos.z);
    }

  void setPosition(const Tempest::Vec3& p) {
    pos = p;

    auto m = p + Tempest::Vec3(0,groundOffset(),0);
    btTransform trans;
    trans.setIdentity();
    trans.setOrigin(CollisionWorld::toMeters(m));
    setWorldTransform(trans);
    }
  };

struct DynamicWorld::NpcBodyList final {
  struct Record final {
    NpcBody* body = nullptr;
    float    x    = 0.f;
    };

  static constexpr int32_t  GRID_CELL    = 128;
  static constexpr uint32_t GRID_BUCKETS = 1024;

  NpcBodyList(DynamicWorld& wrld):wrld(wrld){
    body  .reserve(1024);
    frozen.reserve(1024);
    }

  NpcBody* create(const Tempest::Vec3 &min, const Tempest::Vec3 &max) {
    auto  size    = max - min;
    float radius  = std::min(size.y*0.5f, std::min(size.x, size.z))*0.5f; // npc-to-landscape collision size
    float height  = size.y;

    // ghostPadding = 90;
    float ghostPadding = height*0.5f;
    float cHeight      = std::max(height-2.f*radius-ghostPadding, 0.f);

    //NOTE: it seem vanilla uses elipsoids at some point, at least for npc-2-npc collisions
    btCollisionShape* shape = new HumShape(radius, cHeight);
    //btCollisionShape* shape = new btCylinderShape(CollisionWorld::toMeters(Tempest::Vec3(radius, height*0.5f, radius)));
    //btCollisionShape* shape = new btCapsuleShape(CollisionWorld::toMeters(radius), CollisionWorld::toMeters(height));
    NpcBody*          obj   = new NpcBody(shape);

    btTransform trans;
    trans.setIdentity();
    obj->setWorldTransform(trans);
    obj->setUserIndex(C_Ghost);
    obj->setCollisionFlags(btCollisionObject::CF_NO_CONTACT_RESPONSE);

    obj->h      = height;
    obj->gPadd  = ghostPadding;

    obj->bboxCen  = (max+min)*0.5f;
    obj->bboxSize = (max-min)*0.5f;

    // safe tunneling size
    obj->stepSz   = radius;
    obj->stepSz   = std::min(obj->stepSz, std::abs(max.x));
    obj->stepSz   = std::min(obj->stepSz, std::abs(min.x));
    obj->stepSz   = std::min(obj->stepSz, std::abs(max.z));
    obj->stepSz   = std::min(obj->stepSz, std::abs(min.z));

    // searchable radius, where we use logica-position(obj->pos), instead of physical center
    obj->maxRXZ   = std::max(obj->maxRXZ, std::abs(max.x));
    obj->maxRXZ   = std::max(obj->maxRXZ, std::abs(min.x));
    obj->maxRXZ   = std::max(obj->maxRXZ, std::abs(max.z));
    obj->maxRXZ   = std::max(obj->maxRXZ, std::abs(min.z));
    obj->maxRY    = std::max(obj->maxRY,  std::abs(max.y));
    obj->maxRY    = std::max(obj->maxRY,  std::abs(min.y));

    maxRXZ = std::max(maxRXZ, obj->maxRXZ);
    maxRY  = std::max(maxRY,  obj->maxRY);

    obj->maxR = std::max(obj->maxRXZ, obj->maxRY);

    add(obj);
    return obj;
    }

  static int32_t gridCoord(float v) {
    return int32_t(g3dsFloorI(v / float(GRID_CELL)));
    }

  static uint32_t gridBucket(int32_t cx, int32_t cz) {
    uint32_t h = uint32_t(cx)*73856093u ^ uint32_t(cz)*19349663u;
    return h & (GRID_BUCKETS-1u);
    }

  void gridInsert(NpcBody& b) {
    if(b.inGrid)
      gridRemove(b);
    b.gridCX = gridCoord(b.pos.x);
    b.gridCZ = gridCoord(b.pos.z);
    const uint32_t bi = gridBucket(b.gridCX,b.gridCZ);
    b.gridPrev = nullptr;
    b.gridNext = gridHead[bi];
    if(b.gridNext!=nullptr)
      b.gridNext->gridPrev = &b;
    gridHead[bi] = &b;
    b.inGrid = true;
    ++gridCount;
    }

  void gridRemove(NpcBody& b) {
    if(!b.inGrid)
      return;
    const uint32_t bi = gridBucket(b.gridCX,b.gridCZ);
    if(b.gridPrev!=nullptr)
      b.gridPrev->gridNext = b.gridNext; else
    if(gridHead[bi]==&b)
      gridHead[bi] = b.gridNext;
    if(b.gridNext!=nullptr)
      b.gridNext->gridPrev = b.gridPrev;
    b.gridPrev = nullptr;
    b.gridNext = nullptr;
    b.inGrid   = false;
    --gridCount;
    }

  void gridRebuild() {
    for(auto& h:gridHead)
      h = nullptr;
    for(auto& r:body)
      if(r.body!=nullptr) {
        r.body->inGrid   = false;
        r.body->gridPrev = nullptr;
        r.body->gridNext = nullptr;
        }
    for(auto& r:frozen)
      if(r.body!=nullptr) {
        r.body->inGrid   = false;
        r.body->gridPrev = nullptr;
        r.body->gridNext = nullptr;
        }
    gridCount = 0;
    for(size_t i=0;i<body.size();++i) {
      if(body[i].body==nullptr)
        continue;
      body[i].body->bodyOrder = uint32_t(i);
      gridInsert(*body[i].body);
      }
    }

  void add(NpcBody* b){
    Record r;
    r.body = b;
    r.x    = b->pos.x;
    body.push_back(r);
    b->bodyOrder = uint32_t(body.size()-1);
    gridInsert(*b);
    gridDirty = true;
    }

  bool del(void* b) {
    if(del(b,body,false))
      return true;
    if(del(b,frozen,true))
      return true;
    return false;
    }

  bool del(void* b, std::vector<Record>& arr, bool preserveOrder) {
    for(size_t i=0;i<arr.size();++i){
      if(arr[i].body!=b)
        continue;
      if(preserveOrder) {
        arr.erase(arr.begin()+ptrdiff_t(i));
        frozenDirty = true;
        } else {
        auto* nb = arr[i].body;
        if(nb!=nullptr)
          gridRemove(*nb);
        arr[i]=arr.back();
        arr.pop_back();
        if(i<arr.size() && arr[i].body!=nullptr)
          arr[i].body->bodyOrder = uint32_t(i);
        gridDirty = true;
        }
      return true;
      }
    return false;
    }

  void onMove(NpcBody& n){
    if(n.frozen==size_t(-1)) {
      if(n.inGrid) {
        const int32_t cx = gridCoord(n.pos.x);
        const int32_t cz = gridCoord(n.pos.z);
        if(cx!=n.gridCX || cz!=n.gridCZ) {
          gridRemove(n);
          gridInsert(n);
          }
        }
      n.lastMove = tick;
      return;
      }

    auto&       fr = frozen[n.frozen];
    const float x  = fr.x;
    if((n.frozen==0 || frozen[n.frozen-1].x<x) &&
       (n.frozen+1==frozen.size() || x<frozen[n.frozen+1].x)) {
      // still ordered
      fr.x = fr.body->pos.x;
      return;
      }

    fr.body = nullptr;
    ++frozenNulls;

    Record r;
    r.body = &n;
    body.push_back(r);
    n.bodyOrder = uint32_t(body.size()-1);
    gridInsert(n);

    n.lastMove = tick;
    n.frozen   = size_t(-1);
    frozenDirty = true;
    gridDirty   = true;
    }

  float raySphereTest(const Tempest::Vec3& origin, const Tempest::Vec3& dir, const Tempest::Vec3& sphere, float R) const {
    auto oc = origin - sphere;

    // Quadratic coefficients for (ray.origin + t*ray.direction - center)^2 = radius^2
    float a = 1.f; // Always 1 if direction is normalized
    float b = 2.0f * Tempest::Vec3::dotProduct(oc, dir);
    float c = Tempest::Vec3::dotProduct(oc,oc) - R*R;

    float discriminant = b * b - 4 * a * c;
    if(discriminant < 0)
      return -1;
    // Find the nearest intersection point (smallest positive t)
    float t0 = (-b - std::sqrt(discriminant)) / (2.0f * a);
    float t1 = (-b + std::sqrt(discriminant)) / (2.0f * a);

    if(t0 > 0)
      return t0;
    if(t1 > 0)
      return t1;
    return -1; // Intersection is behind the ray
    }

  float rayEllipseTest(const Tempest::Vec3& origin, const Tempest::Vec3& dir, const Tempest::Vec3& cen, const Tempest::Vec3& size) const {
    if(size.x<=0.001f || size.y<=0.001f || size.z<=0.001f)
      return -1.f;

    auto  ori = origin - cen;
    auto  oc  = Tempest::Vec3(ori.x/size.x, ori.y/size.y, ori.z/size.z);
    auto  dx  = Tempest::Vec3(dir.x/size.x, dir.y/size.y, dir.z/size.z);
    auto  ndx = Tempest::Vec3::normalize(dx);

    float t   = raySphereTest(oc, ndx, Tempest::Vec3(0.f), 1.f);
    if(t<=0)
      return t;

    auto hit = (ndx*t);
    hit.x *= size.x;
    hit.y *= size.y;
    hit.z *= size.z;

    return hit.length();
    }

  bool rayTest(NpcBody& npc, const Tempest::Vec3& s, const Tempest::Vec3& dir, float tMax, float extR, float& proj) {
    if(!npc.enable)
      return false;

    if(raySphereTest(s, dir, npc.pos, npc.maxR+extR)<0.f)
      return false;

    const float acos = std::cos(npc.angle), asin = std::sin(npc.angle);
    const auto  pos  = npc.pos + npc.offsetCenter(acos, asin);

    static float multiplyer = 2; // to address overly small bboxes
    const float t = rayEllipseTest(s, dir, pos, npc.bboxSize*multiplyer+extR);
    if(t<0.f || t>=tMax)
      return false;
    proj = t;
    return true;
    }

  auto rayTest(const Tempest::Vec3& s, const Tempest::Vec3& e, float extR, const Npc* except) {
    NpcBody* ret     = nullptr;
    auto     dir     = Tempest::Vec3::normalize(e-s);
    auto     tMax    = (e-s).length();
    float    tHit    = tMax;

    for(auto i:body) {
      float proj = 0;
      if(i.body->toNpc()!=except && rayTest(*i.body, s, dir, tMax, extR, proj)) {
        if(proj<tHit) {
          ret  = i.body;
          tHit = proj;
          }
        }
      }
    for(auto i:frozen) {
      float proj = 0;
      if(i.body!=nullptr && i.body->toNpc()!=except && rayTest(*i.body, s, dir, tMax, extR, proj)) {
        if(proj<tHit) {
          ret  = i.body;
          tHit = proj;
          }
        }
      }
    return ret;
    }

  bool hasCollision(const DynamicWorld::NpcItem& obj, Tempest::Vec3& normal, Npc*& npc, float& colDepth) {
#ifdef __3DS__
    OgStage ogNpcCol(22);
    ++gOgNpcCounters[21];
#endif
    static bool disable=false;
    if(disable)
      return false;

    const NpcBody* pn = obj.obj;
    if(pn==nullptr)
      return false;

    const NpcBody& n = *pn;
    if(hasCollision(n,frozen,normal,npc,colDepth,true))
      return true;
    return hasCollision(n,body,normal,npc,colDepth,false);
    }

  bool hasCollision(const NpcBody& n, const std::vector<Record>& arr, Tempest::Vec3& normal, Npc*& npc, float& colDepth, bool sorted) const {
    auto l = arr.begin();
    auto r = arr.end();

    if(sorted) {
      const float dX = maxRXZ + n.maxRXZ;
      l = std::lower_bound(arr.begin(),arr.end(),n.pos.x-dX,[](const Record& b,float x){ return b.x<x; });
      r = std::upper_bound(arr.begin(),arr.end(),n.pos.x+dX,[](float x,const Record& b){ return x<b.x; });
      }
    else if(&arr==&body) {
      if(std::distance(l,r)<=1)
        return false;
      const float R = maxRXZ + n.maxRXZ + 1.f;
      const int32_t cx0 = gridCoord(n.pos.x - R);
      const int32_t cx1 = gridCoord(n.pos.x + R);
      const int32_t cz0 = gridCoord(n.pos.z - R);
      const int32_t cz1 = gridCoord(n.pos.z + R);
      const int64_t nxCells = int64_t(cx1) - int64_t(cx0) + 1;
      const int64_t nzCells = int64_t(cz1) - int64_t(cz0) + 1;
      bool overflow = (gridCount!=uint32_t(body.size()) || nxCells<=0 || nzCells<=0 || nxCells*nzCells>256);
      NpcBody* cand[64];
      uint32_t cnt = 0;
      if(!overflow) {
        for(int32_t cx=cx0; cx<=cx1 && !overflow; ++cx) {
          for(int32_t cz=cz0; cz<=cz1; ++cz) {
            const uint32_t bi = gridBucket(cx,cz);
            for(NpcBody* b=gridHead[bi]; b!=nullptr; b=b->gridNext) {
              if(!b->inGrid || b->gridCX!=cx || b->gridCZ!=cz)
                continue;
              if(!b->enable)
                continue;
              if(cnt>=64) {
                overflow = true;
                break;
                }
              cand[cnt++] = b;
              }
            if(overflow)
              break;
            }
          }
        }
      if(!overflow) {
        std::sort(cand,cand+cnt,[](const NpcBody* a,const NpcBody* b){
          return a->bodyOrder < b->bodyOrder;
          });
        bool ret=false;
        for(uint32_t i=0;i<cnt;++i) {
          if(hasCollision(n,*cand[i],normal,colDepth)) {
            npc = cand[i]->toNpc();
            ret = true;
            }
          }
        return ret;
        }
      bool ret=false;
      for(auto it=l; it!=r; ++it) {
        auto& v = (*it);
        if(v.body!=nullptr && v.body->enable && hasCollision(n,*v.body,normal,colDepth)) {
          npc = v.body->toNpc();
          ret = true;
          }
        }
      return ret;
      }

    const auto dist = std::distance(l,r);
    if(dist<=1)
      return false;

    bool ret=false;
    for(;l!=r;++l){
      auto& v = (*l);
      if(v.body!=nullptr && v.body->enable && hasCollision(n,*v.body,normal,colDepth)) {
        npc = v.body->toNpc();
        ret = true;
        }
      }
    return ret;
    }

  bool hasCollision(const NpcBody& a, const NpcBody& b, Tempest::Vec3& normal, float& colDepth) const {
    const float objMaxRXZ = a.maxRXZ + b.maxRXZ;
    const float objMaxRY  = a.maxRY  + b.maxRY;

    if((Tempest::Vec2(a.pos.x,a.pos.z)-Tempest::Vec2(b.pos.x,b.pos.z)).quadLength() > objMaxRXZ*objMaxRXZ)
      return false;

    if(std::abs(a.pos.y-b.pos.y) > objMaxRY)
      return false;

    if(&a==&b)
      return false;

    const float acos = std::cos(a.angle), asin = std::sin(a.angle);
    const float bcos = std::cos(b.angle), bsin = std::sin(b.angle);

    const auto  apos = a.pos + a.offsetCenter(acos, asin);
    const auto  bpos = b.pos + b.offsetCenter(bcos, bsin);
    const auto  dir  = bpos - apos;

    auto dlen = dir.length();
    auto ndir = dlen==0 ? Tempest::Vec3(1,0,0) : Tempest::Vec3::normalize(dir);
    const float rA = a.ellipsoidRadius( ndir, acos, asin);
    const float rB = b.ellipsoidRadius(-ndir, bcos, bsin);

    if(dlen < rA + rB) {
      float depth = (rA + rB - dlen)*0.5f;
      colDepth = std::max(colDepth, depth);
      normal -= ndir*depth;
      return true;
      }
    return false;
    }

  void adjustSort() {
    std::sort(frozen.begin(),frozen.end(),[](Record& a,Record& b){
      return a.x < b.x;
      });
    for(size_t i=0; i<frozen.size(); ++i)
      frozen[i].body->frozen = i;
    }

  void tickAabbs() {
    size_t appended = 0;
    for(size_t i=0;i<body.size();) {
      if(body[i].body->lastMove!=tick){
        auto b = body[i];
        body[i]=body.back();
        body.pop_back();

        b.x = b.body->pos.x;
        frozen.push_back(b);
        ++appended;
        frozenDirty = true;
        gridDirty   = true;
        } else {
        ++i;
        }
      }

    bool compacted = false;
    if(frozenNulls != 0) {
      size_t w = 0;
      for(size_t i=0;i<frozen.size();++i) {
        if(frozen[i].body==nullptr) continue;
        if(w!=i) frozen[w]=frozen[i];
        ++w;
        }
      frozen.resize(w);
      frozenNulls = 0;
      frozenDirty = true;
      compacted   = true;
      gridDirty   = true;
      }

    if(appended > 0) {
      // frozen was sorted before this tick; removals above preserved that
      // order, so only the appended tail needs sorting and merging.
      const size_t mid = frozen.size() - appended;
      if(appended > 1)
        std::sort(frozen.begin()+ptrdiff_t(mid),frozen.end(),[](const Record& a,const Record& b){
          return a.x < b.x;
          });
      if(mid > 0) {
        frozenScratch.clear();
        if(frozenScratch.capacity() < frozen.size())
          frozenScratch.reserve(frozen.size());
        size_t a = 0, b = mid;
        const size_t n = frozen.size();
        while(a < mid && b < n) {
          if(frozen[b].x < frozen[a].x) frozenScratch.push_back(frozen[b++]);
          else                          frozenScratch.push_back(frozen[a++]);
          }
        while(a < mid) frozenScratch.push_back(frozen[a++]);
        while(b < n)   frozenScratch.push_back(frozen[b++]);
        frozen.swap(frozenScratch);
        }
      frozenDirty = true;
      }
    if(frozenDirty) {
      for(size_t i=0; i<frozen.size(); ++i)
        frozen[i].body->frozen = i;
      frozenDirty = false;
      }
    if(gridDirty) {
      gridRebuild();
      gridDirty = false;
      }
    tick++;
    }

  DynamicWorld&         wrld;
  std::vector<Record>   body, frozen, frozenScratch;

  uint64_t              tick   = 0;
  float                 maxRXZ = 0;
  float                 maxRY  = 0;
  NpcBody*              gridHead[GRID_BUCKETS] = {};
  uint32_t              gridCount = 0;
  bool                  frozenDirty = false;
  bool                  gridDirty   = false;
  uint32_t              frozenNulls = 0;
  };

struct DynamicWorld::BulletsList final {
  BulletsList(DynamicWorld& wrld):wrld(wrld){
    }

  BulletBody* add(BulletCallback* cb) {
    BulletBody b(&wrld,cb);
    body.push_front(std::move(b));
    return &body.front();
    }

  void del(BulletBody* b) {
    for(auto i=body.begin(), e=body.end();i!=e;++i){
      if(&(*i)==b) {
        body.erase(i);
        return;
        }
      }
    }

  void tick(uint64_t dt) {
    for(auto& i:body) {
      wrld.moveBullet(i,i.dir,dt);
      if(i.cb!=nullptr)
        i.cb->onMove();
      }
    }

  void onMoveNpc(NpcBody& npc, NpcBodyList& list){
    for(auto& i:body) {
      float proj = 0;
      auto  dp = i.pos - i.lastPos; // move is symetrical: move of npc and move of projectile is the same
      if(i.cb!=nullptr && list.rayTest(npc, i.pos, Tempest::Vec3::normalize(dp), dp.length(), i.tgRange, proj)) {
        if(i.cb->onCollide(*npc.toNpc()))
          i.cb->onStop();
        }
      }
    }

  std::list<BulletBody> body;
  DynamicWorld&         wrld;
  };

struct DynamicWorld::BBoxList final {
  BBoxList(DynamicWorld& wrld):wrld(wrld){
    }

  void add(BBoxBody* b) {
    body.emplace_back(b);
    }

  void del(BBoxBody* b) {
    for(auto i=body.begin(), e=body.end();i!=e;++i){
      if(*i==b) {
        body.erase(i);
        return;
        }
      }
    }

  BBoxBody* rayTest(const btVector3& s, const btVector3& e) {
    struct CallBack:btCollisionWorld::ClosestRayResultCallback {
      using ClosestRayResultCallback::ClosestRayResultCallback;
      };
    CallBack callback{s,e};

    btTransform rayFromTrans,rayToTrans;
    rayFromTrans.setIdentity();
    rayFromTrans.setOrigin(s);
    rayToTrans.setIdentity();
    rayToTrans.setOrigin(e);
    for(auto& i:body)
      if(rayTestSingle(rayFromTrans, rayToTrans, *i, callback))
        return i;
    return nullptr;
    }

  bool rayTestSingle(const btTransform& s,
                     const btTransform& e, BBoxBody& npc,
                     btCollisionWorld::RayResultCallback& callback){
    wrld.world->rayTestSingle(s, e, npc.obj,
                              npc.shape,
                              npc.obj->getWorldTransform(),
                              callback);
    return callback.hasHit();
    }

  std::vector<BBoxBody*> body;
  DynamicWorld&          wrld;
  };

#ifdef __3DS__
DynamicWorld::DynamicWorld(World* owner, const zenkit::Mesh& worldMesh)
  : DynamicWorld(owner, worldMesh, nullptr, nullptr) {}

DynamicWorld::DynamicWorld(World* owner, const zenkit::Mesh& worldMesh,
                           std::unique_ptr<PortEngine::WorldCollisionCache> cache,
                           std::unique_ptr<PortEngine::StaticVobCollision> vob) {
  collisionCache = std::move(cache);
  vobCollision = std::move(vob);
#else
DynamicWorld::DynamicWorld(World* owner, const zenkit::Mesh& worldMesh) {
#endif
  world.reset(new CollisionWorld());

  btVector3 bbox[2] = {btVector3(0,0,0), btVector3(0,0,0)};
#ifdef __3DS__
  if(collisionCache != nullptr) {
    const float* mn = collisionCache->bbMin();
    const float* mx = collisionCache->bbMax();
    bbox[0] = btVector3(mn[0]*0.01f,mn[1]*0.01f,mn[2]*0.01f);
    bbox[1] = btVector3(mx[0]*0.01f,mx[1]*0.01f,mx[2]*0.01f);
    void* lgMem=linearAlloc(sizeof(LandGrid3ds));
    landGrid=(lgMem!=nullptr) ? new(lgMem) LandGrid3ds() : nullptr;
    if(landGrid!=nullptr) {
      landGrid->cache=collisionCache.get();
      landGrid->vobCache=vobCollision.get();
      landGrid->minX=mn[0]; landGrid->maxX=mx[0];
      landGrid->minZ=mn[2]; landGrid->maxZ=mx[2];
      }
    } else
#endif
  {
  PackedMesh pkg(worldMesh,PackedMesh::PK_Physic);
  sectors.resize(pkg.subMeshes.size());
  for(size_t i=0;i<sectors.size();++i)
    sectors[i] = pkg.subMeshes[i].material.name;

  landVbo.resize(pkg.vertices.size());
  for(size_t i=0;i<pkg.vertices.size();++i) {
    auto v = pkg.vertices[i];
    landVbo[i] = CollisionWorld::toMeters(Tempest::Vec3(v.pos[0],v.pos[1],v.pos[2]));
    }

  landMesh .reset(new PhysicVbo(&landVbo));
  waterMesh.reset(new PhysicVbo(&landVbo));

  for(size_t i=0;i<pkg.subMeshes.size();++i) {
    auto& sm = pkg.subMeshes[i];
    if(!sm.material.disable_collision && sm.iboLength>0) {
      if(sm.material.group==zenkit::MaterialGroup::WATER) {
        waterMesh->addIndex(pkg.indices,sm.iboOffset,sm.iboLength,sm.material.group);
        } else {
        landMesh ->addIndex(pkg.indices,sm.iboOffset,sm.iboLength,sm.material.group,sectors[i].c_str());
        }
      }
    }
#ifdef __3DS__
  void* lgMem=linearAlloc(sizeof(LandGrid3ds));
  landGrid = (lgMem!=nullptr) ? new(lgMem) LandGrid3ds() : nullptr;
  if(landGrid!=nullptr)
    landGrid->build(pkg,landVbo,landMesh.get(),waterMesh.get());
#endif
  }

  if(landMesh!=nullptr && !landMesh->isEmpty()) {
    Tempest::Matrix4x4 mt;
    mt.identity();
    landShape.reset(new btMultimaterialTriangleMeshShape(landMesh.get(),landMesh->useQuantization(),true));
    landBody = world->addCollisionBody(*landShape,mt,DynamicWorld::materialFriction(zenkit::MaterialGroup::NONE));
    landBody->setUserIndex(C_Landscape);

    btVector3 b[2] = {btVector3(0,0,0), btVector3(0,0,0)};
    landBody->getAabb(b[0],b[1]);
    bbox[0].setMin(b[0]);
    bbox[1].setMax(b[1]);
    }

  if(waterMesh!=nullptr && !waterMesh->isEmpty()) {
    Tempest::Matrix4x4 mt;
    mt.identity();
    waterShape.reset(new btMultimaterialTriangleMeshShape(waterMesh.get(),waterMesh->useQuantization(),true));
    waterBody = world->addCollisionBody(*waterShape,mt,0);
    waterBody->setUserIndex(C_Water);
    waterBody->setCollisionFlags(btCollisionObject::CF_STATIC_OBJECT | btCollisionObject::CF_NO_CONTACT_RESPONSE);
    // waterBody->setCollisionFlags(btCollisionObject::CO_HF_FLUID);

    btVector3 b[2] = {btVector3(0,0,0), btVector3(0,0,0)};
    landBody->getAabb(b[0],b[1]);
    bbox[0].setMin(b[0]);
    bbox[1].setMax(b[1]);
    }

  world->setBBox(bbox[0],bbox[1]);
  npcList   .reset(new NpcBodyList(*this));
  bulletList.reset(new BulletsList(*this));
  bboxList  .reset(new BBoxList   (*this));

  if(owner!=nullptr) {
    world->setItemHitCallback([owner](::Item& itm, zenkit::MaterialGroup mat, float impulse, float mass) {
      float v   = impulse/mass;
      float vol = std::min(v/10.f,1.f);
      owner->addLandHitEffect(ItemMaterial(itm.handle().material), mat, itm.transform(), vol);
      });
    }
#ifdef __3DS__
  if(collisionCache!=nullptr) {
    world->setRigidPostStepCallback([this](CollisionWorld&, btRigidBody& body, uint64_t) {
      if(landGrid==nullptr || collisionCache==nullptr) return;
      const btTransform tr = body.getWorldTransform();
      const btCollisionShape* sh = body.getCollisionShape();
      if(sh==nullptr) return;
      btVector3 mn,mx;
      sh->getAabb(tr,mn,mx);
      const float cx=tr.getOrigin().x()*100.f, cy=tr.getOrigin().y()*100.f, cz=tr.getOrigin().z()*100.f;
      const float bottom=mn.y()*100.f;
      const float top=mx.y()*100.f;
      const float halfH=std::max(1.f,(top-bottom)*0.5f);
      const float from[3]={cx,top+40.f,cz};
      const float to[3]={cx,bottom-100.f,cz};
      PortEngine::CollisionHit hit;
      if(!collisionCache->rayDown(from,to,false,hit)) return;
      if(hit.v[1] <= bottom) return;
      const float newCenterY=hit.v[1]+halfH;
      btTransform nt=tr;
      nt.setOrigin(btVector3(cx*0.01f,newCenterY*0.01f,cz*0.01f));
      body.setWorldTransform(nt);
      btVector3 vel=body.getLinearVelocity();
      if(vel.y()<0.f) vel.setY(0.f);
      vel.setX(vel.x()*0.85f);
      vel.setZ(vel.z()*0.85f);
      body.setLinearVelocity(vel);
    });
  }
#endif
  }

DynamicWorld::~DynamicWorld(){
#ifdef __3DS__
  if(landGrid!=nullptr) {
    landGrid->~LandGrid3ds();
    linearFree(landGrid);
    landGrid = nullptr;
    }
#endif
  }

DynamicWorld::RayLandResult DynamicWorld::landRay(const Tempest::Vec3& from, float maxDy) const {
#ifdef __3DS__
  OgStage ogLandRay(27);
  ++gOgNpcCounters[19];
#endif
  if(maxDy==0)
    maxDy = worldHeight;
#ifdef __3DS__
  if(landGrid!=nullptr) {
    const Tempest::Vec3 to(from.x,from.y-maxDy,from.z);
    RayLandResult land;
    if(maxDy>0.f && maxDy<2000.f)
      landGrid->rayDownTerrainFirst(from,to,sectors,land);
    else
      landGrid->rayDown(from,to,sectors,land);
    return land;
    }
#endif
  world->updateAabbs();
  return ray(from, Tempest::Vec3(from.x,from.y-maxDy,from.z));
  }

DynamicWorld::RayLandResult DynamicWorld::landSweep(const Tempest::Vec3& from, float R, float maxDy) const {
  if(maxDy==0)
    maxDy = worldHeight;
#ifdef __3DS__
  if(landGrid!=nullptr && landGrid->hasCache())
    return ray(from, Tempest::Vec3(from.x,from.y-maxDy,from.z));
#endif
  world->updateAabbs();
  return sweep(from, Tempest::Vec3(from.x,from.y-maxDy,from.z), R);
  }

DynamicWorld::RayLandResult DynamicWorld::sweep(const Tempest::Vec3& from, const Tempest::Vec3& to, float R) const {
#ifdef __3DS__
  if(landGrid!=nullptr && landGrid->hasCache()) {
    // With the landscape/VOB cache there are no Bullet terrain or static
    // shapes to sweep. Bullet's raySweep finally reports the centre ray hit
    // after the sphere gate, so use the combined cached ray (terrain, VOB,
    // movable objects) instead of returning an empty result.
    (void)R;
    return ray(from,to);
    }
#endif
  struct CallBack:btCollisionWorld::ClosestRayResultCallback {
    using ClosestRayResultCallback::ClosestRayResultCallback;
    zenkit::MaterialGroup matId  = zenkit::MaterialGroup::UNDEFINED;
    const char*           sector = nullptr;

    bool needsCollision(btBroadphaseProxy* proxy0) const override {
      auto obj=reinterpret_cast<btCollisionObject*>(proxy0->m_clientObject);
      if(obj->getUserIndex() == C_Landscape || obj->getUserIndex() == C_Object || obj->getUserIndex() == C_Movable)
        return ClosestRayResultCallback::needsCollision(proxy0);
      return false;
      }

    btScalar addSingleResult(btCollisionWorld::LocalRayResult& rayResult, bool normalInWorldSpace) override {
      auto shape = rayResult.m_collisionObject->getCollisionShape();
      if(shape!=nullptr) {
        auto s  = reinterpret_cast<const btMultimaterialTriangleMeshShape*>(shape);
        auto mt = reinterpret_cast<const PhysicVbo*>(s->getMeshInterface());

        size_t id = size_t(rayResult.m_localShapeInfo->m_shapePart);
        matId  = mt->materialId(id);
        sector = mt->sectorName(id);
        }
      return ClosestRayResultCallback::addSingleResult(rayResult,normalInWorldSpace);
      }
    };

  CallBack callback{CollisionWorld::toMeters(from), CollisionWorld::toMeters(to)};
  callback.m_flags = btTriangleRaycastCallback::kF_KeepUnflippedNormal | btTriangleRaycastCallback::kF_FilterBackfaces;

  world->raySweep(from,to,R,callback);
  return toResult(callback, to, callback.matId, callback.sector);
  }

DynamicWorld::RayWaterResult DynamicWorld::waterRay(const Tempest::Vec3& from, float stepHeight) const {
#ifdef __3DS__
  if(landGrid!=nullptr && (waterBody!=nullptr || landGrid->hasCache())) {
    RayWaterResult ret;
    float wy=0.f;
    if(landGrid->waterSurface(from,stepHeight,wy)) {
      if(wy>from.y) {
        RayLandResult cave;
        if(landGrid->rayVertical(from,Tempest::Vec3(from.x,wy,from.z),sectors,cave) &&
           cave.hasCol && cave.v.y>from.y+0.1f && cave.v.y<wy) {
          ret.wdepth=-std::numeric_limits<float>::infinity();
          ret.hasCol=false;
          }
        else { ret.wdepth=wy; ret.hasCol=true; }
        }
      else { ret.wdepth=wy; ret.hasCol=true; }
      }
    else { ret.wdepth=-std::numeric_limits<float>::infinity(); ret.hasCol=false; }
    return ret;
    }
#endif
  world->updateAabbs();
  if(waterBody==nullptr) {
    RayWaterResult ret;
    ret.wdepth = -std::numeric_limits<float>::infinity();
    ret.hasCol = false;
    return ret;
    }
  return implWaterRay(from, Tempest::Vec3(from.x,from.y+worldHeight,from.z), stepHeight);
  }

float DynamicWorld::maxWaterY() const {
#ifdef __3DS__
  if(landGrid!=nullptr)
    return landGrid->maxWaterY();
#endif
  return std::numeric_limits<float>::infinity();
  }

DynamicWorld::RayWaterResult DynamicWorld::implWaterRay(const Tempest::Vec3& from, const Tempest::Vec3& to, float stepHeight) const {
  struct CallBack:btCollisionWorld::ClosestRayResultCallback {
    using ClosestRayResultCallback::ClosestRayResultCallback;

    btScalar addSingleResult(btCollisionWorld::LocalRayResult& rayResult, bool normalInWorldSpace) override {
      return ClosestRayResultCallback::addSingleResult(rayResult,normalInWorldSpace);
      }
    };

  const auto sFrom = from-Tempest::Vec3(0,stepHeight,0);
  CallBack callback{CollisionWorld::toMeters(sFrom), CollisionWorld::toMeters(to)};
  callback.m_flags = btTriangleRaycastCallback::kF_KeepUnflippedNormal | btTriangleRaycastCallback::kF_FilterBackfaces;

  if(waterBody!=nullptr) {
    btTransform rayFromTrans,rayToTrans;
    rayFromTrans.setIdentity();
    rayFromTrans.setOrigin(callback.m_rayFromWorld);
    rayToTrans.setIdentity();
    rayToTrans.setOrigin(callback.m_rayToWorld);
    world->rayTestSingle(rayFromTrans, rayToTrans,
                         waterBody.get(),
                         waterBody->getCollisionShape(),
                         waterBody->getWorldTransform(),
                         callback);
    }

  RayWaterResult ret;
  if(callback.hasHit()) {
    const float waterY = callback.m_hitPointWorld.y()*100.f;
    const auto  cave   = ray(from,Tempest::Vec3(to.x,std::max(waterY,from.y),to.z));
    if(cave.hasCol && cave.v.y<waterY) {
      ret.wdepth = -std::numeric_limits<float>::infinity();
      ret.hasCol = false;
      } else {
      ret.wdepth = waterY;
      ret.hasCol = true;
      }
    return ret;
    }

  ret.wdepth = -std::numeric_limits<float>::infinity();
  ret.hasCol = false;
  return ret;
  }

DynamicWorld::RayCamResult DynamicWorld::cameraRay(const Tempest::Vec3& from, const Tempest::Vec3& to) const {
#ifdef __3DS__
  const double cr0 = g3::sys::timeMs();
  ++gOgDynCamRayCalls;
  struct CamRayTime final {
    double t0;
    ~CamRayTime() { gOgDynCamRayMs += g3::sys::timeMs() - t0; }
    } crt{cr0};
  if(landGrid!=nullptr && landGrid->hasCache()) {
    RayCamResult ret;
    ret.waterCol = landGrid->waterCrossings(from,to);
    return ret;
    }
#endif
  struct CallBack:btCollisionWorld::AllHitsRayResultCallback {
    using AllHitsRayResultCallback::AllHitsRayResultCallback;

    btScalar addSingleResult(btCollisionWorld::LocalRayResult& rayResult, bool normalInWorldSpace) override {
      hits++;
      return AllHitsRayResultCallback::addSingleResult(rayResult,normalInWorldSpace);
      }

    uint32_t hits = 0;
    };

  CallBack callback{CollisionWorld::toMeters(from), CollisionWorld::toMeters(to)};
  callback.m_flags = btTriangleRaycastCallback::kF_KeepUnflippedNormal | btTriangleRaycastCallback::kF_FilterBackfaces;

  if(waterBody!=nullptr) {
    btTransform rayFromTrans,rayToTrans;
    rayFromTrans.setIdentity();
    rayFromTrans.setOrigin(callback.m_rayFromWorld);
    rayToTrans.setIdentity();
    rayToTrans.setOrigin(callback.m_rayToWorld);
    world->rayTestSingle(rayFromTrans, rayToTrans,
                         waterBody.get(),
                         waterBody->getCollisionShape(),
                         waterBody->getWorldTransform(),
                         callback);
    }

  RayCamResult ret;
  ret.waterCol = int(callback.m_collisionObjects.size());
  return ret;
  }

bool DynamicWorld::rayBlocked(const Tempest::Vec3& from, const Tempest::Vec3& to) const {
#ifdef __3DS__
  if(landGrid!=nullptr && landGrid->hasCache())
    return landGrid->rayBlocked(from,to);
#endif
  return ray(from,to).hasCol;
  }

DynamicWorld::RayLandResult DynamicWorld::ray(const Tempest::Vec3& from, const Tempest::Vec3& to) const {
#ifdef __3DS__
  if(landGrid!=nullptr && landGrid->hasCache()) {
    OgProf _p(35);
    // Legacy: no static/movable Bullet bodies exist (PhysicMeshShape::load is
    // skipped), so the Bullet broadphase over ~2000 NPC ghosts could never
    // return a hit; the compact world collision cache is the only geometry.
    RayLandResult land;
    if(landGrid->raySegment(from,to,land))
      return land;
    return RayLandResult();
  }
#endif
  struct CallBack:btCollisionWorld::ClosestRayResultCallback {
    using ClosestRayResultCallback::ClosestRayResultCallback;
    zenkit::MaterialGroup matId  = zenkit::MaterialGroup::UNDEFINED;
    const char*           sector = nullptr;

    bool needsCollision(btBroadphaseProxy* proxy0) const override {
      auto obj=reinterpret_cast<btCollisionObject*>(proxy0->m_clientObject);
      if(obj->getUserIndex() == C_Landscape || obj->getUserIndex() == C_Object || obj->getUserIndex() == C_Movable)
        return ClosestRayResultCallback::needsCollision(proxy0);
      return false;
      }

    btScalar addSingleResult(btCollisionWorld::LocalRayResult& rayResult, bool normalInWorldSpace) override {
      auto shape = rayResult.m_collisionObject->getCollisionShape();
      if(shape!=nullptr) {
        auto s  = reinterpret_cast<const btMultimaterialTriangleMeshShape*>(shape);
        auto mt = reinterpret_cast<const PhysicVbo*>(s->getMeshInterface());

        size_t id = size_t(rayResult.m_localShapeInfo->m_shapePart);
        matId  = mt->materialId(id);
        sector = mt->sectorName(id);
        }
      return ClosestRayResultCallback::addSingleResult(rayResult,normalInWorldSpace);
      }
    };

  CallBack callback{CollisionWorld::toMeters(from), CollisionWorld::toMeters(to)};
  callback.m_flags = btTriangleRaycastCallback::kF_KeepUnflippedNormal | btTriangleRaycastCallback::kF_FilterBackfaces;

  world->rayCast(from,to,callback);
  return toResult(callback, to, callback.matId, callback.sector);
  }
#ifdef __3DS__
DynamicWorld::RayLandResult DynamicWorld::rayObjects(const Tempest::Vec3& from, const Tempest::Vec3& to) const {
  struct CallBack:btCollisionWorld::ClosestRayResultCallback {
    using ClosestRayResultCallback::ClosestRayResultCallback;
    zenkit::MaterialGroup matId  = zenkit::MaterialGroup::UNDEFINED;
    const char*           sector = nullptr;

    bool needsCollision(btBroadphaseProxy* proxy0) const override {
      auto obj=reinterpret_cast<btCollisionObject*>(proxy0->m_clientObject);
      if(obj->getUserIndex() == C_Movable)
        return ClosestRayResultCallback::needsCollision(proxy0);
      return false;
      }

    btScalar addSingleResult(btCollisionWorld::LocalRayResult& rayResult, bool normalInWorldSpace) override {
      auto shape = rayResult.m_collisionObject->getCollisionShape();
      if(shape!=nullptr) {
        auto s  = reinterpret_cast<const btMultimaterialTriangleMeshShape*>(shape);
        auto mt = reinterpret_cast<const PhysicVbo*>(s->getMeshInterface());
        size_t id = size_t(rayResult.m_localShapeInfo->m_shapePart);
        matId  = mt->materialId(id);
        sector = mt->sectorName(id);
        }
      return ClosestRayResultCallback::addSingleResult(rayResult,normalInWorldSpace);
      }
    };

  CallBack callback{CollisionWorld::toMeters(from), CollisionWorld::toMeters(to)};
  callback.m_flags = btTriangleRaycastCallback::kF_KeepUnflippedNormal | btTriangleRaycastCallback::kF_FilterBackfaces;
  world->rayCast(from,to,callback);
  return toResult(callback, to, callback.matId, callback.sector);
  }
#endif

DynamicWorld::RayQueryResult DynamicWorld::rayNpc(const Tempest::Vec3& from, const Tempest::Vec3& to, const Npc* except) const {
  RayQueryResult r;
  static_cast<RayLandResult&>(r) = ray(from,to);
  if(auto ptr = npcList->rayTest(from, (r.hasCol ? r.v : to), 1, except)) {
    r.npcHit = ptr->toNpc();
    r.hasCol = true;
    }
  return r;
  }

float DynamicWorld::soundOclusion(const Tempest::Vec3& from, const Tempest::Vec3& to) const {
  struct CallBack:btCollisionWorld::AllHitsRayResultCallback {
    using AllHitsRayResultCallback::AllHitsRayResultCallback;

    enum { FRAC_MAX=16 };
    uint32_t           cnt            = 0;
    float              frac[FRAC_MAX] = {};

    bool needsCollision(btBroadphaseProxy* proxy0) const override {
      auto obj=reinterpret_cast<btCollisionObject*>(proxy0->m_clientObject);
      int id = obj->getUserIndex();
      if(id == C_Landscape || id == C_Water || id == C_Object || id == C_Movable)
        return AllHitsRayResultCallback::needsCollision(proxy0);
      return false;
      }

    btScalar addSingleResult(btCollisionWorld::LocalRayResult& rayResult, bool normalInWorldSpace) override {
      if(cnt<FRAC_MAX)
        frac[cnt] = rayResult.m_hitFraction;
      cnt++;
      return AllHitsRayResultCallback::addSingleResult(rayResult,normalInWorldSpace);
      }
    };

  CallBack callback(CollisionWorld::toMeters(from), CollisionWorld::toMeters(to));
  callback.m_flags = btTriangleRaycastCallback::kF_KeepUnflippedNormal;

  world->rayCast(from,to,callback);
  const uint32_t count = callback.cnt;
  if(count<2)
    return 0;

  if(count>=CallBack::FRAC_MAX)
    return 1;

  float tlen = (callback.m_rayFromWorld-callback.m_rayToWorld).length();
  float tr   = 1.f;
  std::sort(callback.frac, callback.frac+count);
  for(size_t i=1; i<count; i+=2) {
    auto t = std::exp(-(callback.frac[i]-callback.frac[i-1])*tlen/3.5f);
    tr *= t;
    }
  return std::clamp(1.f-tr, 0.f, 1.f);
  }

DynamicWorld::NpcItem DynamicWorld::addGhostObj(const Skeleton* src) {
  Tempest::Vec3 min={0,0,0}, max={0,0,0};
  if(src != nullptr) {
    min = src->bboxCol[0];
    max = src->bboxCol[1];

    min.y += src->rootTr.y;
    max.y += src->rootTr.y;
    }
  auto obj = npcList->create(min,max);
  return NpcItem(this,obj);
  }

DynamicWorld::Item DynamicWorld::addStaticObj(const PhysicMeshShape *shape, const Tempest::Matrix4x4 &m) {
  if(shape==nullptr)
    return Item();
  return createObj(&shape->shape,false,m,0,shape->friction(),IT_Static);
  }

DynamicWorld::Item DynamicWorld::addMovableObj(const PhysicMeshShape* shape, const Tempest::Matrix4x4& m) {
  if(shape==nullptr)
    return Item();
  return createObj(&shape->shape,false,m,0,shape->friction(),IT_Movable);
  }

DynamicWorld::Item DynamicWorld::addDynamicObj(const Tempest::Matrix4x4& pos, const Bounds& b, zenkit::MaterialGroup mat) {
  btVector3 hExt = {b.bbox[1].x-b.bbox[0].x, b.bbox[1].y-b.bbox[0].y, b.bbox[1].z-b.bbox[0].z};
  hExt *= 0.01f;

  float density = DynamicWorld::materialDensity(mat);
  float mass    = density*(hExt[0])*(hExt[1])*(hExt[2]);
  //mass = 0.1f;
  for(int i=0;i<3;++i)
    hExt[i] = std::max(hExt[i]*0.5f,0.15f);

  std::unique_ptr<btCollisionShape> shape { new btBoxShape(hExt) };
  return createObj(shape.release(),true,pos,mass,materialFriction(mat),IT_Dynamic);
  }

DynamicWorld::Item DynamicWorld::createObj(btCollisionShape* shape, bool ownShape, const Tempest::Matrix4x4& m, float mass, float friction, ItemType type) {
  std::unique_ptr<CollisionWorld::CollisionBody> obj;
  switch(type) {
    case IT_Static:
      obj = world->addCollisionBody(*shape,m,friction);
      obj->setUserIndex(C_Object);
#ifdef __3DS__
      if(landGrid!=nullptr) landGrid->addStatic(obj.get());
#endif
      break;
    case IT_Movable:
      obj = world->addCollisionBody(*shape, m, friction);
      obj->setUserIndex(C_Movable);
#ifdef __3DS__
      if(landGrid!=nullptr) landGrid->objGrid.addMovable(obj.get());
#endif
      break;
    case IT_Dynamic:
      obj = world->addDynamicBody(*shape,m,friction,mass);
      obj->setUserIndex(C_Item);
      break;
    }
  return Item(this,obj.release(),ownShape ? shape : nullptr);
  }

DynamicWorld::BulletBody* DynamicWorld::bulletObj(BulletCallback* cb) {
  return bulletList->add(cb);
  }

DynamicWorld::BBoxBody DynamicWorld::bboxObj(BBoxCallback* cb, const zenkit::AxisAlignedBoundingBox& bbox) {
  if(!(bbox.max.x > bbox.min.x && bbox.max.y > bbox.min.y && bbox.max.z > bbox.min.z))
    return BBoxBody(); // degenerate trigger/camera bounds cannot be hit
  return BBoxBody(this,cb,bbox);
  }

DynamicWorld::BBoxBody DynamicWorld::bboxObj(BBoxCallback* cb, const Tempest::Vec3& pos, float R) {
  if(!(R > 0.f))
    return BBoxBody();
  return BBoxBody(this,cb,pos,R);
  }

void DynamicWorld::moveBullet(BulletBody &b, const Tempest::Vec3& dir, uint64_t dt) {
  const float dtF     = float(dt);
  const bool  isSpell = b.isSpell();

  auto  pos = b.pos;
  auto  to  = pos + dir*dtF - Tempest::Vec3(0,(isSpell ? 0 : gravity*dtF*dtF),0);

  struct CallBack:btCollisionWorld::ClosestRayResultCallback {
    using ClosestRayResultCallback::ClosestRayResultCallback;
    zenkit::MaterialGroup matId = zenkit::MaterialGroup::NONE;

    bool needsCollision(btBroadphaseProxy* proxy0) const override {
      auto obj=reinterpret_cast<btCollisionObject*>(proxy0->m_clientObject);
      if(obj->getUserIndex() == C_Landscape || obj->getUserIndex() == C_Object || obj->getUserIndex() == C_Movable)
        return ClosestRayResultCallback::needsCollision(proxy0);
      return false;
      }

    btScalar addSingleResult(btCollisionWorld::LocalRayResult& rayResult, bool normalInWorldSpace) override {
      auto shape = rayResult.m_collisionObject->getCollisionShape();
      if(shape) {
        auto s  = reinterpret_cast<const btMultimaterialTriangleMeshShape*>(shape);
        auto mt = reinterpret_cast<const PhysicVbo*>(s->getMeshInterface());

        size_t id = size_t(rayResult.m_localShapeInfo->m_shapePart);
        matId  = mt->materialId(id);
        }
      return ClosestRayResultCallback::addSingleResult(rayResult,normalInWorldSpace);
      }
    };

  btVector3 s=CollisionWorld::toMeters(pos), e=CollisionWorld::toMeters(to);

  CallBack callback{s,e};
  callback.m_flags = btTriangleRaycastCallback::kF_KeepUnflippedNormal | btTriangleRaycastCallback::kF_FilterBackfaces;

  if(auto ptr = bboxList->rayTest(s,e)) {
    if(ptr->cb!=nullptr) {
      ptr->cb->onCollide(b);
      }
    }

  world->rayCast(pos, to, callback);
#ifdef __3DS__
  if(landGrid!=nullptr && landGrid->hasCache()) {
    RayLandResult lr;
    if(landGrid->raySegment(pos,to,lr) && lr.hasCol &&
       (!callback.hasHit() || lr.hitFraction < callback.m_closestHitFraction)) {
      callback.matId = lr.mat;
      callback.m_closestHitFraction = lr.hitFraction;
      callback.m_hitPointWorld = CollisionWorld::toMeters(lr.v);
      callback.m_hitNormalWorld = btVector3(lr.surfaceNormal.x,lr.surfaceNormal.y,lr.surfaceNormal.z);
      }
    }
#endif

  bool stopBullet = false;
  if(callback.matId != zenkit::MaterialGroup::NONE) {
    if(isSpell){
      if(b.cb!=nullptr)
        b.cb->onCollide(callback.matId);
      stopBullet = true;
      } else {
      if(callback.matId==zenkit::MaterialGroup::METAL ||
         callback.matId==zenkit::MaterialGroup::STONE) {
        auto d = b.dir;
        btVector3 m = {d.x,d.y,d.z};
        btVector3 n = callback.m_hitNormalWorld;

        n.normalize();
        const float l = b.speed();
        m/=l;

        btVector3 dir = m - 2*m.dot(n)*n;
        dir*=(l*0.5f); //slow-down

        float a = callback.m_closestHitFraction;
        b.move(pos + (to-pos)*a);
        if(l*a>0.1f) {
          b.setDirection({dir.x(),dir.y(),dir.z()});
          b.addPathLen(l*a);
          b.addHit();
          if(b.cb!=nullptr)
            b.cb->onCollide(callback.matId);
          }
        } else {
        float a = callback.m_closestHitFraction;
        b.move(pos + (to-pos)*a);
        b.addPathLen((to-pos).length()*a);
        b.addHit();
        if(b.cb!=nullptr)
          b.cb->onCollide(callback.matId);
        stopBullet = true;
        }
      }
    } else {
    if(auto ptr = npcList->rayTest(pos,to,b.targetRange(),nullptr)) {
      if(b.cb!=nullptr)
        stopBullet |= b.cb->onCollide(*ptr->toNpc()); else
        stopBullet  = true;
      }
    const float l = b.speed();
    auto        d = b.direction();
    if(!isSpell)
      d.y -= (gravity)*dtF;
    b.move(to);
    b.setDirection(d);
    b.addPathLen(l*dtF);
    }

  if(stopBullet || b.hitCount()>3 || b.pathLength()>10000) {
    if(b.cb!=nullptr)
      b.cb->onStop();
    }
  }

void DynamicWorld::tick(uint64_t dt) {
#ifdef __3DS__
  const double t0 = g3::sys::timeMs();
  npcList   ->tickAabbs();
  const double t1 = g3::sys::timeMs();
  bulletList->tick(dt);
  const double t2 = g3::sys::timeMs();
  world     ->tick(dt);
  const double t3 = g3::sys::timeMs();
  static double an=0, ab=0, aw=0; static uint32_t anN=0;
  an += t1-t0; ab += t2-t1; aw += t3-t2;
  if(++anN>=60) {
    PortEngine::ogDiag("runtime.dyntick n=%u npc=%.2f bullet=%.2f world=%.2f", unsigned(anN),
                       an/anN, ab/anN, aw/anN);
    an=ab=aw=0; anN=0;
  }
#else
  npcList   ->tickAabbs();
  bulletList->tick(dt);
  world     ->tick(dt);
#endif
  }

void DynamicWorld::setDynamicVobTransform(uint32_t vobId, const Tempest::Matrix4x4& m) {
#ifdef __3DS__
  if(vobCollision==nullptr)
    return;
  float f[3][4];
  for(int r=0;r<3;++r) {
    for(int c=0;c<3;++c) f[r][c]=m.at(c,r);
    f[r][3]=m.at(3,r);
    }
  vobCollision->setDynamicTransform(vobId,f);
#else
  (void)vobId; (void)m;
#endif
  }

void DynamicWorld::releasePhysicsCaches() {
#ifdef __3DS__
  if(collisionCache!=nullptr) collisionCache->releaseLoaded();
  if(vobCollision!=nullptr)   vobCollision->releaseKinds();
#endif
  }

void DynamicWorld::setDynamicVobActive(uint32_t vobId, bool active) {
#ifdef __3DS__
  if(vobCollision!=nullptr)
    vobCollision->setDynamicActive(vobId,active);
#else
  (void)vobId; (void)active;
#endif
  }

void DynamicWorld::deleteObj(BulletBody* obj) {
  bulletList->del(obj);
  }

float DynamicWorld::materialFriction(zenkit::MaterialGroup mat) {
  // https://www.thoughtspike.com/friction-coefficients-for-bullet-physics/
  switch(mat) {
    case zenkit::MaterialGroup::UNDEFINED:
      return 0.5f;
    case zenkit::MaterialGroup::METAL:
      return 1.1f;
    case zenkit::MaterialGroup::STONE:
      return 0.65f;
    case zenkit::MaterialGroup::WOOD:
      return 0.4f;
    case zenkit::MaterialGroup::EARTH:
      return 0.4f;
    case zenkit::MaterialGroup::WATER:
      return 0.01f;
    case zenkit::MaterialGroup::SNOW:
      return 0.2f;
    case zenkit::MaterialGroup::NONE:
      break;
    }
  return 0.75f;
  }

float DynamicWorld::materialDensity(zenkit::MaterialGroup mat) {
  switch (mat) {
    case zenkit::MaterialGroup::UNDEFINED:
    case zenkit::MaterialGroup::NONE:
      return 2000.0f;
    case zenkit::MaterialGroup::METAL:
      return 7800.f;
    case zenkit::MaterialGroup::STONE:
      return 2200.f;
    case zenkit::MaterialGroup::WOOD:
      return 700.f;
    case zenkit::MaterialGroup::EARTH:
      return 1500.f;
    case zenkit::MaterialGroup::WATER:
      return 1000.f;
    case zenkit::MaterialGroup::SNOW:
      return 1000.f;
    }
  return 2000.f;
  }

float DynamicWorld::rayBox(const Tempest::Vec3& orig, const Tempest::Vec3& dir, const float TMax,
                           const Tempest::Matrix4x4& obj, const Tempest::Vec3& min, const Tempest::Vec3& max,
                           const float padd) {
  using namespace Tempest;

  auto tmp = obj;
  tmp.inverse();

  auto tOri = orig;
  auto tDir = dir;
  auto zero = 0.f;
  tmp.project(tOri);
  tmp.project(tDir.x, tDir.y, tDir.z, zero);

  float tHit = rayBox(tOri, Vec3(tDir.x, tDir.y, tDir.z), TMax, min, max, padd);
  if(tHit==TMax)
    return TMax;

  //NOTE: worry about non-uniform scale matrix
  tDir *= tHit; zero = 0;
  tmp.project(tDir.x, tDir.y, tDir.z, zero);
  return tDir.length();
  }

float DynamicWorld::rayBox(const Tempest::Vec3& orig, const Tempest::Vec3& dir, const float TMax,
                           const Tempest::Vec3& boxMin, const Tempest::Vec3& boxMax,
                           const float padd) {
  using namespace Tempest;

  Vec3  invDir = Vec3(1.f/dir.x, 1.f/dir.y, 1.f/dir.z);

  Vec3  tMin  = (boxMin - orig)*invDir;
  Vec3  tMax  = (boxMax - orig)*invDir;
  Vec3  t1    = Vec3{std::min(tMin.x, tMax.x), std::min(tMin.y, tMax.y), std::min(tMin.z, tMax.z)};
  Vec3  t2    = Vec3{std::max(tMin.x, tMax.x), std::max(tMin.y, tMax.y), std::max(tMin.z, tMax.z)};

  float tNear = std::max(0.f,  std::max(t1.x, std::max(t1.y, t1.z)));
  float tFar  = std::min(TMax, std::min(t2.x, std::min(t2.y, t2.z)));

  return tNear > tFar ? TMax : std::max(0.f, tNear-padd);
  }

std::string_view DynamicWorld::validateSectorName(std::string_view name) const {
#ifdef __3DS__
  if(collisionCache!=nullptr)
    return collisionCache->validateSectorName(name);
#endif
  if(landMesh==nullptr)
    return {};
  return landMesh->validateSectorName(name);
  }

bool DynamicWorld::hasCollision(const NpcItem& it, CollisionTest& out) {
#ifdef __3DS__
  OgProf _p(48);
  OgStage ogHasCol(21);
  ++gOgNpcCounters[17];
#endif
  bool ret = false;

  out.normal = Tempest::Vec3();
  bool npcCol = false;
  Tempest::Vec3 npcNorm = {};
  bool worldHit = false;
  Tempest::Vec3 worldNorm = {};
  bool landHit = false;
  Tempest::Vec3 landNorm = {};
  Interactive* landVob = nullptr;
#ifdef __3DS__
  { OgProf _p(36);
    npcCol = npcList->hasCollision(it,npcNorm,out.npc,out.npcCol);
  }
  { OgProf _p(37);
  if(landGrid!=nullptr && it.obj!=nullptr) {
    const auto* cs = static_cast<const btCapsuleShape*>(it.obj->getCollisionShape());
    const float R = cs->getRadius()*100.f;
    const float halfH = cs->getHalfHeight()*100.f;
    const Tempest::Vec3 c = it.obj->pos + Tempest::Vec3(0,it.obj->groundOffset(),0);
    float nrm[3];
    if(landGrid->capsule(c.x,c.y,c.z,R,halfH,nrm,&landVob)) {
      landNorm = Tempest::Vec3(nrm[0],nrm[1],nrm[2]);
      landHit = true;
      }
    }
  }
  Interactive* worldVob=nullptr;
  if(landGrid==nullptr) {
    worldHit = world->hasCollision(*it.obj,worldNorm,worldVob,true);
    }
  if(npcCol) {
    out.normal = npcNorm;
    ret = true;
    }
  if(landHit || worldHit) {
    if(landHit && worldHit)
      out.normal = Tempest::Vec3::normalize(landNorm + worldNorm);
    else if(landHit)
      out.normal = Tempest::Vec3::normalize(landNorm);
    else
      out.normal = worldNorm;
    out.vob = worldHit ? worldVob : landVob;
    out.landCol = true;
    ret = true;
    }
  if(!ret)
    return false;
  out.normal = Tempest::Vec3::normalize(out.normal);
  return true;
#else
  npcCol = npcList->hasCollision(it,out.normal,out.npc,out.npcCol);
  if(npcCol){
    ret = true;
    }
  if(world->hasCollision(*it.obj,out.normal,out.vob)) {
    out.landCol = true;
    ret = true;
    }
  if(!ret)
    return false;
  out.normal = Tempest::Vec3::normalize(out.normal);
  return true;
#endif
  }

DynamicWorld::NpcItem::~NpcItem() {
  if(owner==nullptr)
    return;
  owner->world->touchAabbs();
  if(!owner->npcList->del(obj))
    owner->world->removeCollisionObject(obj);
  }

void DynamicWorld::NpcItem::setPosition(const Tempest::Vec3& pos) {
  if(obj) {
    implSetPosition(pos);
    owner->npcList->onMove(*obj);
    //NOTE: not very usefull, but can create non-trivial cases, for spells
    // owner->bulletList->onMoveNpc(*obj,*owner->npcList);
    }
  }

void DynamicWorld::NpcItem::implSetPosition(const Tempest::Vec3& pos) {
  obj->setPosition(pos);
  }

void DynamicWorld::NpcItem::setEnable(bool e) {
  if(obj==nullptr || obj->enable==e)
    return;
  obj->enable = e;
  owner->world->touchAabbs();
  }

void DynamicWorld::NpcItem::setUserPointer(void *p) {
  obj->setUserPointer(p);
  }

auto DynamicWorld::NpcItem::center() const -> Tempest::Vec3 {
  if(obj) {
    const btTransform&  tr  = obj->getWorldTransform();
    const Tempest::Vec3 ret = {tr.getOrigin().x(), tr.getOrigin().y(), tr.getOrigin().z()};
    return ret*100.f;
    }
  return {};
  }

float DynamicWorld::NpcItem::centerY() const {
  if(obj) {
    const btTransform& tr = obj->getWorldTransform();
    return tr.getOrigin().y()*100.f;
    //return obj->h*0.5f;
    }
  return 0;
  }

auto DynamicWorld::NpcItem::centerAsym() const -> Tempest::Vec3 {
  const float acos = std::cos(obj->angle), asin = std::sin(obj->angle);
  return obj->offsetCenter(acos, asin);
  }

float DynamicWorld::NpcItem::groundOffset() const {
  return obj->groundOffset();
  }

float DynamicWorld::NpcItem::radiusXZ() const {
  return obj->maxRXZ;
  }

const Tempest::Vec3& DynamicWorld::NpcItem::position() const {
  return obj->pos;
  }

void DynamicWorld::NpcItem::setRotation(float a) {
  obj->angle = float(a*M_PI)/180.f - float(M_PI_2);
  }

void DynamicWorld::NpcItem::setScale(const Tempest::Vec3&) {
  // NOP for now
  }

void DynamicWorld::NpcItem::debugDraw(DbgPainter& p) const {
  btVector3 aabb0, aabb1;
  obj->getAabb(aabb0, aabb1);

  const auto min = Tempest::Vec3(aabb0.x()*100.f, aabb0.y()*100.f, aabb0.z()*100.f);
  const auto max = Tempest::Vec3(aabb1.x()*100.f, aabb1.y()*100.f, aabb1.z()*100.f);
  p.setPen(Tempest::Color(1,0.5f,0));
  p.drawAabb(min, max);
  /*
  auto tr = Tempest::Matrix4x4::mkIdentity();
  tr.translate(obj->pos);
  tr.rotateOY(-float(obj->angle*180.f/M_PI));

  p.setPen(Tempest::Color(1,0,1));
  p.drawObb(tr, obj->bbox);

  auto& a = *obj;
  const float acos = std::cos(a.angle), asin = std::sin(a.angle);
  const auto apos = a.pos + a.offsetCenter(acos, asin);
  p.drawPoint(apos, 10);
  */
  }

bool DynamicWorld::NpcItem::testMove(const Tempest::Vec3& to, CollisionTest& out) {
  if(!obj)
    return false;
  return testMove(to,obj->pos,out);
  }

bool DynamicWorld::NpcItem::testMove(const Tempest::Vec3& to, const Tempest::Vec3& pos0, CollisionTest& out) {
  if(!obj)
    return false;
  auto prev = obj->pos;
  auto code = implTryMove(to,pos0,out);
  implSetPosition(prev);
  return code==MoveCode::MC_OK;
  }

DynamicWorld::MoveCode DynamicWorld::NpcItem::tryMove(const Tempest::Vec3& to, CollisionTest& out) {
  // 2-santimeters
  static const float eps = 2;

  if(!obj)
    return MoveCode::MC_Fail;

  auto dp = to - obj->pos;
  if(std::abs(dp.x)<eps && std::abs(dp.y)<eps && std::abs(dp.z)<eps) {
    // skip-move
    return MoveCode::MC_Skip;
    }

  auto code = implTryMove(to,obj->pos,out);
  switch(code) {
    case MoveCode::MC_Fail:
    case MoveCode::MC_Skip:
      return code;
    case MoveCode::MC_Partial:
      setPosition(out.partial);
      return MoveCode::MC_Partial;
    case MoveCode::MC_OK:
      owner->npcList->onMove(*obj);
      owner->bulletList->onMoveNpc(*obj,*owner->npcList);
      return MoveCode::MC_OK;
    }
  return code;
  }

DynamicWorld::MoveCode DynamicWorld::NpcItem::implTryMove(const Tempest::Vec3& to, const Tempest::Vec3& pos0, CollisionTest& out) {
  const auto initial = pos0; // avoid self-reference

  auto r       = obj->stepSz;
  int  count   = 1;
  auto dp      = to-initial;

  if((dp.x*dp.x+dp.z*dp.z)>r*r || dp.y>obj->h*0.5f) {
    const int countXZ = g3dsCeilI(std::sqrt(dp.x*dp.x+dp.z*dp.z)/r);
    const int countY  = g3dsCeilI(std::abs(dp.y)/(obj->h*0.5f));

    count = std::max(countXZ,countY);
    }

  float skipNpc    = 0;
  bool  skipLnd    = false;
  bool  secondPass = false;
  for(int i=1; i<=count; ++i) {
    const auto pos = initial + dp*(float(i)/float(count));
    implSetPosition(pos);

    if(!owner->hasCollision(*this,out))
      continue;

    if((skipNpc>=out.npcCol) && (!out.landCol || skipLnd))
      continue;

    if(i>1) {
      // moved a bit
      out.partial = initial + dp*(float(i-1)/float(count));
      implSetPosition(out.partial);
      return MoveCode::MC_Partial;
      }

    implSetPosition(initial);
    if(i==1 && !secondPass) {
      // maybe we were stuck into something(npc) from the start?
      CollisionTest tmpOut = {};
      if(!owner->hasCollision(*this,tmpOut)) {
        return MoveCode::MC_Fail;
        }
      skipNpc    = tmpOut.npcCol;
      skipLnd    = tmpOut.landCol;
      secondPass = true;
      i          = 0;
      continue;
      }

    return MoveCode::MC_Fail;
    }
  return MoveCode::MC_OK;
  }

bool DynamicWorld::NpcItem::hasCollision() const {
  CollisionTest info;
  return collisionInfo(info);
  }

bool DynamicWorld::NpcItem::collisionInfo(CollisionTest& out) const {
  if(!obj)
    return false;
  return owner->hasCollision(*this,out);
  }

DynamicWorld::Item::~Item() {
#ifdef __3DS__
  if(owner!=nullptr && owner->landGrid!=nullptr && obj!=nullptr) {
    if(obj->getUserIndex()==C_Object) owner->landGrid->removeStatic(obj);
    else if(obj->getUserIndex()==C_Movable) owner->landGrid->objGrid.removeMovable(obj);
    }
#endif
  delete obj;
  delete shp;
  }

void DynamicWorld::Item::setObjMatrix(const Tempest::Matrix4x4 &m) {
  if(obj!=nullptr) {
    btTransform trans;
    trans.setFromOpenGLMatrix(reinterpret_cast<const btScalar*>(&m));
    trans.getOrigin()*=0.01f;
    if(obj->getWorldTransform()==trans)
      return;
    obj->setWorldTransform(trans);
    //owner->world->touchAabbs(); // TOO SLOW!
    owner->world->updateSingleAabb(obj);
#ifdef __3DS__
    if(owner->landGrid!=nullptr) {
      if(obj->getUserIndex()==C_Object)
        owner->landGrid->markStaticDirty();
      else if(obj->getUserIndex()==C_Movable)
        owner->landGrid->objGrid.updateMovable(obj);
      }
#endif
    }
  }

void DynamicWorld::Item::setItem(::Item* it) {
  if(obj==nullptr)
    return;
  assert(obj->getUserIndex()==DynamicWorld::C_Item);
  obj->setUserPointer(it);
  obj->setUserIndex2(P_Item);
  }

void DynamicWorld::Item::setInteractive(Interactive* it) {
  if(obj==nullptr)
    return;
  assert(obj->getUserIndex() == DynamicWorld::C_Object || obj->getUserIndex() == DynamicWorld::C_Movable);
  obj->setUserPointer(it);
  obj->setUserIndex2(P_Interactive);
  }

void DynamicWorld::Item::setPayloadPtr(void* ptr) {
  if(obj==nullptr)
    return;
  obj->setUserPointer(ptr);
  obj->setUserIndex2(P_Editor);
  }

DynamicWorld::BulletBody::BulletBody(DynamicWorld* wrld, DynamicWorld::BulletCallback* cb)
  :owner(wrld), cb(cb) {
  }

DynamicWorld::BulletBody::BulletBody(DynamicWorld::BulletBody&& other)
  : pos(other.pos), lastPos(other.lastPos),
    dir(other.dir), dirL(other.dirL), totalL(other.totalL), spl(other.spl){
  std::swap(owner,other.owner);
  std::swap(cb,other.cb);
  }

void DynamicWorld::BulletBody::setSpellId(int s) {
  spl = s;
  }

void DynamicWorld::BulletBody::setTargetRange(float t) {
  tgRange = t;
  }

void DynamicWorld::BulletBody::move(const Tempest::Vec3& to) {
  lastPos = pos;
  pos     = to;
  }

void DynamicWorld::BulletBody::setPosition(const Tempest::Vec3& p) {
  lastPos = p;
  pos     = p;
  }

void DynamicWorld::BulletBody::setDirection(const Tempest::Vec3& d) {
  dir  = d;
  dirL = d.length();
  }

float DynamicWorld::BulletBody::pathLength() const {
  return totalL;
  }

void DynamicWorld::BulletBody::addPathLen(float v) {
  totalL += v;
  }

Tempest::Matrix4x4 DynamicWorld::BulletBody::matrix() const {
  const float dx = dir.x/dirL;
  const float dy = dir.y/dirL;
  const float dz = dir.z/dirL;

  float a2  = std::asin(dy)*float(180/M_PI);
  float ang = std::atan2(dz,dx)*float(180/M_PI)+180.f;

  Tempest::Matrix4x4 mat;
  mat.identity();
  mat.translate(pos.x,pos.y,pos.z);
  mat.rotateOY(-ang);
  mat.rotateOZ(-a2);
  return mat;
  }

DynamicWorld::BBoxBody::BBoxBody(DynamicWorld* ow, BBoxCallback* cb, const zenkit::AxisAlignedBoundingBox& bbox)
  : owner(ow), cb(cb) {
  btVector3 hExt = CollisionWorld::toMeters(Tempest::Vec3{bbox.max.x-bbox.min.x, bbox.max.y-bbox.min.y, bbox.max.z-bbox.min.z})*0.5f;
  btVector3 pos  = CollisionWorld::toMeters(Tempest::Vec3{bbox.max.x+bbox.min.x, bbox.max.y+bbox.min.y, bbox.max.z+bbox.min.z})*0.5f;

  shape = new btBoxShape(hExt);
  obj   = new btRigidBody(btRigidBody::btRigidBodyConstructionInfo(0,nullptr,shape));

  btTransform trans;
  trans.setIdentity();
  trans.setOrigin(pos);

  obj->setWorldTransform(trans);
  obj->setUserIndex(C_Ghost);
  obj->setCollisionFlags(btCollisionObject::CF_NO_CONTACT_RESPONSE);

  owner->bboxList->add(this);
}

DynamicWorld::BBoxBody::BBoxBody(DynamicWorld* ow, BBoxCallback* cb, const Tempest::Vec3& p, float R)
  : owner(ow), cb(cb) {
  btVector3 pos = CollisionWorld::toMeters(p);

  shape = new btCapsuleShape(R,4.f);
  obj   = new btRigidBody(btRigidBody::btRigidBodyConstructionInfo(0,nullptr,shape));

  btTransform trans;
  trans.setIdentity();
  trans.setOrigin(pos);

  obj->setWorldTransform(trans);
  obj->setUserIndex(C_Ghost);
  obj->setCollisionFlags(btCollisionObject::CF_NO_CONTACT_RESPONSE);

  owner->bboxList->add(this);
  }

DynamicWorld::BBoxBody::BBoxBody(BBoxBody&& other)
  :owner(other.owner),cb(other.cb),shape(other.shape),obj(other.obj) {
  other.owner = nullptr;
  other.cb    = nullptr;
  other.shape = nullptr;
  other.obj   = nullptr;

  if(owner!=nullptr) {
    owner->bboxList->del(&other);
    owner->bboxList->add(this);
    }
  }

DynamicWorld::BBoxBody& DynamicWorld::BBoxBody::operator=(BBoxBody&& other) {
  if(other.owner!=nullptr)
    other.owner->bboxList->del(&other);
  if(owner!=nullptr)
    owner->bboxList->del(this);

  std::swap(owner,other.owner);
  std::swap(cb,   other.cb);
  std::swap(shape,other.shape);
  std::swap(obj,  other.obj);

  if(other.owner!=nullptr)
    other.owner->bboxList->add(&other);
  if(owner!=nullptr)
    owner->bboxList->add(this);

  return *this;
  }

DynamicWorld::BBoxBody::~BBoxBody() {
  if(owner==nullptr)
    return;
  owner->bboxList->del(this);
  delete obj;
  delete shape;
  }
