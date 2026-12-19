#include <cerrno>
#include "og_legacy.h"

#include "og_diag.h"
#include "settings.h"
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
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

#ifdef __3DS__
#include "g3ds/game.h"
#include "g3ds/model.h"
#include "graphics/mesh/pose.h"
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

#ifdef __3DS__
	struct CharModel {
		g3::Model body;
		g3::Model head;
		bool haveBody = false;
		bool haveHead = false;
		const void* skelPtr = nullptr;
		std::vector<uint32_t> skelHashes;
		std::vector<int> bodyNodeToOg;
		std::vector<int> headNodeToOg;
	};
	g3::TexturePool texPool;
	g3::MeshPool meshPool;
	std::unordered_map<uint32_t, g3::LookEntry> looks;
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
		if (vobModels.size() >= 128 || newVobsThisFrame >= 3) { ++vobWait; return nullptr; }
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
		if (it != charModels.end()) return it->second.get();
		if (charModels.size() >= 128 || le.body == 0) return nullptr;
		if (newModelsThisFrame >= 2) return nullptr; // stream characters in over frames
		++newModelsThisFrame;
		auto cm = std::make_unique<CharModel>();
		cm->haveBody = cm->body.loadEntry(pak, le.body, &texPool, true, &meshPool);
		if (!cm->haveBody) {
			ogDiag("legacy: model load failed key=%08x body=%08x", unsigned(key), unsigned(le.body));
			return nullptr;
		}
		if (le.head != 0) cm->haveHead = cm->head.loadEntry(pak, le.head, &texPool, true, &meshPool);
		CharModel* ret = cm.get();
		charModels.emplace(key, std::move(cm));
		++charModelCount;
		return ret;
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
#ifdef __3DS__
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
		c.memoryReserve = console ? (2u << 20) : 0u;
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

bool LegacyScene::probe(const char* pakPath, std::string_view worldName) {
	if (pakPath == nullptr || *pakPath == '\0') return false;
	g3::Pak pak;
	if (!pak.open(pakPath)) return false;
	const std::string stem = legacyWorldStem(worldName);
	if (stem.empty()) return false;
	const std::string entry = "world/" + stem;
	const g3::PakEntry* e = pak.find(entry.c_str());
	return e != nullptr && e->type == g3::ASSET_WORLD;
}

bool LegacyScene::open(const char* pakPath, std::string_view worldName, const g3::Settings& settings, bool console) {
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
	if (!impl_->pak.open(pakPath)) {
#ifdef __3DS__
		const int e1 = errno;
		void* pm = std::malloc(800000);
		ogDiag("legacy: pak open failed errno=%d lin=%u malloc=%d", e1, unsigned(linearSpaceFree()), pm != nullptr ? 1 : 0);
		if (pm != nullptr) std::free(pm);
#endif
		ogDiag("legacy: cannot open pak %s", pakPath);
		return false;
	}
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
		c.memoryReserve = console ? (2u << 20) : 0u;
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
#ifdef __3DS__
	impl_->charModels.clear();
	impl_->heroModel.reset();
	impl_->charModelCount = 0;
	impl_->vobModels.clear();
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
#ifdef __3DS__
	impl_->loadLooks();
	if (impl_->looks.empty()) return;
	impl_->newModelsThisFrame = 0;
	impl_->charCandidates = impl_->charKeyMiss = impl_->charModelWait = impl_->charDrawn = impl_->charNoSkel = 0;
	const g3::Frustum fr = g3::frustumFromViewProj(viewProj);
	const float draw = std::min(impl_->world.config().drawDistance + 1000.0f, impl_->characterRangeCm);
	const float draw2 = draw * draw;
	const uint32_t count = world.npcCount();
	static g3::Mat34 skin[g3::MODEL_MAX_NODES];
	for (uint32_t i = 0; i < count; ++i) {
		Npc* npc = world.npcById(i);
		if (npc == nullptr) continue;
		const Tempest::Vec3 pos = npc->position();
		const float dx = pos.x - eye[0], dy = pos.y - eye[1], dz = pos.z - eye[2];
		if (dx * dx + dy * dy + dz * dz > draw2) continue;
		const float mn[3] = {pos.x - 120.0f, pos.y - 20.0f, pos.z - 120.0f};
		const float mx[3] = {pos.x + 120.0f, pos.y + 240.0f, pos.z + 120.0f};
		if (!g3::aabbInFrustum(fr, mn, mx)) continue;
		++impl_->charCandidates;
		const Skeleton* sk = npc->legacySkeleton();
		if (sk == nullptr) { ++impl_->charNoSkel; continue; }
		Impl::CharModel* cm = nullptr;
		if (npc->isPlayer()) {
			// The player keeps the dedicated baked hero model (model/hero):
			// meta/looks only lists the NPC looks and their armours.
			cm = impl_->heroModelFor();
		} else {
			std::string script(npc->legacySkeletonScheme());
			const std::string body(npc->legacyBody());
			const std::string head(npc->legacyHead());
			std::string armor;
			if (Item* ar = npc->currentArmor(); ar != nullptr && ar->isArmor())
				armor = ar->handle().visual_change;
			const uint32_t key = Impl::lookKey(script, body, head, armor, npc->legacyBodyTex(), npc->legacySkin(),
			                                   npc->legacyHeadTex(), npc->legacyTeethTex());
			auto lit = impl_->looks.find(key);
			if (lit == impl_->looks.end()) {
				++impl_->charKeyMiss;
				static uint32_t missLog = 0;
				if (missLog < 4) {
					++missLog;
					ogDiag("legacy: char miss key=%08x script=%s body=%s head=%s armor=%s tex=%d/%d/%d/%d",
					       unsigned(key), script.c_str(), body.c_str(), head.c_str(), armor.c_str(),
					       int(npc->legacyBodyTex()), int(npc->legacySkin()), int(npc->legacyHeadTex()), int(npc->legacyTeethTex()));
				}
				continue;
			}
			cm = impl_->modelFor(key, lit->second);
		}
		if (cm == nullptr) { ++impl_->charModelWait; continue; }
		if (cm->skelPtr != sk) {
			cm->skelPtr = sk;
			Impl::buildNodeMap(cm->body, sk, cm->bodyNodeToOg);
			if (cm->haveHead) Impl::buildNodeMap(cm->head, sk, cm->headNodeToOg);
		}
		const Pose& pose = npc->legacyPose();
		Impl::skinFromPose(cm->body, cm->bodyNodeToOg, pose, skin);
		cm->body.drawSkinned(skin, g3::Vec3 {0, 0, 0}, light);
		if (cm->haveHead) {
			Impl::skinFromPose(cm->head, cm->headNodeToOg, pose, skin);
			cm->head.drawSkinned(skin, g3::Vec3 {0, 0, 0}, light);
		}
		++impl_->charDrawn;
	}
	(void)timeMs;
#endif
}

