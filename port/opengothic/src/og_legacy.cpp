#include <cerrno>
#include "og_legacy.h"

#include "og_diag.h"
#include "settings.h"
#include "g3ds/item_view.h"
#include "g3ds/math.h"
#include "g3ds/pak.h"
#include "gfx.h"
#include "model.h"
#include "sky.h"
#include "world.h"

#ifdef __3DS__
#include <3ds.h>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

#if defined(__3DS__) || defined(G3DS_RG52)
#include "g3ds/game.h"
#include "g3ds/model.h"
#include "graphics/mesh/pose.h"
#ifdef G3DS_RG52
#include "graphics/mesh/protomesh.h"
#endif
#include "graphics/mesh/skeleton.h"
#include "world/objects/interactive.h"
#include "world/objects/item.h"
#include "world/objects/npc.h"
#include "world/world.h"
#endif

namespace PortEngine {


namespace {

bool gLegacyWorldEnabled = false;
bool gLegacyVobStreaming = false;
uint32_t gLegacyVobTreeOffset = 0;

std::string legacyWorldStem(std::string_view raw) {
	std::string s(raw);
	// Keep only the file name.
	const size_t slash = s.find_last_of("/\\");
	if (slash != std::string::npos) s.erase(0, slash + 1);
	// Strip a known extension.
	const size_t dot = s.find_last_of('.');
	if (dot != std::string::npos) s.erase(dot);
	for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

#ifdef __3DS__
u32 legacyFreeLinear() { return u32(linearSpaceFree()); }
#endif

} // namespace

bool legacyWorldEnabled() { return gLegacyWorldEnabled; }
void setLegacyWorldEnabled(bool on) { gLegacyWorldEnabled = on; }
bool legacyVobStreaming() { return gLegacyVobStreaming; }
void setLegacyVobStreaming(bool on) { gLegacyVobStreaming = on; }
void setLegacyVobTreeOffset(uint32_t offset) { gLegacyVobTreeOffset = offset; }
uint32_t legacyVobTreeOffset() { return gLegacyVobTreeOffset; }

g3::Mat4 legacyViewFromOpenGothic(const float view[16]) {
	g3::Mat4 r {};
	std::memcpy(r.m, view, sizeof(r.m));
	for (int c = 0; c < 4; ++c) r.at(1, c) = -r.at(1, c);
	return r;
}

struct LegacyScene::Impl {
	g3::Pak pak;
	g3::World world;
	g3::Sky sky;
	std::string worldName;
	g3::u8 hours = 12;
	bool active = false;
	bool console = false;

#if defined(__3DS__) || defined(G3DS_RG52)
	struct CharModel {
		g3::Model body;
		g3::Model head;
		g3::Model impostor;
		bool haveBody = false;
		bool haveHead = false;
		bool haveImpostor = false;
		bool bodyTried = false;
		bool impostorTried = false;
		const void* skelPtr = nullptr;
		std::vector<uint32_t> skelHashes;
		std::vector<int> bodyNodeToOg;
		std::vector<int> headNodeToOg;
	};
	g3::TexturePool texPool;
	g3::MeshPool meshPool;
	std::unordered_map<uint32_t, g3::LookEntry> looks;
	std::unordered_map<uint32_t, uint32_t> npcLod; // look key -> 2D billboard model hash (--npc-impostor)
	bool looksLoaded = false;
	std::unordered_map<uint32_t, std::unique_ptr<CharModel>> charModels;
	std::unique_ptr<CharModel> heroModel;
	uint32_t charModelCount = 0;
	uint32_t newModelsThisFrame = 0;
	float characterRangeCm = 3300.0f;
	uint32_t charCandidates = 0, charKeyMiss = 0, charModelWait = 0, charDrawn = 0, charNoSkel = 0;
	uint32_t newVobsThisFrame = 0;
	struct VobModel {
		g3::Model model;
		bool ok = false;
	};
	std::unordered_map<uint32_t, std::unique_ptr<VobModel>> vobModels;
	std::unique_ptr<VobModel> showcaseModel;
	uint32_t showcaseHash = 0;
	uint32_t vobModelCount = 0;
	uint32_t vobDrawn = 0, vobMiss = 0, vobWait = 0;

	static std::string vobStem(const std::string& visual) {
		std::string s = visual;
		const size_t slash = s.find_last_of("/\\");
		if (slash != std::string::npos) s.erase(0, slash + 1);
		const size_t dot = s.find_last_of('.');
		if (dot != std::string::npos) s.erase(dot);
		for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
		return s;
	}

	VobModel* vobModelFor(const std::string& visual) {
		const std::string stem = vobStem(visual);
		if (stem.empty()) return nullptr;
		const std::string entryName = "model/item." + stem;
		const uint32_t hash = g3::hashName(entryName.c_str());
		auto it = vobModels.find(hash);
		if (it != vobModels.end()) return it->second ? it->second.get() : nullptr;
#ifdef G3DS_RG52
		if (newVobsThisFrame >= 6) { ++vobWait; return nullptr; }
#else
		if (vobModels.size() >= 128 || newVobsThisFrame >= 3) { ++vobWait; return nullptr; }
#endif
		++newVobsThisFrame;
		const g3::PakEntry* e = pak.find(hash);
		if (!e || e->type != g3::ASSET_MODEL) {
			vobModels.emplace(hash, nullptr);
			++vobMiss;
			return nullptr;
		}
		auto vm = std::make_unique<VobModel>();
		vm->ok = vm->model.loadEntry(pak, hash, &texPool, true, &meshPool) && vm->model.hasMesh();
		if (!vm->ok) {
			vobModels.emplace(hash, nullptr);
			++vobMiss;
			return nullptr;
		}
		VobModel* ret = vm.get();
#ifdef G3DS_RG52
		ogDiag("legacy object loaded: %s",stem.c_str());
#endif
		vobModels.emplace(hash, std::move(vm));
		++vobModelCount;
		return ret;
	}

	static void transformSkin(const Tempest::Matrix4x4& m, g3::Mat34& out, g3::Vec3& origin) {
		origin.x = m[3][0]; origin.y = m[3][1]; origin.z = m[3][2];
		for (int r = 0; r < 3; ++r) {
			out.m[r][0] = m[0][r]; out.m[r][1] = m[1][r]; out.m[r][2] = m[2][r]; out.m[r][3] = 0.0f;
		}
	}

