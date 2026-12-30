#include "mem32.h"
#include "logbudget.h"
#include "gaplog.h"

#include <Tempest/Log>
#include <cassert>
#include <cstring>
#include <algorithm>
#include <cstddef>

using namespace Tempest;

Mem32::Mem32() {
  /*
   *  [0x00001000 .. 0x80000000] - (2GB) user space
   *  [0x80000000 .. 0xc0000000] - (1GB) extra space(reserved for opengothic use; pinned memory)
   *  [0xc0000000 .. 0xffffffff] - (1GB) kernel space
   */
  region.emplace(0x1000,Region(0x1000,0x80000000));
  }

Mem32::~Mem32() {
  for(auto& [a,rgn]:region) {
    if((rgn.status==S_Allocated || rgn.status==S_Callback) && rgn.real!=nullptr) {
      std::free(rgn.real);
      rgn.real = nullptr;
      }
    }
  }

void Mem32::implSetCallbackR(Type t, std::function<void(void*, uint32_t)> fn, size_t elt) {
  auto& m       = memMap[t];
  m.read        = std::move(fn);
  m.elementSize = uint32_t(elt);
  }

void Mem32::implSetCallbackW(Type t, std::function<void(void*, uint32_t)> fn, size_t elt) {
  auto& m       = memMap[t];
  m.write       = std::move(fn);
  m.elementSize = uint32_t(elt);
  }

Mem32::ptr32_t Mem32::pin(void* mem, ptr32_t address, uint32_t size, const char* comment) {
  if(auto rgn = implAllocAt(address,size)) {
    rgn->size    = size;
    rgn->real    = mem;
    rgn->status  = S_Pin;
    rgn->comment = comment;
    return address;
    }
  throw std::bad_alloc();
  }

Mem32::ptr32_t Mem32::pin(void* mem, uint32_t size, const char* comment) {
  if(auto rgn = implAlloc(size)) {
    rgn->size    = size;
    rgn->real    = mem;
    rgn->status  = S_Pin;
    rgn->comment = comment;
    return rgn->address;
    }
  throw std::bad_alloc();
  }

Mem32::ptr32_t Mem32::pin(ptr32_t address, uint32_t size, Type type) {
  if(auto rgn = implAllocAt(address,size)) {
    rgn->type   = type;
    rgn->size   = size;
    rgn->real   = nullptr; // allocated on demand
    rgn->status = S_Callback;
    return address;
    }
  throw std::bad_alloc();
  }

Mem32::ptr32_t Mem32::alloc(ptr32_t address, uint32_t size, const char* comment) {
  if(auto rgn = implAllocAt(address,size)) {
    rgn->real = std::calloc(rgn->size,1);
    if(rgn->real==nullptr) {
      compactage();
      return 0;
      }
    rgn->size    = size;
    rgn->status  = S_Allocated;
    rgn->comment = comment;
    return address;
    }
  throw std::bad_alloc();
  }

Mem32::ptr32_t Mem32::alloc(uint32_t size, const char* comment) {
  if(auto rgn = implAlloc(size)) {
    rgn->real = std::calloc(rgn->size,1);
    if(rgn->real==nullptr) {
      compactage();
      return 0;
      }
    rgn->status  = S_Allocated;
    rgn->type    = Type::plain;
    rgn->comment = comment;
    return rgn->address;
    }
  return 0;
  }

Mem32::ptr32_t Mem32::alloc(uint32_t size, Type type, const char* comment) {
  if(auto rgn = implAlloc(size)) {
    rgn->type    = type;
    rgn->status  = S_Callback;
    rgn->comment = comment;
    return rgn->address;
    }
  return 0;
  }

void Mem32::free(ptr32_t address) {
  if(address==0)
    return;
  const auto it = regionAt(address);
  if(it!=region.end() && it->second.address==address) {
    auto& rgn = it->second;
    if(rgn.status==S_Pin || rgn.status==S_Unused) {
      if(Compatibility::logBudget("mem32:free-pinned"))
        Log::e("mem_free: address is not an owned allocation: ",address);
      return;
      }
    forget(&rgn);
    std::free(rgn.real);
    rgn.real    = nullptr;
    rgn.status  = S_Unused;
    rgn.type    = Type::plain;
    rgn.comment = nullptr;
    mergeUnused(it);
    return;
    }
  Log::e("mem_free: heap block wan't allocated by script: ", reinterpret_cast<void*>(uint64_t(address)));
  }

