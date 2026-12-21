#include "mem32.h"

#include <Tempest/Log>
#include <cassert>
#include <cstring>
#include <algorithm>
#include <cstddef>
#ifdef __3DS__
#include "og_diag.h"
#endif

using namespace Tempest;

extern "C" {
std::uint64_t gOgMemPlain = 0;
std::uint64_t gOgMemCb    = 0;
std::uint32_t gOgMem32Blocks = 0;
std::uint32_t gOgMem32Bytes  = 0;
}

namespace {
struct TransCacheEntry {
  const Mem32* owner = nullptr;
  uint32_t     gen   = 0;
  Mem32::ptr32_t lo  = 0;
  Mem32::ptr32_t hi  = 0;
  size_t       idx   = 0;
};
constexpr uint32_t kTransCacheSize = 2048;
TransCacheEntry gTransCache[kTransCacheSize];
uint32_t gTransGen = 1;
inline void invalidateMemCache() {
  if(++gTransGen == 0) {
    for(auto& e : gTransCache) e.gen = 0;
    gTransGen = 1;
  }
}
const Mem32* gSparseOwner = nullptr;
Mem32::ptr32_t gSparseLo  = 0, gSparseHi = 0;
size_t       gSparseIdx   = 0;
const Mem32* gCbOwner = nullptr;
void*        gCbCache[4] = {};
}

Mem32::Mem32() {
  invalidateMemCache();
  gSparseOwner = nullptr;
  gCbOwner = nullptr;
  /*
   *  [0x00001000 .. 0x80000000] - (2GB) user space
   *  [0x80000000 .. 0xc0000000] - (1GB) extra space(reserved for opengothic use; pinned memory)
   *  [0xc0000000 .. 0xffffffff] - (1GB) kernel space
   */
  region.emplace_back(Region(0x1000,0x80000000));
  }

Mem32::~Mem32() {
  invalidateMemCache();
  gSparseOwner = nullptr;
  gCbOwner = nullptr;
  for(auto& rgn:region) {
    if(rgn.status==S_Allocated && rgn.real!=nullptr) {
      std::free(rgn.real);
      rgn.real = nullptr;
      }
    }
  sparse.clear();
  }

Mem32::SparseRegion::SparseRegion(SparseRegion&& o) noexcept
  : address(o.address), size(o.size), elemSize(o.elemSize), blockElems(o.blockElems),
    blockBytes(o.blockBytes), blockCount(o.blockCount), blockShift(o.blockShift), blocks(std::move(o.blocks)) {
  o.blocks.clear();
  o.blockCount = 0;
  }

Mem32::SparseRegion& Mem32::SparseRegion::operator=(SparseRegion&& o) noexcept {
  if(this==&o) return *this;
  for(void* b:blocks) if(b!=nullptr) {
    std::free(b);
    if(gOgMem32Blocks>0) --gOgMem32Blocks;
    gOgMem32Bytes -= std::min<uint32_t>(gOgMem32Bytes, blockBytes);
    }
  address = o.address; size = o.size; elemSize = o.elemSize; blockElems = o.blockElems;
  blockBytes = o.blockBytes; blockCount = o.blockCount; blockShift = o.blockShift; blocks = std::move(o.blocks);
  o.blocks.clear();
  o.blockCount = 0;
  return *this;
  }

Mem32::SparseRegion::~SparseRegion() {
  for(void* b:blocks) if(b!=nullptr) {
    std::free(b);
    if(gOgMem32Blocks>0) --gOgMem32Blocks;
    gOgMem32Bytes -= std::min<uint32_t>(gOgMem32Bytes, blockBytes);
    }
  blocks.clear();
  }

