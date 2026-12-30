#include "og_archolos.h"

#include <zenkit/DaedalusVm.hh>
#include <zenkit/addon/daedalus.hh>
#include <Tempest/Log>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <system_error>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>

#include "game/gamescript.h"
#include "game/questlog.h"
#include "world/world.h"
#include "world/objects/npc.h"
#include "world/objects/item.h"
#include "world/objects/interactive.h"

#ifdef __3DS__
#include "game/compatibility/directmemory.h"
#endif

namespace g3::og {

namespace {

bool equalsAsciiCI(std::string_view a, std::string_view b) {
	if (a.size() != b.size()) return false;
	for (size_t i = 0; i < a.size(); ++i) {
		unsigned char ca = static_cast<unsigned char>(a[i]);
		unsigned char cb = static_cast<unsigned char>(b[i]);
		if (ca >= 'a' && ca <= 'z') ca = static_cast<unsigned char>(ca - 'a' + 'A');
		if (cb >= 'a' && cb <= 'z') cb = static_cast<unsigned char>(cb - 'a' + 'A');
		if (ca != cb) return false;
	}
	return true;
}

template <class T>
class InstanceScope final {
public:
	InstanceScope(zenkit::DaedalusSymbol* sym, const std::shared_ptr<T>& value) : sym(sym) {
		if (!sym || sym->type() != zenkit::DaedalusDataType::INSTANCE) {
			this->sym = nullptr;
			return;
		}
#ifdef __3DS__
		keep = sym->getInstanceFast();
#else
		keep = sym->get_instance();
#endif
		prev = keep.get();
		if (value)
			setInstance(std::shared_ptr<zenkit::DaedalusInstance>(
			    std::shared_ptr<zenkit::DaedalusInstance>(), static_cast<zenkit::DaedalusInstance*>(value.get())));
		else
			setInstance(std::shared_ptr<zenkit::DaedalusInstance>());
	}

	~InstanceScope() {
		if (!sym) return;
		if (prev != nullptr)
			setInstance(std::shared_ptr<zenkit::DaedalusInstance>(
			    std::shared_ptr<zenkit::DaedalusInstance>(), prev));
		else
			setInstance(std::shared_ptr<zenkit::DaedalusInstance>());
	}

	InstanceScope(const InstanceScope&) = delete;
	InstanceScope& operator=(const InstanceScope&) = delete;

private:
	void setInstance(const std::shared_ptr<zenkit::DaedalusInstance>& v) {
#ifdef __3DS__
		sym->setInstanceFast(v);
#else
		sym->set_instance(v);
#endif
	}