const void* Mem32::deref(ptr32_t address, uint32_t size) {
  auto r = translate(address);
  if(r==nullptr) {
    Compatibility::GapLog::inst().note(Compatibility::GapLog::Kind::Unmapped, address, {}, {}, "deref");
    if(Compatibility::logBudget("mem32:deref")) Log::e("deref: address translation failure: ", reinterpret_cast<void*>(uint64_t(address)));
    return nullptr;
    }
  if(uint64_t(r->address)+r->size < uint64_t(address)+size) {
    if(Compatibility::logBudget("mem32:deref")) Log::e("deref: memmory block is too small: ", reinterpret_cast<void*>(uint64_t(address)), " ", size);
    return nullptr;
    }
  const auto rgn = *r;
  memSyncRead(rgn.type, rgn, address, size);
  address -= rgn.address;
  return reinterpret_cast<uint8_t*>(rgn.real)+address;
  }

void* Mem32::derefv(ptr32_t address, uint32_t size) {
  auto rgn = translate(address);
  if(rgn==nullptr) {
    Compatibility::GapLog::inst().note(Compatibility::GapLog::Kind::Unmapped, address, {}, {}, "deref");
    if(Compatibility::logBudget("mem32:deref")) Log::e("deref: address translation failure: ", reinterpret_cast<void*>(uint64_t(address)));
    return nullptr;
    }
  if(uint64_t(rgn->address)+rgn->size < uint64_t(address)+size) {
    if(Compatibility::logBudget("mem32:deref")) Log::e("deref: memmory block is too small: ", reinterpret_cast<void*>(uint64_t(address)), " ", size);
    return nullptr;
    }
  if(rgn->status==S_Callback) {
    if(Compatibility::logBudget("mem32:deref")) Log::e("deref: unable to deref callback-memory: ", reinterpret_cast<void*>(uint64_t(address)));
    return nullptr;
    }
  // memSyncRead(rgn->type, rgn, address, size);
  address -= rgn->address;
  return reinterpret_cast<uint8_t*>(rgn->real)+address;
  }

auto Mem32::deref(ptr32_t address) -> std::tuple<void*, uint32_t> {
  auto r = translate(address);
  if(r==nullptr) {
    Compatibility::GapLog::inst().note(Compatibility::GapLog::Kind::Unmapped, address, {}, {}, "deref");
    if(Compatibility::logBudget("mem32:deref")) Log::e("deref: address translation failure: ", reinterpret_cast<void*>(uint64_t(address)));
    return {nullptr,0};
    }

  const auto     rgn   = *r;
  const ptr32_t  dAddr = address - rgn.address;
  const uint32_t size  = rgn.size - dAddr;
  memSyncRead(rgn.type, rgn, address, size);
  return {reinterpret_cast<uint8_t*>(rgn.real)+dAddr, size};
  }

uint64_t Mem32::bytesInUse() const {
  uint64_t ret = 0;
  for(auto& [a,r]:region)
    if(r.status!=S_Unused)
      ret += r.size;
  return ret;
  }

void Mem32::compactage() {
  for(auto it=region.begin(); it!=region.end(); ) {
    auto nx = std::next(it);
    if(nx==region.end())
      break;
    auto& a = it->second;
    auto& b = nx->second;
    if(a.status==S_Unused && a.status==b.status && uint64_t(a.address)+a.size==b.address) {
      a.size += b.size;
      region.erase(nx);
      } else {
      it = nx;
      }
    }
  }

