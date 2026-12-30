// Npc members. Only the simulation thread can register or detach a ticket.
    PortEngine::NpcSchedule::Ticket rgTicket;
    uint64_t rgDeadline=0;
    bool rgParked=false;
    void rgWake() {
      if(rgTicket.set) rgTicket.wake();
    }
    bool rgPark(PortEngine::NpcSchedule::Dormant& queue,size_t index) {
      using namespace PortEngine::NpcSchedule;
      if(currentInteract || currentLookAtNpc || go2.npc || castLevel!=CS_NoCast ||
         aiQueueOverlay.size()!=0 || isPlayer()) return false;
      const auto blocked=blockedThrough(waitTime,aniWaitTime,outWaitTime);
      rgDeadline=UINT64_MAX;
      rgTicket.work=Work::FarSleep;
      if(blocked>=queue.now && blocked!=UINT64_MAX) {
        rgDeadline=blocked+1;
        rgTicket.work=Work::Barrier;
      } else if(aiState.started && aiState.loopNextTime>queue.now) {
        rgDeadline=aiState.loopNextTime;
        rgTicket.work=Work::Loop;
      }
      rgParked=rgTicket.park(queue,index,rgDeadline,
          static_cast<zenkit::DaedalusInstance*>(hnpc.get()),&visual.pose());
      return rgParked;
    }
