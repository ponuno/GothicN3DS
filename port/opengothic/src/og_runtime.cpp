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
#include "ui/dialogmenu.h"
#include "ui/inventorymenu.h"
#include "utils/keycodec.h"
#include "world/focus.h"
#include "world/objects/interactive.h"
#include "world/objects/npc.h"
#include "world/world.h"
#include "g3ds/math.h"
#include "sys.h"
#include "og_diag.h"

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
#include <unistd.h>
// newlib has no pthread_setname_np; OpenGothic's Workers only uses it for
// debugger-visible thread names. The declaration is in compat/og_3ds_compat.h.
extern "C" int pthread_setname_np(pthread_t, const char*) { return 0; }
extern "C" char* fake_heap_start;
extern "C" char* fake_heap_end;

static s64 gOgLogT0 = 0;
static void ogLog3ds(const char* fmt, ...) {
	FILE* f = std::fopen("sdmc:/3ds/gothic3ds/g3og.log", "a");
	if (f == nullptr) return;
	if (gOgLogT0 == 0) gOgLogT0 = osGetTime();
	std::fprintf(f, "[%lld] ", (long long)(osGetTime() - gOgLogT0));
	va_list ap;
	va_start(ap, fmt);
	std::vfprintf(f, fmt, ap);
	va_end(ap);
	std::fputc('\n', f);
	std::fclose(f);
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
void* __real_malloc(std::size_t);
void* __real_calloc(std::size_t, std::size_t);
void* __real_realloc(void*, std::size_t);
void  __real_free(void*);
std::size_t __real_malloc_usable_size(void*);
}
namespace {
constexpr uint64_t kLinAllocMagic = 0x4C494E414C4C4F43ull;
struct alignas(16) LinAllocHdr { uint64_t magic; uint32_t size; uint32_t pad; };
inline bool isLinearPtr(const void* p) {
	const uintptr_t a = reinterpret_cast<uintptr_t>(p);
	const uintptr_t lo = reinterpret_cast<uintptr_t>(__ctru_linear_heap);
	return a >= lo && a < lo + __ctru_linear_heap_size;
}
inline uint8_t* linAllocRaw(std::size_t sz) {
	if (sz > 0x7FFFF000u) return nullptr;
	// Keep some linear space for GPU mesh/texture uploads.
	if (linearSpaceFree() < sz + sizeof(LinAllocHdr) + 256u * 1024u) return nullptr;
	void* base = linearAlloc(sz + sizeof(LinAllocHdr));
	if (!base) return nullptr;
	auto* h = static_cast<LinAllocHdr*>(base);
	h->magic = kLinAllocMagic;
	h->size  = uint32_t(sz);
	h->pad   = 0;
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
}

// The console caps the ordinary heap at 96 MiB (OS_HEAP_AREA_END - OS_HEAP_AREA_BEGIN).
// OpenGothic needs a little more than that; the rest of FCRAM is the linear heap.
// Route failed malloc-family calls there too, not just operator new: SignalStorage,
// Pixmap and Mem32 allocate with malloc/realloc directly and throw std::bad_alloc.
extern "C" void* __wrap_malloc(std::size_t sz) {
	if (sz == 0) sz = 1;
	void* p = __real_malloc(sz);
	if (!p) p = linAllocRaw(sz);
	return p;
}
extern "C" void* __wrap_calloc(std::size_t n, std::size_t sz) {
	if (n != 0 && sz > std::size_t(-1) / n) return nullptr;
	const std::size_t total = n * sz;
	const std::size_t cn = n ? n : 1, cs = sz ? sz : 1;
	void* p = __real_calloc(cn, cs);
	if (!p) {
		p = linAllocRaw(total ? total : 1);
		if (p) std::memset(p, 0, total ? total : 1);
	}
	return p;
}
extern "C" void __wrap_free(void* p) {
	if (!p) return;
	if (isOurLinearPtr(p)) { linearFree(linBaseOf(p)); return; }
	__real_free(p);
}
extern "C" void* __wrap_realloc(void* p, std::size_t sz) {
	if (!p) return __wrap_malloc(sz);
	if (sz == 0) { __wrap_free(p); return nullptr; }
	if (isOurLinearPtr(p)) {
		const std::size_t old = reinterpret_cast<LinAllocHdr*>(linBaseOf(p))->size;
		void* np = __wrap_malloc(sz);
		if (!np) return nullptr;
		std::memcpy(np, p, old < sz ? old : sz);
		__wrap_free(p);
		return np;
	}
	void* np = __real_realloc(p, sz);
	if (np) return np;
	const std::size_t old = __real_malloc_usable_size(p);
	void* lp = linAllocRaw(sz);
	if (!lp) return nullptr;
	if (old) std::memcpy(lp, p, old < sz ? old : sz);
	__real_free(p);
	return lp;
}
extern "C" std::size_t __wrap_malloc_usable_size(void* p) {
	if (!p) return 0;
	if (isOurLinearPtr(p)) return reinterpret_cast<LinAllocHdr*>(linBaseOf(p))->size;
	return __real_malloc_usable_size(p);
}
void* operator new(std::size_t sz) {
	void* p = std::malloc(sz ? sz : 1);
	if (!p) throw std::bad_alloc();
	return p;
}
void* operator new[](std::size_t sz) { return operator new(sz); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
#endif

namespace PortEngine {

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
	ogDiag("mem %-24s arena=%u used=%u free=%u heap=%u brk=%u", tag, unsigned(mi.arena),
	       unsigned(mi.uordblks), unsigned(mi.fordblks),
	       unsigned(fake_heap_end - fake_heap_start), unsigned(brk - fake_heap_start));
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
	bool legacyWanted = true;
	g3::Settings settings;
	g3::Menu menu;
	g3::Ui ui;
	bool menuOpen = false;
	std::string settingsPath;
	std::string saveDir;
	std::string menuMessage;

	uint32_t width = 400, height = 240;
	float fpsElapsed = 0, displayedFps = 0;
	unsigned fpsFrames = 0;
	bool active = false;
	uint32_t prevButtons = 0;
	std::string cachedWorld;
	uint32_t cachedNpcs = 0;
	bool cachedHero = false;
#ifdef __3DS__
	std::vector<uint8_t> npcAnimVisible;
	std::vector<Interactive*> animatedInteractives;
	const World* animWorld = nullptr;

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
		if (npcAnimVisible.size() != npcCount) npcAnimVisible.assign(npcCount, 0);
		const float npcLim = settings.npcRangeCm() + 350.0f;
		const float npcLim2 = npcLim * npcLim;
		for (uint32_t i = 0; i < npcCount; ++i) {
			Npc* npc = w->npcById(i);
			if (npc == nullptr) continue;
			const bool hero = npc->isPlayer();
			const Tempest::Vec3 pos = npc->position();
			const float dx = pos.x - eye.x, dy = pos.y - eye.y, dz = pos.z - eye.z;
			const float d2 = dx * dx + dy * dy + dz * dz;
			const bool near = hero || (d2 <= npcLim2 && sphereVisible(pos, 250.0f));
			const bool was = npcAnimVisible[i] != 0;
			npcAnimVisible[i] = near ? 1 : 0;
			if (!near) continue;
			npc->updateAnimation(dt, !was);
		}
		if (animWorld != w) {
			animWorld = w;
			animatedInteractives.clear();
			for (uint32_t i = 0;; ++i) {
				Interactive* it = w->mobsiById(i);
				if (it == nullptr) break;
				animatedInteractives.push_back(it);
			}
		}
		const float interLim = settings.drawMetres * 100.0f + 300.0f;
		const float interLim2 = interLim * interLim;
		for (size_t j = 0; j < animatedInteractives.size(); ++j) {
			Interactive* it = animatedInteractives[j];
			if (it == nullptr) continue;
			const Tempest::Vec3 pos = it->position();
			const float dx = pos.x - eye.x, dy = pos.y - eye.y, dz = pos.z - eye.z;
			const float d2 = dx * dx + dy * dy + dz * dz;
			if (d2 > interLim2 || !sphereVisible(pos, 250.0f)) continue;
			it->updateAnimation(dt);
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
		// Release renderer caches before serializing: the 3DS heap is very tight
		// and a save needs transient memory; caches rebuild on the next frame.
		presenter.reset();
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
				return false;
			}
		} catch (const std::exception& e) {
			OG_LOG("save failed %s: %s", slot.data(), e.what());
			std::filesystem::remove(tmp, ec);
			return false;
		} catch (...) {
			OG_LOG("save failed %s: unknown", slot.data());
			std::filesystem::remove(tmp, ec);
			return false;
		}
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
		refreshWorldInfo();
		menu.open(g3::Menu::PAGE_MAIN);
		menu.close();
		menuOpen = false;
		OG_LOG("load ok %s (%s) world=%s npcs=%u", slot.data(), path.c_str(),
		       cachedWorld.c_str(), unsigned(cachedNpcs));
		return true;
	}