int32_t Mem32::sparseAdd(ptr32_t address, uint32_t size, Type type) {
  gSparseOwner = nullptr;
  auto it = memMap.find(type);
  uint32_t elem = (it!=memMap.end()) ? it->second.elementSize : 0;
  if(elem==0 || size==0) return -1;
  SparseRegion sr;
  sr.address    = address;
  sr.size       = size;
  sr.elemSize   = elem;
  uint32_t per  = 4096u / elem;
  if(per==0) per = 1;
  sr.blockElems = per;
  sr.blockBytes = per * elem;
  sr.blockCount = (size + sr.blockBytes - 1u) / sr.blockBytes;
  if(sr.blockBytes!=0 && (sr.blockBytes & (sr.blockBytes-1u))==0)
    sr.blockShift = int8_t(__builtin_ctz(sr.blockBytes));
  sr.blocks.assign(sr.blockCount, nullptr);
  int32_t idx = int32_t(sparse.size());
  sparse.push_back(std::move(sr));
  return idx;
  }

void Mem32::sparseRemove(ptr32_t address) {
  gSparseOwner = nullptr;
  for(size_t i=0; i<sparse.size(); ++i) {
    if(sparse[i].address==address) {
      sparse.erase(sparse.begin()+ptrdiff_t(i));
      return;
      }
    }
  }

Mem32::SparseRegion* Mem32::sparseFind(Region const& rgn) {
  if(rgn.sparseIdx >= 0 && size_t(rgn.sparseIdx) < sparse.size()) {
    auto& s = sparse[size_t(rgn.sparseIdx)];
    if(s.address == rgn.address && s.size == rgn.size)
      return &s;
    }
  if(gSparseOwner == this && rgn.address == gSparseLo && rgn.address + rgn.size == gSparseHi)
    return &sparse[gSparseIdx];
  for(size_t i=0; i<sparse.size(); ++i) {
    auto& s = sparse[i];
    if(s.address==rgn.address && s.size==rgn.size) {
      gSparseOwner = this;
      gSparseLo = rgn.address;
      gSparseHi = rgn.address + rgn.size;
      gSparseIdx = i;
      return &s;
      }
    }
  return nullptr;
  }

Mem32::SparseRegion const* Mem32::sparseFind(Region const& rgn) const {
  if(rgn.sparseIdx >= 0 && size_t(rgn.sparseIdx) < sparse.size()) {
    auto const& s = sparse[size_t(rgn.sparseIdx)];
    if(s.address == rgn.address && s.size == rgn.size)
      return &s;
    }
  if(gSparseOwner == this && rgn.address == gSparseLo && rgn.address + rgn.size == gSparseHi)
    return &sparse[gSparseIdx];
  for(size_t i=0; i<sparse.size(); ++i) {
    auto const& s = sparse[i];
    if(s.address==rgn.address && s.size==rgn.size) {
      gSparseOwner = this;
      gSparseLo = rgn.address;
      gSparseHi = rgn.address + rgn.size;
      gSparseIdx = i;
      return &s;
      }
    }
  return nullptr;
  }

void* Mem32::sparsePtr(SparseRegion& sr, uint32_t offset, bool allocate) {
  if(offset>=sr.size)
    return nullptr;
  uint32_t bi = 0;
  uint32_t inBlock = 0;
  if(sr.blockShift>=0) {
    bi      = offset >> sr.blockShift;
    inBlock = offset & (sr.blockBytes - 1u);
    } else {
    uint32_t elem = offset / sr.elemSize;
    bi      = elem / sr.blockElems;
    inBlock = offset % sr.blockBytes;
    }
  if(bi>=sr.blockCount)
    return nullptr;
  void*& block = sr.blocks[bi];
  if(block==nullptr) {
    if(!allocate) return nullptr;
    block = std::calloc(sr.blockBytes, 1);
    if(block==nullptr) {
#ifdef __3DS__
      PortEngine::ogDiag("alloc: mem32 sparse fail block=%u/%u bytes=%u addr=%08x", unsigned(bi), unsigned(sr.blockCount),
                         unsigned(sr.blockBytes), unsigned(sr.address));
#endif
      throw std::bad_alloc();
      }
    ++gOgMem32Blocks;
    gOgMem32Bytes += sr.blockBytes;
    }
  return reinterpret_cast<uint8_t*>(block) + inBlock;
  }

void Mem32::implSetCallbackR(Type t, std::function<void(void*, uint32_t)> fn, size_t elt) {
  gCbOwner = nullptr;
  auto& m       = memMap[t];
  m.read        = std::move(fn);
  m.elementSize = uint32_t(elt);
  m.elemShift   = (elt!=0 && (elt&(elt-1))==0) ? uint8_t(__builtin_ctz(unsigned(elt))) : uint8_t(0xFF);
  }

