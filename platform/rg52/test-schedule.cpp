// c++ -DG3DS_RG52 -std=c++20 test-schedule.cpp -o test-schedule
#include "../../port/opengothic/src/og_npc_schedule.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <random>
#include <vector>

using namespace PortEngine::NpcSchedule;
struct Actor {
    Ticket ticket;
    uint64_t script=0,pose=0,deadline=0;
    bool asleep=false;
};

int main() {
    Dormant queue;
    std::vector<Actor> actors(2275);
    std::mt19937 rng(52);
    auto wake=[](Actor& a) {
        a.ticket.wake();
        a.asleep=false;
    };
    auto drain=[&] {
        queue.drain([&](size_t i){wake(actors.at(i));});
        for(auto& a:actors) assert(!a.asleep && !a.ticket.set);
        for(auto* watch:Ticket::watches) assert(!watch);
    };
    for(unsigned frame=1;frame<=600;++frame) {
        queue.now=frame*33;
        if(frame%97==0) {
            drain();
            std::shuffle(actors.begin(),actors.end(),rng);
        }
        queue.expire(queue.now,[&](size_t i) {
            auto& a=actors.at(i);
            if(a.deadline>queue.now) return a.deadline;
            wake(a);
            return UINT64_MAX;
        });
        for(unsigned n=0;n<40;++n) {
            auto& a=actors[rng()%actors.size()];
            Ticket::changed(n%2 ? &a.script : &a.pose);
            a.asleep=false;
            assert(!a.ticket.set);
        }
        for(unsigned i=0;i<8;++i) wake(actors[(frame*8+i)%actors.size()]);
        auto next=queue.next(0);
        for(size_t i=0;i<actors.size();++i) {
            auto& a=actors[i];
            assert((next!=i)==a.asleep);
            if(a.asleep) {
                assert(a.deadline>queue.now);
                continue;
            }
            if(i>=125) {
                a.ticket.work=frame%2 ? Work::FarSleep : Work::Loop;
                a.deadline=frame%2 ? UINT64_MAX : queue.now+1+rng()%10000;
                a.asleep=a.ticket.park(queue,i,a.deadline,&a.script,&a.pose);
            }
            next=queue.next(i+1);
        }
        assert(next==actors.size());
    }
    drain();
}