	zenkit::DaedalusSymbol* sym = nullptr;
	zenkit::DaedalusInstance* prev = nullptr;
	std::shared_ptr<zenkit::DaedalusInstance> keep;
};

struct SessionEntry final {
	std::unique_ptr<ArcholosCompat> compat;
	DirectMemory* dma = nullptr;
};

std::unordered_map<const GameScript*, SessionEntry>& sessionMap() {
	static std::unordered_map<const GameScript*, SessionEntry> map;
	return map;
}

SessionEntry* sessionEntryFor(GameScript* script) {
	if (script == nullptr) return nullptr;
	auto& map = sessionMap();
	auto it = map.find(script);
	if (it == map.end()) return nullptr;
	return &it->second;
}

ArcholosCompat* archolosFor(GameScript* script) {
	auto* e = sessionEntryFor(script);
	return e != nullptr ? e->compat.get() : nullptr;
}

} // namespace

std::unordered_map<const Npc*, Interactive*>& focusInteractiveMap() {
	static std::unordered_map<const Npc*, Interactive*> map;
	return map;
}

std::unordered_map<const Npc*, int32_t>& interactMobMap() {
	static std::unordered_map<const Npc*, int32_t> map;
	return map;
}

void archolosSetFocusInteractive(const Npc* npc, Interactive* mob) {
	if (npc == nullptr) return;
	if (mob != nullptr)
		focusInteractiveMap()[npc] = mob;
	else
		focusInteractiveMap().erase(npc);
}

Interactive* archolosFocusInteractive(const Npc* npc) {
	if (npc == nullptr) return nullptr;
	auto& map = focusInteractiveMap();
	auto it = map.find(npc);
	return it != map.end() ? it->second : nullptr;
}

void archolosSyncPicklockSpell(Npc& npc, int32_t spellId) {
#ifdef __3DS__
	auto* mob = archolosFocusInteractive(&npc);
	if (mob == nullptr || mob->isCracked()) return;
	GameScript& sc = npc.world().script();
	auto* spl = sc.getVm().find_symbol_by_name("SPL_PICKLOCK");
	if (spl == nullptr || spl->type() != zenkit::DaedalusDataType::INT || spl->count() == 0) return;
	int32_t pickId = -1;
	try { pickId = spl->get_int(); } catch (...) { return; }
	if (pickId < 0 || spellId != pickId) return;
	auto* e = sessionEntryFor(&sc);
	if (e == nullptr || e->dma == nullptr) return;
	if (e->dma->mobBlockUnlocked(mob)) {
		mob->setAsCracked(true);
		Tempest::Log::i("archolos hook: SPELL_PICKLOCK unlocked ", mob->displayName());
	}
#else
	(void)npc;
	(void)spellId;
#endif
}

namespace {

// ---------------------------------------------------------------------------
// Archolos 2.0 oCNPC engine-member compatibility
// ---------------------------------------------------------------------------
//
// 2.0 scripts read a few fields of the engine-side oCNpc object directly
// through the OCNPC class (visual body/head names, bitfields, overlay list,
// focus/interaction pointers).  ZenKit only models C_NPC/INpc, so the fields
// that overlap C_NPC are registered on INpc and the remaining engine-only
// fields are resolved here.  Without this, every B_RefreshAtInsert on Mainland
// reads a zero inventory pointer and LeGo's List_ForFS logs hundreds of
// MEM_ERROR stacktraces (which made the first 3DS frame take ~50 seconds).

std::unordered_map<const zenkit::INpc*, std::int32_t>& ocnpcBitFlags() {
	static std::unordered_map<const zenkit::INpc*, std::int32_t> flags;
	return flags;
}

Npc* ocnpcNpc(zenkit::DaedalusInstance const* ctx) {
	if (ctx == nullptr || ctx->user_ptr == nullptr) return nullptr;
	if (ctx->instance_type() != &typeid(zenkit::INpc)) return nullptr;
	return static_cast<Npc*>(ctx->user_ptr);
}

std::string_view ocnpcField(zenkit::DaedalusSymbol const* sym) {
	if (sym == nullptr) return {};
	const std::string_view n = sym->name();
	if (n.size() <= 6 || n.substr(0, 6) != "OCNPC.") return {};
	return n.substr(6);
}

bool ocnpcGetInt(zenkit::DaedalusInstance const* ctx,
                 zenkit::DaedalusSymbol const* sym,
                 std::uint16_t index,
                 std::int32_t* out) {
	Npc* npc = ocnpcNpc(ctx);
	if (npc == nullptr || out == nullptr) return false;
	const std::string_view f = ocnpcField(sym);
	if (f.empty()) return false;

	if (f == "BITFIELD") {
		if (index == 0) {
			// Bits 14..29 hold the body texture variation; the remaining bits
			// are engine flags (MOVLOCK, ISSUMMONED, ...) written by scripts.
			std::uint32_t v = std::uint32_t(ocnpcBitFlags()[static_cast<const zenkit::INpc*>(ctx)]);
			v &= ~0x3FFFC000u;
			v |= (std::uint32_t(npc->legacyBodyTex()) & 0xFFFFu) << 14;
			*out = std::int32_t(v);
		} else if (index == 1) {
			*out = std::int32_t((std::uint32_t(npc->legacySkin()) & 0xFFFFu) |
			                    ((std::uint32_t(npc->legacyHeadTex()) & 0xFFFFu) << 16));
		} else if (index == 2) {
			*out = std::int32_t(std::uint32_t(npc->legacyTeethTex()) & 0xFFFFu);
		} else if (index == 4) {
			// The runtime registers a body-state hook when the full Npc class
			// is available; in lightweight script-only builds this is zero.
			*out = 0;
		} else {
			*out = 0;
		}
		return true;
	}
	if (f == "MODEL_SCALE") {
		const Tempest::Vec3 s = npc->modelScale();
		const float v = index == 0 ? s.x : (index == 1 ? s.y : s.z);
		std::int32_t bits = 0;
		std::memcpy(&bits, &v, sizeof(bits));
		*out = bits;
		return true;
	}
	if (f == "INSTANZ") {
		*out = std::int32_t(npc->handle().symbol_index());
		return true;
	}
	if (f == "FOCUS_VOB") {
#ifdef __3DS__
		if (auto* mob = archolosFocusInteractive(npc)) {
			if (auto* e = sessionEntryFor(&npc->world().script()); e != nullptr && e->dma != nullptr) {
				*out = e->dma->mobBlockPtr(mob, mob->pickLockCode(), !mob->isCracked());
				return true;
			}
		}
#endif
		*out = 0;
		return true;
	}
	if (f == "INTERACTMOB") {
		auto& map = interactMobMap();
		auto it = map.find(npc);
		*out = it != map.end() ? it->second : 0;
		return true;
	}

	// Engine-only pointers/transient state (inventory2 containers, focus and
	// interaction VOBs, overlays, spell book, animation controller, ...).
	// Returning zero keeps the scripts on their safe fallback paths.
	*out = 0;
	return true;
}

bool ocnpcSetInt(zenkit::DaedalusInstance* ctx,
                 zenkit::DaedalusSymbol const* sym,
                 std::uint16_t index,
                 std::int32_t value) {
	Npc* npc = ocnpcNpc(ctx);
	if (npc == nullptr) return false;
	const std::string_view f = ocnpcField(sym);
	if (f.empty()) return false;

	if (f == "BITFIELD" && index == 0) {
		const zenkit::INpc* key = static_cast<const zenkit::INpc*>(ctx);
		const std::int32_t flags = value & ~std::int32_t(0x3FFFC000u);
		if (flags == 0)
			ocnpcBitFlags().erase(key);
		else
			ocnpcBitFlags()[key] = flags;
		return true;
	}
	if (f == "INTERACTMOB") {
		interactMobMap()[npc] = value;
		return true;
	}
	return true;
}

bool ocnpcGetFloat(zenkit::DaedalusInstance const* ctx,
                   zenkit::DaedalusSymbol const* sym,
                   std::uint16_t,
                   float* out) {
	if (out == nullptr) return false;
	Npc* npc = ocnpcNpc(ctx);
	if (npc == nullptr) return false;
	const std::string_view f = ocnpcField(sym);
	if (f.empty()) return false;
	*out = 0.f;
	return true;
}

bool ocnpcSetFloat(zenkit::DaedalusInstance* ctx,
                   zenkit::DaedalusSymbol const* sym,
                   std::uint16_t,
                   float) {
	Npc* npc = ocnpcNpc(ctx);
	if (npc == nullptr) return false;
	return !ocnpcField(sym).empty();
}

bool ocnpcGetString(zenkit::DaedalusInstance const* ctx,
                    zenkit::DaedalusSymbol const* sym,
                    std::uint16_t,
                    std::string* out) {
	Npc* npc = ocnpcNpc(ctx);
	if (npc == nullptr || out == nullptr) return false;
	const std::string_view f = ocnpcField(sym);
	if (f.empty()) return false;
	if (f == "BODY_VISUALNAME")
		*out = std::string(npc->legacyBody());
	else if (f == "HEAD_VISUALNAME")
		*out = std::string(npc->legacyHead());
	else
		out->clear();
	return true;
}

bool ocnpcSetString(zenkit::DaedalusInstance* ctx,
                    zenkit::DaedalusSymbol const* sym,
                    std::uint16_t,
                    std::string_view) {
	Npc* npc = ocnpcNpc(ctx);
	if (npc == nullptr) return false;
	return !ocnpcField(sym).empty();
}

OcnpcItemFlagHook gOcnpcItemFlagHook = nullptr;

void adjustItemFlags(const std::shared_ptr<zenkit::INpc>& npcRef, bool addArmorFlag) {
	if (gOcnpcItemFlagHook != nullptr) gOcnpcItemFlagHook(npcRef, addArmorFlag);
}

void installOcnpcCompat(GameScript& script) {
	auto& vm = script.getVm();
	auto reg = [&](std::string_view name, auto member) {
		if (vm.find_symbol_by_name(name) == nullptr) return;
		try {
			vm.register_member(name, member);
		} catch (...) {
		}
	};

	// oCNPC embeds C_NPC at the same offsets; map those members onto INpc.
	reg("OCNPC.IDX", &zenkit::INpc::id);
	reg("OCNPC.NAME", &zenkit::INpc::name);
	reg("OCNPC.SLOT", &zenkit::INpc::slot);
	reg("OCNPC.EFFECT", &zenkit::INpc::effect);
	reg("OCNPC.NPCTYPE", &zenkit::INpc::type);
	reg("OCNPC.VARIOUSFLAGS", &zenkit::INpc::flags);
	reg("OCNPC.ATTRIBUTE", &zenkit::INpc::attribute);
	reg("OCNPC.HITCHANCE", &zenkit::INpc::hitchance);
	reg("OCNPC.PROTECTION", &zenkit::INpc::protection);
	reg("OCNPC.DAMAGE", &zenkit::INpc::damage);
	reg("OCNPC.DAMAGETYPE", &zenkit::INpc::damage_type);
	reg("OCNPC.GUILD", &zenkit::INpc::guild);
	reg("OCNPC.LEVEL", &zenkit::INpc::level);
	reg("OCNPC.MISSION", &zenkit::INpc::mission);
	reg("OCNPC.FIGHTTACTIC", &zenkit::INpc::fight_tactic);
	reg("OCNPC.FMODE", &zenkit::INpc::weapon);
	reg("OCNPC.VOICE", &zenkit::INpc::voice);
	reg("OCNPC.VOICEPITCH", &zenkit::INpc::voice_pitch);
	reg("OCNPC.MASS", &zenkit::INpc::body_mass);
	reg("OCNPC.DAILY_ROUTINE", &zenkit::INpc::daily_routine);
	reg("OCNPC.STARTAISTATE", &zenkit::INpc::start_aistate);
	reg("OCNPC.SPAWNPOINT", &zenkit::INpc::spawnpoint);
	reg("OCNPC.SPAWNDELAY", &zenkit::INpc::spawn_delay);
	reg("OCNPC.SENSES", &zenkit::INpc::senses);
	reg("OCNPC.SENSES_RANGE", &zenkit::INpc::senses_range);
	reg("OCNPC.AISCRIPTVARS", &zenkit::INpc::aivar);
	reg("OCNPC.WPNAME", &zenkit::INpc::wp);
	reg("OCNPC.EXPERIENCE_POINTS", &zenkit::INpc::exp);
	reg("OCNPC.EXPERIENCE_POINTS_NEXT_LEVEL", &zenkit::INpc::exp_next);
	reg("OCNPC.LEARN_POINTS", &zenkit::INpc::lp);
	reg("OCNPC.BODYSTATEINTERRUPTABLEOVERRIDE", &zenkit::INpc::bodystate_interruptable_override);
	reg("OCNPC.NOFOCUS", &zenkit::INpc::no_focus);

	// Archolos 2.0 hooks read oCItem engine members through the OCITEM class.
	// Its data block matches C_ITEM (same offsets); expose it on IItem too so
	// item hook bodies can read OCITEM.MAGIC/FLAGS/etc. without throwing.
	auto regItem = [&](std::string_view name, auto member) {
		if (vm.find_symbol_by_name(name) == nullptr) return;
		try {
			vm.register_member(name, member);
		} catch (...) {
		}
	};
	regItem("OCITEM.ID",             &zenkit::IItem::id);
	regItem("OCITEM.NAME",           &zenkit::IItem::name);
	regItem("OCITEM.NAMEID",         &zenkit::IItem::name_id);
	regItem("OCITEM.HP",             &zenkit::IItem::hp);
	regItem("OCITEM.HP_MAX",         &zenkit::IItem::hp_max);
	regItem("OCITEM.MAINFLAG",       &zenkit::IItem::main_flag);
	regItem("OCITEM.FLAGS",          &zenkit::IItem::flags);
	regItem("OCITEM.WEIGHT",         &zenkit::IItem::weight);
	regItem("OCITEM.VALUE",          &zenkit::IItem::value);
	regItem("OCITEM.DAMAGETYPE",     &zenkit::IItem::damage_type);
	regItem("OCITEM.DAMAGETOTAL",    &zenkit::IItem::damage_total);
	regItem("OCITEM.DAMAGE",         &zenkit::IItem::damage);
	regItem("OCITEM.WEAR",           &zenkit::IItem::wear);
	regItem("OCITEM.PROTECTION",     &zenkit::IItem::protection);
	regItem("OCITEM.NUTRITION",      &zenkit::IItem::nutrition);
	regItem("OCITEM.COND_ATR",       &zenkit::IItem::cond_atr);
	regItem("OCITEM.COND_VALUE",     &zenkit::IItem::cond_value);
	regItem("OCITEM.CHANGE_ATR",     &zenkit::IItem::change_atr);
	regItem("OCITEM.CHANGE_VALUE",   &zenkit::IItem::change_value);
	regItem("OCITEM.MAGIC",          &zenkit::IItem::magic);
	regItem("OCITEM.ON_EQUIP",       &zenkit::IItem::on_equip);
	regItem("OCITEM.ON_UNEQUIP",     &zenkit::IItem::on_unequip);
	regItem("OCITEM.ON_STATE",       &zenkit::IItem::on_state);
	regItem("OCITEM.OWNER",          &zenkit::IItem::owner);
	regItem("OCITEM.OWNERGUILD",     &zenkit::IItem::owner_guild);
	regItem("OCITEM.DISGUISEGUILD",  &zenkit::IItem::disguise_guild);
	regItem("OCITEM.VISUAL",         &zenkit::IItem::visual);
	regItem("OCITEM.VISUAL_CHANGE",  &zenkit::IItem::visual_change);
	regItem("OCITEM.EFFECT",         &zenkit::IItem::effect);
	regItem("OCITEM.VISUAL_SKIN",    &zenkit::IItem::visual_skin);
	regItem("OCITEM.SCEMENAME",      &zenkit::IItem::scheme_name);
	regItem("OCITEM.MATERIAL",       &zenkit::IItem::material);
	regItem("OCITEM.MUNITION",       &zenkit::IItem::munition);
	regItem("OCITEM.SPELL",          &zenkit::IItem::spell);
	regItem("OCITEM.RANGE",          &zenkit::IItem::range);
	regItem("OCITEM.MAG_CIRCLE",     &zenkit::IItem::mag_circle);
	regItem("OCITEM.DESCRIPTION",    &zenkit::IItem::description);
	regItem("OCITEM.TEXT",           &zenkit::IItem::text);
	regItem("OCITEM.COUNT",          &zenkit::IItem::count);
	regItem("OCITEM.INV_ZBIAS",      &zenkit::IItem::inv_zbias);
	regItem("OCITEM.INV_ROTX",       &zenkit::IItem::inv_rot_x);
	regItem("OCITEM.INV_ROTY",       &zenkit::IItem::inv_rot_y);
	regItem("OCITEM.INV_ROTZ",       &zenkit::IItem::inv_rot_z);
	regItem("OCITEM.INV_ANIMATE",    &zenkit::IItem::inv_animate);

	zenkit::set_ocnpc_member_hooks(&ocnpcGetInt, &ocnpcSetInt, &ocnpcGetFloat,
	                               &ocnpcSetFloat, &ocnpcGetString, &ocnpcSetString);

	// The 2.0 item-flag hooks iterate the engine inventory2 container through
	// Ikarus raw pointers.  Apply the same flag update directly to our items.
	auto overrideVoidNpc = [&](std::string_view name, auto fn) {
		auto* sym = vm.find_symbol_by_name(name);
		if (sym == nullptr || sym->type() != zenkit::DaedalusDataType::FUNCTION || sym->is_external()) return;
		try {
			vm.override_function(name, std::function<void(std::shared_ptr<zenkit::INpc>)>(fn));
		} catch (...) {
		}
	};
	overrideVoidNpc("B_UNFUCKITEMFLAGS", [](std::shared_ptr<zenkit::INpc> npcRef) {
		adjustItemFlags(npcRef, false);
	});
	overrideVoidNpc("B_FUCKITEMFLAGS", [](std::shared_ptr<zenkit::INpc> npcRef) {
		adjustItemFlags(npcRef, true);
	});
}

} // namespace

// ---------------------------------------------------------------------------
// WinAPI / KmLib stubs
// ---------------------------------------------------------------------------

uint32_t kmlibProcAddress(std::string_view name) {
	if (name == "InitializeMenu") return kmlibExportAddress(KmLibExport::InitializeMenu);
	if (name == "InitializeGamestart") return kmlibExportAddress(KmLibExport::InitializeGamestart);
	if (name == "InitializeAlways") return kmlibExportAddress(KmLibExport::InitializeAlways);
	if (name == "MusicSystem_OverrideTrack")
		return kmlibExportAddress(KmLibExport::MusicSystemOverrideTrack);
	if (name == "MusicSystem_DisableTrackOverride")
		return kmlibExportAddress(KmLibExport::MusicSystemDisableTrackOverride);
	if (name == "GameServices_GetStat")
		return kmlibExportAddress(KmLibExport::GameServicesGetStat);
	if (name == "GameServices_SetStat")
		return kmlibExportAddress(KmLibExport::GameServicesSetStat);
	if (name == "GameServices_IncrementStat")
		return kmlibExportAddress(KmLibExport::GameServicesIncrementStat);
	if (name == "GameServices_UnlockAchievement")
		return kmlibExportAddress(KmLibExport::GameServicesUnlockAchievement);
	return kKmLibUnknownProcAddress;
}

KmLibExport kmlibExportForAddress(uint32_t address) {
	for (uint32_t i = 0; i < uint32_t(KmLibExport::Count); ++i) {
		if (kmlibExportAddress(KmLibExport(i)) == address) return KmLibExport(i);
	}
	return KmLibExport::Count;
}

std::string_view kmlibExportName(KmLibExport e) {
	switch (e) {
		case KmLibExport::InitializeMenu: return "InitializeMenu";
		case KmLibExport::InitializeGamestart: return "InitializeGamestart";
		case KmLibExport::InitializeAlways: return "InitializeAlways";
		case KmLibExport::MusicSystemOverrideTrack: return "MusicSystem_OverrideTrack";
		case KmLibExport::MusicSystemDisableTrackOverride: return "MusicSystem_DisableTrackOverride";
		case KmLibExport::GameServicesGetStat: return "GameServices_GetStat";
		case KmLibExport::GameServicesSetStat: return "GameServices_SetStat";
		case KmLibExport::GameServicesIncrementStat: return "GameServices_IncrementStat";
		case KmLibExport::GameServicesUnlockAchievement: return "GameServices_UnlockAchievement";
		case KmLibExport::Count: break;
	}
	return {};
}

// ---------------------------------------------------------------------------
// MEM_* option store
// ---------------------------------------------------------------------------

ArcholosGothOptions::ArcholosGothOptions(GothOptionsBackend b) : backend(std::move(b)) {
}

void ArcholosGothOptions::setBackend(GothOptionsBackend b) {
	backend = std::move(b);
}

std::string ArcholosGothOptions::key(std::string_view s) {
	std::string r(s);
	for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return r;
}

void ArcholosGothOptions::clearMemory() {
	mem.clear();
	flushPending = false;
}

std::string ArcholosGothOptions::get(std::string_view sec, std::string_view opt) const {
	const auto s = key(sec);
	const auto o = key(opt);
	if (auto si = mem.find(s); si != mem.end()) {
		if (auto oi = si->second.find(o); oi != si->second.end()) return oi->second;
	}
	if (backend.get) return backend.get(sec, opt);
	return {};
}

void ArcholosGothOptions::set(std::string_view sec, std::string_view opt, std::string_view value) {
	mem[key(sec)][key(opt)] = std::string(value);
	++writes;
	if (backend.set) backend.set(sec, opt, value);
	if (backend.flush) flushPending = true;
}

bool ArcholosGothOptions::sectionExists(std::string_view sec) const {
	if (mem.find(key(sec)) != mem.end()) return true;
	if (backend.hasSection) return backend.hasSection(sec);
	return false;
}

bool ArcholosGothOptions::optionExists(std::string_view sec, std::string_view opt) const {
	const auto s = key(sec);
	const auto o = key(opt);
	if (auto si = mem.find(s); si != mem.end()) {
		if (si->second.find(o) != si->second.end()) return true;
	}
	if (backend.hasOption) return backend.hasOption(sec, opt);
	return false;
}

void ArcholosGothOptions::flush() {
	if (!flushPending) return;
	flushPending = false;
	if (backend.flush) backend.flush();
}

// ---------------------------------------------------------------------------
// GameServices_* local emulation
// ---------------------------------------------------------------------------

std::string GameServicesState::key(std::string_view s) {
	std::string r(s);
	for (char& c : r) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	return r;
}

int GameServicesState::getStat(std::string_view name) const {
	++getCount;
	if (!local) return -1;
	auto it = stats.find(key(name));
	return it == stats.end() ? 0 : it->second;
}

void GameServicesState::setStat(std::string_view name, int value) {
	++setCount;
	if (!local) return;
	stats[key(name)] = value;
}

void GameServicesState::incrementStat(std::string_view name, int delta) {
	++incrementCount;
	if (!local) return;
	stats[key(name)] += delta;
}

void GameServicesState::unlockAchievement(std::string_view name) {
	++unlockCount;
	if (!local || name.empty()) return;
	const std::string k = key(name);
	if (std::find(unlockedList.begin(), unlockedList.end(), k) == unlockedList.end())
		unlockedList.push_back(k);
}

void GameServicesState::incrementStatAndCheckAchievement(std::string_view stat, int delta,
                                                        std::string_view achievement, int required) {
	if (achievement.empty()) return;
	const int before = getStat(stat);
	if (before == -1) return;
	incrementStat(stat, delta);
	if (before + delta >= required) unlockAchievement(achievement);
}

bool GameServicesState::hasUnlocked(std::string_view name) const {
	const std::string k = key(name);
	return std::find(unlockedList.begin(), unlockedList.end(), k) != unlockedList.end();
}

void GameServicesState::clear() {
	stats.clear();
	unlockedList.clear();
	getCount = setCount = incrementCount = unlockCount = 0;
}

// ---------------------------------------------------------------------------
// MusicSystem override tracking
// ---------------------------------------------------------------------------

namespace {

zenkit::DaedalusSymbol* baseClassOf(zenkit::DaedalusVm& vm, zenkit::DaedalusSymbol* sym) {
	auto* p = sym;
	for (int depth = 0; depth < 16 && p != nullptr; ++depth) {
		if (p->type() == zenkit::DaedalusDataType::CLASS) return p;
		const uint32_t parent = p->parent();
		if (parent >= vm.symbols().size()) return nullptr;
		p = vm.find_symbol_by_index(parent);
	}
	return nullptr;
}

zenkit::DaedalusSymbol* findFilenameMember(zenkit::DaedalusVm& vm, zenkit::DaedalusSymbol* cls) {
	if (cls == nullptr) return nullptr;
	if (auto* s = vm.find_symbol_by_name("MUSICTRACK.FILENAME")) {
		if (s->type() == zenkit::DaedalusDataType::STRING && s->is_member()) return s;
	}
	for (auto& s : vm.symbols()) {
		if (s.type() != zenkit::DaedalusDataType::STRING || !s.is_member()) continue;
		if (s.parent() != cls->index()) continue;
		if (s.name().size() >= 9 && equalsAsciiCI(std::string_view(s.name()).substr(s.name().size() - 9), "FILENAME"))
			return const_cast<zenkit::DaedalusSymbol*>(&s);
	}
	return nullptr;
}

} // namespace

MusicOverrideState::TrackInfo MusicOverrideState::resolveTrack(zenkit::DaedalusVm& vm, int trackId) {
	TrackInfo info;
	if (trackId <= 0) return info;
	auto* sym = vm.find_symbol_by_index(uint32_t(trackId));
	if (sym == nullptr || sym->type() != zenkit::DaedalusDataType::INSTANCE) return info;

	info.name = sym->name();
	auto* cls = baseClassOf(vm, sym);
	if (cls == nullptr || !equalsAsciiCI(cls->name(), "MUSICTRACK")) {
		info.found = true; // symbol exists, but it is not a music track
		return info;
	}
	info.found = true;
	info.musicTrack = true;

	try {
		// MUSICTRACK is not registered by the engine's class setup.  Registering
		// it as opaque computes member offsets and allows init_opaque_instance()
		// to evaluate the prototype's FILENAME.
		vm.register_as_opaque(cls);
		std::shared_ptr<zenkit::DaedalusInstance> inst;
#ifdef __3DS__
		inst = sym->getInstanceFast();
#else
		inst = sym->get_instance();
#endif
		if (!inst) inst = vm.init_opaque_instance(sym);
		if (auto* member = findFilenameMember(vm, cls); member != nullptr && inst != nullptr)
			info.fileName = member->get_string(0, inst.get());
	} catch (const std::exception&) {
		// a symbol that fails to instantiate still counts as found/resolved
	} catch (...) {
	}
	return info;
}

bool MusicOverrideState::overrideTrack(zenkit::DaedalusVm& vm, int trackId) {
	++overrides;
	const TrackInfo info = resolveTrack(vm, trackId);
	if (!info.found || !info.musicTrack) {
		// Keep the previous override state; invalid ids are ignored safely.
		return false;
	}
	this->trackId = trackId;
	trackName = info.name;
	fileName  = info.fileName;
	return true;
}

void MusicOverrideState::disable(zenkit::DaedalusVm& vm) {
	(void)vm;
	++disables;
	trackId = 0;
	trackName.clear();
	fileName.clear();
}

// ---------------------------------------------------------------------------
// Safe default external
// ---------------------------------------------------------------------------

void installSafeDefaultExternal(zenkit::DaedalusVm& vm, std::function<void(std::string_view)> onMissing) {
	auto seen = std::make_shared<std::unordered_set<std::string>>();
	vm.register_default_external(
	    [seen, onMissing = std::move(onMissing)](std::string_view name) {
		    if (!seen->insert(std::string(name)).second) return;
		    if (onMissing) {
			    onMissing(name);
		    } else {
			    Tempest::Log::d("Archolos: unbound external ", name, " -> default value");
		    }
	    });
}

ArcholosCompat::ArcholosCompat(zenkit::DaedalusVm& vm) : vm(vm) {
	archolos2 = vm.find_symbol_by_name("ARCHOLOSPATCHESAPPLIED") != nullptr &&
	            vm.find_symbol_by_name("SPL_TRFVOLKERDOG") != nullptr &&
	            vm.find_symbol_by_name("SPELL_LOGIC_TRFDOGGO") != nullptr;
}

ArcholosCompat::~ArcholosCompat() = default;

bool ArcholosCompat::hasSymbol(std::string_view name) const {
	return vm.find_symbol_by_name(name) != nullptr;
}

zenkit::DaedalusSymbol* ArcholosCompat::resolveFn(Fn id, const char* name, std::uint8_t expectedReturn) {
	FnSlot& slot = fns[static_cast<std::size_t>(id)];
	if (slot.disabled) return nullptr;
	if (slot.resolved) return slot.sym;
	slot.resolved = true;

	zenkit::DaedalusSymbol* sym = vm.find_symbol_by_name(name);
	if (sym == nullptr) return nullptr;

	const bool valid = sym->type() == zenkit::DaedalusDataType::FUNCTION &&
	                   static_cast<std::uint8_t>(sym->rtype()) == expectedReturn;
	if (!valid) {
		std::fprintf(stderr, "[og] Archolos callback %s has incompatible signature; disabled\n", name);
		slot.disabled = true;
		return nullptr;
	}

	slot.sym = sym;
	priorityCallbacks = true;
	return sym;
}

zenkit::DaedalusSymbol* ArcholosCompat::resolveVar(Var id, const char* name, std::uint8_t expectedType) {
	VarSlot& slot = vars[static_cast<std::size_t>(id)];
	if (slot.disabled) return nullptr;
	if (slot.resolved) return slot.sym;
	slot.resolved = true;

	zenkit::DaedalusSymbol* sym = vm.find_symbol_by_name(name);
	if (sym == nullptr) return nullptr;

	const bool valid = static_cast<std::uint8_t>(sym->type()) == expectedType && sym->count() > 0;
	if (!valid) {
		std::fprintf(stderr, "[og] Archolos symbol %s has incompatible type; ignored\n", name);
		slot.disabled = true;
		return nullptr;
	}

	slot.sym = sym;
	return sym;
}

bool ArcholosCompat::applyPatchesMarker() {
	VarSlot& slot = vars[static_cast<std::size_t>(Var::PatchesMarker)];
	if (slot.disabled) return false;
	if (!slot.resolved) {
		slot.resolved = true;
		zenkit::DaedalusSymbol* sym = vm.find_symbol_by_name("ARCHOLOSPATCHESAPPLIED");
		if (sym == nullptr) return false;
		if (sym->type() != zenkit::DaedalusDataType::INT || sym->count() == 0) {
			std::fprintf(stderr, "[og] ARCHOLOSPATCHESAPPLIED has incompatible type; ignored\n");
			slot.disabled = true;
			return false;
		}
		slot.sym = sym;
	}

	zenkit::DaedalusSymbol* sym = slot.sym;
	if (sym == nullptr) return false;
	try {
		// The symbol is declared const in the DAT; DaedalusSymbol::set_int
		// writes the value directly (same field as the original patch).
		sym->set_int(1);
		return sym->get_int() == 1;
	} catch (const std::exception& ex) {
		std::fprintf(stderr, "[og] ARCHOLOSPATCHESAPPLIED write failed: %s\n", ex.what());
		slot.disabled = true;
		return false;
	} catch (...) {
		std::fprintf(stderr, "[og] ARCHOLOSPATCHESAPPLIED write failed\n");
		slot.disabled = true;
		return false;
	}
}

void ArcholosCompat::setInCamera(bool inCamera) {
	if (reentrant) return;
	zenkit::DaedalusSymbol* sym = resolveVar(Var::InCamera, "ISINCAMERA",
	                                         static_cast<std::uint8_t>(zenkit::DaedalusDataType::INT));
	if (sym == nullptr) return;
	try {
		sym->set_int(inCamera ? 1 : 0);
	} catch (const std::exception& ex) {
		std::fprintf(stderr, "[og] ISINCAMERA write failed: %s\n", ex.what());
		vars[static_cast<std::size_t>(Var::InCamera)].disabled = true;
	} catch (...) {
		std::fprintf(stderr, "[og] ISINCAMERA write failed\n");
		vars[static_cast<std::size_t>(Var::InCamera)].disabled = true;
	}
}

int ArcholosCompat::callInt(Fn id, const char* name, int fallback) {
	zenkit::DaedalusSymbol* sym = resolveFn(id, name, static_cast<std::uint8_t>(zenkit::DaedalusDataType::INT));
	if (sym == nullptr) return fallback;
	if (reentrant) return fallback;
	struct Guard {
		bool& f;
		explicit Guard(bool& f) : f(f) { f = true; }
		~Guard() { f = false; }
	} guard(reentrant);
	try {
		return vm.call_function<int>(sym) != 0 ? 1 : 0;
	} catch (const std::exception& ex) {
		std::fprintf(stderr, "[og] Archolos callback %s failed: %s\n", name, ex.what());
		fns[static_cast<std::size_t>(id)].disabled = true;
		return fallback;
	} catch (...) {
		std::fprintf(stderr, "[og] Archolos callback %s failed\n", name);
		fns[static_cast<std::size_t>(id)].disabled = true;
		return fallback;
	}
}

bool ArcholosCompat::callVoid(Fn id, const char* name) {
	zenkit::DaedalusSymbol* sym = resolveFn(id, name, static_cast<std::uint8_t>(zenkit::DaedalusDataType::VOID));
	if (sym == nullptr) return false;
	if (reentrant) return false;
	struct Guard {
		bool& f;
		explicit Guard(bool& f) : f(f) { f = true; }
		~Guard() { f = false; }
	} guard(reentrant);
	try {
		vm.call_function<void>(sym);
		return true;
	} catch (const std::exception& ex) {
		std::fprintf(stderr, "[og] Archolos callback %s failed: %s\n", name, ex.what());
		fns[static_cast<std::size_t>(id)].disabled = true;
		return false;
	} catch (...) {
		std::fprintf(stderr, "[og] Archolos callback %s failed\n", name);
		fns[static_cast<std::size_t>(id)].disabled = true;
		return false;
	}
}

bool ArcholosCompat::callString(Fn id, const char* name, std::string& out) {
	zenkit::DaedalusSymbol* sym = resolveFn(id, name, static_cast<std::uint8_t>(zenkit::DaedalusDataType::STRING));
	if (sym == nullptr) return false;
	if (reentrant) return false;
	struct Guard {
		bool& f;
		explicit Guard(bool& f) : f(f) { f = true; }
		~Guard() { f = false; }
	} guard(reentrant);
	try {
		out = vm.call_function<std::string>(sym);
		return true;
	} catch (const std::exception& ex) {
		std::fprintf(stderr, "[og] Archolos callback %s failed: %s\n", name, ex.what());
		fns[static_cast<std::size_t>(id)].disabled = true;
		return false;
	} catch (...) {
		std::fprintf(stderr, "[og] Archolos callback %s failed\n", name);
		fns[static_cast<std::size_t>(id)].disabled = true;
		return false;
	}
}

void ArcholosCompat::kmPerFrame() {
	callVoid(Fn::KmPerFrame, "KM_PERFRAME");
}

std::string ArcholosCompat::getWorldName(std::string_view fallback) {
	std::string out;
	if (!callString(Fn::GetWorldName, "GETWORLDNAME", out) || out.empty())
		return std::string(fallback);
	return out;
}

void ArcholosCompat::gameKeyEvent(int key) {
	if (key == 0) return;
	zenkit::DaedalusSymbol* sym = resolveFn(Fn::GameKeyEvent, "GAME_KEYEVENT",
	                                        static_cast<std::uint8_t>(zenkit::DaedalusDataType::VOID));
	if (sym == nullptr) return;
	if (reentrant) return;
	struct Guard {
		bool& f;
		explicit Guard(bool& f) : f(f) { f = true; }
		~Guard() { f = false; }
	} guard(reentrant);
	try {
		vm.call_function<void>(sym, static_cast<int32_t>(key));
	} catch (const std::exception& ex) {
		std::fprintf(stderr, "[og] Archolos callback GAME_KEYEVENT failed: %s\n", ex.what());
		fns[static_cast<std::size_t>(Fn::GameKeyEvent)].disabled = true;
	} catch (...) {
		std::fprintf(stderr, "[og] Archolos callback GAME_KEYEVENT failed\n");
		fns[static_cast<std::size_t>(Fn::GameKeyEvent)].disabled = true;
	}
}

bool ArcholosCompat::canOpenInventory(bool fallback) {
	return callInt(Fn::CanOpenInventory, "C_CANOPENINVENTORY", fallback ? 1 : 0) != 0;
}

bool ArcholosCompat::canShowManaBar(bool fallbackWeaponMage) {
	return callInt(Fn::CanShowManaBar, "C_CANSHOWMANABAR", fallbackWeaponMage ? 1 : 0) != 0;
}

bool ArcholosCompat::canProgressTime(bool fallback) {
	return callInt(Fn::CanProgressTime, "C_CANPROGRESSTIME", fallback ? 1 : 0) != 0;
}

bool ArcholosCompat::canFocusNpc(const std::shared_ptr<zenkit::INpc>& self, bool fallback) {
	if (!self) return fallback;
	try {
		InstanceScope<zenkit::INpc> selfScope(vm.global_self(), self);
		return callInt(Fn::CanFocusNpc, "C_CANFOCUSNPC", fallback ? 1 : 0) != 0;
	} catch (const std::exception& ex) {
		std::fprintf(stderr, "[og] C_CANFOCUSNPC scope failed: %s\n", ex.what());
		fns[static_cast<std::size_t>(Fn::CanFocusNpc)].disabled = true;
		return fallback;
	} catch (...) {
		fns[static_cast<std::size_t>(Fn::CanFocusNpc)].disabled = true;
		return fallback;
	}
}

bool ArcholosCompat::showFocusBar(const std::shared_ptr<zenkit::INpc>& self, bool fallback) {
	if (!self) return fallback;
	try {
		InstanceScope<zenkit::INpc> selfScope(vm.global_self(), self);
		return callInt(Fn::ShowFocusBar, "C_SHOWFOCUSBAR", fallback ? 1 : 0) != 0;
	} catch (const std::exception& ex) {
		std::fprintf(stderr, "[og] C_SHOWFOCUSBAR scope failed: %s\n", ex.what());
		fns[static_cast<std::size_t>(Fn::ShowFocusBar)].disabled = true;
		return fallback;
	} catch (...) {
		fns[static_cast<std::size_t>(Fn::ShowFocusBar)].disabled = true;
		return fallback;
	}
}

bool ArcholosCompat::forceUntransform(bool fallback) {
	return callInt(Fn::ForceUntransform, "C_FORCEUNTRANSFORM", fallback ? 1 : 0) != 0;
}

bool ArcholosCompat::canUntransform(bool fallback) {
	return callInt(Fn::CanUntransform, "C_CANUNTRANSFORM", fallback ? 1 : 0) != 0;
}

bool ArcholosCompat::canParadeBlock(const std::shared_ptr<zenkit::INpc>& self,
                                    const std::shared_ptr<zenkit::INpc>& other,
                                    bool fallback) {
	if (!self) return fallback;
	try {
		InstanceScope<zenkit::INpc> selfScope(vm.global_self(), self);
		InstanceScope<zenkit::INpc> otherScope(vm.global_other(), other);
		return callInt(Fn::CanParadeBlock, "C_CANPARADEBLOCK", fallback ? 1 : 0) != 0;
	} catch (const std::exception& ex) {
		std::fprintf(stderr, "[og] C_CANPARADEBLOCK scope failed: %s\n", ex.what());
		fns[static_cast<std::size_t>(Fn::CanParadeBlock)].disabled = true;
		return fallback;
	} catch (...) {
		fns[static_cast<std::size_t>(Fn::CanParadeBlock)].disabled = true;
		return fallback;
	}
}

bool ArcholosCompat::canParadeJump(const std::shared_ptr<zenkit::INpc>& self,
                                   const std::shared_ptr<zenkit::INpc>& other,
                                   bool fallback) {
	if (!self) return fallback;
	try {
		InstanceScope<zenkit::INpc> selfScope(vm.global_self(), self);
		InstanceScope<zenkit::INpc> otherScope(vm.global_other(), other);
		return callInt(Fn::CanParadeJump, "C_CANPARADEJUMP", fallback ? 1 : 0) != 0;
	} catch (const std::exception& ex) {
		std::fprintf(stderr, "[og] C_CANPARADEJUMP scope failed: %s\n", ex.what());
		fns[static_cast<std::size_t>(Fn::CanParadeJump)].disabled = true;
		return fallback;
	} catch (...) {
		fns[static_cast<std::size_t>(Fn::CanParadeJump)].disabled = true;
		return fallback;
	}
}

void archolosBindSession(GameScript& script, DirectMemory* dma) {
	auto& map = sessionMap();
	map.erase(&script);
	ocnpcBitFlags().clear();

	SessionEntry entry;
	entry.compat = std::make_unique<ArcholosCompat>(script.getVm());
	entry.compat->setDirectMemory(dma);
	entry.dma = dma;
	const bool markerApplied = entry.compat->applyPatchesMarker();
	if (markerApplied || entry.compat->hasSymbol("C_CANOPENINVENTORY"))
		std::fprintf(stderr, "[og] Archolos 2.0 engine callbacks detected\n");
	map.emplace(&script, std::move(entry));
	installOcnpcCompat(script);
}

void archolosUnbindSession(GameScript& script) {
	sessionMap().erase(&script);
	ocnpcBitFlags().clear();
}

// ---------------------------------------------------------------------------
// HookEngineI registry / dispatcher
// ---------------------------------------------------------------------------

namespace {

std::string hookKey(std::string_view name) {
	std::string r(name);
	for (char& c : r) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	return r;
}

bool isHandledEngineHook(std::string_view name) {
	const std::string k = hookKey(name);
	// Hooks already serviced by existing port paths or by the call sites
	// added together with this registry.
	static const char* const handled[] = {
		"_FF_HOOK",                       // DirectMemory::tick
		"_AI_FUNCTION_EVENT",             // DirectMemory::eventPlayAni (CALL ...)
		"_LEGO_CHANGELEVELHOOKBEGIN",     // GameSession::implChangeWorld
		"_LEGO_CHANGELEVELHOOKEND",       // GameSession::implChangeWorld
		"OCNPC__DODIE_HOOK",              // Npc::onNoHealth(death=true)
		"OCNPC__DROPUNCONSCIOUS_HOOK",    // Npc::onNoHealth(death=false)
		"ONDAMAGE_HOOK",                  // Npc::takeDamage (OSDamageDescriptor)
		"ONDAMAGESCRIPT_HOOK",            // Npc::takeDamage after changeHitpoints
		"ARROWCOLLISION_HOOK",            // Npc::takeDamage arrow friendly-fire guard
		"CREATEFALLDAMAGE_HOOK",          // Npc::takeFallDamage
		"OCITEM__INITBYSCRIPT_HOOK",      // GameScript::initializeInstanceItem
		"OCITEM__GETDESCRIPTION_HOOK",    // Item::description
		"OCITEM__GETSTATEEFFECTFUNC_HOOK", // Inventory::use
		"OCNPC__PUTININV_HOOK",           // Npc::addItem / takeItem
		"OCNPCINVENTORY__INSERT_HOOK",    // Npc::addItem (B_ONITEMTAKEN)
		"EV_FINISHINGMOVE_HOOK",          // Npc::finishingMove
		"OCNPC__CHANGEATTRIBUTE_HOOK",    // Npc::changeAttribute
		"OCNPC__GETNEXTENEMY_REPLACEHOOK", // Npc::updateNearestEnemy
		"_FIXEQUIPBESTWEAPONS",           // Inventory::autoEquipWeapons
		"BREAKLOCKPICKCHANCE_HOOK",       // PortUi::lockPick
		"ITEMIMPORTANTFLAG_CHECKSELLINGITEMS", // PortUi::tradeMove
		"HANDLE_CANOPEN",                 // Interactive::checkUseConditions
		"HANDLE_SETPROPERPICKLOCKSTRLEN", // Interactive::checkUseConditions / PortUi lock
		"APPLYSOMESETTINGS_HOOK",         // GameScript::initSettings
		"APPLYSOMESETTINGSEND_HOOK",      // GameScript::initSettings
		"TRADECOUNTALLGOLD_ONTRADEBEGIN_HOOK", // PortUi::dlgStartTrade
		"OCNPC__EVDROPVOB_HOOK",          // PortUi::dropItemAction
		"OCNPC__EV_TAKEVOB_HOOK",         // Npc::takeItem
		"OCNPC__OPENDEADNPC_HOOK",        // PortUi::startCorpse
		"DOSHOOTARROW_HOOK",              // Npc::shootBow (crossbow NoReload overlays)
		"_HOOK_OCNPC_EV_ATTACKFORWARD_HITCOMBO_NPC", // Npc::doAttack / Pose::continueCombo
		"ONZONEMUSICCHANGEDHOOK",         // WorldSound::tickSoundZone
		"OCAIHUMAN__PC_DIVING_HOOK",      // PortUi underwater item pickup action
		// Archolos 2.0 log/diary UI: PortUi diary page transitions
		"OCMENU_LOG__SETLOGTOPICS_HOOK",
		"OCMENU_LOG__SCREENINIT",
		"OCMENU_LOG__SHOW_HOOK",
		"OCMENU_LOG__CLOSE_HOOK",
		"SPELL_PICKLOCK_FOCUS",           // og_world.cpp isValidSpellTargetForPlayer
		"SPELL_PICKLOCK_PRIO",            // og_world.cpp World::findFocus
		"ZCCSCAMERA__ONTRIGGER_HOOK",     // cscamera.cpp CsCamera::onTrigger
		"ZCCSCAMERA__ONUNTRIGGER_HOOK",   // cscamera.cpp CsCamera::onUntrigger
		// Original-engine UI/menu/render hooks replaced by PortUi/Legacy UI
		"STATUSSCREENSHOW_HOOK",
		"STATUSSCREENCLOSE_HOOK",
		"PLAYERSTATUSCONDITION_HOOK",
		"PLAYERSTATUSCONDITIONEND_HOOK",
		"OCINFORMATIONMANAGER__UPDATE_HOOK",
		"FIGARO_INFOMANAGER_UPDATE_HOOK",
		"TICKTACTOE_INFOMANAGER_UPDATE_HOOK",
		"HOUSECRAFT_INFOMANAGER_UPDATE_HOOK",
		"VOLFZACKEWARRIOR_INFOMANAGER_UPDATE_HOOK",
		"CATINV_CLAMPCATEGORY",
		"CATINV_CLOSE",
		"CATINV_CONTAINERINSERT",
		"CATINV_CONTAINERREMOVE",
		"CATINV_DEADRESETCATEGORY",
		"CATINV_DELAYMOBCAMERA",
		"CATINV_DRAWCATEGORY",
		"CATINV_HANDLEEVENTEBX",
		"CATINV_HANDLEEVENTEDI",
		"CATINV_HANDLEEVENTNPCINVENTORY",
		"CATINV_LEFT",
		"CATINV_MANIPULATECREATELIST",
		"CATINV_NPCINVINSERT",
		"CATINV_NPCINVREMOVE",
		"CATINV_NPCINVREMOVEBYPTR",
		"CATINV_NPCINVREMOVEITEM",
		"CATINV_OPEN",
		"CATINV_PREVENTCLOSEDEADINV",
		"CATINV_RIGHT",
		"CRAFTINGVIEW_RESET",
		"CRAFTINGVIEW_UPDATE",
		"ZCMENUITEMLIST__DRAWFRONT_HOOK",
		"ZCMENUITEMTEXT__HANDLEEVENT_HOOK",
		"ZCMENUITEM__UPDATEFX_REPLACEFUNC",
		"ZCVIEWDIALOGCHOICE__HANDLEEVENT_HOOK",
		"ZCVIEW__DIALOGMESSAGECXY_HOOK",
		"MENUITEM_SHOW_HOOK",
		"MENUITEM_HIDE_HOOK",
		"OCITEMCONTAINER__DRAW_HOOK",
		"OCITEMCONTAINER__DRAWITEMINFO_HOOK",
		"OCITEM__RENDERITEM_HOOK",
		"INVTRANSPARENCYHACK_HOOK",
		"STATUSBAROVERLAY_KEEPONTOP",
		"STATUSBAROVERLAY_SETSHOW",
		"STATUSBAROVERLAY_UPDATE",
		"_BAR_UPDATERESOLUTION",
		"_BOSSUI_UPDATERESOLUTION",
		"_SPRITE_DORENDER",
		"_RENDER_HOOK",
		"UPDATELOADINGTEXTURE",
		"HANDLERESULTSTRING_GODMODE_REPLACEHOOK",
		"HANDLERESULTSTRING_MARVINMODE_REPLACEHOOK",
		"CGAMEMANAGER__MENUENABLED_HOOK",
		"CGAMEMANAGER__MENUENABLED_REPLACECHECKINGGLOBALCUTSCENE",
		"OCAIHUMAN__MOVING_REPLACECHECKINGGLOBALCUTSCENE",
		"OCGAME__UPDATEPLAYERSTATUS_REPLACECHECKINGGLOBALCUTSCENE",
		"OCNPCSTATES_CHANGEROUTINE_HOOK",
		"_CC_HOOK",
		// Port-native save / telemetry / inventory-unpack / torch / quiver
		"_BW_SAVEGAME",
		"_BR_SETSELECTEDSLOT",
		"PATCHSAVEGAMEVERSION_HOOK",
		"PATCHSAVEGAMEVERSIONNAME_HOOK",
		"TELEMETRY_ONTRADELEFTHOOK",
		"TELEMETRY_ONTRADERIGHTHOOK",
		"OCNPCINVENTORY__UNPACKITEMSINCATEGORY_START_HOOK",
		"OCNPCINVENTORY__UNPACKITEMSINCATEGORY_END_HOOK",
		"TORCHLOADFIX_CHECKTORCH",
		"_EVT_QUIVER_EQUIP",
		"_EVT_QUIVER_UNEQUIP",
	};
	for (const char* h : handled) {
		if (k == h) return true;
	}
	return false;
}

// Temporarily makes a symbol's instance point at `inst`, so that the
// MEM_PTRTOINST/_^ conversion of the synthetic register pointer yields the
// intended object even for prototypes shared by multiple item instances.
struct ScopedSymbolInstance final {
	ScopedSymbolInstance(zenkit::DaedalusVm& vm, const std::shared_ptr<zenkit::DaedalusInstance>& inst) {
		if (!inst) return;
		const uint32_t idx = inst->symbol_index();
		if (idx == uint32_t(-1)) return;
		auto* s = vm.find_symbol_by_index(idx);
		if (s == nullptr || s->type() != zenkit::DaedalusDataType::INSTANCE) return;
		sym = s;
#ifdef __3DS__
		prev = s->getInstanceFast();
#else
		prev = s->get_instance();
#endif
		if (prev.get() != inst.get()) {
#ifdef __3DS__
			s->setInstanceFast(inst);
#else
			s->set_instance(inst);
#endif
		}
	}
	~ScopedSymbolInstance() {
		if (sym == nullptr) return;
#ifdef __3DS__
		sym->setInstanceFast(prev);
#else
		sym->set_instance(prev);
#endif
	}
	ScopedSymbolInstance(const ScopedSymbolInstance&) = delete;
	ScopedSymbolInstance& operator=(const ScopedSymbolInstance&) = delete;