	void onSaveGameSignal(std::string_view slot, std::string_view name) {
		saveSlot(slot, name);
	}
	void onLoadGameSignal(std::string_view slot) {
		loadSlot(slot);
	}

	void resetObjects() {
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
		const char* uiPak = cfg.uiPakPath != nullptr ? cfg.uiPakPath : cfg.pakPath;
		impl_->portUi->init(uiPak);
		impl_->portUi->bindGothic(*impl_->gothic);
		impl_->gothic->setupGlobalScripts();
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
	return impl_ && impl_->portUi ? impl_->portUi->drawBottom() : false;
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
		g.finishLoading();
		impl_->refreshWorldInfo();
	} else if (load != Gothic::LoadState::Idle) {
		return;
	}
	if (impl_->portUi && load == Gothic::LoadState::Finalize) impl_->portUi->reset();

	uint64_t dt = dtMs;
	if (dt > 50) dt = 50;
	const float dtF = float(dt) / 1000.0f;

	auto mapButton = [](uint32_t bit, KeyCodec::Action& action) -> bool {		switch (bit) {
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

	if (!g.isPause() && impl_->playerControl) {
		const uint32_t cur = input.buttons;
		const uint32_t changed = cur ^ impl_->prevButtons;
		if (!uiCapture) {
			// Custom focus actions (containers/chests, locked doors, dead bodies)
			// are handled by the Legacy UI instead of upstream InventoryMenu.
			bool actionPress = (changed & cur & OGButton_Action) != 0;
			bool actionHeld = (cur & OGButton_Action) != 0;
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
							impl_->playerControl->onKeyPressed(KeyCodec::ActionGeneric, Tempest::KeyEvent::K_NoKey,
							                                   KeyCodec::Mapping::Primary);
						} else {
							if (impl_->actionSwallowed) {
								impl_->actionSwallowed = false;
								continue;
							}
							impl_->playerControl->onKeyReleased(KeyCodec::ActionGeneric, KeyCodec::Mapping::Primary);
						}
						continue;
					}
					KeyCodec::Action action = KeyCodec::Idle;
					if (!mapButton(bit, action)) continue;
					if (cur & bit)
						impl_->playerControl->onKeyPressed(action, Tempest::KeyEvent::K_NoKey,
						                                   KeyCodec::Mapping::Primary);
					else
						impl_->playerControl->onKeyReleased(action, KeyCodec::Mapping::Primary);
				}
			}
		} else {
			// Legacy UI owns the buttons: latch held keys and stand still.
			impl_->actionSwallowed = false;
			impl_->playerControl->clearInput();
		}
		impl_->prevButtons = cur;

		g.tick(dt);
		impl_->playerControl->tickFocus();

		if (!uiCapture && (input.lookX != 0.0f || input.lookY != 0.0f)) {
			constexpr float lookSpeed = 180.0f;
			const float lx = input.lookX * lookSpeed * dtF;
			const float ly = input.lookY * lookSpeed * dtF;
			if (Camera* cam = g.camera()) cam->onRotateMouse({ly, -lx});
			impl_->playerControl->onRotateMouse(-lx, -ly);
		}
		impl_->playerControl->tickMove(dt);
		g.tickGlobalSounds();
