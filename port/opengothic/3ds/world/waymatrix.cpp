#include "waymatrix.h"

#include <Tempest/Log>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <utility>

#include "utils/dbgpainter.h"
#include "world/objects/interactive.h"
#include "world.h"
#ifdef __3DS__
#include "og_collision.h"
#include "og_vob_collision.h"
#include "og_diag.h"
#endif

using namespace Tempest;

namespace {
struct WayPointGrid final {
  const std::vector<WayPoint>* owner = nullptr;
  float minX = 0.f, minZ = 0.f, cell = 1000.f;
  int nx = 0, nz = 0;
  std::vector<uint32_t> start;
  std::vector<uint32_t> items;

  void build(const std::vector<WayPoint>& wp) {
    owner = &wp;
    start.clear();
    items.clear();
    nx = nz = 0;
    if(wp.empty())
      return;
    float mnx = wp[0].pos.x, mxx = mnx;
    float mnz = wp[0].pos.z, mxz = mnz;
    for(auto& w:wp) {
      mnx = std::min(mnx, w.pos.x); mxx = std::max(mxx, w.pos.x);
      mnz = std::min(mnz, w.pos.z); mxz = std::max(mxz, w.pos.z);
      }
    float c = 1000.f;
    for(;;) {
      int cx = int(std::floor((mxx-mnx)/c)) + 1;
      int cz = int(std::floor((mxz-mnz)/c)) + 1;
      if(cx<1) cx = 1;
      if(cz<1) cz = 1;
      if(int64_t(cx)*int64_t(cz) <= 16384 || c >= 8000.f) {
        nx = cx; nz = cz; break;
        }
      c *= 2.f;
      }
    minX = mnx; minZ = mnz; cell = c;
    std::vector<uint32_t> counts(size_t(nx)*size_t(nz), 0);
    for(auto& w:wp) {
      int cx = int(std::floor((w.pos.x-minX)/cell));
      int cz = int(std::floor((w.pos.z-minZ)/cell));
      cx = std::clamp(cx, 0, nx-1);
      cz = std::clamp(cz, 0, nz-1);
      ++counts[size_t(cx)*size_t(nz)+size_t(cz)];
      }
    start.assign(counts.size()+1, 0);
    for(size_t i=0; i<counts.size(); ++i)
      start[i+1] = start[i] + counts[i];
    items.resize(start.back());
    std::vector<uint32_t> fill(start.begin(), start.end()-1);
    for(uint32_t i=0; i<uint32_t(wp.size()); ++i) {
      const auto& w = wp[i];
      int cx = int(std::floor((w.pos.x-minX)/cell));
      int cz = int(std::floor((w.pos.z-minZ)/cell));
      cx = std::clamp(cx, 0, nx-1);
      cz = std::clamp(cz, 0, nz-1);
      items[fill[size_t(cx)*size_t(nz)+size_t(cz)]++] = i;
      }
    }
  };
WayPointGrid gWayGrid;
}
#ifdef __3DS__
extern "C" uint32_t gWmFindVisited = 0;
extern "C" uint32_t gWmFindFilter  = 0;
extern "C" uint32_t gWmWayExpanded = 0;
extern "C" uint32_t gWmWayPushed   = 0;
extern "C" uint32_t gWmWayPathLen  = 0;
#endif