void Mem32::writeInt(ptr32_t address, int32_t v) {
  auto r = translate(address);
  if(r==nullptr) {
    Compatibility::GapLog::inst().note(Compatibility::GapLog::Kind::Unmapped, address, {}, {}, "write");
    Log::e("mem_writeint: address translation failure: ", reinterpret_cast<void*>(uint64_t(address)));
    return;
    }
  // a copy: the callbacks of the memory allocate, and the table of the regions moves
  const Region rgn = *r;

  if(uint64_t(address-rgn.address)+4 > rgn.size) {
    // the four bytes go over the end of the block: the rest belongs to the next one (or to nobody)
    uint8_t bytes[4] = {};
    std::memcpy(bytes,&v,4);
    for(uint32_t i=0; i<4; ++i)
      writeByte(address+i,bytes[i]);
    lastWrite = address;
    return;
    }

  memSyncRead(rgn.type, rgn, address, 4); // memory hazzards othwerwise!
  const ptr32_t dAddr = address-rgn.address;
  auto ptr = reinterpret_cast<uint8_t*>(rgn.real)+dAddr;
  std::memcpy(ptr,&v,4);
  lastWrite = address;
  memSyncWrite(rgn.type, rgn, address, 4);
  observe(rgn, address, 4, true);
  }

int32_t Mem32::readInt(ptr32_t address) {
  const auto r = translate(address);
  if(r==nullptr) {
    Compatibility::GapLog::inst().note(Compatibility::GapLog::Kind::Unmapped, address, {}, {}, "read");
    if(Compatibility::logBudget("mem32:mem_readint")) Log::e("mem_readint:  address translation failure: ", reinterpret_cast<void*>(uint64_t(address)));
    return 0;
    }

  const auto    rgn   = *r;
  const ptr32_t dAddr = address-rgn.address;
  if(uint64_t(dAddr)+4 > rgn.size) {
    // the four bytes go over the end of the block: the rest belongs to the next one (or to nobody)
    uint8_t bytes[4] = {};
    for(uint32_t i=0; i<4; ++i)
      bytes[i] = readByte(address+i);
    int32_t ret = 0;
    std::memcpy(&ret,bytes,4);
    return ret;
    }
  memSyncRead(rgn.type, rgn, address, 4);
  observe(rgn, address, 4, false);

  auto ptr = reinterpret_cast<uint8_t*>(rgn.real)+dAddr;
  int32_t ret = 0;
  std::memcpy(&ret,ptr,4);
  return ret;
  }

/// One byte of the memory, 0 where nothing lives
uint8_t Mem32::readByte(ptr32_t address) {
  const auto r = translate(address);
  if(r==nullptr)
    return 0;
  const auto    rgn   = *r;
  const ptr32_t dAddr = address-rgn.address;
  memSyncRead(rgn.type, rgn, address, 1);
  observe(rgn, address, 1, false);
  return reinterpret_cast<uint8_t*>(rgn.real)[dAddr];
  }

void Mem32::writeByte(ptr32_t address, uint8_t v) {
  auto r = translate(address);
  if(r==nullptr) {
    if(Compatibility::logBudget("mem32:writebyte")) {
      // the block around the address: what the write went past
      std::string around = "none";
      if(auto it = regionAt(address); it!=region.end()) {
        auto& r = it->second;
        around = "region "+std::to_string(r.address)+"+"+std::to_string(r.size)+" status "+std::to_string(int(r.status))+
                 (r.comment!=nullptr ? std::string(" \"")+r.comment+"\"" : std::string());
        if(it!=region.begin()) {
          auto& p = std::prev(it)->second;
          around += ", before it "+std::to_string(p.address)+"+"+std::to_string(p.size)+" status "+std::to_string(int(p.status))+
                    (p.comment!=nullptr ? std::string(" \"")+p.comment+"\"" : std::string());
          }
        }
      Log::e("mem_writeint: the end of the block is not mapped: ", reinterpret_cast<void*>(uint64_t(address)), " (", around, ")");
      }
    return;
    }
  const Region rgn = *r;   // a copy, see writeInt
  lastWrite = address;
  memSyncRead(rgn.type, rgn, address, 1);
  reinterpret_cast<uint8_t*>(rgn.real)[address-rgn.address] = v;
  memSyncWrite(rgn.type, rgn, address, 1);
  observe(rgn, address, 1, true);
  }