void Mem32::implSetCallbackW(Type t, std::function<void(void*, uint32_t)> fn, size_t elt) {
  gCbOwner = nullptr;
  auto& m       = memMap[t];
  m.write       = std::move(fn);
  m.elementSize = uint32_t(elt);
  m.elemShift   = (elt!=0 && (elt&(elt-1))==0) ? uint8_t(__builtin_ctz(unsigned(elt))) : uint8_t(0xFF);
  }

void Mem32::setCallbackRFast(Type t, void* user, RawCallback fn, size_t elt) {
  gCbOwner = nullptr;
  auto& m       = memMap[t];
  m.readFast    = fn;
  m.rawUser     = user;
  m.elementSize = uint32_t(elt);
  m.elemShift   = (elt!=0 && (elt&(elt-1))==0) ? uint8_t(__builtin_ctz(unsigned(elt))) : uint8_t(0xFF);
  }

void Mem32::setCallbackWFast(Type t, void* user, RawCallback fn, size_t elt) {
  gCbOwner = nullptr;
  auto& m       = memMap[t];
  m.writeFast   = fn;
  m.rawUser     = user;
  m.elementSize = uint32_t(elt);
  m.elemShift   = (elt!=0 && (elt&(elt-1))==0) ? uint8_t(__builtin_ctz(unsigned(elt))) : uint8_t(0xFF);
  }

Mem32::ptr32_t Mem32::pin(void* mem, ptr32_t address, uint32_t size, const char* comment) {
  if(auto rgn = implAllocAt(address,size)) {
    rgn->size    = size;
    rgn->real    = mem;
    rgn->status  = S_Pin;
    rgn->comment = comment;
    return address;
    }
#ifdef __3DS__
  PortEngine::ogDiag("alloc: mem32 pinAt fail addr=%08x size=%u", unsigned(address), unsigned(size));
#endif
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
#ifdef __3DS__
  PortEngine::ogDiag("alloc: mem32 pin fail size=%u", unsigned(size));
#endif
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
#ifdef __3DS__
  PortEngine::ogDiag("alloc: mem32 pinCb fail addr=%08x size=%u", unsigned(address), unsigned(size));
#endif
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
#ifdef __3DS__
  PortEngine::ogDiag("alloc: mem32 allocAt fail addr=%08x size=%u", unsigned(address), unsigned(size));
#endif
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
    rgn->comment = comment;
    return rgn->address;
    }
  return 0;
  }

Mem32::ptr32_t Mem32::alloc(uint32_t size, Type type, const char* comment) {
  if(auto rgn = implAlloc(size)) {
    rgn->type    = type;
    rgn->status  = S_Callback;
    rgn->real    = nullptr;
    rgn->comment = comment;
    if(type==Type::zCParser_variables || type==Type::zCPar_Symbol)
      rgn->sparseIdx = sparseAdd(rgn->address, rgn->size, type);
    return rgn->address;
    }
  return 0;
  }

void Mem32::free(ptr32_t address) {
  if(address==0)
    return;
  size_t lo = 0, hi = region.size();
  while(lo < hi) {
    const size_t mid = (lo + hi) >> 1;
    if(region[mid].address < address) lo = mid + 1;
    else hi = mid;
    }
  if(lo >= region.size() || region[lo].address != address) {
    Log::e("mem_free: heap block wan't allocated by script: ", reinterpret_cast<void*>(uint64_t(address)));
    return;
    }
  size_t i = lo;
  sparseRemove(region[i].address);
  std::free(region[i].real);
  region[i].real   = nullptr;
  region[i].status = S_Unused;
  if(i > 0) {
    auto& a = region[i - 1];
    auto& b = region[i];
    if(a.status == S_Unused && a.address + a.size == b.address) {
      a.size += b.size;
      region.erase(region.begin() + ptrdiff_t(i));
      --i;
      }
    }
  if(i + 1 < region.size()) {
    auto& a = region[i];
    auto& b = region[i + 1];
    if(a.status == S_Unused && b.status == S_Unused && a.address + a.size == b.address) {
      a.size += b.size;
      region.erase(region.begin() + ptrdiff_t(i + 1));
      }
    }
  }