	zenkit::DaedalusSymbol* sym = nullptr;
	std::shared_ptr<zenkit::DaedalusInstance> prev;
};

} // namespace

bool archolosEngineHookHandled(std::string_view name) {
	return isHandledEngineHook(name);
}

bool ArcholosCompat::registerEngineHook(uint32_t address, int oldInstr,
                                        zenkit::DaedalusSymbol* fn) {
	if (fn == nullptr) return false;
	const std::string key = hookKey(fn->name());
	auto& list = engineHooks[key];
	for (auto& e : list) {
		if (e.fn == fn && e.address == address) {
			e.oldInstr = oldInstr;
			return isHandledEngineHook(fn->name());
		}
	}
	EngineHookEntry e;
	e.address = address;
	e.oldInstr = oldInstr;
	e.fn = fn;
	list.push_back(e);
	++hookRegistered;
	return isHandledEngineHook(fn->name());
}

bool ArcholosCompat::hasEngineHook(std::string_view name) const {
	auto it = engineHooks.find(hookKey(name));
	return it != engineHooks.end() && !it->second.empty();
}

size_t ArcholosCompat::engineHookHandledCount() const {
	size_t n = 0;
	for (const auto& kv : engineHooks) {
		if (isHandledEngineHook(kv.first)) n += kv.second.size();
	}
	return n;
}

bool ArcholosCompat::invokeEngineHook(std::string_view name, EngineHookCall& call) {
	if (hookReentrant) return false;
	auto it = engineHooks.find(hookKey(name));
	if (it == engineHooks.end()) return false;

	hookReentrant = true;
	struct Guard {
		bool& f;
		explicit Guard(bool& f) : f(f) { f = true; }
		~Guard() { f = false; }
	} guard(hookReentrant);

	bool invoked = false;
	for (auto& entry : it->second) {
		if (entry.fn == nullptr || entry.failed) continue;
		if (entry.fn->type() != zenkit::DaedalusDataType::FUNCTION) continue;

		std::unique_ptr<ScopedSymbolInstance> selfInst;
		std::unique_ptr<ScopedSymbolInstance> otherInst;
		std::unique_ptr<ScopedSymbolInstance> victimInst;
		std::unique_ptr<ScopedSymbolInstance> itemInst;
		if (call.self)
			selfInst = std::make_unique<ScopedSymbolInstance>(vm, std::static_pointer_cast<zenkit::DaedalusInstance>(call.self));
		if (call.other)
			otherInst = std::make_unique<ScopedSymbolInstance>(vm, std::static_pointer_cast<zenkit::DaedalusInstance>(call.other));
		if (call.victim)
			victimInst = std::make_unique<ScopedSymbolInstance>(vm, std::static_pointer_cast<zenkit::DaedalusInstance>(call.victim));
		if (call.item)
			itemInst = std::make_unique<ScopedSymbolInstance>(vm, std::static_pointer_cast<zenkit::DaedalusInstance>(call.item));

		std::unique_ptr<InstanceScope<zenkit::INpc>> selfScope;
		std::unique_ptr<InstanceScope<zenkit::INpc>> otherScope;
		std::unique_ptr<InstanceScope<zenkit::INpc>> victimScope;
		std::unique_ptr<InstanceScope<zenkit::IItem>> itemScope;
		if (call.self)
			selfScope = std::make_unique<InstanceScope<zenkit::INpc>>(vm.global_self(), call.self);
		if (call.other)
			otherScope = std::make_unique<InstanceScope<zenkit::INpc>>(vm.global_other(), call.other);
		if (call.victim)
			victimScope = std::make_unique<InstanceScope<zenkit::INpc>>(vm.global_victim(), call.victim);
		if (call.item)
			itemScope = std::make_unique<InstanceScope<zenkit::IItem>>(vm.global_item(), call.item);

#ifdef __3DS__
		int32_t hookStack = 0;
		if (!call.stackArgs.empty() && directMemory != nullptr) {
			hookStack = directMemory->hookStackAlloc(call.stackArgs);
			if (hookStack != 0)
				call.esp = hookStack;
		}
#endif

		struct RegSlot {
			zenkit::DaedalusSymbol* sym = nullptr;
			int32_t prev = 0;
		};
		RegSlot regs[8];
		std::optional<int32_t>* slots[8] = {
			&call.eax, &call.ecx, &call.edx, &call.ebx,
			&call.esi, &call.edi, &call.ebp, &call.esp
		};
		static const char* const regNames[8] = {
			"EAX", "ECX", "EDX", "EBX", "ESI", "EDI", "EBP", "ESP"
		};
		for (int i = 0; i < 8; ++i) {
			if (!slots[i]->has_value()) continue;
			auto* s = vm.find_symbol_by_name(regNames[i]);
			if (s == nullptr || s->type() != zenkit::DaedalusDataType::INT || s->count() == 0) continue;
			try {
				regs[i].sym = s;
				regs[i].prev = s->get_int();
				s->set_int(slots[i]->value());
			} catch (...) {
				regs[i].sym = nullptr;
			}
		}

		try {
			vm.call_function<zenkit::IgnoreReturnValue>(entry.fn);
			++hookInvoked;
			invoked = true;
			if (!entry.logged) {
				entry.logged = true;
				Tempest::Log::i("archolos hook invoked: ", entry.fn->name());
			}
			for (int i = 0; i < 8; ++i) {
				if (regs[i].sym != nullptr) {
					try { *slots[i] = regs[i].sym->get_int(); } catch (...) {}
				}
			}
		} catch (const std::exception& ex) {
			++hookFailed;
			entry.failed = true;
			Tempest::Log::e("EngineHook ", entry.fn->name(), " failed: ", ex.what());
		} catch (...) {
			++hookFailed;
			entry.failed = true;
			Tempest::Log::e("EngineHook ", entry.fn->name(), " failed");
		}

		for (int i = 7; i >= 0; --i) {
			if (regs[i].sym != nullptr) {
				try { regs[i].sym->set_int(regs[i].prev); } catch (...) {}
			}
		}
#ifdef __3DS__
		if (hookStack != 0) {
			directMemory->hookStackRead(hookStack, call.stackArgs);
			directMemory->hookStackFree(hookStack);
		}
#endif
	}
	return invoked;
}

void ArcholosCompat::logEngineHookSummary() const {
	size_t handled = 0, unimplemented = 0, failed = 0;
	for (const auto& kv : engineHooks) {
		const bool ok = isHandledEngineHook(kv.first);
		for (const auto& e : kv.second) {
			if (ok) ++handled; else ++unimplemented;
			if (e.failed) ++failed;
		}
	}
	char line[192];
	std::snprintf(line, sizeof(line),
	              "archolos hooks: registered=%zu handled=%zu unimplemented=%zu invoked=%zu failed=%zu",
	              hookRegistered, handled, unimplemented, hookInvoked, failed);
	Tempest::Log::i(line);
}

bool archolosRegisterEngineHook(GameScript* script, uint32_t address, int oldInstr,
                                zenkit::DaedalusSymbol* fn) {
	if (fn == nullptr) return false;
	auto* c = archolosFor(script);
	if (c == nullptr) return isHandledEngineHook(fn->name());
	return c->registerEngineHook(address, oldInstr, fn);
}

bool archolosInvokeEngineHook(GameScript* script, std::string_view name, EngineHookCall& call) {
	auto* c = archolosFor(script);
	return c != nullptr && c->invokeEngineHook(name, call);
}

bool archolosHasEngineHook(GameScript* script, std::string_view name) {
	auto* c = archolosFor(script);
	return c != nullptr && c->hasEngineHook(name);
}

int32_t archolosInstancePtr(GameScript* script,
                            const std::shared_ptr<zenkit::DaedalusInstance>& inst) {
#ifdef __3DS__
	auto* e = sessionEntryFor(script);
	if (e == nullptr || e->dma == nullptr) return 0;
	return e->dma->instancePtr(inst);
#else
	(void)script;
	(void)inst;
	return 0;
#endif
}

int32_t archolosHookMemAlloc(uint32_t bytes) {
#ifdef __3DS__
	if (bytes == 0) return 0;
	for (auto& kv : sessionMap()) {
		if (kv.second.dma != nullptr) return kv.second.dma->hookMemAlloc(bytes);
	}
	return 0;
#else
	(void)bytes;
	return 0;
#endif
}

void archolosHookMemWriteInt(int32_t ptr, uint32_t off, int32_t value) {
#ifdef __3DS__
	if (ptr == 0) return;
	for (auto& kv : sessionMap()) {
		if (kv.second.dma != nullptr) { kv.second.dma->hookMemWriteInt(ptr, off, value); return; }
	}
#else
	(void)ptr; (void)off; (void)value;
#endif
}

int32_t archolosHookMemReadInt(int32_t ptr, uint32_t off) {
#ifdef __3DS__
	if (ptr == 0) return 0;
	for (auto& kv : sessionMap()) {
		if (kv.second.dma != nullptr) return kv.second.dma->hookMemReadInt(ptr, off);
	}
	return 0;
#else
	(void)ptr; (void)off;
	return 0;
#endif
}

void archolosHookMemWriteFloat(int32_t ptr, uint32_t off, float value) {
#ifdef __3DS__
	if (ptr == 0) return;
	for (auto& kv : sessionMap()) {
		if (kv.second.dma != nullptr) { kv.second.dma->hookMemWriteFloat(ptr, off, value); return; }
	}
#else
	(void)ptr; (void)off; (void)value;
#endif
}

float archolosHookMemReadFloat(int32_t ptr, uint32_t off) {
#ifdef __3DS__
	if (ptr == 0) return 0.f;
	for (auto& kv : sessionMap()) {
		if (kv.second.dma != nullptr) return kv.second.dma->hookMemReadFloat(ptr, off);
	}
	return 0.f;
#else
	(void)ptr; (void)off;
	return 0.f;
#endif
}

void archolosHookMemWriteString(int32_t ptr, std::string_view value) {
#ifdef __3DS__
	if (ptr == 0) return;
	for (auto& kv : sessionMap()) {
		if (kv.second.dma != nullptr) { kv.second.dma->hookMemWriteString(ptr, value); return; }
	}
#else
	(void)ptr; (void)value;
#endif
}

void archolosHookMemFree(int32_t ptr) {
#ifdef __3DS__
	if (ptr == 0) return;
	for (auto& kv : sessionMap()) {
		if (kv.second.dma != nullptr) { kv.second.dma->hookMemFree(ptr); return; }
	}
#else
	(void)ptr;
#endif
}

void archolosLogHookSummary(GameScript* script) {
	if (auto* c = archolosFor(script)) c->logEngineHookSummary();
}

void setOcnpcItemFlagHook(OcnpcItemFlagHook hook) {
	gOcnpcItemFlagHook = hook;
}

void archolosKmPerFrame(GameScript* script) {
	if (auto* c = archolosFor(script)) c->kmPerFrame();
}

std::string archolosGetWorldName(GameScript* script, std::string_view fallback) {
	if (auto* c = archolosFor(script)) return c->getWorldName(fallback);
	return std::string(fallback);
}

void archolosGameKeyEvent(GameScript* script, int key) {
	if (key == 0) return;
	if (auto* c = archolosFor(script)) c->gameKeyEvent(key);
}

bool archolosCanOpenInventory(GameScript* script) {
	auto* c = archolosFor(script);
	return c ? c->canOpenInventory(true) : true;
}

bool archolosCanShowManaBar(GameScript* script, bool fallbackWeaponMage) {
	auto* c = archolosFor(script);
	return c ? c->canShowManaBar(fallbackWeaponMage) : fallbackWeaponMage;
}

bool archolosCanProgressTime(GameScript* script) {
	auto* c = archolosFor(script);
	return c ? c->canProgressTime(true) : true;
}

bool archolosCanFocusNpc(GameScript* script, const Npc& npc) {
	auto* c = archolosFor(script);
	return c ? c->canFocusNpc(npc.handlePtr(), true) : true;
}

bool archolosShowFocusBar(GameScript* script, const Npc& npc) {
	auto* c = archolosFor(script);
	return c ? c->showFocusBar(npc.handlePtr(), true) : true;
}

bool archolosForceUntransform(GameScript* script) {
	auto* c = archolosFor(script);
	return c ? c->forceUntransform(false) : false;
}

bool archolosCanUntransform(GameScript* script) {
	auto* c = archolosFor(script);
	return c ? c->canUntransform(true) : true;
}

bool archolosCanParadeBlock(GameScript* script, const Npc& self, const Npc* other) {
	auto* c = archolosFor(script);
	if (!c) return true;
	std::shared_ptr<zenkit::INpc> otherRef;
	if (other != nullptr) otherRef = other->handlePtr();
	return c->canParadeBlock(self.handlePtr(), otherRef, true);
}

bool archolosCanParadeJump(GameScript* script, const Npc& self, const Npc* other) {
	auto* c = archolosFor(script);
	if (!c) return true;
	std::shared_ptr<zenkit::INpc> otherRef;
	if (other != nullptr) otherRef = other->handlePtr();
	return c->canParadeJump(self.handlePtr(), otherRef, true);
}

void archolosSyncInCamera(GameScript* script, bool inCamera) {
	if (auto* c = archolosFor(script)) c->setInCamera(inCamera);
}

void archolosSyncGameState(GameScript* script, bool pause, bool loading, bool saving, bool singleStep) {
#ifdef __3DS__
	if (script == nullptr) return;
	auto& map = sessionMap();
	auto it = map.find(script);
	if (it == map.end() || it->second.dma == nullptr) return;
	it->second.dma->syncGameState(pause, loading, saving, singleStep);
#else
	(void)script; (void)pause; (void)loading; (void)saving; (void)singleStep;
#endif
}

// ---------------------------------------------------------------------------
// Content profile / save metadata / compatibility
// ---------------------------------------------------------------------------

int vmSymbolInt(zenkit::DaedalusVm& vm, std::string_view name, int fallback) {
	zenkit::DaedalusSymbol* sym = vm.find_symbol_by_name(name);
	if (sym == nullptr || sym->count() == 0) return fallback;
	if (sym->type() != zenkit::DaedalusDataType::INT) return fallback;
	try {
		return sym->get_int();
	} catch (const std::exception&) {
	} catch (...) {
	}
	return fallback;
}

std::string vmSymbolString(zenkit::DaedalusVm& vm, std::string_view name) {
	zenkit::DaedalusSymbol* sym = vm.find_symbol_by_name(name);
	if (sym == nullptr || sym->count() == 0) return {};
	if (sym->type() != zenkit::DaedalusDataType::STRING) return {};
	try {
		return sym->get_string();
	} catch (const std::exception&) {
	} catch (...) {
	}
	return {};
}

const char* contentProfileName(ContentProfile profile) {
	switch (profile) {
		case ContentProfile::Gothic1: return "Gothic1";
		case ContentProfile::Gothic2: return "Gothic2";
		case ContentProfile::Archolos1: return "Archolos1.2.11";
		case ContentProfile::Archolos2: return "Archolos2.0";
		case ContentProfile::Unknown: break;
	}
	return "Unknown";
}

ContentProfile detectContentProfile(zenkit::DaedalusVm& vm, int game) {
	const bool hasMarker = vm.find_symbol_by_name("ARCHOLOSPATCHESAPPLIED") != nullptr;
	const bool hasDog    = vm.find_symbol_by_name("SPL_TRFVOLKERDOG") != nullptr;
	const bool hasDogFn  = vm.find_symbol_by_name("SPELL_LOGIC_TRFDOGGO") != nullptr;
	if (hasMarker || hasDog || hasDogFn) {
		// All three markers are present in the stock 2.0 DAT.  On a partial
		// image be conservative and do not enable 2.0-only behaviour.
		if (hasMarker && hasDog && hasDogFn)
			return ContentProfile::Archolos2;
		std::fprintf(stderr, "[og] inconsistent Archolos 2.0 markers: patches=%d dog=%d dogLogic=%d\n",
		             int(hasMarker), int(hasDog), int(hasDogFn));
		return ContentProfile::Unknown;
	}

	const std::string versionName = vmSymbolString(vm, "GAME_VERSION_NAME");
	if (versionName == "v1.2.11" || versionName == "1.2.11")
		return ContentProfile::Archolos1;
	if (vm.find_symbol_by_name("GAME_VERSION") != nullptr) {
		const int gv = vmSymbolInt(vm, "GAME_VERSION", 0);
		if (gv == 101) return ContentProfile::Archolos2;
		if (gv == 23)  return ContentProfile::Archolos1;
	}
	// Archolos 1.2.11 still carries the old transform/override symbols but
	// lacks all three 2.0 markers.
	if (vm.find_symbol_by_name("SPL_TRFMEATBUG") != nullptr &&
	    vm.find_symbol_by_name("MUSIC_CURRENTOVERRIDE") != nullptr)
		return ContentProfile::Archolos1;

	if (game == 1) return ContentProfile::Gothic1;
	return ContentProfile::Gothic2;
}

SaveCompatResult checkSaveCompatibility(bool hasMeta, const SaveContentMeta& meta,
                                        int headerGame, uint16_t headerVersion,
                                        ContentProfile currentProfile,
                                        int currentGameVersion,
                                        bool currentHardcore) {
	SaveCompatResult res;
	res.hasMeta = hasMeta;
	(void)headerVersion;

	auto fail = [&](std::string why) {
		res.compatible = false;
		res.reason = std::move(why);
		return res;
	};
	auto mismatch = [&](const char* what, std::string_view saved, std::string_view cur) {
		std::string s = "incompatible: ";
		s += what;
		if (!saved.empty() || !cur.empty()) {
			s += " (";
			if (!saved.empty()) s += saved;
			if (!saved.empty() && !cur.empty()) s += " != ";
			if (!cur.empty()) s += cur;
			s += ")";
		}
		return fail(std::move(s));
	};

	const bool headerIsG1 = (headerGame == 1);
	const bool headerIsG2 = (headerGame == 2);
	const bool headerValid = headerIsG1 || headerIsG2;
	if (currentProfile == ContentProfile::Unknown)
		return fail("incompatible: unknown content profile");

	const bool currentIsG1 = (currentProfile == ContentProfile::Gothic1);
	if (!headerValid || (currentIsG1 != headerIsG1))
		return mismatch("game version", headerGame == 1 ? "Gothic1" : (headerGame == 2 ? "Gothic2" : "unknown"),
		                contentProfileName(currentProfile));

	if (!hasMeta) {
		if (currentProfile == ContentProfile::Archolos2)
			return fail("incompatible: old save without content profile");
		return res;
	}

	const ContentProfile savedProfile = ContentProfile(meta.profile);
	if (savedProfile == ContentProfile::Unknown || savedProfile != currentProfile)
		return mismatch("content profile", contentProfileName(savedProfile), contentProfileName(currentProfile));

	if (currentProfile == ContentProfile::Archolos2) {
		const bool wantHardcore = currentHardcore;
		const bool savedHardcore = meta.hardcore != 0;
		const bool savedInitial = meta.initialHardcore != 0;
		if (savedHardcore != wantHardcore || savedInitial != wantHardcore)
			return mismatch("Hardcore", savedHardcore ? "Hardcore" : "Normal", wantHardcore ? "Hardcore" : "Normal");
	}

	if (meta.gameVersion != 0 && currentGameVersion != 0 &&
	    int(meta.gameVersion) != currentGameVersion) {
		return mismatch("content version", std::to_string(meta.gameVersion), std::to_string(currentGameVersion));
	}
	return res;
}

// ---------------------------------------------------------------------------
// GAME:StepBackTurnToEnemy
// ---------------------------------------------------------------------------

bool parseStepBackTurnToEnemy(std::string_view raw) {
	size_t b = 0, e = raw.size();
	while (b < e && std::isspace(static_cast<unsigned char>(raw[b]))) ++b;
	while (e > b && std::isspace(static_cast<unsigned char>(raw[e - 1]))) --e;
	if (b == e) return true; // missing key -> original default = enabled
	const std::string_view v = raw.substr(b, e - b);
	if (v == "0") return false;
	if (equalsAsciiCI(v, "false") || equalsAsciiCI(v, "off"))
		return false;
	std::string tmp(v);
	char* end = nullptr;
	const long n = std::strtol(tmp.c_str(), &end, 10);
	if (end != tmp.c_str() && end != nullptr && *end == '\0')
		return n != 0;
	return true;
}

bool archolosIsArcholos2(GameScript* script, bool* bound) {
	if (auto* c = archolosFor(script)) {
		if (bound != nullptr) *bound = true;
		return c->isArcholos2();
	}
	if (bound != nullptr) *bound = false;
	return false;
}

// ---------------------------------------------------------------------------
// Atomic save slot replacement
// ---------------------------------------------------------------------------

bool replaceSaveFileAtomically(const std::string& tmpPath, const std::string& finalPath,
                               std::string* error) {
	std::error_code ec;
	const std::filesystem::path tmp(tmpPath);
	const std::filesystem::path dst(finalPath);
	const std::filesystem::path bak(finalPath + ".bak");

	const std::filesystem::path parent = dst.parent_path();
	if (!parent.empty()) {
		std::filesystem::create_directories(parent, ec);
		ec.clear();
	}
	// Drop a stale backup left by an interrupted previous save.
	if (std::filesystem::exists(bak, ec)) {
		std::error_code ecR;
		std::filesystem::remove(bak, ecR);
	}
	ec.clear();

	const bool hadOld = std::filesystem::exists(dst, ec);
	if (hadOld) {
		std::error_code ecB;
		std::filesystem::rename(dst, bak, ecB);
		if (ecB) {
			if (error) *error = "unable to backup old slot: " + ecB.message();
			return false;
		}
	}

	std::error_code ecN;
	std::filesystem::rename(tmp, dst, ecN);
	if (ecN) {
		std::string why = ecN.message();
		if (hadOld) {
			std::error_code ecRestore;
			std::filesystem::rename(bak, dst, ecRestore);
			if (ecRestore)
				why += "; restore failed: " + ecRestore.message();
		}
		std::error_code ecT;
		std::filesystem::remove(tmp, ecT);
		if (error) *error = "rename failed: " + why;
		return false;
	}

	if (hadOld) {
		std::error_code ecD;
		std::filesystem::remove(bak, ecD);
	}
	return true;
}

// ---------------------------------------------------------------------------
// Credits / video / music request queues
// ---------------------------------------------------------------------------

namespace {

std::string_view trimView(std::string_view s) {
	size_t b = 0, e = s.size();
	while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
	while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
	return s.substr(b, e - b);
}

std::string lowerCopy(std::string_view s) {
	std::string r(s);
	for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return r;
}

std::string upperCopy(std::string_view s) {
	std::string r(s);
	for (char& c : r) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	return r;
}

std::vector<CreditsScreen>& creditsQueue() {
	static std::vector<CreditsScreen> queue;
	return queue;
}

std::vector<std::string>& videoQueue() {
	static std::vector<std::string> queue;
	return queue;
}

MusicOverrideCommand& musicOverrideSlot() {
	static MusicOverrideCommand cmd;
	return cmd;
}

} // namespace

bool mapCreditsScreen(std::string_view name, CreditsScreen& out) {
	const std::string v = lowerCopy(trimView(name));
	if (v.empty()) return false;
	if (v == "menu_credits_motd" || v == "creditsmodofthedecade.stxt" ||
	    v == "creditsmodofthedecade" || v == "motd" || v == "credits/stxt/motd") {
		out = CreditsScreen::Motd;
		return true;
	}
	if (v == "menu_credits_base" || v == "credits.stxt" || v == "credits" ||
	    v == "base" || v == "credits/stxt/base") {
		out = CreditsScreen::Base;
		return true;
	}
	return false;
}

bool requestCredits(std::string_view name) {
	CreditsScreen screen;
	if (!mapCreditsScreen(name, screen)) return false;
	creditsQueue().push_back(screen);
	return true;
}

void requestCreditsScreen(CreditsScreen screen) {
	creditsQueue().push_back(screen);
}

void requestStartCredits() {
	// STARTCREDITS calls STARTMENUS(MENU_CREDITS_MOTD) then
	// STARTMENUS(MENU_CREDITS_BASE); keep that order.
	creditsQueue().push_back(CreditsScreen::Motd);
	creditsQueue().push_back(CreditsScreen::Base);
}

bool takeCreditsRequest(CreditsScreen& out) {
	auto& q = creditsQueue();
	if (q.empty()) return false;
	out = q.front();
	q.erase(q.begin());
	return true;
}

size_t pendingCreditsCount() {
	return creditsQueue().size();
}

void clearCreditsRequests() {
	creditsQueue().clear();
}

const char* creditsScreenAsset(CreditsScreen screen) {
	return screen == CreditsScreen::Motd ? "credits/stxt/motd" : "credits/stxt/base";
}

void requestVideoPlayback(std::string_view name) {
	const std::string_view v = trimView(name);
	if (v.empty()) return;
	videoQueue().emplace_back(v);
}

bool takeVideoRequest(std::string& out) {
	auto& q = videoQueue();
	if (q.empty()) return false;
	out = std::move(q.front());
	q.erase(q.begin());
	return true;
}

size_t pendingVideoRequests() {
	return videoQueue().size();
}

void clearVideoRequests() {
	videoQueue().clear();
}

// ---------------------------------------------------------------------------
// Settings flags
// ---------------------------------------------------------------------------

bool parseSettingFlagDefaultTrue(std::string_view raw) {
	const std::string_view v = trimView(raw);
	if (v.empty()) return true;
	if (equalsAsciiCI(v, "false") || equalsAsciiCI(v, "off") || equalsAsciiCI(v, "no"))
		return false;
	std::string tmp(v);
	char* end = nullptr;
	const long n = std::strtol(tmp.c_str(), &end, 10);
	if (end != tmp.c_str() && end != nullptr && *end == '\0')
		return n != 0;
	return true;
}

bool parseSubTitlesSetting(std::string_view raw) {
	return parseSettingFlagDefaultTrue(raw);
}

bool parsePlayVideosSetting(std::string_view raw) {
	return parseSettingFlagDefaultTrue(raw);
}

// ---------------------------------------------------------------------------
// SubRip subtitles
// ---------------------------------------------------------------------------

namespace {

bool parseDecimal(std::string_view s, int64_t& out) {
	if (s.empty()) return false;
	int64_t v = 0;
	for (char c : s) {
		if (c < '0' || c > '9') return false;
		if (v > 1000000) return false;
		v = v * 10 + (c - '0');
	}
	out = v;
	return true;
}

std::vector<std::string_view> splitLines(std::string_view raw) {
	std::vector<std::string_view> out;
	if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
	    static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF)
		raw.remove_prefix(3);
	size_t start = 0;
	for (size_t i = 0; i < raw.size();) {
		if (raw[i] == '\r' || raw[i] == '\n') {
			out.push_back(raw.substr(start, i - start));
			if (raw[i] == '\r' && i + 1 < raw.size() && raw[i + 1] == '\n') ++i;
			++i;
			start = i;
		} else {
			++i;
		}
	}
	if (start < raw.size()) out.push_back(raw.substr(start));
	return out;
}

} // namespace