void Mem32::copyBytes(ptr32_t psrc, ptr32_t pdst, uint32_t size) {
  auto s = translate(psrc);
  auto d = translate(pdst);
  if(s==nullptr || s->status==S_Unused) {
    if(Compatibility::logBudget("mem32:mem_copybytes")) Log::e("mem_copybytes: address translation failure: ", reinterpret_cast<void*>(uint64_t(psrc)));
    return;
    }
  if(d==nullptr || d->status==S_Unused) {
    if(Compatibility::logBudget("mem32:mem_copybytes")) Log::e("mem_copybytes: address translation failure: ", reinterpret_cast<void*>(uint64_t(pdst)));
    return;
    }
  const auto    src   = *s;
  const auto    dst   = *d;

  lastWrite = pdst;
  size_t sOff = psrc - src.address;
  size_t dOff = pdst - dst.address;
  size_t sz   = size;
  if(src.size<sOff+size) {
    if(Compatibility::logBudget("mem32:mem_copybytes")) Log::e("mem_copybytes: copy-size exceed source block size: ", size);
    sz = std::min(src.size-sOff,sz);
    }
  if(dst.size<dOff+size) {
    if(Compatibility::logBudget("mem32:mem_copybytes")) Log::e("mem_copybytes: copy-size exceed destination block size: ", size);
    sz = std::min(dst.size-dOff,sz);
    }
  memSyncRead(src.type, src, ptr32_t(src.address+sOff), uint32_t(sz));
  memSyncRead(dst.type, dst, ptr32_t(dst.address+dOff), uint32_t(sz));
  std::memmove(reinterpret_cast<uint8_t*>(dst.real)+dOff,
              reinterpret_cast<uint8_t*>(src.real)+sOff,
              sz);
  memSyncWrite(dst.type, dst, ptr32_t(dst.address+dOff), uint32_t(sz));
  observe(src, ptr32_t(src.address+sOff), uint32_t(sz), false);
  observe(dst, ptr32_t(dst.address+dOff), uint32_t(sz), true);
  }

Mem32::Region* Mem32::implAlloc(uint32_t size) {
  if(size==0 || uint64_t(size)+memAlign-1>UINT32_MAX)
    return nullptr;
  size = ((size+memAlign-1)/memAlign)*memAlign;

  // next fit: the search starts where the last block was taken. From the first region every time it went over all the blocks
  // that the scripts hold (LeGo: thousands of handles, prints and animations), once for every MEM_Alloc
  auto start = regionAt(allocHint);
  if(start==region.end())
    start = region.begin();
  auto it = start;
  for(size_t k=0, n=region.size(); k<n; ++k) {
    auto& rgn = it->second;
    const uint32_t off = rgn.address % memAlign;
    if(rgn.status==S_Unused && rgn.size>=size+off) {
      if(size!=rgn.size)
        split(it,size);
      rgn.size  = size;
      allocHint = rgn.address;
      return &rgn;
      }
    if(++it==region.end())
      it = region.begin();
    }

  return nullptr;
  }

Mem32::RegionIt Mem32::split(RegionIt at, uint32_t offset) {
  Region p2 = at->second;
  p2.address += offset;
  p2.size    -= offset;
  p2.real     = nullptr;
  p2.status   = S_Unused;
  p2.type     = Type::plain;
  p2.comment  = nullptr;
  at->second.size = offset;
  return region.emplace_hint(std::next(at),p2.address,p2);
  }

Mem32::ptr32_t Mem32::realloc(ptr32_t address, uint32_t size) {
  if(size==0) {
    free(address);
    return 0;
    }
  if(uint64_t(size)+memAlign-1>UINT32_MAX)
    return 0;
  if(address!=0) {
    const auto* original = implTranslate(address);
    if(original==nullptr || original->address!=address || original->status==S_Pin) {
      if(Compatibility::logBudget("mem32:realloc-pinned"))
        Log::e("realloc: address is not an owned allocation: ",address);
      return 0;
      }
    }
  size = ((size+memAlign-1)/memAlign)*memAlign;
  if(implRealloc(address,size))
    return address;

  auto next = implAlloc(size);
  if(next==nullptr)
    return 0;

  auto src = translate(address);
  if(src==nullptr) {
    if(address!=0) {
      if(Compatibility::logBudget("mem32:realloc")) Log::e("realloc: address translation failure: ", reinterpret_cast<void*>(uint64_t(address)));
      compactage();
      return 0;
      }
    }

  auto ret = next->address;
  if(src!=nullptr) {
    auto* resized = std::realloc(src->real,next->size);
    if(resized==nullptr)
      return 0;
    next->type    = src->type;
    next->status  = src->status;
    next->real    = resized;
    next->comment = src->comment;
    if(size>src->size)
      std::memset(reinterpret_cast<uint8_t*>(next->real)+src->size, 0, size-src->size);

    forget(src);
    src->real     = nullptr;
    src->status   = S_Unused;
    src->type     = Type::plain;
    src->comment  = nullptr;
    mergeUnused(regionAt(src->address));   // only the neighbours of the old block can be joined
    } else {
    next->real    = std::calloc(next->size, 1);
    if(next->real==nullptr)
      return 0;
    next->status = S_Allocated;
    }

  return ret;
  }

