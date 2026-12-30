#include "og_runtime.h"
#include "og_presenter.h"
#include "og_legacy.h"
#include "og_ui.h"
#include "port_engine.h"
#include "pak_vfs.h"
#include "gfx.h"
#include "lang.h"
#include "menu.h"
#include "start_menu.h"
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
#include "og_archolos.h"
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
#include <array>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#ifdef __3DS__
#include "g3ds/pak.h"
#include "music.h"
#include "video.h"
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
static char  gOgLogBuf[16384];
static LightLock gOgLogLock = 1;
static thread_local bool gOgLogBusy = false;

// Diagnostic switches (safe defaults for retail play):
//   debug.txt words: renderlog (detailed flushed trace), syncrender (force
//   synchronous rendering), renderparallel (force parallel rendering).
//   flag files: sdmc:/3ds/gothic3ds/render_log.flag / render_sync.flag /
//   render_parallel.flag; host env: G3DS_OG_RENDER_LOG / G3DS_OG_SYNC_RENDER /
//   G3DS_OG_PARALLEL_RENDER.
// The default is chosen below (kOgDefaultParallelRender).
static const bool kOgDefaultParallelRender = true;
static bool gOgDiagInit = false;
static bool gOgTraceEnabled = false;
static bool gOgForceSyncRender = false;
static bool gOgForceParallelRender = false;

static bool ogFileExists(const char* path) {
	FILE* f = std::fopen(path, "rb");
	if (!f) return false;
	std::fclose(f);
	return true;
}

