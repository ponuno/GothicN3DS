#include "worldobjects.h"

#include "game/serialize.h"
#include "world/objects/itemtorchburning.h"
#include "world/objects/item.h"
#include "world/objects/npc.h"
#include "world/objects/interactive.h"
#include "world/objects/vob.h"
#include "world/collisionzone.h"
#include "world/triggers/cscamera.h"
#include "world/triggers/pfxcontroller.h"
#include "world/triggers/triggerworldstart.h"
#include "world/triggers/abstracttrigger.h"
#include "world.h"
#include "utils/workers.h"
#include "utils/dbgpainter.h"
#include "gothic.h"
#ifdef __3DS__
#include "og_diag.h"
#include "sys.h"
#include "og_collision.h"
#include "og_vob_collision.h"
#include "og_loadstats.h"
#endif
#include <type_traits>

#include <Tempest/Painter>
#include <Tempest/Application>
#include <Tempest/Log>

#include "og_archolos.h"

using namespace Tempest;

int32_t WorldObjects::MobStates::stateByTime(gtime t) const {
  t = t.timeInDay();
  for(size_t i=routines.size(); i>0; ) {
    --i;
    if(routines[i].time<=t) {
      return routines[i].state;
      }
    }
  if(routines.size()>0)
    return routines.back().state;
  return 0;
  }

void WorldObjects::MobStates::save(Serialize& fout) {
  fout.write(curState,scheme);
  fout.write(uint32_t(routines.size()));
  for(auto& i:routines) {
    fout.write(i.time,i.state);
    }
  }

void WorldObjects::MobStates::load(Serialize& fin) {
  fin.read(curState,scheme);
  uint32_t sz=0;
  fin.read(sz);
  routines.resize(sz);
  for(auto& i:routines) {
    fin.read(i.time,i.state);
    }
  }

WorldObjects::SearchOpt::SearchOpt(float rangeMin, float rangeMax, float azi, TargetCollect collectAlgo, TargetType collectType, WorldObjects::SearchFlg flags)
  :rangeMin(rangeMin),rangeMax(rangeMax),azi(azi),collectAlgo(collectAlgo),collectType(collectType),flags(flags) {
  }

WorldObjects::WorldObjects(World& owner):owner(owner){
  npcNear.reserve(512);
  }

WorldObjects::~WorldObjects() {
  wakeDormant();
  }

void WorldObjects::wakeDormant(bool includeFar) {
  dormant.drain([this](size_t i) {
    npcArr[i]->wakeSleep();
    });
  if(includeFar) {
    for(auto& n:npcArr)
      if(n && n->isFarSleeping())
        n->wakeSleep();
    }
  }

void WorldObjects::checkCenter(const Npc& player) {
  // Park only outside 71 m. With <10 m displacement every parked NPC
  // remains outside both the AI and perception policy boundaries.
  const auto pos = player.position();
  if(!((pos-sleepCenter).quadLength()<1000.f*1000.f)) {
    wakeDormant(false);
    sleepCenter = pos;
    }
  }

void WorldObjects::load(Serialize &fin) {
  wakeDormant();
  bubble = {};
  {
  uint16_t v = 0;
  fin.setEntry("worlds/",fin.worldName(),"/version");
  fin.read(v);
  fin.setVersion(v);
  }
  itemArr.clear();
  items.clear();

  uint32_t sz = fin.directorySize("worlds/",fin.worldName(),"/npc/");
  npcArr.resize(sz);
  for(size_t i=0; i<sz; ++i)
    npcArr[i] = std::make_unique<Npc>(owner,size_t(-1),"");
  for(size_t i=0; i<npcArr.size(); ++i) {
    npcArr[i]->load(fin,i,"/npc/");
    }

  if(fin.version()>50) {
    sz = fin.directorySize("worlds/",fin.worldName(),"/npc_invalid/");
    npcInvalid.resize(sz);
    for(size_t i=0; i<npcInvalid.size(); ++i)
      npcInvalid[i] = std::make_unique<Npc>(owner,size_t(-1),"");
    for(size_t i=0; i<npcInvalid.size(); ++i)
      npcInvalid[i]->load(fin,i,"/npc_invalid/");
    }

  fin.setEntry("worlds/",fin.worldName(),"/items");
  fin.read(sz);
  for(size_t i=0; i<sz; ++i) {
    auto it = std::make_unique<Item>(owner,fin,Item::T_World);
    itemArr.emplace_back(std::move(it));
    items.add(itemArr.back().get());
    }

  for(auto& i:rootVobs)
    i->loadVobTree(fin);

  fin.setEntry("worlds/",fin.worldName(),"/triggerEvents");
  fin.read(sz);
  triggerEvents.resize(sz);
  for(auto& i:triggerEvents)
    i.load(fin);

  fin.setEntry("worlds/",fin.worldName(),"/routines");
  fin.read(sz);
  routines.resize(sz);
  for(auto& i:routines)
    i.load(fin);

  for(auto& i:interactiveObj)
    i->postValidate();
  for(auto& i:npcArr)
    i->postValidate();
  }

void WorldObjects::save(Serialize &fout) {
  fout.setEntry("worlds/",fout.worldName(),"/version");
  fout.write(Serialize::Version::Current);

#ifdef __3DS__
  PortEngine::ogDiag("save: npcs begin n=%u", unsigned(npcArr.size()));
  uint64_t saveNpcT0 = g3::sys::timeMs();
#endif
  for(size_t i=0; i<npcArr.size(); ++i) {
#ifdef __3DS__
    if((i & 63u) == 0) {
      PortEngine::ogDiagMem("save npcs");
      PortEngine::ogDiag("save: npc %.0f/%u ms=%llu", (double)i, unsigned(npcArr.size()),
                          (unsigned long long)(g3::sys::timeMs() - saveNpcT0));
    }
#endif
    npcArr[i]->save(fout,i,"/npc/");
    }
#ifdef __3DS__
  PortEngine::ogDiag("save: npcs done ms=%llu", (unsigned long long)(g3::sys::timeMs() - saveNpcT0));
  PortEngine::ogDiag("save: invalid begin n=%u", unsigned(npcInvalid.size()));
#endif
  for(size_t i=0; i<npcInvalid.size(); ++i)
    npcInvalid[i]->save(fout,i,"/npc_invalid/");
#ifdef __3DS__
  PortEngine::ogDiag("save: invalid done");
#endif

  fout.setEntry("worlds/",fout.worldName(),"/items");
  fout.write(uint32_t(itemArr.size()));
#ifdef __3DS__
  PortEngine::ogDiag("save: items begin n=%u", unsigned(itemArr.size()));
#endif
  for(auto& i:itemArr)
    i->save(fout);
#ifdef __3DS__
  PortEngine::ogDiag("save: items done");
#endif

  fout.setEntry("worlds/",fout.worldName(),"/mobsi");
#ifdef __3DS__
  PortEngine::ogDiag("save: mobsi begin n=%u", unsigned(rootVobs.size()));
#endif
  for(auto& i:rootVobs)
    i->saveVobTree(fout);
#ifdef __3DS__
  PortEngine::ogDiag("save: mobsi done");
#endif

  fout.setEntry("worlds/",fout.worldName(),"/triggerEvents");
  fout.write(uint32_t(triggerEvents.size()));
  for(auto& i:triggerEvents)
    i.save(fout);
#ifdef __3DS__
  PortEngine::ogDiag("save: triggerEvents done");
#endif

  fout.setEntry("worlds/",fout.worldName(),"/routines");
  fout.write(uint32_t(routines.size()));
  for(auto& i:routines)
    i.save(fout);
#ifdef __3DS__
  PortEngine::ogDiag("save: routines done");
#endif
  }