	void loadLooks() {
		if (looksLoaded) return;
		looksLoaded = true;
		// Optional 2D character billboards (--npc-impostor).
		if (const g3::PakEntry* le = pak.find("meta/npclod"); le && le->size >= sizeof(g3::NpcLodHeader)) {
			std::vector<uint8_t> lb(le->size);
			if (pak.read(*le, lb.data())) {
				g3::NpcLodHeader lh {};
				std::memcpy(&lh, lb.data(), sizeof(lh));
				if (lh.magic == g3::NPCLOD_MAGIC && lh.version == g3::NPCLOD_VERSION && lh.count <= (1u << 20) &&
				    lb.size() == sizeof(lh) + size_t(lh.count) * sizeof(g3::NpcLodEntry)) {
					const g3::NpcLodEntry* rows = reinterpret_cast<const g3::NpcLodEntry*>(lb.data() + sizeof(lh));
					npcLod.reserve(lh.count);
					for (uint32_t i = 0; i < lh.count; ++i) npcLod.emplace(rows[i].lookKey, rows[i].model);
					ogDiag("legacy: npc billboards=%u", unsigned(npcLod.size()));
				}
			}
		}
		const g3::PakEntry* e = pak.find("meta/looks");
		if (!e || e->size < sizeof(g3::LooksHeader)) return;
		std::vector<uint8_t> blob(e->size);
		if (!pak.read(*e, blob.data())) return;
		g3::LooksHeader h {};
		std::memcpy(&h, blob.data(), sizeof(h));
		if (h.magic != g3::LOOKS_MAGIC || h.version != g3::LOOKS_VERSION || h.count > (1u << 20) ||
		    blob.size() != sizeof(h) + size_t(h.count) * sizeof(g3::LookEntry))
			return;
		const g3::LookEntry* entries = reinterpret_cast<const g3::LookEntry*>(blob.data() + sizeof(h));
		looks.reserve(h.count);
		for (uint32_t i = 0; i < h.count; ++i) looks.emplace(entries[i].key, entries[i]);
		ogDiag("legacy: looks=%u", unsigned(looks.size()));
	}

	static uint32_t mixHash(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }
	static std::string normLookName(const std::string& raw) {
		std::string s = raw;
		const size_t slash = s.find_last_of("/\\");
		if (slash != std::string::npos) s.erase(0, slash + 1);
		const size_t dot = s.find_last_of('.');
		if (dot != std::string::npos) s.erase(dot);
		for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
		return s;
	}
	static uint32_t lookKey(const std::string& script, const std::string& body, const std::string& head,
	                        const std::string& armor, int32_t bodyTex, int32_t skin, int32_t headTex, int32_t teethTex) {
		const std::string sScript = normLookName(script), sBody = normLookName(body), sHead = normLookName(head), sArmor = normLookName(armor);
		uint32_t h = 2166136261u;
		h = mixHash(h, g3::hashName(sScript.c_str()));
		h = mixHash(h, g3::hashName(sBody.c_str()));
		h = mixHash(h, g3::hashName(sHead.c_str()));
		h = mixHash(h, g3::hashName(sArmor.c_str()));
		h = mixHash(h, uint32_t(uint16_t(bodyTex)) | (uint32_t(uint16_t(skin)) << 16));
		h = mixHash(h, uint32_t(uint16_t(headTex)) | (uint32_t(uint16_t(teethTex)) << 16));
		return h ? h : 1u;
	}

	static void buildNodeMap(const g3::Model& model, const Skeleton* sk, std::vector<int>& out) {
		out.assign(model.nodeCount(), -1);
		if (sk == nullptr) return;
		for (uint32_t i = 0; i < model.nodeCount(); ++i) {
			const uint32_t h = model.node(i).nameHash;
			for (size_t j = 0; j < sk->nodes.size(); ++j) {
				if (g3::hashName(sk->nodes[j].name.c_str()) == h) {
					out[i] = int(j);
					break;
				}
			}
		}
	}

	static void buildNodeMapFromHashes(const g3::Model& model, const std::vector<uint32_t>& hashes,
	                                   std::vector<int>& out) {
		out.assign(model.nodeCount(), -1);
		for (uint32_t i = 0; i < model.nodeCount(); ++i) {
			const uint32_t h = model.node(i).nameHash;
			for (size_t j = 0; j < hashes.size(); ++j) {
				if (hashes[j] == h) {
					out[i] = int(j);
					break;
				}
			}
		}
	}

	CharModel* heroModelFor() {
		if (heroModel) return heroModel.get();
		if (newModelsThisFrame >= 2) return nullptr;
		++newModelsThisFrame;
		auto cm = std::make_unique<CharModel>();
		const uint32_t h = g3::hashName("model/hero");
		cm->haveBody = cm->body.loadEntry(pak, h, &texPool, true, &meshPool);
		if (!cm->haveBody) {
			ogDiag("legacy: model/hero load failed");
			return nullptr;
		}
		heroModel = std::move(cm);
		return heroModel.get();
	}

	CharModel* modelFor(uint32_t key, const g3::LookEntry& le) {
		auto it = charModels.find(key);
		CharModel* cm = nullptr;
		if (it != charModels.end()) {
			cm = it->second.get();
			if (cm->haveBody) return cm;
			if (cm->bodyTried) return nullptr;
		}
		if ((cm == nullptr && charModels.size() >= 128) || le.body == 0) return nullptr;
		if (newModelsThisFrame >= 2) return nullptr; // stream characters in over frames
		++newModelsThisFrame;
		if (cm == nullptr) {
			auto fresh = std::make_unique<CharModel>();
			cm = fresh.get();
			charModels.emplace(key, std::move(fresh));
		}
		cm->bodyTried = true;
		cm->haveBody = cm->body.loadEntry(pak, le.body, &texPool, true, &meshPool);
		if (!cm->haveBody) {
			ogDiag("legacy: model load failed key=%08x body=%08x", unsigned(key), unsigned(le.body));
			return nullptr;
		}
		if (le.head != 0) cm->haveHead = cm->head.loadEntry(pak, le.head, &texPool, true, &meshPool);
		if (le.head && !cm->haveHead)
			ogDiag("legacy: head load failed key=%08x head=%08x", unsigned(key), unsigned(le.head));
		if (cm->haveHead) {
			for (uint32_t i = 0; i < cm->head.partCount(); ++i) {
				if (!cm->head.partTextured(i))
					ogDiag("legacy: head texture missing key=%08x head=%08x part=%u tex=%08x pool=%u",
					       unsigned(key), unsigned(le.head), unsigned(i), unsigned(cm->head.part(i).texture),
					       unsigned(texPool.count()));
			}
		}
		++charModelCount;
		return cm;
	}

	CharModel* impostorFor(uint32_t key, uint32_t modelHash) {
		auto it = charModels.find(key);
		CharModel* cm = nullptr;
		if (it != charModels.end()) {
			cm = it->second.get();
			if (cm->haveImpostor) return cm;
			if (cm->impostorTried) return nullptr;
		}
		if (modelHash == 0 || newModelsThisFrame >= 2) return nullptr;
		if (cm == nullptr && charModels.size() >= 128) return nullptr;
		++newModelsThisFrame;
		if (cm == nullptr) {
			auto fresh = std::make_unique<CharModel>();
			cm = fresh.get();
			charModels.emplace(key, std::move(fresh));
		}
		cm->impostorTried = true;
		cm->haveImpostor = cm->impostor.loadEntry(pak, modelHash, &texPool, true, &meshPool);
		if (cm->haveImpostor) ++charModelCount;
		return cm->haveImpostor ? cm : nullptr;
	}