static bool ogWordIn(const char* text, const char* word) {
	for (const char* p = text; *p;) {
		while (*p && !((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9'))) ++p;
		char w[64];
		size_t n = 0;
		while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')) {
			const char c = (*p >= 'A' && *p <= 'Z') ? char(*p + 32) : *p;
			if (n + 1 < sizeof(w)) w[n++] = c;
			++p;
		}
		w[n] = 0;
		if (n && std::strcmp(w, word) == 0) return true;
	}
	return false;
}

static void ogDiagInitFlags() {
	if (gOgDiagInit) return;
	gOgDiagInit = true;
	bool sync = false, parallel = false, trace = false;
	if (const char* e = std::getenv("G3DS_OG_RENDER_LOG")) {
		if (e[0] && e[0] != '0') trace = true;
	}
	if (const char* e = std::getenv("G3DS_OG_SYNC_RENDER")) {
		if (e[0] && e[0] != '0') sync = true;
	}
	if (const char* e = std::getenv("G3DS_OG_PARALLEL_RENDER")) {
		if (e[0] && e[0] != '0') parallel = true;
	}
#ifdef __3DS__
	if (FILE* f = std::fopen("sdmc:/3ds/gothic3ds/debug.txt", "rb")) {
		char text[1024];
		const size_t n = std::fread(text, 1, sizeof(text) - 1, f);
		std::fclose(f);
		text[n] = 0;
		if (ogWordIn(text, "renderlog") || ogWordIn(text, "rendertrace")) trace = true;
		if (ogWordIn(text, "syncrender")) sync = true;
		if (ogWordIn(text, "renderparallel")) parallel = true;
	}
	if (ogFileExists("sdmc:/3ds/gothic3ds/render_log.flag")) trace = true;
	if (ogFileExists("sdmc:/3ds/gothic3ds/render_sync.flag")) sync = true;
	if (ogFileExists("sdmc:/3ds/gothic3ds/render_parallel.flag")) parallel = true;
#endif
	gOgTraceEnabled = trace;
	gOgForceParallelRender = parallel;
	gOgForceSyncRender = sync && !parallel;
}

static void ogTrace(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void ogTrace(const char* fmt, ...) {
	if (!gOgDiagInit) ogDiagInitFlags();
	if (!gOgTraceEnabled || gOgLogBusy) return;
	gOgLogBusy = true;
	char line[768];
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
	std::fflush(gOgLogFile);
	LightLock_Unlock(&gOgLogLock);
	gOgLogBusy = false;
}

static bool ogLogLineShouldFlush(const char* line) {
	if (std::strncmp(line, "start:", 6) == 0) return true;
	if (std::strncmp(line, "start menu:", 11) == 0) return true;
	if (std::strncmp(line, "video", 5) == 0) return true;
	if (std::strncmp(line, "mem ", 4) == 0) return true;
	if (std::strncmp(line, "fbsite ", 7) == 0) return true;
	if (std::strncmp(line, "run:", 4) == 0 && std::strncmp(line, "run: frame ", 11) != 0) return true;
	if (std::strncmp(line, "render:", 7) == 0) return true;
	if (std::strncmp(line, "thread diag:", 12) == 0) return true;
	if (std::strncmp(line, "alloc:", 6) == 0) return true;
	if (std::strstr(line, "exception") != nullptr) return true;
	if (std::strstr(line, " failed:") != nullptr) return true;
	// The first frames are the ones needed to diagnose startup hangs, and the
	// perf summaries are written once per 300 frames at most.
	if (std::strncmp(line, "run.perf", 8) == 0) return true;
	if (std::strncmp(line, "legacy frame ", 13) == 0) return true;
	if (std::strncmp(line, "legacy update ", 14) == 0) return true;
	if (std::strncmp(line, "legacy preload ", 15) == 0) return true;
	if (std::strncmp(line, "run: frame ", 11) == 0) {
		int frame = -1;
		if (std::sscanf(line + 11, "%d", &frame) == 1) {
			if (frame < 8 || frame == 120 || (frame > 0 && frame % 480 == 0)) return true;
		}
	}
	return gOgTraceEnabled;
}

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
	// A synchronous SD flush can cost an entire frame. Let stdio batch
	// gameplay reports, including counters such as "failed=0".
	if (ogLogLineShouldFlush(line)) {
		std::fflush(gOgLogFile);
	}
	LightLock_Unlock(&gOgLogLock);
	gOgLogBusy = false;
}
#define OG_LOG(...) ogLog3ds(__VA_ARGS__)
#else
#ifdef G3DS_RG52
#define OG_LOG(...) PortEngine::ogDiag(__VA_ARGS__)
#else
#define OG_LOG(...) ((void)0)
#endif
static inline void ogTrace(const char*, ...) {}
#endif

// Optional audio archives (KM_Speech*PL.mod, KM_Sound.mod, Sounds*.vdf,
// KM_Music.mod) live in <game>/audio so the main data.pak stays small.  Expose
// them in the materialized VFS root's Data/ directory before OpenGothic scans
// its archives.  Symlinks avoid a second multi-gigabyte copy on the SD card.
static size_t linkExternalAudioArchives(const std::string& root, const char* pakPath) {
  if (pakPath == nullptr || *pakPath == '\0') return 0;
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path pak = fs::absolute(fs::path(pakPath), ec);
  if (ec) return 0;
  const fs::path audioDir = pak.parent_path() / "audio";
  if (!fs::is_directory(audioDir, ec) || ec) return 0;
  const fs::path dataDir = fs::path(root) / "Data";
  fs::create_directories(dataDir, ec);
  if (ec) return 0;
  size_t linked = 0;
  for (fs::directory_iterator it(audioDir, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code fileEc;
    if (!it->is_regular_file(fileEc) || fileEc) {
      ec.clear();
      continue;
    }
    std::string ext = it->path().extension().string();
    for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (ext != ".mod" && ext != ".vdf") continue;
    const fs::path dst = dataDir / it->path().filename();
#ifdef G3DS_RG52
    // The score decoder reads this archive directly. Retire only the link
    // created by older builds, never a regular file in the user's Data tree.
    if(it->path().filename()=="KM_Music.mod") {
      if(fs::is_symlink(dst,fileEc) && fs::equivalent(dst,it->path(),fileEc))
        fs::remove(dst,fileEc);
      continue;
    }
#endif
    std::error_code linkEc;
    if (fs::exists(dst, linkEc)) {
      ++linked;
      continue;
    }
    fs::create_symlink(fs::absolute(it->path(), fileEc), dst, linkEc);
    if (linkEc) {
      linkEc.clear();
      fs::create_hard_link(it->path(), dst, linkEc);
    }
    if (linkEc) {
      linkEc.clear();
      fs::copy_file(it->path(), dst, fs::copy_options::skip_existing, linkEc);
    }
    if (!linkEc) ++linked;
  }
  return linked;
}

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
constexpr std::size_t kTinyPoolBytes = 512u * 1024u;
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
constexpr std::size_t kMidPoolBytes = 4u * 1024u * 1024u;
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

// libctru's threadCreate allocates the thread stack with newlib memalign,
// which bypasses the malloc wrappers above. When the 96 MiB ordinary heap is
// full and fragmented (the big worlds do this), memalign returns NULL even
// though the linear heap has tens of MiB free. Allocate memalign blocks from
// our pools/linear heap (never the fragmented ordinary heap) and keep a small
// header before the aligned pointer so free() can find the raw block. The
// range check makes reading the prefix safe for ordinary malloc pointers too.
constexpr uint64_t kMemalignMagic = 0x4D454D414C49474Eull; // "MEMALIGN"
struct alignas(8) MemalignHdr {
	uint64_t magic;
	uintptr_t base;
	uint32_t size;
};
static_assert(sizeof(MemalignHdr) % alignof(MemalignHdr) == 0,
              "MemalignHdr must keep its 8-byte alignment");
inline MemalignHdr* memalignHdr(void* p) {
	if (p == nullptr) return nullptr;
	const uintptr_t a = reinterpret_cast<uintptr_t>(p);
	bool inPool = isTinyPtr(p) || isMidPtr(p) || isBookPtr(p);
	if (!inPool && isLinearPtr(p)) {
		const uintptr_t lo = reinterpret_cast<uintptr_t>(__ctru_linear_heap);
		inPool = a >= lo + sizeof(MemalignHdr);
	}
	if (!inPool) return nullptr;
	if (isTinyPtr(p) && a < reinterpret_cast<uintptr_t>(gTinyPool) + sizeof(MemalignHdr)) return nullptr;
	if (isMidPtr(p) && a < reinterpret_cast<uintptr_t>(gMidPool) + sizeof(MemalignHdr)) return nullptr;
	if (isBookPtr(p) && a < reinterpret_cast<uintptr_t>(gBookPool) + sizeof(MemalignHdr)) return nullptr;
	auto* h = reinterpret_cast<MemalignHdr*>(a - sizeof(MemalignHdr));
	return h->magic == kMemalignMagic ? h : nullptr;
}

void* memalignRawAlloc(std::size_t sz, void* pc) {
	void* p = nullptr;
	if (sz <= kTinyMax) p = tinyAlloc(sz);
	if (!p && sz <= kMidBlock[kMidClasses - 1] - sizeof(TinyHdr)) p = midAlloc(sz);
	if (!p) p = linAllocRaw(sz);
	if (p && isLinearPtr(p) && !isTinyPtr(p) && !isMidPtr(p))
		reinterpret_cast<LinAllocHdr*>(linBaseOf(p))->site = noteLinFallback(pc, sz);
	return p;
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
		static bool firstFailDumped = false;
		if (!firstFailDumped) {
			firstFailDumped = true;
			dumpFbSites();
		}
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
	if (auto* h = memalignHdr(p)) {
		void* base = reinterpret_cast<void*>(h->base);
		h->magic = 0;
		__wrap_free(base);
		return;
	}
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
	if (auto* h = memalignHdr(p)) {
		const std::size_t old = h->size;
		void* np = __wrap_malloc(sz);
		if (!np) return nullptr;
		std::memcpy(np, p, old < sz ? old : sz);
		__wrap_free(p);
		return np;
	}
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
	if (auto* h = memalignHdr(p)) return h->size;
	if (isOurLinearPtr(p)) return reinterpret_cast<LinAllocHdr*>(linBaseOf(p))->size;
	if (isBookPtr(p)) return bookSize(p);
	if (isMidPtr(p)) return midSize(p);
	if (isTinyPtr(p)) return tinySize(p);
	return __real_malloc_usable_size(p);
}
extern "C" void* __real_memalign(std::size_t, std::size_t);
extern "C" void* __wrap_memalign(std::size_t alignment, std::size_t size) {
	if (alignment < 8) alignment = 8;
	if ((alignment & (alignment - 1)) != 0 || alignment > (std::size_t(1) << 30)) return nullptr;
	if (size == 0) size = 1;
	// Keep normal libc behaviour while the ordinary heap still works (and in
	// particular before the tiny/mid/linear pools are initialised at startup).
	if (void* real = __real_memalign(alignment, size)) return real;
	if (size > std::size_t(-1) - alignment - sizeof(MemalignHdr)) return nullptr;
	const std::size_t total = size + alignment + sizeof(MemalignHdr);
	void* raw = memalignRawAlloc(total, __builtin_return_address(0));
	if (raw == nullptr) {
		ogLog3ds("alloc: memalign fail align=%u size=%u lin=%u tiny=%u/%u mid=%u/%u",
		         unsigned(alignment), unsigned(size), unsigned(linearSpaceFree()),
		         unsigned(gTinyUsed), unsigned(kTinyPoolBytes),
		         unsigned(gMidUsed), unsigned(kMidPoolBytes));
		return nullptr;
	}
	const uintptr_t base = reinterpret_cast<uintptr_t>(raw);
	const uintptr_t aligned = (base + sizeof(MemalignHdr) + alignment - 1) & ~(uintptr_t(alignment) - 1);
	auto* h = reinterpret_cast<MemalignHdr*>(aligned - sizeof(MemalignHdr));
	h->magic = kMemalignMagic;
	h->base  = base;
	h->size  = uint32_t(size);
	return reinterpret_cast<void*>(aligned);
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

#ifdef G3DS_RG52
#include "../../../platform/rg52/timing.h"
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
#if defined(__3DS__) && !defined(G3DS_OG_VERBOSE_PROFILE)
	// Skip formatting the per-subsystem profiler dumps on retail hardware.
	// Keep the NPC scheduling checks alongside the main loop's run.perf.
	if (std::strncmp(fmt, "runtime.", 8) == 0 &&
	    std::strncmp(fmt, "runtime.bubble ", 15) != 0 &&
	    std::strncmp(fmt, "runtime.schedule ", 17) != 0)
		return;
#endif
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

#ifdef __3DS__
namespace {
alignas(8) uint8_t gRawThreadStack[0x2000];
volatile uint32_t gRawThreadRan = 0;

void rawThreadEntry(void*) {
	gRawThreadRan = 1;
	__sync_synchronize();
	svcExitThread();
}

// Bypasses libctru's memalign so the result is the kernel's verdict alone:
// 0 means core/priority/thread slots are allowed, 0xD9001BEA means core2
// was denied by the exheader kernel flags.
Result rawThreadTest(int core, int prio, uint32_t* ran) {
	gRawThreadRan = 0;
	Handle h = 0;
	u32* top = reinterpret_cast<u32*>(gRawThreadStack + sizeof(gRawThreadStack));
	Result rc = svcCreateThread(&h, &rawThreadEntry, 0, top, prio, core);
	if (R_SUCCEEDED(rc)) {
		(void)svcWaitSynchronization(h, U64_MAX);
		(void)svcCloseHandle(h);
	}
	if (ran) *ran = gRawThreadRan;
	return rc;
}

void logThreadCreateFailure(const char* what, int core, int prio, uint32_t stackSize) {
	bool isNew = false;
	const Result aptRes = APT_CheckNew3DS(&isNew);
	s32 curPrio = -1;
	(void)svcGetThreadPriority(&curPrio, CUR_THREAD_HANDLE);
	const s32 nCore = isNew ? 4 : 2;
	u8 pmask[4] = {}, tmask[4] = {};
	const Result pmRes = svcGetProcessAffinityMask(pmask, CUR_PROCESS_HANDLE, nCore);
	const Result tmRes = svcGetThreadAffinityMask(tmask, CUR_THREAD_HANDLE, nCore);
	s32 ideal = -1;
	const Result idRes = svcGetThreadIdealProcessor(&ideal, CUR_THREAD_HANDLE);
	u32 raw2Ran = 0, raw0Ran = 0;
	const Result raw2 = isNew ? rawThreadTest(2, prio, &raw2Ran) : Result(0);
	const Result raw0 = rawThreadTest(0, prio, &raw0Ran);
	const struct mallinfo mi = mallinfo();
	const char* brk = static_cast<const char*>(sbrk(0));
	ogDiag("%s failed: core=%d stack=%u prio=0x%02x curPrio=0x%02x new3ds=%d apt=%08x",
	       what, core, unsigned(stackSize), unsigned(prio), unsigned(curPrio),
	       isNew ? 1 : 0, unsigned(aptRes));
	ogDiag("thread diag: pmask=%02x,%02x,%02x,%02x(%08x) tmask=%02x,%02x,%02x,%02x(%08x) ideal=%d(%08x)",
	       pmask[0], pmask[1], pmask[2], pmask[3], unsigned(pmRes),
	       tmask[0], tmask[1], tmask[2], tmask[3], unsigned(tmRes),
	       int(ideal), unsigned(idRes));
	ogDiag("thread diag: raw svcCreateThread(core2)=%08x ran=%u core0=%08x ran=%u heap=%u/%u free=%u ord=%u lin=%u/%u",
	       isNew ? unsigned(raw2) : 0xFFFFFFFFu, unsigned(raw2Ran),
	       unsigned(raw0), unsigned(raw0Ran),
	       unsigned(brk - fake_heap_start), unsigned(fake_heap_end - fake_heap_start),
	       unsigned(mi.fordblks), unsigned(mi.ordblks),
	       unsigned(linearSpaceFree()), unsigned(__ctru_linear_heap_size));
	if (isNew) {
		if (R_SUCCEEDED(raw2))
			ogDiag("thread diag: core2 SVC allowed -> failure is libctru/stack allocation, not exheader flag 0x2000");
		else if (unsigned(raw2) == 0xD9001BEAu)
			ogDiag("thread diag: core2 denied by kernel (0xD9001BEA): exheader kernel flag 0x2000 missing/inactive");
		else
			ogDiag("thread diag: core2 svcCreateThread error %08x", unsigned(raw2));
	}
}
} // namespace
#endif

namespace {

#ifdef __3DS__
std::string siblingPakPath(std::string_view pakPath, const char* file) {
	if (pakPath.empty() || file == nullptr || !*file) return {};
	std::string p(pakPath);
	const size_t slash = p.find_last_of("/\\");
	const std::string dir = slash == std::string::npos ? std::string() : p.substr(0, slash + 1);
	const std::string candidate = dir + file;
	std::error_code ec;
	if (std::filesystem::exists(candidate, ec) && !ec) return candidate;
	return {};
}

// "ARCHOLOS_MAINLAND.ZEN" -> "archolos_mainland" (the Legacy world/<name>
// asset name used by the baked music zones).
std::string legacyWorldAsset(std::string_view world) {
	std::string_view base = world;
	const size_t slash = base.find_last_of("/\\");
	if (slash != std::string_view::npos) base = base.substr(slash + 1);
	const size_t dot = base.rfind('.');
	if (dot != std::string_view::npos) base = base.substr(0, dot);
	std::string out(base);
	for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return out;
}
#endif

} // namespace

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
#ifdef __3DS__
	// OpenGothic's GameMusic plays DirectMusic .sgt segments and its producer
	// is not mixed by the 3DS Tempest adapter; Archolos 2.0 ships .OGA tracks in
	// music.pak.  The port's Legacy g3::Music reads exactly that archive and
	// uses the platform AudioOut, so the runtime drives it for 2.0 zone music
	// and MUSIC_OVERRIDETRACK as well.
	std::unique_ptr<g3::Music> legacyMusic;
	std::unique_ptr<g3::Pak> musicZonePakA;
	std::unique_ptr<g3::Pak> musicZonePakB;
	std::string legacyMusicWorld;
	std::unique_ptr<g3::VideoPlayer> videoPlayer;
#endif
	bool videoPlaying = false;
	bool videoReturnsToMenu = false;
	bool pendingVideoPlay = false;
	std::string pendingVideoName;
	double videoFallbackMs = 0.0;
	double videoFallbackDurationMs = 0.0;
	float videoHold = 0.0f;
	uint64_t lastMusicOverrideSerial = 0;
	std::unique_ptr<KeyCodec> keyCodec;
	std::unique_ptr<InventoryMenu> inventory;
	std::unique_ptr<DialogMenu> dialogs;
	std::unique_ptr<PlayerControl> playerControl;
	std::unique_ptr<PortUi> portUi;
	bool actionSwallowed = false;

	OpenGothicPresenter presenter;
	std::unique_ptr<LegacyScene> legacy;
	std::string legacyPak;
#ifdef __3DS__
	// Legacy chunks are preloaded on the first render call, after the first
	// tick has released the startup collision cache (see ensureLegacyPreloaded).
	bool legacyPreloadPending = false;
#endif
	std::string collisionDir;
	bool legacyWanted = true;
	g3::Settings settings;
	g3::Menu menu;
	g3::Ui ui;
#ifdef __3DS__
	LegacyFrameSnapshot renderFrames[2];
	g3::Ui renderUi[2];
	Thread renderThread = nullptr;
	// Handshake with the render thread: libctru LightLock + polled flags.
	// libctru's CondVar/LightEvent path is avoided here on purpose: it also
	// gives explicit timeouts and a stage a watchdog/log can report.
	LightLock renderLock = 1;
	volatile bool renderThreadRunning = false;
	volatile bool renderThreadDisabled = false;
	volatile bool renderThreadHung = false;
	volatile bool renderQuit = false;
	volatile bool renderReady = false;
	volatile int  renderPendingIdx = 0;
	volatile uint64_t renderPendingSeq = 0;
	volatile uint8_t renderPendingFrameId = 0;
	volatile uint64_t renderSeq = 0;
	volatile uint64_t renderDone = 0;
	volatile bool renderFailed = false;
	volatile float renderLastFrameMs = 0.f;
	volatile uint32_t renderBeat = 0;
	volatile const char* renderStage = "idle";
	uint32_t renderLegacyLogFrames = 0;
	bool parallelProbeDone = false;
	bool parallelProbeOk = false;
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
		if (!isNew) {
			ogDiag("render: core probe skipped (new3ds=0 apt=%08x)", unsigned(aptRes));
			return false;
		}
		Thread th = threadCreate(&Impl::coreProbeThread, &p, 0x4000, 0x30, 2, false);
		if (th == nullptr) {
			logThreadCreateFailure("render: core probe threadCreate(core2)", 2, 0x30, 0x4000);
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
	g3::StartMenu startMenu;
	bool startMenuActive = false;
	bool startMenuLoaded = false;
	bool swallowMenuButtons = false;
	bool creditsFromStartMenu = false;
	std::string startMenuToast;
	float startMenuToastTime = 0.0f;
	std::string settingsPath;
	std::string saveDir;
	std::string menuMessage;
	std::string lastSaveError;
	std::array<g3::SaveInfo, g3::SAVE_ALL> saveSlots {};
	std::array<std::string, g3::SAVE_ALL> saveSlotReasons {};
	std::array<bool, g3::SAVE_ALL> saveSlotCompatible {};
	g3::SaveMenuView saveMenuView {};
	bool hasPendingSave = false;
	bool hasPendingLoad = false;
	std::string pendingSaveSlot, pendingSaveName, pendingLoadSlot;

	uint32_t width = 400, height = 240;
	float fpsElapsed = 0, displayedFps = 0;
	unsigned fpsFrames = 0;
	bool active = false;
	uint32_t prevButtons = 0;
	std::vector<int> dmaActiveKeys;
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
	std::string cachedWorldDisplay;
	std::string cachedVersion;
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
		prevButtons = 0;
	}

	bool isArcholos2Session() const {
		if (!gothic) return false;
		GameSession* sess = gothic->gameSession();
		if (sess == nullptr) return false;
		GameScript* script = sess->script();
		return script != nullptr && g3::og::archolosIsArcholos2(script);
	}

	void drawMenuOverlayLines(g3::Ui& ui) const {
		if (menu.page() == g3::Menu::PAGE_MAIN && portUi && portUi->hasCreditsAssets())
			ui.text(g3::gfx::SCREEN_W / 2, 0, "X: Credits", 0xE8C77AFFu, g3::ui::TEXT, g3::ui::CENTER);
		if (menu.page() == g3::Menu::PAGE_GAME && isArcholos2Session()) {
			const g3::og::HardcoreMode mode = g3::og::readHardcoreModeFromSettings();
			char line[96];
			std::snprintf(line, sizeof(line), "Hardcore: %s  [X]", g3::og::hardcoreModeName(mode));
			ui.text(g3::gfx::SCREEN_W / 2, 0, line, 0xE8C77AFFu, g3::ui::TEXT, g3::ui::CENTER);
		}
	}

	static int parseArcholosKeyCode(std::string_view s) {
		if (s.size() < 4) return 0;
		int code = 0;
		for (size_t i = 0; i < 4; ++i) {
			const char c = s[i];
			int v = 0;
			if (c >= '0' && c <= '9') v = c - '0';
			else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
			else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
			else return 0;
			code = (code << 4) | v;
		}
		return code;
	}

	// Archolos 2.0 GAME_KEYEVENT / MEM_KeyState: keep the set of key codes
	// currently held (from [KEYS]) and send both press and release events.
	void updateArcholosKeyState(Gothic& g, uint32_t cur, bool active) {
		GameSession* sess = g.gameSession();
		GameScript* script = sess != nullptr ? sess->script() : nullptr;
		if (script == nullptr) {
			dmaActiveKeys.clear();
			return;
		}
		std::vector<int> codes;
		auto add = [&](const char* name) {
			const int code = parseArcholosKeyCode(Gothic::settingsGetS("KEYS", name));
			if (code > 0 && std::find(codes.begin(), codes.end(), code) == codes.end())
				codes.push_back(code);
		};
		if (active) {
			const bool zl = (cur & OGButton_Cycle) != 0;
			const bool zr = (cur & OGButton_Focus) != 0;
			if (cur & OGButton_Forward) add("keyUp");
			if (cur & OGButton_Back) add("keyDown");
			if (cur & OGButton_Left) add("keyStrafeLeft");
			if (cur & OGButton_Right) add("keyStrafeRight");
			if (cur & OGButton_RotateL) add("keyLeft");
			if (cur & OGButton_RotateR) add("keyRight");
			if (cur & OGButton_Jump) add("keySMove");
			if (cur & OGButton_Action) add("keyAction");
			if (cur & OGButton_Weapon) add("keyWeapon");
			if (cur & OGButton_Parade) add("keyParade");
			if (cur & OGButton_Walk) add("keySlow");
			if (cur & OGButton_Sneak) add("keySneak");
			if (cur & OGButton_ActionLeft) add("keyActionLeft");
			if (cur & OGButton_ActionRight) add("keyActionRight");
			if (cur & OGButton_LookBack) add("keyLook");
			if (cur & OGButton_FirstPerson) add("keyLookFP");
			if (cur & OGButton_DpadUp) {
				if (zr) add("keyAttackSummon");
				else if (zl) add("keyAmbientVobs");
				else if ((cur & OGButton_Action) == 0) add("keyTorch");
			}
			if (cur & OGButton_DpadDown) {
				if (zr) add("keyAcrobatic");
			}
			if (cur & OGButton_DpadLeft) {
				if (zr) add("keyKillSummon");
				else add("keyLeft");
			}
			if (cur & OGButton_DpadRight) {
				if (zr) add("keyPassiveSummon");
				else add("keyRight");
			}
		}
		for (int code : dmaActiveKeys) {
			if (std::find(codes.begin(), codes.end(), code) == codes.end())
				script->dmaKeyState(code, false);
		}
		for (int code : codes) {
			if (std::find(dmaActiveKeys.begin(), dmaActiveKeys.end(), code) == dmaActiveKeys.end()) {
				script->dmaKeyState(code, true);
				script->dmaKey(code);
			}
		}
		dmaActiveKeys = std::move(codes);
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
	// Archolos 2.0 C_CANFOCUSNPC: filter NPC-targeted target selection too.
			for (uint32_t i = 0; i < count; ++i) {
				Npc* n = w->npcById(i);
				if (n == nullptr || n == pl || n == except || n->isPlayer() || n->isDown()) continue;
				if (pl->isEnemy(*n) != wantEnemy) continue;
				if (!g3::og::isValidSpellTargetForPlayer(*pl, *n)) continue;
				if (!w->script().dmaCanFocusNpc(*n, pl->weaponState() != WeaponState::NoWeapon)) continue;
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
			if (!g3::og::isValidSpellTargetForPlayer(*pl, *n)) continue;
			if (!g3::og::archolosCanFocusNpc(&w->script(), *n)) continue;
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
			if (f.npc != nullptr && f.npc != pl && !f.npc->isDown() &&
			    g3::og::isValidSpellTargetForPlayer(*pl, *f.npc) &&
			    w->script().dmaCanFocusNpc(*f.npc, pl->weaponState() != WeaponState::NoWeapon)) {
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
			if (valid) valid = g3::og::isValidSpellTargetForPlayer(*pl, *lockedTarget);
			if (valid) valid = w->script().dmaCanFocusNpc(*lockedTarget, pl->weaponState() != WeaponState::NoWeapon);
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

	std::string contentVersionLabel() const {
		if (!gothic) return {};
		GameSession* sess = gothic->gameSession();
		GameScript* script = sess != nullptr ? sess->script() : nullptr;
		if (script == nullptr) return cachedVersion;
		auto& vm = script->getVm();
		std::string v = g3::og::vmSymbolString(vm, "GAME_VERSION_NAME");
		if (!v.empty()) return v;
		// Fallback for a stripped DAT: derive the mod version from the profile.
		const g3::og::ContentProfile profile =
		    g3::og::detectContentProfile(vm, int(gothic->version().game));
		if (profile == g3::og::ContentProfile::Archolos2) return "v2.0";
		if (profile == g3::og::ContentProfile::Archolos1) return "v1.2.11";
		return cachedVersion;
	}

	void updateWorldDisplayName() {
		cachedVersion.clear();
		if (!gothic) {
			cachedWorldDisplay.clear();
			return;
		}
		GameSession* sess = gothic->gameSession();
		GameScript* script = sess != nullptr ? sess->script() : nullptr;
		if (script != nullptr) {
			auto& vm = script->getVm();
			cachedVersion = g3::og::vmSymbolString(vm, "GAME_VERSION_NAME");
			if (cachedVersion.empty()) {
				const g3::og::ContentProfile profile =
				    g3::og::detectContentProfile(vm, int(gothic->version().game));
				if (profile == g3::og::ContentProfile::Archolos2) cachedVersion = "v2.0";
				else if (profile == g3::og::ContentProfile::Archolos1) cachedVersion = "v1.2.11";
			}
		}
		World* w = gothic->world();
		if (w == nullptr) {
			cachedWorldDisplay.clear();
			return;
		}
		// GETWORLDNAME is only a display name (localized zone/level name);
		// cachedWorld stays the technical world name used for loading and
		// LegacyScene probing.
		cachedWorldDisplay = script != nullptr ? script->dmaSaveWorldName(w->name()) : std::string(w->name());
		if (cachedWorldDisplay.empty()) cachedWorldDisplay = std::string(w->name());
	}

	std::string menuStatusLine() const {
		const std::string& worldLabel = cachedWorldDisplay.empty() ? cachedWorld : cachedWorldDisplay;
		const std::string ver = contentVersionLabel();
		std::string out = worldLabel.empty() ? "OpenGothic" : worldLabel;
		if (!ver.empty()) {
			if (!out.empty()) out += "  ";
			out += ver;
		}
		return out;
	}

	void refreshWorldInfo() {
		cachedWorld.clear();
		cachedWorldDisplay.clear();
		cachedVersion.clear();
		cachedNpcs = 0;
		cachedHero = false;
		prevButtons = 0;
		if (!gothic) return;
		if (World* w = gothic->world()) {
			cachedWorld = std::string(w->name());
			updateWorldDisplayName();
			cachedNpcs = w->npcCount();
		}
		cachedHero = gothic->player() != nullptr;
	}

	void openStartMenu() {
		menu.close();
		menuOpen = false;
		menuMessage.clear();
		lastSaveError.clear();
		if (!startMenuLoaded) {
			g3::Pak* pak = portUi ? portUi->pak() : nullptr;
			if (pak != nullptr) startMenu.load(*pak, true);
			startMenuLoaded = true;
		}
		refreshSaveSlots();
		const bool canContinue =
		    saveSlots[0].used && saveSlots[0].readable && saveSlotCompatible[0];
		startMenu.open(canContinue);
		startMenuActive = true;
		videoReturnsToMenu = false;
		startMenuToast.clear();
		startMenuToastTime = 0.0f;
		swallowMenuButtons = false;
		prevButtons = 0;
		OG_LOG("start menu: active items=%d script=%d background=%d frame=%d continue=%d",
		       startMenu.count(), int(startMenu.fromScript()), int(startMenu.hasBackground()),
		       int(startMenu.hasFrame()), int(canContinue));
	}

	void closeStartMenu() {
		if (!startMenuActive) return;
		startMenuActive = false;
		videoReturnsToMenu = false;
		menu.close();
		menuOpen = false;
		menuMessage.clear();
		startMenu.close();
		startMenu.release();
		startMenuLoaded = false;
		startMenuToast.clear();
		startMenuToastTime = 0.0f;
		swallowMenuButtons = true;
#ifdef __3DS__
		if (legacyMusic) legacyMusic->setSystemTheme(nullptr);
#endif
		OG_LOG("start menu: closed");
	}

	// ---- video playback / subtitles -----------------------------------
	bool playVideosSetting() const {
		return g3::og::parsePlayVideosSetting(Gothic::settingsGetS("GAME", "playVideos"));
	}

	void onVideoSignal(std::string_view name) {
		if (!playVideosSetting()) {
			OG_LOG("video skipped (GAME.playVideos=0): %.*s", int(name.size()), name.data());
			return;
		}
		pendingVideoName = std::string(name);
		pendingVideoPlay = true;
	}

	bool startVideoPlayback(const std::string& name) {
		if (!playVideosSetting()) return false;
#ifdef __3DS__
		if (videoPlayer && videoPlayer->ready() && videoPlayer->has(name.c_str())) {
			const float vol = std::clamp(float(std::max(settings.musicVolume, settings.voiceVolume)) / 10.0f,
			                             0.0f, 1.0f);
			videoPlayer->setVolume(vol);
			if (videoPlayer->start(name.c_str())) {
				videoPlaying = true;
				videoHold = 0.5f;
				videoFallbackMs = 0.0;
				videoFallbackDurationMs = 0.0;
				if (portUi) portUi->startVideoOverlay(name);
				if (legacyMusic) legacyMusic->suspend(true);
				OG_LOG("video start: %s", name.c_str());
				return true;
			}
		}
		OG_LOG("video unavailable: %s", name.c_str());
		return false;
#else
		if (portUi) {
			portUi->startVideoOverlay(name);
			const uint32_t dur = portUi->videoSubtitleDurationMs();
			if (dur > 0) {
				videoPlaying = true;
				videoHold = 0.5f;
				videoFallbackMs = 0.0;
				videoFallbackDurationMs = double(dur) + 500.0;
				OG_LOG("video fallback overlay: %s", name.c_str());
				return true;
			}
			portUi->stopVideoOverlay();
		}
		return false;
#endif
	}

	void stopVideoPlayback() {
		if (!videoPlaying) return;
		videoPlaying = false;
		videoHold = 0.0f;
		videoFallbackMs = 0.0;
		videoFallbackDurationMs = 0.0;
#ifdef __3DS__
		if (videoPlayer) videoPlayer->stop();
		if (legacyMusic) legacyMusic->suspend(false);
#endif
		if (portUi) portUi->stopVideoOverlay();
	}

#ifdef __3DS__
	void initVideoPlayer(const char* pakPath, const char* legacyPath) {
		if (videoPlayer) {
			videoPlayer->shutdown();
			videoPlayer.reset();
		}
		std::string vpath = siblingPakPath(pakPath, "video.pak");
		if (vpath.empty()) vpath = siblingPakPath(legacyPath, "video.pak");
		if (vpath.empty()) {
			OG_LOG("video: video.pak not found");
			return;
		}
		auto vp = std::make_unique<g3::VideoPlayer>();
		if (vp->init(vpath.c_str(), PortEngine::audioOut())) {
			videoPlayer = std::move(vp);
			OG_LOG("video: %s ok", vpath.c_str());
		} else {
			OG_LOG("video: %s init failed", vpath.c_str());
		}
	}

	void initLegacyMusicBackend(const char* pakPath, const char* legacyPath) {
		legacyMusic.reset();
		musicZonePakA.reset();
		musicZonePakB.reset();
		legacyMusicWorld.clear();
		lastMusicOverrideSerial = 0;
		std::string mp = siblingPakPath(pakPath, "music.pak");
		if (mp.empty()) mp = siblingPakPath(legacyPath, "music.pak");
		if (mp.empty()) {
			OG_LOG("music: music.pak not found");
			return;
		}
		auto openPak = [](const char* path) -> std::unique_ptr<g3::Pak> {
			if (path == nullptr || !*path) return nullptr;
			auto p = std::make_unique<g3::Pak>();
			if (p->open(path)) return p;
			return nullptr;
		};
		musicZonePakA = openPak(pakPath);
		if (legacyPath != nullptr && pakPath != nullptr && std::strcmp(legacyPath, pakPath) != 0)
			musicZonePakB = openPak(legacyPath);
		auto m = std::make_unique<g3::Music>();
		if (m->init(mp.c_str(), nullptr, PortEngine::audioOut(), true)) {
			m->setVolume(std::clamp(float(settings.musicVolume) / 10.0f, 0.0f, 1.0f));
			legacyMusic = std::move(m);
			OG_LOG("music: %s ok (legacy g3::Music backend)", mp.c_str());
		} else {
			OG_LOG("music: %s init failed", mp.c_str());
		}
	}

	void updateLegacyMusic(float dt, Gothic& g) {
		if (!legacyMusic) return;
		const g3::og::MusicOverrideCommand ov = g3::og::musicOverrideSnapshot();
		if (ov.serial != lastMusicOverrideSerial) {
			lastMusicOverrideSerial = ov.serial;
			if (ov.active) {
				const std::string stem = g3::og::musicTrackStem(ov.trackFile, ov.trackName);
				if (!stem.empty()) {
					legacyMusic->setSystemTheme(stem.c_str());
					OG_LOG("music override: %s (%s) -> %s", ov.trackName.c_str(), ov.trackFile.c_str(),
					       stem.c_str());
				} else {
					legacyMusic->setSystemTheme(nullptr);
					OG_LOG("music override unresolved: %s (%s)", ov.trackName.c_str(), ov.trackFile.c_str());
				}
			} else {
				legacyMusic->setSystemTheme(nullptr);
				OG_LOG("music override disabled");
			}
		}

		GameSession* sess = g.gameSession();
		World* w = g.world();
		const std::string asset = legacyWorldAsset(w != nullptr ? std::string_view(w->name()) : std::string_view(cachedWorld));
		if (!asset.empty() && asset != legacyMusicWorld) {
			const std::string entry = "world/" + asset + "/music";
			g3::Pak* use = nullptr;
			if (musicZonePakA && musicZonePakA->find(entry.c_str())) use = musicZonePakA.get();
			else if (musicZonePakB && musicZonePakB->find(entry.c_str())) use = musicZonePakB.get();
			else if (musicZonePakA) use = musicZonePakA.get();
			else if (musicZonePakB) use = musicZonePakB.get();
			if (use) legacyMusic->enterWorld(*use, asset.c_str());
			legacyMusicWorld = asset;
		}

		legacyMusic->setVolume(std::clamp(float(settings.musicVolume) / 10.0f, 0.0f, 1.0f));
		float hours = 12.0f;
		if (sess != nullptr) {
			const gtime t = sess->time();
			hours = float(t.hour()) + float(t.minute()) / 60.0f;
		}
		g3::Vec3 pos {};
		if (Camera* cam = g.camera()) {
			const Camera::ListenerPos lp = cam->listenerPosition();
			pos.x = lp.pos.x;
			pos.y = lp.pos.y;
			pos.z = lp.pos.z;
		}
		legacyMusic->update(dt, pos, hours, g3::MUSIC_CALM);
	}

	void drawVideoFrame(g3::Ui& ui) {
		const int W = 400, H = 240;
		ui.rect(0, 0, W, H, 0x000000FFu);
		if (!videoPlayer) return;
		g3::gfx::Texture* t = videoPlayer->texture();
		if (t == nullptr) return;
		const int vw = int(videoPlayer->width());
		const int vh = int(videoPlayer->height());
		if (vw <= 0 || vh <= 0) return;
		const float s = std::min(float(W) / float(vw), float(H) / float(vh));
		const int dw = std::max(1, int(float(vw) * s));
		const int dh = std::max(1, int(float(vh) * s));
		const int x0 = (W - dw) / 2, y0 = (H - dh) / 2;
		ui.picture(t, vw, vh, x0, y0, x0 + dw, y0 + dh, 0xFFFFFFFFu);
	}
#else
	void drawVideoFrame(g3::Ui& ui) {
		const int W = 400, H = 240;
		ui.rect(0, 0, W, H, 0x000000FFu);
	}
#endif

	// Draws the full-screen overlays that replace the world: the Legacy start
	// menu (options/load pages above its startscreen) and videos. Mirrors the
	// Legacy App::renderStartMenu/renderVideo path: a blank frame, no world.
	bool renderOverlayOnly(uint8_t frameId) {
		(void)frameId;
		try {
			if (!ui.ready()) return true;
			g3::gfx::FrameDesc fd {};
			fd.view = g3::viewLH(g3::Vec3 {0, 0, 0}, 0, 0);
			fd.fovY = 1.0472f;
			fd.zNear = 10.0f;
			fd.zFar = 1000.0f;
			fd.fogStart = 900.0f;
			fd.fogEnd = 1000.0f;
			fd.dayLight[0] = fd.dayLight[1] = fd.dayLight[2] = 1.0f;
			const auto drawScreen = [&]() {
				g3::gfx::setPass(g3::gfx::PASS_SKY);
				if (!ui.ready()) return;
				if (portUi && portUi->creditsActive()) {
					if (gothic) portUi->drawTop(ui, *gothic);
				} else if (videoPlaying) {
					drawVideoFrame(ui);
					if (portUi && gothic) portUi->drawTop(ui, *gothic);
				} else if (startMenuActive) {
					startMenu.drawBackground(ui);
					if (menuOpen) {
						fillSaveMenuView(saveMenuView);
						menu.draw(ui, settings, nullptr,
						          menuMessage.empty() ? nullptr : menuMessage.c_str(), &saveMenuView);
						drawMenuOverlayLines(ui);
					} else {
						const std::string ver = contentVersionLabel();
						startMenu.draw(ui, ver.empty() ? nullptr : ver.c_str());
						if (startMenuToastTime > 0.0f && !startMenuToast.empty()) {
							const int W = g3::gfx::SCREEN_W;
							const int w = ui.measure(startMenuToast.c_str()) + 16;
							const int h = g3::Ui::lineHeight(g3::ui::TEXT);
							ui.rect(W / 2 - w / 2, 4, W / 2 + w / 2, 6 + h, 0x000000A0u);
							ui.text(W / 2, 5, startMenuToast.c_str(), g3::ui::WHITE, g3::ui::TEXT, g3::ui::CENTER);
						}
					}
				}
				ui.flush();
			};
			g3::gfx::frameBegin(fd);
			drawScreen();
			if (g3::gfx::stereoActive()) {
				g3::gfx::eyeBegin(fd);
				drawScreen();
			}
			g3::gfx::frameEnd();
			return true;
		} catch (const std::exception& e) {
			ogDiag("runtime overlay render exception: %s", e.what());
			return false;
		} catch (...) {
			ogDiag("runtime overlay render exception: unknown");
			return false;
		}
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

	static std::string slotFileName(int slot) {
		if (slot == 0) return "save_slot_0.sav";
		if (slot > 0 && slot <= g3::SAVE_SLOTS)
			return "save_slot_" + std::to_string(slot) + ".sav";
		return {};
	}

	void currentContentState(g3::og::ContentProfile& profile, int& gameVersion,
	                         bool& hardcore, bool& initialHardcore) const {
		profile = g3::og::ContentProfile::Unknown;
		gameVersion = 0;
		hardcore = initialHardcore = false;
		const int game = gothic ? int(gothic->version().game) : 2;
		GameScript* script = nullptr;
		if (gothic) {
			if (GameSession* sess = gothic->gameSession())
				script = sess->script();
		}
		if (script != nullptr) {
			auto& vm = script->getVm();
			profile = g3::og::detectContentProfile(vm, game);
			gameVersion = g3::og::vmSymbolInt(vm, "GAME_VERSION", 0);
			hardcore = g3::og::vmSymbolInt(vm, "HARDCORE", 0) != 0;
			initialHardcore = g3::og::vmSymbolInt(vm, "INITIALISHARDCORE", 0) != 0;
		} else {
			profile = game == 1 ? g3::og::ContentProfile::Gothic1 : g3::og::ContentProfile::Gothic2;
		}
	}

	bool readSlotFile(const std::string& path, SaveGameHeader& hdr, bool& hasMeta,
	                  g3::og::SaveContentMeta& meta, std::string& error) const {
		try {
			Tempest::RFile f(path);
			Serialize s(f);
			s.setEntry("header");
			s.read(hdr);
			if (hdr.version < Serialize::Version::MinVersion || hdr.version > Serialize::Version::Current) {
				error = "unsupported save format";
				return false;
			}
			if (hdr.world.empty()) {
				error = "invalid save header";
				return false;
			}
			hasMeta = g3::og::readSaveContentMeta(s, meta);
			return true;
		} catch (const std::exception&) {
			error = "invalid save header";
		} catch (...) {
			error = "invalid save header";
		}
		return false;
	}

	void refreshSaveSlots() {
		g3::og::ContentProfile curProfile;
		int curGameVersion = 0;
		bool curHardcore = false, curInitialHardcore = false;
		currentContentState(curProfile, curGameVersion, curHardcore, curInitialHardcore);
		std::error_code ec;
		for (int i = 0; i < g3::SAVE_ALL; ++i) {
			const size_t idx = size_t(i);
			saveSlots[idx] = g3::SaveInfo {};
			saveSlotReasons[idx].clear();
			saveSlotCompatible[idx] = true;
			if (i == g3::SAVE_AUTO) continue;
			const std::string file = slotFileName(i);
			const std::string path = slotPath(file);
			if (path.empty()) continue;
			if (!std::filesystem::exists(path, ec)) continue;
			saveSlots[idx].used = true;
			saveSlots[idx].readable = false;
			SaveGameHeader hdr;
			g3::og::SaveContentMeta meta;
			bool hasMeta = false;
			std::string err;
			if (!readSlotFile(path, hdr, hasMeta, meta, err)) {
				saveSlotCompatible[idx] = false;
				saveSlotReasons[idx] = "incompatible: " + (err.empty() ? std::string("damaged save header") : err);
				continue;
			}
			saveSlots[idx].readable = true;
			const g3::og::SaveCompatResult chk = g3::og::checkSaveCompatibility(
			    hasMeta, meta, int(hdr.isGothic2), hdr.version, curProfile, curGameVersion, curHardcore);
			std::string title = hdr.name;
			std::string world = (hasMeta && meta.displayWorld[0] != '\0') ? std::string(meta.displayWorld) : hdr.world;
			if (!chk.compatible) {
				saveSlotCompatible[idx] = false;
				saveSlotReasons[idx] = chk.reason.empty() ? "incompatible" : chk.reason;
				if (title.empty()) title = "(incompatible)";
				else title += " (incompatible)";
			}
			g3::copySaveTitle(saveSlots[idx].title, sizeof(saveSlots[idx].title), title.c_str());
			g3::copySaveTitle(saveSlots[idx].world, sizeof(saveSlots[idx].world), world.c_str());
			saveSlots[idx].day = int32_t(hdr.wrldTime.day());
			saveSlots[idx].timeOfDay = float(hdr.wrldTime.hour()) + float(hdr.wrldTime.minute()) / 60.0f;
			const uint64_t playMs = hdr.playTime;
			saveSlots[idx].playSeconds = uint32_t(std::min<uint64_t>(playMs / 1000u, 0xFFFFFFFFull));
			if (hdr.pcTime.tm_year > 70) {
				const std::time_t saved = std::mktime(&hdr.pcTime);
				if (saved > 0) saveSlots[idx].savedAt = int64_t(saved);
			}
		}
	}

	void fillSaveMenuView(g3::SaveMenuView& view) {
		view.slots = saveSlots.data();
		view.picture = nullptr;
		view.current = false;
		view.now = g3::SaveInfo {};
		if (menu.page() != g3::Menu::PAGE_SAVE) return;
		const int slot = menu.saveSlot();
		if (slot <= 0 || slot >= g3::SAVE_ALL) return;
		const g3::SaveInfo& info = saveSlots[size_t(slot)];
		if (info.used && info.readable) return;
		view.current = true;
		if (gothic) {
			if (World* w = gothic->world()) {
				const std::string label = cachedWorldDisplay.empty() ? std::string(w->name()) : cachedWorldDisplay;
				g3::copySaveTitle(view.now.world, sizeof(view.now.world), label.c_str());
			}
			if (GameSession* sess = gothic->gameSession()) {
				const gtime t = sess->time();
				view.now.day = int32_t(t.day());
				view.now.timeOfDay = float(t.hour()) + float(t.minute()) / 60.0f;
				view.now.playSeconds = uint32_t(std::min<uint64_t>(sess->tickCount() / 1000u, 0xFFFFFFFFull));
			}
		}
	}

	void syncLegacyWorldToCurrent() {
		if (!gothic || gothic->world() == nullptr) return;
		std::string actual = std::string(gothic->world()->name());
		std::string stem = actual;
		const size_t slash = stem.find_last_of("/\\");
		if (slash != std::string::npos) stem.erase(0, slash + 1);
		const size_t dot = stem.find_last_of('.');
		if (dot != std::string::npos) stem.erase(dot);
		for (char& c : stem) c = char(std::tolower(static_cast<unsigned char>(c)));
		if (legacy && legacy->worldName() == stem) return;
		if (legacy) {
			legacy->close();
			legacy.reset();
		}
		const bool legacyPossible =
		    legacyWanted && !legacyPak.empty() && !actual.empty() &&
		    LegacyScene::probe(legacyPak.c_str(), actual, portUi ? portUi->pak() : nullptr);
		PortEngine::setLegacyWorldEnabled(legacyPossible);
		presenter.setLegacyWorld(legacyPossible);
		OG_LOG("world change legacy=%d world=%s", int(legacyPossible), actual.c_str());
		if (legacyPossible) openLegacyForWorld(actual);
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

	void releasePhysicsForLegacy() {
#ifdef __3DS__
		// The collision caches can hold several MiB (blobs + sub-grids) from
		// startup path/waypoint queries. LegacyScene::open and its preload
		// need that room; the cache reloads chunks on demand after this.
		if (gothic == nullptr) return;
		GameSession* sess = gothic->gameSession();
		if (sess == nullptr || sess->world() == nullptr || sess->world()->physic() == nullptr) return;
		PortEngine::ogDiagMem("legacy pre-open");
		sess->world()->physic()->releasePhysicsCaches();
		PortEngine::ogDiagMem("legacy pre-open freed");
#endif
	}

	void ensureLegacyPreloaded() {
#ifdef __3DS__
		if (!legacyPreloadPending) return;
		legacyPreloadPending = false;
		if (!legacy || !legacy->active()) return;
		// The first tick can touch collision chunks across the whole world.
		// Release that cache before preloading Legacy chunks so the two never
		// compete for the small linear heap; collision reloads on demand.
		releasePhysicsForLegacy();
		if (Camera* lc = gothic ? gothic->camera() : nullptr) {
			const Tempest::Vec3 le = lc->originLwc();
			legacy->preload(le.x, le.y, le.z);
		}
		ogDiag("start: Legacy deferred preload done");
#endif
	}

	bool openLegacyForWorld(std::string_view worldName) {
#ifdef __3DS__
		if (!stopRenderThread()) return false;
#endif
		if (legacy) {
			legacy->close();
			legacy.reset();
		}
		if (!legacyWanted || legacyPak.empty() || worldName.empty()) {
			setLegacyPresenter(false);
			return false;
		}
		releasePhysicsForLegacy();
		auto leg = std::make_unique<LegacyScene>();
#ifdef __3DS__
		const bool legacyConsole = true;
#else
		const bool legacyConsole = false;
#endif
		const g3::Pak* sharedPak = portUi ? portUi->pak() : nullptr;
		if (leg->open(legacyPak.c_str(), worldName, settings, legacyConsole, sharedPak)) {
			legacy = std::move(leg);
			setLegacyPresenter(true);
#ifdef __3DS__
			legacyPreloadPending = true;
#else
			if (Camera* lc = gothic ? gothic->camera() : nullptr) {
				const Tempest::Vec3 le = lc->originLwc();
				legacy->preload(le.x, le.y, le.z);
			}
#endif
			OG_LOG("start: Legacy world ok world=%s", legacy->worldName().c_str());
			return true;
		}
		legacy.reset();
		setLegacyPresenter(false);
		OG_LOG("start: Legacy world open failed; using OpenGothic presenter");
		return false;
	}

	bool scriptMenuBlocked(const char* name) const {
		if (!gothic) return false;
		GameSession* sess = gothic->gameSession();
		if (sess == nullptr) return false;
		GameScript* script = sess->script();
		if (script == nullptr) return false;
		auto& vm = script->getVm();
		auto* sym = vm.find_symbol_by_name(name);
		if (sym == nullptr || sym->type() != zenkit::DaedalusDataType::INT || sym->count() == 0)
			return false;
		try {
			return sym->get_int() != 0;
		} catch (...) {
			return false;
		}
	}

	bool saveSlot(std::string_view slot, std::string_view name) {
		if (!active || !gothic) return false;
		if (scriptMenuBlocked("DISABLESAVEMENU")) {
			lastSaveError = "saving is disabled in cutscene";
			OG_LOG("save blocked: cutscene");
			return false;
		}
		GameSession* sess = gothic->gameSession();
		if (sess == nullptr || sess->world() == nullptr) return false;
		if (sess->script() != nullptr && sess->script()->dmaSaveDisabled()) {
			lastSaveError = "Saving is disabled by scripts";
			OG_LOG("save blocked: scripts (ENABLESAVEGAME)");
			return false;
		}
		const std::string path = slotPath(slot);
		if (path.empty()) return false;
		std::error_code ec;
		std::filesystem::create_directories(saveDir, ec);
		const std::string tmp = path + ".tmp";
		// Release renderer caches and the Legacy preload before serializing:
		// the 3DS heap is very tight and a save needs transient memory; both
		// rebuild on the next frame.
#ifdef __3DS__
		if (!stopRenderThread()) return false;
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
		lastSaveError.clear();
		PortEngine::ogDiagMem("save begin");
		try {
			{
				Tempest::WFile f(tmp);
				{
					Serialize s(f);
					Tempest::Pixmap preview;
					sess->save(s, name, preview);
				}
				if (!f.flush())
					throw std::runtime_error("unable to flush save file");
			}
			std::string replaceErr;
			if (g3::og::replaceSaveFileAtomically(tmp, path, &replaceErr)) {
				saved = true;
			} else {
				lastSaveError = replaceErr.empty() ? "save replace failed" : replaceErr;
				OG_LOG("save replace failed %s: %s", path.c_str(), lastSaveError.c_str());
			}
		} catch (const std::exception& e) {
			lastSaveError = e.what();
			OG_LOG("save failed %s: %s", slot.data(), e.what());
			PortEngine::ogDiagMem("save fail");
			std::filesystem::remove(tmp, ec);
		} catch (...) {
			lastSaveError = "unknown error";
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
		if (menuOpen) refreshSaveSlots();
		return true;
	}

	bool loadSlot(std::string_view slot) {
		if (!active || !gothic) return false;
		if (scriptMenuBlocked("DISABLEMENU")) {
			lastSaveError = "loading is disabled in cutscene";
			OG_LOG("load blocked: cutscene");
			return false;
		}
		if (GameSession* sess = gothic->gameSession(); sess != nullptr && sess->script() != nullptr &&
		    sess->script()->dmaLoadDisabled()) {
			lastSaveError = "Loading is disabled by scripts";
			OG_LOG("load blocked: scripts (ENABLELOADGAME)");
			return false;
		}
		stopVideoPlayback();
		if (portUi && portUi->creditsActive()) portUi->closeCredits();
		const std::string path = slotPath(slot);
		std::error_code ec;
		lastSaveError.clear();
		if (path.empty() || !std::filesystem::exists(path, ec)) {
			OG_LOG("load missing %s", slot.data());
			lastSaveError = "save slot is empty";
			return false;
		}
		// Validate the save header + content metadata before releasing the
		// current session (clearGame).  An incompatible/corrupt slot must
		// leave the running game untouched.
		SaveGameHeader hdr;
		g3::og::SaveContentMeta meta;
		bool hasMeta = false;
		std::string parseErr;
		if (!readSlotFile(path, hdr, hasMeta, meta, parseErr)) {
			lastSaveError = "incompatible: " + (parseErr.empty() ? std::string("invalid save header") : parseErr);
			OG_LOG("load invalid %s: %s", slot.data(), lastSaveError.c_str());
			return false;
		}
		const std::string loadedWorld = hdr.world;
		g3::og::ContentProfile curProfile;
		int curGameVersion = 0;
		bool curHardcore = false, curInitialHardcore = false;
		currentContentState(curProfile, curGameVersion, curHardcore, curInitialHardcore);
		const g3::og::SaveCompatResult compat = g3::og::checkSaveCompatibility(
		    hasMeta, meta, int(hdr.isGothic2), hdr.version, curProfile, curGameVersion, curHardcore);
		if (!compat.compatible) {
			lastSaveError = compat.reason.empty() ? "incompatible save" : compat.reason;
			OG_LOG("load rejected %s: %s (meta=%d profile=%s version=%d hardcore=%d)",
			       slot.data(), lastSaveError.c_str(), int(hasMeta),
			       g3::og::contentProfileName(curProfile), curGameVersion, int(curHardcore));
			return false;
		}
#ifdef __3DS__
		if (!stopRenderThread()) return false;
#endif
		presenter.reset();
		if (legacy) {
			legacy->close();
			legacy.reset();
		}
		setLegacyPresenter(false);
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
		// The save header world is the display name (GETWORLDNAME, e.g.
		// "Archolos") under the DMA layer; the technical world name needed by
		// the Legacy renderer lives in the session/game world.
		std::string actualWorld = hdr.world;
		if (gothic->world() != nullptr) actualWorld = std::string(gothic->world()->name());
		const bool legacyPossible =
		    legacyWanted && !legacyPak.empty() && !actualWorld.empty() &&
		    LegacyScene::probe(legacyPak.c_str(), actualWorld, portUi ? portUi->pak() : nullptr);
		PortEngine::setLegacyWorldEnabled(legacyPossible);
		presenter.setLegacyWorld(legacyPossible);
		OG_LOG("load legacy possible=%d world=%s (header=%s)", int(legacyPossible), actualWorld.c_str(),
		       loadedWorld.c_str());
		if (legacyPossible) openLegacyForWorld(actualWorld);
		if (portUi) portUi->reset();
		if (inventory) inventory->onWorldChanged();
		if (dialogs) dialogs->onWorldChanged();
		if (playerControl) playerControl->clearInput();
		clearControlState();
		refreshWorldInfo();
		menu.open(g3::Menu::PAGE_MAIN);
		menu.close();
		menuOpen = false;
		closeStartMenu();
		// A loaded game forgets the startup intro, as Legacy Game::restore does.
		pendingVideoPlay = false;
		pendingVideoName.clear();
		g3::og::clearVideoRequests();
		OG_LOG("load ok %s (%s) world=%s npcs=%u", slot.data(), path.c_str(),
		       cachedWorld.c_str(), unsigned(cachedNpcs));
		PortEngine::ogDiagMem("load complete");
		return true;
	}

	int processPendingIo() {
		if (hasPendingLoad) {
			std::string slot = std::move(pendingLoadSlot);
			pendingLoadSlot.clear();
			hasPendingLoad = false;
			if (slot.empty()) return 1;
			const bool ok = loadSlot(slot);
			(void)ok;
			OG_LOG("pending load %s: %s", slot.c_str(), ok ? "ok" : (lastSaveError.empty() ? "failed" : lastSaveError.c_str()));
			return 1;
		}
		if (hasPendingSave) {
			std::string slot = std::move(pendingSaveSlot);
			std::string name = std::move(pendingSaveName);
			pendingSaveSlot.clear();
			pendingSaveName.clear();
			hasPendingSave = false;
			if (slot.empty()) return 1;
			const bool ok = saveSlot(slot, name);
			(void)ok;
			OG_LOG("pending save %s: %s", slot.c_str(), ok ? "ok" : (lastSaveError.empty() ? "failed" : lastSaveError.c_str()));
			return 1;
		}
		return 0;
	}

	void onSaveGameSignal(std::string_view slot, std::string_view name) {
		// Signals can arrive while the Daedalus VM is executing a script
		// function; serialize on the next safe frame boundary instead.
		pendingSaveSlot = std::string(slot);
		pendingSaveName = std::string(name);
		hasPendingSave = true;
	}
	void onLoadGameSignal(std::string_view slot) {
		pendingLoadSlot = std::string(slot);
		hasPendingLoad = true;
	}

#ifdef __3DS__
	static void renderThreadTrampoline(void* arg) {
		static_cast<Impl*>(arg)->renderThreadMain();
	}

	bool startRenderThread() {
		LightLock_Lock(&renderLock);
		if (renderThreadRunning) { LightLock_Unlock(&renderLock); return true; }
		if (renderThreadDisabled || renderThreadHung) { LightLock_Unlock(&renderLock); return false; }
		if (!parallelProbeOk) {
			renderThreadDisabled = true;
			LightLock_Unlock(&renderLock);
			ogDiag("render: core probe not parallel; staying synchronous");
			return false;
		}
		renderQuit = false;
		renderReady = false;
		renderFailed = false;
		renderSeq = 0;
		renderDone = 0;
		renderPendingSeq = 0;
		renderPendingIdx = 0;
		renderPendingFrameId = 0;
		renderLastFrameMs = 0.f;
		renderStage = "starting";
		renderBeat++;
		bool isNew = false;
		const Result aptRes = APT_CheckNew3DS(&isNew);
		s32 mainPrio = 0x30;
		(void)svcGetThreadPriority(&mainPrio, CUR_THREAD_HANDLE);
		if (mainPrio < 0x18 || mainPrio > 0x3F) mainPrio = 0x30;
		if (isNew) {
			renderThread = threadCreate(&Impl::renderThreadTrampoline, this, 0x30000, mainPrio, 2, false);
			if (renderThread != nullptr) {
				renderThreadRunning = true;
				LightLock_Unlock(&renderLock);
				ogDiag("render: parallel render thread started core=2 prio=0x%02x stack=%u", unsigned(mainPrio), 0x30000u);
				return true;
			}
			logThreadCreateFailure("render: render thread threadCreate(core2)", 2, mainPrio, 0x30000);
		} else {
			ogDiag("render: New3DS not detected for render thread (new3ds=0 apt=%08x)", unsigned(aptRes));
		}
		// Core 1 is the system core, but one thread is allowed after
		// APT_SetAppCpuTimeLimit. It is still a real second core, unlike core 0.
		const Result limitRes = APT_SetAppCpuTimeLimit(50);
		if (R_SUCCEEDED(limitRes)) {
			const s32 p1 = mainPrio < 0x3F ? mainPrio + 1 : 0x3F;
			renderThread = threadCreate(&Impl::renderThreadTrampoline, this, 0x30000, p1, 1, false);
			if (renderThread != nullptr) {
				renderThreadRunning = true;
				LightLock_Unlock(&renderLock);
				ogDiag("render: render thread fallback started core=1 prio=0x%02x stack=%u", unsigned(p1), 0x30000u);
				return true;
			}
			logThreadCreateFailure("render: render thread threadCreate(core1)", 1, p1, 0x30000);
		} else {
			ogDiag("render: APT_SetAppCpuTimeLimit failed for core1 fallback (%08x)", unsigned(limitRes));
		}
		// A render thread on core 0 would only time-slice with the main thread:
		// buildSnapshot and renderFrameNow are serialized by renderAsync anyway,
		// so it would add latency instead of overlapping logic and rendering.
		renderThreadDisabled = true;
		renderStage = "sync";
		LightLock_Unlock(&renderLock);
		ogDiag("render: no separate core available; staying synchronous (core0 worker would only time-slice main)");
		return false;
	}

	bool stopRenderThread() {
		Thread th = nullptr;
		LightLock_Lock(&renderLock);
		if (!renderThreadRunning) {
			renderThreadHung = false;
			LightLock_Unlock(&renderLock);
			return true;
		}
		renderQuit = true;
		th = renderThread;
		const uint64_t t0 = uint64_t(g3::sys::timeMs());
		LightLock_Unlock(&renderLock);
		ogTrace("render: stop requested stage=%s beat=%u done=%llu seq=%llu",
		        renderStage, unsigned(renderBeat), (unsigned long long)renderDone, (unsigned long long)renderSeq);
		if (th != nullptr) {
			const Result jr = threadJoin(th, 3000000000ULL); // 3 s timeout
			if (R_FAILED(jr)) {
				const unsigned long long waited = uint64_t(g3::sys::timeMs() - double(t0));
				ogDiag("render: stop TIMEOUT res=%08x waited_ms=%llu stage=%s beat=%u done=%llu seq=%llu ready=%d failed=%d",
				       unsigned(jr), waited, renderStage, unsigned(renderBeat),
				       (unsigned long long)renderDone, (unsigned long long)renderSeq,
				       int(renderReady), int(renderFailed));
				LightLock_Lock(&renderLock);
				renderThreadHung = true;
				renderThreadDisabled = true;
				LightLock_Unlock(&renderLock);
				return false; // leave the handle alone: the thread may still touch this state
			}
			threadFree(th);
		}
		LightLock_Lock(&renderLock);
		renderThread = nullptr;
		renderThreadRunning = false;
		renderThreadDisabled = false;
		renderQuit = false;
		renderReady = false;
		renderFailed = false;
		renderSeq = 0;
		renderDone = 0;
		renderPendingSeq = 0;
		renderPendingIdx = 0;
		renderPendingFrameId = 0;
		renderStage = "stopped";
		renderBeat++;
		LightLock_Unlock(&renderLock);
		ogTrace("render: stop joined waited_ms=%llu", (unsigned long long)(g3::sys::timeMs() - double(t0)));
		return true;
	}

	void renderThreadMain() {
		ogTrace("render: thread enter");
		for (;;) {
			int idx = 0;
			uint64_t seq = 0;
			uint8_t fid = 0;
			for (;;) {
				LightLock_Lock(&renderLock);
				if (renderQuit) {
					renderStage = "quit";
					LightLock_Unlock(&renderLock);
					ogTrace("render: quit");
					return;
				}
				if (renderReady) {
					idx = renderPendingIdx;
					seq = renderPendingSeq;
					fid = renderPendingFrameId;
					renderReady = false;
					renderStage = "wake";
					renderBeat++;
					LightLock_Unlock(&renderLock);
					break;
				}
				LightLock_Unlock(&renderLock);
				svcSleepThread(100000); // 0.1 ms poll; sleeps instead of busy-spinning
			}
			ogTrace("render: frame %llu begin idx=%d", (unsigned long long)seq, idx);
			const bool ok = renderFrameNow(renderFrames[idx], renderUi[idx], fid);
			LightLock_Lock(&renderLock);
			if (!ok) renderFailed = true;
			renderDone = seq + 1;
			renderStage = "wait";
			renderBeat++;
			LightLock_Unlock(&renderLock);
			ogTrace("render: frame %llu end ok=%d done=%llu",
			        (unsigned long long)seq, int(ok), (unsigned long long)(seq + 1));
			if (!ok) {
				ogTrace("render: thread exit ok=0");
				return;
			}
		}
	}

	bool renderFrameNow(LegacyFrameSnapshot& f, g3::Ui& ui, uint8_t frameId) {
		if (!legacy || !legacy->active()) return false;
		static uint32_t rfTraceCount = 0;
		const bool rfTrace = rfTraceCount < 3;
		if (rfTrace) { ++rfTraceCount; ogDiag("render: rf %u enter", unsigned(frameId)); }
		renderStage = "apiLock";
		renderBeat++;
		struct FrameApiGuard final {
			FrameApiGuard() { g3::gfx::apiLock(); }
			~FrameApiGuard() { g3::gfx::apiUnlock(); }
			} apiGuard;
		if (rfTrace) ogDiag("render: rf %u apiLocked", unsigned(frameId));
		try {
			renderStage = "resetRecycled";
			const double rpT0 = g3::sys::timeMs();
			ogTrace("rtrace: render begin frameId=%u", unsigned(frameId));
			const uint8_t fId = uint8_t(frameId % Resources::MaxFramesInFlight);
			Resources::resetRecycled(fId);
			renderStage = "frameBegin";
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
			renderStage = "update";
			ogTrace("rtrace: render frameBegin=%.1f", rpBegin);
			if (rfTrace) ogDiag("render: rf %u frameBegin %.1f", unsigned(frameId), rpBegin);

			legacy->update(f.eye, f.settings, f.nowMs);
			double rpUpd = g3::sys::timeMs() - rpT0 - rpBegin;
			if (rfTrace) ogDiag("render: rf %u update %.1f", unsigned(frameId), rpUpd);
			const bool indoor = legacy->indoor();
			g3::gfx::setSunShadow((!indoor && f.settings.sunShadows) ? 0.75f : 0.0f);
			legacy->setWaterFrame(hour, f.settings.waterGlint(), indoor);
			double rpSky = 0, rpOpq = 0, rpChars = 0, rpObjs = 0, rpBlend = 0, rpUi = 0;
			renderStage = "drawSky";
			ogTrace("rtrace: render update=%.1f indoor=%d", rpUpd, int(indoor));
			if (!indoor) {
				const double rp2 = g3::sys::timeMs();
				g3::gfx::setPass(g3::gfx::PASS_SKY);
				legacy->drawSky(eye.x, eye.y, eye.z, fd.zFar * 0.5f, hour, f.nowMs);
				rpSky = g3::sys::timeMs() - rp2;
			}
			renderStage = "drawOpaque";
			const double rp3 = g3::sys::timeMs();
			legacy->drawOpaque(legacyVp, eye.x, eye.y, eye.z, f.nowMs);
			const double rp4 = g3::sys::timeMs();
			rpOpq = rp4 - rp3;
			renderStage = "drawCharacters";
			ogTrace("rtrace: render opaque=%.1f", rpOpq);
			if (rfTrace) ogDiag("render: rf %u opaque %.1f", unsigned(frameId), rpOpq);
			float charLight[3] = {1, 1, 1};
			if (!indoor) for (int k = 0; k < 3; ++k) charLight[k] = f.dayLight[k];
			legacy->drawCharacters(f, charLight, &eye.x, legacyVp, f.nowMs);
			const double rp5 = g3::sys::timeMs();
			rpChars = rp5 - rp4;
			renderStage = "drawObjects";
			ogTrace("rtrace: render chars=%.1f", rpChars);
			if (rfTrace) ogDiag("render: rf %u chars %.1f", unsigned(frameId), rpChars);
			legacy->drawObjects(f, charLight, &eye.x, legacyVp, f.nowMs);
			rpObjs = g3::sys::timeMs() - rp5;
			renderStage = "drawShowcase";
			ogTrace("rtrace: render objects=%.1f", rpObjs);
			if (rfTrace) ogDiag("render: rf %u objects %.1f", unsigned(frameId), rpObjs);
			if (!f.showcaseVisual.empty()) {
				const float r[3] = {legacyView.at(0, 0), legacyView.at(0, 1), legacyView.at(0, 2)};
				const float u[3] = {legacyView.at(1, 0), legacyView.at(1, 1), legacyView.at(1, 2)};
				const float fr[3] = {legacyView.at(2, 0), legacyView.at(2, 1), legacyView.at(2, 2)};
				const float e[3] = {eye.x, eye.y, eye.z};
				legacy->drawItemShowcase(f.showcaseVisual, e, fr, r, u, fd.fovY, int(width), int(height),
				                         112, 392, 148, 222, 92, float(f.nowMs) * 0.0009f);
			}
			renderStage = "drawBlended";
			const double rpb0 = g3::sys::timeMs();
			legacy->drawBlended();
			rpBlend = g3::sys::timeMs() - rpb0;
			renderStage = "uiReplay";
			ogTrace("rtrace: render blend=%.1f", rpBlend);
			if (rfTrace) ogDiag("render: rf %u blend %.1f", unsigned(frameId), rpBlend);
			const double rpu0 = g3::sys::timeMs();
			if (ui.ready()) ui.replay();
			rpUi = g3::sys::timeMs() - rpu0;
			renderStage = "frameEnd";
			ogTrace("rtrace: render ui=%.1f", rpUi);
			const double rpe0 = g3::sys::timeMs();
			g3::gfx::frameEnd();
			const double rpEnd = g3::sys::timeMs() - rpe0;
			const double total = g3::sys::timeMs() - rpT0;
			renderStage = "stats";
			ogTrace("rtrace: render frameEnd=%.1f total=%.1f", rpEnd, total);
			if (rfTrace) ogDiag("render: rf %u frameEnd %.1f total %.1f", unsigned(frameId), rpEnd, total);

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
			LightLock_Lock(&renderLock);
			renderLastFrameMs = frameMs;
			LightLock_Unlock(&renderLock);
			renderStage = "frameDone";
			renderBeat++;
			ogTrace("rtrace: render end frameMs=%.1f", double(frameMs));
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
		static uint32_t bsTraceCount = 0;
		const bool bsTrace = bsTraceCount < 2;
		if (bsTrace) { ++bsTraceCount; ogDiag("render: bs %u enter", unsigned(frameId)); }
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
			{ LightLock_Lock(&renderLock); fm = renderLastFrameMs; LightLock_Unlock(&renderLock); }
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
		f.status = menuStatusLine();
		f.menuMessage = menuMessage;
		f.showcaseVisual.clear();
		if (portUi) {
			std::string_view sv;
			if (portUi->showcaseVisual(sv)) f.showcaseVisual.assign(sv);
		}
		if (legacy) legacy->capture(w, f.eye, settings, f);
		if (bsTrace) ogDiag("render: bs %u captured", unsigned(frameId));
		g3::Ui& ui = renderUi[idx];
		ogTrace("main: buildSnapshot idx=%d frameId=%u capture_done", idx, unsigned(frameId));
		if (ui.ready()) {
			ui.beginDeferred();
			if (videoPlaying) {
				drawVideoFrame(ui);
				if (portUi) portUi->drawTop(ui, g);
			} else if (menuOpen) {
				fillSaveMenuView(saveMenuView);
				menu.draw(ui, settings, f.status.c_str(), menuMessage.empty() ? nullptr : menuMessage.c_str(), &saveMenuView);
				drawMenuOverlayLines(ui);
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
		if (bsTrace) ogDiag("render: bs %u done", unsigned(frameId));
		(void)frameId;
		(void)session;
	}

	bool renderAsync(uint8_t frameId) {
		if (!active || !gothic || !legacy || !legacy->active()) return false;
		if (!gOgDiagInit) ogDiagInitFlags();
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
		const bool parallelAllowed = !renderThreadDisabled && !renderThreadHung &&
		    (gOgForceParallelRender || (!gOgForceSyncRender && kOgDefaultParallelRender));
		if (!renderThreadRunning) {
			if (!parallelAllowed) {
				static bool loggedSync = false;
				if (!loggedSync) {
					loggedSync = true;
					ogDiag("render: synchronous render mode (syncflag=%d probe=%d disabled=%d defaultParallel=%d)",
					       int(gOgForceSyncRender), int(parallelProbeOk), int(renderThreadDisabled),
					       int(kOgDefaultParallelRender));
				}
				ogTrace("main: sync render frameId=%u", unsigned(frameId));
				buildSnapshot(0, frameId, g, *w, *cam, *session);
				return renderFrameNow(renderFrames[0], renderUi[0], frameId);
			}
			if (!startRenderThread()) {
				ogDiag("render: render thread start failed; using synchronous mode");
				buildSnapshot(0, frameId, g, *w, *cam, *session);
				return renderFrameNow(renderFrames[0], renderUi[0], frameId);
			}
		}
		uint64_t N = 0;
		LightLock_Lock(&renderLock);
		if (renderFailed) { LightLock_Unlock(&renderLock); return false; }
		N = renderSeq;
		LightLock_Unlock(&renderLock);
		const int idx = int(N & 1);
		ogTrace("main: renderAsync frameId=%u N=%llu idx=%d", unsigned(frameId), (unsigned long long)N, idx);
		ogDiag("render: async frameId=%u N=%llu snapshot begin", unsigned(frameId), (unsigned long long)N);
		buildSnapshot(idx, frameId, g, *w, *cam, *session);
		ogDiag("render: async frameId=%u N=%llu snapshot done", unsigned(frameId), (unsigned long long)N);
		const double wt0 = g3::sys::timeMs();
		const double limitMs = (N == 0 ? 15000.0 : 8000.0);
		bool reportedWait = false;
		double nextHeartbeat = 1000.0;
		for (;;) {
			bool done = false, failed = false;
			uint64_t doneVal = 0;
			LightLock_Lock(&renderLock);
			doneVal = renderDone;
			done = doneVal >= N;
			failed = renderFailed;
			LightLock_Unlock(&renderLock);
			if (done || failed) break;
			const double waited = g3::sys::timeMs() - wt0;
			if (gOgTraceEnabled && !reportedWait) {
				reportedWait = true;
				ogTrace("main: wait start N=%llu done=%llu rstage=%s rbeat=%u",
				        (unsigned long long)N, (unsigned long long)doneVal, renderStage, unsigned(renderBeat));
			}
			if (gOgTraceEnabled && waited >= nextHeartbeat) {
				nextHeartbeat += 1000.0;
				ogTrace("main: wait N=%llu waited=%.0fms done=%llu rstage=%s rbeat=%u",
				        (unsigned long long)N, waited, (unsigned long long)doneVal,
				        renderStage, unsigned(renderBeat));
			}
			if (waited > limitMs) {
				ogTrace("render: wait TIMEOUT N=%llu waited=%.0fms done=%llu ready=%d failed=%d rstage=%s rbeat=%u",
				        (unsigned long long)N, waited, (unsigned long long)renderDone,
				        int(renderReady), int(renderFailed), renderStage, unsigned(renderBeat));
				ogDiag("render: parallel wait TIMEOUT N=%llu waited=%.0fms stage=%s; disabling parallel",
				       (unsigned long long)N, waited, renderStage);
				LightLock_Lock(&renderLock);
				renderFailed = true;
				renderThreadDisabled = true;
				LightLock_Unlock(&renderLock);
				return false;
			}
			svcSleepThread(100000); // 0.1 ms
		}
		const double waited = g3::sys::timeMs() - wt0;
		if (reportedWait && gOgTraceEnabled)
			ogTrace("main: wait done N=%llu waited_ms=%.1f", (unsigned long long)N, waited);
		LightLock_Lock(&renderLock);
		if (renderFailed) { LightLock_Unlock(&renderLock); return false; }
		renderPendingIdx = idx;
		renderPendingSeq = N;
		renderPendingFrameId = frameId;
		renderReady = true;
		renderSeq = N + 1;
		renderBeat++;
		LightLock_Unlock(&renderLock);
		ogTrace("main: submitted N=%llu idx=%d seq=%llu rstage=%s",
		        (unsigned long long)N, idx, (unsigned long long)(N + 1), renderStage);
		ogDiag("render: async frameId=%u N=%llu submitted", unsigned(frameId), (unsigned long long)N);
		return true;
	}
#endif

	void resetObjects() {
#ifdef __3DS__
		if (!stopRenderThread()) {
			ogTrace("render: hung at teardown; leaving objects allocated");
			return;
		}
		renderUi[0].release();
		renderUi[1].release();
#endif
		presenter.reset();
		if (legacy) legacy->close();
		legacy.reset();
#ifdef __3DS__
		legacyPreloadPending = false;
#endif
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
		startMenuActive = false;
		startMenuLoaded = false;
		swallowMenuButtons = false;
		creditsFromStartMenu = false;
		videoReturnsToMenu = false;
		startMenu.close();
		startMenu.release();
		startMenuToast.clear();
		startMenuToastTime = 0.0f;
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
		stopVideoPlayback();
		if (pendingVideoPlay) { pendingVideoPlay = false; pendingVideoName.clear(); }
#ifdef __3DS__
		if (legacyMusic) legacyMusic->shutdown();
		legacyMusic.reset();
		musicZonePakA.reset();
		musicZonePakB.reset();
		if (videoPlayer) videoPlayer->shutdown();
		videoPlayer.reset();
#endif
		music.reset();
		g3::og::clearCreditsRequests();
		g3::og::clearVideoRequests();
		g3::og::resetMusicOverrideState();
		if (gothic) {
			gothic->onSaveGame.ubind(this, &Impl::onSaveGameSignal);
			gothic->onLoadGame.ubind(this, &Impl::onLoadGameSignal);
			gothic->onVideo.ubind(this, &Impl::onVideoSignal);
			gothic->clearGame();
		}
		gothic.reset();
		shaders.reset();
		resources.reset();
		cmd.reset();
		device = nullptr;
	}
};

OpenGothicRuntime::OpenGothicRuntime() : impl_(new Impl()) {
	g3::og::setOcnpcItemFlagHook([](const std::shared_ptr<zenkit::INpc>& npcRef, bool addArmorFlag) {
		if (!npcRef || npcRef->user_ptr == nullptr) return;
		Npc* npc = static_cast<Npc*>(npcRef->user_ptr);
		constexpr uint32_t kItemKatArmor = 16u;
		for (auto it = npc->inventory().iterator(Inventory::T_Inventory); it.isValid(); ++it) {
			Item& item = const_cast<Item&>(*it);
			auto& h = item.handle();
			uint32_t flags = uint32_t(h.flags);
			if (addArmorFlag) {
				flags |= kItemKatArmor;
			} else if (int32_t(h.main_flag) != int32_t(kItemKatArmor)) {
				flags &= ~kItemKatArmor;
			}
			h.flags = zenkit::ItemFlag(flags);
		}
	});
}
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
	ogDiagInitFlags();
	if (!impl_->stopRenderThread()) {
		if (error) *error = "render thread did not stop";
		return false;
	}
	impl_->renderThreadDisabled = false;
	impl_->renderThreadHung = false;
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
	impl_->startMenu.close();
	impl_->startMenu.release();
	impl_->startMenuActive = false;
	impl_->startMenuLoaded = false;
	impl_->swallowMenuButtons = false;
	impl_->creditsFromStartMenu = false;
	impl_->videoReturnsToMenu = false;
	impl_->startMenuToast.clear();
	impl_->startMenuToastTime = 0.0f;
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
	impl_->videoPlaying = false;
	impl_->videoReturnsToMenu = false;
	impl_->pendingVideoPlay = false;
	impl_->pendingVideoName.clear();
	impl_->videoHold = 0.0f;
#ifdef __3DS__
	if (impl_->legacyMusic) impl_->legacyMusic->shutdown();
	impl_->legacyMusic.reset();
	impl_->musicZonePakA.reset();
	impl_->musicZonePakB.reset();
	impl_->legacyMusicWorld.clear();
	if (impl_->videoPlayer) impl_->videoPlayer->shutdown();
	impl_->videoPlayer.reset();
#endif
	g3::og::clearCreditsRequests();
	g3::og::clearVideoRequests();
	g3::og::resetMusicOverrideState();
	impl_->lastMusicOverrideSerial = 0;
	impl_->keyCodec.reset();
	impl_->inventory.reset();
	impl_->dialogs.reset();
	impl_->playerControl.reset();
	impl_->portUi.reset();
	impl_->actionSwallowed = false;
	impl_->prevButtons = 0;
	impl_->hasPendingSave = false;
	impl_->hasPendingLoad = false;
	impl_->pendingSaveSlot.clear();
	impl_->pendingSaveName.clear();
	impl_->pendingLoadSlot.clear();
	impl_->clearControlState();
	impl_->active = false;
	impl_->cachedWorld.clear();
	impl_->cachedWorldDisplay.clear();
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

		const size_t extraAudio = linkExternalAudioArchives(root, cfg.pakPath);
		OG_LOG("start: external audio archives=%u", unsigned(extraAudio));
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
		impl_->gothic->onVideo.bind(impl_, &Impl::onVideoSignal);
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
#ifdef __3DS__
		impl_->initVideoPlayer(cfg.pakPath, legacyPak);
		impl_->initLegacyMusicBackend(cfg.pakPath, legacyPak);
#endif
		const g3::Pak* sharedPak = impl_->portUi ? impl_->portUi->pak() : nullptr;
		const bool legacyPossible = impl_->legacyWanted && LegacyScene::probe(legacyPak, worldName, sharedPak);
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
			impl_->releasePhysicsForLegacy();
			auto leg = std::make_unique<LegacyScene>();
#ifdef __3DS__
			const bool legacyConsole = true;
#else
			const bool legacyConsole = false;
#endif
			if (leg->open(impl_->legacyPak.c_str(), worldName, impl_->settings, legacyConsole, sharedPak)) {
				impl_->legacy = std::move(leg);
				impl_->presenter.setLegacyWorld(true);
				impl_->presenter.setLegacyCharacters(true);
#ifdef __3DS__
				impl_->presenter.setLegacyVobs(true);
				impl_->legacyPreloadPending = true;
#endif
				PortEngine::setLegacyWorldEnabled(true);
#ifndef __3DS__
				if (Camera* lc = impl_->gothic->camera()) {
					const Tempest::Vec3 le = lc->originLwc();
					impl_->legacy->preload(le.x, le.y, le.z);
				}
#endif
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
			impl_->parallelProbeOk = impl_->probeParallelCores();
			if (!impl_->parallelProbeOk)
				ogDiag("render: core probe result parallel=0; render thread will stay synchronous");
		}
#endif
		applySettings();
		impl_->refreshWorldInfo();
		impl_->active = true;
		if (cfg.startMenu) impl_->openStartMenu();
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
	ogTrace("main: bottom enter");
	try {
		static uint32_t bottomTrace = 0;
		const bool bt = bottomTrace < 2;
		if (bt) { ++bottomTrace; ogDiag("render: bottom enter"); }
		const bool drawn = active() && impl_->gothic->gameSession() && impl_->portUi && impl_->portUi->drawBottom();
		if (bt) ogDiag("render: bottom ret=%d", int(drawn));
		ogTrace("main: bottom ret=%d", int(drawn));
		return drawn;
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
	// The render thread may be inside legacy->update/draw or hold gApiLock;
	// stop it at the frame boundary before releasing renderer caches/physics.
	if (!impl_->stopRenderThread()) return;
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
	if (impl_->portUi && impl_->portUi->creditsActive()) {
		// In the credits screen B/START exits; START arrives here from main().
		impl_->portUi->closeCredits();
		impl_->prevButtons = 0;
		return;
	}
	if (impl_->videoPlaying) {
		// B/START skips an active video instead of opening the menu.
		impl_->stopVideoPlayback();
		impl_->prevButtons = 0;
		return;
	}
	if (impl_->gothic && impl_->gothic->world() != nullptr &&
	    impl_->gothic->world()->script().dmaCutsceneMenuBlocked()) {
		impl_->prevButtons = 0;
		return;
	}
	impl_->updateWorldDisplayName();
	impl_->refreshSaveSlots();
	impl_->menu.open(g3::Menu::PAGE_MAIN);
	impl_->menuOpen = true;
	impl_->menuMessage.clear();
	impl_->lastSaveError.clear();
	impl_->prevButtons = 0;
}

bool OpenGothicRuntime::openCredits() {
	if (!impl_ || !impl_->portUi) return false;
	if (impl_->videoPlaying) impl_->stopVideoPlayback();
	if (impl_->menuOpen) {
		impl_->menu.close();
		impl_->menuOpen = false;
	}
	impl_->prevButtons = 0;
	return impl_->portUi->openStartCredits();
}

bool OpenGothicRuntime::creditsActive() const {
	return impl_ && impl_->portUi && impl_->portUi->creditsActive();
}

void OpenGothicRuntime::closeMenu() {
	if (!impl_) return;
	impl_->menu.close();
	impl_->menuOpen = false;
	impl_->prevButtons = 0;
}

OpenGothicMenuResult OpenGothicRuntime::menuInput(const OpenGothicMenuInput& in) {
	if (!impl_ || !impl_->menuOpen) return OpenGothicMenuResult::None;
	if (in.rename && impl_->menu.page() == g3::Menu::PAGE_MAIN && impl_->portUi &&
	    impl_->portUi->hasCreditsAssets()) {
		impl_->menu.close();
		impl_->menuOpen = false;
		impl_->prevButtons = 0;
		impl_->portUi->openStartCredits();
		return OpenGothicMenuResult::Closed;
	}
	if (in.rename && impl_->menu.page() == g3::Menu::PAGE_GAME && impl_->isArcholos2Session()) {
		// Archolos 2.0 Hardcore selector: the pause-menu "Игра" page cycles
		// Normal / Expert / Master / Madness / Custom.  The selection is
		// stored in Gothic.ini [HARDCORE] and applied on the next new game.
		const g3::og::HardcoreMode cur = g3::og::readHardcoreModeFromSettings();
		const g3::og::HardcoreMode next = g3::og::nextHardcoreMode(cur);
		if (g3::og::writeHardcoreModeToSettings(next)) Gothic::flushSettings();
		char msg[96];
		std::snprintf(msg, sizeof(msg), "Hardcore: %s (next new game)", g3::og::hardcoreModeName(next));
		impl_->menuMessage = msg;
		return OpenGothicMenuResult::Changed;
	}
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
		impl_->prevButtons = 0;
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
		impl_->prevButtons = 0;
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
			if (slot >= 0 && slot < g3::SAVE_ALL &&
			    impl_->saveSlots[size_t(slot)].used &&
			    !impl_->saveSlotCompatible[size_t(slot)]) {
				impl_->menuMessage = impl_->saveSlotReasons[size_t(slot)].empty()
				    ? "incompatible save" : impl_->saveSlotReasons[size_t(slot)];
				return OpenGothicMenuResult::None;
			}
			if (impl_->loadSlot(file)) return OpenGothicMenuResult::Closed;
			impl_->menuMessage = impl_->lastSaveError.empty() ? "Load failed" : impl_->lastSaveError;
			impl_->refreshSaveSlots();
		} else {
			const bool ok = impl_->saveSlot(file, "OpenGothic save");
			if (ok) {
				impl_->menuMessage = "Game saved";
				impl_->refreshSaveSlots();
			} else {
				impl_->menuMessage = impl_->lastSaveError.empty() ? "Save failed" : impl_->lastSaveError;
			}
		}
		return OpenGothicMenuResult::None;
	}
	if (g3::Menu::savePage(impl_->menu.page())) {
		const int slot = impl_->menu.saveSlot();
		if (slot >= 0 && slot < g3::SAVE_ALL &&
		    !impl_->saveSlotReasons[size_t(slot)].empty())
			impl_->menuMessage = impl_->saveSlotReasons[size_t(slot)];
		else if (impl_->menuMessage.rfind("incompatible", 0) == 0)
			impl_->menuMessage.clear();
	}
	return OpenGothicMenuResult::None;
}

bool OpenGothicRuntime::startMenuActive() const { return impl_ && impl_->startMenuActive; }

bool OpenGothicRuntime::videoActive() const { return impl_ && impl_->videoPlaying; }

void OpenGothicRuntime::openStartMenu() {
	if (impl_) impl_->openStartMenu();
}

OpenGothicStartMenuResult OpenGothicRuntime::startMenuInput(const OpenGothicMenuInput& in) {
	if (!impl_ || !impl_->startMenuActive) return OpenGothicStartMenuResult::None;
	if (impl_->menuOpen) {
		// The options and load pages opened from the start screen are the
		// port's own g3::Menu pages over STARTSCREEN; B returns to the menu.
		const OpenGothicMenuResult mr = menuInput(in);
		if (mr == OpenGothicMenuResult::Exit) return OpenGothicStartMenuResult::Exit;
		if (mr == OpenGothicMenuResult::Changed) return OpenGothicStartMenuResult::Changed;
		if (mr == OpenGothicMenuResult::Closed) {
			impl_->prevButtons = 0;
			return OpenGothicStartMenuResult::None;
		}
		return OpenGothicStartMenuResult::None;
	}
	if (in.up || in.down || in.left || in.right || in.confirm || in.back || in.close) {
		OG_LOG("start menu: input up=%d down=%d left=%d right=%d confirm=%d back=%d close=%d sel=%d",
		       int(in.up), int(in.down), int(in.left), int(in.right), int(in.confirm), int(in.back),
		       int(in.close), impl_->startMenu.selected());
	}
	g3::MenuInput mi;
	mi.up = in.up;
	mi.down = in.down;
	mi.left = in.left;
	mi.right = in.right;
	mi.confirm = in.confirm;
	mi.back = in.back;
	mi.close = in.close;
	bool moved = false;
	const g3::StartAction a = impl_->startMenu.update(mi, &moved);
	if (a != g3::START_NONE) {
		OG_LOG("start menu: action=%d", int(a));
	}
	switch (a) {
	case g3::START_NEW_GAME:
		impl_->closeStartMenu();
		return OpenGothicStartMenuResult::Closed;
	case g3::START_CONTINUE:
		if (impl_->loadSlot("save_slot_0.sav")) return OpenGothicStartMenuResult::Closed;
		impl_->startMenuToast = impl_->lastSaveError.empty() ? "Unable to load save" : impl_->lastSaveError;
		impl_->startMenuToastTime = 2.5f;
		return OpenGothicStartMenuResult::None;
	case g3::START_LOAD:
		impl_->refreshSaveSlots();
		impl_->menu.open(g3::Menu::PAGE_LOAD);
		impl_->menuOpen = true;
		impl_->menuMessage.clear();
		impl_->lastSaveError.clear();
		impl_->prevButtons = 0;
		return OpenGothicStartMenuResult::None;
	case g3::START_OPTIONS:
		impl_->menu.open(g3::Menu::PAGE_OPTIONS);
		impl_->menuOpen = true;
		impl_->menuMessage.clear();
		impl_->lastSaveError.clear();
		impl_->prevButtons = 0;
		return OpenGothicStartMenuResult::None;
	case g3::START_INTRO:
		if (!impl_->playVideosSetting()) {
			impl_->startMenuToast = "Videos are disabled in Gothic.ini";
			impl_->startMenuToastTime = 2.5f;
			return OpenGothicStartMenuResult::None;
		}
		if (!impl_->startVideoPlayback("IntroKm.bik")) {
			impl_->startMenuToast = "Intro video is not installed (video.pak)";
			impl_->startMenuToastTime = 2.5f;
			return OpenGothicStartMenuResult::None;
		}
		impl_->videoReturnsToMenu = true;
		impl_->prevButtons = 0;
		OG_LOG("start menu: playing intro");
		return OpenGothicStartMenuResult::None;
	case g3::START_CREDITS:
		if (impl_->portUi && impl_->portUi->openStartCredits()) {
			impl_->creditsFromStartMenu = true;
			impl_->closeStartMenu();
			OG_LOG("start menu: playing credits");
			return OpenGothicStartMenuResult::Closed;
		}
		impl_->startMenuToast = "Credits are not installed";
		impl_->startMenuToastTime = 2.5f;
		return OpenGothicStartMenuResult::None;
	case g3::START_EXIT:
		return OpenGothicStartMenuResult::Exit;
	default:
		break;
	}
	return OpenGothicStartMenuResult::None;
}

void OpenGothicRuntime::tick(uint32_t dtMs, const OpenGothicInput& input) {
	if (!active()) return;
	ogTrace("main: tick enter dt=%u", unsigned(dtMs));
	try {
	if (impl_->swallowMenuButtons) {
		// The button that closed the start menu is not the game's first press.
		impl_->prevButtons = input.buttons;
		impl_->swallowMenuButtons = false;
	}
	uint64_t dt = dtMs;
	if (dt > 50) dt = 50;
	const float dtF = float(dt) / 1000.0f;

	// Videos run before the world and the start screen: the menu's "Intro"
	// item and New Game's startup intro both pause everything until done.
	if (impl_->videoPlaying) {
		if (impl_->videoHold > 0.0f) impl_->videoHold -= dtF;
		const bool skip = impl_->videoHold <= 0.0f &&
		                  (input.panel.confirm || input.panel.back || input.panel.select);
		if (skip) {
			impl_->stopVideoPlayback();
			impl_->prevButtons = input.buttons;
			if (!impl_->startMenuActive) {
				impl_->videoReturnsToMenu = false;
				return;
			}
		}
#ifdef __3DS__
		if (impl_->videoPlayer && impl_->videoPlaying) {
			impl_->videoPlayer->update(dtF);
			if (!impl_->videoPlayer->active()) {
				impl_->stopVideoPlayback();
			} else if (impl_->portUi) {
				impl_->portUi->updateVideoOverlay(uint32_t(dt),
				                                  double(impl_->videoPlayer->seconds()) * 1000.0, true);
			}
		} else if (impl_->videoPlaying) {
			impl_->stopVideoPlayback();
		}
#else
		if (impl_->videoPlaying) {
			impl_->videoFallbackMs += double(dt);
			if (impl_->portUi)
				impl_->portUi->updateVideoOverlay(uint32_t(dt), impl_->videoFallbackMs, true);
			if (impl_->videoFallbackMs >= impl_->videoFallbackDurationMs)
				impl_->stopVideoPlayback();
		}
#endif
		impl_->prevButtons = input.buttons;
		if (impl_->videoPlaying) return;
		impl_->videoReturnsToMenu = false;
	}
	if (impl_->creditsFromStartMenu && impl_->portUi && !impl_->portUi->creditsActive()) {
		// The credits from the main menu are over: back to the start screen.
		impl_->creditsFromStartMenu = false;
		impl_->prevButtons = input.buttons;
		impl_->openStartMenu();
		return;
	}
	if (impl_->startMenuActive) {
		// The world waits on the Legacy start menu. Keep its menu theme
		// running when music.pak is installed; the world has not begun yet.
		if (impl_->startMenuToastTime > 0.0f) {
			impl_->startMenuToastTime = std::max(0.0f, impl_->startMenuToastTime - dtF);
			if (impl_->startMenuToastTime <= 0.0f) impl_->startMenuToast.clear();
		}
#ifdef __3DS__
		if (impl_->legacyMusic) {
			impl_->legacyMusic->setVolume(std::clamp(float(impl_->settings.musicVolume) / 10.0f, 0.0f, 1.0f));
			impl_->legacyMusic->setSystemTheme("SYS_MENU");
			g3::Vec3 pos {};
			impl_->legacyMusic->update(dtF, pos, 12.0f, g3::MUSIC_CALM);
		}
#endif
		impl_->prevButtons = input.buttons;
		return;
	}
	// Run script-requested save/load outside the VM call that produced the
	// signal; return so the next frame starts from the new/unchanged session.
	if (impl_->processPendingIo() != 0)
		return;
	if (impl_->menuOpen) return;
	Gothic& g = *impl_->gothic;

	// Finish an asynchronous load/save before touching the session, as the
	// original MainWindow::tick does.
	const Gothic::LoadState load = g.checkLoading();
	if (load == Gothic::LoadState::Finalize || load == Gothic::LoadState::FailedLoad ||
	    load == Gothic::LoadState::FailedSave) {
#ifdef __3DS__
		if (!impl_->stopRenderThread()) {
			impl_->active = false;
			return;
		}
#endif
		g.finishLoading();
		impl_->refreshWorldInfo();
		if (load == Gothic::LoadState::Finalize) {
			impl_->syncLegacyWorldToCurrent();
			if (impl_->portUi) impl_->portUi->reset();
			if (impl_->inventory) impl_->inventory->onWorldChanged();
			if (impl_->dialogs) impl_->dialogs->onWorldChanged();
			if (impl_->playerControl) impl_->playerControl->clearInput();
			impl_->clearControlState();
		}
	} else if (load != Gothic::LoadState::Idle) {
		return;
	}

#ifdef __3DS__
	double rtG = 0, rtAnim = 0, rtUi = 0, rtTail = 0, rtCamPre = 0, rtCamTick = 0, rtLst = 0;
#endif

	// Queue video requests from scripts (PLAYVIDEO / STARTFINALBOARDSCREDITS).
	{
		if (!impl_->pendingVideoPlay && !impl_->videoPlaying) {
			std::string vreq;
			if (g3::og::takeVideoRequest(vreq)) {
				impl_->pendingVideoName = std::move(vreq);
				impl_->pendingVideoPlay = true;
			}
		}
		if (impl_->pendingVideoPlay && !impl_->videoPlaying) {
			impl_->pendingVideoPlay = false;
			const std::string name = std::move(impl_->pendingVideoName);
			impl_->pendingVideoName.clear();
			impl_->startVideoPlayback(name);
		}
	}
	if (impl_->videoPlaying) return;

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
	if (impl_->portUi)
		impl_->portUi->preTick(g, uint32_t(dt), dtF, input.panel, uiCapture, input.buttons);
	if (impl_->creditsFromStartMenu && impl_->portUi && !impl_->portUi->creditsActive()) {
		impl_->creditsFromStartMenu = false;
		impl_->prevButtons = input.buttons;
		impl_->openStartMenu();
		return;
	}
	if (impl_->portUi && impl_->portUi->creditsActive()) {
		// Credits pause the world (STARTMENUS pauses oCGame in the original).
#ifdef __3DS__
		if (impl_->legacyMusic) impl_->updateLegacyMusic(dtF, g);
#endif
		impl_->prevButtons = input.buttons;
		return;
	}
	if (g.world() && g.world()->isCutsceneLock()) uiCapture = true;

#ifdef G3DS_RG52
	const bool consoleScheme = false;
#else
	const bool consoleScheme = impl_->settings.scheme == g3::CONTROLS_CONSOLE;
#endif
	const bool g1Controls = g.version().game == 1 || Gothic::settingsGetI("GAME", "USEGOTHIC1CONTROLS") != 0;
	const uint32_t cur = input.buttons;
	const uint32_t changed = cur ^ impl_->prevButtons;
	impl_->updateArcholosKeyState(g, cur, !g.isPause() && !uiCapture);
	if (GameSession* keySess = g.gameSession(); keySess != nullptr && keySess->script() != nullptr) {
		int dx = 0, dy = 0, wheel = 0;
		keySess->script()->dmaMouse(dx, dy, wheel,
		                            (cur & OGButton_Action) != 0, false, (cur & OGButton_Parade) != 0);
	}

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
		g3::og::archolosSyncGameState(g.gameSession() != nullptr ? g.gameSession()->script() : nullptr,
		                              g.isPause(), g.checkLoading() != Gothic::LoadState::Idle,
		                              g.checkLoading() == Gothic::LoadState::Saving, false);
#ifdef G3DS_RG52
		{ rgtime::Timer timer(rgtime::Simulation); g.tick(dt); }
#else
		g.tick(dt);
#endif
		if (g.gameSession() == nullptr) return;
#ifdef __3DS__
		rtG = g3::sys::timeMs() - rtG0;
		{
			static bool loggedFirstTick = false;
			if (!loggedFirstTick) {
				loggedFirstTick = true;
				PortEngine::ogDiagMem("legacy after tick 1");
			}
		}
#endif
		impl_->playerControl->tickFocus();
		if (g.world() != nullptr && g.player() != nullptr)
			g.world()->script().dmaFocus(*g.player(), impl_->playerControl->focus());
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
#ifdef G3DS_RG52
					strafeL = input.moveX < -0.35f;
					strafeR = input.moveX >  0.35f;
					turnDeg = -input.lookX * (75.f + 21.f * st.cameraSpeed) * dtF;
#else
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
#endif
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
#ifdef G3DS_RG52
		rgtime::Timer timer(rgtime::Anim);
#endif
		g.updateAnimation(dt);
#endif
	}
#ifdef G3DS_RG52
	if (impl_->portUi) {
		rgtime::Timer timer(rgtime::Ui);
		impl_->portUi->postTick(g, uint32_t(dt), dtF);
	}
	rgtime::frame();
#endif
#ifdef __3DS__
	if (impl_->portUi) {
		const double rtU0 = g3::sys::timeMs();
		impl_->portUi->postTick(g, uint32_t(dt), dtF);
		rtUi = g3::sys::timeMs() - rtU0;
	}
	{
	const double rtT0 = g3::sys::timeMs();
#endif

#ifdef __3DS__
	if (impl_->legacyMusic) impl_->updateLegacyMusic(dtF, g);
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
		if (!cam->isFree() && impl_->portUi && impl_->portUi->dialogActive() &&
		    !(g.world() != nullptr && g.world()->script().dmaDialogCameraOff())) {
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
	ogTrace("main: tick done dt=%u", unsigned(dtMs));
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
	const bool creditsOn = impl_->portUi && impl_->portUi->creditsActive();
#ifdef __3DS__
	if (impl_->startMenuActive || impl_->videoPlaying || creditsOn) {
		if (impl_->renderThreadRunning) {
			if (!impl_->stopRenderThread()) return false;
		}
		return impl_->renderOverlayOnly(frameId);
	}
	impl_->ensureLegacyPreloaded();
	if (impl_->legacy && impl_->legacy->active())
		return impl_->renderAsync(frameId);
	if (impl_->renderThreadRunning) {
		if (!impl_->stopRenderThread()) return false;
	}
#else
	if (impl_->startMenuActive || impl_->videoPlaying || creditsOn)
		return impl_->renderOverlayOnly(frameId);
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
#ifdef G3DS_RG52
	// Legacy consumes poses directly. Keep the world effects clock above,
	// but skip copying desktop instance/mesh buffers into the CPU adapter.
	if (legacyOn) Resources::resetRecycled(fId);
	else
#endif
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
		if (impl_->videoPlaying) {
			impl_->drawVideoFrame(impl_->ui);
			if (impl_->portUi) impl_->portUi->drawTop(impl_->ui, *impl_->gothic);
		} else if (impl_->menuOpen) {
			const std::string status = impl_->menuStatusLine();
			impl_->fillSaveMenuView(impl_->saveMenuView);
			impl_->menu.draw(impl_->ui, impl_->settings, status.c_str(),
			                 impl_->menuMessage.empty() ? nullptr : impl_->menuMessage.c_str(),
			                 &impl_->saveMenuView);
			impl_->drawMenuOverlayLines(impl_->ui);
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