const void* Mem32::deref(ptr32_t address, uint32_t size) {
  auto r = translate(address);
  if(r==nullptr) {
    Log::e("deref: address translation failure: ", reinterpret_cast<void*>(uint64_t(address)));
    return nullptr;
    }
  if(r->address+r->size < address+size) {
    Log::e("deref: memmory block is too small: ", reinterpret_cast<void*>(uint64_t(address)), " ", size);
    return nullptr;
    }
  // Keep the region by value: callbacks below may allocate/free memory and
  // reallocate the region table.
  const auto rgn = *r;
  memSyncRead(rgn.type, rgn, address, size);
  if(auto* sp = sparseFind(rgn)) {
    return sparsePtr(*sp, address - rgn.address, true);
    }
  address -= rgn.address;
  if(rgn.real==nullptr) {
    Log::e("deref: callback region has no backing storage: ", reinterpret_cast<void*>(uint64_t(address)));
    return nullptr;
    }
  return reinterpret_cast<uint8_t*>(rgn.real)+address;
  }

void* Mem32::derefv(ptr32_t address, uint32_t size) {
  auto rgn = translate(address);
  if(rgn==nullptr) {
    Log::e("deref: address translation failure: ", reinterpret_cast<void*>(uint64_t(address)));
    return nullptr;
    }
  if(rgn->address+rgn->size < address+size) {
    Log::e("deref: memmory block is too small: ", reinterpret_cast<void*>(uint64_t(address)), " ", size);
    return nullptr;
    }
  if(auto* sp = sparseFind(*rgn)) {
    return sparsePtr(*sp, address - rgn->address, true);
    }
  if(rgn->status==S_Callback) {
    Log::e("deref: unable to deref callback-memory: ", reinterpret_cast<void*>(uint64_t(address)));
    return nullptr;
    }
  // memSyncRead(rgn->type, rgn, address, size);
  address -= rgn->address;
  return reinterpret_cast<uint8_t*>(rgn->real)+address;
  }

auto Mem32::deref(ptr32_t address) -> std::tuple<void*, uint32_t> {
  auto r = translate(address);
  if(r==nullptr) {
    Log::e("deref: address translation failure: ", reinterpret_cast<void*>(uint64_t(address)));
    return {nullptr,0};
    }

  const auto rgn = *r;
  const ptr32_t dAddr = address - rgn.address;
  if(auto* sp = sparseFind(rgn)) {
    if(dAddr>=rgn.size) return {nullptr,0};
    const uint32_t blockBytes = sp->blockBytes;
    const uint32_t size = blockBytes - (dAddr % blockBytes);
    memSyncRead(rgn.type, rgn, address, size);
    if(auto* sp2 = sparseFind(rgn))
      return {sparsePtr(*sp2, dAddr, true), size};
    }
  const uint32_t size = rgn.size - dAddr;
  memSyncRead(rgn.type, rgn, address, size);
  if(rgn.real==nullptr) {
    Log::e("deref: callback region has no backing storage: ", reinterpret_cast<void*>(uint64_t(address)));
    return {nullptr,0};
    }
  return {reinterpret_cast<uint8_t*>(rgn.real)+dAddr, size};
  }

void Mem32::compactage() {
  invalidateMemCache();
  for(size_t i=0; i+1<region.size(); ) {
    auto& a = region[i+0];
    auto& b = region[i+1];
    if(a.status==S_Unused && a.status==b.status && a.address+a.size==b.address) {
      a.size += b.size;
      b.size = 0;
      region.erase(region.begin()+ptrdiff_t(i+1));
      } else {
      ++i;
      }
    }
  }