bool parseSrtTimestamp(std::string_view s, int64_t& outMs) {
	const std::string_view v = trimView(s);
	const size_t c1 = v.find(':');
	if (c1 == std::string_view::npos) return false;
	const size_t c2 = v.find(':', c1 + 1);
	if (c2 == std::string_view::npos) return false;
	int64_t hh = 0, mm = 0, ss = 0;
	if (!parseDecimal(v.substr(0, c1), hh)) return false;
	if (!parseDecimal(v.substr(c1 + 1, c2 - c1 - 1), mm)) return false;
	std::string_view rest = v.substr(c2 + 1);
	const size_t sep = rest.find_first_of(",.");
	std::string_view sec = sep == std::string_view::npos ? rest : rest.substr(0, sep);
	if (!parseDecimal(sec, ss)) return false;
	if (mm >= 60 || ss >= 60) return false;
	int64_t ms = 0;
	if (sep != std::string_view::npos) {
		std::string_view frac = rest.substr(sep + 1);
		// Some SRT writers append coordinates after the time; keep only digits
		// up to three millisecond digits.
		size_t n = 0;
		while (n < frac.size() && n < 3 && frac[n] >= '0' && frac[n] <= '9') ++n;
		if (n == 0) return false;
		ms = 0;
		for (size_t i = 0; i < n; ++i) ms = ms * 10 + (frac[i] - '0');
		for (size_t i = n; i < 3; ++i) ms *= 10;
	}
	outMs = ((hh * 60 + mm) * 60 + ss) * 1000 + ms;
	return true;
}