#ifdef __3DS__
extern "C" {
uint64_t gOgNpcStageCycles[32] = {};
uint32_t gOgNpcStageCalls[32] = {};
uint64_t gOgNpcCounters[32] = {};
uint64_t gOgTimerPairCycles = 0;
uint32_t gOgTimerPairs = 0;
uint32_t gOgNpcProfOn = 0;
uint32_t gOgNpcProfThis = 0;
uint32_t gOgNpcSampleCtr = 0;
uint32_t gOgNpcSampled = 0;
}
namespace {
struct WobjPerf2 {
  double npc=0, rout=0, zone=0, inter=0, tkTrig=0, trigEvt=0, evt=0, nearBuild=0, nearTick=0, perc=0, total=0;
  uint32_t n=0;
  void add(double a,double b,double c,double d,double e,double f,double g,double h,double i,double j,double k) {
    npc+=a; rout+=b; zone+=c; inter+=d; tkTrig+=e; trigEvt+=f; evt+=g; nearBuild+=h; nearTick+=i; perc+=j; total+=k; ++n;
    if(n < 60) return;
    const double s = 1.0/double(n);
    PortEngine::ogDiag("runtime.wobj2 n=%u npc=%.2f rout=%.2f zone=%.2f inter=%.2f tkTrig=%.2f trigEvt=%.2f evt=%.2f nearBuild=%.2f nearTick=%.2f perc=%.2f total=%.2f",
                       unsigned(n),npc*s,rout*s,zone*s,inter*s,tkTrig*s,trigEvt*s,evt*s,nearBuild*s,nearTick*s,perc*s,total*s);
    *this = WobjPerf2();
  }
};
WobjPerf2 gWobjPerf2;
}
#endif