	static void skinFromPose(const g3::Model& model, const std::vector<int>& map, const Pose& pose, g3::Mat34* skin) {
		for (uint32_t i = 0; i < model.nodeCount(); ++i) {
			g3::Mat34 world {};
			int oi = i < map.size() ? map[i] : -1;
			if (oi >= 0 && size_t(oi) < pose.boneCount()) {
				const Tempest::Matrix4x4& bm = pose.bone(size_t(oi));
				for (int r = 0; r < 3; ++r) {
					world.m[r][0] = bm[0][r]; world.m[r][1] = bm[1][r];
					world.m[r][2] = bm[2][r]; world.m[r][3] = bm[3][r];
				}
			} else {
				world = g3::mat34Identity();
			}
			g3::Mat34 inv {};
			std::memcpy(inv.m, model.node(i).invBind, sizeof(inv.m));
			skin[i] = g3::mul(world, inv);
		}
	}

	static void skinFromPoseBones(const g3::Model& model, const std::vector<int>& map,
	                              const std::vector<Tempest::Matrix4x4>& bones, g3::Mat34* skin) {
		for (uint32_t i = 0; i < model.nodeCount(); ++i) {
			g3::Mat34 world {};
			int oi = i < map.size() ? map[i] : -1;
			if (oi >= 0 && size_t(oi) < bones.size()) {
				const Tempest::Matrix4x4& bm = bones[size_t(oi)];
				for (int r = 0; r < 3; ++r) {
					world.m[r][0] = bm[0][r]; world.m[r][1] = bm[1][r];
					world.m[r][2] = bm[2][r]; world.m[r][3] = bm[3][r];
				}
			} else {
				world = g3::mat34Identity();
			}
			g3::Mat34 inv {};
			std::memcpy(inv.m, model.node(i).invBind, sizeof(inv.m));
			skin[i] = g3::mul(world, inv);
		}
	}
#endif

