// RG52: allocation-free spatial grid for NpcBodyList::body and cached
// cos/sin for NpcBody.  The original iteration order is preserved (candidate
// bodies are sorted by their index in `body`), and every operation falls back
// to the original linear scan when the grid query would be too large or would
// overflow its fixed candidate buffer.  Consequently hasCollision() produces
// bit-identical normal/depth/npc results to the upstream implementation.
#include <cstdint>

struct DynamicWorld::NpcBodyList final {
  struct Record final {
    NpcBody* body = nullptr;
    float    x    = 0.f;
    };

  static constexpr float    RG_GRID_CELL      = 256.f;
  static constexpr uint32_t RG_GRID_BUCKETS   = 1024;
  static constexpr uint32_t RG_GRID_MAX_CELLS = 256;
  static constexpr uint32_t RG_GRID_MAX_CAND  = 64;

  NpcBodyList(DynamicWorld& wrld):wrld(wrld){
    body  .reserve(1024);
    frozen.reserve(1024);
    }

  static int32_t gridCoord(float v) {
    const float s = v / RG_GRID_CELL;
    if(!(s==s))
      return 0;
    if(s>= 1000000000.f)
      return  1000000000;
    if(s<=-1000000000.f)
      return -1000000000;
    const int i = int(s);
    return i - (s<float(i) ? 1 : 0);
    }

  static uint32_t gridBucket(int32_t cx, int32_t cz) {
    const uint32_t h = uint32_t(cx)*73856093u ^ uint32_t(cz)*19349663u;
    return h & (RG_GRID_BUCKETS-1u);
    }

  void gridRemove(NpcBody& b) {
    if(!b.rgInGrid)
      return;
    const uint32_t bi = gridBucket(b.rgCX,b.rgCZ);
    if(b.rgPrev!=nullptr)
      b.rgPrev->rgNext = b.rgNext;
    else if(gridHead[bi]==&b)
      gridHead[bi] = b.rgNext;
    if(b.rgNext!=nullptr)
      b.rgNext->rgPrev = b.rgPrev;
    b.rgPrev  = nullptr;
    b.rgNext  = nullptr;
    b.rgInGrid= false;
    --gridCount;
    }

  void gridInsert(NpcBody& b) {
    if(b.rgInGrid)
      gridRemove(b);
    b.rgCX = gridCoord(b.pos.x);
    b.rgCZ = gridCoord(b.pos.z);
    const uint32_t bi = gridBucket(b.rgCX,b.rgCZ);
    b.rgPrev = nullptr;
    b.rgNext = gridHead[bi];
    if(b.rgNext!=nullptr)
      b.rgNext->rgPrev = &b;
    gridHead[bi] = &b;
    b.rgInGrid = true;
    ++gridCount;
    }