void WorldObjects::tick(uint64_t dt, uint64_t dtPlayer) {
#ifdef __3DS__
  const double pt0 = g3::sys::timeMs();
  const auto dispatchStart = svcGetSystemTick();
#endif
#if defined(__3DS__) && defined(G3DS_OG_PROFILE)
  static uint32_t dbgTick = 0;
  const uint64_t t0 = g3::sys::timeMs();
#endif
  auto passive=std::move(sndPerc);
  sndPerc.clear();

  using namespace PortEngine::NpcSchedule;
  Links      links;
  ActiveSet  active;
  const auto now      = owner.tickCount();
  const auto pl       = owner.player();
  dormant.previous = dormant.now;
  dormant.now      = now;
  dormant.cursor   = 0;
  if(!pl || bubble.failed || now<dormant.previous) {
    wakeDormant();
    } else {
    checkCenter(*pl);
    dormant.expire(now,[this,now](size_t i) { return npcArr[i]->expireSleep(now); });
    }
  bool       needSort = false;
  for(size_t i=dormant.next(0); i<npcArr.size(); i=dormant.next(i+1)) {
    auto& npc = *npcArr[i];
    if(!bubble.failed && !npc.due(now))
      active.defer(i);
    else if(!bubble.failed)
      npc.pinLinks(links);
    if(!needSort && ((i>0 && npcArr[i-1]->handle().id>npc.handle().id) ||
                     (i+1<npcArr.size() && npc.handle().id>npcArr[i+1]->handle().id))) {
      needSort = true;
      }
    }

  if(needSort) {
    wakeDormant();
    std::sort(npcArr.begin(),npcArr.end(),[](std::unique_ptr<Npc>& a, std::unique_ptr<Npc>& b){
      return a->handle().id<b->handle().id;
      });
    active = {};
    }

  auto       camera  = Gothic::inst().camera();
  const bool freeCam = (camera!=nullptr && camera->isFree());
#ifdef __3DS__
  static uint32_t profTick = 0;
  static uint64_t prepareCycles = 0, sleepCycles = 0, sleepSamples = 0;
  prepareCycles += svcGetSystemTick()-dispatchStart;
  const bool profNow = ((++profTick % 60u) == 0u);
  gOgNpcProfOn = profNow ? 1u : 0u;
  fullWhyOn = profNow ? 1u : 0u;
  if(profNow) {
    gOgNpcSampleCtr = 0;
    gOgNpcSampled   = 0;
    for(int k=0;k<8;++k) {
      uint64_t a = (uint64_t)svcGetSystemTick();
      uint64_t b = (uint64_t)svcGetSystemTick();
      gOgTimerPairCycles += b - a;
      ++gOgTimerPairs;
    }
  }
  const auto& loads      = PortEngine::loadStats();
  const auto  man0       = loads.manSamples;
  const auto  hdr0       = loads.manOpen;
  costs = {};
  costs.enabled = bubble.observed==240;
#endif
  uint32_t predicted = 0, deferred = 0, woken = 0;
  uint32_t skipped = 0;
  const auto farPlPos = pl!=nullptr ? pl->position() : Tempest::Vec3();
#ifdef __3DS__
  // Mainland exceeds the collision working set by orders of magnitude.
  // Keep the normal dispatch order, but page in only a small rotating
  // window of remote actors, including during the bubble observation pass.
  const bool sliceFar = pl && npcArr.size()>1500;
  constexpr size_t farWindow = 8;
  const size_t firstFar = farCursor;
  const size_t farEnd = (firstFar + farWindow) % npcArr.size();
  if(sliceFar)
    farCursor = farEnd;
  const bool dialog = sliceFar && owner.isInDialog();
  const int partyAivar = (owner.gameSession().version().game == 1) ? 36 : 15;
#endif
  for(size_t i=0; i<npcArr.size(); ++i) {
    const auto next = std::min(dormant.next(i),npcArr.size());
    skipped += uint32_t(next-i);
    if(next==npcArr.size())
      break;
    i = next;
    dormant.cursor = i+1;
    auto& npc = *npcArr[i];
    const uint64_t d = (pl==&npc ? dtPlayer : dt);
    if(freeCam && pl==&npc)
      continue;
    if(pl==nullptr || bubble.failed) {
      npc.tick(d);
      continue;
      }
    const bool linked = links.contains(&npc);
    const float plD2 = (npc.position() - farPlPos).quadLength();
#ifdef __3DS__
    if(sliceFar && pl!=&npc && plD2>8000.f*8000.f && !linked &&
       !npc.isTalk() && !npc.isAttack() && !npc.target() &&
       !(partyAivar < zenkit::INpc::aivar_count && npc.handle().aivar[partyAivar] != 0) &&
       !(dialog && Gothic::inst().isNpcInDialog(npc)) &&
       !(farEnd > firstFar ? (i>=firstFar && i<farEnd) : (i>=firstFar || i<farEnd))) {
      ++skipped;
      continue;
      }
#endif
    if(npc.isFarSleeping()) {
      if(!linked && plD2 >= 3000.f * 3000.f) {
        checkCenter(*pl);
        continue;
        }
      npc.wakeSleep();
      }
    const bool observe = bubble.observed < 240;
    if(!observe && plD2 > 6000.f * 6000.f && npc.farSleepEligible(linked, *pl)) {
      if(npc.enterFarSleep()) {
        checkCenter(*pl);
        continue;
        }
      }
    if(!active.active(i)) {
#ifdef __3DS__
      const auto start = ((i + profTick) % 32 == 0) ? svcGetSystemTick() : 0;
#endif
      const bool slept = npc.resumeSleep(d,linked);
#ifdef __3DS__
      if(start!=0) {
        sleepCycles += svcGetSystemTick() - start;
        ++sleepSamples;
        }
#endif
      if(slept) {
        npc.park(dormant,i,sleepCenter);
        ++predicted;
        ++deferred;
        continue;
        }
      ++woken;
      }
    npc.updateBand(*pl);
    auto       work    = observe ? npc.bubbleWork(d, linked, false) : Work::Full;
    const auto actual  = npc.tick(d);
    if(actual==Work::Full && profNow) {
      npc.bubbleWork(d,linked,false);
      const float d2 = (npc.position() - pl->position()).quadLength();
      const int band = d2 < 3000.f*3000.f ? 0 : (d2 < 6000.f*6000.f ? 1 : (d2 < 7100.f*7100.f ? 2 : 3));
      ++fullDist[band];
      }
    checkCenter(*pl);
    npc.pinLinks(links);
    if(!observe && bubble.enabled(actual))
      work = npc.bubbleWork(d, linked, true);
    if(work!=Work::Full) {
      ++predicted;
      bubble.verify(work,actual);
      if(bubble.enabled(work))
        npc.schedule(work);
      if(bubble.failed) {
        wakeDormant();
        PortEngine::ogDiag("runtime.bubble mismatch id=%d expected=%u actual=%u",
                           int(npc.handle().id),unsigned(work),unsigned(actual));
        }
      }
    }
  dormant.cursor = Dormant::capacity;
  bubble.finishTick();
#ifdef __3DS__
  gOgNpcCounters[27] += skipped;
  gOgNpcCounters[30] += skipped;
  costs.enabled = false;
  const double npcMs = g3::sys::timeMs()-pt0;
  if(npcMs>=35 && costs.peak!=0) {
    PortEngine::ogDiag("runtime.npcslow ms=%.2f id=%d command=%d peak=%.2f action=%.2f man=%.2f hdr=%.2f",
                       npcMs, costs.peakNpc, costs.peakStage, double(costs.peak) / 268000.0,
                       double(costs.cycles[9]) / 268000.0, loads.manSamples.ms - man0.ms,
                       loads.manOpen.ms - hdr0.ms);
    }
  static uint32_t candidates = 0, bypassed = 0, visits = 0, lateWake = 0, parked = 0;
  parked += skipped;
  lateWake   += woken;
  candidates += predicted;
  bypassed   += deferred;
  visits     += uint32_t(npcArr.size());
  gOgNpcProfOn = 0;
  gOgNpcProfThis = 0;
  if(profNow) {
    const double ovh = gOgTimerPairs ? double(gOgTimerPairCycles)/double(gOgTimerPairs) : 0.0;
    const double scale = gOgNpcSampled ? (double(gOgNpcSampleCtr)/double(gOgNpcSampled))/268000.0 : 0.0;
    const double guard = sleepSamples ? double(sleepCycles) / double(sleepSamples) - ovh : 0.0;
    PortEngine::ogDiag("runtime.dispatch prepare=%.3f sleepEstimate=%.3f samples=%u deep=%u",
                       double(prepareCycles) / (60 * 268000.), guard * double(bypassed + lateWake) / (60 * 268000.),
                       unsigned(sleepSamples),unsigned(parked/60));
    PortEngine::ogDiag("runtime.park try=%u dry=%u barrier=%u idle=%u policy=%u still=%u trans=%u near=%u busy=%u ok=%u",
                       unsigned(parkStats[0]/60), unsigned(parkStats[1]/60), unsigned(parkStats[2]/60),
                       unsigned(parkStats[3]/60), unsigned(parkStats[4]/60), unsigned(parkStats[5]/60),
                       unsigned(parkStats[6]/60), unsigned(parkStats[7]/60), unsigned(parkStats[8]/60),
                       unsigned(parkStats[9]/60));
    PortEngine::ogDiag("runtime.why linked=%u player=%u down=%u attack=%u talk=%u target=%u look=%u go=%u unused=%u cast=%u queue=%u unstarted=%u loop=%u routine=%u noanim=%u events=%u script=%u trans=%u mob=%u unknown=%u move=%u",
                       unsigned(fullWhy[0]), unsigned(fullWhy[1]), unsigned(fullWhy[2]), unsigned(fullWhy[3]),
                       unsigned(fullWhy[4]), unsigned(fullWhy[5]), unsigned(fullWhy[6]), unsigned(fullWhy[7]),
                       unsigned(fullWhy[8]), unsigned(fullWhy[9]), unsigned(fullWhy[10]), unsigned(fullWhy[11]),
                       unsigned(fullWhy[12]), unsigned(fullWhy[13]), unsigned(fullWhy[14]), unsigned(fullWhy[15]),
                       unsigned(fullWhy[16]), unsigned(fullWhy[17]), unsigned(fullWhy[18]), unsigned(fullWhy[19]),
                       unsigned(fullWhy[20]));
    for(auto& v : fullWhy) v = 0;
    PortEngine::ogDiag("runtime.fullwhy bands=%u/%u/%u/%u skip mob=%u flags=%u nocol=%u mov=%u slide=%u stable=%u pos=%u y=%u cw=%u water=%u anim=%u",
                       unsigned(fullDist[0]), unsigned(fullDist[1]), unsigned(fullDist[2]), unsigned(fullDist[3]),
                       unsigned(skipWhy[0]), unsigned(skipWhy[1]), unsigned(skipWhy[2]), unsigned(skipWhy[3]),
                       unsigned(skipWhy[4]), unsigned(skipWhy[5]), unsigned(skipWhy[6]), unsigned(skipWhy[7]),
                       unsigned(skipWhy[8]), unsigned(skipWhy[9]), unsigned(skipWhy[10]));
    for(auto& v : skipWhy) v = 0;
    for(auto& v : fullDist) v = 0;
    fullWhyOn = 0;
    for(auto& v : parkStats) v = 0;
    prepareCycles = sleepCycles = sleepSamples = 0;
    PortEngine::ogDiag("runtime.bubble observed=%u verified=%u failed=%u candidates=%u bypass=%u full=%u lateWake=%u",
                       unsigned(bubble.observed),unsigned(bubble.verified),unsigned(bubble.failed),
                       unsigned((candidates+parked)/60),unsigned((bypassed+parked)/60),
                       unsigned((visits-bypassed-parked)/60),unsigned(lateWake/60));
    candidates = bypassed = visits = lateWake = parked = 0;
    PortEngine::ogDiag("runtime.npcprof sampled=%u ovh=%.1f", unsigned(gOgNpcSampled), ovh);
    if(auto* cc = owner.physic() ? owner.physic()->collisionCachePtr() : nullptr) {
      PortEngine::ogDiag("runtime.colstat reads=%llu bytes=%llu evict=%llu hit=%llu miss=%llu solid=%llu water=%llu mixed=%llu skip=%llu cached=%llu",
        (unsigned long long)cc->readCalls(), (unsigned long long)cc->readBytes(),
        (unsigned long long)cc->evictionCount(), (unsigned long long)cc->cacheHits(),
        (unsigned long long)cc->cacheMisses(), (unsigned long long)cc->missSolidOnly(),
        (unsigned long long)cc->missWaterOnly(), (unsigned long long)cc->missMixed(),
        (unsigned long long)cc->layerSkipped(), (unsigned long long)cc->cachedBytes());
    }
    if(auto* vc = owner.physic() ? owner.physic()->vobCollisionPtr() : nullptr) {
      PortEngine::ogDiag("runtime.vobcache reads=%llu bytes=%llu evict=%llu hit=%llu miss=%llu cached=%llu",
        (unsigned long long)vc->kindReads(), (unsigned long long)vc->kindBytesRead(),
        (unsigned long long)vc->kindEvictions(), (unsigned long long)vc->kindHits(),
        (unsigned long long)vc->kindMisses(), (unsigned long long)vc->cachedKindBytes());
    }
#if !defined(__3DS__) || defined(G3DS_OG_VERBOSE_PROFILE)
    for(int base=0; base<30; base+=6) {
      char line[512]; int n=0;
      n += snprintf(line+n,sizeof(line)-size_t(n),"runtime.npcst%d", base/6);
      for(int k=0;k<6 && base+k<30;++k) {
        const int id=base+k;
        double c = double(gOgNpcStageCycles[id]);
        if(gOgNpcStageCalls[id]>0) {
          double sub = ovh*double(gOgNpcStageCalls[id]);
          if(c>sub) c-=sub; else c=0;
        }
        n += snprintf(line+n,sizeof(line)-size_t(n)," s%d=%.2f/%u", id, c*scale, unsigned(gOgNpcStageCalls[id]));
      }
      PortEngine::ogDiag("%s", line);
    }
#endif
    PortEngine::ogDiag("runtime.npccnt w=%llu go=%llu atk=%llu look=%llu mv=%llu ai=%llu idle=%llu ev=%llu tr=%llu dead=%llu mvc=%llu stay=%llu full=%llu trymv=%llu drop=%llu wat=%llu hcol=%llu landcap=%llu rayd=%llu wsurf=%llu skip=%llu",
      (unsigned long long)(gOgNpcCounters[0]/60), (unsigned long long)(gOgNpcCounters[1]/60),
      (unsigned long long)(gOgNpcCounters[2]/60), (unsigned long long)(gOgNpcCounters[3]/60),
      (unsigned long long)(gOgNpcCounters[4]/60), (unsigned long long)(gOgNpcCounters[5]/60),
      (unsigned long long)(gOgNpcCounters[6]/60), (unsigned long long)(gOgNpcCounters[7]/60),
      (unsigned long long)(gOgNpcCounters[8]/60), (unsigned long long)(gOgNpcCounters[9]/60),
      (unsigned long long)(gOgNpcCounters[11]/60), (unsigned long long)(gOgNpcCounters[12]/60),
      (unsigned long long)(gOgNpcCounters[13]/60), (unsigned long long)(gOgNpcCounters[14]/60),
      (unsigned long long)(gOgNpcCounters[15]/60), (unsigned long long)(gOgNpcCounters[16]/60),
      (unsigned long long)(gOgNpcCounters[17]/60), (unsigned long long)(gOgNpcCounters[18]/60),
      (unsigned long long)(gOgNpcCounters[19]/60), (unsigned long long)(gOgNpcCounters[20]/60),
      (unsigned long long)(gOgNpcCounters[30]/60));
    PortEngine::ogDiag("runtime.schedule barrier=%u loopWait=%u sleeping=%u active=%u stationaryDeferred=%u",
      unsigned(gOgNpcCounters[26]/60),unsigned(gOgNpcCounters[27]/60),
      unsigned(gOgNpcCounters[28]/60),unsigned(gOgNpcCounters[29]/60),unsigned(gOgNpcCounters[30]/60));
    for(auto& v : gOgNpcStageCycles) v = 0;
    for(auto& v : gOgNpcStageCalls) v = 0;
    for(auto& v : gOgNpcCounters) v = 0;
    gOgTimerPairCycles = 0;
    gOgTimerPairs = 0;
  }
  const double ptNpc = g3::sys::timeMs();
#endif
#if defined(__3DS__) && defined(G3DS_OG_PROFILE)
  const uint64_t tNpc = g3::sys::timeMs();
#endif

  for(auto& i:routines) {
    auto s = i.stateByTime(owner.time());
    if(s!=i.curState) {
      setMobState(i.scheme,s);
      i.curState = s;
      }
    }
#ifdef __3DS__
  const double ptRout = g3::sys::timeMs();
#endif
#if defined(__3DS__) && defined(G3DS_OG_PROFILE)
  const uint64_t tRoutines = g3::sys::timeMs();
#endif

  collisionZn.erase(std::remove_if(collisionZn.begin(), collisionZn.end(), [](CollisionZone* b){
    return b==nullptr;
    }), collisionZn.end());

  for(CollisionZone* z:collisionZn)
    z->tick(dt);
#ifdef __3DS__
  const double ptZone = g3::sys::timeMs();
#endif

#if defined(__3DS__) && defined(G3DS_OG_PROFILE)
  { OgProf _p(20);
  for(auto& i:interactiveObj)
    if(i->needsTick())
      i->tick(dt);
  }
#else
  for(auto& i:interactiveObj)
    if(i->needsTick())
      i->tick(dt);
#endif
#ifdef __3DS__
  const double ptInter = g3::sys::timeMs();
#endif

  for(auto i:triggersTk)
    i->tick(dt);
#ifdef __3DS__
  const double ptTkTrig = g3::sys::timeMs();
#endif
#if defined(__3DS__) && defined(G3DS_OG_PROFILE)
  const uint64_t tTrig = g3::sys::timeMs();
#endif

  tickTriggers(dt);
#ifdef __3DS__
  const double ptTrigEvt = g3::sys::timeMs();
#endif
#if defined(__3DS__) && defined(G3DS_OG_PROFILE)
  const uint64_t tEvt = g3::sys::timeMs();
#endif

  bullets.remove_if([](Bullet& b){
    return b.isFinished();
    });

  for(size_t i=0; i<effects.size();) {
    if(effects[i].timeUntil<owner.tickCount()) {
      effects[i].eff.setActive(false);
      effects[i] = std::move(effects.back());
      effects.pop_back();
      } else {
      effects[i].eff.tick(dt);
      ++i;
      }
    }
#ifdef __3DS__
  const double ptEvt = g3::sys::timeMs();
#endif

  npcNear.clear();
  npcAnimNear.clear();
  //const int   PERC_DIST_INTERMEDIAT = 1000;
  const float nearDist              = 3000*3000;
  const float farDist               = 6000*6000;
  const float animDist              = 5000.f*5000.f;

  auto cpos  = camera!=nullptr ? camera->originLwc() : Vec3();
  auto plPos = pl!=nullptr ? pl->position() : cpos;
  if(pl)
    checkCenter(*pl);
  for(size_t index=dormant.next(0); index<npcArr.size(); index=dormant.next(index+1)) {
    auto& i = npcArr[index];
    float dist = (i->position()-plPos).quadLength();
    if(dist<animDist)
      npcAnimNear.push_back(uint32_t(index));
    if(dist<nearDist){
      npcNear.push_back(i.get());
      if(i.get()!=pl)
        i->setProcessPolicy(NpcProcessPolicy::AiNormal);
      } else
    if(dist<farDist) {
      i->setProcessPolicy(NpcProcessPolicy::AiFar);
      } else {
      i->setProcessPolicy(NpcProcessPolicy::AiFar2);
      }
    // debug
    // if(i.get()!=pl)
    //   i->setProcessPolicy(NpcProcessPolicy::AiFar2);
    }
#ifdef __3DS__
  const double ptNearBuild = g3::sys::timeMs();
#endif
  tickNear(dt);
#ifdef __3DS__
  const double ptNear = g3::sys::timeMs();
#endif
#if defined(__3DS__) && defined(G3DS_OG_PROFILE)
  const uint64_t tNear = g3::sys::timeMs();
#endif

  if(pl==nullptr) {
#ifdef __3DS__
    gWobjPerf2.add(ptNpc-pt0, ptRout-ptNpc, ptZone-ptRout, ptInter-ptZone, ptTkTrig-ptInter,
                   ptTrigEvt-ptTkTrig, ptEvt-ptTrigEvt, ptNearBuild-ptEvt, ptNear-ptNearBuild,
                   0, ptNear-pt0);
#endif
#if defined(__3DS__) && defined(G3DS_OG_PROFILE)
    PortEngine::ogDiag("runtime.wobj tick=%u npc=%llu rout=%llu inter=%llu trig=%llu evt=%llu rest=%llu near=%llu perc=0",
                       unsigned(dbgTick), (unsigned long long)(tNpc - t0),
                       (unsigned long long)(tRoutines - tNpc), (unsigned long long)(tTrig - tRoutines),
                       (unsigned long long)(tEvt - tTrig), (unsigned long long)(tNear - tEvt),
                       (unsigned long long)(tNear - t0), (unsigned long long)(tNear - tEvt));
    ++dbgTick;
#endif
    return;
    }

  for(auto& ptr:npcNear) {
    Npc& i = *ptr;
    if(i.isPlayer() || i.isDead())
      continue;

    const uint64_t percNextTime = i.percNextTime();
    if(percNextTime<=owner.tickCount()) {
      i.perceptionProcess(*pl);
      }

    if(i.processPolicy()==NpcProcessPolicy::AiNormal) {
      for(auto& r:passive)
        passivePerceptionProcess(r, *ptr, *pl);
      }
    }
#ifdef __3DS__
  const double ptEnd = g3::sys::timeMs();
  gWobjPerf2.add(ptNpc-pt0, ptRout-ptNpc, ptZone-ptRout, ptInter-ptZone, ptTkTrig-ptInter,
                 ptTrigEvt-ptTkTrig, ptEvt-ptTrigEvt, ptNearBuild-ptEvt, ptNear-ptNearBuild,
                 ptEnd-ptNear, ptEnd-pt0);
#endif
#if defined(__3DS__) && defined(G3DS_OG_PROFILE)
  const uint64_t tEnd = g3::sys::timeMs();
  PortEngine::ogDiag("runtime.wobj tick=%u npc=%llu rout=%llu inter=%llu trig=%llu evt=%llu rest=%llu near=%llu perc=%llu",
                     unsigned(dbgTick), (unsigned long long)(tNpc - t0),
                     (unsigned long long)(tRoutines - tNpc), (unsigned long long)(tTrig - tRoutines),
                     (unsigned long long)(tEvt - tTrig), (unsigned long long)(tNear - tEvt),
                     (unsigned long long)(tEnd - tNear), (unsigned long long)(tNear - tEvt),
                     (unsigned long long)(tEnd - tNear));
  ++dbgTick;
#endif
  }