void LegacyScene::drawObjects(::World& world, const float light[3], const float eye[3], const g3::Mat4& viewProj,
                              uint32_t timeMs, const g3::Settings& settings) {
	if (!impl_ || !impl_->active) return;
	(void)world; (void)light; (void)eye; (void)viewProj; (void)timeMs; (void)settings;
#ifdef __3DS__
	impl_->newVobsThisFrame = 0;
	impl_->vobDrawn = impl_->vobMiss = impl_->vobWait = 0;
	const g3::Frustum fr = g3::frustumFromViewProj(viewProj);
	const float draw = std::min(impl_->world.config().drawDistance + 1000.0f,
	                            std::max(3500.0f, float(settings.drawMetres) * 100.0f));
	const float draw2 = draw * draw;
	static g3::Mat34 skin[g3::MODEL_MAX_NODES];
	auto drawVisual = [&](const std::string& visual, const Tempest::Matrix4x4& mt) {
		g3::Vec3 origin;
		g3::Mat34 rot;
		Impl::transformSkin(mt, rot, origin);
		const float dx = origin.x - eye[0], dy = origin.y - eye[1], dz = origin.z - eye[2];
		if (dx * dx + dy * dy + dz * dz > draw2) return;
		const float mn[3] = {origin.x - 100.0f, origin.y - 100.0f, origin.z - 100.0f};
		const float mx[3] = {origin.x + 100.0f, origin.y + 250.0f, origin.z + 100.0f};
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
	world.detectItem(Tempest::Vec3 {eye[0], eye[1], eye[2]}, draw, [&](Item& it) {
		if (it.handle().visual.empty()) return;
		drawVisual(it.handle().visual, it.transform());
	});
	for (uint32_t i = 0;; ++i) {
		Interactive* it = world.mobsiById(i);
		if (it == nullptr) break;
		if (!it->legacyShowVisual()) continue;
		if (it->legacyVisual().protoMesh() == nullptr) continue;
		drawVisual(it->legacyVisualName(), it->transform());
	}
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
#ifdef __3DS__
	o.charCandidates = impl_->charCandidates;
	o.charKeyMiss = impl_->charKeyMiss;
	o.charModelWait = impl_->charModelWait;
	o.charDrawn = impl_->charDrawn;
	o.vobDrawn = impl_->vobDrawn;
#endif
	return o;
}

} // namespace PortEngine