WayMatrix::WayMatrix(World &world, const zenkit::WayNet& dat)
  :world(world) {

  wayPoints.resize(dat.points.size());
  for(size_t i=0; i<wayPoints.size(); ++i){
    wayPoints[i] = WayPoint(*dat.points[i]);
    }

  edges.resize(dat.edges.size());
  // The upstream constructor looks up both endpoints of every edge by a linear
  // scan over all points (O(edges*points)); on the 3DS that alone took 16+ s.
  // Sort the point addresses once and binary-search instead.
  std::vector<std::pair<const zenkit::WayPoint*,size_t>> pindex;
  pindex.reserve(dat.points.size());
  for(size_t i=0; i<dat.points.size(); ++i)
    pindex.emplace_back(dat.points[i].get(),i);
  std::sort(pindex.begin(),pindex.end(),[](const std::pair<const zenkit::WayPoint*,size_t>& a,
                                           const std::pair<const zenkit::WayPoint*,size_t>& b){
    return a.first<b.first;
    });
  auto findIndex = [&pindex](const zenkit::WayPoint* p) -> size_t {
    auto it = std::lower_bound(pindex.begin(),pindex.end(),p,[](const std::pair<const zenkit::WayPoint*,size_t>& a,
                                                               const zenkit::WayPoint* b){
      return a.first<b;
      });
    if(it!=pindex.end() && it->first==p)
      return it->second;
    return pindex.size();
    };
  for(size_t i=0; i<edges.size(); ++i){
    WayEdge e = {};
    e.a = findIndex(dat.edges[i].first.get());
    e.b = findIndex(dat.edges[i].second.get());
    edges[i] = e;
    }

  stk[0].reserve(256);
  stk[1].reserve(256);
  }

void WayMatrix::buildIndex() {
  indexPoints.clear();
  // Trim the vectors of waypoints before any pointers into their storage are
  // recorded in indexPoints/fpInd/gWayGrid.
  wayPoints.shrink_to_fit();
  freePoints.shrink_to_fit();
  startPoints.shrink_to_fit();
  bool preWay=false, preFree=false;
#ifdef __3DS__
  // The host bakes terrain heights next to the collision cache; loading them here
  // avoids one collision chunk read per point (thousands at startup).
  if(!wayPoints.empty() && !PortEngine::collisionCacheDir().empty()) {
    std::string path = PortEngine::collisionCachePathForWorld(PortEngine::collisionCacheDir().c_str(), world.name());
    const size_t dot = path.rfind('.');
    if(dot!=std::string::npos)
      path.resize(dot);
    path += ".wp";
    FILE* f = std::fopen(path.c_str(), "rb");
    if(f!=nullptr) {
      std::vector<char> io(65536);
      std::setvbuf(f, io.data(), _IOFBF, io.size());
      PortEngine::WaypointGroundHeader h {};
      bool fileOk = std::fread(&h, 1, sizeof(h), f)==sizeof(h) &&
                    std::memcmp(h.magic, "G3WP", 4)==0 && h.version==2;
      const auto* vobs = world.physic()->vobCollisionPtr();
      unsigned objectFloors = 0;
      auto apply = [&](std::vector<WayPoint>& wp, uint32_t expect) -> bool {
        if(!fileOk || size_t(expect)!=wp.size()) { fileOk = false; return false; }
        for(size_t i=0; i<wp.size(); ++i) {
          PortEngine::WaypointGroundEntry e {};
          if(std::fread(&e, 1, sizeof(e), f)!=sizeof(e)) { fileOk = false; return false; }
          const Vec3 p = wp[i].pos;
          if(std::fabs(e.pos[0]-p.x)>0.05f || std::fabs(e.pos[1]-p.y)>0.05f || std::fabs(e.pos[2]-p.z)>0.05f) {
            fileOk = false;
            return false;
            }
          wp[i].groundPos = e.hasCol ? Vec3(e.ground[0],e.ground[1],e.ground[2]) : p;
          // NPCs use these points too. Check only the segment above the
          // cached terrain, without loading landscape chunks a second time.
          if(vobs!=nullptr) {
            const float to[3] = {p.x, e.hasCol ? e.ground[1] : p.y-20000.f, p.z};
            PortEngine::CollisionHit hit;
            if(to[1]<p.y && vobs->rayDown(e.pos,to,false,hit)) {
              wp[i].groundPos = Vec3(hit.v[0],hit.v[1],hit.v[2]);
              ++objectFloors;
              }
            }
          }
        return true;
        };
      bool allOk = fileOk;
      if(fileOk) {
        preWay   = apply(wayPoints,  h.counts[0]);
        preFree  = apply(freePoints, h.counts[1]);
        if(size_t(h.counts[2])!=startPoints.size()) fileOk = false;
        allOk = fileOk;
        }
      if(!allOk)
        preWay = preFree = false;
      std::fclose(f);
      PortEngine::ogDiag("world waypoint ground file=%s ok=%d way=%d free=%d start=live objectFloors=%u",
                         path.c_str(), allOk ? 1 : 0, preWay ? 1 : 0, preFree ? 1 : 0, objectFloors);
    }
  }
#endif
  adjustWaypoints(wayPoints, preWay);
  adjustWaypoints(freePoints, preFree);
  // G3WP v2 only intersects terrain. A start point can be on a VOB
  // (the Archolos ship), with the seabed far below the actual floor.
  adjustWaypoints(startPoints, false);
  std::sort(indexPoints.begin(),indexPoints.end(),[](const WayPoint* a,const WayPoint* b){
    return a->name<b->name;
    });
#ifdef __3DS__
  for(const auto& start:startPoints) {
    auto wp = findWayPoint(start.name);
    if(wp==nullptr)
      continue;
    auto first = std::lower_bound(indexPoints.begin(),indexPoints.end(),start.name,[](const WayPoint* a, std::string_view b){
      return a->name<b;
      });
    PortEngine::ogDiag("waynet: %s firstFree=%d marker=%.1f,%.1f,%.1f waypoint=%.1f,%.1f,%.1f",
                       start.name.c_str(),int((*first)->isFreePoint()),start.pos.x,start.pos.y,start.pos.z,
                       wp->pos.x,wp->pos.y,wp->pos.z);
    }
#endif

  for(auto& i:freePoints)
    fpInd.push_back(&i);

  std::sort(fpInd.begin(),fpInd.end(),[](const WayPoint* a,const WayPoint* b){
    return a->pos.x < b->pos.x;
    });

  for(auto& i:edges) {
    if(i.a<wayPoints.size() && i.b<wayPoints.size()) {
      auto& a = wayPoints[i.a];
      auto& b = wayPoints[i.b];

      a.connect(b);
      b.connect(a);
      }
    }

  calculateLadderPoints();
  std::vector<WayEdge>().swap(edges);
  gWayGrid.build(wayPoints);
  indexPoints.shrink_to_fit();
  fpInd.shrink_to_fit();
  fpIndex.shrink_to_fit();
  }

