#include "og_runtime.h"
#include "og_presenter.h"
#include "og_legacy.h"
#include "og_ui.h"
#include "port_engine.h"
#include "pak_vfs.h"
#include "gfx.h"
#include "lang.h"
#include "menu.h"
#include "sky.h"
#include "ui.h"

#include "camera.h"
#include "commandline.h"
#include "game/gamesession.h"
#include "game/serialize.h"
#include "game/savegameheader.h"
#include "gamemusic.h"
#include "gothic.h"
#include "graphics/shaders.h"
#include "resources.h"
#include "game/playercontrol.h"
#include "game/gametime.h"
#include "game/inventory.h"
#include "ui/dialogmenu.h"
#include "ui/inventorymenu.h"
#include "utils/keycodec.h"
#include "world/focus.h"
#include "world/objects/interactive.h"
#include "world/objects/item.h"
#include "world/objects/npc.h"
#include "world/world.h"
#include "g3ds/math.h"
#include "sys.h"
#include "og_diag.h"
#include "og_collision.h"

#include "utils/fileutil.h"
#include <Tempest/CommandBuffer>
#include <Tempest/Device>
#include <Tempest/Encoder>
#include <Tempest/Event>
#include <Tempest/File>
#include <Tempest/Log>
#include <Tempest/Matrix4x4>
#include <Tempest/Pixmap>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#ifdef __3DS__
#include <3ds.h>
#include <malloc.h>
#include <pthread.h>
#include <cstdarg>
#include <cstdlib>
#include <new>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unistd.h>
// newlib has no pthread_setname_np; OpenGothic's Workers only uses it for
// debugger-visible thread names. The declaration is in compat/og_3ds_compat.h.
extern "C" int pthread_setname_np(pthread_t, const char*) { return 0; }
extern "C" char* fake_heap_start;
extern "C" char* fake_heap_end;

static s64 gOgLogT0 = 0;
static FILE* gOgLogFile = nullptr;
static char  gOgLogBuf[4096];
static size_t gOgLogPending = 0;
static LightLock gOgLogLock = 1;
static thread_local bool gOgLogBusy = false;
static void ogLog3ds(const char* fmt, ...) {
	if (gOgLogBusy) return;
	gOgLogBusy = true;
	char line[1024];
	va_list ap;
	va_start(ap, fmt);
	std::vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	LightLock_Lock(&gOgLogLock);
	if (gOgLogFile == nullptr) {
		gOgLogFile = std::fopen("sdmc:/3ds/gothic3ds/g3og.log", "a");
		if (gOgLogFile == nullptr) { LightLock_Unlock(&gOgLogLock); gOgLogBusy = false; return; }
		std::setvbuf(gOgLogFile, gOgLogBuf, _IOFBF, sizeof(gOgLogBuf));
	}
	if (gOgLogT0 == 0) gOgLogT0 = osGetTime();
	std::fprintf(gOgLogFile, "[%lld] %s\n", (long long)(osGetTime() - gOgLogT0), line);
	gOgLogPending += std::strlen(line) + 16;
	const bool hot = std::strstr(line, "start") != nullptr ||
	                 std::strstr(line, "run:") != nullptr ||
	                 std::strstr(line, "mem ") != nullptr ||
	                 std::strstr(line, "exception") != nullptr ||
	                 std::strstr(line, "failed") != nullptr ||
	                 std::strstr(line, "alloc:") != nullptr ||
	                 std::strstr(line, "runtime.") != nullptr ||
	                 std::strstr(line, "legacy") != nullptr;
	if (hot || gOgLogPending >= 4096) {
		std::fflush(gOgLogFile);
		gOgLogPending = 0;
	}
	LightLock_Unlock(&gOgLogLock);
	gOgLogBusy = false;
}
#define OG_LOG(...) ogLog3ds(__VA_ARGS__)
#else
#define OG_LOG(...) ((void)0)
#endif

#include <new>
#include <cstdlib>
#ifdef __3DS__
#include <3ds.h>
extern "C" {
extern u32 __ctru_linear_heap, __ctru_linear_heap_size;
extern std::uint32_t gOgMem32Blocks, gOgMem32Bytes;
void* __real_malloc(std::size_t);
void* __real_calloc(std::size_t, std::size_t);
void* __real_realloc(void*, std::size_t);
void  __real_free(void*);
std::size_t __real_malloc_usable_size(void*);
}
namespace {
std::atomic<uint32_t> gLinFbCount {0};
std::atomic<uint32_t> gLinFbBytes {0};
std::atomic<uint32_t> gLinFbLive  {0};
std::atomic<uint32_t> gLinFbMax   {0};
std::atomic<uint32_t> gLinFbSmall {0};
std::atomic<uint32_t> gLinFbMid   {0};
std::atomic<uint32_t> gLinFbLarge {0};
struct FbSite {
	void*    pc    = nullptr;
	uint32_t count = 0;
	uint32_t bytes = 0;
	uint32_t max   = 0;
	uint32_t live  = 0;
};
FbSite   gFbSites[64];
uint32_t gFbSiteCount = 0;
// Spinning on the game thread can starve the audio loader holding the
// lock. Block in the kernel instead. Allocations precede constructors,
// so use the unlocked state of libctru's LightLock_Init directly.
template<LightLock& lock>
struct PoolGuard {
	PoolGuard() { LightLock_Lock(&lock); }
	~PoolGuard() { LightLock_Unlock(&lock); }
	PoolGuard(const PoolGuard&) = delete;
	PoolGuard& operator=(const PoolGuard&) = delete;
};
LightLock gFbLock = 1;
using FbGuard = PoolGuard<gFbLock>;

uint32_t noteLinFallback(void* pc, std::size_t sz) {
	gLinFbCount.fetch_add(1, std::memory_order_relaxed);
	gLinFbBytes.fetch_add(uint32_t(sz), std::memory_order_relaxed);
	gLinFbLive.fetch_add(uint32_t(sz), std::memory_order_relaxed);
	uint32_t prev = gLinFbMax.load(std::memory_order_relaxed);
	while (uint32_t(sz) > prev && !gLinFbMax.compare_exchange_weak(prev, uint32_t(sz), std::memory_order_relaxed)) {}
	if (sz < 1024) gLinFbSmall.fetch_add(1, std::memory_order_relaxed);
	else if (sz < 8192) gLinFbMid.fetch_add(1, std::memory_order_relaxed);
	else gLinFbLarge.fetch_add(1, std::memory_order_relaxed);

	FbGuard guard;
	uint32_t idx = 0;
	for (; idx < gFbSiteCount; ++idx)
		if (gFbSites[idx].pc == pc) break;
	if (idx == gFbSiteCount) {
		if (gFbSiteCount >= 64) return 0xFFFFFFFFu;
		gFbSites[idx].pc = pc;
		++gFbSiteCount;
	}
	gFbSites[idx].count++;
	gFbSites[idx].bytes += uint32_t(sz);
	gFbSites[idx].live  += uint32_t(sz);
	if (sz > gFbSites[idx].max) gFbSites[idx].max = uint32_t(sz);
	return idx;
}
void releaseLinSite(uint32_t idx, std::size_t sz) {
	gLinFbLive.fetch_sub(uint32_t(sz), std::memory_order_relaxed);
	if (idx < 64) {
		FbGuard guard;
		if (idx < gFbSiteCount) {
			const uint32_t v = gFbSites[idx].live;
			gFbSites[idx].live = v > sz ? v - uint32_t(sz) : 0;
		}
	}
}
void dumpFbSites() {
	// Logging can itself allocate and enter noteLinFallback.
	FbSite snapshot[64];
	uint32_t count;
	{
		FbGuard guard;
		count = gFbSiteCount;
		std::copy_n(gFbSites, count, snapshot);
	}
	bool shown[64] = {};
	for (uint32_t n = 0; n < 24; ++n) {
		int32_t best = -1;
		for (uint32_t i = 0; i < count; ++i)
			if (!shown[i] && snapshot[i].live != 0 && (best < 0 || snapshot[i].live > snapshot[best].live))
				best = int32_t(i);
		if (best < 0) break;
		shown[best] = true;
		const FbSite& s = snapshot[best];
		ogLog3ds("fbsite %08x live=%u count=%u bytes=%u max=%u", unsigned(reinterpret_cast<uintptr_t>(s.pc)),
		         unsigned(s.live), unsigned(s.count), unsigned(s.bytes), unsigned(s.max));
	}
}

// Tiny static pool for allocations up to 512 bytes when the fragmented main
// heap cannot serve them. It also lets libctru's linearAlloc allocate its
// bookkeeping through wrapped malloc even when the main heap is exhausted.
constexpr std::size_t kTinyMax       = 512;
constexpr std::size_t kTinyPoolBytes = 192u * 1024u;
alignas(16) std::uint8_t gTinyPool[kTinyPoolBytes];
struct alignas(16) TinyHdr {
	uint32_t size;
	uint32_t cls;
	TinyHdr* nextFree;
	uint32_t pad;
};
static_assert(sizeof(TinyHdr) == 16);
constexpr uint32_t kTinyBlock[5] = {32, 64, 128, 256, 512};
TinyHdr* gTinyFree[5] = {};
std::size_t gTinyUsed = 0;
LightLock gTinyLock = 1;

using TinyGuard = PoolGuard<gTinyLock>;
inline bool isTinyPtr(const void* p) {
	const uintptr_t a = reinterpret_cast<uintptr_t>(p);
	const uintptr_t lo = reinterpret_cast<uintptr_t>(gTinyPool);
	return a >= lo && a < lo + kTinyPoolBytes;
}
void* tinyAlloc(std::size_t sz) {
	if (sz == 0 || sz > kTinyMax) return nullptr;
	uint32_t cls = 0;
	while (cls < 5 && kTinyBlock[cls] < sz + sizeof(TinyHdr)) ++cls;
	if (cls >= 5) return nullptr;
	TinyGuard guard;
	TinyHdr* h = gTinyFree[cls];
	if (h != nullptr) {
		gTinyFree[cls] = h->nextFree;
	} else {
		if (gTinyUsed + kTinyBlock[cls] > kTinyPoolBytes) return nullptr;
		h = reinterpret_cast<TinyHdr*>(gTinyPool + gTinyUsed);
		gTinyUsed += kTinyBlock[cls];
	}
	h->size = uint32_t(sz);
	h->cls  = cls;
	h->nextFree = nullptr;
	return h + 1;
}
void tinyFree(void* p) {
	TinyGuard guard;
	TinyHdr* h = static_cast<TinyHdr*>(p) - 1;
	const uint32_t cls = h->cls;
	if (cls < 5) {
		h->nextFree = gTinyFree[cls];
		gTinyFree[cls] = h;
	}
}
std::size_t tinySize(void* p) {
	return (static_cast<TinyHdr*>(p) - 1)->size;
}

// Reserved 32 KiB for libctru's linearAlloc rbtree nodes (20 bytes each).
// Normal fallbacks must not consume this reserve: linearAlloc calls malloc
// while holding its allocator lock, and that malloc has to succeed even when
// the main heap, tiny pool and mid pool are full.
constexpr std::size_t kBookBlock   = 64;
constexpr std::size_t kBookPayload = kBookBlock - sizeof(TinyHdr);
constexpr std::size_t kBookCount   = 512;
alignas(16) std::uint8_t gBookPool[kBookBlock * kBookCount];
TinyHdr* gBookFree = nullptr;
std::size_t gBookUsed = 0;
LightLock gBookLock = 1;
using BookGuard = PoolGuard<gBookLock>;
inline bool isBookPtr(const void* p) {
	const uintptr_t a = reinterpret_cast<uintptr_t>(p);
	const uintptr_t lo = reinterpret_cast<uintptr_t>(gBookPool);
	return a >= lo && a < lo + sizeof(gBookPool);
}
void* bookAlloc(std::size_t sz) {
	if (sz == 0 || sz > kBookPayload) return nullptr;
	BookGuard guard;
	TinyHdr* h = gBookFree;
	if (h != nullptr) {
		gBookFree = h->nextFree;
	} else {
		if (gBookUsed + kBookBlock > sizeof(gBookPool)) return nullptr;
		h = reinterpret_cast<TinyHdr*>(gBookPool + gBookUsed);
		gBookUsed += kBookBlock;
	}
	h->size = uint32_t(sz);
	h->cls  = 0;
	h->nextFree = nullptr;
	return h + 1;
}
void bookFree(void* p) {
	BookGuard guard;
	TinyHdr* h = static_cast<TinyHdr*>(p) - 1;
	h->nextFree = gBookFree;
	gBookFree = h;
}
std::size_t bookSize(void* p) {
	return (static_cast<TinyHdr*>(p) - 1)->size;
}

// Static mid-size pool for allocations up to 4 KiB when the fragmented main
// heap cannot serve them.
constexpr std::size_t kMidClasses   = 7;
constexpr std::size_t kMidBlock[kMidClasses] = {64, 128, 256, 512, 1024, 2048, 4096};
constexpr std::size_t kMidPoolBytes = 256u * 1024u;
alignas(16) std::uint8_t gMidPool[kMidPoolBytes];
TinyHdr* gMidFree[kMidClasses] = {};
std::size_t gMidUsed = 0;
thread_local std::size_t gLinBusyDepth = 0;
// libctru mutates the same free list on allocation and deallocation.
// Both paths can call wrapped malloc for metadata, including on free.
LightLock gLinearLock = 1;
struct LinearGuard {
	LinearGuard() {
		if (gLinBusyDepth++ == 0)
			LightLock_Lock(&gLinearLock);
	}
	~LinearGuard() {
		if (--gLinBusyDepth == 0)
			LightLock_Unlock(&gLinearLock);
	}
};
LightLock gMidLock = 1;
using MidGuard = PoolGuard<gMidLock>;
inline bool isMidPtr(const void* p) {
	const uintptr_t a = reinterpret_cast<uintptr_t>(p);
	const uintptr_t lo = reinterpret_cast<uintptr_t>(gMidPool);
	return a >= lo && a < lo + sizeof(gMidPool);
}
void* midAlloc(std::size_t sz) {
	if (sz == 0 || sz > kMidBlock[kMidClasses - 1] - sizeof(TinyHdr)) return nullptr;
	uint32_t cls = 0;
	while (cls < kMidClasses && kMidBlock[cls] < sz + sizeof(TinyHdr)) ++cls;
	if (cls >= kMidClasses) return nullptr;
	MidGuard guard;
	TinyHdr* h = gMidFree[cls];
	if (h != nullptr) {
		gMidFree[cls] = h->nextFree;
	} else {
		if (gMidUsed + kMidBlock[cls] > kMidPoolBytes) return nullptr;
		h = reinterpret_cast<TinyHdr*>(gMidPool + gMidUsed);
		gMidUsed += kMidBlock[cls];
	}
	h->size = uint32_t(sz);
	h->cls  = cls;
	h->nextFree = nullptr;
	return h + 1;
}
void midFree(void* p) {
	MidGuard guard;
	TinyHdr* h = static_cast<TinyHdr*>(p) - 1;
	const uint32_t cls = h->cls;
	if (cls < kMidClasses) {
		h->nextFree = gMidFree[cls];
		gMidFree[cls] = h;
	}
}
std::size_t midSize(void* p) {
	return (static_cast<TinyHdr*>(p) - 1)->size;
}

constexpr uint64_t kLinAllocMagic = 0x4C494E414C4C4F43ull;
struct alignas(16) LinAllocHdr { uint64_t magic; uint32_t size; uint32_t site; };
inline bool isLinearPtr(const void* p) {
	const uintptr_t a = reinterpret_cast<uintptr_t>(p);
	const uintptr_t lo = reinterpret_cast<uintptr_t>(__ctru_linear_heap);
	return a >= lo && a < lo + __ctru_linear_heap_size;
}
inline uint8_t* linAllocRaw(std::size_t sz) {
	if (sz > 0x7FFFF000u) return nullptr;
	// libctru's linearAlloc allocates its bookkeeping through malloc.
	// If we are already inside a linearAlloc call on this thread, let the
	// bookkeeping fallback (bookAlloc) handle it instead of recursing.
	if (gLinBusyDepth != 0) return nullptr;
	LinearGuard guard;
	// Keep some linear space for GPU mesh/texture uploads.
	void* base = nullptr;
	if (linearSpaceFree() >= sz + sizeof(LinAllocHdr) + 256u * 1024u)
		base = linearAlloc(sz + sizeof(LinAllocHdr));
	if (!base) return nullptr;
	auto* h = static_cast<LinAllocHdr*>(base);
	h->magic = kLinAllocMagic;
	h->size  = uint32_t(sz);
	h->site  = 0xFFFFFFFFu;
	return static_cast<uint8_t*>(base) + sizeof(LinAllocHdr);
}
inline uint8_t* linBaseOf(void* p) {
	return static_cast<uint8_t*>(p) - sizeof(LinAllocHdr);
}
inline bool isOurLinearPtr(void* p) {
	if (!isLinearPtr(p)) return false;
	auto* h = reinterpret_cast<LinAllocHdr*>(linBaseOf(p));
	return h->magic == kLinAllocMagic;
}
void* portAlloc(std::size_t sz, void* pc) {
	if (sz == 0) sz = 1;
	void* p = __real_malloc(sz);
	if (!p) p = tinyAlloc(sz);
	if (!p && gLinBusyDepth != 0 && sz <= kBookPayload) p = bookAlloc(sz);
	if (!p) p = midAlloc(sz);
	if (!p) {
		p = linAllocRaw(sz);
		if (p) reinterpret_cast<LinAllocHdr*>(linBaseOf(p))->site = noteLinFallback(pc, sz);
	}
	if (!p && !gLinBusyDepth) {
		ogLog3ds("alloc: fail size=%u pc=%08x lin=%u mid=%u/%u tiny=%u/%u book=%u/%u m32=%u/%u",
		         unsigned(sz), unsigned(reinterpret_cast<uintptr_t>(pc)), unsigned(linearSpaceFree()),
		         unsigned(gMidUsed), unsigned(kMidPoolBytes), unsigned(gTinyUsed), unsigned(kTinyPoolBytes),
		         unsigned(gBookUsed), unsigned(sizeof(gBookPool)),
		         unsigned(gOgMem32Blocks), unsigned(gOgMem32Bytes));
	}
	return p;
}
}