uint32_t WorldObjects::npcId(const Npc *ptr) const {
  if(ptr==nullptr)
    return uint32_t(-1);
  for(size_t i=0;i<npcArr.size();++i)
    if(npcArr[i].get()==ptr)
      return uint32_t(i);
  return uint32_t(-1);
  }

uint32_t WorldObjects::itmId(const void *ptr) const {
  for(size_t i=0;i<itemArr.size();++i)
    if(&itemArr[i]->handle()==ptr)
      return uint32_t(i);
  return uint32_t(-1);
  }

uint32_t WorldObjects::mobsiId(const void* ptr) const {
  uint32_t ret=0;
  for(auto& i:interactiveObj) {
    if(i==ptr)
      return ret;
    ++ret;
    }
  return uint32_t(-1);
  }

Npc* WorldObjects::addNpc(size_t npcInstance, std::string_view at) {
  Npc* npc = new Npc(owner,npcInstance,at);
  if(auto pos = npc->currentTaPoint()) {
    if(pos->isLocked()) {
      auto p = owner.findNextPoint(*pos);
      if(p!=nullptr)
        pos = p;
      }
    npc->setPosition  (pos->position() );
    npc->setDirection (pos->direction());
    npc->attachToPoint(pos);
    npc->updateTransform();
    owner.script().invokeRefreshAtInsert(*npc);
    npcArr.emplace_back(npc);
    } else {
    const auto* sym = owner.script().findSymbol(npcInstance);
    Log::e("addNpc: ", npcInstance, " (", (sym!=nullptr ? sym->name() : "nullptr" ), ") has invalid spawnpoint (", at, ")");
    auto& point = owner.deadPoint();
    npc->attachToPoint(nullptr);
    npc->setPosition(point.position());
    npc->updateTransform();
    npcInvalid.emplace_back(npc);
    }

  return npc;
  }