  void gridMove(NpcBody& b) {
    if(!b.rgInGrid) {
      gridInsert(b);
      return;
      }
    const int32_t cx = gridCoord(b.pos.x);
    const int32_t cz = gridCoord(b.pos.z);
    if(cx!=b.rgCX || cz!=b.rgCZ) {
      gridRemove(b);
      gridInsert(b);
      }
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

  void add(NpcBody* b){
    Record r;
    r.body = b;
    r.x    = b->pos.x;
    body.push_back(r);
    b->rgBodyOrder = uint32_t(body.size()-1);
    gridInsert(*b);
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
        if(arr[i].body!=nullptr)
          gridRemove(*arr[i].body);
        arr[i]=arr.back();
        arr.pop_back();
        if(i<arr.size() && arr[i].body!=nullptr)
          arr[i].body->rgBodyOrder = uint32_t(i);
        }
      return true;
      }
    return false;
    }

  void onMove(NpcBody& n){
    if(n.frozen==size_t(-1)) {
      gridMove(n);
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

    Record r;
    r.body = &n;
    body.push_back(r);
    n.rgBodyOrder = uint32_t(body.size()-1);
    gridInsert(n);

    n.lastMove = tick;
    n.frozen   = size_t(-1);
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

    const float acos = npc.rgCos, asin = npc.rgSin;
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
    static bool disable=false;
    if(disable)
      return false;

    // RG52: NpcItem::obj is statically NpcBody* and is only created by this
    // list; the runtime dynamic_cast was always a no-op.
    const NpcBody* pn = obj.obj;
    if(pn==nullptr)
      return false;

    const NpcBody& n = *pn;
    if(hasCollision(n,frozen,normal,npc,colDepth,true))
      return true;
    return hasCollision(n,body,normal,npc,colDepth,false);
    }

  bool hasCollisionBodyGrid(const NpcBody& n, Tempest::Vec3& normal, Npc*& npc, float& colDepth) const {
    const float R = maxRXZ + n.maxRXZ;
    // gridCount != body.size() means the upstream frozen-index bug produced
    // duplicate body records (or a body lost its grid link).  The grid cannot
    // represent duplicate records, and duplicates are observable because
    // hasCollision accumulates the normal for each record.  Use the original
    // linear scan in that case; it is rare and keeps results identical.
    if(body.size()>8 && gridCount==body.size() &&
       std::isfinite(R) && R>=0.f &&
       std::isfinite(n.pos.x) && std::isfinite(n.pos.z)) {
      const int32_t cx0 = gridCoord(n.pos.x-R);
      const int32_t cx1 = gridCoord(n.pos.x+R);
      const int32_t cz0 = gridCoord(n.pos.z-R);
      const int32_t cz1 = gridCoord(n.pos.z+R);
      const int64_t nx  = int64_t(cx1)-int64_t(cx0)+1;
      const int64_t nz  = int64_t(cz1)-int64_t(cz0)+1;
      if(nx>0 && nz>0 &&
         nx<=int64_t(RG_GRID_MAX_CELLS) &&
         nz<=int64_t(RG_GRID_MAX_CELLS) &&
         nx*nz<=int64_t(RG_GRID_MAX_CELLS)) {
        NpcBody* cand[RG_GRID_MAX_CAND];
        uint32_t cnt = 0;
        bool overflow = false;
        for(int32_t cx=cx0; cx<=cx1 && !overflow; ++cx) {
          for(int32_t cz=cz0; cz<=cz1; ++cz) {
            const uint32_t bi = gridBucket(cx,cz);
            for(NpcBody* b=gridHead[bi]; b!=nullptr; b=b->rgNext) {
              if(!b->rgInGrid || b->rgCX!=cx || b->rgCZ!=cz)
                continue;
              if(!b->enable || b==&n)
                continue;
              if(cnt>=RG_GRID_MAX_CAND) {
                overflow = true;
                break;
                }
              cand[cnt++] = b;
              }
            if(overflow)
              break;
            }
          }
        if(!overflow) {
          // Restore the original body-vector iteration order.  The pair test
          // is order sensitive for normal/depth accumulation.
          for(uint32_t i=1; i<cnt; ++i) {
            NpcBody* v = cand[i];
            uint32_t j = i;
            while(j>0 && cand[j-1]->rgBodyOrder>v->rgBodyOrder) {
              cand[j] = cand[j-1];
              --j;
              }
            cand[j] = v;
            }
          bool ret = false;
          for(uint32_t i=0; i<cnt; ++i) {
            if(hasCollision(n,*cand[i],normal,colDepth)) {
              npc = cand[i]->toNpc();
              ret = true;
              }
            }
          return ret;
          }
        }
      }

    // Fallback: exact upstream linear scan over the active body list.
    bool ret=false;
    for(const auto& v:body) {
      if(v.body!=nullptr && v.body!=&n && v.body->enable && hasCollision(n,*v.body,normal,colDepth)) {
        npc = v.body->toNpc();
        ret = true;
        }
      }
    return ret;
    }

  bool hasCollision(const NpcBody& n, const std::vector<Record>& arr, Tempest::Vec3& normal, Npc*& npc, float& colDepth, bool sorted) const {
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

    if(!sorted && &arr==&body)
      return hasCollisionBodyGrid(n,normal,npc,colDepth);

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

    const float acos = a.rgCos, asin = a.rgSin;
    const float bcos = b.rgCos, bsin = b.rgSin;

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
        gridRemove(*b.body);
        body[i]=body.back();
        body.pop_back();
        if(i<body.size() && body[i].body!=nullptr)
          body[i].body->rgBodyOrder = uint32_t(i);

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
        NpcBody* moved = frozen[i].body;
        moved->frozen=size_t(-1);
        body.push_back(frozen[i]);
        moved->rgBodyOrder = uint32_t(body.size()-1);
        gridInsert(*moved);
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
  NpcBody*              gridHead[RG_GRID_BUCKETS] = {};
  uint32_t              gridCount = 0;
  };