void Mem32::writeInt(ptr32_t address, int32_t v) {
  auto rgnPtr = translate(address);
  if(rgnPtr==nullptr) {
    Log::e("mem_writeint: address translation failure: ", reinterpret_cast<void*>(uint64_t(address)));
    return;
    }
  if(rgnPtr->type==Type::plain) {
    if(rgnPtr->real==nullptr) {
      Log::e("mem_writeint: callback region has no backing storage: ", reinterpret_cast<void*>(uint64_t(address)));
      return;
      }
    std::memcpy(reinterpret_cast<uint8_t*>(rgnPtr->real)+(address-rgnPtr->address),&v,4);
    return;
    }
  // Callbacks below may reallocate the region table; work on a copy.
  const auto rgn = *rgnPtr;
  const ptr32_t dAddr = address-rgn.address;

  memSyncRead(rgn.type, rgn, address, 4); // memory hazzards othwerwise!
  uint8_t* ptr = nullptr;
  if(auto* sp = sparseFind(rgn))
    ptr = reinterpret_cast<uint8_t*>(sparsePtr(*sp, dAddr, true));
  else if(rgn.real!=nullptr)
    ptr = reinterpret_cast<uint8_t*>(rgn.real)+dAddr;
  if(ptr==nullptr) {
    Log::e("mem_writeint: callback region has no backing storage: ", reinterpret_cast<void*>(uint64_t(address)));
    return;
    }
  std::memcpy(ptr,&v,4);
  memSyncWrite(rgn.type, rgn, address, 4);
  }

int32_t Mem32::readInt(ptr32_t address) {
  const auto* rgnPtr = translate(address);
  if(rgnPtr==nullptr) {
    Log::e("mem_readint:  address translation failure: ", reinterpret_cast<void*>(uint64_t(address)));
    return 0;
    }
  if(rgnPtr->type==Type::plain) {
    if(rgnPtr->real==nullptr) {
      Log::e("mem_readint: callback region has no backing storage: ", reinterpret_cast<void*>(uint64_t(address)));
      return 0;
      }
    int32_t ret = 0;
    std::memcpy(&ret,reinterpret_cast<const uint8_t*>(rgnPtr->real)+(address-rgnPtr->address),4);
    return ret;
    }
  // Callbacks below may reallocate the region table; work on a copy.
  const auto rgn = *rgnPtr;
  const ptr32_t dAddr = address-rgn.address;
  memSyncRead(rgn.type, rgn, address, 4);

  uint8_t* ptr = nullptr;
  if(auto* sp = sparseFind(rgn))
    ptr = reinterpret_cast<uint8_t*>(sparsePtr(*sp, dAddr, true));
  else if(rgn.real!=nullptr)
    ptr = reinterpret_cast<uint8_t*>(rgn.real)+dAddr;
  if(ptr==nullptr) {
    Log::e("mem_readint: callback region has no backing storage: ", reinterpret_cast<void*>(uint64_t(address)));
    return 0;
    }
  int32_t ret = 0;
  std::memcpy(&ret,ptr,4);
  return ret;
  }