Npc* WorldObjects::addNpc(size_t npcInstance, const Vec3& pos) {
  auto point = owner.findWayPoint(pos);
  if(point==nullptr) {
    point = owner.findFreePoint(pos, "");
    }

  auto pstr  = point==nullptr ? "" : point->name; // vanilla assign some point to all npc's
  Npc* npc   = new Npc(owner,npcInstance,pstr);
  npc->setPosition  (pos.x,pos.y,pos.z);
  npc->updateTransform();
  owner.script().invokeRefreshAtInsert(*npc);

  npcArr.emplace_back(npc);
  return npc;
  }

Npc* WorldObjects::insertPlayer(std::unique_ptr<Npc> &&npc, std::string_view at) {
  auto pos = owner.findPoint(at);
  if(pos==nullptr) {
    Log::e("insertPlayer: invalid waypoint, using fallback");
    // freemine.zen
    pos = &owner.startPoint();
    }

  if(pos->isLocked()) {
    auto p = owner.findNextPoint(*pos);
    if(p)
      pos=p;
    }
#ifdef __3DS__
  PortEngine::ogDiag("player spawn: marker=%.1f,%.1f,%.1f groundY=%.1f",
                     pos->position().x,pos->position().y,pos->position().z,pos->groundPos.y);
#endif
  npc->setPosition  (pos->groundPos  );
  npc->setDirection (pos->direction());
  npc->attachToPoint(pos);
  npc->updateTransform();
  npcArr.emplace_back(std::move(npc));
  return npcArr.back().get();
  }

std::unique_ptr<Npc> WorldObjects::takeNpc(const Npc* ptr) {
  for(size_t i=0; i<npcArr.size(); ++i){
    auto& npc=*npcArr[i];
    if(&npc==ptr){
      wakeDormant();
      auto ret=std::move(npcArr[i]);
      npcArr.erase(npcArr.begin() + int32_t(i));
      return ret;
      }
    }
  return nullptr;
  }

void WorldObjects::removeNpc(Npc& npc) {
  auto ptr = takeNpc(&npc);
  if(ptr==nullptr)
    return;
  auto& point = owner.deadPoint();
  npc.attachToPoint(nullptr);
  npc.setPosition(point.position());
  npc.updateTransform();
  npcRemoved.emplace_back(std::move(ptr));
  }

void WorldObjects::tickNear(uint64_t /*dt*/) {
#ifdef __3DS__
  static bool dbgNear = false;
  if(!dbgNear) {
    dbgNear = true;
    PortEngine::ogDiag("runtime.near npc=%zu zones=%zu", npcNear.size(), collisionZn.size());
  }
#endif
  // One coarse cell covers the near list (normally within 3000 of the player).
  // Retain original indices: callbacks can append zones or leave null slots.
  constexpr float cellRadius = 8192.f;
  size_t          candidates[128];
  size_t          count = 0;
  Vec3            center;
  bool            dirty    = true;
  bool            overflow = false;
  for(Npc* i:npcNear) {
    // Hoist the NPC bounds out of the zone loop. Callbacks can move the NPC,
    // so refresh them after an intersection before checking later zones.
    auto prepare = [i](Tempest::Vec3& p, Tempest::Vec3& sz) {
      p  = i->centerPosition();
      sz = Tempest::Vec3(0);
      if(const Tempest::Vec3* bbox = i->bBox()) {
        sz = (bbox[1]-bbox[0])*0.5f;
        p += (bbox[1]+bbox[0])*0.5f;
        }
      };
    Tempest::Vec3 p, sz;
    prepare(p,sz);
    if(dirty) {
      center   = p;
      count    = 0;
      dirty    = false;
      overflow = false;
      for(size_t r=0; r<collisionZn.size(); ++r) {
        auto* z = collisionZn[r];
        if(z == nullptr || !z->overlapsXZ(center, cellRadius))
          continue;
        if(count==std::size(candidates)) {
          overflow = true;
          break;
          }
        candidates[count++] = r;
        }
      }
    // Capsules use the NPC's X extent for both axes. Leave a margin for
    // roundoff and use the exact scan for outliers and crowded cells.
    const float extent  = std::max(std::fabs(sz.x), std::fabs(sz.z));
    bool        indexed = !overflow && std::fabs(p.x - center.x) + extent < cellRadius - 1.f &&
                          std::fabs(p.z - center.z) + extent < cellRadius - 1.f;
    for(size_t k=0; k<(indexed ? count : collisionZn.size()); ++k) {
      const size_t   r = indexed ? candidates[k] : k;
      CollisionZone* z = collisionZn[r];
      if(z!=nullptr && z->checkPosPrepared(p,sz)) {
        const auto& inside = z->intersections();
        if(std::find(inside.begin(), inside.end(), i) != inside.end())
          continue;
        // A new intersection can move any zone or NPC. Finish this NPC
        // against the live array, then rebuild for the next one.
        dirty   = true;
        indexed = false;
        k       = r;
        z->onIntersect(*i);
        prepare(p,sz);
        }
      }
    }
  }

void WorldObjects::triggerEvent(const TriggerEvent &e) {
  triggerEvents.push_back(e);
  }

void WorldObjects::tickTriggers(uint64_t /*dt*/) {
  execDelayedEvents();

  auto evt = std::move(triggerEvents);
  triggerEvents.clear();

  for(auto& e:evt)
    owner.execTriggerEvent(e);
  }

void WorldObjects::execDelayedEvents() {
  auto def = std::move(triggersDef);
  triggersDef.clear();
  for(auto i:def) {
    i->processDelayedEvents();
    if(i->hasDelayedEvents())
      triggersDef.push_back(i);
    }
  }

bool WorldObjects::execTriggerEvent(const TriggerEvent& e) {
  bool emitted=false;

  for(auto& i:triggers) {
    auto& t = *i;
    if(t.name()!=e.target)
      continue; // NOTE: trigger name is not unique - more then one trigger can be activated
    t.processEvent(e);
    emitted = true;
    }

  return emitted;
  }

void WorldObjects::updateAnimation(uint64_t dt) {
  static bool doAnim=true;
  if(!doAnim)
    return;
  if(dt==0)
    return;
  Workers::parallelTasks(npcArr,[dt](std::unique_ptr<Npc>& i){
    i->updateAnimation(dt);
    });
  interactiveObj.parallelFor([dt](Interactive& i){
    i.updateAnimation(dt);
    });
  }