#ifdef __3DS__
		impl_->updateAnimations3ds(g, dt);
#else
		g.updateAnimation(dt);
#endif
	}
	if (impl_->portUi) impl_->portUi->postTick(g, uint32_t(dt), dtF);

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
	if (GameSession* s = session(); s != nullptr) s->updateListenerPos(cam->listenerPosition());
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
	try {
	World* w = impl_->gothic->world();
	WorldView* wview = impl_->gothic->worldView();
	Camera* cam = impl_->gothic->camera();
	GameSession* session = impl_->gothic->gameSession();
	if (w == nullptr || wview == nullptr || cam == nullptr || session == nullptr) return false;

	const bool legacyOn = impl_->legacy && impl_->legacy->active();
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
	g3::Mat4 legacyVp {};
	if (legacyOn) {
		const g3::Mat4 projG = g3::perspectiveLH(fd.fovY, float(impl_->width) / float(impl_->height), fd.zNear, fd.zFar);
		legacyVp = g3::mul(projG, legacyView);
		const uint32_t nowMs = uint32_t(g3::sys::timeMs());
		impl_->legacy->update(&eye.x, impl_->settings, nowMs);
		const bool indoor = impl_->legacy->indoor();
		g3::gfx::setSunShadow((!indoor && impl_->settings.sunShadows) ? 0.75f : 0.0f);
		impl_->legacy->setWaterFrame(hour, impl_->settings.waterGlint(), indoor);
		if (!indoor) {
			g3::gfx::setPass(g3::gfx::PASS_SKY);
			impl_->legacy->drawSky(eye.x, eye.y, eye.z, fd.zFar * 0.5f, hour, nowMs);
		}
		impl_->legacy->drawOpaque(legacyVp, eye.x, eye.y, eye.z, nowMs);
		float charLight[3] = {1, 1, 1};
		if (!impl_->legacy->indoor()) for (int k = 0; k < 3; ++k) charLight[k] = sky.light[k];
		impl_->legacy->drawCharacters(*w, charLight, &eye.x, legacyVp, nowMs);
		impl_->legacy->drawObjects(*w, charLight, &eye.x, legacyVp, nowMs, impl_->settings);
	}
	if (!legacyOn) {
		const bool presentOk = impl_->presenter.render(*w, *wview, *cam, impl_->settings, vp.data());
		if (!presentOk) {
			g3::gfx::frameEnd();
			return false;
		}
	}
	if (legacyOn) impl_->legacy->drawBlended();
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
	g3::gfx::frameEnd();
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