const WayPoint *WayMatrix::findWayPoint(const Vec3& at, const std::function<bool(const WayPoint&)>& filter, float maxDist) const {
#ifdef __3DS__
  OgProf _p(43);
#endif
  const WayPoint* ret = nullptr;
#ifdef __3DS__
  uint32_t dbgVisited = 0, dbgFilter = 0;
#endif
  const bool hasLimit = maxDist>=0.f;
  float maxL2 = std::numeric_limits<float>::max();
  if(hasLimit) {
    maxL2 = maxDist*maxDist;
    if(!(maxL2>0.f))
      return nullptr;
    }
  if(gWayGrid.owner==&wayPoints && gWayGrid.nx>0 && gWayGrid.nz>0) {
    const auto& g = gWayGrid;
    float dist = maxL2;
    int cx = int(std::floor((at.x-g.minX)/g.cell));
    int cz = int(std::floor((at.z-g.minZ)/g.cell));
    cx = std::clamp(cx, 0, g.nx-1);
    cz = std::clamp(cz, 0, g.nz-1);
    const int maxR = std::max(std::max(cx, g.nx-1-cx), std::max(cz, g.nz-1-cz));
    auto visitCell = [&](int x, int z) {
      if(x<0 || x>=g.nx || z<0 || z>=g.nz)
        return;
      const size_t ci = size_t(x)*size_t(g.nz) + size_t(z);
      for(uint32_t k=g.start[ci]; k<g.start[ci+1]; ++k) {
        const WayPoint& w = wayPoints[g.items[k]];
        const float l = (w.pos-at).quadLength();
        if(l>=dist)
          continue;
#ifdef __3DS__
        ++dbgVisited;
        ++dbgFilter;
#endif
        if(!filter(w))
          continue;
        ret  = &w;
        dist = l;
        }
      };
    for(int r=0; r<=maxR; ++r) {
      if(r==0) {
        visitCell(cx,cz);
        } else {
        const int x0 = cx-r, x1 = cx+r, z0 = cz-r, z1 = cz+r;
        for(int x=x0; x<=x1; ++x) {
          visitCell(x,z0);
          visitCell(x,z1);
          }
        for(int z=z0+1; z<z1; ++z) {
          visitCell(x0,z);
          visitCell(x1,z);
          }
        }
      if(ret!=nullptr || hasLimit) {
        // Lower bound on the squared xz distance to any unvisited cell.
        const int x0 = cx-r, x1 = cx+r, z0 = cz-r, z1 = cz+r;
        float bound = std::numeric_limits<float>::max();
        if(x0>0) {
          const float b = at.x - (g.minX + float(x0)*g.cell);
          bound = std::min(bound, b*b);
          }
        if(x1<g.nx-1) {
          const float b = (g.minX + float(x1+1)*g.cell) - at.x;
          bound = std::min(bound, b*b);
          }
        if(z0>0) {
          const float b = at.z - (g.minZ + float(z0)*g.cell);
          bound = std::min(bound, b*b);
          }
        if(z1<g.nz-1) {
          const float b = (g.minZ + float(z1+1)*g.cell) - at.z;
          bound = std::min(bound, b*b);
          }
        if(dist<=bound)
          break;
        }
      }
#ifdef __3DS__
    gWmFindVisited = dbgVisited;
    gWmFindFilter  = dbgFilter;
#endif
    return ret;
    }

  float           dist=maxL2;
  for(auto& w:wayPoints) {
    const float l = (w.pos - at).quadLength();
    if(l>=dist)
      continue;
#ifdef __3DS__
    ++dbgVisited;
    ++dbgFilter;
#endif
    if(!filter(w))
      continue;

    ret  = &w;
    dist = l;
    }
#ifdef __3DS__
  gWmFindVisited = dbgVisited;
  gWmFindFilter  = dbgFilter;
#endif
  return ret;
  }

