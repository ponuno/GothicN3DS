// Baked world assets (G3WD world index, G3CH chunks, G3WN waynet) ->
// compiled ZenGin .ZEN files that unmodified OpenGothic's World loader reads.
#include "pak_vfs.h"
#include "g3ds/game.h"
#include "g3ds/pak.h"
#include "g3ds/script.h"
#include "g3ds/world.h"

#include <zenkit/Archive.hh>
#include <zenkit/Mesh.hh>
#include <zenkit/ModelAnimation.hh>
#include <zenkit/Stream.hh>
#include <zenkit/World.hh>
#include <zenkit/vobs/Misc.hh>
#include <zenkit/vobs/MovableObject.hh>
#include <zenkit/vobs/Trigger.hh>
#include <zenkit/vobs/VirtualObject.hh>
#include <zenkit/world/BspTree.hh>
#include <zenkit/world/WayNet.hh>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace PortEngine {

namespace {

std::string upperBaseName(const std::string& entryName) {
	const size_t slash = entryName.find_last_of("/\\");
	std::string base = slash == std::string::npos ? entryName : entryName.substr(slash + 1);
	for (char& c : base) c = char(std::toupper(static_cast<unsigned char>(c)));
	return base;
}

std::string readCString(const char* base, size_t bytes, uint32_t offset) {
	if (offset >= bytes) return {};
	const char* p = base + offset;
	const size_t max = bytes - offset;
	const void* nul = std::memchr(p, 0, max);
	const size_t len = nul != nullptr ? size_t(static_cast<const char*>(nul) - p) : max;
	return std::string(p, len);
}

zenkit::Vec3 yawDirection(float yaw) {
	// Baked worlds use the port's convention: 0 looks down +Z, Y is up.
	return zenkit::Vec3 {std::sin(yaw), 0.0f, std::cos(yaw)};
}

std::string textureNameForHash(g3::Pak& pak, uint32_t hash) {
	const g3::PakEntry* te = pak.find(hash);
	if (te == nullptr || te->type != g3::ASSET_TEXTURE) return {};
	const char* raw = pak.name(*te);
	if (raw == nullptr) return {};
	const std::string base = upperBaseName(raw);
	if (base.empty()) return {};
	return base + ".DDS";
}

zenkit::Material makeMaterial(g3::Pak& pak, const g3::WorldMaterial& m, const std::vector<uint32_t>& texHashes,
                              uint32_t index) {
	zenkit::Material zm;
	zm.name = "MAT_" + std::to_string(index);
	if (m.group <= uint8_t(zenkit::MaterialGroup::SNOW))
		zm.group = static_cast<zenkit::MaterialGroup>(m.group);
	else
		zm.group = zenkit::MaterialGroup::UNDEFINED;

	zm.color = zenkit::Color {255, 255, 255, 255};
	if (m.average != 0) {
		const uint16_t a = m.average;
		zm.color = zenkit::Color {
		    uint8_t(((a >> 11) & 31u) * 255u / 31u),
		    uint8_t(((a >> 5) & 63u) * 255u / 63u),
		    uint8_t((a & 31u) * 255u / 31u),
		    m.opacity,
		};
	}
	if (m.flags & g3::MATF_NO_TEXTURE) {
		zm.texture.clear();
	} else if (uint32_t(m.texture) < texHashes.size()) {
		zm.texture = textureNameForHash(pak, texHashes[m.texture]);
		if (zm.texture.empty()) zm.color.a = m.opacity;
	}
	if (m.flags & g3::MATF_NO_COLLISION) zm.disable_collision = true;
	if (m.flags & g3::MATF_ADD)
		zm.alpha_func = zenkit::AlphaFunction::ADD;
	else if (m.flags & g3::MATF_BLEND)
		zm.alpha_func = zenkit::AlphaFunction::BLEND;
	if (m.scroll[0] != 0 || m.scroll[1] != 0) {
		// WorldMaterial::scroll is in 1/4096 repeats per second; ZenGin's
		// texture_anim_map_dir is in repeats per millisecond.
		constexpr float kScale = 1.0f / (4096.0f * 1000.0f);
		zm.texture_anim_map_mode = zenkit::AnimationMapping::LINEAR;
		zm.texture_anim_map_dir = zenkit::Vec2 {float(m.scroll[0]) * kScale, float(m.scroll[1]) * kScale};
	}
	if (m.frameCount > 1 && m.frameMs != 0) zm.texture_anim_fps = 1000.0f / float(m.frameMs);
	return zm;
}

std::shared_ptr<zenkit::WayNet> translateWayNet(g3::Pak& pak, const std::string& assetName) {
	auto net = std::make_shared<zenkit::WayNet>();
	const std::string entryName = assetName + "/waynet";
	const g3::PakEntry* e = pak.find(entryName.c_str());
	if (e == nullptr || e->size < sizeof(g3::WayNetHeader)) return net;
	std::vector<uint8_t> blob(e->size);
	if (!pak.read(*e, blob.data())) return net;
	g3::WayNetHeader h {};
	std::memcpy(&h, blob.data(), sizeof(h));
	if (h.magic != g3::WAYNET_MAGIC || h.version != g3::WAYNET_VERSION) return net;
	const uint64_t atNodes = sizeof(g3::WayNetHeader);
	const uint64_t atEdges = atNodes + uint64_t(h.nodeCount) * sizeof(g3::WayNode);
	const uint64_t edgesBytes = (uint64_t(h.edgeCount) * 2u + 3u) & ~3ull;
	const uint64_t atFree = atEdges + edgesBytes;
	const uint64_t atNames = atFree + uint64_t(h.freeCount) * sizeof(g3::FreePoint);
	if (atNames + h.nameBytes != blob.size() || h.nameBytes > (1u << 24)) return net;
	if (h.nodeCount > 65534 || h.edgeCount >= (1u << 22) || h.freeCount >= 65535) return net;
	const g3::WayNode* nodes = reinterpret_cast<const g3::WayNode*>(blob.data() + atNodes);
	const uint16_t* edges = reinterpret_cast<const uint16_t*>(blob.data() + atEdges);
	const g3::FreePoint* freePts = reinterpret_cast<const g3::FreePoint*>(blob.data() + atFree);
	const char* names = reinterpret_cast<const char*>(blob.data() + atNames);

	std::vector<std::shared_ptr<zenkit::WayPoint>> waypoints(size_t(h.nodeCount));
	for (uint32_t i = 0; i < h.nodeCount; ++i) {
		const g3::WayNode& n = nodes[i];
		auto p = std::make_shared<zenkit::WayPoint>();
		p->name = readCString(names, h.nameBytes, n.name);
		p->water_depth = 0;
		p->under_water = false;
		p->position = zenkit::Vec3 {n.pos[0], n.pos[1], n.pos[2]};
		p->direction = yawDirection(n.yaw);
		p->free_point = false;
		waypoints[i] = p;
		net->points.push_back(p);
	}
	for (uint32_t i = 0; i < h.freeCount; ++i) {
		const g3::FreePoint& f = freePts[i];
		auto p = std::make_shared<zenkit::WayPoint>();
		p->name = readCString(names, h.nameBytes, f.name);
		p->water_depth = 0;
		p->under_water = false;
		p->position = zenkit::Vec3 {f.pos[0], f.pos[1], f.pos[2]};
		p->direction = yawDirection(f.yaw);
		p->free_point = true;
		net->points.push_back(p);
	}
	for (uint32_t i = 0; i < h.nodeCount; ++i) {
		const g3::WayNode& n = nodes[i];
		if (n.firstEdge > h.edgeCount || n.edgeCount > h.edgeCount - n.firstEdge) continue;
		for (uint32_t k = 0; k < n.edgeCount; ++k) {
			const uint32_t j = edges[n.firstEdge + k];
			if (j >= h.nodeCount || i >= j) continue; // each connection is stored from both ends
			net->edges.emplace_back(waypoints[i], waypoints[j]);
		}
	}
	return net;
}

void collectScriptNames(g3::Pak& pak, std::unordered_map<uint32_t, std::string>& names) {
	const g3::PakEntry* e = pak.find("script/gothic");
	if (e == nullptr || e->type != g3::ASSET_SCRIPT || e->size < sizeof(g3::ScriptHeader)) return;
	std::vector<uint8_t> blob(e->size);
	if (!pak.read(*e, blob.data())) return;
	g3::ScriptHeader h {};
	std::memcpy(&h, blob.data(), sizeof(h));
	if (h.magic != g3::SCRIPT_MAGIC || h.symbolCount == 0 || h.reserved[1] == 0 ||
	    uint64_t(h.reserved[0]) + h.reserved[1] > h.stringBytes)
		return;
	const uint64_t atSymbols = sizeof(g3::ScriptHeader);
	const uint64_t atData = atSymbols + uint64_t(h.symbolCount) * sizeof(g3::ScriptSymbol) +
	                        uint64_t(h.functionCount) * sizeof(g3::ScriptFunction) +
	                        uint64_t(h.stateCount) * sizeof(g3::ScriptState) +
	                        uint64_t(h.loopCount) * sizeof(g3::ScriptLoop);
	const uint64_t atStrings = atData + uint64_t(h.dataCount) * 4u + uint64_t(h.stringCount) * 4u;
	if (atStrings + h.stringBytes > blob.size()) return;
	const uint8_t* namesBase = blob.data() + atStrings + h.reserved[0];
	const size_t namesBytes = h.reserved[1];
	size_t at = 0;
	for (uint64_t i = 0; i < h.symbolCount; ++i) {
		size_t end = at;
		while (end < namesBytes && namesBase[end] != 0) ++end;
		if (end >= namesBytes) return;
		g3::ScriptSymbol s {};
		std::memcpy(&s, blob.data() + atSymbols + i * sizeof(g3::ScriptSymbol), sizeof(s));
		if (s.nameHash != 0 && end > at)
			names.emplace(s.nameHash, std::string(reinterpret_cast<const char*>(namesBase + at), end - at));
		at = end + 1;
	}
}

std::string resolveName(const std::unordered_map<uint32_t, std::string>& names, uint32_t hash) {
	if (hash == 0) return {};
	const auto it = names.find(hash);
	return it == names.end() ? std::string() : it->second;
}

void setYawRotation(zenkit::VirtualObject& v, float yaw) {
	const float s = std::sin(yaw), c = std::cos(yaw);
	v.rotation.columns[0] = zenkit::Vec3 {c, 0, -s};
	v.rotation.columns[1] = zenkit::Vec3 {0, 1, 0};
	v.rotation.columns[2] = zenkit::Vec3 {s, 0, c};
}

void setQuatRotation(zenkit::VirtualObject& v, const float q[4]) {
	float x = q[0], y = q[1], z = q[2], w = q[3];
	const float len = std::sqrt(x * x + y * y + z * z + w * w);
	if (len > 1e-12f) {
		x /= len; y /= len; z /= len; w /= len;
	} else {
		x = y = z = 0; w = 1;
	}
	const float xx = x * x, yy = y * y, zz = z * z, xy = x * y, xz = x * z, yz = y * z, wx = w * x, wy = w * y, wz = w * z;
	v.rotation.columns[0] = zenkit::Vec3 {1 - 2 * (yy + zz), 2 * (xy + wz), 2 * (xz - wy)};
	v.rotation.columns[1] = zenkit::Vec3 {2 * (xy - wz), 1 - 2 * (xx + zz), 2 * (yz + wx)};
	v.rotation.columns[2] = zenkit::Vec3 {2 * (xz + wy), 2 * (yz - wx), 1 - 2 * (xx + yy)};
}

void attachPlaceholderVisual(zenkit::VirtualObject& v) {
	v.visual = std::make_shared<zenkit::VisualMesh>();
	v.visual->type = zenkit::VisualType::MESH;
	v.visual->name.clear();
	v.show_visual = false;
}

bool isBedScheme(const std::string& scheme) {
	return scheme.find("BED") != std::string::npos || scheme.find("BETT") != std::string::npos;
}

void setTriggerState(zenkit::VTrigger& tr, const g3::WorldTrigger& wt) {
	const bool start = (wt.flags & g3::TRGF_START_ENABLED) != 0;
	const bool send = (wt.flags & g3::TRGF_SEND_UNTRIGGER) != 0;
	const bool reactTrigger = (wt.flags & g3::TRGF_REACT_TRIGGER) != 0;
	const bool reactTouch = (wt.flags & g3::TRGF_REACT_TOUCH) != 0;
	const bool respondPc = (wt.flags & g3::TRGF_RESPOND_PC) != 0;
	const bool respondNpc = (wt.flags & g3::TRGF_RESPOND_NPC) != 0;
	tr.flags = uint8_t((start ? 1u : 0u) | (send ? 4u : 0u));
	tr.filter_flags = uint8_t((reactTrigger ? 1u : 0u) | (reactTouch ? 2u : 0u) | (respondPc ? 16u : 0u) | (respondNpc ? 32u : 0u));
	tr.start_enabled = start;
	tr.send_untrigger = send;
	tr.react_to_on_trigger = reactTrigger;
	tr.react_to_on_touch = reactTouch;
	tr.react_to_on_damage = false;
	tr.respond_to_object = false;
	tr.respond_to_pc = respondPc;
	tr.respond_to_npc = respondNpc;
	tr.max_activation_count = wt.maxActivations;
	tr.retrigger_delay_sec = wt.retriggerDelay;
	tr.fire_delay_sec = wt.fireDelay;
	tr.damage_threshold = 0;
}

bool addItemVobs(g3::Pak& pak, const std::string& assetName, const std::unordered_map<uint32_t, std::string>& scriptNames,
                 std::vector<std::shared_ptr<zenkit::VirtualObject>>& vobs, std::string* error) {
	const std::string entry = assetName + "/items";
	const g3::PakEntry* e = pak.find(entry.c_str());
	if (e == nullptr) return true;
	if (e->size < sizeof(g3::ItemsHeader)) {
		if (error) *error = "items table is cut short";
		return false;
	}
	std::vector<uint8_t> blob(e->size);
	if (!pak.read(*e, blob.data())) return false;
	g3::ItemsHeader h {};
	std::memcpy(&h, blob.data(), sizeof(h));
	if (h.magic != g3::ITEMS_MAGIC || h.version != g3::ITEMS_VERSION ||
	    blob.size() != sizeof(g3::ItemsHeader) + size_t(h.count) * sizeof(g3::WorldItem)) {
		if (error) *error = "items table is malformed";
		return false;
	}
	for (uint32_t i = 0; i < h.count; ++i) {
		g3::WorldItem it {};
		std::memcpy(&it, blob.data() + sizeof(g3::ItemsHeader) + size_t(i) * sizeof(g3::WorldItem), sizeof(it));
		const std::string inst = resolveName(scriptNames, it.instance);
		if (inst.empty()) continue;
		auto v = std::make_shared<zenkit::VItem>();
		v->type = zenkit::VirtualObjectType::oCItem;
		v->instance = inst;
		v->position = zenkit::Vec3 {it.pos[0], it.pos[1], it.pos[2]};
		setQuatRotation(*v, it.rot);
		v->s_amount = it.amount;
		vobs.push_back(std::move(v));
	}
	return true;
}

bool addMobVobs(g3::Pak& pak, const std::string& assetName, const std::unordered_map<uint32_t, std::string>& scriptNames,
                std::vector<std::shared_ptr<zenkit::VirtualObject>>& vobs, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	const std::string mobsEntry = assetName + "/mobs";
	const g3::PakEntry* me = pak.find(mobsEntry.c_str());
	if (me == nullptr) return true;
	if (me->size < sizeof(g3::MobsHeader)) return fail("mobs table is cut short");
	std::vector<uint8_t> mobBlob(me->size);
	if (!pak.read(*me, mobBlob.data())) return fail("cannot read mobs table");
	g3::MobsHeader mh {};
	std::memcpy(&mh, mobBlob.data(), sizeof(mh));
	const uint64_t mobsSize = uint64_t(sizeof(g3::MobsHeader)) + uint64_t(mh.mobCount) * sizeof(g3::WorldMob) +
	                          uint64_t(mh.slotCount) * sizeof(g3::MobSlot) + mh.nameBytes;
	if (mh.magic != g3::MOBS_MAGIC || mh.version != g3::MOBS_VERSION || mobBlob.size() != mobsSize)
		return fail("mobs table is malformed");
	const uint8_t* mobPtr = mobBlob.data() + sizeof(g3::MobsHeader);
	const uint8_t* slotPtr = mobPtr + size_t(mh.mobCount) * sizeof(g3::WorldMob);
	const char* mobNames = reinterpret_cast<const char*>(slotPtr + size_t(mh.slotCount) * sizeof(g3::MobSlot));

	std::vector<g3::WorldMobInfo> infos;
	const char* infoNames = nullptr;
	uint32_t infoNameBytes = 0;
	std::vector<uint8_t> infoBlob;
	{
		const std::string entry = assetName + "/mobinfo";
		if (const g3::PakEntry* ie = pak.find(entry.c_str())) {
			if (ie->size < sizeof(g3::MobInfoHeader)) return fail("mobinfo table is cut short");
			infoBlob.resize(ie->size);
			if (!pak.read(*ie, infoBlob.data())) return fail("cannot read mobinfo table");
			g3::MobInfoHeader ih {};
			std::memcpy(&ih, infoBlob.data(), sizeof(ih));
			if (ih.magic != g3::MOBINFO_MAGIC || ih.version != g3::MOBINFO_VERSION || ih.count != mh.mobCount ||
			    ih.nameBytes == 0 ||
			    sizeof(g3::MobInfoHeader) + size_t(ih.count) * sizeof(g3::WorldMobInfo) + ih.nameBytes != infoBlob.size())
				return fail("mobinfo table is malformed");
			infos.resize(ih.count);
			if (ih.count)
				std::memcpy(infos.data(), infoBlob.data() + sizeof(g3::MobInfoHeader),
				            size_t(ih.count) * sizeof(g3::WorldMobInfo));
			infoNames = reinterpret_cast<const char*>(infoBlob.data() + sizeof(g3::MobInfoHeader) +
			                                          size_t(ih.count) * sizeof(g3::WorldMobInfo));
			infoNameBytes = ih.nameBytes;
		}
	}

	std::vector<g3::WorldChest> chests;
	const char* chestNames = nullptr;
	uint32_t chestNameBytes = 0;
	std::vector<uint8_t> chestBlob;
	{
		const std::string entry = assetName + "/chests";
		if (const g3::PakEntry* ce = pak.find(entry.c_str())) {
			if (ce->size < sizeof(g3::ChestsHeader)) return fail("chests table is cut short");
			chestBlob.resize(ce->size);
			if (!pak.read(*ce, chestBlob.data())) return fail("cannot read chests table");
			g3::ChestsHeader ch {};
			std::memcpy(&ch, chestBlob.data(), sizeof(ch));
			if (ch.magic != g3::CHESTS_MAGIC || ch.version != g3::CHESTS_VERSION ||
			    sizeof(g3::ChestsHeader) + size_t(ch.count) * sizeof(g3::WorldChest) + ch.nameBytes != chestBlob.size())
				return fail("chests table is malformed");
			chests.resize(ch.count);
			if (ch.count)
				std::memcpy(chests.data(), chestBlob.data() + sizeof(g3::ChestsHeader), size_t(ch.count) * sizeof(g3::WorldChest));
			chestNames = reinterpret_cast<const char*>(chestBlob.data() + sizeof(g3::ChestsHeader) +
			                                           size_t(ch.count) * sizeof(g3::WorldChest));
			chestNameBytes = ch.nameBytes;
		}
	}

	for (uint32_t i = 0; i < mh.mobCount; ++i) {
		g3::WorldMob mob {};
		std::memcpy(&mob, mobPtr + size_t(i) * sizeof(g3::WorldMob), sizeof(mob));
		const std::string scheme = readCString(mobNames, mh.nameBytes, mob.scheme);
		const g3::WorldMobInfo* info = i < infos.size() ? &infos[i] : nullptr;
		uint8_t kind = info ? info->kind : uint8_t(g3::MOBKIND_INTER);
		if (kind == g3::MOBKIND_DOOR && isBedScheme(scheme)) kind = g3::MOBKIND_BED;
		const g3::WorldChest* chest = nullptr;
		for (const g3::WorldChest& c : chests)
			if (c.mob == i) { chest = &c; break; }

		std::shared_ptr<zenkit::VMovableObject> v;
		switch (kind) {
		case g3::MOBKIND_BED: {
			auto p = std::make_shared<zenkit::VBed>();
			p->type = zenkit::VirtualObjectType::oCMobBed;
			v = p;
			break;
		}
		case g3::MOBKIND_FIRE: {
			auto p = std::make_shared<zenkit::VFire>();
			p->type = zenkit::VirtualObjectType::oCMobFire;
			v = p;
			break;
		}
		case g3::MOBKIND_SWITCH: {
			auto p = std::make_shared<zenkit::VSwitch>();
			p->type = zenkit::VirtualObjectType::oCMobSwitch;
			v = p;
			break;
		}
		case g3::MOBKIND_WHEEL: {
			auto p = std::make_shared<zenkit::VWheel>();
			p->type = zenkit::VirtualObjectType::oCMobWheel;
			v = p;
			break;
		}
		case g3::MOBKIND_CONTAINER: {
			auto p = std::make_shared<zenkit::VContainer>();
			p->type = zenkit::VirtualObjectType::oCMobContainer;
			v = p;
			break;
		}
		case g3::MOBKIND_DOOR: {
			auto p = std::make_shared<zenkit::VDoor>();
			p->type = zenkit::VirtualObjectType::oCMobDoor;
			v = p;
			break;
		}
		default: {
			auto p = std::make_shared<zenkit::VInteractiveObject>();
			p->type = zenkit::VirtualObjectType::oCMobInter;
			v = p;
			break;
		}
		}

		v->position = zenkit::Vec3 {mob.pos[0], mob.pos[1], mob.pos[2]};
		setYawRotation(*v, mob.yaw);
		float lo[3] = {mob.pos[0], mob.pos[1], mob.pos[2]};
		float hi[3] = {mob.pos[0], mob.pos[1], mob.pos[2]};
		if (mob.firstSlot <= mh.slotCount && mob.slotCount <= mh.slotCount - mob.firstSlot) {
			for (uint32_t k = 0; k < mob.slotCount; ++k) {
				g3::MobSlot slot {};
				std::memcpy(&slot, slotPtr + size_t(mob.firstSlot + k) * sizeof(g3::MobSlot), sizeof(slot));
				for (int a = 0; a < 3; ++a) {
					lo[a] = std::min(lo[a], slot.pos[a]);
					hi[a] = std::max(hi[a], slot.pos[a]);
				}
			}
		}
		v->bbox.min = zenkit::Vec3 {lo[0] - 25.0f, lo[1], lo[2] - 25.0f};
		v->bbox.max = zenkit::Vec3 {hi[0] + 25.0f, hi[1] + 160.0f, hi[2] + 25.0f};
		attachPlaceholderVisual(*v);
		v->vob_name = resolveName(scriptNames, chest ? chest->name : 0);
		if (info) {
			v->name = infoNames ? readCString(infoNames, infoNameBytes, info->focus) : std::string();
			v->owner = infoNames ? readCString(infoNames, infoNameBytes, info->owner) : std::string();
			v->owner_guild = infoNames ? readCString(infoNames, infoNameBytes, info->ownerGuild) : std::string();
		} else {
			v->name = scheme;
		}

		zenkit::VInteractiveObject& inter = static_cast<zenkit::VInteractiveObject&>(*v);
		inter.state_count = mob.states;
		if (info && infoNames) {
			inter.target = readCString(infoNames, infoNameBytes, info->target);
			inter.item = readCString(infoNames, infoNameBytes, info->useItem);
			inter.condition_function = readCString(infoNames, infoNameBytes, info->condition);
			inter.on_state_change_function = readCString(infoNames, infoNameBytes, info->onState);
			inter.rewind = info->rewind != 0;
		}
		if (kind == g3::MOBKIND_CONTAINER) {
			zenkit::VContainer& cont = static_cast<zenkit::VContainer&>(*v);
			if (chest != nullptr) {
				cont.locked = (chest->flags & g3::CHEST_LOCKED) != 0;
				cont.key = resolveName(scriptNames, chest->key);
				cont.pick_string = chestNames ? readCString(chestNames, chestNameBytes, chest->pick) : std::string();
				cont.contents = chestNames ? readCString(chestNames, chestNameBytes, chest->contents) : std::string();
				if (cont.vob_name.empty()) cont.vob_name = resolveName(scriptNames, chest->name);
			}
		}
		vobs.push_back(std::move(v));
	}
	return true;
}

bool addTriggerVobs(g3::Pak& pak, const std::string& assetName,
                    std::vector<std::shared_ptr<zenkit::VirtualObject>>& vobs, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	const std::string entry = assetName + "/triggers";
	const g3::PakEntry* e = pak.find(entry.c_str());
	if (e == nullptr) return true;
	if (e->size < sizeof(g3::TriggersHeader)) return fail("triggers table is cut short");
	std::vector<uint8_t> blob(e->size);
	if (!pak.read(*e, blob.data())) return fail("cannot read triggers table");
	g3::TriggersHeader h {};
	std::memcpy(&h, blob.data(), sizeof(h));
	const uint64_t collTris = h.version >= 2 ? h.collisionTris : 0;
	const uint64_t expect = uint64_t(sizeof(g3::TriggersHeader)) + uint64_t(h.count) * sizeof(g3::WorldTrigger) +
	                        uint64_t(h.keyCount) * sizeof(g3::MoverKey) + uint64_t(h.targetCount) * sizeof(g3::TriggerTarget) +
	                        collTris * 9u * 4u + h.nameBytes;
	if (h.magic != g3::TRIGGERS_MAGIC || (h.version != 1 && h.version != 2) || blob.size() != expect)
		return fail("triggers table is malformed");
	const uint8_t* trigPtr = blob.data() + sizeof(g3::TriggersHeader);
	const uint8_t* keyPtr = trigPtr + size_t(h.count) * sizeof(g3::WorldTrigger);
	const uint8_t* targetPtr = keyPtr + size_t(h.keyCount) * sizeof(g3::MoverKey);
	const char* names = reinterpret_cast<const char*>(targetPtr + size_t(h.targetCount) * sizeof(g3::TriggerTarget) +
	                                                  collTris * 36u);
	auto nameOf = [&](uint32_t off) { return readCString(names, h.nameBytes, off); };

	for (uint32_t i = 0; i < h.count; ++i) {
		g3::WorldTrigger wt {};
		std::memcpy(&wt, trigPtr + size_t(i) * sizeof(g3::WorldTrigger), sizeof(wt));
		const std::string name = nameOf(wt.name);
		const std::string target = nameOf(wt.target);
		const std::string visual = nameOf(wt.visual);
		auto setBox = [&](zenkit::VirtualObject& v, bool centerPos) {
			v.bbox.min = zenkit::Vec3 {wt.bbMin[0], wt.bbMin[1], wt.bbMin[2]};
			v.bbox.max = zenkit::Vec3 {wt.bbMax[0], wt.bbMax[1], wt.bbMax[2]};
			if (centerPos)
				v.position = zenkit::Vec3 {(wt.bbMin[0] + wt.bbMax[0]) * 0.5f, (wt.bbMin[1] + wt.bbMax[1]) * 0.5f,
				                           (wt.bbMin[2] + wt.bbMax[2]) * 0.5f};
		};
		switch (wt.kind) {
		case g3::TRG_WORLDSTART: {
			auto v = std::make_shared<zenkit::VTriggerWorldStart>();
			v->type = zenkit::VirtualObjectType::zCTriggerWorldStart;
			v->vob_name = name;
			v->target = target;
			v->fire_once = (wt.flags & g3::TRGF_FIRE_ONCE) != 0;
			setBox(*v, true);
			attachPlaceholderVisual(*v);
			vobs.push_back(std::move(v));
			break;
		}
		case g3::TRG_SCRIPT: {
			auto v = std::make_shared<zenkit::VTriggerScript>();
			v->type = zenkit::VirtualObjectType::oCTriggerScript;
			v->vob_name = name;
			setTriggerState(*v, wt);
			v->function = target;
			v->target.clear();
			setBox(*v, true);
			attachPlaceholderVisual(*v);
			vobs.push_back(std::move(v));
			break;
		}
		case g3::TRG_LIST: {
			auto v = std::make_shared<zenkit::VTriggerList>();
			v->type = zenkit::VirtualObjectType::zCTriggerList;
			v->vob_name = name;
			setTriggerState(*v, wt);
			static_cast<zenkit::VTrigger&>(*v).target = target;
			v->mode = wt.behavior <= 2 ? static_cast<zenkit::TriggerBatchMode>(wt.behavior) : zenkit::TriggerBatchMode::ALL;
			if (wt.first <= h.targetCount && wt.count <= h.targetCount - wt.first) {
				for (uint32_t k = 0; k < wt.count; ++k) {
					g3::TriggerTarget tt {};
					std::memcpy(&tt, targetPtr + size_t(wt.first + k) * sizeof(g3::TriggerTarget), sizeof(tt));
					v->targets.push_back(zenkit::VTriggerList::Target {nameOf(tt.name), tt.delay});
				}
			}
			setBox(*v, true);
			attachPlaceholderVisual(*v);
			vobs.push_back(std::move(v));
			break;
		}
		case g3::TRG_TRIGGER: {
			auto v = std::make_shared<zenkit::VTrigger>();
			v->type = zenkit::VirtualObjectType::zCTrigger;
			v->vob_name = name;
			setTriggerState(*v, wt);
			v->target = target;
			setBox(*v, true);
			attachPlaceholderVisual(*v);
			vobs.push_back(std::move(v));
			break;
		}
		case g3::TRG_MOVER: {
			auto v = std::make_shared<zenkit::VMover>();
			v->type = zenkit::VirtualObjectType::zCMover;
			v->vob_name = name;
			setTriggerState(*v, wt);
			v->target = target;
			v->behavior = wt.behavior <= 4 ? static_cast<zenkit::MoverBehavior>(wt.behavior) : zenkit::MoverBehavior::TOGGLE;
			v->stay_open_time_sec = wt.stayOpen;
			v->locked = false;
			v->auto_link = false;
			v->auto_rotate = (wt.flags & g3::TRGF_AUTO_ROTATE) != 0;
			v->speed = wt.speed;
			v->lerp_mode = wt.lerp ? zenkit::MoverLerpType::LINEAR : zenkit::MoverLerpType::CURVE;
			v->speed_mode = static_cast<zenkit::MoverSpeedType>(std::min<uint8_t>(wt.speedMode, 6));
			v->sfx_open_start = nameOf(wt.sfx[0]);
			v->sfx_open_end = nameOf(wt.sfx[1]);
			v->sfx_close_start = nameOf(wt.sfx[2]);
			v->sfx_close_end = nameOf(wt.sfx[3]);
			v->sfx_transitioning = nameOf(wt.sfx[4]);
			if (wt.first <= h.keyCount && wt.count <= h.keyCount - wt.first) {
				for (uint32_t k = 0; k < wt.count; ++k) {
					g3::MoverKey mk {};
					std::memcpy(&mk, keyPtr + size_t(wt.first + k) * sizeof(g3::MoverKey), sizeof(mk));
					zenkit::AnimationSample sample {};
					sample.position = zenkit::Vec3 {mk.pos[0], mk.pos[1], mk.pos[2]};
					sample.rotation = zenkit::Quat {mk.rot[3], mk.rot[0], mk.rot[1], mk.rot[2]};
					v->keyframes.push_back(sample);
				}
			}
			if (!v->keyframes.empty()) {
				v->position = v->keyframes[0].position;
				const zenkit::Quat& q = v->keyframes[0].rotation;
				const float rot[4] = {q.x, q.y, q.z, q.w};
				setQuatRotation(*v, rot);
			} else {
				setBox(*v, true);
			}
			setBox(*v, false);
			if (!visual.empty()) {
				v->visual = std::make_shared<zenkit::VisualMesh>();
				v->visual->type = zenkit::VisualType::MESH;
				v->visual->name = visual + ".3DS";
				v->show_visual = true;
			} else {
				attachPlaceholderVisual(*v);
			}
			vobs.push_back(std::move(v));
			break;
		}
		case g3::TRG_DOOR: {
			auto v = std::make_shared<zenkit::VDoor>();
			v->type = zenkit::VirtualObjectType::oCMobDoor;
			v->vob_name = name;
			attachPlaceholderVisual(*v);
			v->locked = (wt.flags & g3::TRGF_LOCKED) != 0;
			v->key = target;
			v->pick_string = nameOf(wt.sfx[0]);
			v->target.clear();
			v->name = "DOOR";
			if (wt.first < h.keyCount) {
				g3::MoverKey mk {};
				std::memcpy(&mk, keyPtr + size_t(wt.first) * sizeof(g3::MoverKey), sizeof(mk));
				v->position = zenkit::Vec3 {mk.pos[0], mk.pos[1], mk.pos[2]};
				const float rot[4] = {mk.rot[0], mk.rot[1], mk.rot[2], mk.rot[3]};
				setQuatRotation(*v, rot);
			} else {
				setBox(*v, true);
			}
			setBox(*v, false);
			if (!visual.empty()) {
				v->visual->name = visual + ".3DS";
				v->show_visual = true;
			}
			vobs.push_back(std::move(v));
			break;
		}
		default:
			break; // camera flights and unknown kinds are left for the next step
		}
	}
	return true;
}

bool translateWorld(g3::Pak& pak, const g3::PakEntry& worldEntry, std::vector<uint8_t>& zenOut,
                    std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	const char* rawEntryName = pak.name(worldEntry);
	if (rawEntryName == nullptr) return fail("world entry has no name");
	const std::string assetName(rawEntryName);
	const std::string worldName = upperBaseName(assetName);
	std::vector<uint8_t> blob(worldEntry.size);
	if (!pak.read(worldEntry, blob.data())) return fail("cannot read world blob");
	if (blob.size() < sizeof(g3::WorldHeader)) return fail("world blob is cut short");
	g3::WorldHeader h {};
	std::memcpy(&h, blob.data(), sizeof(h));
	if (h.magic != g3::WORLD_MAGIC || h.version != g3::WORLD_VERSION) return fail("not a G3WD v4 world");
	if (h.materialCount > 65535 || h.chunkCount > (1u << 20) || h.textureCount > (1u << 20))
		return fail("world table counts are unreasonable");
	if (uint64_t(g3::worldBlobSize(h)) != blob.size()) return fail("world blob size does not match its header");
	const uint8_t* p = blob.data() + sizeof(g3::WorldHeader);
	const g3::WorldMaterial* materials = reinterpret_cast<const g3::WorldMaterial*>(p);
	p += size_t(h.materialCount) * sizeof(g3::WorldMaterial);
	std::vector<uint32_t> texHashes(size_t(h.textureCount));
	if (h.textureCount) std::memcpy(texHashes.data(), p, size_t(h.textureCount) * sizeof(uint32_t));
	p += size_t(h.textureCount) * sizeof(uint32_t);
	p += size_t(h.portalCount) * sizeof(g3::WorldPortal);
	p += size_t(h.ladderCount) * sizeof(g3::WorldLadder);
	const g3::ChunkInfo* chunks = reinterpret_cast<const g3::ChunkInfo*>(p);

	zenkit::Mesh mesh;
	mesh.name = worldName;
	mesh.bbox.min = zenkit::Vec3 {h.bbMin[0], h.bbMin[1], h.bbMin[2]};
	mesh.bbox.max = zenkit::Vec3 {h.bbMax[0], h.bbMax[1], h.bbMax[2]};
	mesh.obb.center = zenkit::Vec3 {(h.bbMin[0] + h.bbMax[0]) * 0.5f, (h.bbMin[1] + h.bbMax[1]) * 0.5f,
	                                (h.bbMin[2] + h.bbMax[2]) * 0.5f};
	mesh.obb.axes[0] = zenkit::Vec3 {1, 0, 0};
	mesh.obb.axes[1] = zenkit::Vec3 {0, 1, 0};
	mesh.obb.axes[2] = zenkit::Vec3 {0, 0, 1};
	mesh.obb.half_width = zenkit::Vec3 {std::max(0.01f, (h.bbMax[0] - h.bbMin[0]) * 0.5f),
	                                    std::max(0.01f, (h.bbMax[1] - h.bbMin[1]) * 0.5f),
	                                    std::max(0.01f, (h.bbMax[2] - h.bbMin[2]) * 0.5f)};

	mesh.materials.reserve(h.materialCount);
	for (uint32_t i = 0; i < h.materialCount; ++i)
		mesh.materials.push_back(makeMaterial(pak, materials[i], texHashes, i));

	const uint64_t reserveTris = std::min<uint64_t>(h.triangleCount, 4'000'000ull);
	mesh.geometry.reserve(size_t(reserveTris));
	mesh.polygon_vertex_indices.reserve(size_t(reserveTris * 3));
	mesh.polygon_feature_indices.reserve(size_t(reserveTris * 3));

	for (uint32_t ci = 0; ci < h.chunkCount; ++ci) {
		const g3::ChunkInfo& info = chunks[ci];
		const g3::PakEntry* ce = pak.find(info.entryHash);
		if (ce == nullptr || ce->type != g3::ASSET_CHUNK) return fail("missing chunk entry");
		if (ce->size != info.size || ce->size < sizeof(g3::ChunkHeader)) return fail("chunk size mismatch");
		std::vector<uint8_t> cblob(ce->size);
		if (!pak.read(*ce, cblob.data())) return fail("cannot read chunk blob");
		g3::ChunkHeader ch {};
		std::memcpy(&ch, cblob.data(), sizeof(ch));
		if (ch.magic != g3::CHUNK_MAGIC || ch.vertexCount != info.vertexCount || ch.indexCount != info.indexCount ||
		    ch.batchCount != info.batchCount || ch.indexCount % 3 != 0 ||
		    cblob.size() != g3::chunkBlobSize(ch.batchCount, ch.vertexCount, ch.indexCount))
			return fail("chunk blob is malformed");
		const g3::ChunkBatch* batches = reinterpret_cast<const g3::ChunkBatch*>(cblob.data() + sizeof(g3::ChunkHeader));
		const g3::WorldVertex* verts = reinterpret_cast<const g3::WorldVertex*>(batches + ch.batchCount);
		const uint16_t* indices = reinterpret_cast<const uint16_t*>(verts + ch.vertexCount);
		for (uint32_t b = 0; b < ch.batchCount; ++b) {
			if (batches[b].material >= h.materialCount) return fail("chunk batch material is out of range");
			if (batches[b].firstIndex > ch.indexCount || batches[b].indexCount > ch.indexCount - batches[b].firstIndex)
				return fail("chunk batch index range is out of range");
		}
		for (uint32_t i = 0; i < ch.indexCount; ++i)
			if (indices[i] >= ch.vertexCount) return fail("chunk index is out of range");

		const uint32_t base = uint32_t(mesh.vertices.size());
		mesh.vertices.reserve(size_t(base) + ch.vertexCount);
		mesh.features.reserve(size_t(base) + ch.vertexCount);
		for (uint32_t i = 0; i < ch.vertexCount; ++i) {
			const g3::WorldVertex& v = verts[i];
			zenkit::Vec3 pos {ch.origin[0] + float(v.x) * ch.posScale, ch.origin[1] + float(v.y) * ch.posScale,
			                  ch.origin[2] + float(v.z) * ch.posScale};
			mesh.vertices.push_back(pos);
			zenkit::VertexFeature feat {};
			feat.texture = zenkit::Vec2 {float(v.u) * ch.uvScale, float(v.v) * ch.uvScale};
			feat.light = (uint32_t(v.a) << 24) | (uint32_t(v.r) << 16) | (uint32_t(v.g) << 8) | uint32_t(v.b);
			feat.normal = zenkit::Vec3 {0, 0, 0};
			mesh.features.push_back(feat);
		}

		for (uint32_t b = 0; b < ch.batchCount; ++b) {
			const g3::ChunkBatch& batch = batches[b];
			for (uint32_t t = 0; t < batch.indexCount; t += 3) {
				const uint32_t i0 = indices[batch.firstIndex + t + 0];
				const uint32_t i1 = indices[batch.firstIndex + t + 1];
				const uint32_t i2 = indices[batch.firstIndex + t + 2];
				const zenkit::Vec3& p0 = mesh.vertices[base + i0];
				const zenkit::Vec3& p1 = mesh.vertices[base + i1];
				const zenkit::Vec3& p2 = mesh.vertices[base + i2];
				const float ax = p1.x - p0.x, ay = p1.y - p0.y, az = p1.z - p0.z;
				const float bx = p2.x - p0.x, by = p2.y - p0.y, bz = p2.z - p0.z;
				// Left-handed front-face normal used by the ZenGin world format.
				float nx = -(ay * bz - az * by);
				float ny = -(az * bx - ax * bz);
				float nz = -(ax * by - ay * bx);
				const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
				if (len > 1e-12f) {
					nx /= len; ny /= len; nz /= len;
					auto acc = [&](uint32_t local) {
						zenkit::VertexFeature& f = mesh.features[base + local];
						f.normal.x += nx * len;
						f.normal.y += ny * len;
						f.normal.z += nz * len;
					};
					acc(i0); acc(i1); acc(i2);
				}
				zenkit::Polygon poly {};
				poly.material = batch.material;
				poly.lightmap = -1;
				poly.flags.is_outdoor = (h.flags & g3::WORLDF_INDOOR) ? 0 : 1;
				poly.index_count = 3;
				poly.index_offset = mesh.polygon_vertex_indices.size();
				poly.plane_normal = zenkit::Vec3 {len > 1e-12f ? -(ay * bz - az * by) / len : 0.0f,
				                                  len > 1e-12f ? -(az * bx - ax * bz) / len : 0.0f,
				                                  len > 1e-12f ? -(ax * by - ay * bx) / len : 0.0f};
				poly.plane_distance = poly.plane_normal.x * p0.x + poly.plane_normal.y * p0.y + poly.plane_normal.z * p0.z;
				mesh.geometry.push_back(poly);
				mesh.polygon_vertex_indices.push_back(base + i0);
				mesh.polygon_vertex_indices.push_back(base + i1);
				mesh.polygon_vertex_indices.push_back(base + i2);
				mesh.polygon_feature_indices.push_back(base + i0);
				mesh.polygon_feature_indices.push_back(base + i1);
				mesh.polygon_feature_indices.push_back(base + i2);
			}
		}
	}

	for (zenkit::VertexFeature& f : mesh.features) {
		const float len = std::sqrt(f.normal.x * f.normal.x + f.normal.y * f.normal.y + f.normal.z * f.normal.z);
		if (len > 1e-12f) {
			f.normal.x /= len;
			f.normal.y /= len;
			f.normal.z /= len;
		} else {
			f.normal = zenkit::Vec3 {0, 1, 0};
		}
	}

	zenkit::World world;
	world.world_mesh = std::move(mesh);
	world.world_bsp_tree.mode = (h.flags & g3::WORLDF_INDOOR) ? zenkit::BspTreeType::INDOOR : zenkit::BspTreeType::OUTDOOR;
	world.world_bsp_tree.polygon_indices.resize(world.world_mesh.geometry.size());
	for (uint32_t i = 0; i < world.world_mesh.geometry.size(); ++i) world.world_bsp_tree.polygon_indices[i] = i;
	zenkit::BspNode leaf {};
	leaf.bbox.min = world.world_mesh.bbox.min;
	leaf.bbox.max = world.world_mesh.bbox.max;
	leaf.polygon_index = 0;
	leaf.polygon_count = uint32_t(world.world_mesh.geometry.size());
	world.world_bsp_tree.nodes.push_back(leaf);
	world.world_bsp_tree.leaf_node_indices.push_back(0);
	world.world_bsp_tree.light_points.push_back(zenkit::Vec3 {h.spawnPos[0], h.spawnPos[1], h.spawnPos[2]});
	world.way_net = translateWayNet(pak, assetName);
	{
		std::unordered_map<uint32_t, std::string> scriptNames;
		collectScriptNames(pak, scriptNames);
		std::string objErr;
		if (!addItemVobs(pak, assetName, scriptNames, world.world_vobs, &objErr))
			return fail("cannot translate items: " + objErr);
		if (!addMobVobs(pak, assetName, scriptNames, world.world_vobs, &objErr))
			return fail("cannot translate mobs: " + objErr);
		if (!addTriggerVobs(pak, assetName, world.world_vobs, &objErr))
			return fail("cannot translate triggers: " + objErr);
	}

	try {
		std::vector<std::byte> bytes;
		auto w = zenkit::Write::to(&bytes);
		auto ar = zenkit::WriteArchive::to(w.get(), zenkit::ArchiveFormat::BINARY);
		ar->write_object("%", &world, zenkit::GameVersion::GOTHIC_1);
		ar->write_header();
		zenOut.assign(reinterpret_cast<const uint8_t*>(bytes.data()), reinterpret_cast<const uint8_t*>(bytes.data()) + bytes.size());
	} catch (const std::exception& ex) {
		return fail(std::string("ZenKit could not serialize the world: ") + ex.what());
	}
	return true;
}

} // namespace