bool WorldObjects::isTargeted(Npc& dst) {
  for(auto& i:npcNear) {
    if(isTargetedBy(*i,dst))
      return true;
    }
  return false;
  /*
  std::atomic_flag flg = ATOMIC_FLAG_INIT;
  Workers::parallelFor(npcArr,[&dst,&flg](std::unique_ptr<Npc>& i) {
    if(isTargetedBy(*i,dst))
      flg.test_and_set();
    });
  return flg.test_and_set();
  */
  }

bool WorldObjects::isTargetedBy(Npc& npc, Npc& dst) {
  if(npc.target()!=&dst)
    return false;
  if(npc.processPolicy()!=NpcProcessPolicy::AiNormal || npc.weaponState()==WeaponState::NoWeapon)
    return false;
  if(!npc.isAttack())
    return false;
  return true;
  }

Npc *WorldObjects::findHero() {
  for(auto& i:npcArr){
    if(i->processPolicy()==NpcProcessPolicy::Player)
      return i.get();
    }
  return nullptr;
  }

Npc *WorldObjects::findNpcByInstance(size_t instance, size_t n) {
  for(auto& i:npcArr) {
    if(i->handle().symbol_index()==instance) {
      if(n==0)
        return i.get();
      --n;
      }
    }
  return nullptr;
  }

Item* WorldObjects::findItemByInstance(size_t instance, size_t n) {
  for(auto& i:itemArr) {
    if(i->handle().symbol_index()==instance) {
      if(n==0)
        return i.get();
      --n;
      }
    }
  return nullptr;
  }

void WorldObjects::detectNpcNear(const std::function<void(Npc&)>& f) {
  for(auto& i:npcNear)
    f(*i);
  }

void WorldObjects::detectNpc(const float x, const float y, const float z,
                             const float r, const std::function<void(Npc&)>& f) {
  float maxDist=r*r;
  for(auto& i:npcArr) {
    auto qDist = (i->position()-Vec3(x,y,z)).quadLength();
    if(qDist<maxDist)
      f(*i);
    }
  }

void WorldObjects::detectItem(const float x, const float y, const float z,
                              const float r, const std::function<void(Item&)>& f) {
  const Vec3 p{x,y,z};
  const float maxDist=r*r;
#ifdef __3DS__
  // Use the resident spatial tree; the callback still applies the exact
  // original radius test so the result set is unchanged.
  items.find(p,r,[&](Item& i){
    if((i.position()-p).quadLength()<maxDist)
      f(i);
    });
#else
  for(auto& i:itemArr) {
    auto qDist = (i->position()-p).quadLength();
    if(qDist<maxDist)
      f(*i);
    }
#endif
  }

void WorldObjects::detectInteractive(const float x, const float y, const float z,
                                     const float r, const std::function<void(Interactive&)>& f) {
  const Vec3 p{x,y,z};
  const float maxDist=r*r;
#ifdef __3DS__
  interactiveObj.find(p,r,[&](Interactive& i){
    if((i.position()-p).quadLength()<maxDist)
      f(i);
    });
#else
  for(auto& i:interactiveObj) {
    if((i->position()-p).quadLength()<maxDist)
      f(*i);
    }
#endif
  }

void WorldObjects::addTrigger(AbstractTrigger* tg) {
  triggers.emplace_back(tg);
  }

void WorldObjects::enableDefTrigger(AbstractTrigger& t) {
  for(auto& i:triggersDef)
    if(i==&t)
      return;
  triggersDef.push_back(&t);
  }

bool WorldObjects::triggerOnStart(bool firstTime) {
  bool ret = false;
  TriggerEvent evt("","",firstTime ? TriggerEvent::T_StartupFirstTime : TriggerEvent::T_Startup);
  for(auto& i:triggers) {
    if(auto ts = dynamic_cast<TriggerWorldStart*>(i)) {
      ts->processEvent(evt);
      ret = true;
      }
    }
  return ret;
  }

void WorldObjects::enableTicks(AbstractTrigger& t) {
  for(auto& i:triggersTk)
    if(i==&t)
      return;
  triggersTk.push_back(&t);
  }

void WorldObjects::disableTicks(AbstractTrigger& t) {
  for(auto& i:triggersTk)
    if(i==&t) {
      i = triggersTk.back();
      triggersTk.pop_back();
      return;
      }
  }

void WorldObjects::setCurrentCs(CsCamera* cs) {
  currentCsCamera = cs;
  }

CsCamera* WorldObjects::currentCs() const {
  return currentCsCamera;
  }

void WorldObjects::enableCollizionZone(CollisionZone& z) {
  collisionZn.push_back(&z);
  }

void WorldObjects::disableCollizionZone(CollisionZone& z) {
  for(auto& i:collisionZn)
    if(i==&z) {
      i = nullptr;
      return;
      }
  }

void WorldObjects::runEffect(Effect&& ex) {
  ex.setBullet(nullptr,owner);

  EffectState e;
  e.eff       = std::move(ex);
  e.timeUntil = owner.tickCount()+e.eff.effectPrefferedTime();
  effects.push_back(std::move(e));
  }

void WorldObjects::stopEffect(const VisualFx& vfx) {
  for(auto& i:npcArr)
    i->stopEffect(vfx);
  }

Item* WorldObjects::addItem(const zenkit::VItem& vob) {
  size_t inst = owner.script().findSymbolIndex(vob.instance);
  Item*  it   = addItem(inst,"");
  if(it==nullptr)
    return nullptr;
  auto m = Tempest::Matrix4x4(vob.rotation.columns[0].x, vob.rotation.columns[1].x, vob.rotation.columns[2].x, vob.position.x,
                              vob.rotation.columns[0].y, vob.rotation.columns[1].y, vob.rotation.columns[2].y, vob.position.y,
                              vob.rotation.columns[0].z, vob.rotation.columns[1].z, vob.rotation.columns[2].z, vob.position.z,
                              0, 0, 0, 1);
  it->setObjMatrix(m);
  return it;
  }

std::unique_ptr<Item> WorldObjects::takeItem(Item &it) {
  for(auto& i:itemArr)
    if(i.get()==&it){
      auto ret=std::move(i);
      i = std::move(itemArr.back());
      itemArr.pop_back();
      items.del(ret.get());
      ret->setPhysicsDisable();
      onItemRemoved(*ret);
      return ret;
      }
  return nullptr;
  }

void WorldObjects::removeItem(Item &it) {
  if(auto ptr=takeItem(it)){
    (void)ptr;
    }
  }

size_t WorldObjects::hasItems(std::string_view tag, size_t itemCls) {
  for(auto& i:interactiveObj)
    if(i->tag()==tag) {
      return i->inventory().itemCount(itemCls);
      }
  return 0;
  }

void WorldObjects::onItemRemoved(const Item& itm) {
  for(auto& i:npcArr)
    i->onWldItemRemoved(itm);
  owner.script().onWldItemRemoved(itm);
  }

Bullet& WorldObjects::shootBullet(const Item& itmId, const Vec3& pos, const Vec3& dir, float tgRange, float speed) {
  bullets.emplace_back(owner,itmId,pos);
  auto& b = bullets.back();

  const float rgnBias = 0.f;
  const float l = dir.length();
  b.setDirection(dir*speed/l);
  b.setTargetRange(tgRange + rgnBias);
  return b;
  }

Item *WorldObjects::addItem(size_t itemInstance, std::string_view at) {
  Item* item = nullptr;
  Tempest::Vec3 pos;
  Tempest::Vec3 dir;
  const WayPoint* waypoint = owner.findPoint(at);

  if(waypoint != nullptr) {
    pos = waypoint->position();
    dir = waypoint->direction();
    }

  item = addItem(itemInstance, pos, dir);
  return item;
  }

Item* WorldObjects::addItem(size_t itemInstance, const Tempest::Vec3& pos) {
  return addItem(itemInstance, pos, {0,0,0});
  }