void Mem32::copyBytes(ptr32_t psrc, ptr32_t pdst, uint32_t size) {
  auto s = translate(psrc);
  auto d = translate(pdst);
  if(s==nullptr || s->status==S_Unused) {
    Log::e("mem_copybytes: address translation failure: ", reinterpret_cast<void*>(uint64_t(psrc)));
    return;
    }
  if(d==nullptr || d->status==S_Unused) {
    Log::e("mem_copybytes: address translation failure: ", reinterpret_cast<void*>(uint64_t(pdst)));
    return;
    }
  const auto    src   = *s;
  const auto    dst   = *d;

  size_t sOff = psrc - src.address;
  size_t dOff = pdst - dst.address;
  size_t sz   = size;
  if(src.size<sOff+size) {
    Log::e("mem_copybytes: copy-size exceed source block size: ", size);
    sz = std::min(src.size-sOff,sz);
    }
  if(dst.size<dOff+size) {
    Log::e("mem_copybytes: copy-size exceed destination block size: ", size);
    sz = std::min(dst.size-dOff,sz);
    }
#ifdef __3DS__
  if(src.type==Type::plain && dst.type==Type::plain && src.sparseIdx<0 && dst.sparseIdx<0 &&
     src.real!=nullptr && dst.real!=nullptr) {
    std::memcpy(reinterpret_cast<uint8_t*>(dst.real)+dOff,
                reinterpret_cast<const uint8_t*>(src.real)+sOff,sz);
    return;
    }
#endif
  memSyncRead(src.type, src, ptr32_t(src.address+sOff), uint32_t(sz));
  memSyncRead(dst.type, dst, ptr32_t(dst.address+dOff), uint32_t(sz));
  auto* ssp = sparseFind(src);
  auto* dsp = sparseFind(dst);
  if(ssp==nullptr && dsp==nullptr) {
    std::memcpy(reinterpret_cast<uint8_t*>(dst.real)+dOff,
                reinterpret_cast<uint8_t*>(src.real)+sOff,
                sz);
    }
  else {
    size_t done = 0;
    while(done<sz) {
      size_t chunk = sz - done;
      if(ssp!=nullptr) {
        const size_t rem = ssp->blockBytes - ((sOff+done) % ssp->blockBytes);
        if(rem<chunk) chunk = rem;
        }
      if(dsp!=nullptr) {
        const size_t rem = dsp->blockBytes - ((dOff+done) % dsp->blockBytes);
        if(rem<chunk) chunk = rem;
        }
      const uint8_t* sp = (ssp!=nullptr)
          ? reinterpret_cast<const uint8_t*>(sparsePtr(*ssp, uint32_t(sOff+done), true))
          : reinterpret_cast<const uint8_t*>(src.real)+sOff+done;
      uint8_t* dp = (dsp!=nullptr)
          ? reinterpret_cast<uint8_t*>(sparsePtr(*dsp, uint32_t(dOff+done), true))
          : reinterpret_cast<uint8_t*>(dst.real)+dOff+done;
      std::memcpy(dp, sp, chunk);
      done += chunk;
      }
    }
  memSyncWrite(dst.type, dst, ptr32_t(dst.address+dOff), uint32_t(sz));
  }

Mem32::Region* Mem32::implAlloc(uint32_t size) {
  invalidateMemCache();
  size = ((size+memAlign-1)/memAlign)*memAlign;

  for(size_t i=0; i<region.size(); ++i) {
    if(region[i].status!=S_Unused)
      continue;
    const uint32_t off = region[i].address % memAlign;
    if(region[i].size<size+off)
      continue;
    if(size!=region[i].size) {
      auto p2 = region[i];
      p2.address+=size;
      p2.size   -=size;
      region.insert(region.begin()+ptrdiff_t(i+1),p2);
      }
    region[i].size = size;
    return &region[i];
    }

  return nullptr;
  }

Mem32::ptr32_t Mem32::realloc(ptr32_t address, uint32_t size) {
  invalidateMemCache();
  size = ((size+memAlign-1)/memAlign)*memAlign;
  if(implRealloc(address,size))
    return address;

  auto next = implAlloc(size);
  if(next==nullptr)
    return 0;

  auto src = translate(address);
  if(src==nullptr) {
    if(address!=0) {
      Log::e("realloc: address translation failure: ", reinterpret_cast<void*>(uint64_t(address)));
      compactage();
      return 0;
      }
    }

  auto ret = next->address;
  next->status = S_Allocated;

  if(src!=nullptr) {
    next->type    = src->type;
    next->real    = std::realloc(src->real, next->size);
    next->comment = src->comment;
    if(size>src->size)
      std::memset(reinterpret_cast<uint8_t*>(next->real)+src->size, 0, size-src->size);

    src->real     = nullptr;
    src->status   = S_Unused;
    compactage();
    } else {
    next->real    = std::calloc(next->size, 1);
    }

  return ret;
  }

Mem32::Region* Mem32::implAllocAt(ptr32_t address, uint32_t size) {
  invalidateMemCache();
  for(size_t i=0; i<region.size(); ++i) {
    auto& rgn = region[i];

    if(address!=0) {
      if(!(rgn.address<=address && address+size<=rgn.address+rgn.size))
        continue;
      } else {
      if(rgn.size<size)
        continue;
      }

    if(rgn.status!=S_Unused) {
      Log::e("DMA: failed to pin a ",size," bytes of memory: block is in use");
      return 0;
      }

    if(address==0)
      address = region[i].address;

    if(region[i].address<address) {
      uint32_t off = (address-region[i].address);
      auto p2 = region[i];
      p2.address+=off;
      p2.size   -=off;
      region.insert(region.begin()+ptrdiff_t(i+1),p2);
      region[i].size = off;
      ++i;
      }
    if(size!=region[i].size) {
      auto p2 = region[i];
      p2.address+=size;
      p2.size   -=size;
      region.insert(region.begin()+ptrdiff_t(i+1),p2);
      }
    region[i].size = size;
    return &region[i];
    }
  return nullptr;
  }