const WayPoint *WayMatrix::findFreePoint(const Vec3& at, std::string_view name, const std::function<bool(const WayPoint&)>& filter) const {
  auto&  index = findFpIndex(name);
  return findFreePoint(at,index,filter);
  }

const WayPoint *WayMatrix::findNextPoint(const Vec3& at) const {
  const WayPoint* ret   = nullptr;
  float           dist  = distanceThreshold;

  dist*=dist;
  for(auto pw:indexPoints){
    auto& w  = *pw;
    auto  dp = w.position()-at;
    float l  = dp.quadLength();

    if(l<dist && !w.isLocked()) {
      ret  = &w;
      dist = l;
      }
    }
  return ret;
  }

void WayMatrix::addFreePoint(const Vec3& pos, const Vec3& dir, std::string_view name) {
  freePoints.emplace_back(pos,dir,name,true);
  }

void WayMatrix::addStartPoint(const Vec3& pos, const Vec3& dir, std::string_view name) {
  startPoints.emplace_back(pos,dir,name,true);
  }

const WayPoint &WayMatrix::startPoint() const {
  if(startPoints.size()>0)
    return startPoints[0];

  for(auto& i:freePoints)
    if(i.name=="START_GOTHIC2")
      return i;

  for(auto& i:freePoints)
    if(i.name=="START")
      return i;

  static WayPoint p(Vec3(),"START");
  return p;
  }

const WayPoint& WayMatrix::deadPoint() const {
  for(auto& i:indexPoints)
    if(i->name=="TOT")
      return *i;
  static WayPoint p(Vec3(-1000,-1000,-1000),"TOT");
  return p;
  }

const WayPoint* WayMatrix::findWayPoint(std::string_view name) const {
  auto it = std::lower_bound(indexPoints.begin(),indexPoints.end(),name,[](const WayPoint* a, std::string_view b){
    return a->name<b;
    });
  // Start markers and free points can share a name with a WayNet node.
  // The sort does not specify which one comes first (Archolos START_KM).
  for(;it!=indexPoints.end() && name==(*it)->name;++it) {
    if(!(*it)->isFreePoint())
      return *it;
    }
  return nullptr;
  }