std::vector<SubtitleCue> parseSrt(std::string_view raw) {
	std::vector<SubtitleCue> out;
	const auto lines = splitLines(raw);
	size_t i = 0;
	while (i < lines.size()) {
		while (i < lines.size() && trimView(lines[i]).empty()) ++i;
		if (i >= lines.size()) break;
		std::vector<std::string_view> block;
		while (i < lines.size() && !trimView(lines[i]).empty()) {
			block.push_back(lines[i]);
			++i;
		}
		if (block.empty()) continue;
		size_t arrow = block.size();
		for (size_t k = 0; k < block.size(); ++k) {
			if (block[k].find("-->") != std::string_view::npos) {
				arrow = k;
				break;
			}
		}
		if (arrow == block.size()) continue;
		const std::string_view line = block[arrow];
		const size_t ap = line.find("-->");
		const std::string_view left = line.substr(0, ap);
		std::string_view right = trimView(line.substr(ap + 3));
		const size_t sp = right.find_first_of(" \t");
		if (sp != std::string_view::npos) right = right.substr(0, sp);
		SubtitleCue cue;
		if (!parseSrtTimestamp(left, cue.startMs) || !parseSrtTimestamp(right, cue.endMs))
			continue;
		std::string text;
		for (size_t k = arrow + 1; k < block.size(); ++k) {
			if (!text.empty()) text += '\n';
			text += std::string(block[k]);
		}
		// Trim trailing CR/spaces around the cue text.
		while (!text.empty() && (text.back() == '\r' || text.back() == ' ' || text.back() == '\t'))
			text.pop_back();
		if (text.empty()) continue;
		if (cue.endMs < cue.startMs) continue;
		cue.text = std::move(text);
		out.push_back(std::move(cue));
	}
	return out;
}