// The console caps the ordinary heap at 96 MiB (OS_HEAP_AREA_END - OS_HEAP_AREA_BEGIN).
// OpenGothic needs a little more than that; the rest of FCRAM is the linear heap.
// Route failed malloc-family calls there too, not just operator new: SignalStorage,
// Pixmap and Mem32 allocate with malloc/realloc directly and throw std::bad_alloc.
extern "C" void* __wrap_malloc(std::size_t sz) {
	return portAlloc(sz, __builtin_return_address(0));
}
extern "C" void* __wrap_calloc(std::size_t n, std::size_t sz) {
	if (n != 0 && sz > std::size_t(-1) / n) return nullptr;
	const std::size_t total = n * sz;
	const std::size_t cn = n ? n : 1, cs = sz ? sz : 1;
	void* p = __real_calloc(cn, cs);
	if (!p) {
		const std::size_t need = total ? total : 1;
		if (need <= kTinyMax) {
			p = tinyAlloc(need);
			if (p) std::memset(p, 0, need);
		}
		if (!p && gLinBusyDepth != 0 && need <= kBookPayload) {
			p = bookAlloc(need);
			if (p) std::memset(p, 0, need);
		}
		if (!p) {
			p = midAlloc(need);
			if (p) std::memset(p, 0, need);
		}
		if (!p) {
			p = linAllocRaw(need);
			if (p) {
				std::memset(p, 0, need);
				reinterpret_cast<LinAllocHdr*>(linBaseOf(p))->site =
				    noteLinFallback(__builtin_return_address(0), total);
			}
		}
		if (!p && !gLinBusyDepth) {
			ogLog3ds("alloc: calloc fail size=%u pc=%08x lin=%u mid=%u/%u tiny=%u/%u book=%u/%u m32=%u/%u",
			         unsigned(need), unsigned(reinterpret_cast<uintptr_t>(__builtin_return_address(0))),
			         unsigned(linearSpaceFree()), unsigned(gMidUsed), unsigned(kMidPoolBytes),
			         unsigned(gTinyUsed), unsigned(kTinyPoolBytes), unsigned(gBookUsed),
			         unsigned(sizeof(gBookPool)), unsigned(gOgMem32Blocks), unsigned(gOgMem32Bytes));
		}
	}
	return p;
}
extern "C" void __wrap_free(void* p) {
	if (!p) return;
	if (isOurLinearPtr(p)) {
		auto* h = reinterpret_cast<LinAllocHdr*>(linBaseOf(p));
		const uint32_t site = h->site;
		const std::size_t sz = h->size;
		h->magic = 0;
		releaseLinSite(site, sz);
		linearFree(h);
		return;
	}
	if (isBookPtr(p)) { bookFree(p); return; }
	if (isMidPtr(p)) { midFree(p); return; }
	if (isTinyPtr(p)) { tinyFree(p); return; }
	__real_free(p);
}
extern "C" void* __wrap_realloc(void* p, std::size_t sz) {
	if (!p) return __wrap_malloc(sz);
	if (sz == 0) { __wrap_free(p); return nullptr; }
	if (isOurLinearPtr(p) || isTinyPtr(p) || isMidPtr(p) || isBookPtr(p)) {
		const std::size_t old = isOurLinearPtr(p)
		    ? reinterpret_cast<LinAllocHdr*>(linBaseOf(p))->size
		    : (isBookPtr(p) ? bookSize(p) : (isMidPtr(p) ? midSize(p) : tinySize(p)));
		void* np = __wrap_malloc(sz);
		if (!np) return nullptr;
		std::memcpy(np, p, old < sz ? old : sz);
		__wrap_free(p);
		return np;
	}
	void* np = __real_realloc(p, sz);
	if (np) return np;
	const std::size_t old = __real_malloc_usable_size(p);
	np = __wrap_malloc(sz);
	if (!np) return nullptr;
	if (old) std::memcpy(np, p, old < sz ? old : sz);
	__real_free(p);
	return np;
}
extern "C" std::size_t __wrap_malloc_usable_size(void* p) {
	if (!p) return 0;
	if (isOurLinearPtr(p)) return reinterpret_cast<LinAllocHdr*>(linBaseOf(p))->size;
	if (isBookPtr(p)) return bookSize(p);
	if (isMidPtr(p)) return midSize(p);
	if (isTinyPtr(p)) return tinySize(p);
	return __real_malloc_usable_size(p);
}
extern "C" void* __real_linearAlloc(std::size_t);
extern "C" void* __real_linearMemAlign(std::size_t, std::size_t);
extern "C" void __real_linearFree(void*);
extern "C" u32 __real_linearSpaceFree();
extern "C" std::size_t __real_linearGetSize(void*);
extern "C" void* __wrap_linearAlloc(std::size_t sz) {
	LinearGuard guard;
	return __real_linearAlloc(sz);
}
extern "C" void* __wrap_linearMemAlign(std::size_t sz, std::size_t alignment) {
	LinearGuard guard;
	return __real_linearMemAlign(sz, alignment);
}
extern "C" void __wrap_linearFree(void* ptr) {
	LinearGuard guard;
	__real_linearFree(ptr);
}
extern "C" u32 __wrap_linearSpaceFree() {
	LinearGuard guard;
	return __real_linearSpaceFree();
}
extern "C" std::size_t __wrap_linearGetSize(void* ptr) {
	LinearGuard guard;
	return __real_linearGetSize(ptr);
}
void* operator new(std::size_t sz) {
	void* p = portAlloc(sz ? sz : 1, __builtin_return_address(0));
	if (!p) {
		ogLog3ds("alloc: new fail size=%u lin=%u mid=%u/%u book=%u/%u",
		         unsigned(sz), unsigned(linearSpaceFree()), unsigned(gMidUsed), unsigned(kMidPoolBytes),
		         unsigned(gBookUsed), unsigned(sizeof(gBookPool)));
		throw std::bad_alloc();
	}
	return p;
}
void* operator new[](std::size_t sz) { return operator new(sz); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
#endif

#ifdef __3DS__
extern "C" {
extern double gOgDynRayMs, gOgDynCamRayMs, gOgDynRayCacheMs, gOgDynRayVobMs;
extern uint64_t gOgColCandCount, gOgColRayCalls;
extern uint64_t gOgColSubBuilt, gOgColSubUsed, gOgColTriTests, gOgColSubBytes;
extern uint64_t gOgColCapTris, gOgColDownTris, gOgColCapLoop, gOgColCapBlobs;
extern double gOgVobQGatherMs, gOgVobQStaticMs, gOgVobQDynMs, gOgVobQRebuildMs, gOgVobQLoopMs, gOgVobQKindMs;
extern uint64_t gOgVobQCalls, gOgVobQRebuilds, gOgVobQCells;
extern uint64_t gOgColCapCand;
extern double gOgColCacheCapMs, gOgColVobCapMs, gOgColRayDownCacheMs, gOgColRayDownVobMs, gOgColRayDownObjMs;
extern uint64_t gOgVobSubBuilt, gOgVobSubUsed, gOgVobSubBytes, gOgKindTriTests, gOgVobCand, gOgVobInst;
extern uint32_t gOgDynRayCalls, gOgDynCamRayCalls;
}
#endif

namespace PortEngine {

namespace {
float wrapDeg(float a) {
	while (a > 180.0f) a -= 360.0f;
	while (a < -180.0f) a += 360.0f;
	return a;
}
}

void ogDiag(const char* fmt, ...) {
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	std::vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
#ifdef __3DS__
	ogLog3ds("%s", buf);
#else
	if (std::getenv("G3DS_OG_DIAG") != nullptr) std::fprintf(stderr, "[ogdiag] %s\n", buf);
#endif
}

void ogDiagMem(const char* tag) {
#ifdef __3DS__
	const struct mallinfo mi = mallinfo();
	const char* brk = static_cast<const char*>(sbrk(0));
	// The sound loader can recycle these nodes during a diagnostic dump.
	// Snapshot each pool separately and release both locks before logging.
	uint32_t tinyFree = 0, midFreeCount = 0;
	std::size_t tinyUsed, midUsed;
	{
		TinyGuard guard;
		tinyUsed = gTinyUsed;
		for (auto* h : gTinyFree) for (; h != nullptr; h = h->nextFree) ++tinyFree;
	}
	{
		MidGuard guard;
		midUsed = gMidUsed;
		for (auto* h : gMidFree) for (; h != nullptr; h = h->nextFree) ++midFreeCount;
	}
	ogDiag("mem %-24s arena=%u used=%u free=%u heap=%u brk=%u lin=%u/%u ord=%u fb=%u/%u/%u/%u/%u/%u live=%u tiny=%u/%u/%u mid=%u/%u/%u m32=%u/%u",
	       tag, unsigned(mi.arena), unsigned(mi.uordblks), unsigned(mi.fordblks),
	       unsigned(fake_heap_end - fake_heap_start), unsigned(brk - fake_heap_start),
	       unsigned(linearSpaceFree()), unsigned(__ctru_linear_heap_size), unsigned(mi.ordblks),
	       unsigned(gLinFbCount.load(std::memory_order_relaxed)),
	       unsigned(gLinFbBytes.load(std::memory_order_relaxed)),
	       unsigned(gLinFbMax.load(std::memory_order_relaxed)),
	       unsigned(gLinFbSmall.load(std::memory_order_relaxed)),
	       unsigned(gLinFbMid.load(std::memory_order_relaxed)),
	       unsigned(gLinFbLarge.load(std::memory_order_relaxed)),
	       unsigned(gLinFbLive.load(std::memory_order_relaxed)),
	       unsigned(tinyUsed), unsigned(tinyFree), unsigned(kTinyPoolBytes),
	       unsigned(midUsed), unsigned(midFreeCount), unsigned(kMidPoolBytes),
	       unsigned(gOgMem32Blocks), unsigned(gOgMem32Bytes));
	if (std::strcmp(tag, "npc") == 0 ||
	    std::strcmp(tag, "session after initScripts") == 0 ||
	    std::strcmp(tag, "session done") == 0)
		dumpFbSites();
	if (std::strcmp(tag, "main frame") == 0) {
		static int mainFrameDumps = 0;
		if (mainFrameDumps < 3) {
			++mainFrameDumps;
			dumpFbSites();
		}
	}
	if (std::strcmp(tag, "periodic") == 0)
		dumpFbSites();
#else
	(void)tag;
#endif
}

struct OpenGothicRuntime::Impl {
	std::string tempDir;
	bool ownsTempDir = false;
	std::string root;

	std::vector<std::string> ownedArgs;
	std::vector<const char*> argv;
	std::unique_ptr<CommandLine> cmd;

	Tempest::Device* device = nullptr;
	std::unique_ptr<Resources> resources;
	// OpenGothic's world/material registry asks Shaders for pipeline
	// descriptors while loading meshes. We keep the registry alive, but never
	// instantiate or run OpenGothic's Renderer: presentation is done by the
	// port's own renderer (og_presenter.cpp).
	std::unique_ptr<Shaders> shaders;
	std::unique_ptr<Gothic> gothic;
	std::unique_ptr<GameMusic> music;
	std::unique_ptr<KeyCodec> keyCodec;
	std::unique_ptr<InventoryMenu> inventory;
	std::unique_ptr<DialogMenu> dialogs;
	std::unique_ptr<PlayerControl> playerControl;
	std::unique_ptr<PortUi> portUi;
	bool actionSwallowed = false;

	OpenGothicPresenter presenter;
	std::unique_ptr<LegacyScene> legacy;
	std::string legacyPak;
	std::string collisionDir;
	bool legacyWanted = true;
	g3::Settings settings;
	g3::Menu menu;
	g3::Ui ui;
#ifdef __3DS__
	LegacyFrameSnapshot renderFrames[2];
	g3::Ui renderUi[2];
	Thread renderThread = nullptr;
	std::mutex renderMutex;
	std::condition_variable renderCv;
	bool renderThreadRunning = false;
	bool renderQuit = false;
	bool renderReady = false;
	int  renderPendingIdx = 0;
	uint64_t renderPendingSeq = 0;
	uint8_t renderPendingFrameId = 0;
	uint64_t renderSeq = 0;
	uint64_t renderDone = 0;
	bool renderFailed = false;
	float renderLastFrameMs = 0.f;
	uint32_t renderLegacyLogFrames = 0;
	bool parallelProbeDone = false;
	bool parallelSupported = false;
	struct CoreProbe {
		volatile uint32_t ready = 0, go = 0, done = 0;
		uint64_t t0 = 0, t1 = 0;
	};
	static void coreProbeThread(void* arg) {
		CoreProbe* p = static_cast<CoreProbe*>(arg);
		__sync_synchronize();
		p->ready = 1;
		while (!p->go) svcSleepThread(1000);
		const uint64_t s = svcGetSystemTick();
		volatile uint32_t x = 1;
		for (uint32_t i = 0; i < 600000u; ++i)
			x = x * 1664525u + 1013904223u;
		(void)x;
		p->t1 = svcGetSystemTick() - s;
		__sync_synchronize();
		p->done = 1;
	}
	bool probeParallelCores() {
		CoreProbe p;
		bool isNew = false;
		const Result aptRes = APT_CheckNew3DS(&isNew);
		Thread th = threadCreate(&Impl::coreProbeThread, &p, 0x4000, 0x30, 2, false);
		if (th == nullptr) {
			ogDiag("render: core probe threadCreate(core2) failed (new3ds=%d apt=%08x); staying synchronous",
			       isNew ? 1 : 0, unsigned(aptRes));
			return false;
		}
		for (uint32_t i = 0; i < 100000u && !p.ready; ++i) svcSleepThread(1000);
		if (!p.ready) {
			threadJoin(th, U64_MAX);
			threadFree(th);
			ogDiag("render: core probe worker did not start; staying synchronous");
			return false;
		}
		__sync_synchronize();
		const uint64_t s = svcGetSystemTick();
		p.go = 1;
		__sync_synchronize();
		volatile uint32_t x = 1;
		for (uint32_t i = 0; i < 600000u; ++i)
			x = x * 1664525u + 1013904223u;
		(void)x;
		const uint64_t mainDur = svcGetSystemTick() - s;
		for (uint32_t i = 0; i < 2000000u && !p.done; ++i) svcSleepThread(1000);
		const uint64_t total = svcGetSystemTick() - s;
		threadJoin(th, U64_MAX);
		threadFree(th);
		const bool ok = p.done && mainDur > 0 && total * 10 < mainDur * 16;
		ogDiag("render: core probe main=%.2fms worker=%.2fms total=%.2fms parallel=%d",
		       double(mainDur) / 268000.0, double(p.t1) / 268000.0, double(total) / 268000.0, ok ? 1 : 0);
		return ok;
	}
#endif
	bool menuOpen = false;
	std::string settingsPath;
	std::string saveDir;
	std::string menuMessage;

	uint32_t width = 400, height = 240;
	float fpsElapsed = 0, displayedFps = 0;
	unsigned fpsFrames = 0;
	bool active = false;
	uint32_t prevButtons = 0;
	// Legacy-style control state (see tick): synthetic key presses for the
	// D-pad combos, analog axes held as OpenGothic actions and the ZR target lock.
	bool synthAction = false, synthLeft = false, synthRight = false, synthForward = false, synthBack = false;
	bool bowMageChord = false, parryChord = false, parrySynthAction = false;
	bool analogFwd = false, analogBack = false, analogStrafeL = false, analogStrafeR = false;
	Npc* lockedTarget = nullptr;
	const World* lockWorld = nullptr;
	bool targetFlickArmed = true;
	bool pendingFocusToggle = false;
	float lookIdle = 10.0f;
	std::string cachedWorld;
	uint32_t cachedNpcs = 0;
	bool cachedHero = false;

	void clearControlState() {
		synthAction = synthLeft = synthRight = synthForward = synthBack = false;
		bowMageChord = parryChord = parrySynthAction = false;
		analogFwd = analogBack = analogStrafeL = analogStrafeR = false;
		lockedTarget = nullptr;
		lockWorld = nullptr;
		targetFlickArmed = true;
		pendingFocusToggle = false;
		lookIdle = 10.0f;
	}

	void cycleWeapon(Gothic& g) {
		if (!playerControl) return;
		Npc* pl = g.player();
		if (pl == nullptr) return;
		struct Choice { int kind; int slot; };
		Choice list[10];
		int n = 0;
		if (pl->currentMeleeWeapon() != nullptr) list[n++] = {0, 0};
		if (pl->currentRangedWeapon() != nullptr) list[n++] = {1, 0};
		for (int i = 0; i < 8; ++i)
			if (pl->inventory().currentSpell(uint8_t(i)) != nullptr) list[n++] = {2, i};
		const WeaponState ws = pl->weaponState();
		if (n == 0) {
			// Legacy: no arms - empty hands alone take out the fists.
			if (ws == WeaponState::NoWeapon) {
				playerControl->onKeyPressed(KeyCodec::WeaponMele, Tempest::KeyEvent::K_NoKey, KeyCodec::Mapping::Primary);
				playerControl->onKeyReleased(KeyCodec::WeaponMele, KeyCodec::Mapping::Primary);
			}
			return;
		}
		int cur = -1;
		if (ws == WeaponState::W1H || ws == WeaponState::W2H) {
			for (int k = 0; k < n; ++k) if (list[k].kind == 0) { cur = k; break; }
		} else if (ws == WeaponState::Bow || ws == WeaponState::CBow) {
			for (int k = 0; k < n; ++k) if (list[k].kind == 1) { cur = k; break; }
		} else if (ws == WeaponState::Mage) {
			const uint8_t s = pl->inventory().currentSpellSlot();
			if (s >= 3 && s <= 10)
				for (int k = 0; k < n; ++k)
					if (list[k].kind == 2 && list[k].slot == int(s) - 3) { cur = k; break; }
		}
		const int next = cur < 0 ? 0 : (n > 1 ? (cur + 1) % n : -1);
		if (next < 0) return;
		const Choice& c = list[next];
		KeyCodec::Action act = KeyCodec::WeaponMele;
		if (c.kind == 1) act = KeyCodec::WeaponBow;
		else if (c.kind == 2) act = KeyCodec::Action(int(KeyCodec::WeaponMage3) + c.slot);
		// OpenGothic treats WeaponMele while the fists are up as "put away".
		// Close the fists first so the melee weapon is actually drawn.
		if (c.kind == 0 && ws == WeaponState::Fist) pl->closeWeapon(true);
		playerControl->onKeyPressed(act, Tempest::KeyEvent::K_NoKey, KeyCodec::Mapping::Primary);
		playerControl->onKeyReleased(act, KeyCodec::Mapping::Primary);
	}

	void stepSpell(Gothic& g, int dir) {
		if (!playerControl) return;
		Npc* pl = g.player();
		if (pl == nullptr) return;
		uint8_t slots[8];
		int n = 0;
		for (uint8_t i = 0; i < 8; ++i)
			if (pl->inventory().currentSpell(i) != nullptr) slots[n++] = i;
		if (n == 0) return;
		const uint8_t s = pl->inventory().currentSpellSlot();
		int cur = -1;
		if (s >= 3 && s <= 10)
			for (int k = 0; k < n; ++k) if (slots[k] == uint8_t(s) - 3) cur = k;
		int next = cur < 0 ? (dir > 0 ? 0 : n - 1) : cur + (dir > 0 ? 1 : -1);
		if (next < 0) next += n;
		if (next >= n) next -= n;
		if (next == cur) return;
		const KeyCodec::Action act = KeyCodec::Action(int(KeyCodec::WeaponMage3) + slots[next]);
		playerControl->onKeyPressed(act, Tempest::KeyEvent::K_NoKey, KeyCodec::Mapping::Primary);
		playerControl->onKeyReleased(act, KeyCodec::Mapping::Primary);
	}

	Npc* pickTarget(World* w, Npc* pl, Npc* except = nullptr) {
		if (!w || !pl) return nullptr;
		const Tempest::Vec3 p0 = pl->position();
		const float facing = pl->rotation();
		constexpr float kMaxDist = 1500.0f;
		for (int pass = 0; pass < 2; ++pass) {
			const bool wantEnemy = (pass == 0);
			Npc* best = nullptr;
			float bestScore = 1e9f;
			const uint32_t count = w->npcCount();
			for (uint32_t i = 0; i < count; ++i) {
				Npc* n = w->npcById(i);
				if (n == nullptr || n == pl || n == except || n->isPlayer() || n->isDown()) continue;
				if (pl->isEnemy(*n) != wantEnemy) continue;
				const Tempest::Vec3 d = n->position() - p0;
				if (std::fabs(d.y) > 300.0f) continue;
				const float dist2 = d.x * d.x + d.z * d.z;
				if (dist2 > kMaxDist * kMaxDist) continue;
				const float angle = std::atan2(d.z, d.x) * 57.2957795f;
				const float da = std::fabs(wrapDeg(angle - facing));
				if (da > 60.0f) continue;
				const float score = da + std::sqrt(dist2) * 0.02f;
				if (score < bestScore) { bestScore = score; best = n; }
			}
			if (best != nullptr) return best;
		}
		return nullptr;
	}

	void switchTarget(World* w, Camera* cam, Npc* pl, int dir) {
		if (!w || !lockedTarget || !cam || !pl) return;
		// Pick the nearest target on the requested side of the screen, as
		// Legacy's pickTarget does for a C-stick flick.
		Tempest::Matrix4x4 vp = cam->viewProj();
		Tempest::Vec3 basePos = lockedTarget->centerPosition();
		vp.project(basePos);
		const Tempest::Vec3 p0 = pl->position();
		Npc* best = nullptr;
		float bestScore = 1e9f;
		const uint32_t count = w->npcCount();
		for (uint32_t i = 0; i < count; ++i) {
			Npc* n = w->npcById(i);
			if (n == nullptr || n == pl || n == lockedTarget || n->isPlayer() || n->isDown()) continue;
			const Tempest::Vec3 d = n->position() - p0;
			const float dist2 = d.x * d.x + d.y * d.y + d.z * d.z;
			if (dist2 > 2500.0f * 2500.0f) continue;
			Tempest::Vec3 sp = n->centerPosition();
			vp.project(sp);
			if (sp.z <= 0.0f || std::fabs(sp.x) > 1.0f || std::fabs(sp.y) > 1.0f) continue;
			const float side = sp.x - basePos.x;
			if (dir > 0 ? side <= 0.0f : side >= 0.0f) continue;
			const float score = std::fabs(side) + std::sqrt(dist2) * 0.00001f;
			if (score < bestScore) { bestScore = score; best = n; }
		}
		if (best != nullptr) lockedTarget = best;
	}

	void toggleTargetLock(Gothic& g) {
		Npc* pl = g.player();
		World* w = g.world();
		if (pl == nullptr || w == nullptr) { lockedTarget = nullptr; return; }
		if (lockedTarget != nullptr) { lockedTarget = nullptr; return; }
		if (pl->weaponState() == WeaponState::NoWeapon || pl->isDown()) return;
		Npc* target = pickTarget(w, pl);
		if (target == nullptr) {
			Focus f = playerControl ? playerControl->focus() : Focus{};
			if (f.npc != nullptr && f.npc != pl && !f.npc->isDown()) {
				const Tempest::Vec3 d = f.npc->position() - pl->position();
				if (d.x * d.x + d.y * d.y + d.z * d.z <= 2500.0f * 2500.0f) target = f.npc;
			}
		}
		if (target != nullptr) {
			lockedTarget = target;
			targetFlickArmed = true;
			pl->setTarget(lockedTarget);
		}
	}

	void updateTargetLock(Gothic& g, const OpenGothicInput& in, uint64_t dt) {
		Npc* pl = g.player();
		World* w = g.world();
		if (pl == nullptr || w == nullptr || pl->isDown()) { lockedTarget = nullptr; return; }
		if (lockWorld != w) { lockWorld = w; lockedTarget = nullptr; targetFlickArmed = true; }
		if (lockedTarget != nullptr) {
			bool valid = !lockedTarget->isDown() && pl->weaponState() != WeaponState::NoWeapon;
			if (valid) {
				const Tempest::Vec3 d = lockedTarget->position() - pl->position();
				valid = d.x * d.x + d.y * d.y + d.z * d.z <= 2500.0f * 2500.0f;
			}
			if (!valid) lockedTarget = nullptr;
		}
		if (lockedTarget == nullptr) return;
		if (targetFlickArmed && std::fabs(in.lookX) > 0.7f) {
			switchTarget(w, g.camera(), pl, in.lookX > 0.0f ? 1 : -1);
			targetFlickArmed = false;
		} else if (std::fabs(in.lookX) < 0.3f) {
			targetFlickArmed = true;
		}
		if (lockedTarget != nullptr) {
			pl->setTarget(lockedTarget);
			const Tempest::Vec3 d = lockedTarget->position() - pl->position();
			if (!pl->isAttackAnim())
				pl->rotateTo(d.x, d.z, 360.0f, AnimationSolver::TurnType::Std, dt);
		}
	}
#ifdef __3DS__
	std::vector<uint8_t> npcAnimVisible;
	std::vector<uint32_t> npcAnimSeen, npcAnimPrev;
	uint32_t npcAnimGen = 0;
	const World* npcAnimWorld = nullptr;
	std::vector<Interactive*> animatedInteractives;
	std::vector<Interactive*> interAnimCand;
	const World* animWorld = nullptr;
	int   interCellX = 0x7fffffff, interCellZ = 0x7fffffff;
	float interCellLim = -1.0f;

	void updateAnimations3ds(Gothic& gothic, uint64_t dt) {
		World* w = gothic.world();
		if (w == nullptr) return;
		const Camera* cam = gothic.camera();
		if (cam == nullptr) { gothic.updateAnimation(dt); return; }
		const Tempest::Matrix4x4 vpM = cam->viewProj();
		g3::Mat4 vpCol {};
		std::memcpy(vpCol.m, vpM.data(), sizeof(vpCol.m));
		const g3::Frustum fr = g3::frustumFromViewProj(vpCol);
		float plen[6];
		for (int p = 0; p < 6; ++p) {
			const float* pl = fr.p[p];
			plen[p] = std::sqrt(pl[0] * pl[0] + pl[1] * pl[1] + pl[2] * pl[2]);
			if (plen[p] < 1e-12f) plen[p] = 1.0f;
		}
		auto sphereVisible = [&](const Tempest::Vec3& pos, float r) -> bool {
			for (int p = 0; p < 6; ++p) {
				const float* pl = fr.p[p];
				if (pl[0] * pos.x + pl[1] * pos.y + pl[2] * pos.z + pl[3] < -r * plen[p]) return false;
			}
			return true;
		};
		const Tempest::Vec3 eye = cam->originLwc();
		const uint32_t npcCount = w->npcCount();
		if (npcAnimWorld != w) {
			npcAnimWorld = w;
			npcAnimVisible.clear();
			npcAnimSeen.clear();
			npcAnimPrev.clear();
		}
		if (npcAnimVisible.size() != npcCount) {
			npcAnimVisible.assign(npcCount, 0);
			npcAnimSeen.assign(npcCount, 0);
			npcAnimPrev.clear();
		}
		const float npcLim = settings.npcRangeCm() + 350.0f;
		const float npcLim2 = npcLim * npcLim;
		const double an0 = g3::sys::timeMs();
		uint32_t anInRange = 0, anVis = 0;
		auto visitNpc = [&](uint32_t i) {
			Npc* npc = w->npcById(i);
			if (npc == nullptr) return;
			const bool hero = npc->isPlayer();
			const Tempest::Vec3 pos = npc->position();
			const float dx = pos.x - eye.x, dy = pos.y - eye.y, dz = pos.z - eye.z;
			const float d2 = dx * dx + dy * dy + dz * dz;
			const bool inRange = hero || (d2 <= npcLim2);
			const bool was = npcAnimVisible[i] != 0;
			if (!inRange) {
				// Legacy draws distant characters from the baked world/legacy
				// models; drop their per-bone sampling buffers until they come
				// back into range.
				if (was) {
					npcAnimVisible[i] = 0;
					npc->releaseLegacyPoseSamples();
				}
				return;
			}
			++anInRange;
			const bool near = hero || cam->isCutscene() || sphereVisible(pos, 250.0f);
			npcAnimVisible[i] = 1; // keeps samples while in range but outside the view
			if (!near) return;
			++anVis;
			npc->updateAnimation(dt, !was);
		};
		bool useCand = false;
		if (Npc* pl = w->player()) {
			const Tempest::Vec3 pp = pl->position();
			const float px = eye.x - pp.x, py = eye.y - pp.y, pz = eye.z - pp.z;
			if (!cam->isCutscene() && px * px + py * py + pz * pz <= 1400.0f * 1400.0f) {
				const auto& cand = w->animNpcCandidates();
				useCand = (cand.empty() && npcCount != 0) ? false : true;
				uint32_t prev = 0;
				bool first = true;
				for (uint32_t idx : cand) {
					if (idx >= npcCount || (!first && idx <= prev)) { useCand = false; break; }
					prev = idx;
					first = false;
				}
			}
		}
		if (useCand) {
			if (++npcAnimGen == 0) {
				std::fill(npcAnimSeen.begin(), npcAnimSeen.end(), 0);
				npcAnimGen = 1;
			}
			const auto& cand = w->animNpcCandidates();
			for (uint32_t idx : cand) {
				npcAnimSeen[idx] = npcAnimGen;
				visitNpc(idx);
			}
			for (uint32_t idx : npcAnimPrev) {
				if (idx >= npcCount || npcAnimSeen[idx] == npcAnimGen) continue;
				if (npcAnimVisible[idx] != 0) {
					npcAnimVisible[idx] = 0;
					if (Npc* npc = w->npcById(idx))
						npc->releaseLegacyPoseSamples();
				}
			}
			npcAnimPrev.clear();
			for (uint32_t idx : cand)
				if (npcAnimVisible[idx] != 0) npcAnimPrev.push_back(idx);
		} else {
			npcAnimPrev.clear();
			for (uint32_t i = 0; i < npcCount; ++i)
				visitNpc(i);
			for (uint32_t i = 0; i < npcCount; ++i)
				if (npcAnimVisible[i] != 0) npcAnimPrev.push_back(i);
		}
		const double an1 = g3::sys::timeMs();
		if (animWorld != w) {
			animWorld = w;
			animatedInteractives.clear();
			for (uint32_t i = 0;; ++i) {
				Interactive* it = w->mobsiById(i);
				if (it == nullptr) break;
				animatedInteractives.push_back(it);
			}
			interAnimCand.clear();
			interCellX = interCellZ = 0x7fffffff;
			interCellLim = -1.0f;
		}
		const float interLim = settings.drawMetres * 100.0f + 300.0f;
		const float interLim2 = interLim * interLim;
		const int cellX = int(std::floor(eye.x * (1.0f / 2000.0f)));
		const int cellZ = int(std::floor(eye.z * (1.0f / 2000.0f)));
		if (cellX != interCellX || cellZ != interCellZ || interLim != interCellLim) {
			interCellX = cellX; interCellZ = cellZ; interCellLim = interLim;
			const float ccx = (cellX + 0.5f) * 2000.0f, ccz = (cellZ + 0.5f) * 2000.0f;
			const float rr = interLim + 1500.0f, rr2 = rr * rr;
			interAnimCand.clear();
			for (Interactive* it : animatedInteractives) {
				if (it == nullptr) continue;
				const Tempest::Vec3 pos = it->position();
				const float dx = pos.x - ccx, dz = pos.z - ccz;
				if (dx * dx + dz * dz <= rr2)
					interAnimCand.push_back(it);
			}
		}
		uint32_t anInter = 0;
		for (Interactive* it : interAnimCand) {
			if (it == nullptr) continue;
			const Tempest::Vec3 pos = it->position();
			const float dx = pos.x - eye.x, dy = pos.y - eye.y, dz = pos.z - eye.z;
			const float d2 = dx * dx + dy * dy + dz * dz;
			if (d2 > interLim2 || !sphereVisible(pos, 250.0f)) continue;
			++anInter;
			it->updateAnimation(dt);
		}
		const double an2 = g3::sys::timeMs();
		static double accNpc = 0, accInter = 0;
		static uint32_t accN = 0, accInRange = 0, accVis = 0, accInterN = 0;
		accNpc += an1 - an0; accInter += an2 - an1;
		accInRange += anInRange; accVis += anVis; accInterN += anInter;
		if (++accN >= 60) {
			const double inv = 1.0 / double(accN);
			ogDiag("runtime.anim3ds n=%u npc=%.2f int=%.2f inRange=%.1f vis=%.1f inter=%.1f",
			       unsigned(accN), accNpc * inv, accInter * inv,
			       double(accInRange) * inv, double(accVis) * inv, double(accInterN) * inv);
			accNpc = accInter = 0; accN = accInRange = accVis = accInterN = 0;
		}
	}
#endif

	void refreshWorldInfo() {
		cachedWorld.clear();
		cachedNpcs = 0;
		cachedHero = false;
		if (!gothic) return;
		if (World* w = gothic->world()) {
			cachedWorld = std::string(w->name());
			cachedNpcs = w->npcCount();
		}
		cachedHero = gothic->player() != nullptr;
	}

	std::string slotPath(std::string_view slot) const {
		if (saveDir.empty() || slot.empty()) return {};
		for (size_t i = 0; i < slot.size(); ++i) {
			const char c = slot[i];
			if (c == '/' || c == '\\' || c == ':') return {};
		}
		if (slot.find("..") != std::string_view::npos) return {};
		return (std::filesystem::path(saveDir) / std::string(slot)).string();
	}

	void setLegacyPresenter(bool on) {
		PortEngine::setLegacyWorldEnabled(on);
		presenter.setLegacyWorld(on);
		presenter.setLegacyCharacters(on);
#ifdef __3DS__
		presenter.setLegacyVobs(on);
#else
		presenter.setLegacyVobs(false);
#endif
	}

	bool openLegacyForWorld(std::string_view worldName) {
#ifdef __3DS__
		stopRenderThread();
#endif
		if (legacy) {
			legacy->close();
			legacy.reset();
		}
		if (!legacyWanted || legacyPak.empty() || worldName.empty()) {
			setLegacyPresenter(false);
			return false;
		}
		auto leg = std::make_unique<LegacyScene>();
#ifdef __3DS__
		const bool legacyConsole = true;
#else
		const bool legacyConsole = false;
#endif
		if (leg->open(legacyPak.c_str(), worldName, settings, legacyConsole)) {
			legacy = std::move(leg);
			setLegacyPresenter(true);
			if (Camera* lc = gothic ? gothic->camera() : nullptr) {
				const Tempest::Vec3 le = lc->originLwc();
				legacy->preload(le.x, le.y, le.z);
			}
			OG_LOG("start: Legacy world ok world=%s", legacy->worldName().c_str());
			return true;
		}
		legacy.reset();
		setLegacyPresenter(false);
		OG_LOG("start: Legacy world open failed; using OpenGothic presenter");
		return false;
	}

	bool saveSlot(std::string_view slot, std::string_view name) {
		if (!active || !gothic) return false;
		GameSession* sess = gothic->gameSession();
		if (sess == nullptr || sess->world() == nullptr) return false;
		const std::string path = slotPath(slot);
		if (path.empty()) return false;
		std::error_code ec;
		std::filesystem::create_directories(saveDir, ec);
		const std::string tmp = path + ".tmp";
		// Release renderer caches and the Legacy preload before serializing:
		// the 3DS heap is very tight and a save needs transient memory; both
		// rebuild on the next frame.
#ifdef __3DS__
		stopRenderThread();
#endif
		presenter.reset();
#ifdef __3DS__
		g3::gfx::releaseDestroyed();
		const bool hadLegacy = (legacy != nullptr);
		const std::string legacyWorld = cachedWorld;
		if (legacy != nullptr) {
			legacy->close();
			legacy.reset();
			setLegacyPresenter(false);
		}
		if (sess->world() != nullptr && sess->world()->physic() != nullptr)
			sess->world()->physic()->releasePhysicsCaches();
#endif
		bool saved = false;
		PortEngine::ogDiagMem("save begin");
		try {
			{
				Tempest::WFile f(tmp);
				Serialize s(f);
				Tempest::Pixmap preview;
				sess->save(s, name, preview);
				f.flush();
			}
			std::filesystem::remove(path, ec);
			ec.clear();
			std::filesystem::rename(tmp, path, ec);
			if (ec) {
				OG_LOG("save: rename failed %s: %s", path.c_str(), ec.message().c_str());
				}
			else {
				saved = true;
				}
		} catch (const std::exception& e) {
			OG_LOG("save failed %s: %s", slot.data(), e.what());
			PortEngine::ogDiagMem("save fail");
			std::filesystem::remove(tmp, ec);
		} catch (...) {
			OG_LOG("save failed %s: unknown", slot.data());
			PortEngine::ogDiagMem("save fail");
			std::filesystem::remove(tmp, ec);
		}
#ifdef __3DS__
		if (hadLegacy)
			openLegacyForWorld(legacyWorld);
#endif
		if (!saved)
			return false;
		OG_LOG("save ok %s (%s)", slot.data(), path.c_str());
		return true;
	}

	bool loadSlot(std::string_view slot) {
		if (!active || !gothic) return false;
		const std::string path = slotPath(slot);
		std::error_code ec;
		if (path.empty() || !std::filesystem::exists(path, ec)) {
			OG_LOG("load missing %s", slot.data());
			return false;
		}
		// Validate the save header before releasing the current session.
		std::string loadedWorld;
		try {
			Tempest::RFile chk(path);
			Serialize cs(chk);
			SaveGameHeader hdr;
			cs.setEntry("header");
			cs.read(hdr);
			loadedWorld = hdr.world;
		} catch (const std::exception& e) {
			OG_LOG("load invalid %s: %s", slot.data(), e.what());
			return false;
		} catch (...) {
			OG_LOG("load invalid %s", slot.data());
			return false;
		}
#ifdef __3DS__
		stopRenderThread();
#endif
		presenter.reset();
		if (legacy) {
			legacy->close();
			legacy.reset();
		}
		setLegacyPresenter(false);
		const bool legacyPossible =
		    legacyWanted && !legacyPak.empty() && !loadedWorld.empty() && LegacyScene::probe(legacyPak.c_str(), loadedWorld);
		PortEngine::setLegacyWorldEnabled(legacyPossible);
		presenter.setLegacyWorld(legacyPossible);
#ifdef __3DS__
		npcAnimVisible.clear();
		animatedInteractives.clear();
		animWorld = nullptr;
#endif
		if (portUi) portUi->reset();
		if (inventory) inventory->onWorldChanged();
		if (dialogs) dialogs->onWorldChanged();
		if (playerControl) playerControl->clearInput();
		auto old = gothic->clearGame();
		old.reset();
#ifdef __3DS__
		Resources::unloadAll();
		g3::gfx::releaseDestroyed();
#endif
		try {
			Tempest::RFile file(path);
			Serialize fin(file);
			auto session = std::make_unique<GameSession>(fin);
			session->camera().setViewport(width, height);
			if (auto* script = session->script()) script->setUiSize(int(width), int(height));
			gothic->setGame(std::move(session));
		} catch (const std::exception& e) {
			OG_LOG("load failed %s: %s", slot.data(), e.what());
			setLegacyPresenter(false);
			return false;
		} catch (...) {
			OG_LOG("load failed %s: unknown", slot.data());
			setLegacyPresenter(false);
			return false;
		}
		if (legacyPossible) openLegacyForWorld(loadedWorld);
		if (portUi) portUi->reset();
		if (inventory) inventory->onWorldChanged();
		if (dialogs) dialogs->onWorldChanged();
		if (playerControl) playerControl->clearInput();
		clearControlState();
		refreshWorldInfo();
		menu.open(g3::Menu::PAGE_MAIN);
		menu.close();
		menuOpen = false;
		OG_LOG("load ok %s (%s) world=%s npcs=%u", slot.data(), path.c_str(),
		       cachedWorld.c_str(), unsigned(cachedNpcs));
		PortEngine::ogDiagMem("load complete");
		return true;
	}

	void onSaveGameSignal(std::string_view slot, std::string_view name) {
		saveSlot(slot, name);
	}
	void onLoadGameSignal(std::string_view slot) {
		loadSlot(slot);
	}

#ifdef __3DS__
	static void renderThreadTrampoline(void* arg) {
		static_cast<Impl*>(arg)->renderThreadMain();
	}

	bool startRenderThread() {
		std::lock_guard<std::mutex> lk(renderMutex);
		if (renderThreadRunning) return true;
		renderQuit = false;
		renderReady = false;
		renderFailed = false;
		renderSeq = 0;
		renderDone = 0;
		renderThread = threadCreate(&Impl::renderThreadTrampoline, this, 0x30000, 0x30, 2, false);
		if (renderThread == nullptr)
			renderThread = threadCreate(&Impl::renderThreadTrampoline, this, 0x30000, 0x30, -2, false);
		if (renderThread == nullptr) {
			ogDiag("render: render thread create failed; synchronous fallback");
			return false;
		}
		ogDiag("render: parallel render thread started");
		renderThreadRunning = true;
		return true;
	}

	void stopRenderThread() {
		Thread th = nullptr;
		{
			std::lock_guard<std::mutex> lk(renderMutex);
			if (!renderThreadRunning) return;
			renderQuit = true;
			renderCv.notify_all();
			th = renderThread;
			renderThread = nullptr;
		}
		if (th != nullptr) {
			threadJoin(th, U64_MAX);
			threadFree(th);
		}
		std::lock_guard<std::mutex> lk(renderMutex);
		renderThreadRunning = false;
		renderQuit = false;
		renderReady = false;
		renderFailed = false;
		renderSeq = 0;
		renderDone = 0;
	}

	void renderThreadMain() {
		for (;;) {
			int idx = 0;
			uint64_t seq = 0;
			uint8_t fid = 0;
			{
				std::unique_lock<std::mutex> lk(renderMutex);
				renderCv.wait(lk, [this] { return renderQuit || renderReady; });
				if (renderQuit) break;
				idx = renderPendingIdx;
				seq = renderPendingSeq;
				fid = renderPendingFrameId;
				renderReady = false;
			}
			const bool ok = renderFrameNow(renderFrames[idx], renderUi[idx], fid);
			{
				std::lock_guard<std::mutex> lk(renderMutex);
				if (!ok) renderFailed = true;
				renderDone = seq + 1;
				renderCv.notify_all();
			}
			if (!ok) break;
		}
	}

	bool renderFrameNow(LegacyFrameSnapshot& f, g3::Ui& ui, uint8_t frameId) {
		if (!legacy || !legacy->active()) return false;
		struct FrameApiGuard final {
			FrameApiGuard() { g3::gfx::apiLock(); }
			~FrameApiGuard() { g3::gfx::apiUnlock(); }
			} apiGuard;
		try {
			const double rpT0 = g3::sys::timeMs();
			const uint8_t fId = uint8_t(frameId % Resources::MaxFramesInFlight);
			Resources::resetRecycled(fId);
			const Tempest::Matrix4x4 view(f.view);
			const Tempest::Matrix4x4 proj(f.proj);
			const Tempest::Vec3 eye {f.eye[0], f.eye[1], f.eye[2]};
			const float drawCm = f.drawCm;
			const float hour = f.hour;
			const g3::Mat4 legacyView = PortEngine::legacyViewFromOpenGothic(view.data());
			const g3::Mat4 legacyVp = g3::mul(g3::perspectiveLH(f.fovY, float(width) / float(height), f.zNear, f.zFar), legacyView);

			g3::gfx::FrameDesc fd {};
			fd.view = legacyView;
			fd.eye = {eye.x, eye.y, eye.z};
			fd.fovY = f.fovY;
			fd.zNear = f.zNear;
			fd.zFar = f.zFar;
			fd.fogStart = drawCm * 0.2f;
			fd.fogEnd = drawCm;
			for (int i = 0; i < 3; ++i) {
				fd.fogColor[i] = f.fogColor[i];
				fd.clearColor[i] = f.clearColor[i];
				fd.dayLight[i] = f.dayLight[i];
			}
			g3::gfx::frameBegin(fd);
			double rpBegin = g3::sys::timeMs() - rpT0;

			legacy->update(f.eye, f.settings, f.nowMs);
			double rpUpd = g3::sys::timeMs() - rpT0 - rpBegin;
			const bool indoor = legacy->indoor();
			g3::gfx::setSunShadow((!indoor && f.settings.sunShadows) ? 0.75f : 0.0f);
			legacy->setWaterFrame(hour, f.settings.waterGlint(), indoor);
			double rpSky = 0, rpOpq = 0, rpChars = 0, rpObjs = 0, rpBlend = 0, rpUi = 0;
			if (!indoor) {
				const double rp2 = g3::sys::timeMs();
				g3::gfx::setPass(g3::gfx::PASS_SKY);
				legacy->drawSky(eye.x, eye.y, eye.z, fd.zFar * 0.5f, hour, f.nowMs);
				rpSky = g3::sys::timeMs() - rp2;
			}
			const double rp3 = g3::sys::timeMs();
			legacy->drawOpaque(legacyVp, eye.x, eye.y, eye.z, f.nowMs);
			const double rp4 = g3::sys::timeMs();
			rpOpq = rp4 - rp3;
			float charLight[3] = {1, 1, 1};
			if (!indoor) for (int k = 0; k < 3; ++k) charLight[k] = f.dayLight[k];
			legacy->drawCharacters(f, charLight, &eye.x, legacyVp, f.nowMs);
			const double rp5 = g3::sys::timeMs();
			rpChars = rp5 - rp4;
			legacy->drawObjects(f, charLight, &eye.x, legacyVp, f.nowMs);
			rpObjs = g3::sys::timeMs() - rp5;
			if (!f.showcaseVisual.empty()) {
				const float r[3] = {legacyView.at(0, 0), legacyView.at(0, 1), legacyView.at(0, 2)};
				const float u[3] = {legacyView.at(1, 0), legacyView.at(1, 1), legacyView.at(1, 2)};
				const float fr[3] = {legacyView.at(2, 0), legacyView.at(2, 1), legacyView.at(2, 2)};
				const float e[3] = {eye.x, eye.y, eye.z};
				legacy->drawItemShowcase(f.showcaseVisual, e, fr, r, u, fd.fovY, int(width), int(height),
				                         112, 392, 148, 222, 92, float(f.nowMs) * 0.0009f);
			}
			const double rpb0 = g3::sys::timeMs();
			legacy->drawBlended();
			rpBlend = g3::sys::timeMs() - rpb0;
			const double rpu0 = g3::sys::timeMs();
			if (ui.ready()) ui.replay();
			rpUi = g3::sys::timeMs() - rpu0;
			const double rpe0 = g3::sys::timeMs();
			g3::gfx::frameEnd();
			const double rpEnd = g3::sys::timeMs() - rpe0;
			const double total = g3::sys::timeMs() - rpT0;

			const LegacyStats ls = legacy->stats();
			RenderStats rs {};
			rs.visibilityClusters = ls.chunksTotal;
			rs.visibleClusters = ls.chunksDrawn;
			rs.sceneDrawCalls = ls.drawCalls;
			rs.sceneInstances = ls.chunksDrawn;
			rs.sceneTriangles = ls.triangles;
			PortEngine::setRenderStats(rs);
			if (++renderLegacyLogFrames <= 5) {
				ogDiag("legacy frame %u chunks=%u/%u drawn=%u draws=%u tris=%u blend=%u lod=%u far=%u res=%u coll=%u fail=%u chars=%u/%u keymiss=%u wait=%u vobs=%u",
				       unsigned(renderLegacyLogFrames), unsigned(ls.chunksLoaded), unsigned(ls.chunksTotal),
				       unsigned(ls.chunksDrawn), unsigned(ls.drawCalls), unsigned(ls.triangles),
				       unsigned(ls.blendedDrawCalls), unsigned(ls.lodChunks), unsigned(ls.farTriangles),
				       unsigned(ls.residentBytes), unsigned(ls.collisionBytes), unsigned(ls.loadFailures),
				       unsigned(ls.charDrawn), unsigned(ls.charCandidates), unsigned(ls.charKeyMiss),
				       unsigned(ls.charModelWait), unsigned(ls.vobDrawn));
			}
			{
				static double aB = 0, aU = 0, aS = 0, aO = 0, aC = 0, aJ = 0, aL = 0, aI = 0, aE = 0, aT = 0;
				static uint32_t aN = 0;
				aB += rpBegin; aU += rpUpd; aS += rpSky; aO += rpOpq; aC += rpChars;
				aJ += rpObjs; aL += rpBlend; aI += rpUi; aE += rpEnd; aT += total;
				if (++aN >= 60) {
					const double inv = 1.0 / double(aN);
					ogDiag("runtime.renderprof n=%u begin=%.2f upd=%.2f sky=%.2f opq=%.2f chars=%.2f objs=%.2f blend=%.2f ui=%.2f end=%.2f total=%.2f",
					       unsigned(aN), aB*inv, aU*inv, aS*inv, aO*inv, aC*inv, aJ*inv, aL*inv, aI*inv, aE*inv, aT*inv);
					aB = aU = aS = aO = aC = aJ = aL = aI = aE = aT = 0; aN = 0;
				}
			}
			const float frameMs = g3::gfx::frameStats().frameMs;
			std::lock_guard<std::mutex> lk(renderMutex);
			renderLastFrameMs = frameMs;
			return true;
		} catch (const std::exception& e) {
			ogDiag("runtime render exception: %s", e.what());
			return false;
		} catch (...) {
			ogDiag("runtime render exception: unknown");
			return false;
		}
	}

	void buildSnapshot(int idx, uint8_t frameId, Gothic& g, World& w, Camera& cam, GameSession& session) {
		LegacyFrameSnapshot& f = renderFrames[idx];
		f.settings = settings;
		const Tempest::Matrix4x4 view = cam.view();
		const Tempest::Matrix4x4 proj = cam.projective();
		std::memcpy(f.view, view.data(), sizeof(f.view));
		std::memcpy(f.proj, proj.data(), sizeof(f.proj));
		const Tempest::Vec3 eye = cam.originLwc();
		f.eye[0] = eye.x; f.eye[1] = eye.y; f.eye[2] = eye.z;
		f.drawCm = std::max(1000.0f, float(settings.drawMetres) * 100.0f);
		const float projY = proj.data()[5];
		f.fovY = projY > 1e-6f ? 2.0f * std::atan(1.0f / projY) : 1.0471976f;
		f.zNear = cam.zNear();
		f.zFar = f.drawCm + 2000.0f;
		const gtime gameTime = w.time();
		f.hour = float(gameTime.hour()) + float(gameTime.minute()) / 60.0f;
		const g3::SkyColors sky = g3::skyColorsAt(f.hour);
		const bool indoor = legacy && legacy->indoor();
		for (int i = 0; i < 3; ++i) {
			f.fogColor[i] = sky.horizon[i];
			f.clearColor[i] = sky.horizon[i];
			f.dayLight[i] = (legacy && !indoor) ? sky.light[i] : 1.0f;
		}
		f.nowMs = uint32_t(g3::sys::timeMs());
		f.menuOpen = menuOpen;
		f.showFps = settings.showFps != 0;
		if (settings.showFps) {
			float fm = 0.f;
			{ std::lock_guard<std::mutex> lk(renderMutex); fm = renderLastFrameMs; }
			if (fm > 0.f) {
				fpsElapsed += fm;
				++fpsFrames;
				if (fpsElapsed >= 500.f) {
					displayedFps = 1000.f * fpsFrames / fpsElapsed;
					fpsElapsed = 0.f;
					fpsFrames = 0;
				}
			}
		}
		f.displayedFps = displayedFps;
		f.status = cachedWorld.empty() ? "OpenGothic" : cachedWorld;
		f.menuMessage = menuMessage;
		f.showcaseVisual.clear();
		if (portUi) {
			std::string_view sv;
			if (portUi->showcaseVisual(sv)) f.showcaseVisual.assign(sv);
		}
		if (legacy) legacy->capture(w, f.eye, settings, f);
		g3::Ui& ui = renderUi[idx];
		if (ui.ready()) {
			ui.beginDeferred();
			if (menuOpen) {
				menu.draw(ui, settings, f.status.c_str(), menuMessage.empty() ? nullptr : menuMessage.c_str(), nullptr);
			} else {
				if (portUi) portUi->drawTop(ui, g);
				if (settings.showFps) {
					char line[64];
					std::snprintf(line, sizeof(line), "%.0f FPS", double(displayedFps));
					ui.text(6, 6, line, g3::ui::WHITE);
				}
			}
			ui.flush();
		}
		(void)frameId;
		(void)session;
	}

	bool renderAsync(uint8_t frameId) {
		if (!active || !gothic || !legacy || !legacy->active()) return false;
		Gothic& g = *gothic;
		const Gothic::LoadState load = g.checkLoading();
		if (load != Gothic::LoadState::Idle) return true;
		World* w = g.world();
		WorldView* wview = g.worldView();
		Camera* cam = g.camera();
		GameSession* session = g.gameSession();
		if (w == nullptr || wview == nullptr || cam == nullptr || session == nullptr) {
			ogDiag("runtime: missing scene world=%d view=%d camera=%d session=%d",
			       int(w != nullptr), int(wview != nullptr), int(cam != nullptr), int(session != nullptr));
			return false;
		}
		if (!renderThreadRunning) {
			if (!startRenderThread()) {
				buildSnapshot(0, frameId, g, *w, *cam, *session);
				return renderFrameNow(renderFrames[0], renderUi[0], frameId);
			}
		}
		uint64_t N = 0;
		{
			std::lock_guard<std::mutex> lk(renderMutex);
			if (renderFailed) return false;
			N = renderSeq;
		}
		const int idx = int(N & 1);
		buildSnapshot(idx, frameId, g, *w, *cam, *session);
		{
			std::unique_lock<std::mutex> lk(renderMutex);
			renderCv.wait(lk, [&] { return renderDone >= N || renderFailed; });
			if (renderFailed) return false;
			renderPendingIdx = idx;
			renderPendingSeq = N;
			renderPendingFrameId = frameId;
			renderReady = true;
			renderSeq = N + 1;
			renderCv.notify_all();
		}
		return true;
	}
#endif

	void resetObjects() {
#ifdef __3DS__
		stopRenderThread();
		renderUi[0].release();
		renderUi[1].release();
#endif
		presenter.reset();
		if (legacy) legacy->close();
		legacy.reset();
		PortEngine::setLegacyWorldEnabled(false);
		presenter.setLegacyWorld(false);
		presenter.setLegacyCharacters(false);
		presenter.setLegacyVobs(false);
#ifdef __3DS__
		npcAnimVisible.clear();
		animatedInteractives.clear();
		animWorld = nullptr;
#endif
		menuOpen = false;
		if (portUi && gothic) portUi->unbindGothic(*gothic);
		if (portUi) portUi->reset();
		ui.release();
		playerControl.reset();
		dialogs.reset();
		inventory.reset();
		keyCodec.reset();
		prevButtons = 0;
		actionSwallowed = false;
		clearControlState();
		// GameSession lives inside Gothic (Gothic::setGame): release it while
		// Gothic::instance is still valid (session/world destructors use it).
		music.reset();
		if (gothic) {
			gothic->onSaveGame.ubind(this, &Impl::onSaveGameSignal);
			gothic->onLoadGame.ubind(this, &Impl::onLoadGameSignal);
			gothic->clearGame();
		}
		gothic.reset();
		shaders.reset();
		resources.reset();
		cmd.reset();
		device = nullptr;
	}
};

OpenGothicRuntime::OpenGothicRuntime() : impl_(new Impl()) {}
OpenGothicRuntime::~OpenGothicRuntime() {
	stop();
	delete impl_;
}

bool OpenGothicRuntime::start(const OpenGothicConfig& cfg, std::string* error) {
	auto fail = [&](const std::string& msg) {
		OG_LOG("start fail: %s", msg.c_str());
		if (error) *error = msg;
		stop();
		return false;
	};
	if (impl_->active) stop();
#ifdef __3DS__
	impl_->stopRenderThread();
	impl_->renderUi[0].release();
	impl_->renderUi[1].release();
#endif
	impl_->presenter.reset();
	if (impl_->legacy) impl_->legacy->close();
	impl_->legacy.reset();
	impl_->legacyPak.clear();
	impl_->legacyWanted = cfg.legacyWorld;
	PortEngine::setLegacyWorldEnabled(false);
	impl_->presenter.setLegacyWorld(false);
	impl_->presenter.setLegacyCharacters(false);
	impl_->presenter.setLegacyVobs(false);
	impl_->ui.release();
	impl_->menu.close();
	impl_->menuOpen = false;
	impl_->menuMessage.clear();
	impl_->settings = g3::Settings {};
	impl_->settingsPath.clear();
	impl_->tempDir.clear();
	impl_->ownsTempDir = false;
	impl_->root.clear();
	impl_->ownedArgs.clear();
	impl_->argv.clear();
	impl_->cmd.reset();
	impl_->device = nullptr;
	impl_->resources.reset();
	impl_->shaders.reset();
	impl_->gothic.reset();
	impl_->music.reset();
	impl_->keyCodec.reset();
	impl_->inventory.reset();
	impl_->dialogs.reset();
	impl_->playerControl.reset();
	impl_->portUi.reset();
	impl_->actionSwallowed = false;
	impl_->prevButtons = 0;
	impl_->clearControlState();
	impl_->active = false;
	impl_->cachedWorld.clear();
	impl_->cachedNpcs = 0;
	impl_->cachedHero = false;
	impl_->width = std::max(1u, cfg.width);
	impl_->height = std::max(1u, cfg.height);
	impl_->settingsPath = cfg.settingsPath != nullptr ? cfg.settingsPath : "";
	impl_->saveDir.clear();
	if (!impl_->settingsPath.empty()) {
		impl_->saveDir = (std::filesystem::path(impl_->settingsPath).parent_path() / "saves" / "opengothic").string();
	} else {
		impl_->saveDir = "saves/opengothic";
	}
	if (!impl_->settingsPath.empty()) impl_->settings.load(impl_->settingsPath.c_str());
	impl_->settings.sanitize();
	if (impl_->legacy) impl_->legacy->applySettings(impl_->settings);
	impl_->collisionDir.clear();
	if (cfg.collisionDir != nullptr && *cfg.collisionDir) {
		impl_->collisionDir = cfg.collisionDir;
	} else if (cfg.legacyPakPath != nullptr && *cfg.legacyPakPath) {
		std::string p = cfg.legacyPakPath;
		const size_t sep = p.find_last_of("/\\");
		impl_->collisionDir = (sep == std::string::npos ? std::string(".") : p.substr(0, sep)) + "/collision";
	}
	PortEngine::setCollisionCacheDir(impl_->collisionDir.c_str());
	if (!impl_->collisionDir.empty()) OG_LOG("start: collision dir %s", impl_->collisionDir.c_str());
	g3::setLanguage(impl_->settings.language);
	OG_LOG("start: pak=%s vfsRoot=%s world=%s %ux%u",
	       cfg.pakPath ? cfg.pakPath : "(null)", cfg.vfsRoot ? cfg.vfsRoot : "(null)",
	       cfg.world ? cfg.world : "(default)", unsigned(impl_->width), unsigned(impl_->height));
#ifdef __3DS__
	Tempest::Log::setOutputCallback([](Tempest::Log::Mode, const char* text) { ogLog3ds("%s", text); });
#endif

	try {
		std::string root;
		if (cfg.pakPath != nullptr && *cfg.pakPath) {
			uint32_t vfsEntries = 0;
			if (!dataPakHasVfs(cfg.pakPath, &vfsEntries))
				return fail(std::string("data.pak has no OpenGothic vfs/ tree: ") + cfg.pakPath);
			// On a console the materialized tree is large (the original VDF
			// archives alone are >180 MB) and slow to write to SD. Keep it in a
			// persistent cache keyed by the pak table so later starts reuse it.
			const std::string fingerprint = dataPakFingerprint(cfg.pakPath);
			const bool useCache = cfg.tempParent != nullptr && *cfg.tempParent && !fingerprint.empty();
			if (useCache) {
				namespace fs = std::filesystem;
				const fs::path cacheDir = fs::path(cfg.tempParent) / ("g3og-" + fingerprint);
				const fs::path marker = cacheDir / ".ok";
				std::error_code ec;
				if (fs::exists(marker, ec) && !ec) {
					root = cacheDir.string();
					impl_->root = root;
					impl_->ownsTempDir = false;
					OG_LOG("start: vfs cache hit %s", root.c_str());
				} else {
					fs::remove_all(cacheDir, ec);
					ec.clear();
					fs::create_directories(cacheDir, ec);
					if (ec) return fail("cannot create VFS cache directory: " + ec.message());
					root = cacheDir.string();
					impl_->root = root;
					impl_->ownsTempDir = false;
					OG_LOG("start: vfs dir %s entries=%u (cache)", root.c_str(), unsigned(vfsEntries));
					PakVfsStats st;
					std::string err;
					if (!materializeDataPakVfs(cfg.pakPath, root, &st, &err)) return fail(err);
					OG_LOG("start: vfs materialized entries=%u bytes=%llu", unsigned(st.entries), (unsigned long long)st.bytes);
					if (!materializeBakedTextures(cfg.pakPath, root, &st, &err)) return fail(err);
					OG_LOG("start: textures entries=%u bytes=%llu", unsigned(st.entries), (unsigned long long)st.bytes);
					if (!materializeBakedScripts(cfg.pakPath, root, &st, &err)) return fail(err);
					OG_LOG("start: scripts entries=%u bytes=%llu", unsigned(st.entries), (unsigned long long)st.bytes);
					if (!materializeBakedModels(cfg.pakPath, root, &st, &err)) return fail(err);
					OG_LOG("start: models entries=%u bytes=%llu", unsigned(st.entries), (unsigned long long)st.bytes);
					if (!materializeBakedWorlds(cfg.pakPath, root, &st, &err)) return fail(err);
					OG_LOG("start: worlds entries=%u bytes=%llu", unsigned(st.entries), (unsigned long long)st.bytes);
					std::ofstream ok(marker, std::ios::binary | std::ios::trunc);
					ok << "g3og vfs cache\n";
					ok.close();
					if (!ok) return fail("cannot write VFS cache marker");
				}
			} else {
				impl_->tempDir = makeUniqueTempDir("vfs", cfg.tempParent);
				impl_->ownsTempDir = !impl_->tempDir.empty();
				root = impl_->tempDir;
				impl_->root = root;
				OG_LOG("start: vfs dir %s entries=%u", root.c_str(), unsigned(vfsEntries));
				PakVfsStats st;
				std::string err;
				if (!materializeDataPakVfs(cfg.pakPath, root, &st, &err)) return fail(err);
				OG_LOG("start: vfs materialized entries=%u bytes=%llu", unsigned(st.entries), (unsigned long long)st.bytes);
				if (!materializeBakedTextures(cfg.pakPath, root, &st, &err)) return fail(err);
				OG_LOG("start: textures entries=%u bytes=%llu", unsigned(st.entries), (unsigned long long)st.bytes);
				if (!materializeBakedScripts(cfg.pakPath, root, &st, &err)) return fail(err);
				OG_LOG("start: scripts entries=%u bytes=%llu", unsigned(st.entries), (unsigned long long)st.bytes);
				if (!materializeBakedModels(cfg.pakPath, root, &st, &err)) return fail(err);
				OG_LOG("start: models entries=%u bytes=%llu", unsigned(st.entries), (unsigned long long)st.bytes);
				if (!materializeBakedWorlds(cfg.pakPath, root, &st, &err)) return fail(err);
				OG_LOG("start: worlds entries=%u bytes=%llu", unsigned(st.entries), (unsigned long long)st.bytes);
			}
		} else if (cfg.vfsRoot != nullptr && *cfg.vfsRoot) {
			root = cfg.vfsRoot;
			impl_->root = root;
		} else if (cfg.argc > 1 && cfg.argv != nullptr) {
			// Explicit CommandLine arguments may carry "-g <root>" themselves.
			for (int i = 1; i + 1 < cfg.argc; ++i)
				if (std::strcmp(cfg.argv[i], "-g") == 0) root = cfg.argv[i + 1];
			if (root.empty()) return fail("OpenGothic runtime arguments have no -g <root>");
			impl_->root = root;
		} else {
			return fail("OpenGothic runtime needs a data.pak or a materialized VFS root");
		}

		PortEngine::setTextureCacheDir(root + "/etc");
		OG_LOG("start: texture cache %s", (root + "/etc").c_str());

		if (cfg.argc > 1 && cfg.argv != nullptr) {
			impl_->argv.reserve(size_t(cfg.argc));
			for (int i = 0; i < cfg.argc; ++i) impl_->argv.push_back(cfg.argv[i]);
		} else {
			impl_->ownedArgs.push_back("gothic3ds");
			impl_->ownedArgs.push_back("-g");
			impl_->ownedArgs.push_back(root);
			if (cfg.modIni && *cfg.modIni) {
				if (std::strpbrk(cfg.modIni, "/\\:")) return fail("mod.txt must name an INI file in System");
				impl_->ownedArgs.emplace_back(std::string("-game:") + cfg.modIni);
			}
			if (cfg.world != nullptr && *cfg.world) {
				impl_->ownedArgs.push_back("-w");
				impl_->ownedArgs.push_back(cfg.world);
			}
			impl_->argv.reserve(impl_->ownedArgs.size());
			for (const std::string& a : impl_->ownedArgs) impl_->argv.push_back(a.c_str());
		}

		impl_->cmd = std::make_unique<CommandLine>(int(impl_->argv.size()), impl_->argv.data());
		for (const char* arg : impl_->argv)
			if (std::strncmp(arg, "-game:", 6) == 0 &&
			    (impl_->cmd->modPath().empty() || !FileUtil::exists(std::u16string(impl_->cmd->modPath()))))
				return fail(std::string("missing mod INI in System: ") + (arg + 6));
		OG_LOG("start: command line ok");
		impl_->device = &PortEngine::device();
		impl_->resources = std::make_unique<Resources>(*impl_->device);
		OG_LOG("start: resources ok");
		// OpenGothic's material/world objects ask Shaders for pipeline handles
		// during load; keep the registry, but no Renderer is created.
		impl_->shaders = std::make_unique<Shaders>();
		impl_->shaders->waitCompiler();
		OG_LOG("start: shaders ok");
		impl_->gothic = std::make_unique<Gothic>();
		impl_->gothic->onSaveGame.bind(impl_, &Impl::onSaveGameSignal);
		impl_->gothic->onLoadGame.bind(impl_, &Impl::onLoadGameSignal);
		OG_LOG("start: game=%d patch=%d world=%s player=%s dat=%s ou=%s",
		       int(impl_->gothic->version().game), int(impl_->gothic->version().patch),
		       std::string(impl_->gothic->defaultWorld()).c_str(), std::string(impl_->gothic->defaultPlayer()).c_str(),
		       std::string(impl_->gothic->defaultGameDatFile()).c_str(), std::string(impl_->gothic->defaultOutputUnits()).c_str());
		impl_->portUi = std::make_unique<PortUi>();
		const char* uiPak = cfg.uiPakPath != nullptr && *cfg.uiPakPath ? cfg.uiPakPath
		                  : (cfg.legacyPakPath != nullptr && *cfg.legacyPakPath ? cfg.legacyPakPath : cfg.pakPath);
		impl_->portUi->init(uiPak);
		impl_->portUi->bindGothic(*impl_->gothic);
		impl_->gothic->setupGlobalScripts();
#ifdef __3DS__
		if (!impl_->collisionDir.empty()) {
			std::error_code cec;
			if (std::filesystem::is_directory(impl_->collisionDir, cec) && !cec)
				Resources::mountWork(std::filesystem::path(impl_->collisionDir));
		}
#endif
		OG_LOG("start: global scripts ok");
		impl_->music = std::make_unique<GameMusic>();
		OG_LOG("start: music ok");

		std::string worldName = cfg.world != nullptr && *cfg.world ? std::string(cfg.world)
		                                                           : std::string(impl_->gothic->defaultWorld());
		const char* legacyPak = cfg.legacyPakPath != nullptr && *cfg.legacyPakPath ? cfg.legacyPakPath : cfg.pakPath;
		if (legacyPak != nullptr && *legacyPak) impl_->legacyPak = legacyPak;
		const bool legacyPossible = impl_->legacyWanted && LegacyScene::probe(legacyPak, worldName);
		PortEngine::setLegacyWorldEnabled(legacyPossible);
		impl_->presenter.setLegacyWorld(legacyPossible);
		OG_LOG("start: Legacy renderer %s (pak=%s)", legacyPossible ? "requested" : "unavailable",
		       legacyPak ? legacyPak : "(null)");
		OG_LOG("start: constructing GameSession(%s)", worldName.c_str());
		auto session = std::make_unique<GameSession>(worldName);
		OG_LOG("start: GameSession ok world=%s npcs=%u player=%s",
		       session->world() ? std::string(session->world()->name()).c_str() : "(null)",
		       session->world() ? unsigned(session->world()->npcCount()) : 0u,
		       session->player() ? "yes" : "no");
		session->camera().setViewport(impl_->width, impl_->height);
		if (auto* script = session->script()) script->setUiSize(int(impl_->width), int(impl_->height));
		impl_->gothic->setGame(std::move(session));

		if (legacyPossible && !impl_->legacyPak.empty()) {
			auto leg = std::make_unique<LegacyScene>();
#ifdef __3DS__
			const bool legacyConsole = true;
#else
			const bool legacyConsole = false;
#endif
			if (leg->open(impl_->legacyPak.c_str(), worldName, impl_->settings, legacyConsole)) {
				impl_->legacy = std::move(leg);
				impl_->presenter.setLegacyWorld(true);
				impl_->presenter.setLegacyCharacters(true);
#ifdef __3DS__
				impl_->presenter.setLegacyVobs(true);
#endif
				PortEngine::setLegacyWorldEnabled(true);
				if (Camera* lc = impl_->gothic->camera()) {
					const Tempest::Vec3 le = lc->originLwc();
					impl_->legacy->preload(le.x, le.y, le.z);
				}
				OG_LOG("start: Legacy world ok world=%s", impl_->legacy->worldName().c_str());
			} else {
				impl_->presenter.setLegacyWorld(false);
				PortEngine::setLegacyWorldEnabled(false);
				OG_LOG("start: Legacy world open failed; using OpenGothic presenter");
			}
		}

		// Real OpenGothic player controls need the same DialogMenu/InventoryMenu
		// pair that MainWindow owns. They are created after the world load to
		// keep the console's world-loading peak low.
		impl_->keyCodec = std::make_unique<KeyCodec>();
		impl_->inventory = std::make_unique<InventoryMenu>(*impl_->keyCodec);
		impl_->dialogs = std::make_unique<DialogMenu>(*impl_->inventory);
		impl_->playerControl = std::make_unique<PlayerControl>(*impl_->dialogs, *impl_->inventory);
		OG_LOG("start: controls ok");

		impl_->ui.init();
#ifdef __3DS__
		impl_->renderUi[0].init();
		impl_->renderUi[1].init();
		if (!impl_->parallelProbeDone) {
			impl_->parallelProbeDone = true;
			impl_->parallelSupported = impl_->probeParallelCores();
		}
#endif
		applySettings();
		impl_->refreshWorldInfo();
		impl_->active = true;
		return true;
	} catch (const std::exception& e) {
		OG_LOG("start failed: %s", e.what());
		return fail(std::string("OpenGothic runtime: ") + e.what());
	} catch (...) {
		OG_LOG("start failed: unknown exception");
		return fail("OpenGothic runtime: unknown startup error");
	}
}

void OpenGothicRuntime::stop() {
	if (!impl_) return;
	impl_->resetObjects();
	if (impl_->portUi) impl_->portUi->shutdown();
	impl_->portUi.reset();
	if (impl_->ownsTempDir && !impl_->tempDir.empty()) removeDirTree(impl_->tempDir);
	impl_->tempDir.clear();
	impl_->ownsTempDir = false;
	impl_->root.clear();
	impl_->argv.clear();
	impl_->ownedArgs.clear();
	impl_->active = false;
}

bool OpenGothicRuntime::active() const { return impl_ && impl_->active && impl_->gothic != nullptr; }

bool OpenGothicRuntime::updateBottomScreen() {
	try {
		return active() && impl_->gothic->gameSession() && impl_->portUi && impl_->portUi->drawBottom();
	} catch (const std::exception& e) {
		ogDiag("runtime bottom exception: %s", e.what());
		return false;
	} catch (...) {
		ogDiag("runtime bottom exception: unknown");
		return false;
	}
}

const g3::Canvas* OpenGothicRuntime::bottomCanvas() const {
	return impl_ && impl_->portUi ? impl_->portUi->canvas() : nullptr;
}

bool OpenGothicRuntime::uiPageOpen() const {
	return impl_ && impl_->portUi ? impl_->portUi->pageOpen() : false;
}

uint32_t OpenGothicRuntime::uiPage() const {
	return impl_ && impl_->portUi ? impl_->portUi->page() : 0;
}

PortUi* OpenGothicRuntime::ui() { return impl_ ? impl_->portUi.get() : nullptr; }
const PortUi* OpenGothicRuntime::ui() const { return impl_ ? impl_->portUi.get() : nullptr; }

Tempest::Device& OpenGothicRuntime::device() { return PortEngine::device(); }
Tempest::Attachment* OpenGothicRuntime::target() { return nullptr; }
const std::string& OpenGothicRuntime::rootPath() const { return impl_->root; }

GameSession* OpenGothicRuntime::session() {
	return impl_ && impl_->gothic ? impl_->gothic->gameSession() : nullptr;
}
World* OpenGothicRuntime::world() { return impl_ && impl_->gothic ? impl_->gothic->world() : nullptr; }
Npc* OpenGothicRuntime::player() { return impl_ && impl_->gothic ? impl_->gothic->player() : nullptr; }
Camera* OpenGothicRuntime::camera() { return impl_ && impl_->gothic ? impl_->gothic->camera() : nullptr; }
const std::string& OpenGothicRuntime::worldName() const { return impl_->cachedWorld; }
uint32_t OpenGothicRuntime::npcCount() const { return impl_->cachedNpcs; }
bool OpenGothicRuntime::hasPlayer() const { return impl_->cachedHero; }

g3::Settings& OpenGothicRuntime::settings() { return impl_->settings; }
const g3::Settings& OpenGothicRuntime::settings() const { return impl_->settings; }

void OpenGothicRuntime::applySettings() {
	if (!impl_) return;
	impl_->settings.sanitize();
	g3::setLanguage(impl_->settings.language);
	// The graphics backend reads the settings live while rendering; options
	// that need a backend re-init (wide/stereo/antialias) are applied by the
	// platform entry before gfx::init() in main.cpp.
}

bool OpenGothicRuntime::saveSettings() {
	if (!impl_ || impl_->settingsPath.empty()) return false;
	return impl_->settings.save(impl_->settingsPath.c_str());
}

bool OpenGothicRuntime::quickSave() {
	return impl_ && impl_->saveSlot("save_slot_0.sav", "Quick save");
}

bool OpenGothicRuntime::quickLoad() {
	return impl_ && impl_->loadSlot("save_slot_0.sav");
}

void OpenGothicRuntime::trimMemory() {
#ifdef __3DS__
	if (!impl_) return;
	impl_->presenter.reset();
	if (impl_->gothic) {
		if (GameSession* sess = impl_->gothic->gameSession()) {
			if (sess->world() != nullptr && sess->world()->physic() != nullptr)
				sess->world()->physic()->releasePhysicsCaches();
		}
	}
	g3::gfx::releaseDestroyed();
#endif
}

bool OpenGothicRuntime::menuOpen() const { return impl_ && impl_->menuOpen; }

void OpenGothicRuntime::openMenu() {
	if (!impl_) return;
	impl_->menu.open(g3::Menu::PAGE_MAIN);
	impl_->menuOpen = true;
	impl_->menuMessage.clear();
}

void OpenGothicRuntime::closeMenu() {
	if (!impl_) return;
	impl_->menu.close();
	impl_->menuOpen = false;
}

OpenGothicMenuResult OpenGothicRuntime::menuInput(const OpenGothicMenuInput& in) {
	if (!impl_ || !impl_->menuOpen) return OpenGothicMenuResult::None;
	g3::MenuInput mi;
	mi.up = in.up;
	mi.down = in.down;
	mi.left = in.left;
	mi.right = in.right;
	mi.confirm = in.confirm;
	mi.back = in.back;
	mi.close = in.close;
	mi.rename = in.rename;
	const g3::MenuAction act = impl_->menu.update(mi, impl_->settings);
	if (act == g3::MENU_CLOSED) {
		impl_->menuOpen = false;
		return OpenGothicMenuResult::Closed;
	}
	if (act == g3::MENU_CHANGED || act == g3::MENU_RESET_GRAPHICS) {
		applySettings();
		saveSettings();
		impl_->menuMessage.clear();
		return OpenGothicMenuResult::Changed;
	}
	if (act == g3::MENU_EXIT) {
		impl_->menuOpen = false;
		return OpenGothicMenuResult::Exit;
	}
	if (act == g3::MENU_SAVE_SLOT || act == g3::MENU_LOAD_SLOT ||
	    act == g3::MENU_SAVE || act == g3::MENU_LOAD) {
		const bool loading = (act == g3::MENU_LOAD_SLOT || act == g3::MENU_LOAD);
		int slot = 0;
		if (act == g3::MENU_SAVE_SLOT || act == g3::MENU_LOAD_SLOT)
			slot = impl_->menu.saveSlot();
		if (slot == g3::SAVE_AUTO) {
			impl_->menuMessage = "Autosave slot is not available";
			return OpenGothicMenuResult::None;
		}
		std::string file;
		if (slot == 0) file = "save_slot_0.sav";
		else if (slot > 0) file = "save_slot_" + std::to_string(slot) + ".sav";
		if (file.empty()) {
			impl_->menuMessage = "Invalid save slot";
			return OpenGothicMenuResult::None;
		}
		if (loading) {
			if (impl_->loadSlot(file)) return OpenGothicMenuResult::Closed;
			impl_->menuMessage = "Load failed";
		} else {
			const bool ok = impl_->saveSlot(file, "OpenGothic save");
			impl_->menuMessage = ok ? "Game saved" : "Save failed";
		}
		return OpenGothicMenuResult::None;
	}
	return OpenGothicMenuResult::None;
}

void OpenGothicRuntime::tick(uint32_t dtMs, const OpenGothicInput& input) {
	if (!active()) return;
	try {
	if (impl_->menuOpen) return;
	Gothic& g = *impl_->gothic;

	// Finish an asynchronous load/save before touching the session, as the
	// original MainWindow::tick does.
	const Gothic::LoadState load = g.checkLoading();
	if (load == Gothic::LoadState::Finalize || load == Gothic::LoadState::FailedLoad ||
	    load == Gothic::LoadState::FailedSave) {
#ifdef __3DS__
		impl_->stopRenderThread();
#endif
		g.finishLoading();
		impl_->refreshWorldInfo();
	} else if (load != Gothic::LoadState::Idle) {
		return;
	}
	if (impl_->portUi && load == Gothic::LoadState::Finalize) impl_->portUi->reset();

#ifdef __3DS__
	double rtG = 0, rtAnim = 0, rtUi = 0, rtTail = 0, rtCamPre = 0, rtCamTick = 0, rtLst = 0;
#endif
	uint64_t dt = dtMs;
	if (dt > 50) dt = 50;
	const float dtF = float(dt) / 1000.0f;

	auto mapButton = [](uint32_t bit, KeyCodec::Action& action) -> bool {
		switch (bit) {
			case OGButton_Forward: action = KeyCodec::Forward; return true;
			case OGButton_Back: action = KeyCodec::Back; return true;
			case OGButton_Left: action = KeyCodec::Left; return true;
			case OGButton_Right: action = KeyCodec::Right; return true;
			case OGButton_RotateL: action = KeyCodec::RotateL; return true;
			case OGButton_RotateR: action = KeyCodec::RotateR; return true;
			case OGButton_Jump: action = KeyCodec::Jump; return true;
			case OGButton_Action: action = KeyCodec::ActionGeneric; return true;
			case OGButton_Weapon: action = KeyCodec::Weapon; return true;
			case OGButton_Parade: action = KeyCodec::Parade; return true;
			case OGButton_Walk: action = KeyCodec::Walk; return true;
			case OGButton_Sneak: action = KeyCodec::Sneak; return true;
			case OGButton_ActionLeft: action = KeyCodec::ActionLeft; return true;
			case OGButton_ActionRight: action = KeyCodec::ActionRight; return true;
			case OGButton_LookBack: action = KeyCodec::LookBack; return true;
			case OGButton_FirstPerson: action = KeyCodec::FirstPerson; return true;
			default: return false;
		}
	};

	bool uiCapture = false;
	if (impl_->portUi) impl_->portUi->preTick(g, uint32_t(dt), dtF, input.panel, uiCapture);
	if (g.world() && g.world()->isCutsceneLock()) uiCapture = true;

	const bool consoleScheme = impl_->settings.scheme == g3::CONTROLS_CONSOLE;
	const bool g1Controls = g.version().game == 1 || Gothic::settingsGetI("GAME", "USEGOTHIC1CONTROLS") != 0;
	const uint32_t cur = input.buttons;
	const uint32_t changed = cur ^ impl_->prevButtons;

	if (!g.isPause() && impl_->playerControl) {
		auto pressKey = [&](KeyCodec::Action a, KeyCodec::Mapping m = KeyCodec::Mapping::Primary) {
			impl_->playerControl->onKeyPressed(a, Tempest::KeyEvent::K_NoKey, m);
		};
		auto releaseKey = [&](KeyCodec::Action a, KeyCodec::Mapping m = KeyCodec::Mapping::Primary) {
			impl_->playerControl->onKeyReleased(a, m);
		};
		auto pressBit = [&](uint32_t b) { return (changed & cur & b) != 0; };
		auto setHeld = [&](KeyCodec::Action a, KeyCodec::Mapping m, bool& held, bool want) {
			if (want == held) return;
			held = want;
			if (want) pressKey(a, m);
			else releaseKey(a, m);
		};

		bool actionPress = false, actionHeld = false;
		if (!uiCapture) {
			// Custom focus actions (containers/chests, locked doors, dead bodies)
			// are handled by the Legacy UI instead of upstream InventoryMenu.
			actionPress = (changed & cur & OGButton_Action) != 0;
			actionHeld = (cur & OGButton_Action) != 0;
			bool swallowThisAction = false;
			if (actionHeld && impl_->portUi) {
				const Focus prevFocus = impl_->playerControl->focus();
				bool check = actionPress;
				if (!check && (prevFocus.interactive != nullptr || (prevFocus.npc != nullptr && prevFocus.npc->isDown())))
					check = true;
				if (check) {
					World* world = g.world();
					Npc* player = g.player();
					Focus fresh = (world && player) ? world->findFocus(prevFocus) : prevFocus;
					if (world && player && impl_->portUi->wantsFocusAction(fresh, *player)) {
						if (actionPress) {
							impl_->portUi->handleFocusAction(g, fresh);
						} else if (!impl_->actionSwallowed) {
							impl_->playerControl->clearInput();
						}
						impl_->actionSwallowed = true;
						swallowThisAction = true;
					}
				}
			} else if (!actionHeld && impl_->actionSwallowed) {
				impl_->actionSwallowed = false;
			}
			if (changed != 0) {
				for (uint32_t bit = 1; bit != 0; bit <<= 1) {
					if ((changed & bit) == 0) continue;
					if (bit == OGButton_Action) {
						if (cur & bit) {
							if (swallowThisAction || impl_->actionSwallowed) continue;
							pressKey(KeyCodec::ActionGeneric);
						} else {
							if (impl_->actionSwallowed) {
								impl_->actionSwallowed = false;
								continue;
							}
							releaseKey(KeyCodec::ActionGeneric);
						}
						continue;
					}
					if (bit == OGButton_Cycle || bit == OGButton_Focus ||
					    bit == OGButton_DpadUp || bit == OGButton_DpadDown ||
					    bit == OGButton_DpadLeft || bit == OGButton_DpadRight)
						continue;
					if (bit == OGButton_Parade && g1Controls) continue;
					KeyCodec::Action action = KeyCodec::Idle;
					if (!mapButton(bit, action)) continue;
					if (cur & bit) pressKey(action);
					else releaseKey(action);
				}
			}

			// Releasing A ends the held Forward chord used by bows/crossbows
			// and the magic stance.
			if ((changed & ~cur & OGButton_Action) && impl_->bowMageChord) {
				releaseKey(KeyCodec::Forward, KeyCodec::Mapping::Secondary);
				impl_->bowMageChord = false;
			}

			Npc* pl = g.player();
			const WeaponState ws = pl != nullptr ? pl->weaponState() : WeaponState::NoWeapon;

			if (pressBit(OGButton_Cycle)) impl_->cycleWeapon(g);
			if (pressBit(OGButton_Focus)) impl_->pendingFocusToggle = true;
			if (pressBit(OGButton_DpadDown) && ws == WeaponState::NoWeapon) {
				pressKey(KeyCodec::Sneak);
				releaseKey(KeyCodec::Sneak);
			}
			if (!actionHeld && ws == WeaponState::Mage) {
				if (pressBit(OGButton_DpadLeft)) impl_->stepSpell(g, -1);
				if (pressBit(OGButton_DpadRight)) impl_->stepSpell(g, 1);
			}
		} else {
			// Legacy UI owns the buttons: latch held keys and stand still.
			impl_->actionSwallowed = false;
			impl_->synthAction = impl_->synthLeft = impl_->synthRight = impl_->synthForward = impl_->synthBack = false;
			impl_->bowMageChord = impl_->parryChord = impl_->parrySynthAction = false;
			impl_->analogFwd = impl_->analogBack = impl_->analogStrafeL = impl_->analogStrafeR = false;
			impl_->pendingFocusToggle = false;
			impl_->playerControl->clearInput();
		}
		impl_->prevButtons = cur;

#ifdef __3DS__
		const double rtG0 = g3::sys::timeMs();
#endif
		g.tick(dt);
		if (g.gameSession() == nullptr) return;
#ifdef __3DS__
		rtG = g3::sys::timeMs() - rtG0;
#endif
		impl_->playerControl->tickFocus();
		if (!uiCapture && impl_->pendingFocusToggle) {
			impl_->pendingFocusToggle = false;
			impl_->toggleTargetLock(g);
		}
		if (!uiCapture) impl_->updateTargetLock(g, input, dt);
		if (impl_->portUi) {
			const Focus focus = impl_->playerControl->focus();
			const Npc* target = impl_->lockedTarget != nullptr ? impl_->lockedTarget : focus.npc;
			impl_->portUi->setHudState(focus, target, impl_->lockedTarget != nullptr);
		}

		Camera* cam = g.camera();
		// A trigger can take control during g.tick, after the input scan.
		if (g.world() && g.world()->isCutsceneLock()) {
			uiCapture = true;
			impl_->analogFwd = impl_->analogBack = impl_->analogStrafeL = impl_->analogStrafeR = false;
		}
		if (!uiCapture) {
			Npc* pl = g.player();
			if (pl != nullptr) {
				const g3::Settings& st = impl_->settings;
				const float inv = st.invertY ? -1.0f : 1.0f;
				float fwd = 0.0f, turnDeg = 0.0f;
				bool strafeL = false, strafeR = false;
				if (!consoleScheme) {
					if (input.moveY > 0.35f) fwd = 1.0f;
					else if (input.moveY < -0.35f) fwd = -1.0f;
					if (impl_->lockedTarget != nullptr) {
						if (std::fabs(input.moveX) > 0.5f && std::fabs(input.moveX) > std::fabs(input.moveY)) {
							fwd = 0.0f;
							strafeR = input.moveX > 0.0f;
							strafeL = input.moveX < 0.0f;
						}
					} else {
						// Legacy classic: 95 deg/s from the left stick, 180 deg/s from the C-stick.
						turnDeg = -(input.moveX * 95.0f + input.lookX * 180.0f) * dtF;
					}
					if (cam != nullptr && input.lookY != 0.0f) {
						const float tilt = inv * input.lookY;
						cam->onRotateMouse({-tilt * 60.0f * dtF, 0.0f});
					}
				} else {
					// Legacy console scheme: the C-stick orbits and tilts the camera,
					// the Circle Pad steers the character where it points on screen.
					const float speedDeg = (0.7f + 0.35f * float(st.cameraSpeed)) * 57.2957795f;
					const float tilt = inv * input.lookY;
					if (cam != nullptr && (input.lookX != 0.0f || input.lookY != 0.0f)) {
						cam->onRotateMouse({-tilt * 60.0f * dtF * (0.5f + 0.1f * float(st.cameraSpeed)),
						                    -input.lookX * speedDeg * dtF});
					}
					impl_->lookIdle = (std::fabs(input.lookX) > 0.1f || std::fabs(input.lookY) > 0.1f) ? 0.0f : impl_->lookIdle + dtF;
					const float m = std::sqrt(input.moveX * input.moveX + input.moveY * input.moveY);
					if (m > 0.2f && cam != nullptr && impl_->lockedTarget == nullptr) {
						const float camYaw = cam->spin().y;
						const float desired = wrapDeg(camYaw - std::atan2(input.moveX, input.moveY) * 57.2957795f);
						const float diff = wrapDeg(desired - pl->rotation());
						const float maxStep = 7.0f * 57.2957795f * dtF;
						const float step = std::max(-maxStep, std::min(maxStep, diff));
						impl_->playerControl->onRotateMouse(step, 0.0f);
						if (std::fabs(diff) < 1.2f * 57.2957795f) fwd = std::min(m, 1.0f);
					} else if (m > 0.2f && impl_->lockedTarget == nullptr) {
						fwd = std::min(m, 1.0f);
					}
				}
				if (!consoleScheme && impl_->lockedTarget == nullptr && turnDeg != 0.0f)
					impl_->playerControl->onRotateMouse(turnDeg, 0.0f);
				if (!impl_->bowMageChord && !impl_->parryChord) {
					setHeld(KeyCodec::Forward, KeyCodec::Mapping::Primary, impl_->analogFwd, fwd > 0.0f);
					setHeld(KeyCodec::Back,    KeyCodec::Mapping::Primary, impl_->analogBack, fwd < 0.0f);
					setHeld(KeyCodec::Left,  KeyCodec::Mapping::Secondary, impl_->analogStrafeL, strafeL);
					setHeld(KeyCodec::Right, KeyCodec::Mapping::Secondary, impl_->analogStrafeR, strafeR);
				}
			}
		}

		if (!uiCapture) {
			auto dropAnalog = [&]() {
				if (impl_->analogFwd) { releaseKey(KeyCodec::Forward, KeyCodec::Mapping::Primary); impl_->analogFwd = false; }
				if (impl_->analogBack) { releaseKey(KeyCodec::Back, KeyCodec::Mapping::Primary); impl_->analogBack = false; }
				if (impl_->analogStrafeL) { releaseKey(KeyCodec::Left, KeyCodec::Mapping::Secondary); impl_->analogStrafeL = false; }
				if (impl_->analogStrafeR) { releaseKey(KeyCodec::Right, KeyCodec::Mapping::Secondary); impl_->analogStrafeR = false; }
			};
			auto ensureForward = [&]() {
				if (impl_->analogFwd) pressKey(KeyCodec::Forward, KeyCodec::Mapping::Primary);
				else { pressKey(KeyCodec::Forward, KeyCodec::Mapping::Secondary); impl_->synthForward = true; }
			};
			auto ensureBack = [&]() {
				if (impl_->analogBack) pressKey(KeyCodec::Back, KeyCodec::Mapping::Primary);
				else { pressKey(KeyCodec::Back, KeyCodec::Mapping::Secondary); impl_->synthBack = true; }
			};
			auto ensureLeft = [&]() {
				if (impl_->analogStrafeL) pressKey(KeyCodec::Left, KeyCodec::Mapping::Secondary);
				else if (cur & OGButton_Left) pressKey(KeyCodec::Left, KeyCodec::Mapping::Primary);
				else { pressKey(KeyCodec::Left, KeyCodec::Mapping::Secondary); impl_->synthLeft = true; }
			};
			auto ensureRight = [&]() {
				if (impl_->analogStrafeR) pressKey(KeyCodec::Right, KeyCodec::Mapping::Secondary);
				else if (cur & OGButton_Right) pressKey(KeyCodec::Right, KeyCodec::Mapping::Primary);
				else { pressKey(KeyCodec::Right, KeyCodec::Mapping::Secondary); impl_->synthRight = true; }
			};

			Npc* plNow = g.player();
			const WeaponState wsNow = plNow != nullptr ? plNow->weaponState() : WeaponState::NoWeapon;
			const bool melee = wsNow == WeaponState::Fist || wsNow == WeaponState::W1H || wsNow == WeaponState::W2H;
			const bool yHeld = (cur & OGButton_Parade) != 0;
			const bool yPress = (changed & cur & OGButton_Parade) != 0;
			const bool dpadLeftPress = pressBit(OGButton_DpadLeft);
			const bool dpadRightPress = pressBit(OGButton_DpadRight);
			const bool dpadUpPress = pressBit(OGButton_DpadUp);
			const bool dpadDownPress = pressBit(OGButton_DpadDown);

			// Y held: guard (Gothic 1 controls need Action + Back; retrigger
			// while held so a held button keeps parrying as in Legacy).
			if (g1Controls) {
				if (yPress && melee && !impl_->actionSwallowed) {
					dropAnalog();
					if (!actionHeld) {
						pressKey(KeyCodec::ActionGeneric);
						impl_->parrySynthAction = true;
					}
					pressKey(KeyCodec::Back, KeyCodec::Mapping::Secondary);
					impl_->parryChord = true;
				}
				if (impl_->parryChord) {
					if (yHeld && melee) {
						if (plNow != nullptr && plNow->bodyStateMasked() != BS_PARADE)
							pressKey(KeyCodec::Back, KeyCodec::Mapping::Secondary);
					} else {
						releaseKey(KeyCodec::Back, KeyCodec::Mapping::Secondary);
						impl_->parryChord = false;
						if (impl_->parrySynthAction) {
							if (!actionHeld) releaseKey(KeyCodec::ActionGeneric);
							impl_->parrySynthAction = false;
						}
					}
				}
			}

			if (!impl_->actionSwallowed) {
				// Gothic 1 controls resolve melee blows from Action + a
				// direction. A press swings ahead by default, or to the side
				// when the D-Pad is already held; a standing bow/magic press
				// keeps the Forward chord until A is released.
				if (actionPress && melee) {
					const bool leftDown = (cur & OGButton_DpadLeft) != 0;
					const bool rightDown = (cur & OGButton_DpadRight) != 0;
					if (wsNow != WeaponState::Fist && leftDown && !rightDown) ensureLeft();
					else if (wsNow != WeaponState::Fist && rightDown && !leftDown) ensureRight();
					else { dropAnalog(); ensureForward(); }
				} else if (actionPress && (wsNow == WeaponState::Bow || wsNow == WeaponState::CBow ||
				                           wsNow == WeaponState::Mage)) {
					dropAnalog();
					pressKey(KeyCodec::Forward, KeyCodec::Mapping::Secondary);
					impl_->bowMageChord = true;
				}
				if (!actionPress) {
					if (dpadLeftPress || dpadRightPress) {
						const bool left = dpadLeftPress && !dpadRightPress;
						if (melee) {
							if (!actionHeld) {
								pressKey(KeyCodec::ActionGeneric);
								impl_->synthAction = true;
							}
							if (wsNow == WeaponState::Fist) ensureForward();
							else if (left) ensureLeft(); else ensureRight();
						}
					}
					if (dpadUpPress && actionHeld && melee) ensureForward();
				}
				if (dpadDownPress && wsNow != WeaponState::NoWeapon && !impl_->bowMageChord && !impl_->parryChord) {
					if (!actionHeld) {
						dropAnalog();
						ensureBack();
					}
				}
			}
		}

		impl_->playerControl->tickMove(dt);
		if (impl_->synthLeft) { releaseKey(KeyCodec::Left, KeyCodec::Mapping::Secondary); impl_->synthLeft = false; }
		if (impl_->synthRight) { releaseKey(KeyCodec::Right, KeyCodec::Mapping::Secondary); impl_->synthRight = false; }
		if (impl_->synthForward) { releaseKey(KeyCodec::Forward, KeyCodec::Mapping::Secondary); impl_->synthForward = false; }
		if (impl_->synthBack) { releaseKey(KeyCodec::Back, KeyCodec::Mapping::Secondary); impl_->synthBack = false; }
		if (impl_->synthAction) { releaseKey(KeyCodec::ActionGeneric); impl_->synthAction = false; }
		g.tickGlobalSounds();
#ifdef __3DS__
		{
		const double rtA0 = g3::sys::timeMs();
		impl_->updateAnimations3ds(g, dt);
		rtAnim = g3::sys::timeMs() - rtA0;
		}
#else
		g.updateAnimation(dt);
#endif
	}
#ifdef __3DS__
	if (impl_->portUi) {
		const double rtU0 = g3::sys::timeMs();
		impl_->portUi->postTick(g, uint32_t(dt), dtF);
		rtUi = g3::sys::timeMs() - rtU0;
	}
	{
	const double rtT0 = g3::sys::timeMs();
#endif

	Camera* cam = g.camera();
	if (cam == nullptr || cam->isCutscene()) return;
	const bool dlgCamera = impl_->portUi && impl_->portUi->applyDialogCamera(*cam);
	if (!dlgCamera) {
		if (auto* pl = g.player()) {
			if (!cam->isFree()) {
				auto spin = cam->spin();
				if (pl->interactive() == nullptr && !pl->isDown()) spin.y = pl->rotation();
				if (pl->isDive() && !cam->isMarvin()) spin.x = -pl->rotationY();
				cam->setSpin(spin);
				cam->setTarget(pl->cameraBone(cam->isFirstPerson()));
			}
		}
	}
#ifdef __3DS__
	rtCamPre = g3::sys::timeMs() - rtT0;
	const double rtCam0 = g3::sys::timeMs();
#endif
	if (cam->isFree()) {
		const uint64_t moveDt = uint64_t(dt);
		if (input.moveY > 0.25f) cam->moveForward(moveDt);
		else if (input.moveY < -0.25f) cam->moveBack(moveDt);
		if (input.moveX > 0.25f) cam->moveRight(moveDt);
		else if (input.moveX < -0.25f) cam->moveLeft(moveDt);
	}
	if (cam->isToggleEnabled() && !cam->isCutscene()) {
		Camera::Mode mode = Camera::Normal;
		if (!cam->isFree() && impl_->portUi && impl_->portUi->dialogActive()) {
			mode = Camera::Dialog;
		} else if (!cam->isFree() && cam->isFirstPerson()) {
			mode = Camera::FirstPerson;
		} else if (!cam->isFree()) {
			if (Npc* pl = g.player()) {
				if (pl->interactive() != nullptr) mode = Camera::Mobsi;
				else if (pl->isDead()) mode = Camera::Death;
				else if (pl->isDive()) mode = Camera::Dive;
				else if (pl->isSwim()) mode = Camera::Swim;
				else if (pl->isFallingDeep()) mode = Camera::Fall;
				else {
					const bool g2 = g.version().game == 2;
					switch (pl->weaponState()) {
					case WeaponState::Fist:
					case WeaponState::W1H:
					case WeaponState::W2H: mode = Camera::Melee; break;
					case WeaponState::Bow:
					case WeaponState::CBow: mode = g2 ? Camera::Ranged : Camera::Normal; break;
					case WeaponState::Mage: mode = g2 ? Camera::Ranged : Camera::Melee; break;
					case WeaponState::NoWeapon: mode = Camera::Normal; break;
					}
				}
			}
		}
		cam->setMode(mode);
	}
	cam->tick(dt);
#ifdef __3DS__
	rtCamTick = g3::sys::timeMs() - rtCam0;
	const double rtLst0 = g3::sys::timeMs();
#endif
	if (GameSession* s = session(); s != nullptr) s->updateListenerPos(cam->listenerPosition());
#ifdef __3DS__
	rtLst = g3::sys::timeMs() - rtLst0;
	rtTail = g3::sys::timeMs() - rtT0;
	}
	{
		static double accG = 0, accAnim = 0, accUi = 0, accTail = 0, accPre = 0, accCam = 0, accLst = 0;
		static double accRay = 0, accCamRay = 0, accRayCache = 0, accRayVob = 0;
		static uint32_t accN = 0, accRayN = 0, accCamRayN = 0;
		static uint64_t accCand = 0, accColRays = 0;
		accG += rtG; accAnim += rtAnim; accUi += rtUi; accTail += rtTail;
		accPre += rtCamPre; accCam += rtCamTick; accLst += rtLst;
		accRay += gOgDynRayMs; accCamRay += gOgDynCamRayMs;
		accRayCache += gOgDynRayCacheMs; accRayVob += gOgDynRayVobMs;
		accRayN += gOgDynRayCalls; accCamRayN += gOgDynCamRayCalls;
		accCand += gOgColCandCount; accColRays += gOgColRayCalls;
		gOgDynRayMs = 0.0; gOgDynRayCalls = 0;
		gOgDynRayCacheMs = 0.0; gOgDynRayVobMs = 0.0;
		gOgDynCamRayMs = 0.0; gOgDynCamRayCalls = 0;
		gOgColCandCount = 0; gOgColRayCalls = 0;
		if (++accN >= 60) {
			const double inv = 1.0 / double(accN);
			if (auto* hero = g.player()) {
				const auto p = hero->position();
				ogDiag("runtime.hero pos=%.1f,%.1f,%.1f walk=%u ai=%d", p.x, p.y, p.z,
				       unsigned(hero->walkMode()), int(hero->isAiBusy()));
			}
			ogDiag("runtime.rtick n=%u g=%.2f anim=%.2f ui=%.2f tail=%.2f pre=%.2f cam=%.2f lst=%.2f total=%.2f ray=%.2f/%u camray=%.2f/%u",
			       unsigned(accN), accG * inv, accAnim * inv, accUi * inv, accTail * inv,
			       accPre * inv, accCam * inv, accLst * inv,
			       (accG + accAnim + accUi + accTail) * inv,
			       accRay * inv, unsigned(accRayN / 60u), accCamRay * inv, unsigned(accCamRayN / 60u));
			ogDiag("runtime.colray cache=%.2f vob=%.2f cand=%.0f calls=%.0f colSub=%llu/%llu/%llu/%llu vobSub=%llu/%llu/%llu vobCand=%.0f vobInst=%.0f kindTris=%.0f",
			       accRayCache * inv, accRayVob * inv, double(accCand) * inv, double(accColRays) * inv,
			       (unsigned long long)gOgColSubBuilt, (unsigned long long)gOgColSubUsed,
			       (unsigned long long)gOgColTriTests, (unsigned long long)gOgColSubBytes,
			       (unsigned long long)gOgVobSubBuilt, (unsigned long long)gOgVobSubUsed,
			       (unsigned long long)gOgKindTriTests,
			       double(gOgVobCand) * inv, double(gOgVobInst) * inv, double(gOgKindTriTests) * inv);
			ogDiag("runtime.colwork capTri=%.0f downTri=%.0f capLoop=%.0f capBlobs=%.0f capCand=%.0f capCacheMs=%.2f capVobMs=%.2f downCacheMs=%.2f downVobMs=%.2f downObjMs=%.2f vobQ=%.0f vobGather=%.2f vobStatic=%.2f vobDyn=%.2f vobRebuild=%.2f vobLoop=%.2f vobKind=%.2f vobCells=%.0f dynReb=%.0f",
			       double(gOgColCapTris) * inv, double(gOgColDownTris) * inv,
			       double(gOgColCapLoop) * inv, double(gOgColCapBlobs) * inv,
			       double(gOgColCapCand) * inv,
			       gOgColCacheCapMs * inv, gOgColVobCapMs * inv,
			       gOgColRayDownCacheMs * inv, gOgColRayDownVobMs * inv, gOgColRayDownObjMs * inv,
			       double(gOgVobQCalls) * inv, gOgVobQGatherMs * inv, gOgVobQStaticMs * inv,
			       gOgVobQDynMs * inv, gOgVobQRebuildMs * inv, gOgVobQLoopMs * inv,
			       gOgVobQKindMs * inv, double(gOgVobQCells) * inv, double(gOgVobQRebuilds) * inv);
			gOgColCapCand = 0; gOgColCacheCapMs = 0; gOgColVobCapMs = 0;
			gOgColRayDownCacheMs = 0; gOgColRayDownVobMs = 0; gOgColRayDownObjMs = 0;
			gOgColTriTests = 0; gOgColSubUsed = 0; gOgVobSubUsed = 0; gOgKindTriTests = 0;
			gOgColCapTris = 0; gOgColDownTris = 0; gOgColCapLoop = 0; gOgColCapBlobs = 0;
			gOgVobQGatherMs = 0; gOgVobQStaticMs = 0; gOgVobQDynMs = 0; gOgVobQRebuildMs = 0;
			gOgVobQLoopMs = 0; gOgVobQKindMs = 0;
			gOgVobQCalls = 0; gOgVobQRebuilds = 0; gOgVobQCells = 0;
			gOgVobCand = 0; gOgVobInst = 0;
			accG = accAnim = accUi = accTail = accPre = accCam = accLst = 0;
			accRay = accCamRay = accRayCache = accRayVob = 0; accRayN = accCamRayN = 0; accN = 0;
			accCand = 0; accColRays = 0;
		}
	}
#endif
	} catch (const std::exception& e) {
		ogDiag("runtime tick exception: %s", e.what());
		impl_->active = false;
		return;
	} catch (...) {
		ogDiag("runtime tick exception: unknown");
		impl_->active = false;
		return;
	}
}

bool OpenGothicRuntime::render(uint8_t frameId) {
	if (!active()) return false;
#ifdef __3DS__
	if (impl_->legacy && impl_->legacy->active() && impl_->parallelSupported)
		return impl_->renderAsync(frameId);
	if (impl_->renderThreadRunning) impl_->stopRenderThread();
#endif
	try {
	World* w = impl_->gothic->world();
	WorldView* wview = impl_->gothic->worldView();
	Camera* cam = impl_->gothic->camera();
	GameSession* session = impl_->gothic->gameSession();
	if (w == nullptr || wview == nullptr || cam == nullptr || session == nullptr) {
		if (impl_->gothic->checkLoading() != Gothic::LoadState::Idle) return true;
		ogDiag("runtime: missing scene world=%d view=%d camera=%d session=%d",
		       int(w != nullptr), int(wview != nullptr), int(cam != nullptr), int(session != nullptr));
		return false;
	}

	const bool legacyOn = impl_->legacy && impl_->legacy->active();
#ifdef __3DS__
	double rpBegin = 0, rpUpd = 0, rpSky = 0, rpOpq = 0, rpChars = 0, rpObjs = 0, rpBlend = 0, rpUi = 0, rpEnd = 0;
	const double rpT0 = g3::sys::timeMs();
#endif
	// Update OpenGothic's lighting/scene state, then commit its per-object and
	// per-bone data to the Tempest adapter's CPU buffers. No OpenGothic
	// Renderer/visibility compute pass is run. Legacy uses its own lighting.
	if (!legacyOn) wview->updateLights(w->time());
	const uint8_t fId = uint8_t(frameId % Resources::MaxFramesInFlight);
#ifdef __3DS__
	// InstanceStorage::ssbo binds CPU data directly. Uploading the desktop
	// renderer's globals would duplicate cluster and bucket buffers on growth.
	Resources::resetRecycled(fId);
#else
	wview->preFrameUpdate(*cam, w->tickCount(), fId);
	{
		Tempest::Device& dev = *impl_->device;
		Tempest::CommandBuffer cb = dev.commandBuffer();
		auto enc = cb.startEncoding(dev);
		wview->prepareGlobals(enc, fId);
	}
#endif
	// One frame of the port's renderer. The Legacy renderer uses its own
	// left-handed camera convention (+Y up), so its view is derived once here
	// from OpenGothic's camera view and shared by the PICA frame and culling.
	const Tempest::Matrix4x4 view = cam->view();
	const Tempest::Matrix4x4 proj = cam->projective();
	const Tempest::Matrix4x4 vp = legacyOn ? Tempest::Matrix4x4::mkIdentity() : cam->viewProj();
	const Tempest::Vec3 eye = cam->originLwc();
	const float drawCm = std::max(1000.0f, float(impl_->settings.drawMetres) * 100.0f);

	const gtime gameTime = w->time();
	const float hour = float(gameTime.hour()) + float(gameTime.minute()) / 60.0f;
	const g3::SkyColors sky = g3::skyColorsAt(hour);

	const g3::Mat4 legacyView = legacyOn ? PortEngine::legacyViewFromOpenGothic(view.data()) : g3::Mat4 {};
	g3::Mat4 viewForFrame {};
	std::memcpy(viewForFrame.m, view.data(), sizeof(viewForFrame.m));

	g3::gfx::FrameDesc fd {};
	fd.view = legacyOn ? legacyView : viewForFrame;
	fd.eye = {eye.x, eye.y, eye.z};
	const float projY = proj.data()[5];
	fd.fovY = projY > 1e-6f ? 2.0f * std::atan(1.0f / projY) : 1.0471976f;
	fd.zNear = cam->zNear();
	fd.zFar = drawCm + 2000.0f;
	fd.fogStart = drawCm * 0.2f;
	fd.fogEnd = drawCm;
	for (int i = 0; i < 3; ++i) {
		fd.fogColor[i] = sky.horizon[i];
		fd.clearColor[i] = sky.horizon[i];
		fd.dayLight[i] = (legacyOn && !impl_->legacy->indoor()) ? sky.light[i] : 1.0f;
	}

	g3::gfx::frameBegin(fd);
#ifdef __3DS__
	rpBegin = g3::sys::timeMs() - rpT0;
#endif
	g3::Mat4 legacyVp {};
	if (legacyOn) {
		const g3::Mat4 projG = g3::perspectiveLH(fd.fovY, float(impl_->width) / float(impl_->height), fd.zNear, fd.zFar);
		legacyVp = g3::mul(projG, legacyView);
		const uint32_t nowMs = uint32_t(g3::sys::timeMs());
#ifdef __3DS__
		const double rp0 = g3::sys::timeMs();
#endif
		impl_->legacy->update(&eye.x, impl_->settings, nowMs);
#ifdef __3DS__
		const double rp1 = g3::sys::timeMs();
		rpUpd = rp1 - rp0;
#endif
		const bool indoor = impl_->legacy->indoor();
		g3::gfx::setSunShadow((!indoor && impl_->settings.sunShadows) ? 0.75f : 0.0f);
		impl_->legacy->setWaterFrame(hour, impl_->settings.waterGlint(), indoor);
		if (!indoor) {
			g3::gfx::setPass(g3::gfx::PASS_SKY);
#ifdef __3DS__
			const double rp2 = g3::sys::timeMs();
#endif
			impl_->legacy->drawSky(eye.x, eye.y, eye.z, fd.zFar * 0.5f, hour, nowMs);
#ifdef __3DS__
			rpSky = g3::sys::timeMs() - rp2;
#endif
		}
#ifdef __3DS__
		const double rp3 = g3::sys::timeMs();
#endif
		impl_->legacy->drawOpaque(legacyVp, eye.x, eye.y, eye.z, nowMs);
#ifdef __3DS__
		const double rp4 = g3::sys::timeMs();
		rpOpq = rp4 - rp3;
#endif
		float charLight[3] = {1, 1, 1};
		if (!impl_->legacy->indoor()) for (int k = 0; k < 3; ++k) charLight[k] = sky.light[k];
		impl_->legacy->drawCharacters(*w, charLight, &eye.x, legacyVp, nowMs);
#ifdef __3DS__
		const double rp5 = g3::sys::timeMs();
		rpChars = rp5 - rp4;
#endif
		impl_->legacy->drawObjects(*w, charLight, &eye.x, legacyVp, nowMs, impl_->settings);
#ifdef __3DS__
		rpObjs = g3::sys::timeMs() - rp5;
#endif
		std::string_view showcaseVisual;
		if (impl_->portUi && impl_->portUi->showcaseVisual(showcaseVisual)) {
			const float r[3] = {legacyView.at(0, 0), legacyView.at(0, 1), legacyView.at(0, 2)};
			const float u[3] = {legacyView.at(1, 0), legacyView.at(1, 1), legacyView.at(1, 2)};
			const float f[3] = {legacyView.at(2, 0), legacyView.at(2, 1), legacyView.at(2, 2)};
			const float e[3] = {eye.x, eye.y, eye.z};
			impl_->legacy->drawItemShowcase(showcaseVisual, e, f, r, u, fd.fovY, int(impl_->width), int(impl_->height),
			                                112, 392, 148, 222, 92, float(nowMs) * 0.0009f);
		}
	}
	if (!legacyOn) {
		const bool presentOk = impl_->presenter.render(*w, *wview, *cam, impl_->settings, vp.data());
		if (!presentOk) {
			g3::gfx::frameEnd();
			return false;
		}
	}
#ifdef __3DS__
	{
	const double rpb0 = g3::sys::timeMs();
	if (legacyOn) impl_->legacy->drawBlended();
	rpBlend = g3::sys::timeMs() - rpb0;
	}
#else
	if (legacyOn) impl_->legacy->drawBlended();
#endif
	if (legacyOn) {
		const LegacyStats ls = impl_->legacy->stats();
		RenderStats rs {};
		rs.visibilityClusters = ls.chunksTotal;
		rs.visibleClusters = ls.chunksDrawn;
		rs.sceneDrawCalls = ls.drawCalls;
		rs.sceneInstances = ls.chunksDrawn;
		rs.sceneTriangles = ls.triangles;
		PortEngine::setRenderStats(rs);
		static uint32_t legacyLogFrames = 0;
		if (++legacyLogFrames <= 5) {
			const LegacyStats ls = impl_->legacy->stats();
			ogDiag("legacy frame %u chunks=%u/%u drawn=%u draws=%u tris=%u blend=%u lod=%u far=%u res=%u coll=%u fail=%u chars=%u/%u keymiss=%u wait=%u vobs=%u",
			       unsigned(legacyLogFrames), unsigned(ls.chunksLoaded), unsigned(ls.chunksTotal),
			       unsigned(ls.chunksDrawn), unsigned(ls.drawCalls), unsigned(ls.triangles),
			       unsigned(ls.blendedDrawCalls), unsigned(ls.lodChunks), unsigned(ls.farTriangles),
			       unsigned(ls.residentBytes), unsigned(ls.collisionBytes), unsigned(ls.loadFailures),
			       unsigned(ls.charDrawn), unsigned(ls.charCandidates), unsigned(ls.charKeyMiss), unsigned(ls.charModelWait),
			       unsigned(ls.vobDrawn));
		}
	}

#ifdef __3DS__
	const double rpu0 = g3::sys::timeMs();
#endif
	if (impl_->ui.ready()) {
		if (impl_->menuOpen) {
			char status[96];
			std::snprintf(status, sizeof(status), "%s", impl_->cachedWorld.empty() ? "OpenGothic" : impl_->cachedWorld.c_str());
			impl_->menu.draw(impl_->ui, impl_->settings, status,
			                 impl_->menuMessage.empty() ? nullptr : impl_->menuMessage.c_str(), nullptr);
		} else {
			if (impl_->portUi) impl_->portUi->drawTop(impl_->ui, *impl_->gothic);
			if (impl_->settings.showFps) {
				const g3::gfx::FrameStats fs = g3::gfx::frameStats();
				char line[64];
				if (fs.frameMs > 0.f) {
					impl_->fpsElapsed += fs.frameMs;
					++impl_->fpsFrames;
					if (impl_->fpsElapsed >= 500.f) {
						impl_->displayedFps = 1000.f * impl_->fpsFrames / impl_->fpsElapsed;
						impl_->fpsElapsed = 0;
						impl_->fpsFrames = 0;
					}
				}
				std::snprintf(line, sizeof(line), "%.0f FPS", double(impl_->displayedFps));
				impl_->ui.text(6, 6, line, g3::ui::WHITE);
			}
		}
		impl_->ui.flush();
	}
#ifdef __3DS__
	rpUi = g3::sys::timeMs() - rpu0;
	const double rpe0 = g3::sys::timeMs();
#endif
	g3::gfx::frameEnd();
#ifdef __3DS__
	rpEnd = g3::sys::timeMs() - rpe0;
	{
		static double aB = 0, aU = 0, aS = 0, aO = 0, aC = 0, aJ = 0, aL = 0, aI = 0, aE = 0, aT = 0;
		static uint32_t aN = 0;
		const double total = g3::sys::timeMs() - rpT0;
		aB += rpBegin; aU += rpUpd; aS += rpSky; aO += rpOpq; aC += rpChars;
		aJ += rpObjs; aL += rpBlend; aI += rpUi; aE += rpEnd; aT += total;
		if (++aN >= 60) {
			const double inv = 1.0 / double(aN);
			ogDiag("runtime.renderprof n=%u begin=%.2f upd=%.2f sky=%.2f opq=%.2f chars=%.2f objs=%.2f blend=%.2f ui=%.2f end=%.2f total=%.2f",
			       unsigned(aN), aB*inv, aU*inv, aS*inv, aO*inv, aC*inv, aJ*inv, aL*inv, aI*inv, aE*inv, aT*inv);
			aB = aU = aS = aO = aC = aJ = aL = aI = aE = aT = 0; aN = 0;
		}
	}
#endif
	return true;
	} catch (const std::exception& e) {
		ogDiag("runtime render exception: %s", e.what());
		impl_->active = false;
		return false;
	} catch (...) {
		ogDiag("runtime render exception: unknown");
		impl_->active = false;
		return false;
	}
}

} // namespace PortEngine