const WayPoint* WayMatrix::findPoint(std::string_view name, bool inexact) const {
  if(name.empty())
    return nullptr;
  for(size_t i=0; i<startPoints.size(); ++i) {
    auto& sp = startPoints[startPoints.size()-1-i];
    if(name==sp.name)
      return &sp;
    }
  auto it = std::lower_bound(indexPoints.begin(),indexPoints.end(),name,[](const WayPoint* a, std::string_view b){
    return a->name<b;
    });
  if(it!=indexPoints.end() && name==(*it)->name)
    return *it;
  if(!inexact)
    return nullptr;
  for(auto i:indexPoints)
    if(i->checkName(name))
      return i;
  return nullptr;
  }

void WayMatrix::marchPoints(DbgPainter &p) const {
  static bool ddraw=false;
  if(!ddraw)
    return;
  static bool fp = true;
  static bool sp = false;
  auto *ppoints = &wayPoints;
  if (fp)
    ppoints = &freePoints;
  if (sp)
    ppoints = &startPoints;

  auto &points = *ppoints;
  int id = 0;
  for(auto& i:points) {
    float x = i.pos.x, y = i.pos.y, z = i.pos.z;
    p.mvp.project(x,y,z);
    if(z<0.f || z>1.f)
      continue;

    x = (0.5f*x+0.5f)*float(p.w);
    y = (0.5f*y+0.5f)*float(p.h);

    p.setBrush(Tempest::Color(1,0,0,1));
    p.painter.drawRect(int(x),int(y),4,4);

    p.drawText(int(x),int(y),(i.name+" #"+std::to_string(id)).c_str());
    ++id;
    }
  }

void WayMatrix::adjustWaypoints(std::vector<WayPoint> &wp, bool precomputed) {
  for(auto& w:wp)
    indexPoints.push_back(&w);
  if(precomputed)
    return;
  if(wp.size()>1) {
    // Query the collision cache in spatial order: way points are spread over
    // the whole world, and per-point random order used to reload the same
    // 40 m chunks from the SD card over and over (16+ s on the 3DS).
    std::vector<uint32_t> order(wp.size());
    for(size_t i=0; i<order.size(); ++i)
      order[i] = uint32_t(i);
    std::sort(order.begin(),order.end(),[&wp](uint32_t a, uint32_t b){
      const auto& pa = wp[a].pos;
      const auto& pb = wp[b].pos;
      const int ax = int(std::floor(pa.x/4000.f)), bx = int(std::floor(pb.x/4000.f));
      if(ax!=bx) return ax<bx;
      const int az = int(std::floor(pa.z/4000.f)), bz = int(std::floor(pb.z/4000.f));
      if(az!=bz) return az<bz;
      return a<b;
      });
    for(uint32_t idx: order) {
      auto& w = wp[idx];
      auto ray = world.physic()->landRay(w.position());
      if(ray.hasCol) {
        //NOTE: what about water?
        w.groundPos = ray.v;
        } else {
        // some way-point are underground
        w.groundPos = w.pos;
        }
      }
    } else {
    for(auto& w:wp) {
      auto ray = world.physic()->landRay(w.position());
      if(ray.hasCol) {
        //NOTE: what about water?
        w.groundPos = ray.v;
        } else {
        // some way-point are underground
        w.groundPos = w.pos;
        }
      }
    }
  }