const SubtitleCue* findSubtitleCue(const std::vector<SubtitleCue>& cues, int64_t timeMs) {
	for (const SubtitleCue& c : cues) {
		if (timeMs >= c.startMs && timeMs <= c.endMs) return &c;
	}
	return nullptr;
}

std::string resolveSubtitleTokens(std::string_view raw, const SubtitleSymbolLookup& lookup) {
	std::string out;
	out.reserve(raw.size());
	for (size_t i = 0; i < raw.size();) {
		if (raw[i] == '$' && i + 1 < raw.size() &&
		    (std::isalnum(static_cast<unsigned char>(raw[i + 1])) || raw[i + 1] == '_')) {
			size_t j = i + 1;
			while (j < raw.size() &&
			       (std::isalnum(static_cast<unsigned char>(raw[j])) || raw[j] == '_'))
				++j;
			const std::string_view token = raw.substr(i + 1, j - i - 1);
			std::string value;
			bool found = false;
			if (lookup) {
				try {
					found = lookup(token, value);
				} catch (...) {
					found = false;
				}
			}
			if (found && !value.empty()) {
				out += value;
			} else {
				// Fallback of ZVIDEOSUBTITLES: keep the original SRT text.
				out.append(raw.data() + i, j - i);
			}
			i = j;
		} else {
			out.push_back(raw[i]);
			++i;
		}
	}
	return out;
}

