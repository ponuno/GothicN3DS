// Standalone equivalence test for platform/rg52/rg52_npc_body_list.inc.
//
// It compiles the actual optimized NpcBodyList implementation (with minimal
// host stubs for Bullet/Tempest) next to a verbatim copy of the upstream
// NpcBodyList algorithm, drives both with identical random operations and
// compares every observable result bit-for-bit, including collision normals,
// depths, selected NPC pointers, ray tests and internal list order.
//
// Build (host, no main project build required):
//   g++ -std=c++20 -O2 -Wall -Wextra -I platform/rg52 platform/rg52/test_npc_body_list.cpp -o test_npc_body_list

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "../../third_party/OpenGothic/lib/Tempest/Engine/utility/utility.h"

using btScalar = float;

struct btCollisionShape {
  virtual ~btCollisionShape() = default;
  };

struct HumShape : btCollisionShape {
  HumShape(btScalar, btScalar) {}
  };

struct btTransform {
  void setIdentity() {}
  };

struct btCollisionObject {
  enum { CF_NO_CONTACT_RESPONSE = 1 };
  };

class Npc {
  public:
    int id = 0;
  };

namespace {
constexpr double kPi     = 3.14159265358979323846;
constexpr double kHalfPi = 1.57079632679489661923;
}

class DynamicWorld {
  public:
    enum Category {
      C_Null      = 1,
      C_Landscape = 2,
      C_Water     = 3,
      C_Object    = 4,
      C_Ghost     = 5,
      C_Item      = 6,
      C_Movable   = 7,
      };

    struct NpcBody;
    struct NpcBodyList;

    struct NpcItem {
      DynamicWorld* owner = nullptr;
      NpcBody*      obj   = nullptr;
      };

    struct CollisionTest {
      Tempest::Vec3 partial = {};
      Tempest::Vec3 normal  = {};
      bool          preFall = false;
      void*         vob     = nullptr;
      Npc*          npc     = nullptr;
      float         npcCol  = 0.f;
      bool          landCol = false;
      };
  };

struct DynamicWorld::NpcBody {
  explicit NpcBody(btCollisionShape* shape):shape(shape) {}
  ~NpcBody() { delete shape; }

  btCollisionShape* shape = nullptr;
  void*             user  = nullptr;

  Tempest::Vec3 pos      = {};
  float         h        = 0;
  float         gPadd    = 0.f;
  float         stepSz   = 0.f;
  bool          enable   = true;
  size_t        frozen   = size_t(-1);
  uint64_t      lastMove = 0;

  // relevant for npc-to-npc collison
  float         angle    = 0;
  float         rgCos    = 1.f;
  float         rgSin    = 0.f;
  Tempest::Vec3 bboxCen  = {};
  Tempest::Vec3 bboxSize = {};
  float         maxRXZ   = 0;
  float         maxRY    = 0;
  float         maxR     = 0;

  uint32_t      rgBodyOrder = 0;
  int32_t       rgCX     = 0;
  int32_t       rgCZ     = 0;
  NpcBody*      rgPrev   = nullptr;
  NpcBody*      rgNext   = nullptr;
  bool          rgInGrid = false;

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
    return reinterpret_cast<Npc*>(user);
    }

  auto groundOffset() const {
    const float extPadding = 15.f;
    return h*0.5f + gPadd*0.5f + extPadding;
    }

  void setPosition(const Tempest::Vec3& p) {
    pos = p;
    }

  void setUserPointer(void* p) { user = p; }
  void setWorldTransform(const btTransform&) {}
  void setUserIndex(int) {}
  void setCollisionFlags(int) {}
  };

// Include the real optimized implementation under test.
#include "rg52_npc_body_list.inc"

// ---------------------------------------------------------------------------
// Verbatim upstream NpcBodyList (reference), adapted only for the host stubs.
// ---------------------------------------------------------------------------
struct RefNpcBodyList final {
  struct Record final {
    DynamicWorld::NpcBody* body = nullptr;
    float    x    = 0.f;
    };

  RefNpcBodyList(DynamicWorld& wrld):wrld(wrld){
    body  .reserve(1024);
    frozen.reserve(1024);
    }