bool Mem32::implRealloc(ptr32_t address, uint32_t nsize) {
  invalidateMemCache();
  if(address==0)
    return false;
  // NOTE: in place only
  size_t lo = 0, hi = region.size();
  while(lo < hi) {
    const size_t mid = (lo + hi) >> 1;
    if(region[mid].address < address) lo = mid + 1;
    else hi = mid;
    }
  if(lo >= region.size() || region[lo].address != address)
    return false;
  const size_t i = lo;
  {
    auto& rgn = region[i];

    if(nsize==rgn.size)
      return true;

    if(nsize<rgn.size) {
      auto next = std::realloc(rgn.real, nsize);
      if(next==nullptr)
        return false;
      rgn.real = next;
      Region frgn(address+nsize, rgn.size-nsize);
      rgn.size = nsize;
      region.insert(region.begin() + intptr_t(i + 1), frgn);
      return true;
      }

    if(i+1==region.size())
      return false; // can't expand

    auto& rgn1 = region[i+1];
    if(rgn1.status==S_Unused && rgn.size + rgn1.size>=nsize) {
      auto next = std::realloc(rgn.real, nsize);
      if(next==nullptr)
        return false;
      std::memset(reinterpret_cast<uint8_t*>(next)+rgn.size, 0, nsize-rgn.size);
      rgn1.address += (nsize-rgn.size);
      rgn1.size    -= (nsize-rgn.size);
      rgn.real      = next;
      rgn.size      = nsize;
      if(rgn1.size==0)
        compactage();
      return true;
      }

    return false;
    }
  }

Mem32::Region* Mem32::implTranslate(ptr32_t address) {
  size_t lo = 0, hi = region.size();
  while(lo < hi) {
    size_t mid = (lo + hi) >> 1;
    if(region[mid].address <= address) lo = mid + 1;
    else hi = mid;
    }
  if(lo == 0) return nullptr;
  auto& rgn = region[lo - 1];
  if(rgn.address <= address && address < rgn.address + rgn.size && rgn.status != S_Unused)
    return &rgn;
  return nullptr;
  }

Mem32::Region* Mem32::translate(ptr32_t address) {
  if(address==0)
    return nullptr;
  auto& ce = gTransCache[(((uint32_t(address) >> 12) * 2654435761u) >> 21) & (kTransCacheSize - 1)];
  if(ce.owner == this && ce.idx < region.size()) {
    Region& rgn = region[ce.idx];
    if(rgn.address <= address && address < rgn.address + rgn.size && rgn.status != S_Unused)
      return &rgn;
    }

  auto ret = implTranslate(address);
  if(ret==nullptr)
    return nullptr;
  ce.owner = this;
  ce.gen   = gTransGen;
  ce.idx   = size_t(ret - &region[0]);
  ce.lo    = ret->address;
  ce.hi    = ret->address + ret->size;

  auto& rgn = *ret;
  if(rgn.status!=S_Callback)
    return ret;

  if(sparseFind(rgn)!=nullptr)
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
  const unsigned ti = unsigned(type);
  if(gCbOwner != this) {
    gCbOwner = this;
    for(auto*& c : gCbCache) c = nullptr;
    }
  if(ti >= 4 || gCbCache[ti] == nullptr) {
    auto m = memMap.find(type);
    if(m==memMap.end()) {
      throw std::logic_error("DMA: callback is not provided for callback memory!");
      }
    if(ti < 4) gCbCache[ti] = &m->second;
    memSyncRead(m->second, rgn, address, size);
    return;
    }
  memSyncRead(*static_cast<Callback*>(gCbCache[ti]), rgn, address, size);
  }