std::string resolveVmSubtitleTokens(zenkit::DaedalusVm* vm, std::string_view raw) {
	if (vm == nullptr) return std::string(raw);
	SubtitleSymbolLookup lookup = [vm](std::string_view name, std::string& out) -> bool {
		zenkit::DaedalusSymbol* sym = vm->find_symbol_by_name(std::string(name));
		if (sym == nullptr || sym->count() == 0 ||
		    sym->type() != zenkit::DaedalusDataType::STRING)
			return false;
		try {
			out = sym->get_string();
			return !out.empty();
		} catch (const std::exception&) {
		} catch (...) {
		}
		return false;
	};
	return resolveSubtitleTokens(raw, lookup);
}

std::string subtitleAssetForVideo(std::string_view videoName) {
	std::string_view base = trimView(videoName);
	const size_t slash = base.find_last_of("/\\");
	if (slash != std::string_view::npos) base = base.substr(slash + 1);
	const size_t dot = base.rfind('.');
	if (dot != std::string_view::npos) base = base.substr(0, dot);
	const std::string stem = lowerCopy(base);
	if (stem.empty()) return {};
	return "video/srt/" + stem;
}

// ---------------------------------------------------------------------------
// STXT credits parser
// ---------------------------------------------------------------------------

uint32_t stxtParseColor(std::string_view text) {
	std::string_view v = trimView(text);
	if (!v.empty() && v[0] == '#') v.remove_prefix(1);
	if (v.size() != 8 && v.size() != 6) return 0;
	uint32_t val = 0;
	for (char c : v) {
		int d = 0;
		if (c >= '0' && c <= '9') d = c - '0';
		else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
		else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
		else return 0;
		val = (val << 4) | uint32_t(d);
	}
	uint32_t a = 0xFF, r = 0, g = 0, b = 0;
	if (v.size() == 8) {
		a = (val >> 24) & 0xFF;
		r = (val >> 16) & 0xFF;
		g = (val >> 8) & 0xFF;
		b = val & 0xFF;
	} else {
		r = (val >> 16) & 0xFF;
		g = (val >> 8) & 0xFF;
		b = val & 0xFF;
	}
	return (r << 24) | (g << 16) | (b << 8) | a;
}

std::string stxtAssetStem(std::string_view asset) {
	std::string_view base = trimView(asset);
	const size_t slash = base.find_last_of("/\\");
	if (slash != std::string_view::npos) base = base.substr(slash + 1);
	const size_t dot = base.rfind('.');
	if (dot != std::string_view::npos) base = base.substr(0, dot);
	return lowerCopy(base);
}

namespace {

StxtFont stxtFontFromName(std::string_view value) {
	const std::string v = upperCopy(value);
	if (v.find("HEADING2") != std::string::npos) return StxtFont::Heading2;
	if (v.find("HEADING") != std::string::npos) return StxtFont::Heading;
	if (v.find("SMALL") != std::string::npos) return StxtFont::Small;
	return StxtFont::Default;
}

bool parseIntValue(std::string_view s, int32_t& out) {
	const std::string_view v = trimView(s);
	if (v.empty()) return false;
	std::string tmp(v);
	char* end = nullptr;
	const long n = std::strtol(tmp.c_str(), &end, 10);
	if (end == tmp.c_str() || end == nullptr || *end != '\0') return false;
	out = int32_t(n);
	return true;
}

} // namespace

StxtDocument parseStxt(std::string_view raw) {
	StxtDocument doc;
	const auto lines = splitLines(raw);
	StxtFont curFont = StxtFont::Default;
	StxtAlign curAlign = StxtAlign::Center;
	uint32_t curColor = 0xFFFFFFFFu;

	auto addText = [&](std::string_view txt, StxtFont font, StxtAlign align, uint32_t color) {
		StxtLine l;
		l.kind = StxtLine::Text;
		l.font = font;
		l.align = align;
		l.color = color;
		l.offset = uint32_t(doc.storage.size());
		doc.storage.append(txt.data(), txt.size());
		l.length = uint32_t(txt.size());
		doc.lines.push_back(l);
	};
	auto addAsset = [&](StxtLine::Kind kind, std::string_view val, StxtFont font,
	                    StxtAlign align, uint32_t color, bool closeTag = false, int32_t value = 0) {
		StxtLine l;
		l.kind = kind;
		l.font = font;
		l.align = align;
		l.color = color;
		l.closeTag = closeTag;
		l.value = value;
		const std::string_view tv = trimView(val);
		l.offset = uint32_t(doc.storage.size());
		doc.storage.append(tv.data(), tv.size());
		l.length = uint32_t(tv.size());
		doc.lines.push_back(l);
	};

	for (std::string_view line : lines) {
		while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
			line.remove_suffix(1);
		const std::string_view trimmedLead = [&]() {
			size_t b = 0;
			while (b < line.size() && (line[b] == ' ' || line[b] == '\t')) ++b;
			return line.substr(b);
		}();
		if (trimmedLead.size() >= 2 && trimmedLead[0] == '/' && trimmedLead[1] == '*')
			continue;

		std::string textBuf;
		StxtFont textFont = curFont;
		StxtAlign textAlign = curAlign;
		uint32_t textColor = curColor;
		bool textActive = false;
		bool anyContent = false;
		bool commentInline = false;

		auto startText = [&]() {
			if (textActive) return;
			textActive = true;
			textFont = curFont;
			textAlign = curAlign;
			textColor = curColor;
		};
		auto flushText = [&]() {
			if (textBuf.empty()) {
				textActive = false;
				return;
			}
			const std::string_view tv = trimView(textBuf);
			if (!tv.empty()) addText(tv, textFont, textAlign, textColor);
			textBuf.clear();
			textActive = false;
			anyContent = true;
		};

		size_t i = 0;
		while (i < line.size()) {
			const char ch = line[i];
			if (ch == '/' && i + 1 < line.size() && line[i + 1] == '*') {
				commentInline = true;
				break;
			}
			if (ch == '[') {
				flushText();
				const size_t close = line.find(']', i + 1);
				if (close == std::string_view::npos) {
					++doc.errors;
					startText();
					textBuf.push_back('[');
					++i;
					continue;
				}
				if (line.find('[', i + 1) < close) {
					++doc.errors;
					startText();
					textBuf.push_back('[');
					++i;
					continue;
				}
				const std::string_view tagRaw = trimView(line.substr(i + 1, close - i - 1));
				i = close + 1;
				if (tagRaw.empty()) {
					++doc.errors;
					continue;
				}
				bool closeTag = false;
				std::string_view tag = tagRaw;
				if (tag.back() == '\\') {
					closeTag = true;
					tag = trimView(tag.substr(0, tag.size() - 1));
				}
				std::string_view name = tag;
				std::string_view value;
				bool hasValue = false;
				if (!closeTag) {
					const size_t eq = tag.find('=');
					if (eq != std::string_view::npos) {
						name = trimView(tag.substr(0, eq));
						value = trimView(tag.substr(eq + 1));
						hasValue = true;
					}
				}
				const std::string lname = lowerCopy(name);
				if (lname == "font") {
					if (closeTag) curFont = StxtFont::Default;
					else if (!hasValue) ++doc.errors;
					else curFont = stxtFontFromName(value);
				} else if (lname == "format") {
					if (closeTag) curAlign = StxtAlign::Center;
					else if (!hasValue) ++doc.errors;
					else if (equalsAsciiCI(value, "left")) curAlign = StxtAlign::Left;
					else if (equalsAsciiCI(value, "center")) curAlign = StxtAlign::Center;
					else ++doc.errors;
				} else if (lname == "color") {
					if (closeTag) {
						curColor = 0xFFFFFFFFu;
					} else if (!hasValue) {
						++doc.errors;
					} else {
						const uint32_t c = stxtParseColor(value);
						if (c == 0) ++doc.errors;
						else curColor = c;
					}
				} else if (lname == "image") {
					if (closeTag || !hasValue) ++doc.errors;
					else {
						addAsset(StxtLine::Image, value, curFont, curAlign, curColor);
						anyContent = true;
					}
				} else if (lname == "background") {
					if (closeTag || !hasValue || value.empty()) ++doc.errors;
					else {
						addAsset(StxtLine::Background, value, curFont, curAlign, curColor);
						anyContent = true;
					}
				} else if (lname == "space") {
					if (closeTag || !hasValue) {
						++doc.errors;
					} else if (equalsAsciiCI(value, "page")) {
						addAsset(StxtLine::Space, {}, curFont, curAlign, curColor, false, 0);
						doc.lines.back().page = true;
						anyContent = true;
					} else {
						int32_t n = 0;
						if (!parseIntValue(value, n)) ++doc.errors;
						else {
							addAsset(StxtLine::Space, {}, curFont, curAlign, curColor, false, n);
							anyContent = true;
						}
					}
				} else if (lname == "card") {
					if (closeTag) {
						addAsset(StxtLine::CardEnd, {}, curFont, curAlign, curColor, true);
						anyContent = true;
					} else {
						int32_t n = 0;
						if (!hasValue || !parseIntValue(value, n)) ++doc.errors;
						else {
							addAsset(StxtLine::CardStart, {}, curFont, curAlign, curColor, false, n);
							anyContent = true;
						}
					}
				} else if (lname == "columns") {
					if (closeTag) {
						addAsset(StxtLine::ColumnsEnd, {}, curFont, curAlign, curColor, true);
						anyContent = true;
					} else {
						int32_t n = 0;
						if (!hasValue || !parseIntValue(value, n)) ++doc.errors;
						else {
							addAsset(StxtLine::ColumnsStart, {}, curFont, curAlign, curColor,
							         false, n);
							doc.lines.back().columns = uint8_t(std::clamp(n, 1, 8));
							anyContent = true;
						}
					}
				} else if (lname == "music") {
					if (closeTag) {
						addAsset(StxtLine::Music, {}, curFont, curAlign, curColor, true);
						anyContent = true;
					} else if (!hasValue) {
						++doc.errors;
					} else {
						addAsset(StxtLine::Music, value, curFont, curAlign, curColor, false);
						anyContent = true;
					}
				} else if (lname == "track") {
					if (closeTag || !hasValue) ++doc.errors;
					else {
						addAsset(StxtLine::Track, value, curFont, curAlign, curColor);
						anyContent = true;
					}
				} else {
					++doc.errors;
				}
			} else if (ch == ']') {
				++doc.errors;
				startText();
				textBuf.push_back(ch);
				++i;
			} else {
				startText();
				// Copy a run of plain text up to the next tag/comment marker.
				size_t j = i;
				while (j < line.size() && line[j] != '[' && line[j] != ']') {
					if (line[j] == '/' && j + 1 < line.size() && line[j + 1] == '*') break;
					++j;
				}
				textBuf.append(line.substr(i, j - i));
				i = j;
			}
		}
		flushText();
		if (!anyContent && !commentInline && trimView(line).empty()) {
			StxtLine l;
			l.kind = StxtLine::Empty;
			l.font = curFont;
			l.align = curAlign;
			l.color = curColor;
			doc.lines.push_back(l);
		}
	}
	return doc;
}