Mem32::Region* Mem32::implAllocAt(ptr32_t address, uint32_t size) {
  if(size==0 || uint64_t(address)+size>uint64_t(UINT32_MAX)+1)
    return nullptr;
  auto it = region.begin();
  if(address!=0) {
    // the only region that can hold it is the one that begins at the address or before it
    it = regionAt(address);
    if(it==region.end())
      return nullptr;
    }
  for(; it!=region.end(); ++it) {
    auto& rgn = it->second;

    if(address!=0) {
      if(!(rgn.address<=address && uint64_t(address)+size<=uint64_t(rgn.address)+rgn.size))
        return nullptr;
      } else {
      if(rgn.size<size)
        continue;
      }

    if(rgn.status!=S_Unused) {
      Log::e("DMA: failed to pin a ",size," bytes of memory: block is in use");
      return 0;
      }

    if(address==0)
      address = rgn.address;

    auto at = it;
    if(rgn.address<address)
      at = split(it,address-rgn.address);
    if(size!=at->second.size)
      split(at,size);
    at->second.size = size;
    return &at->second;
    }
  return nullptr;
  }

bool Mem32::implRealloc(ptr32_t address, uint32_t nsize) {
  if(address==0)
    return false;
  // NOTE: in place only
  // NOTE: in place only
  const auto it = regionAt(address);
  if(it==region.end() || it->second.address!=address)
    return false;
  auto& rgn = it->second;

  if(nsize==rgn.size)
    return true;

  if(nsize<rgn.size) {
    auto next = std::realloc(rgn.real, nsize);
    if(next==nullptr)
      return false;
    forget(&rgn);   // the slots of its old end would keep it after it is gone
    rgn.real = next;
    mergeUnused(split(it,nsize));
    return true;
    }

  auto nx = std::next(it);
  if(nx==region.end())
    return false; // can't expand

  auto& rgn1 = nx->second;
  if(rgn1.status==S_Unused && rgn.size + rgn1.size>=nsize) {
    auto next = std::realloc(rgn.real, nsize);
    if(next==nullptr)
      return false;
    std::memset(reinterpret_cast<uint8_t*>(next)+rgn.size, 0, nsize-rgn.size);
    const uint32_t grow = nsize-rgn.size;
    rgn.real = next;
    rgn.size = nsize;
    // the free region after it begins later now: the key of the map changes with it
    auto node = region.extract(nx);
    node.mapped().address += grow;
    node.mapped().size    -= grow;
    if(node.mapped().size>0) {
      node.key() = node.mapped().address;
      region.insert(std::move(node));
      }
    return true;
    }

  return false;
  }

Mem32::RegionIt Mem32::regionAt(ptr32_t address) {
  // the regions cover the address space in the order of the addresses, one after the other: the last one that begins at the
  // address or before it is the one that can contain it
  auto it = region.upper_bound(address);
  if(it==region.begin())
    return region.end();
  return std::prev(it);
  }

Mem32::RegionIt Mem32::mergeUnused(RegionIt at) {
  // what compactage() does, for the neighbours of one region only
  if(at==region.end() || at->second.status!=S_Unused)
    return at;
  auto nx = std::next(at);
  if(nx!=region.end()) {
    auto& a = at->second;
    auto& b = nx->second;
    if(b.status==S_Unused && uint64_t(a.address)+a.size==b.address) {
      a.size += b.size;
      region.erase(nx);
      }
    }
  if(at!=region.begin()) {
    auto pv = std::prev(at);
    auto& a = pv->second;
    auto& b = at->second;
    if(a.status==S_Unused && uint64_t(a.address)+a.size==b.address) {
      a.size += b.size;
      region.erase(at);
      at = pv;
      }
    }
  return at;
  }