  DynamicWorld::NpcBody* create(const Tempest::Vec3 &min, const Tempest::Vec3 &max) {
    auto  size    = max - min;
    float radius  = std::min(size.y*0.5f, std::min(size.x, size.z))*0.5f;
    float height  = size.y;

    float ghostPadding = height*0.5f;
    float cHeight      = std::max(height-2.f*radius-ghostPadding, 0.f);

    btCollisionShape* shape = new HumShape(radius, cHeight);
    DynamicWorld::NpcBody* obj = new DynamicWorld::NpcBody(shape);

    btTransform trans;
    trans.setIdentity();
    obj->setWorldTransform(trans);
    obj->setUserIndex(DynamicWorld::C_Ghost);
    obj->setCollisionFlags(btCollisionObject::CF_NO_CONTACT_RESPONSE);

    obj->h      = height;
    obj->gPadd  = ghostPadding;

    obj->bboxCen  = (max+min)*0.5f;
    obj->bboxSize = (max-min)*0.5f;

    obj->stepSz   = radius;
    obj->stepSz   = std::min(obj->stepSz, std::abs(max.x));
    obj->stepSz   = std::min(obj->stepSz, std::abs(min.x));
    obj->stepSz   = std::min(obj->stepSz, std::abs(max.z));
    obj->stepSz   = std::min(obj->stepSz, std::abs(min.z));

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

  void add(DynamicWorld::NpcBody* b){
    Record r;
    r.body = b;
    r.x    = b->pos.x;
    body.push_back(r);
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
        } else {
        arr[i]=arr.back();
        arr.pop_back();
        }
      return true;
      }
    return false;
    }

  void onMove(DynamicWorld::NpcBody& n){
    if(n.frozen==size_t(-1)) {
      n.lastMove = tick;
      return;
      }

    auto&       fr = frozen[n.frozen];
    const float x  = fr.x;
    if((n.frozen==0 || frozen[n.frozen-1].x<x) &&
       (n.frozen+1==frozen.size() || x<frozen[n.frozen+1].x)) {
      fr.x = fr.body->pos.x;
      return;
      }

    fr.body = nullptr;

    Record r;
    r.body = &n;
    body.push_back(r);

    n.lastMove = tick;
    n.frozen   = size_t(-1);
    }

  float raySphereTest(const Tempest::Vec3& origin, const Tempest::Vec3& dir, const Tempest::Vec3& sphere, float R) const {
    auto oc = origin - sphere;
    float a = 1.f;
    float b = 2.0f * Tempest::Vec3::dotProduct(oc, dir);
    float c = Tempest::Vec3::dotProduct(oc,oc) - R*R;
    float discriminant = b * b - 4 * a * c;
    if(discriminant < 0)
      return -1;
    float t0 = (-b - std::sqrt(discriminant)) / (2.0f * a);
    float t1 = (-b + std::sqrt(discriminant)) / (2.0f * a);
    if(t0 > 0)
      return t0;
    if(t1 > 0)
      return t1;
    return -1;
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

  bool rayTest(DynamicWorld::NpcBody& npc, const Tempest::Vec3& s, const Tempest::Vec3& dir, float tMax, float extR, float& proj) {
    if(!npc.enable)
      return false;

    if(raySphereTest(s, dir, npc.pos, npc.maxR+extR)<0.f)
      return false;

    const float acos = std::cos(npc.angle), asin = std::sin(npc.angle);
    const auto  pos  = npc.pos + npc.offsetCenter(acos, asin);

    static float multiplyer = 2;
    const float t = rayEllipseTest(s, dir, pos, npc.bboxSize*multiplyer+extR);
    if(t<0.f || t>=tMax)
      return false;
    proj = t;
    return true;
    }

  auto rayTest(const Tempest::Vec3& s, const Tempest::Vec3& e, float extR, const Npc* except) {
    DynamicWorld::NpcBody* ret = nullptr;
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
    static bool disable=false;
    if(disable)
      return false;

    const DynamicWorld::NpcBody* pn = obj.obj;
    if(pn==nullptr)
      return false;

    const DynamicWorld::NpcBody& n = *pn;
    if(hasCollision(n,frozen,normal,npc,colDepth,true))
      return true;
    return hasCollision(n,body,normal,npc,colDepth,false);
    }

  bool hasCollision(const DynamicWorld::NpcBody& n, const std::vector<Record>& arr, Tempest::Vec3& normal, Npc*& npc, float& colDepth, bool sorted) const {
    auto l = arr.begin();
    auto r = arr.end();

    if(sorted) {
      const float dX = maxRXZ + n.maxRXZ;
      l = std::lower_bound(arr.begin(),arr.end(),n.pos.x-dX,[](const Record& b,float x){ return b.x<x; });
      r = std::upper_bound(arr.begin(),arr.end(),n.pos.x+dX,[](float x,const Record& b){ return x<b.x; });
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

  bool hasCollision(const DynamicWorld::NpcBody& a, const DynamicWorld::NpcBody& b, Tempest::Vec3& normal, float& colDepth) const {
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
    for(size_t i=0;i<body.size();) {
      if(body[i].body->lastMove!=tick){
        auto b = body[i];
        body[i]=body.back();
        body.pop_back();

        b.x = b.body->pos.x;
        frozen.push_back(b);
        } else {
        ++i;
        }
      }

    for(size_t i=0;i<frozen.size();) {
      if(frozen[i].body==nullptr) {
        frozen[i]=frozen.back();
        frozen.pop_back();
        }
      else if(frozen[i].body->lastMove==tick){
        frozen[i].body->frozen=size_t(-1);
        body.push_back(frozen[i]);
        frozen[i]=frozen.back();
        frozen.pop_back();
        }
      else {
        ++i;
        }
      }

    adjustSort();
    tick++;
    }

  DynamicWorld&         wrld;
  std::vector<Record>   body, frozen;

  uint64_t              tick   = 0;
  float                 maxRXZ = 0;
  float                 maxRY  = 0;
  };

// ---------------------------------------------------------------------------
// Test harness
// ---------------------------------------------------------------------------
using OptList = DynamicWorld::NpcBodyList;
using RefList = RefNpcBodyList;

static Npc fakeNpcs[8192];
static int failures = 0;
static uint64_t checks = 0;

static bool fbits(float a, float b) {
  uint32_t ua = 0, ub = 0;
  std::memcpy(&ua,&a,sizeof(ua));
  std::memcpy(&ub,&b,sizeof(ub));
  return ua==ub;
  }

static void fail(const char* what, const char* detail = "") {
  ++failures;
  if(failures<=20)
    std::fprintf(stderr, "FAIL %s %s\n", what, detail);
  }

static void check(bool ok, const char* what, const char* detail = "") {
  ++checks;
  if(!ok)
    fail(what, detail);
  }

static void setRotation(DynamicWorld::NpcBody& b, float deg) {
  b.angle = float(deg*kPi)/180.f - float(kHalfPi);
  b.rgCos = std::cos(b.angle);
  b.rgSin = std::sin(b.angle);
  }

template<class List>
struct Harness {
  DynamicWorld          world;
  List                  list;
  std::vector<DynamicWorld::NpcBody*> slots;
  std::vector<DynamicWorld::NpcBody*> owned;

  Harness():list(world) {}
  ~Harness() {
    for(auto* p:owned)
      delete p;
    }

  int create(float minx, float miny, float minz,
             float maxx, float maxy, float maxz, int npcId) {
    auto* b = list.create({minx,miny,minz},{maxx,maxy,maxz});
    b->setUserPointer(&fakeNpcs[npcId]);
    slots.push_back(b);
    owned.push_back(b);
    return int(slots.size()-1);
    }

  bool delSlot(int s) {
    auto* b = slots[s];
    bool ret = list.del(b);
    slots[s] = nullptr;
    return ret;
    }
  };

struct ColResult {
  bool          ret   = false;
  Tempest::Vec3 normal = {};
  Npc*          npc   = nullptr;
  float         depth = 0.f;
  };

static ColResult itemCol(DynamicWorld::NpcBodyList& list, DynamicWorld& world,
                         DynamicWorld::NpcBody* b, Tempest::Vec3 normal={}, float depth=0.f, Npc* npc=nullptr) {
  DynamicWorld::NpcItem it;
  it.owner = &world;
  it.obj   = b;
  ColResult r;
  r.normal = normal;
  r.depth  = depth;
  r.npc    = npc;
  r.ret    = list.hasCollision(it,r.normal,r.npc,r.depth);
  return r;
  }

static ColResult itemColRef(RefNpcBodyList& list, DynamicWorld& world,
                            DynamicWorld::NpcBody* b, Tempest::Vec3 normal={}, float depth=0.f, Npc* npc=nullptr) {
  DynamicWorld::NpcItem it;
  it.owner = &world;
  it.obj   = b;
  ColResult r;
  r.normal = normal;
  r.depth  = depth;
  r.npc    = npc;
  r.ret    = list.hasCollision(it,r.normal,r.npc,r.depth);
  return r;
  }

static void compareCol(const ColResult& a, const ColResult& b, const char* what) {
  ++checks;
  bool ok = a.ret==b.ret &&
            fbits(a.normal.x,b.normal.x) && fbits(a.normal.y,b.normal.y) && fbits(a.normal.z,b.normal.z) &&
            fbits(a.depth,b.depth) && a.npc==b.npc;
  if(!ok) {
    ++failures;
    if(failures<=20)
      std::fprintf(stderr,
        "FAIL %s: ret %d/%d normal(%.9g,%.9g,%.9g)/(%.9g,%.9g,%.9g) depth %.9g/%.9g npc %p/%p\n",
        what, int(a.ret), int(b.ret),
        a.normal.x,a.normal.y,a.normal.z, b.normal.x,b.normal.y,b.normal.z,
        a.depth,b.depth,(void*)a.npc,(void*)b.npc);
    }
  }

static int slotOf(const std::vector<DynamicWorld::NpcBody*>& slots, const DynamicWorld::NpcBody* b) {
  if(b==nullptr)
    return -1;
  for(size_t i=0;i<slots.size();++i)
    if(slots[i]==b)
      return int(i);
  return -2;
  }

static void compareState(Harness<OptList>& o, Harness<RefList>& r) {
  ++checks;
  bool ok = o.list.body.size()==r.list.body.size() &&
            o.list.frozen.size()==r.list.frozen.size() &&
            o.list.tick==r.list.tick &&
            fbits(o.list.maxRXZ,r.list.maxRXZ) && fbits(o.list.maxRY,r.list.maxRY);
  if(ok) {
    for(size_t i=0;i<o.list.body.size();++i) {
      if(slotOf(o.slots,o.list.body[i].body)!=slotOf(r.slots,r.list.body[i].body) ||
         !fbits(o.list.body[i].x,r.list.body[i].x)) { ok=false; break; }
      }
    }
  if(ok) {
    for(size_t i=0;i<o.list.frozen.size();++i) {
      if(slotOf(o.slots,o.list.frozen[i].body)!=slotOf(r.slots,r.list.frozen[i].body) ||
         !fbits(o.list.frozen[i].x,r.list.frozen[i].x)) { ok=false; break; }
      }
    }
  if(ok) {
    for(size_t i=0;i<o.slots.size();++i) {
      auto* a = o.slots[i];
      auto* b = r.slots[i];
      if((a==nullptr)!=(b==nullptr)) { ok=false; break; }
      if(a==nullptr) continue;
      if(a->frozen!=b->frozen || a->lastMove!=b->lastMove) { ok=false; break; }
      if(!fbits(a->pos.x,b->pos.x) || !fbits(a->pos.y,b->pos.y) || !fbits(a->pos.z,b->pos.z)) { ok=false; break; }
      }
    }
  ++checks;
  if(!ok) {
    ++failures;
    if(failures<=20)
      std::fprintf(stderr, "FAIL state mismatch opt body=%zu frozen=%zu ref body=%zu frozen=%zu tick=%llu/%llu\n",
        o.list.body.size(),o.list.frozen.size(),r.list.body.size(),r.list.frozen.size(),
        (unsigned long long)o.list.tick,(unsigned long long)r.list.tick);
    }
  }

static void checkGridInvariant(Harness<OptList>& o) {
  ++checks;
  size_t gridCount = 0;
  bool ok = true;
  const char* reason = "";
  std::vector<DynamicWorld::NpcBody*> seen;
  seen.reserve(1024);
  for(uint32_t bi=0; bi<OptList::RG_GRID_BUCKETS && ok; ++bi) {
    DynamicWorld::NpcBody* prev = nullptr;
    for(auto* b=o.list.gridHead[bi]; b!=nullptr; b=b->rgNext) {
      if(prev!=nullptr && b->rgPrev!=prev) { ok=false; reason="prevlink"; break; }
      if(!b->rgInGrid) { ok=false; reason="notInGrid"; break; }
      if(OptList::gridBucket(b->rgCX,b->rgCZ)!=bi) { ok=false; reason="bucket"; break; }
      if(b->rgCX!=OptList::gridCoord(b->pos.x) || b->rgCZ!=OptList::gridCoord(b->pos.z)) { ok=false; reason="cell"; break; }
      if(std::find(seen.begin(),seen.end(),b)!=seen.end()) { ok=false; reason="dup"; break; }
      seen.push_back(b);
      ++gridCount;
      prev = b;
      }
    if(ok && prev!=nullptr && prev->rgNext!=nullptr) { ok=false; reason="tail"; }
    }
  if(ok && gridCount!=o.list.gridCount) { ok=false; reason="gridCountField"; }
  if(ok && o.list.gridCount==o.list.body.size()) {
    for(size_t i=0;i<o.slots.size();++i) {
      auto* b = o.slots[i];
      if(b==nullptr) continue;
      size_t inBody = 0;
      size_t inFrozen = 0;
      for(const auto& rec:o.list.body)
        if(rec.body==b) ++inBody;
      for(const auto& rec:o.list.frozen)
        if(rec.body==b) ++inFrozen;
      if(inBody>1) { ok=false; reason="dupBody"; break; }
      if((inBody!=0) != b->rgInGrid) {
        ok=false; reason="member";
        if(failures<5) std::fprintf(stderr,"  slot %zu inBody=%zu inFrozen=%zu inGrid=%d frozen=%zu tick=%llu pos=(%.3f,%.3f,%.3f)\n", i, inBody, inFrozen, int(b->rgInGrid), b->frozen, (unsigned long long)o.list.tick, b->pos.x,b->pos.y,b->pos.z);
        break;
        }
      }
    }
  if(ok && gridCount!=o.list.body.size() && o.list.gridCount==o.list.body.size()) { ok = false; reason="count"; }
  ++checks;
  if(!ok) {
    ++failures;
    if(failures<=20)
      std::fprintf(stderr, "FAIL grid invariant (%s) gridCount=%zu body=%zu frozen=%zu tick=%llu\n",
                   reason, gridCount,o.list.body.size(),o.list.frozen.size(),(unsigned long long)o.list.tick);
    }
  }

static void createSame(Harness<OptList>& o, Harness<RefList>& r,
                       float minx, float miny, float minz,
                       float maxx, float maxy, float maxz,
                       Tempest::Vec3 pos, float deg, int npcId, bool move=true) {
  int so = o.create(minx,miny,minz,maxx,maxy,maxz,npcId);
  int sr = r.create(minx,miny,minz,maxx,maxy,maxz,npcId);
  check(so==sr,"create slot");
  auto* bo = o.slots.back();
  auto* br = r.slots.back();
  bo->setPosition(pos);
  br->setPosition(pos);
  setRotation(*bo,deg);
  setRotation(*br,deg);
  if(move) {
    o.list.onMove(*bo);
    r.list.onMove(*br);
    }
  }

static void moveSame(Harness<OptList>& o, Harness<RefList>& r, int slot, Tempest::Vec3 pos) {
  auto* bo = o.slots[slot];
  auto* br = r.slots[slot];
  bo->setPosition(pos);
  br->setPosition(pos);
  o.list.onMove(*bo);
  r.list.onMove(*br);
  }

static void rotSame(Harness<OptList>& o, Harness<RefList>& r, int slot, float deg) {
  setRotation(*o.slots[slot],deg);
  setRotation(*r.slots[slot],deg);
  }

static void tickSame(Harness<OptList>& o, Harness<RefList>& r) {
  o.list.tickAabbs();
  r.list.tickAabbs();
  compareState(o,r);
  checkGridInvariant(o);
  }

static void compareItemCol(Harness<OptList>& o, Harness<RefList>& r, int slot,
                           Tempest::Vec3 normal={}, float depth=0.f, Npc* npc=nullptr,
                           const char* what="itemCol") {
  ColResult a = itemCol(o.list,o.world,o.slots[slot],normal,depth,npc);
  ColResult b = itemColRef(r.list,r.world,r.slots[slot],normal,depth,npc);
  compareCol(a,b,what);
  }

static void comparePairCol(Harness<OptList>& o, Harness<RefList>& r, int sa, int sb,
                           Tempest::Vec3 normal={}, float depth=0.f) {
  auto* oa = o.slots[sa];
  auto* ob = o.slots[sb];
  auto* ra = r.slots[sa];
  auto* rb = r.slots[sb];
  Tempest::Vec3 na = normal, nb = normal;
  float da = depth, db = depth;
  bool xa = o.list.hasCollision(*oa,*ob,na,da);
  bool xb = r.list.hasCollision(*ra,*rb,nb,db);
  ColResult ca{xa,na,nullptr,da};
  ColResult cb{xb,nb,nullptr,db};
  compareCol(ca,cb,"pairCol");
  }

static void compareRayAll(Harness<OptList>& o, Harness<RefList>& r,
                          Tempest::Vec3 s, Tempest::Vec3 e, float extR, const Npc* except) {
  auto* a = o.list.rayTest(s,e,extR,except);
  auto* b = r.list.rayTest(s,e,extR,except);
  check(slotOf(o.slots,a)==slotOf(r.slots,b),"rayAll result");
  }

static void compareRayOne(Harness<OptList>& o, Harness<RefList>& r, int slot,
                          Tempest::Vec3 s, Tempest::Vec3 dir, float tMax, float extR) {
  float pa = 0.f, pb = 0.f;
  bool a = o.list.rayTest(*o.slots[slot],s,dir,tMax,extR,pa);
  bool b = r.list.rayTest(*r.slots[slot],s,dir,tMax,extR,pb);
  check(a==b && fbits(pa,pb),"rayOne");
  }

static bool testBasicBoundaries() {
  Harness<OptList> o;
  Harness<RefList> r;
  // Identical 20x20x20 boxes: maxRXZ=10, maxRY=20, pair XZ limit=20.
  createSame(o,r,-10,0,-10,10,20,10,{0,0,0},0,1);
  createSame(o,r,-10,0,-10,10,20,10,{20,0,0},0,2);
  tickSame(o,r);
  // At exact XZ distance equality the strict '<' pair test must not hit.
  compareItemCol(o,r,0,{},{},nullptr,"boundary-x-eq");
  compareItemCol(o,r,1,{},{},nullptr,"boundary-x-eq2");
  moveSame(o,r,1,{19.999f,0,0});
  compareItemCol(o,r,0,{},{},nullptr,"boundary-x-inside");
  compareItemCol(o,r,1,{},{},nullptr,"boundary-x-inside2");
  // Exact y limit equality: y filter uses '>', so proceeds to ellipse test.
  moveSame(o,r,1,{0,40,0});
  compareItemCol(o,r,0,{},{},nullptr,"boundary-y-eq");
  moveSame(o,r,1,{0,40.001f,0});
  compareItemCol(o,r,0,{},{},nullptr,"boundary-y-out");
  // Same position (dlen==0 fallback).
  moveSame(o,r,1,{0,0,0});
  compareItemCol(o,r,0,{},{},nullptr,"same-pos");
  // Rotation values and rotated ellipse boundaries.
  for(float deg : {0.f, 30.f, 45.f, 90.f, 135.f, 180.f, -45.f, 270.f}) {
    rotSame(o,r,0,deg);
    rotSame(o,r,1,deg*0.5f);
    moveSame(o,r,0,{0,0,0});
    moveSame(o,r,1,{12,0,3});
    compareItemCol(o,r,0,{},{},nullptr,"rot-boundary");
    }
  // Cell boundary crossing around +256 and -256, plus negative coordinates,
  // with enough active bodies to use the spatial grid.
  for(float bx : {255.5f, 256.0f, 256.5f, 0.5f, -0.5f, -256.0f, -256.5f}) {
    Harness<OptList> oo;
    Harness<RefList> rr;
    for(int i=0;i<36;++i) {
      float ox = float((i%6)-2)*7.5f + bx;
      float oz = float((i/6)-2)*6.0f + 1.f;
      createSame(oo,rr,-10,0,-10,10,20,10,{ox,0,oz},float((i*41)%360),10+i);
      }
    tickSame(oo,rr);
    for(int s=0;s<36;s+=5)
      compareItemCol(oo,rr,s,{},{},nullptr,"cell-boundary");
    for(int a=0;a<36;a+=7)
      for(int b=0;b<36;b+=5)
        comparePairCol(oo,rr,a,b);
    }
  // Active body count <=1 quirk: single body tests false.
  {
    Harness<OptList> oo;
    Harness<RefList> rr;
    createSame(oo,rr,-10,0,-10,10,20,10,{0,0,0},0,20);
    compareItemCol(oo,rr,0,{},{},nullptr,"single-body");
    createSame(oo,rr,-10,0,-10,10,20,10,{5,0,0},0,21);
    compareItemCol(oo,rr,0,{},{},nullptr,"two-bodies");
    }
  // Delete / recreate while frozen and while moving, body-order refresh.
  {
    Harness<OptList> oo;
    Harness<RefList> rr;
    for(int i=0;i<12;++i)
      createSame(oo,rr,-8,0,-8,8,20,8,{float(i%4)*9.f,0,float(i/4)*9.f},float(i*17),100+i);
    tickSame(oo,rr);
    tickSame(oo,rr); // all now frozen (no moves)
    // Move one frozen body far -> ordered branch changes fr.x, next breaks order.
    moveSame(oo,rr,3,{500,0,500});
    moveSame(oo,rr,3,{600,0,500});
    tickSame(oo,rr);
    // Delete frozen/moving bodies in various order.
    int dels[] = {0,5,11,2,3,7};
    for(int d:dels) {
      bool a = oo.delSlot(d);
      bool b = rr.delSlot(d);
      check(a==b,"del result");
      compareState(oo,rr);
      checkGridInvariant(oo);
      }
    for(int s=0;s<12;++s)
      if(oo.slots[s])
        compareItemCol(oo,rr,s,{},{},nullptr,"after-del");
    // Recreate at same area and move.
    createSame(oo,rr,-12,0,-12,12,24,12,{10,0,10},77,333);
    tickSame(oo,rr);
    compareItemCol(oo,rr,12,{},{},nullptr,"recreate");
    }
  // >64 candidates in one cell (candidate overflow fallback) and exact
  // iteration-order accumulation.
  {
    Harness<OptList> oo;
    Harness<RefList> rr;
    for(int i=0;i<90;++i) {
      float jitter = float((i%5)-2)*0.3f;
      createSame(oo,rr,-10,0,-10,10,20,10,
                 {jitter,float((i%3))*0.2f,float((i%7)-3)*0.25f},
                 float((i*37)%360),400+i);
      }
    for(int i=0;i<90;++i)
      compareItemCol(oo,rr,i,{},{},nullptr,"over64");
    tickSame(oo,rr);
    for(int i=0;i<90;++i)
      compareItemCol(oo,rr,i,{},{},nullptr,"over64-frozen");
    }
  // Huge maxRXZ forces grid query fallback (cell-count cap) without changing
  // collision results.
  {
    Harness<OptList> oo;
    Harness<RefList> rr;
    createSame(oo,rr,-100000,0,-100000,100000,20,100000,{0,0,0},0,600);
    for(int i=1;i<10;++i)
      createSame(oo,rr,-10,0,-10,10,20,10,{float(i)*3.f,0,float(i%3)},float(i*23),600+i);
    tickSame(oo,rr);
    for(int i=0;i<10;++i)
      compareItemCol(oo,rr,i,{},{},nullptr,"huge-rxz");
    }
  return failures==0;
  }

static void testRandom(uint32_t seed, int steps) {
  Harness<OptList> o;
  Harness<RefList> r;
  std::mt19937 rng(seed);
  auto rnd = [&](float lo, float hi) {
    std::uniform_real_distribution<float> d(lo,hi);
    return d(rng);
    };
  auto rndi = [&](int lo, int hi) {
    std::uniform_int_distribution<int> d(lo,hi);
    return d(rng);
    };

  int nextNpc = 1000;
  auto makeOne = [&](Tempest::Vec3 pos, float deg) {
    int kind = rndi(0,5);
    float minx=-10,maxx=10,miny=0,maxy=20,minz=-10,maxz=10;
    if(kind==1) { minx=-22; maxx=18; miny=-5; maxy=25; minz=-14; maxz=26; }
    if(kind==2) { minx=-4;  maxx=4;  miny=0;  maxy=8;  minz=-4;  maxz=4;  }
    if(kind==3) { minx=-40; maxx=40; miny=0;  maxy=60; minz=-30; maxz=30; } // bigger
    if(kind==4) { minx=-1;  maxx=1;  miny=0;  maxy=2;  minz=-1;  maxz=1;  } // tiny
    if(kind==5) { minx=5;   maxx=35; miny=0;  maxy=20; minz=-20; maxz=10; } // off-center
    int npcId = nextNpc++;
    createSame(o,r,minx,miny,minz,maxx,maxy,maxz,pos,deg,npcId);
    };

  // Initial population: clusters + far spread + cell boundaries.
  for(int i=0;i<70;++i) {
    Tempest::Vec3 p;
    if(i<45) {
      p = {rnd(-40,40), rnd(-2,2), rnd(-40,40)};
      // occasionally snap near exact cell boundaries
      if((i%11)==0) p.x = (i%2)? 256.f+float(i%3)-1.f : -256.f+float(i%3)-1.f;
    } else {
      p = {rnd(-3000,3000), rnd(-50,50), rnd(-3000,3000)};
      }
    makeOne(p, rnd(-400,400));
    }
  tickSame(o,r);
  for(int i=0;i<200;++i) {
    if(i%40==39) tickSame(o,r);
    }

  for(int step=0; step<steps; ++step) {
    std::vector<int> live;
    live.reserve(o.slots.size());
    for(size_t i=0;i<o.slots.size();++i)
      if(o.slots[i]!=nullptr) live.push_back(int(i));
    if(live.empty()) break;
    int op = rndi(0,99);
    if(op<28) {
      // setPosition + onMove
      int s = live[rndi(0,int(live.size())-1)];
      auto* b = o.slots[s];
      Tempest::Vec3 p;
      if(rndi(0,9)==0) {
        p = {rnd(-4000,4000), rnd(-100,100), rnd(-4000,4000)};
        }
      else if(rndi(0,4)==0) {
        // force cell boundary crossings / negative cells
        p = {float(rndi(-4,4))*256.f + rnd(-2,2), b->pos.y + rnd(-1,1), float(rndi(-4,4))*256.f + rnd(-2,2)};
        }
      else {
        p = {b->pos.x + rnd(-25,25), b->pos.y + rnd(-3,3), b->pos.z + rnd(-25,25)};
        }
      moveSame(o,r,s,p);
      compareState(o,r);
      checkGridInvariant(o);
      }
    else if(op<38) {
      int s = live[rndi(0,int(live.size())-1)];
      rotSame(o,r,s,rnd(-360,360));
      compareState(o,r);
      }
    else if(op<50) {
      tickSame(o,r);
      }
    else if(op<67) {
      int s = live[rndi(0,int(live.size())-1)];
      Tempest::Vec3 n0 = {};
      float d0 = 0.f;
      Npc* npc0 = nullptr;
      if(rndi(0,6)==0) {
        n0 = {rnd(-1,1),rnd(-1,1),rnd(-1,1)};
        d0 = rnd(0,5);
        npc0 = &fakeNpcs[rndi(0,40)];
        }
      compareItemCol(o,r,s,n0,d0,npc0,"rand-item");
      }
    else if(op<75) {
      int sa = live[rndi(0,int(live.size())-1)];
      int sb = live[rndi(0,int(live.size())-1)];
      comparePairCol(o,r,sa,sb,{},{});
      }
    else if(op<83) {
      int s = live[rndi(0,int(live.size())-1)];
      auto* b = o.slots[s];
      Tempest::Vec3 center = b->pos;
      compareRayAll(o,r,
                    {center.x + rnd(-100,100), center.y + rnd(-50,50), center.z + rnd(-100,100)},
                    {center.x + rnd(-100,100), center.y + rnd(-50,50), center.z + rnd(-100,100)},
                    rnd(-2,10),
                    (rndi(0,5)==0)? &fakeNpcs[rndi(0,40)] : nullptr);
      }
    else if(op<90) {
      int s = live[rndi(0,int(live.size())-1)];
      auto* b = o.slots[s];
      Tempest::Vec3 s0 = {b->pos.x + rnd(-100,100), b->pos.y + rnd(-50,50), b->pos.z + rnd(-100,100)};
      Tempest::Vec3 dir = {rnd(-1,1),rnd(-1,1),rnd(-1,1)};
      float len = std::sqrt(dir.x*dir.x+dir.y*dir.y+dir.z*dir.z);
      if(len<1e-5f) { dir={1,0,0}; len=1; }
      dir.x/=len; dir.y/=len; dir.z/=len;
      compareRayOne(o,r,s,s0,dir,rnd(1,300),rnd(-1,5));
      }
    else if(op<96) {
      int s = live[rndi(0,int(live.size())-1)];
      bool ea = !o.slots[s]->enable;
      o.slots[s]->enable = ea;
      r.slots[s]->enable = ea;
      compareState(o,r);
      }
    else if(op<98) {
      int s = live[rndi(0,int(live.size())-1)];
      bool a = o.delSlot(s);
      bool b = r.delSlot(s);
      check(a==b,"rand-del");
      // Refresh frozen indices before any further onMove, avoiding the
      // upstream del(frozen) stale-index out-of-bounds in this harness.
      tickSame(o,r);
      compareState(o,r);
      checkGridInvariant(o);
      }
    else {
      if(o.slots.size()<220) {
        Tempest::Vec3 p = {rnd(-500,500), rnd(-10,10), rnd(-500,500)};
        if((step%7)==0) p = {rnd(-40,40), rnd(-2,2), rnd(-40,40)};
        makeOne(p, rnd(-360,360));
        compareState(o,r);
        checkGridInvariant(o);
        }
      }
    }
  }

int main() {
  testBasicBoundaries();
  testRandom(1, 4000);
  testRandom(2, 4000);
  if(failures==0)
    std::printf("test_npc_body_list: OK checks=%llu\n", (unsigned long long)checks);
  else
    std::printf("test_npc_body_list: FAILED failures=%d checks=%llu\n", failures, (unsigned long long)checks);
  return failures==0 ? 0 : 1;
  }
