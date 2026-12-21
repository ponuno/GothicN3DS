#pragma once

#include <cstdint>
#include <cstddef>
#include <bit>

namespace PortEngine::NpcSchedule {
  // Wait and animation block through their deadline, speech only up to it.
  // Store the last blocked tick so even UINT64_MAX needs no +1.
  constexpr uint64_t blockedThrough(uint64_t wait, uint64_t anim, uint64_t speech) {
    const uint64_t last = wait > anim ? wait : anim;
    return speech > last ? speech - 1 : last;
    }

  enum class Job : uint8_t { Active, Waiting, Sleeping };

  enum class Band : uint8_t { Cold, Near, Far };
  enum class Work : uint8_t { Full, Barrier, Loop, Idle, FarSleep };

#ifdef __3DS__
  struct TickCosts final {
    uint64_t cycles[11] = {};
    uint64_t peak       = 0;
    int      peakNpc    = 0;
    int      peakStage  = 0;
    int      current    = 0;
    bool     enabled    = false;
    };
  inline TickCosts costs;
  inline uint32_t parkStats[10] = {};
  inline uint32_t fullWhy[24] = {};
  inline uint32_t skipWhy[16] = {};
  inline uint32_t fullDist[4] = {};
  inline uint8_t  fullWhyOn = 0;
  inline void markFull(uint8_t why) {
    if(fullWhyOn && why<24)
      ++fullWhy[why];
    }
#endif

  // Only fully stationary loop waits enter this set. A word's earliest
  // deadline is a lower bound: early wakeups need not rescan the word.
  struct Dormant final {
    static constexpr size_t capacity = 4096;
    uint32_t bits[capacity/32] = {};
    uint64_t deadline[capacity/32] = {};
    uint64_t previous = 0, now = 0;
    size_t   cursor = 0;

    size_t next(size_t i) const {
      if(i>=capacity)
        return i;
      size_t word = i / 32;
      if((bits[word] & (1u << (i % 32))) == 0)
        return i;
      auto ready = ~bits[word] & (~uint32_t(0) << (i % 32));
      while(ready==0) {
        if(++word==capacity/32)
          return capacity;
        ready = ~bits[word];
        }
      return word * 32 + std::countr_zero(ready);
      }

    void add(size_t i, uint64_t time) {
      auto& mask = bits[i / 32];
      auto& due  = deadline[i / 32];
      if(mask == 0 || time < due)
        due = time;
      mask |= 1u<<(i%32);
      }

    template<class Visit>
    void drain(Visit visit) {
      for(size_t w=0; w<capacity/32; ++w) {
        auto mask = bits[w];
        bits[w]     = 0;
        deadline[w] = 0;
        for(; mask; mask&=mask-1)
          visit(w*32+std::countr_zero(mask));
        }
      }
    template<class Visit>
    void expire(uint64_t time, Visit visit) {
      for(size_t w=0; w<capacity/32; ++w) {
        if(bits[w]==0 || deadline[w]>time)
          continue;
        deadline[w] = UINT64_MAX;
        for(auto mask=bits[w]; mask; mask&=mask-1) {
          const auto i   = w * 32 + std::countr_zero(mask);
          const auto due = visit(i);
          if(due<deadline[w])
            deadline[w] = due;
          }
        }
      }
    };

  // The ticket belongs to the NPC, not its sorted index. Timers remain the
  // original live timers so a script can advance them during another turn.
  struct Ticket final {
    Work work = Work::Full;

    uint64_t eventTime = 0;
    Dormant* set = nullptr;
    uint16_t slot = 0, scriptKey = 0, poseKey = 0, otherKey = 0;
    bool     watched = false;