Mem32::Region* Mem32::implTranslate(ptr32_t address) {
  // the scripts read and write one block many times in a row (the fields of one object): the last region first
  auto& slot = hitCache[(address>>HitShift)%HitSlots];
  if(slot!=nullptr && slot->address<=address && uint64_t(address)<uint64_t(slot->address)+slot->size)
    return slot;
  const auto it = regionAt(address);
  if(it==region.end())
    return nullptr;
  auto& rgn = it->second;
  if(uint64_t(address)<uint64_t(rgn.address)+rgn.size && rgn.status!=S_Unused) {
    slot = &rgn;
    return &rgn;
    }
  return nullptr;
  }

Mem32::Region* Mem32::translate(ptr32_t address) {
  if(address==0)
    return nullptr;

  auto ret = implTranslate(address);
  if(ret==nullptr)
    return nullptr;

  auto& rgn = *ret;
  if(rgn.status!=S_Callback)
    return ret;

  if(rgn.real==nullptr) {
    rgn.real = std::calloc(rgn.size, 1);
    if(rgn.real==nullptr)
      throw std::bad_alloc();
    }
  return ret;
  }

void Mem32::memSyncRead(Type type, const Region& rgn, ptr32_t address, uint32_t size) {
  if(type==Type::plain)
    return;
  auto m = memMap.find(type);
  if(m==memMap.end()) {
    // a region of a type without callbacks: the memory is read as it is, an exception would end the game
    if(Compatibility::logBudget("mem32:nocallback"))
      Log::e("memSyncRead: callback is not provided for callback memory: ", reinterpret_cast<void*>(uint64_t(address)),
             " (type ",uint32_t(type)," region ",reinterpret_cast<void*>(uint64_t(rgn.address))," size ",rgn.size,")");
    return;
    }
  memSyncRead(m->second, rgn, address, size);
  }

void Mem32::memSyncRead(Callback& cb, const Region& rgn, ptr32_t address, uint32_t size) {
  if(cb.elementSize==0 || !cb.read)
    return;
  address -= rgn.address;

  const uint32_t begin = address/cb.elementSize;
  const uint32_t end   = uint32_t(std::min((uint64_t(address)+size+cb.elementSize-1)/cb.elementSize,uint64_t(rgn.size/cb.elementSize)));

  auto ptr = reinterpret_cast<uint8_t*>(rgn.real);
  for(size_t i=begin; i<end; ++i) {
    cb.read(ptr+i*cb.elementSize, uint32_t(i));
    }
  }

void Mem32::memSyncWrite(Type type, const Region& rgn, ptr32_t address, uint32_t size) {
  if(type==Type::plain)
    return;
  auto m = memMap.find(type);
  if(m==memMap.end()) {
    Log::e("memSyncWrite: unable to write to mapped memory: ", reinterpret_cast<void*>(uint64_t(address)),
           " (type ",uint32_t(type)," region ",reinterpret_cast<void*>(uint64_t(rgn.address))," size ",rgn.size," \"",
           rgn.comment!=nullptr ? rgn.comment : "","\")");
    return;
    }
  memSyncWrite(m->second, rgn, address, size);
  }

void Mem32::memSyncWrite(Callback& cb, const Region& rgn, ptr32_t address, uint32_t size) {
  if(cb.elementSize==0)
    return;
  if(!cb.write) {
    Log::e("memSyncWrite: there is no writer of the memory: ", reinterpret_cast<void*>(uint64_t(address)),
           " (region ",reinterpret_cast<void*>(uint64_t(rgn.address))," size ",rgn.size,")");
    return;
    }

  address -= rgn.address;
  const uint32_t begin = address/cb.elementSize;
  const uint32_t end   = uint32_t(std::min((uint64_t(address)+size+cb.elementSize-1)/cb.elementSize,uint64_t(rgn.size/cb.elementSize)));

  auto ptr = reinterpret_cast<uint8_t*>(rgn.real);
  for(size_t i=begin; i<end; ++i) {
    cb.write(ptr+i*cb.elementSize, uint32_t(i));
    }
  }