bool materializeBakedWorlds(const char* pakPath, const std::string& destDir, PakVfsStats* stats, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	g3::Pak pak;
	if (pakPath == nullptr || !pak.open(pakPath)) return fail("cannot open data.pak as G3PK");
	std::error_code ec;
	const fs::path outDir = fs::path(destDir) / "_work" / "Data" / "Worlds";
	fs::create_directories(outDir, ec);
	if (ec) return fail("cannot create world VFS directory: " + ec.message());
	PakVfsStats st;
	for (uint32_t i = 0; i < pak.count(); ++i) {
		const g3::PakEntry& e = pak.entry(i);
		if (e.type != g3::ASSET_WORLD) continue;
		const char* rawName = pak.name(e);
		if (rawName == nullptr) continue;
		const std::string_view name(rawName);
		if (name.rfind("world/", 0) != 0) continue;
		const std::string base = upperBaseName(std::string(name));
		if (base.empty()) continue;
		std::vector<uint8_t> zen;
		std::string err;
		if (!translateWorld(pak, e, zen, &err))
			return fail(std::string("cannot translate ") + std::string(name) + ": " + err);
		const fs::path dst = outDir / (base + ".ZEN");
		std::ofstream out(dst, std::ios::binary | std::ios::trunc);
		if (!out) return fail("cannot create " + dst.string());
		out.write(reinterpret_cast<const char*>(zen.data()), std::streamsize(zen.size()));
		out.close();
		if (!out) return fail("cannot write " + dst.string());
		++st.entries;
		st.bytes += zen.size();
	}
	if (stats) *stats = st;
	return true;
}

} // namespace PortEngine