void WayMatrix::calculateLadderPoints() {
  static const float dist = 100.f;
  for(uint32_t i=0;;++i) {
    auto inter = world.mobsiById(i);
    if(inter==nullptr)
      break;
    if(!inter->isLadder())
      continue;
    auto box = inter->bBox();
    for(auto& e:edges) {
      if(e.a>=wayPoints.size() || e.b>=wayPoints.size() || e.a==e.b)
        continue;
      auto& a     = wayPoints[e.a], b    = wayPoints[e.b];
      Vec3  posA  = a.position(),   posB = b.position();
      Vec3  dTopA = box[1] - posA;
      Vec3  dBotA = box[0] - posA;
      Vec3  dBA   = posB - posA;
      if(dBA.x<0)
        std::swap(dTopA.x,dBotA.x);
      if(dBA.y<0)
        std::swap(dTopA.y,dBotA.y);
      if(dBA.z<0)
        std::swap(dTopA.z,dBotA.z);
      float max = std::min({dTopA.x/dBA.x,dTopA.y/dBA.y,dTopA.z/dBA.z});
      float min = std::max({dBotA.x/dBA.x,dBotA.y/dBA.y,dBotA.z/dBA.z});
      if(max<min || max<0.f || min>1.f)
        continue;
      float dy = 0.5f * std::abs(box[0].y+box[1].y-posA.y-posB.y);
      if(dy<dist) {
        wayPoints[e.a].ladder = inter;
        wayPoints[e.b].ladder = inter;
        break;
        }
      }
    }
  }

const WayMatrix::FpIndex &WayMatrix::findFpIndex(std::string_view name) const {
  auto it = std::lower_bound(fpIndex.begin(),fpIndex.end(),name,[](FpIndex& l, std::string_view r){
    return l.key<r;
    });
  if(it!=fpIndex.end() && it->key==name){
    return *it;
    }

  FpIndex id;
  id.key = name;
  for(auto& w:freePoints){
    if(!w.checkName(name))
      continue;
    id.index.push_back(&w);
    }
  // TODO: good index, not sort by 'x' :)
  std::sort(id.index.begin(),id.index.end(),[](const WayPoint* a,const WayPoint* b){
    return a->pos.x < b->pos.x;
    });

  it = fpIndex.insert(it,std::move(id));
  return *it;
  }

const WayPoint *WayMatrix::findFreePoint(const Vec3& at, const FpIndex& ind,
                                         const std::function<bool(const WayPoint&)>& filter) const {
#ifdef __3DS__
  OgProf _p(45);
#endif
  float R = distanceThreshold;
  auto b = std::lower_bound(ind.index.begin(),ind.index.end(), at.x-R ,[](const WayPoint *a, float b){
    return a->pos.x < b;
    });
  auto e = std::upper_bound(ind.index.begin(),ind.index.end(), at.x+R ,[](float a,const WayPoint *b){
    return a < b->pos.x;
    });

  // Test the nearest candidates first: the visibility filter raycasts, and
  // upstream tested them in x order, often firing dozens of rays for points
  // that would be rejected as farther anyway.
  struct Cand final { float d; const WayPoint* p; };
  static std::vector<Cand> cand;
  cand.clear();
  const float R2 = R*R;
  for(auto i=b;i!=e;++i) {
    const WayPoint* w = *i;
    if(!w->isFreePoint())
      continue;
    const float l = (w->pos - at).quadLength();
    if(l>=R2)
      continue;
    cand.push_back(Cand{l,w});
    }
  std::sort(cand.begin(), cand.end(), [](const Cand& a, const Cand& b) {
    if(a.d!=b.d) return a.d<b.d;
    return a.p<b.p;
    });
  for(auto& c:cand) {
    if(filter(*c.p))
      return c.p;
    }
  return nullptr;
  }

