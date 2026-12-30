// Included in WorldObjects::tick. Tickets point into the world-local bitset;
// every operation that can change existing indices drains it first.
  using namespace PortEngine::NpcSchedule;
  const auto pl=owner.player();
  auto camera=Gothic::inst().camera();
  const bool freeCam=camera && camera->isFree();
  static const bool enabled=std::getenv("RG52_NO_SLEEP")==nullptr;
  const bool slice=pl && npcArr.size()>1500;
  const bool park=enabled && slice && !freeCam;
  const auto nowNpc=owner.tickCount();
  rgSimulationThread=true;
  auto checkCenter=[&] {
    if(!park || (pl->position()-rgCenter).quadLength()>=1000.f*1000.f) {
      rgWakeAll();
      if(pl) rgCenter=pl->position();
    }
  };
  {
  rgtime::Timer timer(rgtime::Npc);
  rgDormant.previous=rgDormant.now;
  rgDormant.now=nowNpc;
  rgDormant.cursor=0;
  if(nowNpc<rgDormant.previous) rgWakeAll();
  checkCenter();
  rgDormant.expire(nowNpc,[&](size_t i) {
    auto& n=*npcArr[i];
    if(n.rgDeadline>nowNpc) return n.rgDeadline;
    n.rgWake();
    return UINT64_MAX;
  });
  // Dormant IDs cannot change silently through the VM: writes wake the
  // ticket. Check both neighbours of a newly inserted or woken actor.
  for(size_t i=rgDormant.next(0);i<npcArr.size();i=rgDormant.next(i+1)) {
    auto& n=*npcArr[i];
    if((i && npcArr[i-1]->handle().id>n.handle().id) ||
       (i+1<npcArr.size() && n.handle().id>npcArr[i+1]->handle().id)) {
      rgWakeAll();
      std::sort(npcArr.begin(),npcArr.end(),[](auto& a,auto& b){
        return a->handle().id<b->handle().id;
      });
      break;
    }
  }
  // Keep the original eight-slot rotation, including actors without a
  // script deadline. An explicit wake must run even outside that window.
  if(slice) {
    for(size_t k=0;k<8;++k) npcArr[(rgFarCursor+k)%npcArr.size()]->rgWake();
    if(pl->target()) pl->target()->rgWake();
  }
  const bool profile=rgtime::enabled();
  for(size_t i=rgDormant.next(0);i<npcArr.size();i=rgDormant.next(i+1)) {
    rgDormant.cursor=i+1;
    auto& npc=*npcArr[i];
    if(profile) ++rgtime::visited;
    if(freeCam && &npc==pl) continue;
    const bool woke=npc.rgParked;
    npc.rgParked=false;
    if(profile && woke) ++rgtime::woken;
    if(slice && !woke && &npc!=pl &&
       (npc.position()-pl->position()).quadLength()>8000.f*8000.f &&
       (i+npcArr.size()-rgFarCursor%npcArr.size())%npcArr.size()>=8 &&
       !npc.isTalk() && !npc.isAttack() && !npc.target() && pl->target()!=&npc &&
       npc.handle().aivar[15]==0 && !Gothic::inst().isNpcInDialog(npc)) {
      if(park && npc.processPolicy()==NpcProcessPolicy::AiFar2 &&
         (npc.position()-rgCenter).quadLength()>rgParkRadius*rgParkRadius &&
         npc.rgPark(rgDormant,i) && profile) ++rgtime::parked;
      continue;
    }
    {
      rgtime::Timer work(rgtime::NpcWork);
      npc.tick(&npc==pl ? dtPlayer : dt);
    }
    if(profile) ++rgtime::ticks;
    if(park) checkCenter();
  }
  if(slice && !npcArr.empty()) rgFarCursor=(rgFarCursor+8)%npcArr.size();
  }