// ---------------------------------------------------------------------------
// MusicSystem override bridge
// ---------------------------------------------------------------------------

std::string musicTrackStem(std::string_view fileName, std::string_view name) {
	std::string stem = stxtAssetStem(fileName);
	if (!stem.empty()) return stem;
	const std::string n = lowerCopy(trimView(name));
	if (n.empty()) return {};
	if (n == "credits" || n == "cr1" || n == "cr1_day_std" || n == "cr1_day_thr" ||
	    n == "cr1_day_fgt" || n == "cr1_ngt_std")
		return "43";
	if (n == "credits_myrtanybrzak" || n == "cr2" || n == "cr2_day_std" ||
	    n == "cr2_day_thr" || n == "cr2_day_fgt" || n == "cr2_ngt_std")
		return "34a";
	if (n == "credits_gothicpiano" || n == "cr3" || n == "cr3_day_std" ||
	    n == "cr3_day_thr" || n == "cr3_day_fgt" || n == "cr3_ngt_std")
		return "42";
	if (n == "nosound") return "nosound";
	return {};
}

void publishMusicOverride(bool active, std::string_view trackName, std::string_view trackFile) {
	auto& cmd = musicOverrideSlot();
	++cmd.serial;
	if (cmd.serial == 0) cmd.serial = 1;
	cmd.active = active;
	cmd.trackName = active ? std::string(trackName) : std::string();
	cmd.trackFile = active ? std::string(trackFile) : std::string();
}

MusicOverrideCommand musicOverrideSnapshot() {
	return musicOverrideSlot();
}

void resetMusicOverrideState() {
	publishMusicOverride(false, {}, {});
}

// ---------------------------------------------------------------------------
// Archolos 2.0 Hardcore profile
// ---------------------------------------------------------------------------

namespace {

bool parseFlagDefaultFalse(std::string_view raw) {
	const std::string_view v = trimView(raw);
	if (v.empty()) return false;
	if (v == "0") return false;
	if (equalsAsciiCI(v, "false") || equalsAsciiCI(v, "off") || equalsAsciiCI(v, "no"))
		return false;
	if (equalsAsciiCI(v, "true") || equalsAsciiCI(v, "on") || equalsAsciiCI(v, "yes"))
		return true;
	std::string tmp(v);
	char* end = nullptr;
	const long n = std::strtol(tmp.c_str(), &end, 10);
	if (end != tmp.c_str() && end != nullptr && *end == '\0')
		return n != 0;
	return false;
}

int parseDifficultyValue(std::string_view raw) {
	const std::string_view v = trimView(raw);
	if (v.empty()) return 0;
	std::string tmp(v);
	char* end = nullptr;
	const long n = std::strtol(tmp.c_str(), &end, 10);
	if (end == tmp.c_str() || end == nullptr || *end != '\0')
		return 0;
	return int(std::clamp<long>(n, 0, 3));
}

bool setVmIntIfPresent(zenkit::DaedalusVm& vm, const char* name, int value) {
	zenkit::DaedalusSymbol* sym = vm.find_symbol_by_name(name);
	if (sym == nullptr || sym->count() == 0 ||
	    sym->type() != zenkit::DaedalusDataType::INT)
		return false;
	try {
		sym->set_int(value);
		return true;
	} catch (const std::exception&) {
	} catch (...) {
	}
	return false;
}

} // namespace

const char* hardcoreModeName(HardcoreMode mode) {
	switch (mode) {
		case HardcoreMode::Normal: return "Normal";
		case HardcoreMode::Expert: return "Expert";
		case HardcoreMode::Master: return "Master";
		case HardcoreMode::Madness: return "Madness";
		case HardcoreMode::Custom: return "Custom";
	}
	return "Normal";
}

bool hardcoreModeEnabled(HardcoreMode mode) {
	return mode != HardcoreMode::Normal;
}

int hardcoreModeDifficulty(HardcoreMode mode) {
	switch (mode) {
		case HardcoreMode::Expert: return 0;
		case HardcoreMode::Master: return 1;
		case HardcoreMode::Madness: return 2;
		case HardcoreMode::Custom: return 3;
		case HardcoreMode::Normal: break;
	}
	return 0;
}

HardcoreMode hardcoreModeFromDifficulty(int difficulty, bool enabled) {
	if (!enabled) return HardcoreMode::Normal;
	switch (std::clamp(difficulty, 0, 3)) {
		case 0: return HardcoreMode::Expert;
		case 1: return HardcoreMode::Master;
		case 2: return HardcoreMode::Madness;
		default: return HardcoreMode::Custom;
	}
}

HardcoreMode parseHardcoreMode(std::string_view enabled, std::string_view difficulty) {
	const bool on = parseFlagDefaultFalse(enabled);
	return hardcoreModeFromDifficulty(parseDifficultyValue(difficulty), on);
}

HardcoreMode nextHardcoreMode(HardcoreMode mode) {
	switch (mode) {
		case HardcoreMode::Normal: return HardcoreMode::Expert;
		case HardcoreMode::Expert: return HardcoreMode::Master;
		case HardcoreMode::Master: return HardcoreMode::Madness;
		case HardcoreMode::Madness: return HardcoreMode::Custom;
		case HardcoreMode::Custom: return HardcoreMode::Normal;
	}
	return HardcoreMode::Normal;
}

const std::vector<HardcoreIniDefault>& hardcoreIniDefaults() {
	// Exact table written by INIT_MOD when [HARDCORE] is absent; the Custom
	// branch of STARTUP_GLOBAL reads the same keys from the INI.
	static const std::vector<HardcoreIniDefault> defaults = {
		{"Hardcore_Difficulty",             "0"},
		{"Hardcore_HPPerLevel",             "5"},
		{"Hardcore_MPPerLevel",             "1"},
		{"Hardcore_PNPerLevel",             "10"},
		{"Hardcore_ExpForPartyMember",      "2"},
		{"HardCore_BiggerPMDebts",          "1"},
		{"HardCore_Enemy_BodyInterruptable","0"},
		{"HardCore_Enemy_HP_Low",           "1"},
		{"HardCore_Enemy_DMG_Low",          "1"},
		{"HardCore_Enemy_ScaleCritChance",  "1"},
		{"HardCore_Enemy_FellDown_Buff",    "0"},
		{"HardCore_Enemy_AttackImmediately","0"},
		{"HardCore_IFrames",                "0"},
		{"HardCore_Enemy_HealInWater",      "1"},
		{"HardCore_FoodBonus",              "1"},
		{"HardCore_RandomFAI",              "1"},
		{"HardCore_HarderBosses",           "1"},
		{"HardCore_DropFromMonsters",       "1"},
		{"HardCore_LessXPFromAmbientNPC",   "1"},
		{"HardCore_BuffWeakHumanNPC",       "1"},
		{"HardCore_RandomEvents",           "1"},
		{"HardCore_FollowInWater",          "0"},
		{"HardCore_Healing",                "1"},
		{"HardCore_HarderBeginning",        "1"},
		{"HardCore_HealingOnLoad",          "1"},
		{"HardCore_Teaching",               "1"},
		{"HardCore_WeakPartyMember",        "1"},
	};
	return defaults;
}

bool applyHardcoreModeToVm(zenkit::DaedalusVm& vm, HardcoreMode mode, bool newGame) {
	if (vm.find_symbol_by_name("HARDCORE") == nullptr)
		return false;
	const int enabled = hardcoreModeEnabled(mode) ? 1 : 0;
	const int difficulty = hardcoreModeDifficulty(mode);
	setVmIntIfPresent(vm, "HARDCORE", enabled);
	setVmIntIfPresent(vm, "HARDCORE_DIFFICULTY", difficulty);
	if (newGame)
		setVmIntIfPresent(vm, "INITIALISHARDCORE", enabled);
	return true;
}

// ---------------------------------------------------------------------------
// Localized log entries / DOCUMENTSREADSTATES
// ---------------------------------------------------------------------------

std::string findVmStringSymbolByText(zenkit::DaedalusVm& vm, std::string_view text) {
	if (text.empty()) return {};
	for (const zenkit::DaedalusSymbol& s : vm.symbols()) {
		if (s.type() != zenkit::DaedalusDataType::STRING || s.count() == 0 || s.is_member())
			continue;
		try {
			const std::string& value = s.get_string();
			if (value.empty() || !equalsAsciiCI(value, text))
				continue;
			return std::string(s.name());
		} catch (const std::exception&) {
		} catch (...) {
		}
	}
	return {};
}

std::string resolveVmStringSymbol(zenkit::DaedalusVm& vm, std::string_view symbolName,
                                  std::string_view fallback) {
	if (symbolName.empty()) return std::string(fallback);
	zenkit::DaedalusSymbol* sym = vm.find_symbol_by_name(std::string(symbolName));
	if (sym == nullptr || sym->count() == 0 ||
	    sym->type() != zenkit::DaedalusDataType::STRING)
		return std::string(fallback);
	try {
		const std::string& value = sym->get_string();
		if (value.empty()) return std::string(fallback);
		return value;
	} catch (const std::exception&) {
	} catch (...) {
	}
	return std::string(fallback);
}

std::vector<QuestLogLocalizationRefs> buildQuestLogLocalization(zenkit::DaedalusVm& vm,
                                                                const QuestLog& log) {
	const size_t qc = log.questCount();
	std::vector<QuestLogLocalizationRefs> out(qc);
	std::unordered_set<std::string> wanted;
	std::unordered_set<size_t>      wantedLens;
	auto addWanted = [&](std::string_view text) {
		if (text.empty()) return;
		std::string key = lowerCopy(text);
		wantedLens.insert(key.size());
		wanted.insert(std::move(key));
	};
	for (size_t i = 0; i < qc; ++i) {
		const QuestLog::Quest& q = log.quest(i);
		addWanted(q.name);
		for (const std::string& e : q.entry) addWanted(e);
	}

	std::unordered_map<std::string, std::string> resolved; // lower text -> symbol name
	if (!wanted.empty()) {
		// One pass over the symbol table instead of O(entries * symbols);
		// only values whose length matches a wanted string are lower-cased.
		for (const zenkit::DaedalusSymbol& s : vm.symbols()) {
			if (s.type() != zenkit::DaedalusDataType::STRING || s.count() == 0 || s.is_member())
				continue;
			try {
				const std::string& value = s.get_string();
				if (value.empty() || wantedLens.find(value.size()) == wantedLens.end())
					continue;
				std::string key = lowerCopy(value);
				if (wanted.find(key) == wanted.end())
					continue;
				if (resolved.find(key) == resolved.end())
					resolved.emplace(std::move(key), std::string(s.name()));
			} catch (const std::exception&) {
			} catch (...) {
			}
		}
	}

	auto symbolFor = [&](std::string_view text) -> std::string {
		if (text.empty()) return {};
		const auto it = resolved.find(lowerCopy(text));
		return it == resolved.end() ? std::string() : it->second;
	};

	for (size_t i = 0; i < qc; ++i) {
		const QuestLog::Quest& q = log.quest(i);
		out[i].topicSymbol = symbolFor(q.name);
		out[i].entrySymbols.reserve(q.entry.size());
		for (const std::string& e : q.entry)
			out[i].entrySymbols.push_back(symbolFor(e));
	}
	return out;
}

void applyQuestLogLocalizationRefs(zenkit::DaedalusVm& vm, QuestLog& log,
                                   const std::vector<QuestLogLocalizationRefs>& refs) {
	const size_t have = log.questCount();
	if (refs.size() != have)
		std::fprintf(stderr, "[og] localized log meta count mismatch: meta=%u quests=%u; applying common part\n",
		             unsigned(refs.size()), unsigned(have));

	size_t missing = 0;
	const size_t n = std::min(refs.size(), have);
	for (size_t i = 0; i < n; ++i) {
		// GameScript::quests is a non-const member exposed through a const
		// accessor; the in-place update keeps QuestLog's upstream format and
		// layout untouched.
		QuestLog::Quest& q = const_cast<QuestLog::Quest&>(log.quest(i));
		const QuestLogLocalizationRefs& r = refs[i];
		if (!r.topicSymbol.empty()) {
			const std::string text = resolveVmStringSymbol(vm, r.topicSymbol, {});
			if (!text.empty())
				q.name = text;
			else if (++missing <= 8)
				std::fprintf(stderr, "[og] localized log topic symbol \"%s\" not found; keeping saved text\n",
				             r.topicSymbol.c_str());
		}
		const size_t en = std::min(r.entrySymbols.size(), q.entry.size());
		for (size_t j = 0; j < en; ++j) {
			const std::string& symName = r.entrySymbols[j];
			if (symName.empty()) continue;
			const std::string text = resolveVmStringSymbol(vm, symName, {});
			if (!text.empty())
				q.entry[j] = text;
			else if (++missing <= 8)
				std::fprintf(stderr, "[og] localized log entry symbol \"%s\" not found; keeping saved text\n",
				             symName.c_str());
		}
	}
}

bool isVmVarSerializedBySaveVar(const zenkit::DaedalusSymbol& sym) {
	if (sym.is_generated())
		return false;
	switch (sym.type()) {
		case zenkit::DaedalusDataType::INT:
		case zenkit::DaedalusDataType::FLOAT:
		case zenkit::DaedalusDataType::STRING:
			return sym.count() > 0 && !sym.is_member() && !sym.is_const();
		case zenkit::DaedalusDataType::INSTANCE:
			return true;
		default:
			return false;
	}
}

} // namespace g3::og
