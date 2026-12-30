#pragma once

#include <algorithm>
#include <iterator>
#include <map>
#include <vector>
#include <cstdint>
#include <functional>
#include <type_traits>
#include <unordered_map>

#include <Tempest/Log>

#include "game/compatibility/mem32instances.h"

class Mem32 {
  private:
    struct Region;

  public:
    Mem32();
    ~Mem32();

    enum class Type : uint32_t {
      plain,
      zCParser,
      zCParser_variables,
      zCPar_Symbol,
      zCMover,
      instanceHandle,
      mobHandle
      };

    using                     ptr32_t  = Compatibility::ptr32_t;
    static constexpr uint32_t memAlign = 8;

    template<class T>
    void    setCallbackR(Type t, const T& fn) { setCallbackR(t, std::function{fn}); }

    template<class T>
    void    setCallbackW(Type t, const T& fn) { setCallbackW(t, std::function{fn}); }

    template<class T>
    void    setCallbackR(Type t, std::function<void(T& t, uint32_t)> fn) {
      implSetCallbackR(t, [f = std::move(fn)](void* ptr, uint32_t id) {
        f(*reinterpret_cast<T*>(ptr), id);
        }, sizeof(T));
      }

    template<class T>
    void    setCallbackW(Type t, std::function<void(T& t, uint32_t)> fn) {
      implSetCallbackW(t, [f = std::move(fn)](void* ptr, uint32_t id) {
        f(*reinterpret_cast<T*>(ptr), id);
        }, sizeof(T));
      }

    ptr32_t pin  (void* mem, ptr32_t address, uint32_t size, const char* comment = nullptr);
    ptr32_t pin  (void* mem, uint32_t size, const char* comment = nullptr);
    ptr32_t pin  (ptr32_t address, uint32_t size, Type type);

    ptr32_t alloc(uint32_t size, const char* comment = nullptr);
    ptr32_t alloc(ptr32_t address, uint32_t size, const char* comment = nullptr);
    ptr32_t alloc(uint32_t size, Type type, const char* comment = nullptr);

    void    free (ptr32_t at);

    ptr32_t realloc(ptr32_t address, uint32_t size);

    auto        deref (ptr32_t address) -> std::tuple<void*, uint32_t>;
    const void* deref (ptr32_t address, uint32_t size);
    void*       derefv(ptr32_t address, uint32_t size);

    template<class T>
    T*          deref(ptr32_t address) {
      if constexpr(std::is_const<T>::value) {
        return reinterpret_cast<const T*>(deref(address, sizeof(T)));
        } else {
        return reinterpret_cast<T*>(derefv(address, sizeof(T)));
        }
      }

    /// For the menu of the developer
    size_t   regionCount() const { return region.size(); }
    uint64_t bytesInUse() const;

    /// For the log: the address of the last write that went through a callback
    ptr32_t lastWriteAddress() const { return lastWrite; }

    /// The reads and the writes of the scripts (readInt, writeInt, the bytes, copyBytes) in the regions of a type: the
    /// layer sees which fields of its objects are used (GapLog, Kind::Field). `region` is the start of the region.
    using Observer = std::function<void(ptr32_t region, ptr32_t address, uint32_t size, bool write)>;
    void    setObserver(Type t, Observer fn) { observers[t] = std::move(fn); }

    void    writeInt (ptr32_t address, int32_t v);
    int32_t readInt  (ptr32_t address);
    void    copyBytes(ptr32_t src, ptr32_t dst, uint32_t size);
    uint8_t readByte (ptr32_t address);
    void    writeByte(ptr32_t address, uint8_t v);

  private:
    enum Status:uint8_t {
      S_Unused,
      S_Allocated,
      S_Pin,
      S_Callback,
      };

    struct Region {
      Region();
      Region(ptr32_t b, uint32_t sz):address(b),size(sz){}

      Type        type    = Type::plain;
      ptr32_t     address = 0;
      uint32_t    size    = 0;
      void*       real    = nullptr;
      const char* comment = nullptr;
      Status      status  = S_Unused;
      };

    struct Callback {
      std::function<void(void*,uint32_t)> read;
      std::function<void(void*,uint32_t)> write;
      ptr32_t                             elementSize = 0;
      };

    void     implSetCallbackR(Type t, std::function<void (void*, uint32_t)> fn, size_t elt);
    void     implSetCallbackW(Type t, std::function<void (void*, uint32_t)> fn, size_t elt);

    Region*  implAlloc(uint32_t size);
    Region*  implAllocAt(ptr32_t address, uint32_t size);
    bool     implRealloc(ptr32_t address, uint32_t size);
    Region*  implTranslate(ptr32_t address);
    Region*  translate(ptr32_t address);
    using    RegionMap = std::map<ptr32_t,Region>;
    using    RegionIt  = RegionMap::iterator;
    /// the region that begins at the address or before it (the regions are sorted by the address), end() if none
    RegionIt regionAt(ptr32_t address);
    /// a free region is joined with its free neighbours; the iterator of the joined one
    RegionIt mergeUnused(RegionIt at);
    /// the region is cut in two at `offset`: the second part is a new free region (otherwise a copy of the first), returned
    RegionIt split(RegionIt at, uint32_t offset);
    /// a region that becomes free leaves the caches of translate (free regions are erased when they are joined)
    void     forget(const Region* r) {
      // only the slots of its addresses can hold it
      const uint64_t first = r->address>>HitShift, last = (uint64_t(r->address)+std::max<uint32_t>(r->size,1)-1)>>HitShift;
      if(last-first+1>=HitSlots) {
        std::fill(std::begin(hitCache),std::end(hitCache),nullptr);
        return;
        }
      for(uint64_t i=first; i<=last; ++i) {
        auto& s = hitCache[i%HitSlots];
        if(s==r)
          s = nullptr;
        }
      }
    void     compactage();

    void     memSyncRead(Type       t, const Region& rgn, ptr32_t address, uint32_t size);
    void     memSyncRead(Callback& cb, const Region& rgn, ptr32_t address, uint32_t size);

    void     memSyncWrite(Type       t, const Region& rgn, ptr32_t address, uint32_t size);
    void     memSyncWrite(Callback& cb, const Region& rgn, ptr32_t address, uint32_t size);

    ptr32_t             lastWrite = 0;
    /// the regions cover the address space one after the other, by the address. A map: the blocks of LeGo come and go by
    /// thousands, and the inserts and erases in the middle of a vector moved half of it every time (~45% of the time of dlgall)
    RegionMap           region;
    ptr32_t             allocHint = 0;        // next fit: the search starts at the region of the last block
    /// the regions of the last translates by the address (16 bytes a slot; the nodes of a map do not move): the scripts read
    /// the fields of the same objects and the buckets of the hash tables many times in a row
    static constexpr uint32_t HitSlots = 65536;
    static constexpr uint32_t HitShift = 4;
    std::vector<Region*> hitCache = std::vector<Region*>(HitSlots,nullptr);
    std::unordered_map<Type, Callback> memMap;
    std::unordered_map<Type, Observer> observers;

    void     observe(const Region& rgn, ptr32_t address, uint32_t size, bool write) {
      if(rgn.type==Type::plain || observers.empty())
        return;
      auto it = observers.find(rgn.type);
      if(it!=observers.end())
        it->second(rgn.address, address, size, write);
      }
  };