void Mem32::memSyncRead(Callback& cb, const Region& rgn, ptr32_t address, uint32_t size) {
  address -= rgn.address;

  uint32_t begin, end;
  if(cb.elemShift!=0xFF) {
    begin = address >> cb.elemShift;
    end   = (address+size+cb.elementSize-1) >> cb.elemShift;
    } else {
    begin = address/cb.elementSize;
    end   = (address+size+cb.elementSize-1)/cb.elementSize;
    }

  auto* sp = sparseFind(rgn);
  if(sp!=nullptr) {
    if(cb.readFast != nullptr) {
      for(size_t i=begin; i<end; ++i) {
        auto* p = reinterpret_cast<uint8_t*>(sparsePtr(*sp, uint32_t(i)*cb.elementSize, true));
        cb.readFast(cb.rawUser, p, uint32_t(i));
        }
      } else {
      for(size_t i=begin; i<end; ++i) {
        auto* p = reinterpret_cast<uint8_t*>(sparsePtr(*sp, uint32_t(i)*cb.elementSize, true));
        cb.read(p, uint32_t(i));
        }
      }
    return;
    }
  auto ptr = reinterpret_cast<uint8_t*>(rgn.real);
  if(cb.readFast != nullptr) {
    for(size_t i=begin; i<end; ++i)
      cb.readFast(cb.rawUser, ptr+i*cb.elementSize, uint32_t(i));
    } else {
    for(size_t i=begin; i<end; ++i)
      cb.read(ptr+i*cb.elementSize, uint32_t(i));
    }
  }

void Mem32::memSyncWrite(Type type, const Region& rgn, ptr32_t address, uint32_t size) {
  if(type==Type::plain)
    return;
  const unsigned ti = unsigned(type);
  if(gCbOwner != this) {
    gCbOwner = this;
    for(auto*& c : gCbCache) c = nullptr;
    }
  if(ti >= 4 || gCbCache[ti] == nullptr) {
    auto m = memMap.find(type);
    if(m==memMap.end()) {
      Log::e("memSyncWrite: unable to write to mapped memory: ", reinterpret_cast<void*>(uint64_t(address)));
      return;
      }
    if(ti < 4) gCbCache[ti] = &m->second;
    memSyncWrite(m->second, rgn, address, size);
    return;
    }
  memSyncWrite(*static_cast<Callback*>(gCbCache[ti]), rgn, address, size);
  }

void Mem32::memSyncWrite(Callback& cb, const Region& rgn, ptr32_t address, uint32_t size) {
  if(!cb.write && cb.writeFast==nullptr) {
    Log::e("memSyncWrite: unable to write to mapped memory: ", reinterpret_cast<void*>(uint64_t(address)));
    return;
    }

  address -= rgn.address;
  uint32_t begin, end;
  if(cb.elemShift!=0xFF) {
    begin = address >> cb.elemShift;
    end   = (address+size+cb.elementSize-1) >> cb.elemShift;
    } else {
    begin = address/cb.elementSize;
    end   = (address+size+cb.elementSize-1)/cb.elementSize;
    }

  auto* sp = sparseFind(rgn);
  if(sp!=nullptr) {
    if(cb.writeFast != nullptr) {
      for(size_t i=begin; i<end; ++i) {
        auto* p = reinterpret_cast<uint8_t*>(sparsePtr(*sp, uint32_t(i)*cb.elementSize, true));
        cb.writeFast(cb.rawUser, p, uint32_t(i));
        }
      } else {
      for(size_t i=begin; i<end; ++i) {
        auto* p = reinterpret_cast<uint8_t*>(sparsePtr(*sp, uint32_t(i)*cb.elementSize, true));
        cb.write(p, uint32_t(i));
        }
      }
    return;
    }
  auto ptr = reinterpret_cast<uint8_t*>(rgn.real);
  if(cb.writeFast != nullptr) {
    for(size_t i=begin; i<end; ++i)
      cb.writeFast(cb.rawUser, ptr+i*cb.elementSize, uint32_t(i));
    } else {
    for(size_t i=begin; i<end; ++i)
      cb.write(ptr+i*cb.elementSize, uint32_t(i));
    }
  }