    // Keep VM layout unchanged. Probe a bounded cluster and compare full
    // addresses, including across holes left by earlier wakeups.
    static inline Ticket*     watches[4096] = {};
    static inline const void* addresses[4096] = {};
    static inline uint8_t     watchFilter[2048] = {};
    static uint32_t hashPtr(const void* ptr) {
      return uint32_t(reinterpret_cast<uintptr_t>(ptr) >> 3) * 2654435761u;
      }
    static uint16_t key(const void* ptr) {
      return uint16_t(hashPtr(ptr) >> 20);
      }
    static uint32_t filterBit(const void* ptr) {
      return (hashPtr(ptr) >> 18) & 16383u;
      }
    static void filterAdd(const void* ptr) {
      const uint32_t b = filterBit(ptr);
      watchFilter[b >> 3] |= uint8_t(1u << (b & 7));
      }
    static uint16_t find(const void* ptr) {
      const auto base = key(ptr);
      uint16_t   free = 4096;
      for(unsigned j=0; j<8; ++j) {
        const auto k = uint16_t((base + j) & 4095u);
        if(addresses[k] == ptr)
          return k;
        if(!watches[k] && free == 4096)
          free = k;
        }
      return free;
      }
    static void changed(const void* ptr) {
      const uint32_t fb = filterBit(ptr);
      if(((watchFilter[fb >> 3] >> (fb & 7)) & 1u) == 0)
        return;
      const auto base = key(ptr);
      for(unsigned j=0; j<8; ++j) {
        const auto k = uint16_t((base + j) & 4095u);
        if(addresses[k]==ptr && watches[k]) {
          watches[k]->wake();
          return;
          }
        }
      }
    bool watch(const void* script, const void* pose, const void* other = nullptr) {
      if(set || watched)
        return false;
      scriptKey = find(script);
      if(scriptKey == 4096 || watches[scriptKey])
        return false;
      watches[scriptKey]   = this;
      addresses[scriptKey] = script;
      filterAdd(script);
      poseKey = find(pose);
      if(poseKey == 4096 || watches[poseKey]) {
        watches[scriptKey]   = nullptr;
        addresses[scriptKey] = nullptr;
        scriptKey = poseKey = otherKey = 0;
        return false;
        }
      watches[poseKey]   = this;
      addresses[poseKey] = pose;
      filterAdd(pose);
      if(other != nullptr) {
        otherKey = find(other);
        if(otherKey == 4096 || watches[otherKey]) {
          watches[scriptKey]   = nullptr;
          addresses[scriptKey] = nullptr;
          watches[poseKey]     = nullptr;
          addresses[poseKey]   = nullptr;
          scriptKey = poseKey = otherKey = 0;
          return false;
          }
        watches[otherKey]   = this;
        addresses[otherKey] = other;
        filterAdd(other);
        }
      else {
        otherKey = 4096;
        }
      watched = true;
      return true;
      }
    bool park(Dormant& queue, size_t i, uint64_t time, const void* script, const void* pose, const void* other = nullptr) {
      if(i >= Dormant::capacity || set || (work != Work::Loop && work != Work::Barrier) || time <= queue.now)
        return false;
      scriptKey = find(script);
      if(scriptKey == 4096 || watches[scriptKey])
        return false;
      watches[scriptKey]   = this;
      addresses[scriptKey] = script;
      filterAdd(script);
      poseKey              = find(pose);
      if(poseKey==4096 || watches[poseKey]) {
        watches[scriptKey]   = nullptr;
        addresses[scriptKey] = nullptr;
        return false;
        }
      watches[poseKey]   = this;
      addresses[poseKey] = pose;
      filterAdd(pose);
      if(other != nullptr) {
        otherKey = find(other);
        if(otherKey == 4096 || watches[otherKey]) {
          watches[scriptKey]   = nullptr;
          addresses[scriptKey] = nullptr;
          watches[poseKey]     = nullptr;
          addresses[poseKey]   = nullptr;
          return false;
          }
        watches[otherKey]   = this;
        addresses[otherKey] = other;
        filterAdd(other);
        }
      else {
        otherKey = 4096;
        }
      slot               = uint16_t(i);
      set                = &queue;
      queue.add(i, time);
      return true;
      }
    uint64_t lastEvent() const {
      return set ? (slot < set->cursor ? set->now : set->previous) : eventTime;
      }
    void wake() {
      if(set) {
        eventTime = lastEvent();
        set->bits[slot/32] &= ~(1u<<(slot%32));
        watches[scriptKey] = watches[poseKey] = nullptr;
        addresses[scriptKey] = addresses[poseKey] = nullptr;
        if(otherKey < 4096) {
          watches[otherKey]   = nullptr;
          addresses[otherKey] = nullptr;
          }
        set = nullptr;
        }
      else if(watched) {
        watches[scriptKey] = watches[poseKey] = nullptr;
        addresses[scriptKey] = addresses[poseKey] = nullptr;
        if(otherKey < 4096) {
          watches[otherKey]   = nullptr;
          addresses[otherKey] = nullptr;
          }
        watched = false;
        }
      work = Work::Full;
      }
    bool due(uint64_t now, uint64_t blocked, uint64_t loop) const {
      switch(work) {
        case Work::Barrier: return now>blocked;
        case Work::Loop:    return now>=loop;
        case Work::Idle:    return false;
        case Work::Full:    return true;
        case Work::FarSleep:return false;
        }
      return true;
      }
    };