WayPath WayMatrix::wayTo(const WayPoint** begin, size_t beginSz, const Tempest::Vec3 exactBegin, const WayPoint& end) const {
#ifdef __3DS__
  OgProf _p(44);
#endif
  if(beginSz==0)
    return WayPath();

  intptr_t endId = std::distance<const WayPoint*>(&wayPoints[0],&end);
  if(endId<0 || size_t(endId)>=wayPoints.size()){
    if(!end.isConnected()) {
      // free-point
      WayPath ret;
      ret.add(end);
      return ret;
      }
    return WayPath();
    }

  pathGen++;
  if(pathGen==1){
    // new cycle
    for(auto& i:wayPoints)
      i.pathGen=0;
    }

  // Upstream runs a full-graph wave relaxation from the destination and only
  // stops once every start point is reached - ~60k edges on every call, which
  // took tens of milliseconds per NPC on the 3DS. Use A* with a Euclidean
  // heuristic towards the start points instead; the result is a shortest path
  // along the same way-net.
  struct HeapNode final {
    int32_t f;
    int32_t g;
    const WayPoint* p;
    };
  struct HeapCmp final {
    bool operator()(const HeapNode& a, const HeapNode& b) const { return a.f>b.f; }
    };
  static std::vector<HeapNode> heap;
  static std::vector<float>    goalDist;

  const uint16_t gen = pathGen;
  goalDist.resize(beginSz);
  for(size_t i=0; i<beginSz; ++i)
    goalDist[i] = (exactBegin - begin[i]->position()).length();

  auto heuristic = [&](const WayPoint* p) -> int32_t {
    float best = std::numeric_limits<float>::max();
    for(size_t i=0; i<beginSz; ++i) {
      const float d = std::sqrt(p->qDistTo(begin[i]->position()))*0.9f + goalDist[i];
      if(d<best)
        best = d;
      }
    if(!(best<std::numeric_limits<float>::max()))
      return 0;
    if(best>=2147000000.f)
      return 2147000000;
    return int32_t(best);
    };

  heap.clear();
  if(heap.capacity()<1024)
    heap.reserve(1024);
#ifdef __3DS__
  uint32_t dbgExpanded = 0, dbgPushed = 0;
#endif

  end.pathLen = 0;
  end.pathGen = gen;
  heap.push_back(HeapNode{heuristic(&end),0,&end});
#ifdef __3DS__
  ++dbgPushed;
#endif

  int32_t         bestTotal = std::numeric_limits<int32_t>::max();
  const WayPoint* bestBegin = nullptr;

  while(!heap.empty()) {
    std::pop_heap(heap.begin(),heap.end(),HeapCmp());
    const HeapNode cur = heap.back();
    heap.pop_back();

    if(cur.p->pathGen!=gen || cur.p->pathLen!=cur.g)
      continue;
#ifdef __3DS__
    ++dbgExpanded;
#endif
    if(cur.f>=bestTotal)
      break;

    for(size_t i=0; i<beginSz; ++i) {
      if(begin[i]==cur.p) {
        const int32_t total = cur.g + int32_t(goalDist[i]);
        if(total<bestTotal) {
          bestTotal = total;
          bestBegin = cur.p;
          }
        break;
        }
      }

    for(auto i: cur.p->connections()) {
      const WayPoint* w = i.point;
      if(w==nullptr)
        continue;
      const int32_t ng = cur.g + i.len;
      if(w->pathGen!=gen || ng<w->pathLen) {
        w->pathLen = ng;
        w->pathGen = gen;
        const int32_t f = ng + heuristic(w);
        heap.push_back(HeapNode{f,ng,w});
        std::push_heap(heap.begin(),heap.end(),HeapCmp());
#ifdef __3DS__
        ++dbgPushed;
#endif
        }
      }
    }

  if(bestBegin==nullptr) {
#ifdef __3DS__
    gWmWayExpanded = dbgExpanded; gWmWayPushed = dbgPushed; gWmWayPathLen = 0;
#endif
    return WayPath();
    }
  const WayPoint* first = bestBegin;

  WayPath ret;
  ret.add(*first);
#ifdef __3DS__
  uint32_t dbgPathLen = 1;
#endif
  const WayPoint* current = first;
  while(current!=&end) {
    int32_t l0 = current->pathLen, l1=l0;

    const WayPoint* next=nullptr;
    for(auto i:current->connections()){
      if(i.point->pathGen==pathGen && i.point->pathLen+i.len<=l0 && i.point->pathLen<l1){
        next = i.point;
        l1   = i.point->pathLen;
        }
      }
    if(next==nullptr) {
#ifdef __3DS__
      gWmWayExpanded = dbgExpanded; gWmWayPushed = dbgPushed; gWmWayPathLen = 0;
#endif
      return WayPath();
      }
    ret.add(*next);
#ifdef __3DS__
    ++dbgPathLen;
#endif
    current=next;
    }

  ret.reverse();
#ifdef __3DS__
  gWmWayExpanded = dbgExpanded; gWmWayPushed = dbgPushed; gWmWayPathLen = dbgPathLen;
#endif
  return ret;
  }