Item* WorldObjects::addItem(size_t itemInstance, const Tempest::Vec3& pos, const Tempest::Vec3& dir) {
  if(itemInstance==size_t(-1))
    return nullptr;

  std::unique_ptr<Item> ptr{new Item(owner,itemInstance,Item::T_World)};
  auto* it=ptr.get();
  itemArr.emplace_back(std::move(ptr));
  items.add(itemArr.back().get());

  it->setPosition (pos.x, pos.y, pos.z);
  it->setDirection(dir.x, dir.y, dir.z);

  return it;
  }

Item* WorldObjects::addItemDyn(size_t itemInstance, const Tempest::Matrix4x4& pos, size_t ownerNpc) {
  //size_t ItLsTorchburned  = owner.script().findSymbolIndex("ItLsTorchburned");
  size_t ItLsTorchburning = owner.script().findSymbolIndex("ItLsTorchburning");

  if(itemInstance==size_t(-1))
    return nullptr;

  std::unique_ptr<Item> ptr;
  if(itemInstance==ItLsTorchburning)
    ptr.reset(new ItemTorchBurning(owner,itemInstance,Item::T_WorldDyn)); else
    ptr.reset(new Item(owner,itemInstance,Item::T_WorldDyn));

  auto* it=ptr.get();
  it->handle().owner = ownerNpc==size_t(-1) ? 0 : int32_t(ownerNpc);
  itemArr.emplace_back(std::move(ptr));
  items.add(itemArr.back().get());

  it->setObjMatrix(pos);

  return it;
  }

void WorldObjects::addInteractive(Interactive* obj) {
  interactiveObj.add(obj);
  }

void WorldObjects::addStatic(StaticObj* obj) {
  objStatic.push_back(obj);
  }

void WorldObjects::addRoot(const std::shared_ptr<zenkit::VirtualObject>& vob, bool startup) {
  auto p = Vob::load(nullptr,owner,*vob,(startup ? Vob::Startup : Vob::None) | Vob::Static);
  if(p==nullptr)
    return;
  rootVobs.emplace_back(std::move(p));
  }

void WorldObjects::invalidateVobIndex() {
  items.invalidate();
  interactiveObj.invalidate();
  }

Interactive* WorldObjects::validateInteractive(Interactive *def) {
  return interactiveObj.hasObject(def) ? def : nullptr;
  }

Npc *WorldObjects::validateNpc(Npc *def) {
  if(def==nullptr)
    return nullptr;
  for(auto& i:npcArr)
    if(i.get()==def)
      return def;
  return nullptr;
  }

Item *WorldObjects::validateItem(Item *def) {
  return items.hasObject(def) ? def : nullptr;
  }

bool WorldObjects::testFocusNpc(const Npc &pl, Npc* def, const SearchOpt& opt) {
  if(def && testObj(*def,pl,opt))
    return true;
  return false;
  }

Interactive* WorldObjects::findInteractive(const Npc &pl, Interactive* def, const SearchOpt& opt) {
  def = validateInteractive(def);
  if(def && testObj(*def,pl,opt))
    return def;
  if(owner.view()==nullptr)
    return nullptr;
  if(!bool(opt.collectType&TARGET_TYPE_ALL))
    return nullptr;

  Interactive* ret  = nullptr;
  float        rlen = opt.rangeMax*opt.rangeMax;
  interactiveObj.find(pl.position(),opt.rangeMax,[&](Interactive& n){
    float nlen = rlen;
    if(testObj(n,pl,opt,nlen)){
      rlen = nlen;
      ret  = &n;
      }
    return false;
    });
  return ret;
  }

Interactive* WorldObjects::findInteractiveLocked(const Npc& pl, Interactive* def, const SearchOpt& opt) {
  def = validateInteractive(def);
  if(def && def->needToLockpick(pl) && testObj(*def,pl,opt))
    return def;
  if(owner.view()==nullptr)
    return nullptr;
  if(!bool(opt.collectType&TARGET_TYPE_ALL))
    return nullptr;

  Interactive* ret  = nullptr;
  float        rlen = opt.rangeMax*opt.rangeMax;
  interactiveObj.find(pl.position(),opt.rangeMax,[&](Interactive& n){
    if(!n.needToLockpick(pl))
      return false;
    float nlen = rlen;
    if(testObj(n,pl,opt,nlen)){
      rlen = nlen;
      ret  = &n;
      }
    return false;
    });
  return ret;
  }

Npc* WorldObjects::findNpcNear(const Npc& pl, Npc* def, const SearchOpt& opt) {
  def = validateNpc(def);
  if(def) {
    auto xopt  = opt;
    xopt.flags = SearchFlg(xopt.flags | SearchFlg::NoAngle | SearchFlg::NoRay);
    if(def && testObj(*def,pl,xopt))
      return def;
    }
  auto r = findObj(npcNear,pl,opt);
  if(r!=nullptr && (!Gothic::options().hideFocus || !r->isDead() ||
                     r->inventory().iterator(Inventory::T_Ransack).isValid()))
    return r;
  return nullptr;
  }

Item *WorldObjects::findItem(const Npc &pl, Item *def, const SearchOpt& opt) {
  def = validateItem(def);
  if(def && testObj(*def,pl,opt))
    return def;
  if(owner.view()==nullptr)
    return nullptr;
  if(!bool(opt.collectType&(TARGET_TYPE_ALL|TARGET_TYPE_ITEMS)))
    return nullptr;

  Item* ret  = nullptr;
  float rlen = opt.rangeMax*opt.rangeMax;
  items.find(pl.position(),opt.rangeMax,[&](Item& n){
    float nlen = rlen;
    if(testObj(n,pl,opt,nlen)){
      rlen = nlen;
      ret  = &n;
      }
    return false;
    });
  return ret;
  }

void WorldObjects::marchInteractives(DbgPainter &p) const {
  static bool ddraw=false;
  if(!ddraw)
    return;
  for(auto& i:interactiveObj) {
    auto m = p.mvp;
    m.mul(i->transform());

    float x=0,y=0,z=0;
    m.project(x,y,z);

    if(z<0.f || z>1.f)
      continue;

    x = (0.5f*x+0.5f)*float(p.w);
    y = (0.5f*y+0.5f)*float(p.h);

    p.setBrush(Tempest::Color(1,1,1,1));
    p.painter.drawRect(int(x),int(y),1,1);

    i->marchInteractives(p);
    }
  }

void WorldObjects::marchCsCameras(DbgPainter& p) const {
  for(auto& i:triggers)
    if(auto c = dynamic_cast<CsCamera*>(i)) {
      c->debugDraw(p);
      }
  }

void WorldObjects::drawVobBoxNpcNear(DbgPainter& p) const {
  for(auto& i:npcNear)
    i->drawVobBox(p);

  auto camera = Gothic::inst().camera();
  const float nearDist = 3000*3000;
  for(auto& i:interactiveObj) {
    auto bbox = i->bBox();
    auto pos  = (bbox[0]+bbox[1])*0.5f;
    if((pos-camera->originLwc()).quadLength() > nearDist)
      continue;
    i->drawVobBox(p);
    }

  for(auto& i:items) {
    auto pos = i->midPosition();
    if((pos-camera->originLwc()).quadLength() > nearDist)
      continue;
    i->drawVobBox(p);
    }

  for(auto& i:collisionZn) {
    if(i==nullptr)
      continue;
    auto pos = i->position();
    if((pos-camera->originLwc()).quadLength() > nearDist)
      continue;
    i->drawVobBox(p);
    }
  }

Interactive *WorldObjects::availableMob(const Npc &pl, std::string_view dest) {
  const float  dist = MOBSI_SEARCH_DISTANCE;
  Interactive* ret  = nullptr;

  if(auto i = pl.interactive()){
    if(i->checkMobName(dest))
      return i;
    }

  float curDist=dist*dist;
  interactiveObj.find(pl.position(),dist,[&](Interactive& i){
    if(i.isAvailable() && i.checkMobName(dest)) {
      float d = pl.qDistTo(i);
      if(d<curDist){
        ret    = &i;
        curDist = d;
        }
      }
    return false;
    });

  if(ret==nullptr)
    return nullptr;
  return ret;
  }