  // One pass only. New/overflow slots and slots shifted by removal always
  // fall back to live validation or the full tick; no NPC pointers are kept.
  struct ActiveSet final {
    static constexpr size_t capacity = 4096;
    uint32_t sleeping[capacity/32] = {};
    void defer(size_t index) {
      if(index<capacity)
        sleeping[index/32] |= 1u<<(index%32);
      }
    bool active(size_t index) const {
      return index>=capacity || (sleeping[index/32] & (1u<<(index%32)))==0;
      }
    };

  constexpr bool needsRegen(int32_t value, int32_t maximum, int32_t change) {
    return change>0 ? value<maximum : change<0 && value>0;
    }

  constexpr Band advance(Band previous, float distance2) {
    if(previous==Band::Cold || !(distance2>3000.f*3000.f))
      return Band::Near;
    if(distance2>=6000.f*6000.f)
      return Band::Far;
    return previous;
    }

  // Pointer collisions only keep extra NPCs awake. Never dereference a link
  // or retain a pointer beyond the current pass through the world.
  struct Links final {
    uint32_t bits[64] = {};
    static unsigned key(const void* ptr) {
      return unsigned((reinterpret_cast<uintptr_t>(ptr)>>3)&2047u);
      }
    void add(const void* ptr) {
      if(ptr!=nullptr) {
        const unsigned k = key(ptr);
        bits[k/32] |= 1u<<(k%32);
        }
      }
    bool contains(const void* ptr) const {
      const unsigned k = key(ptr);
      return (bits[k/32] & (1u<<(k%32)))!=0;
      }
    };

  struct Bubble final {
    uint32_t observed = 0;
    uint32_t verified = 0;
    bool     failed   = false;

    bool enabled(Work w) const {
      return !failed && observed>=240 && (verified & (1u<<unsigned(w)))!=0;
      }
    void verify(Work predicted, Work actual) {
      if(predicted!=actual)
        failed = true;
      else if(predicted!=Work::Full)
        verified |= 1u<<unsigned(predicted);
      }
    void finishTick() {
      if(observed<240)
        ++observed;
      }
    };

  // The actual AI loop timer is the wake-up record: combat and scripts can
  // bring it forward at any point, including during another NPC's turn.
  template<class HasRoutine>
  inline Job routine(uint64_t now, bool queued, bool valid, bool started,
                     uint64_t next, HasRoutine hasRoutine) {
    if(queued)
      return Job::Active;
    if(valid)
      return started && now < next ? Job::Waiting : Job::Active;
    return hasRoutine() ? Job::Active : Job::Sleeping;
    }
}
