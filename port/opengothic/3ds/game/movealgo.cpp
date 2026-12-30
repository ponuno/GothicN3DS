#include "movealgo.h"

#include <Tempest/Log>

#include "utils/versioninfo.h"
#include "world/objects/npc.h"
#include "world/objects/interactive.h"
#include "world/world.h"
#include "gamesession.h"
#include "serialize.h"
#ifdef __3DS__
#include "og_diag.h"
extern "C" {
extern uint64_t gOgNpcStageCycles[32];
extern uint32_t gOgNpcStageCalls[32];
extern uint64_t gOgNpcCounters[32];
extern uint32_t gOgNpcProfOn;
extern uint32_t gOgNpcProfThis;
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

namespace {
struct SinAngleCache final {
  int32_t raw[GIL_MAX] = {};
  float   val[GIL_MAX] = {};
  bool    has[GIL_MAX] = {};
  };
static SinAngleCache gSlideAngleCache;
static SinAngleCache gSlideAngle2Cache;
}

const float   MoveAlgo::closeToPointThreshold = 40;
const float   MoveAlgo::climbMove             = 55;
const float   MoveAlgo::gravity               = DynamicWorld::gravity;
const float   MoveAlgo::eps                   = 2.f;   // 2-santimeters
const int32_t MoveAlgo::flyOverWaterHint      = 999999;
const float   MoveAlgo::waterPadd             = 15;

void MoveAlgo::VelocityEstimate::add(const Tempest::Vec3& dp, float dt) {
  if(dt <= 0.f)
    return;
  speed += dp;
  count += dt;
  }

void MoveAlgo::VelocityEstimate::set(const Tempest::Vec3& dp) {
  speed = dp;
  count = 0;
  }

Tempest::Vec3 MoveAlgo::VelocityEstimate::resolve() {
  if(0.f<count) {
    speed/=count;
    count = 0.f;
    }
  return speed;
  }

MoveAlgo::MoveAlgo(Npc& unit)
  :npc(unit) {
  }

void MoveAlgo::load(Serialize &fin) {
  fin.read(reinterpret_cast<uint32_t&>(flags));
  fin.read(mulSpeed,fall.speed,fall.count,climbStart,climbPos0,climbHeight);
  fin.read(reinterpret_cast<uint8_t&>(jmp));

  std::string str;
  fin.read(str);
  portal       = npc.world().physic()->validateSectorName(str);
  fin.read(str);
  formerPortal = npc.world().physic()->validateSectorName(str);

  fin.read(diveStart);
  }

void MoveAlgo::save(Serialize &fout) const {
  fout.write(uint32_t(flags));
  fout.write(mulSpeed,fall.speed,fall.count,climbStart,climbPos0,climbHeight);
  fout.write(uint8_t(jmp));

  fout.write(portal,formerPortal);
  fout.write(diveStart);
  }

void MoveAlgo::tickMobsi(uint64_t dt) {
  if(npc.interactive()->isStaticState())
    return;

  auto dp = npc.animMoveSpeed(dt);
  if(npc.interactive()->isLadder()) {
    auto mat = npc.interactive()->transform();
    mat.project(dp);
    dp -= npc.interactive()->position();
    } else {
    Tempest::Vec3 ret;
    applyRotation(ret,dp);
    dp = Tempest::Vec3(ret.x, 0, ret.z);
    }

  if(npc.interactive()->isTrueDoor(npc)) {
    // some tight-door require collision-detection
    npc.tryMove(dp);
    } else {
    // but chair/bed do not :)
    auto pos = npc.position();
    npc.setPosition(pos+dp);
    }
  setState(Run);
  }

bool MoveAlgo::tryMove(float x, float y, float z) {
  DynamicWorld::CollisionTest out;
  return tryMove(x,y,z,out);
  }

bool MoveAlgo::tryMove(float x,float y,float z, DynamicWorld::CollisionTest& out) {
  return npc.tryMove({x,y,z},out);
  }

bool MoveAlgo::tryMove(const Tempest::Vec3& dp, DynamicWorld::CollisionTest& out) {
  return npc.tryMove(dp,out);
  }

void MoveAlgo::tickJumpup(uint64_t dt) {
  auto pos   = npc.position();
  auto climb = npc.tryJump();

  if(climb.anim==Npc::Anim::JumpHang)
    climbHeight = pos.y;

  if(pos.y<climbHeight) {
    pos.y       += fall.speed.y*float(dt);
    fall.speed.y -= gravity*float(dt);

    pos.y = std::min(pos.y,climbHeight);
    if(!npc.tryTranslate(pos))
      climbHeight = pos.y;
    return;
    }

  Tempest::Vec3 p={}, v={0,0,climbMove};
  applyRotation(p,v);
  p = climbPos0;
  p.y = climbHeight;
  npc.tryTranslate(p);

  if(climb.anim==Npc::Anim::JumpHang) {
    startClimb(climb);
    } else {
    setState(InAir);
    fall = VelocityEstimate();
    }
  }

void MoveAlgo::tickClimb(uint64_t dt) {
  if(npc.bodyStateMasked()!=BS_CLIMB) {
    //NOTE: climb allows npc to violate collision detection, need to readjust
    npc.owner.script().fixNpcPosition(npc, 0, 0);
    setState(Run);

    Tempest::Vec3 p={}, v={0,0,climbMove};
    applyRotation(p,v);
    p += climbPos0;
    p.y = climbHeight;
    if(!npc.tryTranslate(p)) {
      // npc.setPosition(Tempest::Vec3(climbPos0.x,climbHeight,climbPos0.z));
      npc.tryTranslate(Tempest::Vec3(climbPos0.x,climbHeight,climbPos0.z));
      npc.tryTranslate(p);
      }
    return;
    }

  auto dp  = animMoveSpeed(dt);
  auto pos = npc.position();

  if(pos.y<climbHeight) {
    pos.y += dp.y;
    pos.y = std::min(pos.y,climbHeight);
    // npc.tryTranslate(pos);
    npc.setPosition(pos);
    }

  pos.x += dp.x;
  pos.z += dp.z;
  // npc.tryTranslate(pos);
  npc.setPosition(pos);
  }

#ifdef __3DS__
#define WAKE_NPC_TICKET(npc) ((npc).ticket.wake())
#else
#define WAKE_NPC_TICKET(npc) ((void)(npc))
#endif

void MoveAlgo::tick(uint64_t dt, MvFlags moveFlg) {
#ifdef __3DS__
  ++gOgNpcCounters[11];
#endif
  if(npc.isDown() && (flags==Swim || flags==Dive)) {
    // 'falling' to bottom of the lake
    setState(InAir);
    }

  if(npc.interactive()!=nullptr) {
#ifdef __3DS__
    OgProf _p(18);
    OgStage ogMob(20);
#endif
    tickMobsi(dt);
    return;
    }

  if(!implTick(dt,moveFlg))
    return;

  if(cache.sector!=nullptr && portal!=cache.sector) {
    formerPortal = portal;
    portal       = cache.sector;
    if(npc.isPlayer() && npc.bodyStateMasked()!=BS_SNEAK) {
      auto& w = npc.world();
      w.sendImmediatePerc(npc,npc,npc,PERC_ASSESSENTERROOM);
      }
    }
  }

int MoveAlgo::canStayWhy(const Tempest::Vec3& pos) const {
  if(!cache.stable) {
    if(!cache.hasCol)
      return 2;
    if(cache.movable)
      return 3;
    if(!cache.noSlide)
      return 4;
    return 5;
    }
  if(std::fabs(cache.x-pos.x)>eps || std::fabs(cache.y-pos.y)>eps || std::fabs(cache.z-pos.z)>eps)
    return 6;
  if(std::fabs(pos.y-cache.v.y)>=0.5f)
    return 7;
  if(std::fabs(cacheW.x-pos.x)>eps || std::fabs(cacheW.y-pos.y)>eps || std::fabs(cacheW.z-pos.z)>eps)
    return 8;
  const float water = cacheW.wdepth;
  if(cache.v.y>=water)
    return 0;
  // Stationary ankle-deep NPCs otherwise take the full physics path on
  // every tick just to rediscover that the water is too shallow to
  // change their Run state.
  if(!npc.isDead() && !canFlyOverWater()) {
    const float gpos = std::max(pos.y,cache.v.y);
    if(gpos + waterDepthKnee() > water)
      return 0;
    }
  return 9;
  }

bool MoveAlgo::canStay(const Tempest::Vec3& pos) const {
  return canStayWhy(pos)==0;
  }

bool MoveAlgo::canSkipTick(uint64_t dt) const {
  (void)dt;
#ifdef __3DS__
  const bool dbg = PortEngine::NpcSchedule::fullWhyOn != 0;
#endif
  if(auto* mob = npc.interactive()) {
#ifdef __3DS__
    if(dbg && !(mob->isStaticState() && flags==Run))
      ++PortEngine::NpcSchedule::skipWhy[0];
#endif
    return mob->isStaticState() && flags == Run;
    }
  if(flags != Run) {
#ifdef __3DS__
    if(dbg) ++PortEngine::NpcSchedule::skipWhy[1];
#endif
    return false;
    }
  const int stay = canStayWhy(npc.position());
  if(stay!=0) {
#ifdef __3DS__
    if(dbg && stay<16) ++PortEngine::NpcSchedule::skipWhy[stay];
#endif
    return false;
    }
  // Skip only when the current animation has no root motion at all. Slow
  // transitions and attacks still move the NPC in upstream OpenGothic.
  if(npc.visual.pose().hasMoveMotionNow()) {
#ifdef __3DS__
    if(dbg) ++PortEngine::NpcSchedule::skipWhy[10];
#endif
    return false;
    }
  return true;
  }

bool MoveAlgo::implTick(uint64_t dt, MvFlags moveFlg) {
#ifdef __3DS__
  OgStage ogImpl(13);
#endif
  if(flags==ClimbUp) {
    tickClimb(dt);
    return true;
    }
  if(flags==JumpUp) {
    tickJumpup(dt);
    return true;
    }

  if(flags==Run && !npc.visual.pose().hasMoveMotionNow()) {
#ifdef __3DS__
    OgProf _p(15);
    OgStage ogStay(14);
#endif
    if(canStay(npc.position())) {
#ifdef __3DS__
      ++gOgNpcCounters[12];
#endif
      return false;
      }
    }
#ifdef __3DS__
  ++gOgNpcCounters[13];
#endif

  const auto state = flags;
  const bool dead  = npc.isDead();
  const bool swim  = (state==Swim);
  const bool dive  = (state==Dive);
  const bool grav  = (state==InAir || state==Falling || state==JumpUp);
  const auto bs    = npc.bodyStateMasked();
  const auto pos0  = npc.position();
  Tempest::Vec3 dp;
#ifdef __3DS__
  { OgProf _p(19); OgStage ogDp(15); dp = (!grav && state!=Slide) ? npcMoveSpeed(dt,moveFlg) : npcFallSpeed(dt); }
#else
  dp = (!grav && state!=Slide) ? npcMoveSpeed(dt,moveFlg) : npcFallSpeed(dt);
#endif
  const bool walk  = bool(npc.wlkMode & WalkBit::WM_Walk) && (state==Run);
  DynamicWorld::CollisionTest info;
#ifdef __3DS__
  bool moved = false;
  { OgProf _p(16); OgStage ogTry(17); ++gOgNpcCounters[14];
    if(std::fabs(dp.x)<2.f && std::fabs(dp.y)<2.f && std::fabs(dp.z)<2.f) {
      // NpcItem::tryMove skips collision for all-axis steps under 2 cm.
      npc.setViewPosition(pos0+dp);
      moved = true;
      } else {
      moved = tryMove(dp,info);
      }
  }
#else
  bool moved = tryMove(dp,info);
#endif
  if(!moved) {
    info.preFall = false;
    if(state==Slide) {
      onGravityFailed(info,dt);
      setState(InAir);
      }
    else if(grav) {
      onGravityFailed(info,dt);
      }
    else if(swim) {
      // Khorinis port hack
      /*
      for(int i=0; i<=50; i+=10) {
        if(tryMove(Tempest::Vec3(dp.x,dp.y+float(i),dp.z), info))
          break;
        if(i==50) {
          onMoveFailed(dp,info,dt);
          return false;
          }
        }
      */
      onMoveFailed(dp,info,dt);
      return false;
      }
    else {
      onMoveFailed(dp,info,dt);
      return false;
      }
    }

  if(grav) {
    fall.speed.y -= gravity*float(dt);
    }

  //if(dp==Tempest::Vec3() && !grav && state!=Jump && state!=Slide)
  //  return false;

  auto pos = npc.position();
  bool gValid = false;
  float ground = 0.f;
  float water  = 0.f;
#ifdef __3DS__
  { OgProf _p(17); OgStage ogRay(18);
  ground = dropRay (pos, gValid);
  if(ground > npc.world().physic()->maxWaterY()) {
    WAKE_NPC_TICKET(npc);
    cacheW.wdepth = -std::numeric_limits<float>::infinity();
    cacheW.hasCol = false;
    cacheW.x = pos.x;
    cacheW.y = pos.y;
    cacheW.z = pos.z;
    water = cacheW.wdepth;
    }
  else {
    water = waterRay(pos);
    }
  }
#else
  ground = dropRay (pos, gValid);
  if(ground > npc.world().physic()->maxWaterY()) {
    WAKE_NPC_TICKET(npc);
    cacheW.wdepth = -std::numeric_limits<float>::infinity();
    cacheW.hasCol = false;
    cacheW.x = pos.x;
    cacheW.y = pos.y;
    cacheW.z = pos.z;
    water = cacheW.wdepth;
    }
  else {
    water = waterRay(pos);
    }
#endif


  if(dp==Tempest::Vec3() && pos.y==ground && state!=Jump && state!=Slide)
    return false;

  auto        normal         = cache.n;
  float       dY             = pos.y-ground;
  const uint32_t gl          = npc.guild();
  const auto&    gv          = npc.world().script().guildVal();
  const float    sh          = float(gv.step_height[gl]);
  const float stickThreshold = grav ? 0.f : (sh>0.f ? sh : 50.f);
  const bool  hasWater       = std::isfinite(water);
  const float chest          = hasWater ? float(gv.water_depth_chest[gl]) : 0.f;
  const float knee           = hasWater ? float(gv.water_depth_knee[gl]) : 0.f;
  const bool  flyWater       = (gv.water_depth_chest[gl]==999999 && gv.water_depth_knee[gl]==999999);

  if(flyWater && ground<water) {
    dY = pos.y - water;
    // onGound = false;
    //NOTE: should disable slide
    }
  else if(hasWater && ground+chest<water && npc.hasSwimAnimations() && !dead) {
    dY = std::min((pos.y + chest) - water, stickThreshold);
    }

  // jump animation (lift off)
  if(bs==BS_JUMP && (npc.isFlyAnim() || npc.isJumpAnim()) && state!=InAir && state!=Jump && state!=JumpUp) {
    setState(Jump);
    return true;
    }

  // jump animation
  if(state==Jump) {
    if(gValid && dY<0 && npc.owner.gameSession().version().game==1) {
      // use this only for G1
      npc.tryMove(Tempest::Vec3(0,-dY,0));
      setState(Run);
      }

    if(npc.isJumpAnim()) {
      fall.add(dp, float(dt));
      }
    else if(!dead) {
      setState(InAir);
      }
    return true;
    }

  if(state==JumpUp) {
    const auto climb = npc.tryJump();
    if(climb.anim==Npc::Anim::JumpHang) {
      startClimb(climb);
      return true;
      }
    }

  // blood-fly over water
  if(flyWater && !dead && ground<water) {
    setState(Run);
    npc.tryTranslate(Tempest::Vec3(pos.x, water, pos.z));
    return true;
    }

  // water interaction
  if(!flyWater && !dead && ground<water) {
    if(swim) {
      // note need to be carefull about non-planar water patches, near waterfalls
      const float wpos = std::max(water-chest, ground);
      npc.tryTranslate(Tempest::Vec3(pos.x, wpos, pos.z));
      }

    const float gpos = std::max(npc.position().y, ground);
    if(gpos + 3.f*chest <= water) {
      // underwater walk bug-like case: can switch to dive here
      // setState(Dive);
      }
    else if(gpos + chest <= water+0.01f && npc.hasSwimAnimations()) {
      if(state!=Swim && state!=Dive) {
        const bool splash = grav || fall.speed.quadLength() >= 1.f;
        setState(Swim);
        if(splash)
          emitWaterSplash(water);
        // if(!npc.hasSwimAnimations())
        //   npc.takeDrownDamage();
        return true;
        }
      }
    else if(gpos + knee <= water && state!=InAir && state!=Slide && state!=Dive) {
      // swimming toward cliff-slide
      if(swim && testSlide(pos,normal,info)) {
        npc.setPosition(pos0);
        onMoveFailed(dp,info,dt);
        return false;
        }
      if(state==Swim) {
        setState(Run);
        }
      }
    else if(state==InWater || state==Swim) {
      setState(Run);
      }
    }

  if(swim) {
    if(dead || !std::isfinite(water)) {
      setState(Run);
      }
    return true;
    }

  if(dive) {
    if(pos.y+chest > water && std::isfinite(water)) {
      npc.tryTranslate(Tempest::Vec3(pos.x, water-chest, pos.z));
      if(npc.world().tickCount()-diveStart>2000) {
        setState(Swim);
        }
      }
    return true;
    }

  // above ground/void
  if(!gValid || (pos.y>ground && dY >= stickThreshold && state!=InWater)) {
    if(!gValid && swim) {
      // sea monster condition?
      }

    const bool lowHeight = (dY < falldownHeight()*0.75f);
    if((walk || swim) && !(lowHeight && !npc.isPlayer())) {
      npc.setPosition(pos0);

      info.normal  = dp;
      info.preFall = true;
      onMoveFailed(dp,info,dt);
      return false;
      }
    if(!swim && !dive && !dead) {
      // fall animations
      const float h0 = falldownHeight();

      float fallTime = fall.speed.y/gravity;
      float height   = 0.5f*std::abs(gravity)*fallTime*fallTime;

      if(height>h0) {
        npc.setAnim(AnimationSolver::FallDeep);
        npc.setAnimRotate(0);
        setState(Falling);
        }
      else if(fall.speed.y<-0.3f && bs!=BS_JUMP && bs!=BS_FALL) {
        npc.setAnim(AnimationSolver::Fall);
        npc.setAnimRotate(0);
        setState(InAir);
        }
      else if(state==InWater) {
        npc.setAnimRotate(0);
        setState(Swim);
        }
      else {
        npc.setAnimRotate(0);
        setState(InAir);
        }
      }
    return true;
    }

  if(state==Slide && !npc.isDown()) {
    const auto norm = normalRay(pos);
    if(!testSlide(pos,norm,info)) {
      setState(Run);
      return true;
      }
    const auto tangent = Tempest::Vec3::crossProduct(norm, Tempest::Vec3(0,1,0));
    const auto slide   = Tempest::Vec3::crossProduct(norm, tangent);

    fall.speed += slide*float(dt)*gravity;
    //fallCount  = 1;
    if(gValid && std::abs(dY)<stickThreshold) {
      // step up
      npc.tryMove(Tempest::Vec3(0,-dY,0));
      }

    npc.setAnimRotate(0);
    if(slideDir())
      npc.setAnim(AnimationSolver::SlideA); else
      npc.setAnim(AnimationSolver::SlideB);
    return true;
    }

  // no longer in air - ground code
  if(state==InAir || state==Falling) {
    // attach to ground
    npc.takeFallDamage(fall.speed);
    setState(Run);
    }

  if(ground+chest < water && !npc.hasSwimAnimations()) {
    // no swim animations
    npc.setPosition(pos0);
    DynamicWorld::CollisionTest info;
    info.preFall = true;
    onMoveFailed(dp,info,dt);
    return false;
    }

#ifdef __3DS__
  bool slideHit = false;
  { OgStage ogSlide(16); slideHit = !dead && !cache.noSlide && testSlide(pos,normal,info); }
  if(slideHit) {
#else
  if(!dead && !cache.noSlide && testSlide(pos,normal,info)) {
#endif
    if(state==InWater || state==Swim) {
      npc.setPosition(pos0);
      return false;
      }

    if(state!=InAir && Tempest::Vec3::dotProduct(normal,dp)<0.45f) {
      // same as wall
      npc.setPosition(pos0);
      info.preFall = false;
      onMoveFailed(dp,info,dt);
      return false;
      }
    if(state==InAir && ground>=pos.y) {
      // rough landing
      npc.tryMove(Tempest::Vec3(0,-dY,0));
      //npc.setAnim(AnimationSolver::Idle);
      npc.setAnim(AnimationSolver::SlideA);
      }
    if(walk) {
      npc.setPosition(pos0);

      info.normal  = dp;
      info.preFall = true;
      onMoveFailed(dp,info,dt);
      return false;
      }
    setState(Slide);
    return true;
    }

#ifdef __3DS__
  { OgStage ogTail(19);
#endif
  if(gValid && dY <= stickThreshold && fall.speed.y<=0.f) {
    const float gpos = std::max(npc.position().y, ground);
    if(gpos + knee <= water) {
      setState(InWater);
      } else {
      setState(Run);
      }
    if(ground==pos.y)
      return true;
#ifdef __3DS__
    if(std::fabs(dY)<2.f) {
      npc.setViewPosition(pos+Tempest::Vec3(0,-dY,0));
      return true;
      }
#endif
    npc.tryMove(Tempest::Vec3(0,-dY,0));
    return true;
    }
#ifdef __3DS__
  }
#endif

  // something went wrong - back to origin then
  // npc.setPosition(pos0);
  return true;
  }

void MoveAlgo::clearSpeed() {
  fall = VelocityEstimate();
  }

void MoveAlgo::resetForTeleport() {
  // Neither the old support nor a jump/climb trajectory crosses a teleport.
  // The next movement tick classifies the new surface (including water).
  cache  = CacheLand{};
  cacheW = CacheWater{};
  clearSpeed();
  if(flags==Dive)
    npc.setDirectionY(0);
  flags = Run;
  lastBounce = diveStart = climbStart = 0;
  climbPos0 = {};
  climbHeight = 0;
  jmp = 0;
  }

bool MoveAlgo::accessDamFly(float dx, float dz, char hitType) {
  if(flags!=Run && flags!=Falling && flags!=InAir)
    return false;

  const auto bs  = npc.bodyStateMasked();
  if(bs==BS_LIE || npc.isDead())
    return false;

  if(!npc.setInteraction(nullptr,true))
    return false;

  if(!npc.setAnimAngGet(hitType=='A' ? Npc::Anim::FallDeepA : Npc::Anim::FallDeepB))
    return false;

  npc.setAnimRotate(0);

  float len = std::sqrt(dx*dx+dz*dz);
  auto  vec = Tempest::Vec3(dx,len*0.5f,dz);
  vec = Tempest::Vec3::normalize(vec);

  fall.set(vec*0.75f);
  setState(InAir);
  return true;
  }

void MoveAlgo::applyRotation(Tempest::Vec3& out, const Tempest::Vec3& dpos) const {
  float mul = mulSpeed;
  if(isDive()) {
    float rot = -npc.rotationYRad();
    float s   = std::sin(rot), c = std::cos(rot);

    out.y = -dpos.length()*s;
    mul   = c*mulSpeed;
    } else {
    out.y = dpos.y;
    }
  // sin(angle+90)=cos(angle), cos(angle+90)=-sin(angle): use the facing
  // cache kept by Npc::setDirection instead of calling trig per walker.
#ifdef __3DS__
  const float sx = -dpos.x*npc.angleSin - dpos.z*npc.angleCos;
  const float sz =  dpos.x*npc.angleCos - dpos.z*npc.angleSin;
#else
  const float rot = npc.rotationRad();
  const float sn  = std::sin(rot);
  const float cs  = std::cos(rot);
  const float sx  = -dpos.x*sn - dpos.z*cs;
  const float sz  =  dpos.x*cs - dpos.z*sn;
#endif
  out.x = sx * -mul;
  out.z = sz * -mul;
  }

void MoveAlgo::applyRotation(Tempest::Vec3& out, const Tempest::Vec3& dpos, float rot) const {
  float s   = std::sin(rot), c = std::cos(rot);
  out.x = (dpos.x*c-dpos.z*s);
  out.z = (dpos.x*s+dpos.z*c);
  }

Tempest::Vec3 MoveAlgo::animMoveSpeed(uint64_t dt) const {
  auto dp = npc.visual.pose().animMoveSpeed(npc.owner.tickCount(),dt);
  Tempest::Vec3 ret;
  applyRotation(ret,dp);
  return ret;
  }

Tempest::Vec3 MoveAlgo::npcMoveSpeed(uint64_t dt, MvFlags moveFlg) {
  auto dp = animMoveSpeed(dt);
  if(moveFlg!=WaitMove) {
    if(npc.go2.npc)
      return go2NpcMoveSpeed(dp,*npc.go2.npc);

    if(npc.go2.wp)
      return go2WpMoveSpeed(dp,npc.go2.wp->position());

    if(npc.go2.flag!=Npc::GT_No)
      return go2WpMoveSpeed(dp,npc.go2.pos);
    }
  return dp;
  }

Tempest::Vec3 MoveAlgo::npcFallSpeed(uint64_t dt) {
  return fall.resolve()*float(dt);
  }

Tempest::Vec3 MoveAlgo::go2NpcMoveSpeed(const Tempest::Vec3& dp,const Npc& tg) {
  return go2WpMoveSpeed(dp,tg.position());
  }

Tempest::Vec3 MoveAlgo::go2WpMoveSpeed(Tempest::Vec3 dp, const Tempest::Vec3& to) {
  auto  d    = to-npc.position();
  float qLen = (d.x*d.x+d.z*d.z);

  const float qSpeed = dp.x*dp.x+dp.z*dp.z;
  if(qSpeed>0.01f){
    float k = std::sqrt(std::min(qLen,qSpeed)/qSpeed);
    dp.x*=k;
    dp.z*=k;
    }
  return dp;
  }

bool MoveAlgo::testSlide(const Tempest::Vec3& pos, DynamicWorld::CollisionTest& out) const {
  // check ground
  const auto norm = normalRay(pos);
  return testSlide(pos, norm, out);
  }

bool MoveAlgo::testSlide(const Tempest::Vec3& pos, const Tempest::Vec3& norm, DynamicWorld::CollisionTest& out) const {
  const float slideBegin = std::min(slideAngle(), 1.f);
  const float slideEnd   = slideAngle2();

  out.normal = norm;

  if(!(slideEnd<norm.y && norm.y<slideBegin)) {
    return false;
    }

  const auto tangent = Tempest::Vec3::crossProduct(norm, Tempest::Vec3(0,1,0));
  const auto slide   = Tempest::Vec3::crossProduct(norm, tangent);

  if(!npc.testMove(pos+slide*gravity*0.15f))
    return false;
  return true;
  }

float MoveAlgo::stepHeight() const {
  auto gl = npc.guild();
  auto v  = float(npc.world().script().guildVal().step_height[gl]);
  if(v>0.f)
    return v;
  return 50;
  }

float MoveAlgo::slideAngle() const {
  auto  gl  = npc.guild();
  auto  raw = npc.world().script().guildVal().slide_angle[gl];
  auto& c   = gSlideAngleCache;
  if(!c.has[gl] || c.raw[gl]!=raw) {
    float k = float(M_PI)/180.f;
    c.raw[gl] = raw;
    c.val[gl] = std::sin((90.f-float(raw))*k);
    c.has[gl] = true;
    }
  return c.val[gl];
  }

float MoveAlgo::slideAngle2() const {
  auto  gl  = npc.guild();
  auto  raw = npc.world().script().guildVal().slide_angle2[gl];
  auto& c   = gSlideAngle2Cache;
  if(!c.has[gl] || c.raw[gl]!=raw) {
    float k = float(M_PI)/180.f;
    c.raw[gl] = raw;
    c.val[gl] = std::sin(float(raw)*k);
    c.has[gl] = true;
    }
  return c.val[gl];
  }

float MoveAlgo::waterDepthKnee() const {
  auto gl = npc.guild();
  return float(npc.world().script().guildVal().water_depth_knee[gl]);
  }

float MoveAlgo::waterDepthChest() const {
  auto gl = npc.guild();
  return float(npc.world().script().guildVal().water_depth_chest[gl]);
  }

float MoveAlgo::falldownHeight() const {
  auto gl = npc.guild();
  return float(npc.world().script().guildVal().falldown_height[gl]);
  }

bool MoveAlgo::canFlyOverWater() const {
  auto  gl = npc.guild();
  auto& g  = npc.world().script().guildVal();
  return g.water_depth_chest[gl]==flyOverWaterHint &&
         g.water_depth_knee [gl]==flyOverWaterHint;
  }

bool MoveAlgo::canFallByGravity() const {
  return falldownHeight()!=9999;
  }

bool MoveAlgo::checkLastBounce() const {
  uint64_t ticks = npc.world().tickCount();
  return lastBounce<ticks;
  }

void MoveAlgo::emitWaterSplash(float y) {
  auto& world = npc.world();

  auto pos = npc.position();
  pos.y = y;

  Tempest::Matrix4x4 at;
  at.identity();
  at.translate(pos);

  Effect e(world.addPfxView("PFX_WATERSPLASH"),"");
  e.setObjMatrix(at);
  e.setActive(true);
  world.runEffect(std::move(e));

  npc.emitSoundEffect("CS_INTRO_WATERSPLASH.WAV",2500,false);
  }

int32_t MoveAlgo::diveTime() const {
  if(!isDive())
    return 0;
  return int32_t(npc.world().tickCount() - diveStart);
  }

bool MoveAlgo::isClose(const Npc& npc, const Npc& p, float dist) {
  float len = npc.qDistTo(p);
  return (len<dist*dist);
  }

bool MoveAlgo::isClose(const Npc& npc, const WayPoint& p) {
  float dist = closeToPointThreshold;
  if(p.useCounter()>1)
    dist += 100; // needed for some peasants on Onars farm
  return isClose(npc,p,dist);
  }

bool MoveAlgo::isClose(const Npc& npc, const WayPoint& p, float dist) {
  auto  dp  = p.groundPos - npc.position();
  float len = dp.quadLength();
  if(len<dist*dist)
    return true;
  // The baked WayNet floor excludes live movers. At the exact XZ target
  // go2WpMoveSpeed becomes zero; check the current support at the marker
  // before declaring arrival. A different deck must not count as arrival.
  if(dp.x*dp.x+dp.z*dp.z>=1.f || p.underWater || npc.isInAir() || npc.isFalling())
    return false;
  const auto floor = npc.owner.physic()->landRay(p.position(),2.f*npc.physic.groundOffset());
  return floor.hasCol && (floor.v-npc.position()).quadLength()<dist*dist;
  }

bool MoveAlgo::isClose(const Npc& npc, const Tempest::Vec3& p, float dist) {
  auto  dp  = (p - npc.centerPosition());
  float len = dp.quadLength();
  // NOTE: extra check fo vertical only distances:
  //       some repair planks are too high (~5 meters) in the air
  return (len<dist*dist) || Tempest::Vec2(dp.x,dp.z).quadLength() < 1.f;
  }

bool MoveAlgo::startClimb(JumpStatus jump) {
  auto sq = npc.setAnimAngGet(jump.anim);
  if(sq==nullptr)
    return false;

  climbStart  = npc.world().tickCount();
  climbPos0   = npc.position();
  climbHeight = jump.height;

  const float dHeight = (jump.height - climbPos0.y);
  fall.set(Tempest::Vec3(0, dHeight / sq->totalTime(), 0));

  if(jump.anim==Npc::Anim::JumpUp && dHeight>0.f) {
    setState(JumpUp);
    float t = std::sqrt(2.f*dHeight/gravity);
    fall.set(Tempest::Vec3(0, gravity * t, 0));
    }
  else if(jump.anim==Npc::Anim::JumpUpMid ||
          jump.anim==Npc::Anim::JumpUpLow) {
    setState(ClimbUp);
    }
  else if(isJumpUp() && jump.anim==Npc::Anim::JumpHang) {
    setState(ClimbUp);
    }
  else {
    return false;
    }
  return true;
  }

void MoveAlgo::startDive() {
  if(!isSwim())
    return;

  if(npc.world().tickCount()-diveStart>1000) {
    setState(Dive);

    auto  pos   = npc.position();
    float pY    = pos.y;
    float chest = canFlyOverWater() ? 0 : waterDepthChest();
    auto  water = waterRay(pos);
    tryMove(0,water-chest-pY,0);
    }
  }

void MoveAlgo::setState(State f) {
  if(f==flags)
    return;
    WAKE_NPC_TICKET(npc);

#ifndef NDEBUG
  assertStateChange(f);
#endif

  auto isFlyLike = [](State f) {
    return f==InAir || f==Falling || f==Slide || f==Jump || f==JumpUp || f==ClimbUp;
    };

  if(isFlyLike(flags) && !isFlyLike(f)) {
    fall = VelocityEstimate();
    }

  if((f==Swim) && !(flags==Swim)) {
    auto ws = npc.weaponState();
    npc.setAnim(Npc::Anim::NoAnim);
    if(ws!=WeaponState::NoWeapon && ws!=WeaponState::Fist)
      npc.closeWeapon(true);
    npc.dropTorch(true);
    }

  if((f==Dive) && !(flags==Dive)) {
    npc.setDirectionY(-40);
    }
  if((f==Dive) != (flags==Dive)) {
    diveStart = npc.world().tickCount();
    }

  flags = f;
  }

void MoveAlgo::assertStateChange(State f) {
  const bool dead = npc.isDead();
  // release build quirks
  (void)f;
  (void)dead;
  // assert possible transitions
  switch(flags) {
    case Run:
      break;
    case InAir:
      assert(f==Run || f==Falling || f==InWater || f==Swim || f==Dive);
      break;
    case Falling:
      assert(f==Run || f==InAir || f==InWater || f==Swim || f==Dive);
      break;
    case Slide:
      break;
    case Jump:
      assert(f==Run || f==InAir || f==Falling || f==Swim || f==Dive);
      break;
    case JumpUp:
      assert(f==Run || f==InAir || f==ClimbUp);
      break;
    case ClimbUp:
      assert(f==Run);
      break;
    case InWater:
      assert(f==Run || f==Slide || f==Jump || f==JumpUp || f==ClimbUp || f==Swim || f==Dive);
      break;
    case Swim:
      assert(f==Run || f==InAir || f==InWater || f==Dive);
      break;
    case Dive:
      assert(f==InAir || f==Swim || f==InWater);
      break;
    }

  // should be alive to transition into those states
  switch(f) {
    case Slide:
    case Jump:
    case JumpUp:
    case Swim:
    case Dive:
    case ClimbUp:
    case Falling:
      assert(!dead);
      break;
    case Run:
    case InAir:
    case InWater:
      break;
    }
  }

bool MoveAlgo::slideDir() const {
  float a = std::atan2(fall.speed.x,fall.speed.z);
  float b = npc.rotationRad();

  auto s = std::sin(a-b);
  return s>0;
  }

bool MoveAlgo::testMoveDirection(const Tempest::Vec3& dp, const Tempest::Vec3& dir) const {
  Tempest::Vec3 tr, tr2;
  applyRotation(tr,dir);
  tr2 = Tempest::Vec3::normalize(dp);
  return Tempest::Vec3::dotProduct(tr,tr2)>0.8f;
  }

bool MoveAlgo::isForward(const Tempest::Vec3& dp) const {
  return testMoveDirection(dp,{0,0, 1});
  }

bool MoveAlgo::isBackward(const Tempest::Vec3& dp) const {
  return testMoveDirection(dp,{0,0,-1});
  }

void MoveAlgo::onMoveFailed(const Tempest::Vec3& dp, const DynamicWorld::CollisionTest& info, uint64_t dt) {
#ifdef __3DS__
  OgStage ogFail(10);
#endif
  static float threshold = 0.4f;
  static float speed     = 360.f;

  if(dp==Tempest::Vec3())
    return;

#ifdef __3DS__
  if(npc.go2.wp!=nullptr && npc.world().currentCs()!=nullptr) {
    static uint64_t reported[64] = {};
    auto& last = reported[npc.instanceSymbol()%64];
    const auto now = npc.world().tickCount();
    if(now<last || now-last>=1500) {
      last = now;
      const auto p = npc.position();
      const auto& wp = *npc.go2.wp;
      PortEngine::ogDiag("runtime.cs blocked sym=%u at=%.1f,%.1f,%.1f goal=%s floor=%.1f land=%d mob=%d npc=%d edge=%d",
                         unsigned(npc.instanceSymbol()),p.x,p.y,p.z,wp.name.c_str(),wp.groundPos.y,
                         int(info.landCol),int(info.vob!=nullptr),int(info.npcCol),int(info.preFall));
      }
    }
#endif
  const auto  ortho   = Tempest::Vec3::crossProduct(Tempest::Vec3::normalize(dp),Tempest::Vec3(0,1,0));
  const float stp     = speed*float(dt)/1000.f;
  const float val     = Tempest::Vec3::dotProduct(ortho,info.normal);
  const bool  forward = isForward(dp);
  const bool  bump    = checkLastBounce() && (npc.processPolicy()!=NpcProcessPolicy::AiFar2 || npc.moveHint()!=Npc::GT_No);

  if(info.vob!=nullptr && forward && npc.interactive()!=info.vob) {
    npc.setDetectedMob(info.vob);
    npc.perceptionProcess(npc,nullptr,0,PERC_MOVEMOB);
    }

  if(npc.moveHint() == Npc::GT_No && npc.processPolicy() > NpcProcessPolicy::AiNormal) {
    // far away interactions. Normally causes issues if npc's have spawns close to one another
    return;
    }

  if(forward && !info.preFall && npc.currentTarget==info.npc && npc.bodyStateMasked()==BS_HIT) {
    // if charge attack run into npc, FAI should be reengaged
    // makes ai behaviour more consistent with vanilla, when fighting field-raiders
    npc.implFaiWait(0);
    return;
    }

  if(npc.processPolicy()!=NpcProcessPolicy::Player && bump) {
    lastBounce = npc.world().tickCount();
    if(info.npc!=nullptr)
      lastBounce += 800; else
      lastBounce += 1500;
    }

  if(std::abs(val)>=threshold && !info.preFall && bump) {
    // emulate bouncing behaviour of original game
    Tempest::Vec3 corr;
    for(int i=5; i<=35; i+=5) {
      for(float angle:{float(i),-float(i)}) {
        applyRotation(corr,dp,float(angle*M_PI)/180.f);
        if(npc.testMove(npc.position()+corr)) {
          if(forward)
            npc.setDirection(npc.rotation()+angle);
          return;
          }
        }
      }
    }

  if(!forward)
    return;

  if(!info.preFall && npc.isAttackAnim())
    return;

  npc.setAnimRotate(0);
  if(val<-threshold) {
    npc.setDirection(npc.rotation()-stp);
    }
  else if(val>threshold) {
    npc.setDirection(npc.rotation()+stp);
    }
  else switch(npc.moveHint()) {
    case Npc::GT_No:
      npc.setAnim(Npc::Anim::Idle);
      break;
    case Npc::GT_NextFp:
      npc.clearGoTo();
      break;
    case Npc::GT_Item:
      npc.setDirection(npc.rotation()+stp);
      break;
    case Npc::GT_Enemy:
    case Npc::GT_EnemyG:
    case Npc::GT_Way:
    case Npc::GT_Point: {
      if(info.npc!=nullptr || info.preFall) {
        npc.setDirection(npc.rotation()+stp);
        } else {
        auto jc = npc.tryJump();
        if(jc.noClimb)
          npc.setDirection(npc.rotation()+stp); else
        if(!npc.startClimb(jc))
          npc.setDirection(npc.rotation()+stp);
        }
      break;
      }
    case Npc::GT_Flee:
      npc.setDirection(npc.rotation()+stp);
      break;
    }
  }

void MoveAlgo::onGravityFailed(const DynamicWorld::CollisionTest& info, uint64_t dt) {
  auto        norm      = info.normal;
  const float normXZ    = std::sqrt(norm.x*norm.x+norm.z*norm.z);
  const float normXZInv = std::sqrt(1.f - normXZ*normXZ);

  if(normXZ>0.001f && normXZ<std::fabs(norm.y) && normXZInv>0.001f) {
    norm.x = normXZInv*norm.x/normXZ;
    norm.z = normXZInv*norm.z/normXZ;
    norm.y = normXZ   *norm.y/normXZInv;
    }

  auto reflect = [](const Tempest::Vec3& I, const Tempest::Vec3& N) {
    return I - 2.f*Tempest::Vec3::dotProduct(N,I) * N;
    };

  assert(fall.count==0.f);
  if(true || Tempest::Vec3::dotProduct(fall.speed,norm)<0.f) {
    //float len  = fallSpeed.length()/std::max(1.f,fallCount);
    if(Tempest::Vec2::dotProduct({fall.speed.x, fall.speed.z}, {norm.x, norm.z})<0.f) {
      fall.set(reflect(fall.speed, norm) * 0.75f);
      } else {
      fall.set(norm * fall.speed.length());
      }
    } else {
    fall.speed += 10.f*norm*gravity*float(dt);
    }
  }

float MoveAlgo::waterRay(const Tempest::Vec3& pos) const {
  if(std::fabs(cacheW.x-pos.x)>eps || std::fabs(cacheW.y-pos.y)>eps || std::fabs(cacheW.z-pos.z)>eps) {
    WAKE_NPC_TICKET(npc);
#ifdef __3DS__
    ++gOgNpcCounters[16];
#endif
    // const float threshold = canFlyOverWater() ? -stepHeight() : -0.1f;
    const auto  spos      = pos; //Tempest::Vec3(pos.x, pos.y+threshold, pos.z);
    static_cast<DynamicWorld::RayWaterResult&>(cacheW) = npc.world().physic()->waterRay(spos, stepHeight());
    cacheW.x = pos.x;
    cacheW.y = pos.y;
    cacheW.z = pos.z;
    }
  return cacheW.wdepth;
  }

void MoveAlgo::rayMain(const Tempest::Vec3& pos) const {
  // a mover (elevator) can move the ground under a standing npc, so don't reuse the cached ray
  if(cache.movable || std::fabs(cache.x-pos.x)>eps || std::fabs(cache.y-pos.y)>eps || std::fabs(cache.z-pos.z)>eps) {
    WAKE_NPC_TICKET(npc);
#ifdef __3DS__
    ++gOgNpcCounters[15];
#endif
    float threshold = npc.physic.groundOffset() + 1.f;
    float dy        = threshold+100;  // 1 meter extra offset
    if(fall.speed.y<0 || false)
      dy = 0; // whole world
    const auto  spos = Tempest::Vec3(pos.x, pos.y+threshold, pos.z);
#ifdef __3DS__
    const bool traceSupport = npc.isPlayer() && cache.hasCol;
    const float previousY = traceSupport ? cache.v.y : 0.f;
    const bool onMover = traceSupport && cache.movable;
#endif
    static_cast<DynamicWorld::RayLandResult&>(cache) = npc.world().physic()->landRay(spos,dy);
#ifdef __3DS__
    if(traceSupport && (!cache.hasCol || previousY-cache.v.y>100.f))
      PortEngine::ogDiag("hero support lost pos=%.2f,%.2f,%.2f oldY=%.2f mover=%d hit=%d newY=%.2f dy=%.1f",
                         pos.x,pos.y,pos.z,previousY,int(onMover),int(cache.hasCol),cache.hasCol ? cache.v.y : 0.f,dy);
#endif
    cache.x = pos.x;
    cache.y = pos.y;
    cache.z = pos.z;
    cache.noSlide = !(slideAngle2() < cache.n.y && cache.n.y < std::min(slideAngle(), 1.f));
    cache.stable  = cache.hasCol && !cache.movable && cache.noSlide;
    }
  }

float MoveAlgo::dropRay(const Tempest::Vec3& pos, bool &hasCol) const {
  rayMain(pos);
  hasCol = cache.hasCol;
  return cache.v.y;
  }

Tempest::Vec3 MoveAlgo::normalRay(const Tempest::Vec3& pos) const {
  rayMain(pos);
  return cache.n;
  }

zenkit::MaterialGroup MoveAlgo::groundMaterial() const {
  const float stp = stepHeight();
  if(cacheW.wdepth+stp>cache.v.y)
    return zenkit::MaterialGroup::WATER;
  return cache.mat;
  }

Tempest::Vec3 MoveAlgo::groundNormal() const {
  return cache.n;
  }

std::string_view MoveAlgo::portalName() {
  return portal;
  }

std::string_view MoveAlgo::formerPortalName() {
  return formerPortal;
  }