void WorldObjects::setMobRoutine(gtime time, std::string_view scheme, int32_t state) {
  MobRoutine r;
  r.time  = time;
  r.state = state;

  for(auto& i:routines) {
    if(i.scheme==scheme) {
      i.routines.push_back(r);
      std::sort(i.routines.begin(),i.routines.end(),[](const MobRoutine& l, const MobRoutine& r){
        return l.time<r.time;
        });
      return;
      }
    }
  MobStates st;
  st.scheme = scheme;
  st.routines.push_back(r);
  routines.emplace_back(std::move(st));
  }

void WorldObjects::sendPassivePerc(Npc &self, Npc &other, Npc* victim, Item* itm, int32_t perc) {
  PerceptionMsg m;
  m.what   = perc;
  m.pos    = self.position();
  m.self   = &self;
  m.other  = &other;
  m.victim = victim;
  if(itm!=nullptr)
    m.item   = itm->handle().symbol_index();
  sndPerc.push_back(m);
  }

void WorldObjects::sendImmediatePerc(Npc& self, Npc& other, Npc& victim, Item* itm, int32_t perc) {
  const auto pl = owner.player();
  if(pl==nullptr)
    return;

  PerceptionMsg r;
  r.what   = perc;
  r.pos    = self.position();
  r.self   = &self;
  r.other  = &other;
  r.victim = &victim;
  if(itm!=nullptr)
    r.item   = itm->handle().symbol_index();

  for(auto& ptr:npcNear) {
    passivePerceptionProcess(r, *ptr, *pl);
    }
  }

void WorldObjects::passivePerceptionProcess(PerceptionMsg& msg, Npc& npc, Npc& pl) {
  if(npc.isPlayer() || npc.isDown())
    return;

  if(npc.processPolicy()!=NpcProcessPolicy::AiNormal)
    return;

  if(msg.self==&npc)
    return;

  const float distance = npc.qDistTo(msg.pos);
  const float range    = float(owner.script().percRanges().at(PercType(msg.what), npc.handle().senses_range));

  if(distance > range*range)
    return;

  if(msg.other==nullptr)
    return;

  //NOTE: in vanilla "passive perceptions" are ignoring INpc::senses
  if((msg.what==PERC_ASSESSENTERROOM || msg.what==PERC_ASSESSQUIETSOUND) &&
     ((SensesBit(npc.handle().senses) & SensesBit::SENSE_HEAR)==SensesBit::SENSE_NONE)) {
    //return;
    }

  if(msg.item!=size_t(-1) && msg.other!=nullptr)
    owner.script().setInstanceItem(*msg.other,msg.item);
  npc.perceptionProcess(*msg.other,msg.victim,distance,PercType(msg.what));
  }

void WorldObjects::resetPositionToTA() {
  wakeDormant();
  for(auto& r:routines)
    r.curState = 0;

  for(auto& i:npcInvalid)
    if(i->handlePtr().use_count()>1)
      npcArr.push_back(std::move(i)); else
      npcRemoved.push_back(std::move(i));
  npcInvalid.clear();

  for(auto& i : npcArr) {
    i->attachToPoint(nullptr);
    }

  for(size_t i=0;i<npcArr.size();) {
    auto& n = *npcArr[i];
    if(n.resetPositionToTA()){
      ++i;
      } else {
      npcInvalid.emplace_back(std::move(npcArr[i]));
      npcArr.erase(npcArr.begin()+int(i));

      auto& point = owner.deadPoint();
      auto& npc   = *npcInvalid.back();
      npc.attachToPoint(nullptr);
      npc.setPosition(point.position());
      npc.updateTransform();
      }
    }
  for(auto& i:routines) {
    auto s = i.stateByTime(owner.time());
    i.curState = s;
    }
  for(auto& i:interactiveObj) {
    int32_t state = -1;
    for(auto& r:routines) {
      if(i->schemeName()==r.scheme)
        state = r.curState;
      }
    i->resetPositionToTA(state);
    }
  }

void WorldObjects::setMobState(std::string_view scheme, int32_t st) {
  for(auto& i:rootVobs)
    i->setMobState(scheme,st);
  }

template<class T>
static T& deref(std::unique_ptr<T>& x){ return *x; }

template<class T>
static T& deref(T* x){ return *x; }

template<class T>
static T& deref(T& x){ return x; }

template<class T>
static bool checkFlag(T&,WorldObjects::SearchFlg){ return true; }

static bool checkFlag(Npc& n,WorldObjects::SearchFlg f){
  if(n.handle().no_focus)
    return false;
  if(bool(f&WorldObjects::NoDeath) && n.isDead())
    return false;
  if(bool(f&WorldObjects::NoUnconscious) && n.isUnconscious())
    return false;
  return true;
  }

static bool checkFlag(Interactive& i,WorldObjects::SearchFlg f){
  if(bool(f&WorldObjects::FcOverride) && !i.overrideFocus())
    return false;
  return true;
  }

template<class T>
static bool checkTargetType(T&, TargetType) { return true; }

static bool checkTargetType(Npc& n, TargetType t) {
  return n.isTargetableBySpell(t);
  }

template<class T>
static bool canSee(const Npc&,const T&){ return true; }

static bool canSee(const Npc& pl, const Npc& n){
  return pl.canSeeNpc(n,true);
  }

static bool canSee(const Npc& pl, const Interactive& n){
  return n.canSeeNpc(pl,true);
  }

static bool canSee(const Npc& pl, const Item& n){
  return pl.canSeeItem(n,true);
  }

template<class T>
auto WorldObjects::findObj(T &src,const Npc &pl, const SearchOpt& opt) -> typename std::remove_reference<decltype(src[0])>::type {
  typename std::remove_reference<decltype(src[0])>::type ret=nullptr;
  float rlen = opt.rangeMax*opt.rangeMax;
  if(owner.view()==nullptr)
    return nullptr;

  if(opt.collectAlgo==TARGET_COLLECT_NONE || opt.collectAlgo==TARGET_COLLECT_CASTER)
    return nullptr;

  for(auto& n:src){
    float nlen = rlen;
    if(testObj(n,pl,opt,nlen)){
      rlen = nlen;
      ret = n;
      }
    }
  return ret;
  }

template<class T>
bool WorldObjects::testObj(T &src, const Npc &pl, const WorldObjects::SearchOpt &opt) {
  float rlen = opt.rangeMax*opt.rangeMax;
  return testObj(src,pl,opt,rlen);
  }

template<class T>
bool WorldObjects::testObj(T &src, const Npc &pl, const WorldObjects::SearchOpt &opt,float& rlen){
  const float qmax  = opt.rangeMax*opt.rangeMax;
  const float qmin  = opt.rangeMin*opt.rangeMin;
  const float plAng = pl.rotationRad();
  const float ang   = float(std::cos(double(opt.azi)*M_PI/180.0));

  auto& npc=deref(src);
  if(reinterpret_cast<void*>(&npc)==reinterpret_cast<const void*>(&pl))
    return false;

  if(!checkFlag(npc,opt.flags))
    return false;
  if(!checkTargetType(npc,opt.collectType))
    return false;

  float l = pl.qDistTo(npc);
  if(l>qmax || l<qmin)
    return false;

  auto pos   = npc.position();
  auto dpos  = pos - pl.position();
  auto angle = std::atan2(dpos.z,dpos.x);

  if(std::cos(plAng-angle)<ang && !bool(opt.flags&SearchFlg::NoAngle))
    return false;

  l = std::sqrt(l);
  if(l<rlen && (bool(opt.flags&SearchFlg::NoRay) || canSee(pl,npc))){
    if constexpr (std::is_same_v<std::decay_t<decltype(npc)>, Npc>) {
      // Archolos 2.0 MagicFocusSwitchFix: reject targets not valid for the
      // player's selected spell before C_CANFOCUSNPC (cheap checks first).
      if(!g3::og::isValidSpellTargetForPlayer(pl, npc))
        return false;
      // Archolos 2.0 C_CANFOCUSNPC: filter NPC focus/target candidates.
      if(!g3::og::archolosCanFocusNpc(&owner.script(), npc))
        return false;
      } else {
      if(!g3::og::isValidSpellTargetForPlayer(pl, npc))
        return false;
      }
    rlen=l;
    return true;
    }
  return false;
  }