	void configure(const g3::Settings& s) {
		if (!world.isOpen()) return;
		g3::StreamConfig& c = world.config();
		const float draw = std::max(1000.0f, float(s.drawMetres) * 100.0f);
		c.drawDistance = draw;
		c.loadRadius = draw + 2000.0f;
		c.unloadRadius = draw + 6000.0f;
		c.detailDistance[g3::DETAIL_ALWAYS] = 1.0e9f;
		c.detailDistance[g3::DETAIL_MEDIUM] = s.mediumObjectsCm();
		c.detailDistance[g3::DETAIL_SMALL] = s.smallObjectsCm();
		c.detailScale = 1.0f;
		c.smallLayers = s.smallLayers();
		c.sizePixels = s.objectPixels();
		c.focalPx = 208.0f;
		c.detailHysteresis = 1.1f;
		c.fadeMs = s.dissolve ? 400.0f : 0.0f;
		c.lodFadeMs = s.lodFadeMs();
		c.lodDistance = s.lodDistanceCm();
		c.lodHysteresis = 0.8f;
		c.clusterCulling = true;
		c.occlusion = s.occlusionStrength();
		c.wind = s.windStrength();
		c.windWeather = 1.0f;
		c.waves = s.waveHeightCm();
		c.waterGlint = s.waterGlint();
		c.skipCollision = true;
#if defined(__3DS__) || defined(G3DS_RG52)
		characterRangeCm = s.npcRangeCm() + 300.0f;
#endif
		c.sunMasks = s.sunShadows != 0;
		c.clouds = false;
		c.visibility = s.visibility != 0;
		c.farDistance = s.farCm();
		c.farFillNear = s.farFill != 0;
		// Console: the background loader thread would open a second copy of
		// the archive and compete for the non-thread-safe console heap; run
		// the loader on the main thread instead and pull a few chunks per
		// frame.
		c.maxLoadsPerFrame = console ? 4u : 4u;
		c.maxTextureLoadsPerFrame = console ? 8u : 16u;
		c.readAheadChunks = 0u;
		c.maxInFlight = 1u;
		c.background = false;
		c.worker = false;
		c.memoryBudget = console ? (6u << 20) : (64u << 20);
		// Keep more linear memory free for the first render frames and the
		// collision cache; the Legacy world streams the remaining chunks in
		// over the following frames.
		c.memoryReserve = console ? ((5u << 20) + (512u << 10)) : 0u;
#ifdef __3DS__
		c.freeMemory = console ? legacyFreeLinear : nullptr;
#else
		c.freeMemory = nullptr;
#endif
	}
};

LegacyScene::LegacyScene() : impl_(new Impl()) {}
LegacyScene::~LegacyScene() {
	close();
	delete impl_;
}

bool LegacyScene::active() const { return impl_ && impl_->active; }
bool LegacyScene::indoor() const { return impl_ && impl_->active && impl_->world.indoor(); }

std::string LegacyScene::worldName() const { return impl_ ? impl_->worldName : std::string(); }

bool LegacyScene::probe(const char* pakPath, std::string_view worldName, const g3::Pak* sharedPak) {
	if (pakPath == nullptr || *pakPath == '\0') return false;
	g3::Pak tmp;
	const g3::Pak* pak = sharedPak;
	if (pak == nullptr || !pak->isOpen() || std::strcmp(pak->path(), pakPath) != 0) {
		if (!tmp.open(pakPath)) return false;
		pak = &tmp;
	}
	const std::string stem = legacyWorldStem(worldName);
	if (stem.empty()) return false;
	const std::string entry = "world/" + stem;
	const g3::PakEntry* e = pak->find(entry.c_str());
	return e != nullptr && e->type == g3::ASSET_WORLD;
}

bool LegacyScene::open(const char* pakPath, std::string_view worldName, const g3::Settings& settings, bool console,
                       const g3::Pak* sharedPak) {
	close();
	if (pakPath == nullptr || *pakPath == '\0') return false;
#ifdef __3DS__
	{
		errno = 0;
		FILE* dbg = std::fopen(pakPath, "rb");
		const int e0 = errno;
		if (dbg != nullptr) std::fclose(dbg);
		ogDiag("legacy preopen fopen=%d errno=%d lin=%u", dbg != nullptr ? 1 : 0, e0, unsigned(linearSpaceFree()));
	}
#endif
	const bool shared = sharedPak != nullptr && sharedPak->isOpen() &&
	                    std::strcmp(sharedPak->path(), pakPath) == 0;
	const bool opened = shared ? impl_->pak.openFrom(pakPath, *sharedPak) : impl_->pak.open(pakPath);
	if (!opened) {
#ifdef __3DS__
		const int e1 = errno;
		void* pm = std::malloc(800000);
		ogDiag("legacy: pak open failed errno=%d lin=%u malloc=%d", e1, unsigned(linearSpaceFree()), pm != nullptr ? 1 : 0);
		if (pm != nullptr) std::free(pm);
#endif
		ogDiag("legacy: cannot open pak %s", pakPath);
		return false;
	}
	ogDiag("legacy: pak %s shared=%d", pakPath, int(shared));
	const std::string stem = legacyWorldStem(worldName);
	if (stem.empty()) {
		impl_->pak.close();
		return false;
	}
	impl_->console = console;
	// Configure before open(): World::open starts the background loader using
	// the stream config (worker, budget, read ahead).
	// OpenGothic's G3PK and Legacy's G3PK are the same format; a VFS-only
	// archive simply has no world/<name> entry and we fall back to the
	// OpenGothic presenter.
	impl_->worldName = stem;
	// We must open the world before configure() can reach its config; prepare
	// the default stream config values first by opening with a temporary
	// config that already has the desired background/budget settings.
	{
		g3::StreamConfig& c = impl_->world.config();
		c.background = false;
		c.worker = false;
		c.memoryBudget = console ? (6u << 20) : (64u << 20);
		// Keep more linear memory free for the first render frames and the
		// collision cache; the Legacy world streams the remaining chunks in
		// over the following frames.
		c.memoryReserve = console ? ((5u << 20) + (512u << 10)) : 0u;
#ifdef __3DS__
		c.freeMemory = console ? legacyFreeLinear : nullptr;
#endif
	}
	if (!impl_->world.open(&impl_->pak, stem.c_str())) {
		ogDiag("legacy: world/%s missing or incompatible in %s", stem.c_str(), pakPath);
		impl_->pak.close();
		impl_->worldName.clear();
		return false;
	}
#ifdef __3DS__
	// World::open() needs the largest LZ4 scratch buffer (the whole header
	// table); chunks read later are smaller. Drop it so the tight linear heap
	// can use the space until a chunk actually needs a scratch buffer again.
	impl_->pak.releaseScratch();
#endif
	impl_->configure(settings);
	impl_->active = true;
	ogDiag("legacy: opened world/%s chunks=%u mats=%u", stem.c_str(), unsigned(impl_->world.header().chunkCount),
	       unsigned(impl_->world.header().materialCount));
	return true;
}

void LegacyScene::close() {
	if (!impl_) return;
	if (impl_->active || impl_->world.isOpen()) {
		impl_->sky.release();
		impl_->world.close();
	}
#if defined(__3DS__) || defined(G3DS_RG52)
	impl_->charModels.clear();
	impl_->heroModel.reset();
	impl_->charModelCount = 0;
	impl_->vobModels.clear();
	impl_->showcaseModel.reset();
	impl_->showcaseHash = 0;
	impl_->vobModelCount = 0;
	impl_->texPool.release();
	impl_->meshPool.release();
	impl_->looks.clear();
	impl_->looksLoaded = false;
#endif
	impl_->pak.close();
	impl_->active = false;
	impl_->worldName.clear();
}

void LegacyScene::applySettings(const g3::Settings& settings) {
	if (impl_ && impl_->active) impl_->configure(settings);
}

void LegacyScene::preload(float eyeX, float eyeY, float eyeZ) {
	if (!impl_ || !impl_->active) return;
	impl_->world.preload(g3::Vec3 {eyeX, eyeY, eyeZ});
#ifdef __3DS__
	const g3::WorldStats& st = impl_->world.stats();
	ogDiag("legacy preload cam=%.0f/%.0f/%.0f loaded=%u pend=%u res=%u bud=%u fail=%u allocRej=%u budRej=%u lin=%u",
	       double(eyeX), double(eyeY), double(eyeZ), unsigned(st.chunksLoaded), unsigned(st.chunksPending),
	       unsigned(st.residentBytes), unsigned(st.budgetBytes), unsigned(st.loadFailures),
	       unsigned(st.allocRejects), unsigned(st.budgetRejects), unsigned(linearSpaceFree()));
#endif
}

void LegacyScene::update(const float eye[3], const g3::Settings& settings, uint32_t timeMs) {
	if (!impl_ || !impl_->active) return;
	(void)settings;
	const g3::Vec3 cam {eye[0], eye[1], eye[2]};
	impl_->world.update(cam);
	impl_->world.config().waterGlint = settings.waterGlint();
#ifdef __3DS__
	static uint32_t dbgUpd = 0;
	if (dbgUpd < 12) {
		const g3::WorldStats& st = impl_->world.stats();
		ogDiag("legacy update %u cam=%.0f/%.0f/%.0f loaded=%u pend=%u inflight=%u res=%u bud=%u fail=%u allocRej=%u budRej=%u evict=%u lin=%u",
		       unsigned(dbgUpd), double(eye[0]), double(eye[1]), double(eye[2]), unsigned(st.chunksLoaded),
		       unsigned(st.chunksPending), unsigned(st.chunksInFlight), unsigned(st.residentBytes),
		       unsigned(st.budgetBytes), unsigned(st.loadFailures), unsigned(st.allocRejects),
		       unsigned(st.budgetRejects), unsigned(st.evictions), unsigned(linearSpaceFree()));
		++dbgUpd;
	}
#endif
}

void LegacyScene::drawSky(float cameraX, float cameraY, float cameraZ, float radius, float hour, uint32_t timeMs) {
	if (!impl_ || !impl_->active) return;
	if (!(hour >= 0.0f && hour < 24.0f)) hour = 12.0f;
	const g3::SkyColors colors = g3::skyColorsAt(hour);
	g3::SkyScene scene;
	scene.hour = hour;
	impl_->sky.setScene(scene);
	// The sky is drawn in PASS_SKY and restores PASS_WORLD itself? It expects
	// PASS_SKY, so the caller switches passes around this call.
	impl_->sky.draw(g3::Vec3 {cameraX, cameraY, cameraZ}, radius, colors, float(timeMs) * 0.001f);
}

void LegacyScene::setWaterFrame(float hour, float waterGlint, bool indoor) {
	if (!impl_ || !impl_->active) return;
	(void)hour;
	(void)indoor;
	g3::StreamConfig& c = impl_->world.config();
	c.waterGlint = waterGlint;
	float sun[3];
	g3::Sky::sunDirection(hour, sun);
	for (int i = 0; i < 3; ++i) c.waterSun[i] = sun[i];
}

void LegacyScene::drawOpaque(const g3::Mat4& viewProj, float eyeX, float eyeY, float eyeZ, uint32_t timeMs,
                             bool reflection, float waterY) {
	if (!impl_ || !impl_->active) return;
	g3::gfx::setPass(g3::gfx::PASS_WORLD);
	impl_->world.draw(viewProj, g3::Vec3 {eyeX, eyeY, eyeZ}, timeMs, reflection, waterY);
}

void LegacyScene::drawBlended() {
	if (!impl_ || !impl_->active) return;
	g3::gfx::setPass(g3::gfx::PASS_BLEND);
	impl_->world.drawBlended();
}

void LegacyScene::drawCharacters(::World& world, const float light[3], const float eye[3], const g3::Mat4& viewProj,
                                 uint32_t timeMs) {
	if (!impl_ || !impl_->active) return;
	(void)world; (void)light; (void)eye; (void)viewProj; (void)timeMs;
#if defined(__3DS__) || defined(G3DS_RG52)
	impl_->loadLooks();
	if (impl_->looks.empty()) return;
	impl_->newModelsThisFrame = 0;
	impl_->charCandidates = impl_->charKeyMiss = impl_->charModelWait = impl_->charDrawn = impl_->charNoSkel = 0;
	const g3::Frustum fr = g3::frustumFromViewProj(viewProj);
	const float draw = std::min(impl_->world.config().drawDistance + 1000.0f, impl_->characterRangeCm);
	const float draw2 = draw * draw;
	const uint32_t count = world.npcCount();
	static uint32_t lastSceneTrace = 0;
	const bool scene = world.currentCs() != nullptr;
	const bool trace = scene && timeMs - lastSceneTrace >= 2000;
	if (trace) lastSceneTrace = timeMs;
	static g3::Mat34 skin[g3::MODEL_MAX_NODES];
#ifdef G3DS_RG52
	const auto* mask = world.rgCullMask({eye[0],eye[1],eye[2]},draw);
	auto nextNpc = [mask](uint32_t i) { return mask ? uint32_t(mask->next(i)) : i; };
#else
	auto nextNpc = [](uint32_t i) { return i; };
#endif
	for (uint32_t i = nextNpc(0); i < count; i = nextNpc(i+1)) {
		Npc* npc = world.npcById(i);
		if (npc == nullptr) continue;
		const Tempest::Vec3 pos = npc->position();
		const float dx = pos.x - eye[0], dy = pos.y - eye[1], dz = pos.z - eye[2];
		if (dx * dx + dy * dy + dz * dz > draw2) continue;
		const float mn[3] = {pos.x - 120.0f, pos.y - 20.0f, pos.z - 120.0f};
		const float mx[3] = {pos.x + 120.0f, pos.y + 240.0f, pos.z + 120.0f};
		const bool visible = g3::aabbInFrustum(fr, mn, mx);
		if (trace)
			ogDiag("runtime.cs actor sym=%u pos=%.1f,%.1f,%.1f view=%d move=%u ai=%d",
			       unsigned(npc->instanceSymbol()), pos.x, pos.y, pos.z, int(visible),
			       unsigned(npc->moveHint()), int(npc->isAiBusy()));
		if (!visible) continue;
		++impl_->charCandidates;
		const Skeleton* sk = npc->legacySkeleton();
		if (sk == nullptr) { ++impl_->charNoSkel; continue; }
		uint32_t key = 0;
		auto lit = impl_->looks.end();
		{
			std::string script(npc->legacySkeletonScheme());
			const std::string body(npc->legacyBody());
			const std::string head(npc->legacyHead());
			std::string armor;
			if (Item* ar = npc->currentArmor(); ar != nullptr && ar->isArmor())
				armor = ar->handle().visual_change;
			auto keyFor = [&](const std::string& outfit) {
				return Impl::lookKey(script, body, head, outfit, npc->legacyBodyTex(), npc->legacySkin(),
				                     npc->legacyHeadTex(), npc->legacyTeethTex());
			};
			key = keyFor(armor);
			lit = impl_->looks.find(key);
			// Older packs omitted the unarmoured player but included the
			// same mesh as an outfit. The baker uses armor.empty() ? body : armor.
			if (lit == impl_->looks.end() && armor.empty() && !body.empty()) {
				key = keyFor(body);
				lit = impl_->looks.find(key);
			}
			if (npc->isPlayer()) {
				static uint32_t lastPlayerKey = 0;
				if (lastPlayerKey != key) {
					lastPlayerKey = key;
					ogDiag("legacy: player key=%08x body=%s head=%s armor=%s tex=%d/%d/%d/%d source=%s",
					       unsigned(key), body.c_str(), head.c_str(), armor.c_str(), int(npc->legacyBodyTex()),
					       int(npc->legacySkin()), int(npc->legacyHeadTex()), int(npc->legacyTeethTex()),
					       lit == impl_->looks.end() ? "fallback" : "looks");
				}
			}
			if (lit == impl_->looks.end() && !npc->isPlayer()) {
				++impl_->charKeyMiss;
				static uint32_t missLog = 0;
				if (missLog < 4 || trace) {
					++missLog;
					ogDiag("legacy: char miss key=%08x script=%s body=%s head=%s armor=%s tex=%d/%d/%d/%d",
					       unsigned(key), script.c_str(), body.c_str(), head.c_str(), armor.c_str(),
					       int(npc->legacyBodyTex()), int(npc->legacySkin()), int(npc->legacyHeadTex()), int(npc->legacyTeethTex()));
				}
				continue;
			}
		}
		// 2D far LOD (--npc-impostor): beyond 20 m a look with a billboard is drawn as one cut-out quad pair.
		const float dd2 = dx * dx + dy * dy + dz * dz;
		if (dd2 > 2000.0f * 2000.0f && !npc->isPlayer()) {
			const auto imp = impl_->npcLod.find(key);
			if (imp != impl_->npcLod.end()) {
				if (Impl::CharModel* icm = impl_->impostorFor(key, imp->second)) {
					static const g3::Mat34 ident = g3::mat34Identity();
					icm->impostor.drawSkinned(&ident, g3::Vec3 {pos.x, pos.y, pos.z}, light, true, 0, false);
					++impl_->charDrawn;
					if (trace) ogDiag("runtime.cs drawn 2d sym=%u", unsigned(npc->instanceSymbol()));
					continue;
				}
			}
		}
		Impl::CharModel* cm = nullptr;
		if (lit == impl_->looks.end()) cm = impl_->heroModelFor();
		else cm = impl_->modelFor(key, lit->second);
		if (cm == nullptr) { ++impl_->charModelWait; continue; }
		if (cm->skelPtr != sk) {
			cm->skelPtr = sk;
			Impl::buildNodeMap(cm->body, sk, cm->bodyNodeToOg);
			if (cm->haveHead) Impl::buildNodeMap(cm->head, sk, cm->headNodeToOg);
		}
		const Pose& pose = npc->legacyPose();
		const bool useLod = !npc->isPlayer() && dd2 > 600.f * 600.f;
		if (useLod) {
			cm->body.prepareLod(7.0f);
			if (cm->haveHead) cm->head.prepareLod(4.0f);
		}
		Impl::skinFromPose(cm->body, cm->bodyNodeToOg, pose, skin);
		cm->body.drawSkinned(skin, g3::Vec3 {0, 0, 0}, light, true, 0, useLod);
		if (cm->haveHead) {
			Impl::skinFromPose(cm->head, cm->headNodeToOg, pose, skin);
			cm->head.drawSkinned(skin, g3::Vec3 {0, 0, 0}, light, true, 0, useLod);
		}
		++impl_->charDrawn;
		if (trace) ogDiag("runtime.cs drawn sym=%u", unsigned(npc->instanceSymbol()));
	}
	(void)timeMs;
#ifdef G3DS_RG52
	if (timeMs/1000 != lastSceneTrace/1000) {
		lastSceneTrace = timeMs;
		ogDiag("actors: candidates=%u drawn=%u missing=%u skeletonMissing=%u",impl_->charCandidates,
		       impl_->charDrawn,impl_->charKeyMiss,impl_->charNoSkel);
	}
#endif
#endif
}

void LegacyScene::drawObjects(::World& world, const float light[3], const float eye[3], const g3::Mat4& viewProj,
                              uint32_t timeMs, const g3::Settings& settings) {
	if (!impl_ || !impl_->active) return;
	(void)world; (void)light; (void)eye; (void)viewProj; (void)timeMs; (void)settings;
#if defined(__3DS__) || defined(G3DS_RG52)
	impl_->newVobsThisFrame = 0;
	impl_->vobDrawn = impl_->vobMiss = impl_->vobWait = 0;
	const g3::Frustum fr = g3::frustumFromViewProj(viewProj);
	const float draw = std::min(impl_->world.config().drawDistance + 1000.0f,
	                            std::max(3500.0f, float(settings.drawMetres) * 100.0f));
	static g3::Mat34 skin[g3::MODEL_MAX_NODES];
	auto drawVisual = [&](const std::string& visual, const Tempest::Matrix4x4& mt, float radius = 0.f) {
		g3::Vec3 origin;
		g3::Mat34 rot;
		Impl::transformSkin(mt, rot, origin);
		const float dx = origin.x - eye[0], dy = origin.y - eye[1], dz = origin.z - eye[2];
		if (dx * dx + dy * dy + dz * dz > (draw + radius) * (draw + radius)) return;
		const float r = std::max(100.f, radius);
		const float mn[3] = {origin.x - r, origin.y - r, origin.z - r};
		const float mx[3] = {origin.x + r, origin.y + std::max(250.f, r), origin.z + r};
		if (!g3::aabbInFrustum(fr, mn, mx)) return;
		Impl::VobModel* vm = impl_->vobModelFor(visual);
		if (vm == nullptr) return;
		const uint32_t nodeCount = std::min<uint32_t>(vm->model.nodeCount(), g3::MODEL_MAX_NODES);
		for (uint32_t i = 0; i < nodeCount; ++i) skin[i] = rot;
		const float* l = light;
		float lit[3] = {1.0f, 1.0f, 1.0f};
		if (l != nullptr) for (int k = 0; k < 3; ++k) lit[k] = std::max(0.25f, l[k]);
		vm->model.drawSkinned(skin, origin, lit);
		++impl_->vobDrawn;
	};
#ifdef G3DS_RG52
	g3::gfx::setTwoSided(true);
	world.detectInteractive(Tempest::Vec3{eye[0],eye[1],eye[2]},draw,[&](Interactive& it) {
		if (!it.rgVisible() || (!it.isDoor() && !it.isContainer())) return;
		const auto& name=it.rgVisualName();
		const auto& visual=it.rgVisual();
		const auto* proto=visual.protoMesh();
		const auto* sk=proto ? proto->skeleton.get() : nullptr;
		const auto* pose=visual.rgPose();
		if (it.isDoor()) {
			auto mt=it.transform();
			if (sk && pose) {
				const auto id=sk->findNode("BIP01 DOORANGLE");
				if (id<pose->boneCount() && id<sk->tr.size()) {
					auto inv=sk->tr[id];
					inv.inverse();
					mt=pose->bone(id)*inv;
				}
			}
			drawVisual(name,mt,350.f);
		} else if (sk && pose) {
			// The body is in the static chunks; the baked lid is in bone space.
			for (auto bone:{"BIP01 CHEST_BIG_1","BIP01 CHEST_SMALL_1","BIP01 DECKELH","BIP01 DECKELV"}) {
				const auto id=sk->findNode(bone);
				if (id>=pose->boneCount()) continue;
				drawVisual(Impl::vobStem(name)+"_g3lid",pose->bone(id),160.f);
				break;
			}
		}
	});
#endif
#if defined(__3DS__) || defined(G3DS_RG52)
	for (const auto& mover : world.legacyMovers())
		drawVisual(mover.visual, mover.object->transform(), mover.radius);
#endif
#ifdef G3DS_RG52
	g3::gfx::setTwoSided(false);
#endif
	world.detectItem(Tempest::Vec3 {eye[0], eye[1], eye[2]}, draw, [&](Item& it) {
		if (it.handle().visual.empty()) return;
		drawVisual(it.handle().visual, it.transform());
	});
#ifdef __3DS__
	world.detectInteractive(Tempest::Vec3 {eye[0], eye[1], eye[2]}, draw, [&](Interactive& it) {
		if (!it.legacyShowVisual()) return;
		if (it.legacyVisual().protoMesh() == nullptr) return;
		drawVisual(it.legacyVisualName(), it.legacyTransform());
	});
#endif
#endif
}

#ifdef __3DS__
void LegacyScene::capture(::World& world, const float eye[3], const g3::Settings& settings, LegacyFrameSnapshot& out) {
	out.chars.clear();
	out.objs.clear();
	if (!impl_ || !impl_->active) return;
	const float drawDist = std::max(1000.0f, float(settings.drawMetres) * 100.0f);
	const float charDraw = std::min(drawDist + 1000.0f, settings.npcRangeCm() + 300.0f);
	const float charDraw2 = charDraw * charDraw;
	size_t ci = 0;
	auto nextChar = [&]() -> LegacyCharDraw& {
		if (ci >= out.chars.size()) out.chars.emplace_back();
		return out.chars[ci++];
		};
	const uint32_t count = world.npcCount();
	for (uint32_t i = 0; i < count; ++i) {
		Npc* npc = world.npcById(i);
		if (npc == nullptr) continue;
		const Tempest::Vec3 pos = npc->position();
		const float dx = pos.x - eye[0], dy = pos.y - eye[1], dz = pos.z - eye[2];
		if (dx * dx + dy * dy + dz * dz > charDraw2) continue;
		LegacyCharDraw& e = nextChar();
		e.symbol  = uint32_t(npc->instanceSymbol());
		e.pos[0] = pos.x; e.pos[1] = pos.y; e.pos[2] = pos.z;
		e.isPlayer = npc->isPlayer();
		e.hasSkel  = npc->legacySkeleton() != nullptr;
		e.moveHint = uint8_t(npc->moveHint());
		e.aiBusy   = npc->isAiBusy();
		e.script.assign(npc->legacySkeletonScheme());
		e.body.assign(npc->legacyBody());
		e.head.assign(npc->legacyHead());
		e.armor.clear();
		if (Item* ar = npc->currentArmor(); ar != nullptr && ar->isArmor())
			e.armor.assign(ar->handle().visual_change);
		e.bodyTex  = npc->legacyBodyTex();
		e.skin     = npc->legacySkin();
		e.headTex  = npc->legacyHeadTex();
		e.teethTex = npc->legacyTeethTex();
		e.armorEmpty   = e.armor.empty();
		e.bodyNonEmpty = !e.body.empty();
		e.keyArmor = Impl::lookKey(e.script, e.body, e.head, e.armor,
		                           e.bodyTex, e.skin, e.headTex, e.teethTex);
		e.keyBody  = Impl::lookKey(e.script, e.body, e.head, e.body,
		                           e.bodyTex, e.skin, e.headTex, e.teethTex);
		const Skeleton* sk = npc->legacySkeleton();
		if (sk != nullptr) {
			const size_t n = sk->nodes.size();
			e.skelHashes.resize(n);
			for (size_t j = 0; j < n; ++j)
				e.skelHashes[j] = g3::hashName(sk->nodes[j].name.c_str());
			const Pose& pose = npc->legacyPose();
			const size_t bc = pose.boneCount();
			e.bones.resize(bc);
			for (size_t j = 0; j < bc; ++j)
				e.bones[j] = pose.bone(j);
			} else {
			e.skelHashes.clear();
			e.bones.clear();
			}
		}
	out.chars.resize(ci);

	const float draw = std::min(drawDist + 1000.0f, std::max(3500.0f, float(settings.drawMetres) * 100.0f));
	const float draw2 = draw * draw;
	size_t oi = 0;
	auto nextObj = [&]() -> LegacyObjDraw& {
		if (oi >= out.objs.size()) out.objs.emplace_back();
		return out.objs[oi++];
		};
	auto addObj = [&](std::string_view visual, const Tempest::Matrix4x4& mt, float radius) {
		LegacyObjDraw& o = nextObj();
		o.visual.assign(visual);
		o.matrix = mt;
		o.radius = radius;
		};
	for (const auto& mover : world.legacyMovers()) {
		const Tempest::Matrix4x4& mt = mover.object->transform();
		const float dx = mt.at(3,0) - eye[0], dy = mt.at(3,1) - eye[1], dz = mt.at(3,2) - eye[2];
		const float lim = draw + mover.radius;
		if (dx * dx + dy * dy + dz * dz > lim * lim) continue;
		addObj(mover.visual, mt, mover.radius);
		}
	const Tempest::Vec3 eyeV {eye[0], eye[1], eye[2]};
	world.detectItem(eyeV, draw, [&](Item& it) {
		if (it.handle().visual.empty()) return;
		addObj(it.handle().visual, it.transform(), 0.f);
		});
	world.detectInteractive(eyeV, draw, [&](Interactive& it) {
		if (!it.legacyShowVisual()) return;
		if (it.legacyVisual().protoMesh() == nullptr) return;
		addObj(it.legacyVisualName(), it.legacyTransform(), 0.f);
		});
	out.objs.resize(oi);
	}

void LegacyScene::drawCharacters(const LegacyFrameSnapshot& frame, const float light[3], const float eye[3],
                                 const g3::Mat4& viewProj, uint32_t timeMs) {
	if (!impl_ || !impl_->active) return;
	impl_->loadLooks();
	if (impl_->looks.empty()) return;
	impl_->newModelsThisFrame = 0;
	impl_->charCandidates = impl_->charKeyMiss = impl_->charModelWait = impl_->charDrawn = impl_->charNoSkel = 0;
	const g3::Frustum fr = g3::frustumFromViewProj(viewProj);
	const float draw = std::min(impl_->world.config().drawDistance + 1000.0f, impl_->characterRangeCm);
	const float draw2 = draw * draw;
	static uint32_t lastSceneTrace = 0;
	const bool scene = frame.menuOpen ? false : (frame.chars.size() != 0 && frame.status.empty() ? false : false);
	const bool trace = false;
	(void)scene; (void)trace; (void)timeMs; (void)lastSceneTrace;
	static g3::Mat34 skin[g3::MODEL_MAX_NODES];
	for (const LegacyCharDraw& e : frame.chars) {
		const float dx = e.pos[0] - eye[0], dy = e.pos[1] - eye[1], dz = e.pos[2] - eye[2];
		const float d2 = dx * dx + dy * dy + dz * dz;
		if (d2 > draw2) continue;
		const float mn[3] = {e.pos[0] - 120.0f, e.pos[1] - 20.0f, e.pos[2] - 120.0f};
		const float mx[3] = {e.pos[0] + 120.0f, e.pos[1] + 240.0f, e.pos[2] + 120.0f};
		if (!g3::aabbInFrustum(fr, mn, mx)) continue;
		++impl_->charCandidates;
		if (!e.hasSkel) { ++impl_->charNoSkel; continue; }
		uint32_t key = e.keyArmor;
		auto lit = impl_->looks.find(key);
		if (lit == impl_->looks.end() && e.armorEmpty && e.bodyNonEmpty) {
			key = e.keyBody;
			lit = impl_->looks.find(key);
			}
		// 2D far LOD (--npc-impostor): beyond 20 m a look with a billboard is drawn as one cut-out quad pair.
		if (d2 > 2000.0f * 2000.0f && !e.isPlayer) {
			const auto imp = impl_->npcLod.find(key);
			if (imp != impl_->npcLod.end()) {
				if (Impl::CharModel* icm = impl_->impostorFor(key, imp->second)) {
					static const g3::Mat34 ident = g3::mat34Identity();
					icm->impostor.drawSkinned(&ident, g3::Vec3 {e.pos[0], e.pos[1], e.pos[2]}, light, true, 0, false);
					++impl_->charDrawn;
					continue;
				}
			}
		}
		Impl::CharModel* cm = nullptr;
		if (lit == impl_->looks.end() && e.isPlayer) {
			cm = impl_->heroModelFor();
			} else if (lit == impl_->looks.end()) {
			++impl_->charKeyMiss;
			static uint32_t missLog = 0;
			if (missLog < 4) {
				++missLog;
				ogDiag("legacy: char miss key=%08x script=%s body=%s head=%s armor=%s tex=%d/%d/%d/%d",
				       unsigned(key), e.script.c_str(), e.body.c_str(), e.head.c_str(), e.armor.c_str(),
				       int(e.bodyTex), int(e.skin), int(e.headTex), int(e.teethTex));
				}
			continue;
			} else {
			cm = impl_->modelFor(key, lit->second);
			}
		if (cm == nullptr) { ++impl_->charModelWait; continue; }
		if (cm->skelHashes != e.skelHashes) {
			cm->skelHashes = e.skelHashes;
			Impl::buildNodeMapFromHashes(cm->body, e.skelHashes, cm->bodyNodeToOg);
			if (cm->haveHead) Impl::buildNodeMapFromHashes(cm->head, e.skelHashes, cm->headNodeToOg);
			}
		const bool useLod = !e.isPlayer && d2 > 600.f * 600.f;
		if (useLod) {
			cm->body.prepareLod(7.0f);
			if (cm->haveHead) cm->head.prepareLod(4.0f);
		}
		Impl::skinFromPoseBones(cm->body, cm->bodyNodeToOg, e.bones, skin);
		cm->body.drawSkinned(skin, g3::Vec3 {0, 0, 0}, light, true, 0, useLod);
		if (cm->haveHead) {
			Impl::skinFromPoseBones(cm->head, cm->headNodeToOg, e.bones, skin);
			cm->head.drawSkinned(skin, g3::Vec3 {0, 0, 0}, light, true, 0, useLod);
			}
		++impl_->charDrawn;
		}
	}

void LegacyScene::drawObjects(const LegacyFrameSnapshot& frame, const float light[3], const float eye[3],
                              const g3::Mat4& viewProj, uint32_t timeMs) {
	if (!impl_ || !impl_->active) return;
	impl_->newVobsThisFrame = 0;
	impl_->vobDrawn = impl_->vobMiss = impl_->vobWait = 0;
	const g3::Frustum fr = g3::frustumFromViewProj(viewProj);
	const float draw = std::min(impl_->world.config().drawDistance + 1000.0f,
	                            std::max(3500.0f, float(frame.settings.drawMetres) * 100.0f));
	static g3::Mat34 skin[g3::MODEL_MAX_NODES];
	for (const LegacyObjDraw& o : frame.objs) {
		g3::Vec3 origin;
		g3::Mat34 rot;
		Impl::transformSkin(o.matrix, rot, origin);
		const float dx = origin.x - eye[0], dy = origin.y - eye[1], dz = origin.z - eye[2];
		if (dx * dx + dy * dy + dz * dz > (draw + o.radius) * (draw + o.radius)) continue;
		const float r = std::max(100.f, o.radius);
		const float mn[3] = {origin.x - r, origin.y - r, origin.z - r};
		const float mx[3] = {origin.x + r, origin.y + std::max(250.f, r), origin.z + r};
		if (!g3::aabbInFrustum(fr, mn, mx)) continue;
		Impl::VobModel* vm = impl_->vobModelFor(o.visual);
		if (vm == nullptr) continue;
		const uint32_t nodeCount = std::min<uint32_t>(vm->model.nodeCount(), g3::MODEL_MAX_NODES);
		for (uint32_t i = 0; i < nodeCount; ++i) skin[i] = rot;
		const float* l = light;
		float lit[3] = {1.0f, 1.0f, 1.0f};
		if (l != nullptr) for (int k = 0; k < 3; ++k) lit[k] = std::max(0.25f, l[k]);
		vm->model.drawSkinned(skin, origin, lit);
		++impl_->vobDrawn;
		}
	(void)timeMs;
	}
#endif

void LegacyScene::drawItemShowcase(std::string_view visual, const float eye[3], const float front[3], const float right[3],
                                    const float up[3], float fovY, int screenW, int screenH, int infoX0, int infoX1, int infoY0,
                                    int infoY1, int modelW, float angle) {
	if (!impl_ || !impl_->active || visual.empty()) return;
#if defined(__3DS__) || defined(G3DS_RG52)
	const std::string stem = Impl::vobStem(std::string(visual));
	if (stem.empty()) return;
	const std::string entryName = "model/item." + stem;
	const uint32_t hash = g3::hashName(entryName.c_str());
	if (impl_->showcaseHash != hash) {
		impl_->showcaseModel.reset();
		impl_->showcaseHash = hash;
		const g3::PakEntry* e = impl_->pak.find(hash);
		if (e && e->type == g3::ASSET_MODEL) {
			auto m = std::make_unique<Impl::VobModel>();
			m->ok = m->model.loadEntry(impl_->pak, hash, &impl_->texPool, true, &impl_->meshPool) && m->model.hasMesh();
			if (m->ok) impl_->showcaseModel = std::move(m);
			ogDiag("legacy showcase visual=%.*s model=%d nodes=%u", int(visual.size()), visual.data(),
			       int(impl_->showcaseModel && impl_->showcaseModel->ok),
			       unsigned(impl_->showcaseModel ? impl_->showcaseModel->model.nodeCount() : 0u));
		}
	}
	if (!impl_->showcaseModel || !impl_->showcaseModel->ok) return;
	const g3::Model& model = impl_->showcaseModel->model;
	const g3::ModelHeader& mh = model.header();
	const float dx = mh.bbMax[0] - mh.bbMin[0], dy = mh.bbMax[1] - mh.bbMin[1], dz = mh.bbMax[2] - mh.bbMin[2];
	const float size = sqrtf(dx * dx + dy * dy + dz * dz);
	if (size <= 0.0f || screenW <= 0 || screenH <= 0) return;
	const g3::Vec3 f {front[0], front[1], front[2]};
	const g3::Vec3 r {right[0], right[1], right[2]};
	const g3::Vec3 u {up[0], up[1], up[2]};
	const float sx = float(infoX1 - modelW / 2), sy = float(infoY0 + infoY1) * 0.5f;
	const float ndcX = sx / float(screenW) * 2.0f - 1.0f, ndcY = 1.0f - sy / float(screenH) * 2.0f;
	const float dist = 50.0f, halfH = dist * tanf(fovY * 0.5f), halfW = halfH * float(screenW) / float(screenH);
	const g3::Vec3 anchor = g3::Vec3 {eye[0], eye[1], eye[2]} + f * dist + r * (ndcX * halfW) + u * (ndcY * halfH);
	const float boxH = float(infoY1 - infoY0 - 10) / float(screenH) * 2.0f * halfH;
	const float s = boxH / size;
	const g3::Mat34 show = g3::itemShowcase(mh.bbMin, mh.bbMax);
	const float sizes[3] = {dx, dy, dz};
	float longest = 0.0f, second = 0.0f;
	for (float d : sizes) {
		if (d > longest) { second = longest; longest = d; }
		else if (d > second) second = d;
	}
	const bool lying = longest >= 1.8f * second;
	const g3::Vec3 axis = lying ? g3::Vec3 {0.70710678f, 0.70710678f, 0.0f} : g3::Vec3 {0.0f, 1.0f, 0.0f};
	const float sa = sinf(angle * 0.5f);
	const g3::Mat34 spin = g3::mat34From({axis.x * sa, axis.y * sa, axis.z * sa, cosf(angle * 0.5f)}, {0, 0, 0});
	g3::Mat34 toWorld {};
	const g3::Vec3 cols[3] = {r, u, f};
	for (int k = 0; k < 3; ++k) {
		toWorld.m[0][k] = cols[k].x;
		toWorld.m[1][k] = cols[k].y;
		toWorld.m[2][k] = cols[k].z;
		toWorld.m[k][3] = 0.0f;
	}
	g3::Mat34 skin = g3::mul(toWorld, g3::mul(spin, show));
	const float c[3] = {(mh.bbMin[0] + mh.bbMax[0]) * 0.5f, (mh.bbMin[1] + mh.bbMax[1]) * 0.5f,
	                    (mh.bbMin[2] + mh.bbMax[2]) * 0.5f};
	for (int row = 0; row < 3; ++row) {
		for (int k = 0; k < 3; ++k) skin.m[row][k] *= s;
		skin.m[row][3] = -(skin.m[row][0] * c[0] + skin.m[row][1] * c[1] + skin.m[row][2] * c[2]);
	}
	static g3::Mat34 skinArr[g3::MODEL_MAX_NODES];
	const uint32_t nodeCount = std::min<uint32_t>(model.nodeCount(), g3::MODEL_MAX_NODES);
	for (uint32_t i = 0; i < nodeCount; ++i) skinArr[i] = skin;
	const float light[3] = {1.1f, 1.08f, 1.0f};
	model.drawSkinned(skinArr, anchor, light);
#else
	(void)visual; (void)eye; (void)front; (void)right; (void)up; (void)fovY; (void)screenW; (void)screenH;
	(void)infoX0; (void)infoX1; (void)infoY0; (void)infoY1; (void)modelW; (void)angle;
#endif
}

LegacyStats LegacyScene::stats() const {
	LegacyStats o;
	if (!impl_ || !impl_->active) return o;
	const g3::WorldStats& s = impl_->world.stats();
	o.active = true;
	o.chunksTotal = s.chunksTotal;
	o.chunksLoaded = s.chunksLoaded;
	o.chunksDrawn = s.chunksDrawn;
	o.drawCalls = s.drawCalls;
	o.triangles = s.trianglesDrawn;
	o.blendedDrawCalls = s.blendedDrawCalls;
	o.lodChunks = s.lodChunks;
	o.farTriangles = s.farTriangles;
	o.residentBytes = s.residentBytes;
	o.collisionBytes = s.collisionBytes;
	o.loadFailures = s.loadFailures;
	o.hasFar = impl_->world.hasFarLayer();
#if defined(__3DS__) || defined(G3DS_RG52)
	o.charCandidates = impl_->charCandidates;
	o.charKeyMiss = impl_->charKeyMiss;
	o.charModelWait = impl_->charModelWait;
	o.charDrawn = impl_->charDrawn;
	o.vobDrawn = impl_->vobDrawn;
#endif
	return o;
}

} // namespace PortEngine
