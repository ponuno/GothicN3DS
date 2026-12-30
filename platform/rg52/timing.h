#pragma once
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace rgtime {
enum Part { Npc, NpcWork, Interactive, Objects, Physics, Sound, Simulation, AnimNpc, AnimObjects, Anim, Ui, Count };
inline double totals[Count]{};
inline unsigned ticks=0;
inline unsigned visited=0,parked=0,woken=0;
inline bool enabled() {
    static const bool on=std::getenv("RG52_PROFILE")!=nullptr;
    return on;
}
using Clock=std::chrono::steady_clock;
struct Timer {
    Part part;
    Clock::time_point start{};
    explicit Timer(Part p):part(p) { if(enabled()) start=Clock::now(); }
    ~Timer() {
        if(enabled()) totals[part]+=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    }
};
inline void frame() {
    static unsigned n=0, frameId=0;
    static double prev=0;
    static std::clock_t cpu=std::clock();
    if(!enabled()) return;
    ++frameId;
    ++n;
    const double current=totals[Simulation]+totals[Anim];
    const bool spike=current-prev>250;
    prev=current;
    if(n<30 && !spike) return;
    auto now=std::clock();
    std::fprintf(stderr,"PROFILE end=%u n=%u game=%.2f obj=%.2f npc=%.2f (%u) inter=%.2f phys=%.2f snd=%.2f anim=%.2f npcAnim=%.2f objAnim=%.2f ui=%.2f processCPU=%.2f\n",
        frameId,n,totals[Simulation]/n,totals[Objects]/n,totals[Npc]/n,ticks/n,totals[Interactive]/n,
        totals[Physics]/n,totals[Sound]/n,totals[Anim]/n,totals[AnimNpc]/n,totals[AnimObjects]/n,totals[Ui]/n,
        1000.*(now-cpu)/CLOCKS_PER_SEC/n);
    std::fprintf(stderr,"SCHEDULE end=%u visited=%u parked=%u woke=%u ticked=%u select=%.3f work=%.3f\n",
                 frameId,visited/n,parked/n,woken/n,ticks/n,(totals[Npc]-totals[NpcWork])/n,totals[NpcWork]/n);
    visited=parked=woken=0;
    for(auto& d:totals) d=0;
    n=ticks=0;
    prev=0;
    cpu=now;
}
}
