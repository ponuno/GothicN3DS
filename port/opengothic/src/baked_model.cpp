// Baked G3MD/G3AN -> ZenGin assets for unmodified OpenGothic.
//
// Static "model/item.<visual>" entries become MultiResolutionMesh .MRM files.
// Animated character models become ModelHierarchy (.MDH), ModelMesh (.MDM),
// soft-skin data, MorphMesh heads (.MMB), text ModelScripts (.MDS) and
// ModelAnimation files (.MAN), materialized under the visual names the game
// scripts request (look names, hero names, creature forms, overlays).
#include "pak_vfs.h"
#include "g3ds/game.h"
#include "g3ds/math.h"
#include "g3ds/model.h"
#include "g3ds/pak.h"
#include "g3ds/world.h"

#include <zenkit/Archive.hh>
#include <zenkit/Material.hh>
#include <zenkit/ModelHierarchy.hh>
#include <zenkit/MultiResolutionMesh.hh>
#include <zenkit/SoftSkinMesh.hh>
#include <zenkit/Stream.hh>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace PortEngine {

namespace {

using g3::u16;
using g3::u32;

std::string upperStr(std::string s) {
	for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
	return s;
}

std::string baseName(std::string_view s) {
	const size_t slash = s.find_last_of("/\\");
	if (slash != std::string_view::npos) s = s.substr(slash + 1);
	return std::string(s);
}

std::string stemOf(std::string_view s) {
	std::string v = baseName(s);
	const size_t dot = v.rfind('.');
	if (dot != std::string::npos) v.resize(dot);
	return v;
}

std::string upperStem(std::string_view s) { return upperStr(stemOf(s)); }

std::string upperBaseName(std::string_view entryName) { return upperStr(baseName(entryName)); }

std::string ensureAsc(std::string s) {
	if (s.empty()) return s;
	if (s.find('.') == std::string::npos) s += ".ASC";
	return upperStr(s);
}

bool writeChunk(zenkit::Write* out, uint16_t type, const std::vector<std::byte>& payload) {
	out->write_ushort(type);
	out->write_uint(uint32_t(payload.size()));
	if (!payload.empty()) out->write(payload.data(), payload.size());
	return true;
}

bool writeFileBytes(const fs::path& path, const void* data, size_t size, std::string* error) {
	std::error_code ec;
	if (!path.parent_path().empty()) {
		fs::create_directories(path.parent_path(), ec);
		if (ec) {
			if (error) *error = "cannot create directory " + path.parent_path().string() + ": " + ec.message();
			return false;
		}
	}
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if (!out) {
		if (error) *error = "cannot create " + path.string();
		return false;
	}
	if (size) out.write(static_cast<const char*>(data), std::streamsize(size));
	out.close();
	if (!out) {
		if (error) *error = "cannot write " + path.string();
		return false;
	}
	return true;
}

bool writeFileString(const fs::path& path, const std::string& s, std::string* error) {
	return writeFileBytes(path, s.data(), s.size(), error);
}

bool readPakEntry(g3::Pak& pak, const g3::PakEntry& e, std::vector<uint8_t>& out, std::string* error,
                  const char* what = "pak entry") {
	out.resize(e.size);
	if (e.size && !pak.read(e, out.data())) {
		if (error) *error = std::string("cannot read ") + what;
		return false;
	}
	return true;
}

bool poolString(const uint8_t* pool, uint32_t bytes, uint32_t off, std::string& out) {
	if (off >= bytes) return false;
	size_t end = off;
	while (end < bytes && pool[end] != 0) ++end;
	if (end >= bytes) return false;
	out.assign(reinterpret_cast<const char*>(pool) + off, end - off);
	return true;
}

// Serializes the MRM section the way ZenKit's MultiResolutionMesh loader
// expects it (the pinned ZenKit writer stores element byte sizes where the
// reader expects counts, so the section is laid out here explicitly).
std::vector<std::byte> mrmSection(const zenkit::MultiResolutionMesh& mesh) {
	std::vector<std::byte> section;
	auto w = zenkit::Write::to(&section);
	w->write_ushort(0x305); // Gothic 1
	const auto sizeAt = w->tell();
	w->write_uint(0);
	const auto content = w->tell();
	auto here = [&] { return uint32_t(w->tell() - content); };

	const uint32_t positionsAt = here();
	for (const zenkit::Vec3& p : mesh.positions) w->write_vec3(p);
	const uint32_t normalsAt = here();

	struct Span {
		uint32_t offset, count;
	};
	std::vector<std::vector<Span>> spans;
	for (const zenkit::SubMesh& sub : mesh.sub_meshes) {
		std::vector<Span> sp;
		sp.push_back({here(), uint32_t(sub.triangles.size())});
		for (const zenkit::MeshTriangle& t : sub.triangles)
			for (uint16_t i : t.wedges) w->write_ushort(i);
		sp.push_back({here(), uint32_t(sub.wedges.size())});
		for (const zenkit::MeshWedge& wd : sub.wedges) {
			w->write_vec3(wd.normal);
			w->write_vec2(wd.texture);
			w->write_ushort(wd.index);
			w->write_ushort(0);
		}
		// colors, plane indices, planes, wedge map, vertex updates, triangle
		// edges, edges, edge scores: progressive-mesh data we do not need.
		for (int i = 0; i < 8; ++i) sp.push_back({here(), 0});
		spans.push_back(sp);
	}
	const auto end = w->tell();
	w->seek(static_cast<ssize_t>(sizeAt), zenkit::Whence::BEG);
	w->write_uint(uint32_t(end - content));
	w->seek(static_cast<ssize_t>(end), zenkit::Whence::BEG);

	w->write_ubyte(uint8_t(mesh.sub_meshes.size()));
	w->write_uint(positionsAt);
	w->write_uint(uint32_t(mesh.positions.size()));
	w->write_uint(normalsAt);
	w->write_uint(0);
	for (const auto& sp : spans)
		for (const Span& s : sp) {
			w->write_uint(s.offset);
			w->write_uint(s.count);
		}

	auto ar = zenkit::WriteArchive::to(w.get(), zenkit::ArchiveFormat::BINARY);
	for (const zenkit::SubMesh& sub : mesh.sub_meshes) {
		ar->write_string("", sub.mat.name);
		ar->write_object("%", &sub.mat, zenkit::GameVersion::GOTHIC_1);
	}
	ar->write_header();

	mesh.bbox.save(w.get());
	mesh.obbox.save(w.get());
	const char padding[16] = {};
	w->write(padding, sizeof(padding));
	return section;
}

// Canonical material texture name for an animated mesh.  The baker has
// already solved the texture variant (the actual DDS lives in the pak); the
// OpenGothic character renderer substitutes the V/C tags from the look
// parameters at load time.  Teeth and mouth are special-cased by OpenGothic
// on the exact name "HUM_TEETH_V0.TGA" / "HUM_MOUTH_V0.TGA".
std::string canonicalTextureName(g3::Pak& pak, uint32_t hash) {
	if (hash == 0) return {};
	const g3::PakEntry* te = pak.find(hash);
	if (te == nullptr || te->type != g3::ASSET_TEXTURE) return {};
	const char* raw = pak.name(*te);
	if (raw == nullptr) return {};
	std::string base = upperBaseName(raw);
	if (base.empty()) return {};
	if (base.rfind("HUM_TEETH", 0) == 0) return "HUM_TEETH_V0.TGA";
	if (base.rfind("HUM_MOUTH", 0) == 0) return "HUM_MOUTH_V0.TGA";
	for (size_t i = 0; i + 2 < base.size();) {
		if (base[i] == '_' && (base[i + 1] == 'V' || base[i + 1] == 'C') &&
		    std::isdigit(static_cast<unsigned char>(base[i + 2]))) {
			size_t j = i + 2;
			while (j < base.size() && std::isdigit(static_cast<unsigned char>(base[j]))) ++j;
			base.replace(i + 2, j - (i + 2), "0");
			i += 3;
		} else {
			++i;
		}
	}
	return base + ".DDS";
}

std::string textureNameForHash(g3::Pak& pak, uint32_t hash) {
	if (hash == 0) return {};
	const g3::PakEntry* te = pak.find(hash);
	if (te == nullptr || te->type != g3::ASSET_TEXTURE) return {};
	const char* raw = pak.name(*te);
	if (raw == nullptr) return {};
	const std::string base = upperBaseName(raw);
	if (base.empty()) return {};
	return base + ".DDS";
}

bool buildMrm(g3::Pak& pak, const g3::ModelHeader& h, const g3::WorldVertex* verts, const uint16_t* indices,
              const g3::ModelPart* parts, zenkit::MultiResolutionMesh& mrm, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	if (h.vertexCount == 0 || h.indexCount == 0 || h.partCount == 0) return fail("static model has no geometry");
	mrm.positions.reserve(h.vertexCount);
	for (uint32_t i = 0; i < h.vertexCount; ++i) {
		const g3::WorldVertex& v = verts[i];
		mrm.positions.push_back(zenkit::Vec3 {float(v.x) * h.posScale, float(v.y) * h.posScale, float(v.z) * h.posScale});
	}
	mrm.bbox.min = zenkit::Vec3 {h.bbMin[0], h.bbMin[1], h.bbMin[2]};
	mrm.bbox.max = zenkit::Vec3 {h.bbMax[0], h.bbMax[1], h.bbMax[2]};
	mrm.obbox.center = zenkit::Vec3 {(h.bbMin[0] + h.bbMax[0]) * 0.5f, (h.bbMin[1] + h.bbMax[1]) * 0.5f,
	                                 (h.bbMin[2] + h.bbMax[2]) * 0.5f};
	mrm.obbox.axes[0] = zenkit::Vec3 {1, 0, 0};
	mrm.obbox.axes[1] = zenkit::Vec3 {0, 1, 0};
	mrm.obbox.axes[2] = zenkit::Vec3 {0, 0, 1};
	mrm.obbox.half_width = zenkit::Vec3 {std::max(0.01f, (h.bbMax[0] - h.bbMin[0]) * 0.5f),
	                                     std::max(0.01f, (h.bbMax[1] - h.bbMin[1]) * 0.5f),
	                                     std::max(0.01f, (h.bbMax[2] - h.bbMin[2]) * 0.5f)};

	for (uint32_t pi = 0; pi < h.partCount; ++pi) {
		const g3::ModelPart& part = parts[pi];
		if (part.firstIndex > h.indexCount || part.indexCount > h.indexCount - part.firstIndex ||
		    part.indexCount % 3 != 0)
			return fail("model part index range is malformed");
		zenkit::SubMesh sub;
		sub.mat.name = "MAT_ITEM_" + std::to_string(pi);
		sub.mat.texture = textureNameForHash(pak, part.texture);
		sub.mat.color = zenkit::Color {255, 255, 255, 255};
		if (sub.mat.texture.empty()) sub.mat.color = zenkit::Color {180, 180, 180, 255};
		if (part.flags & g3::MATF_NO_COLLISION) sub.mat.disable_collision = true;

		sub.wedges.reserve(part.indexCount);
		sub.triangles.reserve(part.indexCount / 3);
		for (uint32_t t = 0; t < part.indexCount; t += 3) {
			const uint16_t idx[3] = {indices[part.firstIndex + t], indices[part.firstIndex + t + 1],
			                         indices[part.firstIndex + t + 2]};
			if (idx[0] >= h.vertexCount || idx[1] >= h.vertexCount || idx[2] >= h.vertexCount)
				return fail("model index is outside the vertex list");
			const zenkit::Vec3& p0 = mrm.positions[idx[0]];
			const zenkit::Vec3& p1 = mrm.positions[idx[1]];
			const zenkit::Vec3& p2 = mrm.positions[idx[2]];
			const float ax = p1.x - p0.x, ay = p1.y - p0.y, az = p1.z - p0.z;
			const float bx = p2.x - p0.x, by = p2.y - p0.y, bz = p2.z - p0.z;
			float nx = -(ay * bz - az * by);
			float ny = -(az * bx - ax * bz);
			float nz = -(ax * by - ay * bx);
			const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
			if (len > 1e-12f) {
				nx /= len;
				ny /= len;
				nz /= len;
			} else {
				nx = 0;
				ny = 1;
				nz = 0;
			}
			const uint16_t base = uint16_t(sub.wedges.size());
			for (int k = 0; k < 3; ++k) {
				const g3::WorldVertex& v = verts[idx[k]];
				zenkit::MeshWedge wd {};
				wd.normal = zenkit::Vec3 {nx, ny, nz};
				wd.texture = zenkit::Vec2 {float(v.u) * h.uvScale, float(v.v) * h.uvScale};
				wd.index = idx[k];
				sub.wedges.push_back(wd);
			}
			sub.triangles.push_back(zenkit::MeshTriangle {{base, uint16_t(base + 1), uint16_t(base + 2)}});
		}
		mrm.sub_meshes.push_back(std::move(sub));
	}
	return true;
}

// ---- parsed baked models -------------------------------------------------

struct BakedModel {
	std::string entryName;
	uint32_t entryHash = 0;
	g3::ModelHeader h {};
	std::vector<g3::ModelNode> nodes;
	std::vector<g3::ModelPart> parts;
	std::vector<g3::ModelClipRef> clipRefs;
	std::vector<g3::ModelBlend> blends;
	std::vector<g3::WorldVertex> verts;
	std::vector<uint16_t> indices;
	std::vector<std::string> nodeNames;
	std::vector<std::string> clipNames;
	std::vector<std::string> blendNames;
	std::vector<std::string> blendNext;
	bool hasNames = false;
};

std::string nodeNameOf(const BakedModel& m, size_t i) {
	if (i < m.nodeNames.size() && !m.nodeNames[i].empty()) return m.nodeNames[i];
	return "NODE_" + std::to_string(i);
}

int findNode(const BakedModel& m, const char* name) {
	const std::string want = upperStr(name);
	for (size_t i = 0; i < m.nodes.size(); ++i)
		if (upperStr(nodeNameOf(m, i)) == want) return int(i);
	return -1;
}

std::string clipNameOf(g3::Pak& pak, const BakedModel& m, size_t i) {
	if (i < m.clipNames.size() && !m.clipNames[i].empty()) return upperStr(m.clipNames[i]);
	if (i < m.clipRefs.size()) {
		if (const g3::PakEntry* ce = pak.find(m.clipRefs[i].entryHash)) {
			if (const char* raw = pak.name(*ce)) {
				std::string s(raw);
				const size_t slash = s.find_last_of('/');
				if (slash != std::string::npos) s = s.substr(slash + 1);
				if (!s.empty()) return upperStr(s);
			}
		}
	}
	return "CLIP_" + std::to_string(i);
}

bool readBakedModel(g3::Pak& pak, const g3::PakEntry& e, BakedModel& out, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	std::vector<uint8_t> blob;
	if (!readPakEntry(pak, e, blob, error, "model")) return false;
	if (blob.size() < sizeof(g3::ModelHeader)) return fail("model blob is cut short");
	out = BakedModel {};
	out.entryHash = e.hash;
	if (const char* raw = pak.name(e)) out.entryName = raw;
	std::memcpy(&out.h, blob.data(), sizeof(out.h));
	const g3::ModelHeader& h = out.h;
	if (h.magic != g3::MODEL_MAGIC || h.version != g3::MODEL_VERSION) return fail("not a G3MD model");
	if (h.nodeCount == 0 || h.nodeCount > g3::MODEL_MAX_NODES || h.vertexCount > 65535 ||
	    h.indexCount % 3 != 0 || h.blendCount > 4096)
		return fail("model header is malformed");
	const size_t base = g3::modelBlobSize(h);
	if (blob.size() < base) return fail("model tables are cut short");
	const uint8_t* p = blob.data() + sizeof(g3::ModelHeader);
	out.nodes.resize(h.nodeCount);
	if (h.nodeCount) std::memcpy(out.nodes.data(), p, size_t(h.nodeCount) * sizeof(g3::ModelNode));
	p += size_t(h.nodeCount) * sizeof(g3::ModelNode);
	out.parts.resize(h.partCount);
	if (h.partCount) std::memcpy(out.parts.data(), p, size_t(h.partCount) * sizeof(g3::ModelPart));
	p += size_t(h.partCount) * sizeof(g3::ModelPart);
	out.clipRefs.resize(h.clipCount);
	if (h.clipCount) std::memcpy(out.clipRefs.data(), p, size_t(h.clipCount) * sizeof(g3::ModelClipRef));
	p += size_t(h.clipCount) * sizeof(g3::ModelClipRef);
	out.blends.resize(h.blendCount);
	if (h.blendCount) std::memcpy(out.blends.data(), p, size_t(h.blendCount) * sizeof(g3::ModelBlend));
	p += size_t(h.blendCount) * sizeof(g3::ModelBlend);

	if (h.flags & g3::MODELF_SHARED_MESH) {
		const g3::PakEntry* me = pak.find(h.reserved);
		if (me == nullptr || me->type != g3::ASSET_MODEL || me->size < sizeof(g3::MeshHeader))
			return fail("shared mesh is missing");
		std::vector<uint8_t> shared;
		if (!readPakEntry(pak, *me, shared, error, "shared mesh")) return false;
		g3::MeshHeader mh {};
		std::memcpy(&mh, shared.data(), sizeof(mh));
		if (mh.magic != g3::MESH_MAGIC || mh.version != g3::MESH_VERSION ||
		    shared.size() != g3::meshBlobSize(mh.vertexCount, mh.indexCount) || mh.vertexCount != h.vertexCount ||
		    mh.indexCount != h.indexCount)
			return fail("shared mesh is malformed");
		out.verts.resize(mh.vertexCount);
		if (mh.vertexCount)
			std::memcpy(out.verts.data(), shared.data() + sizeof(g3::MeshHeader), size_t(mh.vertexCount) * sizeof(g3::WorldVertex));
		out.indices.resize(mh.indexCount);
		if (mh.indexCount)
			std::memcpy(out.indices.data(), shared.data() + sizeof(g3::MeshHeader) + size_t(mh.vertexCount) * sizeof(g3::WorldVertex),
			            size_t(mh.indexCount) * sizeof(uint16_t));
	} else {
		const size_t need = size_t(h.vertexCount) * sizeof(g3::WorldVertex) + size_t(h.indexCount) * sizeof(uint16_t);
		if (size_t(sizeof(g3::ModelHeader)) + size_t(h.nodeCount) * sizeof(g3::ModelNode) +
		        size_t(h.partCount) * sizeof(g3::ModelPart) + size_t(h.clipCount) * sizeof(g3::ModelClipRef) +
		        size_t(h.blendCount) * sizeof(g3::ModelBlend) + need > base)
			return fail("model geometry is cut short");
		out.verts.resize(h.vertexCount);
		if (h.vertexCount) std::memcpy(out.verts.data(), p, size_t(h.vertexCount) * sizeof(g3::WorldVertex));
		const uint8_t* ip = p + size_t(h.vertexCount) * sizeof(g3::WorldVertex);
		out.indices.resize(h.indexCount);
		if (h.indexCount) std::memcpy(out.indices.data(), ip, size_t(h.indexCount) * sizeof(uint16_t));
	}
	for (uint16_t idx : out.indices)
		if (idx >= out.verts.size()) return fail("model index is outside the vertex list");
	for (const g3::ModelPart& part : out.parts)
		if (part.firstIndex > h.indexCount || part.indexCount > h.indexCount - part.firstIndex || part.boneCount > g3::MODEL_PALETTE)
			return fail("model part is malformed");

	if (h.flags & g3::MODELF_NAMES) {
		const size_t at = g3::modelNamesOffset(h);
		if (blob.size() < at + sizeof(g3::ModelNamesHeader)) return fail("model name table is missing");
		g3::ModelNamesHeader nh {};
		std::memcpy(&nh, blob.data() + at, sizeof(nh));
		if (nh.magic != g3::MODEL_NAMES_MAGIC || nh.version != g3::MODEL_NAMES_VERSION ||
		    nh.nodeCount != h.nodeCount || nh.clipCount != h.clipCount || nh.blendCount != h.blendCount ||
		    nh.stringBytes == 0)
			return fail("model name table is malformed");
		const size_t words = size_t(nh.nodeCount) + nh.clipCount + 2u * size_t(nh.blendCount);
		if (at + sizeof(nh) + words * 4u + nh.stringBytes != blob.size()) return fail("model name table size is wrong");
		const uint8_t* offPtr = blob.data() + at + sizeof(nh);
		const uint8_t* pool = offPtr + words * 4u;
		if (pool[0] != 0) return fail("model name pool has no empty string");
		std::vector<uint32_t> offs(words);
		for (size_t i = 0; i < words; ++i) {
			std::memcpy(&offs[i], offPtr + i * 4u, sizeof(uint32_t));
			if (offs[i] >= nh.stringBytes) return fail("model name offset is outside the pool");
			size_t q = offs[i];
			while (q < nh.stringBytes && pool[q] != 0) ++q;
			if (q >= nh.stringBytes) return fail("model name is not terminated");
		}
		auto strAt = [&](size_t i) {
			std::string s;
			poolString(pool, nh.stringBytes, offs[i], s);
			return s;
		};
		size_t k = 0;
		out.nodeNames.resize(h.nodeCount);
		for (u16 i = 0; i < h.nodeCount; ++i) out.nodeNames[i] = strAt(k++);
		out.clipNames.resize(h.clipCount);
		for (u16 i = 0; i < h.clipCount; ++i) out.clipNames[i] = strAt(k++);
		out.blendNames.resize(h.blendCount);
		out.blendNext.resize(h.blendCount);
		for (u32 i = 0; i < h.blendCount; ++i) {
			out.blendNames[i] = strAt(k++);
			out.blendNext[i] = strAt(k++);
		}
		out.hasNames = true;
	} else if (blob.size() != base) {
		return fail("model blob has unexpected trailing bytes");
	}
	return true;
}

struct BakedClip {
	g3::ClipHeader h {};
	std::vector<uint32_t> tracks;
	struct Sample {
		float pos[3];
		float rot[4];
	};
	std::vector<Sample> samples;
	std::vector<std::array<float, 3>> motion;
	g3::ClipFight fight {};
	std::vector<g3::ClipSfxEvent> sfx;
};

bool loadClip(g3::Pak& pak, const BakedModel& model, size_t refIndex, BakedClip& out, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	if (refIndex >= model.clipRefs.size()) return fail("clip reference is out of range");
	const g3::ModelClipRef& ref = model.clipRefs[refIndex];
	const g3::PakEntry* e = pak.find(ref.entryHash);
	if (e == nullptr || e->type != g3::ASSET_CLIP) return fail("clip entry is missing");
	std::vector<uint8_t> blob;
	if (!readPakEntry(pak, *e, blob, error, "clip")) return false;
	if (blob.size() < sizeof(g3::ClipHeader)) return fail("clip blob is cut short");
	out = BakedClip {};
	std::memcpy(&out.h, blob.data(), sizeof(out.h));
	const g3::ClipHeader& h = out.h;
	if (h.magic != g3::CLIP_MAGIC || h.version != g3::CLIP_VERSION || h.trackCount == 0 || h.frameCount == 0 ||
	    h.trackCount > g3::MODEL_MAX_NODES || !(h.fps > 0.0f))
		return fail("clip header is malformed");
	const bool hasMotion = (h.flags & g3::CLIPF_MOVES) != 0;
	const bool hasFight = (h.flags & g3::CLIPF_FIGHT) != 0;
	const bool hasSound = (h.flags & g3::CLIPF_SOUND) != 0;
	const uint32_t plain = g3::clipBlobSize(h.trackCount, h.frameCount, hasMotion, hasFight);
	if (e->size < plain) return fail("clip blob is cut short");
	uint32_t sfxCount = 0;
	if (hasSound) {
		if (e->size < size_t(plain) + g3::CLIP_SFX_BLOCK_HEAD) return fail("clip sound block is cut short");
		std::memcpy(&sfxCount, blob.data() + plain, sizeof(sfxCount));
		if (sfxCount > g3::CLIP_SFX_MAX || e->size != size_t(plain) + g3::clipSfxSize(sfxCount))
			return fail("clip sound block is malformed");
	} else if (e->size != plain) {
		return fail("clip blob size is wrong");
	}
	const size_t trackTable = g3::clipTrackTableSize(h.trackCount);
	const uint8_t* tp = blob.data() + sizeof(g3::ClipHeader);
	out.tracks.resize(h.trackCount);
	for (u32 t = 0; t < h.trackCount; ++t) {
		const uint32_t node = tp[t];
		if (node >= model.nodes.size()) return fail("clip track node is out of range");
		out.tracks[t] = node;
	}
	const size_t sampleCount = size_t(h.trackCount) * h.frameCount;
	if (sampleCount > (1u << 24)) return fail("clip has too many samples");
	out.samples.resize(sampleCount);
	const uint8_t* sp = blob.data() + sizeof(g3::ClipHeader) + trackTable;
	const float qs = 1.0f / 32767.0f;
	for (size_t i = 0; i < sampleCount; ++i) {
		g3::ClipSample cs {};
		std::memcpy(&cs, sp + i * sizeof(g3::ClipSample), sizeof(cs));
		auto& dst = out.samples[i];
		for (int a = 0; a < 3; ++a) dst.pos[a] = float(cs.pos[a]) * h.posScale;
		g3::Quat q {float(cs.rot[0]) * qs, float(cs.rot[1]) * qs, float(cs.rot[2]) * qs, float(cs.rot[3]) * qs};
		q = g3::quatNormalize(q);
		dst.rot[0] = q.x;
		dst.rot[1] = q.y;
		dst.rot[2] = q.z;
		dst.rot[3] = q.w;
	}
	if (hasMotion) {
		out.motion.resize(h.frameCount);
		const uint8_t* mp = blob.data() + g3::clipSamplesEnd(h.trackCount, h.frameCount);
		for (u32 f = 0; f < h.frameCount; ++f)
			for (int a = 0; a < 3; ++a) {
				int16_t v = 0;
				std::memcpy(&v, mp + (size_t(f) * 3u + size_t(a)) * 2u, sizeof(v));
				out.motion[f][size_t(a)] = float(v) * h.motionScale;
			}
	}
	if (hasFight) {
		const uint8_t* fp = blob.data() + plain - sizeof(g3::ClipFight);
		std::memcpy(&out.fight, fp, sizeof(out.fight));
	}
	if (hasSound && sfxCount) {
		out.sfx.resize(sfxCount);
		std::memcpy(out.sfx.data(), blob.data() + plain + g3::CLIP_SFX_BLOCK_HEAD, size_t(sfxCount) * sizeof(g3::ClipSfxEvent));
	}
	return true;
}

struct LookSourceInfo {
	g3::LookEntry entry {};
	std::string script, body, head, armor;
};

bool readLookInfos(g3::Pak& pak, std::vector<LookSourceInfo>& looks, std::string* error) {
	looks.clear();
	const g3::PakEntry* le = pak.find("meta/looks");
	if (le == nullptr) return true;
	std::vector<uint8_t> lb;
	if (!readPakEntry(pak, *le, lb, error, "meta/looks")) return false;
	if (lb.size() < sizeof(g3::LooksHeader)) return true;
	g3::LooksHeader lh {};
	std::memcpy(&lh, lb.data(), sizeof(lh));
	if (lh.magic != g3::LOOKS_MAGIC || lh.version != g3::LOOKS_VERSION || lh.count > (1u << 20) ||
	    lb.size() != sizeof(lh) + size_t(lh.count) * sizeof(g3::LookEntry))
		return true;
	const g3::PakEntry* ne = pak.find("meta/looknames");
	if (ne == nullptr) return true; // old archive: names were not preserved
	std::vector<uint8_t> nb;
	if (!readPakEntry(pak, *ne, nb, error, "meta/looknames")) return false;
	if (nb.size() < sizeof(g3::LookNamesHeader)) return false;
	g3::LookNamesHeader nh {};
	std::memcpy(&nh, nb.data(), sizeof(nh));
	if (nh.magic != g3::LOOKNAMES_MAGIC || nh.version != g3::LOOKNAMES_VERSION || nh.count > (1u << 20) ||
	    nb.size() != sizeof(nh) + size_t(nh.count) * sizeof(g3::LookNameEntry) + nh.stringBytes) {
		if (error) *error = "meta/looknames is malformed";
		return false;
	}
	const uint8_t* np = nb.data() + sizeof(nh);
	const uint8_t* pool = np + size_t(nh.count) * sizeof(g3::LookNameEntry);
	if (nh.stringBytes == 0 || pool[0] != 0) {
		if (error) *error = "meta/looknames string pool is malformed";
		return false;
	}
	std::map<uint32_t, size_t> byKey;
	for (u32 i = 0; i < nh.count; ++i) {
		g3::LookNameEntry en {};
		std::memcpy(&en, np + size_t(i) * sizeof(en), sizeof(en));
		std::string tmp;
		if (!poolString(pool, nh.stringBytes, en.script, tmp) || !poolString(pool, nh.stringBytes, en.body, tmp) ||
		    !poolString(pool, nh.stringBytes, en.head, tmp) || !poolString(pool, nh.stringBytes, en.armor, tmp)) {
			if (error) *error = "meta/looknames has a bad string offset";
			return false;
		}
		byKey[en.key] = i;
	}
	const g3::LookEntry* entries = reinterpret_cast<const g3::LookEntry*>(lb.data() + sizeof(lh));
	for (u32 i = 0; i < lh.count; ++i) {
		auto it = byKey.find(entries[i].key);
		if (it == byKey.end()) continue;
		const uint8_t* rp = np + it->second * sizeof(g3::LookNameEntry);
		g3::LookNameEntry en {};
		std::memcpy(&en, rp, sizeof(en));
		LookSourceInfo info;
		info.entry = entries[i];
		poolString(pool, nh.stringBytes, en.script, info.script);
		poolString(pool, nh.stringBytes, en.body, info.body);
		poolString(pool, nh.stringBytes, en.head, info.head);
		poolString(pool, nh.stringBytes, en.armor, info.armor);
		looks.push_back(std::move(info));
	}
	return true;
}

struct HeroInfo {
	bool have = false;
	uint32_t modelHash = 0;
	std::string script, body, head, armor;
};

bool readHeroInfo(g3::Pak& pak, HeroInfo& out, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	out = HeroInfo {};
	const g3::PakEntry* he = pak.find("meta/hero");
	if (he == nullptr) return true;
	std::vector<uint8_t> hb;
	if (!readPakEntry(pak, *he, hb, error, "meta/hero")) return false;
	std::string modelName(reinterpret_cast<const char*>(hb.data()), hb.size());
	while (!modelName.empty() && modelName.back() == '\0') modelName.pop_back();
	if (modelName.empty()) return true;
	std::string entry = modelName.rfind("model/", 0) == 0 ? modelName : "model/" + modelName;
	const uint32_t mh = g3::hashName(entry.c_str());
	if (pak.find(mh) == nullptr) return true;
	const g3::PakEntry* ne = pak.find("meta/heronames");
	if (ne == nullptr) return true; // old archive: names were not preserved
	std::vector<uint8_t> nb;
	if (!readPakEntry(pak, *ne, nb, error, "meta/heronames")) return false;
	if (nb.size() < sizeof(g3::HeroNamesHeader)) return fail("meta/heronames is cut short");
	g3::HeroNamesHeader nh {};
	std::memcpy(&nh, nb.data(), sizeof(nh));
	if (nh.magic != g3::HERONAMES_MAGIC || nh.version != g3::HERONAMES_VERSION ||
	    nb.size() != sizeof(nh) + nh.stringBytes || nh.stringBytes == 0 || nb[sizeof(nh)] != 0)
		return fail("meta/heronames is malformed");
	const uint8_t* pool = nb.data() + sizeof(nh);
	if (!poolString(pool, nh.stringBytes, nh.script, out.script) || !poolString(pool, nh.stringBytes, nh.body, out.body) ||
	    !poolString(pool, nh.stringBytes, nh.head, out.head) || !poolString(pool, nh.stringBytes, nh.armor, out.armor))
		return fail("meta/heronames has a bad string offset");
	if (out.script.empty()) return true;
	out.have = true;
	out.modelHash = mh;
	return true;
}

struct FormInfo {
	uint32_t instance = 0, model = 0;
	std::string script, body, head, armor;
};

bool readFormInfos(g3::Pak& pak, std::vector<FormInfo>& out, std::string* error) {
	out.clear();
	const g3::PakEntry* fe = pak.find("meta/forms");
	if (fe == nullptr) return true;
	std::vector<uint8_t> fb;
	if (!readPakEntry(pak, *fe, fb, error, "meta/forms")) return false;
	if (fb.size() < sizeof(g3::FormsHeader)) return true;
	g3::FormsHeader fh {};
	std::memcpy(&fh, fb.data(), sizeof(fh));
	if (fh.magic != g3::FORMS_MAGIC || fh.version != g3::FORMS_VERSION || fh.count > (1u << 20) ||
	    fb.size() != sizeof(fh) + size_t(fh.count) * sizeof(g3::FormEntry))
		return true;
	const g3::PakEntry* ne = pak.find("meta/formnames");
	if (ne == nullptr) return true; // old archive: names were not preserved
	std::vector<uint8_t> nb;
	if (!readPakEntry(pak, *ne, nb, error, "meta/formnames")) return false;
	if (nb.size() < sizeof(g3::FormNamesHeader)) return false;
	g3::FormNamesHeader nh {};
	std::memcpy(&nh, nb.data(), sizeof(nh));
	if (nh.magic != g3::FORMNAMES_MAGIC || nh.version != g3::FORMNAMES_VERSION || nh.count != fh.count ||
	    nb.size() != sizeof(nh) + size_t(nh.count) * sizeof(g3::FormNameEntry) + nh.stringBytes) {
		if (error) *error = "meta/formnames is malformed";
		return false;
	}
	const uint8_t* np = nb.data() + sizeof(nh);
	const uint8_t* pool = np + size_t(nh.count) * sizeof(g3::FormNameEntry);
	if (nh.stringBytes == 0 || pool[0] != 0) {
		if (error) *error = "meta/formnames string pool is malformed";
		return false;
	}
	const g3::FormEntry* entries = reinterpret_cast<const g3::FormEntry*>(fb.data() + sizeof(fh));
	for (u32 i = 0; i < fh.count; ++i) {
		g3::FormNameEntry en {};
		std::memcpy(&en, np + size_t(i) * sizeof(en), sizeof(en));
		if (en.instance != entries[i].instance) continue;
		FormInfo fi;
		fi.instance = entries[i].instance;
		fi.model = entries[i].model;
		if (!poolString(pool, nh.stringBytes, en.script, fi.script) || !poolString(pool, nh.stringBytes, en.body, fi.body) ||
		    !poolString(pool, nh.stringBytes, en.head, fi.head) || !poolString(pool, nh.stringBytes, en.armor, fi.armor)) {
			if (error) *error = "meta/formnames has a bad string offset";
			return false;
		}
		if (!fi.script.empty()) out.push_back(std::move(fi));
	}
	return true;
}

// ---- animated asset collector -------------------------------------------

enum class BodyMode { All, HeroBody, HeroHead };

struct ClipPick {
	const BakedModel* model = nullptr;
	size_t refIndex = 0;
	std::string name;
};

struct BlendPick {
	std::string name, next;
	float time = 0.0f;
};

struct ScriptAgg {
	std::string stem;
	std::string bodyHint;
	const BakedModel* skeleton = nullptr;
	std::map<std::string, ClipPick> clips;
	std::map<std::string, BlendPick> blends;
};

struct MeshPick {
	uint32_t modelHash = 0;
	BodyMode mode = BodyMode::All;
};

struct AnimState {
	g3::Pak& pak;
	std::map<uint32_t, BakedModel> cache;
	std::map<std::string, ScriptAgg> scripts;
	std::map<std::string, MeshPick> bodies;
	std::map<std::string, MeshPick> heads;
};

BakedModel* loadModel(AnimState& st, uint32_t hash, std::string* error) {
	auto it = st.cache.find(hash);
	if (it != st.cache.end()) return &it->second;
	const g3::PakEntry* e = st.pak.find(hash);
	if (e == nullptr || e->type != g3::ASSET_MODEL) {
		if (error) *error = "baked model entry is missing";
		return nullptr;
	}
	BakedModel m;
	std::string err;
	if (!readBakedModel(st.pak, *e, m, &err)) {
		if (error) *error = err;
		return nullptr;
	}
	auto ins = st.cache.emplace(hash, std::move(m));
	return &ins.first->second;
}

bool sameSkeleton(const BakedModel& a, const BakedModel& b) {
	if (a.nodes.size() != b.nodes.size()) return false;
	for (size_t i = 0; i < a.nodes.size(); ++i) {
		if (upperStr(nodeNameOf(a, i)) != upperStr(nodeNameOf(b, i))) return false;
		if (a.nodes[i].parent != b.nodes[i].parent) return false;
		for (int k = 0; k < 3; ++k)
			if (std::fabs(a.nodes[i].restPos[k] - b.nodes[i].restPos[k]) > 1e-3f) return false;
		const g3::Quat qa {a.nodes[i].restRot[0], a.nodes[i].restRot[1], a.nodes[i].restRot[2], a.nodes[i].restRot[3]};
		const g3::Quat qb {b.nodes[i].restRot[0], b.nodes[i].restRot[1], b.nodes[i].restRot[2], b.nodes[i].restRot[3]};
		if (std::fabs(qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w) < 0.999f) return false;
	}
	return true;
}

bool addScript(AnimState& st, const std::string& rawStem, uint32_t modelHash, const std::string& bodyHint,
               std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	const std::string stem = upperStem(rawStem);
	if (stem.empty()) return true;
	BakedModel* m = loadModel(st, modelHash, error);
	if (m == nullptr) return false;
	if (!m->hasNames) return true; // archive without preserved names: leave the original assets alone
	ScriptAgg& agg = st.scripts[stem];
	if (agg.stem.empty()) agg.stem = stem;
	if (agg.skeleton == nullptr)
		agg.skeleton = m;
	else if (!sameSkeleton(*agg.skeleton, *m))
		return fail("models for script " + stem + " have different skeletons");
	if (agg.bodyHint.empty()) agg.bodyHint = ensureAsc(bodyHint.empty() ? stem : bodyHint);
	for (size_t i = 0; i < m->clipRefs.size(); ++i) {
		const std::string name = clipNameOf(st.pak, *m, i);
		if (name.empty()) continue;
		if (!agg.clips.count(name)) agg.clips[name] = ClipPick {m, i, name};
	}
	if (m->blendNames.size() == m->blends.size() && m->blendNext.size() == m->blends.size()) {
		for (size_t i = 0; i < m->blends.size(); ++i) {
			const std::string name = upperStr(m->blendNames[i]);
			const std::string next = upperStr(m->blendNext[i]);
			if (name.empty() || next.empty()) continue;
			if (!agg.blends.count(name)) agg.blends[name] = BlendPick {name, next, m->blends[i].time};
		}
	}
	return true;
}

bool addMeshAsset(AnimState& st, const std::string& rawStem, uint32_t modelHash, BodyMode mode, bool head,
                  std::string* error) {
	const std::string stem = upperStem(rawStem);
	if (stem.empty()) return true;
	auto& map = head ? st.heads : st.bodies;
	if (map.count(stem)) return true; // first (look-based) source wins
	BakedModel* m = loadModel(st, modelHash, error);
	if (m == nullptr) return false;
	if (!m->hasNames) return true;
	map[stem] = MeshPick {modelHash, mode};
	return true;
}

// ---- geometry conversion -------------------------------------------------

struct OutVertex {
	float pos[3];
	float uv[2];
	int bone[2];
	float weight[2];
};

struct OutSub {
	std::string texture;
	uint16_t flags = 0;
	std::vector<std::array<uint32_t, 3>> tris;
};

struct ConvertedMesh {
	std::vector<OutVertex> vertices;
	std::vector<OutSub> subs;
};

g3::Vec3 applyRigid(const float m[12], const float p[3]) {
	return {m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3],
	        m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7],
	        m[8] * p[0] + m[9] * p[1] + m[10] * p[2] + m[11]};
}

bool convertMesh(g3::Pak& pak, const BakedModel& model, bool headAsset, BodyMode mode, int headNode,
                 ConvertedMesh& out, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	out = ConvertedMesh {};
	const bool heroSplit = (mode == BodyMode::HeroBody || mode == BodyMode::HeroHead);
	if (heroSplit && headNode < 0) {
		if (mode == BodyMode::HeroHead) return true; // no head in this skeleton
		// HeroBody without a head node is just the whole mesh.
	}
	const bool onlyHead = (mode == BodyMode::HeroHead);
	struct Key {
		uint32_t src, b0, b1, w;
		bool operator<(const Key& o) const {
			if (src != o.src) return src < o.src;
			if (b0 != o.b0) return b0 < o.b0;
			if (b1 != o.b1) return b1 < o.b1;
			return w < o.w;
		}
	};
	std::map<Key, uint32_t> dedup;
	const float posScale = model.h.posScale, uvScale = model.h.uvScale;
	const float* inv = headNode >= 0 && headAsset ? model.nodes[size_t(headNode)].invBind : nullptr;
	for (size_t pi = 0; pi < model.parts.size(); ++pi) {
		const g3::ModelPart& part = model.parts[pi];
		if (part.firstIndex > model.h.indexCount || part.indexCount > model.h.indexCount - part.firstIndex ||
		    part.indexCount % 3 != 0)
			return fail("model part index range is malformed");
		OutSub sub;
		sub.texture = canonicalTextureName(pak, part.texture);
		sub.flags = part.flags;
		for (uint32_t t = 0; t < part.indexCount; t += 3) {
			struct Corner {
				const g3::WorldVertex* v;
				uint32_t src;
				uint8_t b;
				int b0, b1;
				float w1;
				bool headOnly;
			};
			Corner cs[3];
			for (int k = 0; k < 3; ++k) {
				const uint32_t idx = model.indices[part.firstIndex + t + uint32_t(k)];
				if (idx >= model.verts.size()) return fail("model index is outside the vertex list");
				const g3::WorldVertex& v = model.verts[idx];
				if (v.r % 3 != 0 || v.g % 3 != 0) return fail("vertex bone slot is not a multiple of 3");
				const uint32_t s0 = v.r / 3u, s1 = v.g / 3u;
				if (s0 >= part.boneCount || s1 >= part.boneCount) return fail("vertex bone slot is outside the palette");
				const int b0 = part.bones[s0], b1 = part.bones[s1];
				if (b0 < 0 || size_t(b0) >= model.nodes.size() || b1 < 0 || size_t(b1) >= model.nodes.size())
					return fail("vertex bone is outside the skeleton");
				const float w1 = float(v.b) / 255.0f;
				const bool blended = v.b != 0 && b1 != b0;
				Corner& c = cs[k];
				c.v = &v;
				c.src = idx;
				c.b = v.b;
				c.b0 = b0;
				c.b1 = blended ? b1 : b0;
				c.w1 = blended ? w1 : 0.0f;
				c.headOnly = headNode >= 0 && c.b0 == headNode && c.b1 == headNode;
			}
			const bool allHead = cs[0].headOnly && cs[1].headOnly && cs[2].headOnly;
			bool include = true;
			if (headAsset) include = onlyHead ? allHead : true;
			else include = mode == BodyMode::HeroBody ? !allHead : true;
			if (!include) continue;
			std::array<uint32_t, 3> tri {};
			for (int k = 0; k < 3; ++k) {
				const Corner& c = cs[k];
				float p[3] = {float(c.v->x) * posScale, float(c.v->y) * posScale, float(c.v->z) * posScale};
				if (inv != nullptr) {
					const g3::Vec3 q = applyRigid(inv, p);
					p[0] = q.x;
					p[1] = q.y;
					p[2] = q.z;
				}
				const Key key {c.src, uint32_t(c.b0), uint32_t(c.b1), uint32_t(c.b)};
				auto it = dedup.find(key);
				if (it == dedup.end()) {
					OutVertex ov {};
					std::memcpy(ov.pos, p, sizeof(p));
					ov.uv[0] = float(c.v->u) * uvScale;
					ov.uv[1] = float(c.v->v) * uvScale;
					ov.bone[0] = c.b0;
					ov.bone[1] = c.b1;
					ov.weight[0] = 1.0f - c.w1;
					ov.weight[1] = c.w1;
					const uint32_t vi = uint32_t(out.vertices.size());
					out.vertices.push_back(ov);
					it = dedup.emplace(key, vi).first;
				}
				tri[size_t(k)] = it->second;
			}
			sub.tris.push_back(tri);
		}
		if (!sub.tris.empty()) out.subs.push_back(std::move(sub));
	}
	return true;
}

zenkit::Vec3 faceNormal(const zenkit::Vec3& p0, const zenkit::Vec3& p1, const zenkit::Vec3& p2) {
	const float ax = p1.x - p0.x, ay = p1.y - p0.y, az = p1.z - p0.z;
	const float bx = p2.x - p0.x, by = p2.y - p0.y, bz = p2.z - p0.z;
	float nx = -(ay * bz - az * by);
	float ny = -(az * bx - ax * bz);
	float nz = -(ax * by - ay * bx);
	const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
	if (len > 1e-12f) {
		nx /= len;
		ny /= len;
		nz /= len;
	} else {
		nx = 0;
		ny = 1;
		nz = 0;
	}
	return zenkit::Vec3 {nx, ny, nz};
}

zenkit::MultiResolutionMesh makeMrm(const ConvertedMesh& mesh, const std::string& stem) {
	zenkit::MultiResolutionMesh mrm;
	mrm.positions.reserve(mesh.vertices.size());
	for (const OutVertex& v : mesh.vertices)
		mrm.positions.push_back(zenkit::Vec3 {v.pos[0], v.pos[1], v.pos[2]});
	float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
	for (const OutVertex& v : mesh.vertices)
		for (int a = 0; a < 3; ++a) {
			mn[a] = std::min(mn[a], v.pos[a]);
			mx[a] = std::max(mx[a], v.pos[a]);
		}
	if (mesh.vertices.empty()) {
		for (int a = 0; a < 3; ++a) mn[a] = mx[a] = 0.0f;
	}
	mrm.bbox.min = zenkit::Vec3 {mn[0], mn[1], mn[2]};
	mrm.bbox.max = zenkit::Vec3 {mx[0], mx[1], mx[2]};
	mrm.obbox.center = zenkit::Vec3 {(mn[0] + mx[0]) * 0.5f, (mn[1] + mx[1]) * 0.5f, (mn[2] + mx[2]) * 0.5f};
	mrm.obbox.axes[0] = zenkit::Vec3 {1, 0, 0};
	mrm.obbox.axes[1] = zenkit::Vec3 {0, 1, 0};
	mrm.obbox.axes[2] = zenkit::Vec3 {0, 0, 1};
	mrm.obbox.half_width = zenkit::Vec3 {std::max(0.01f, (mx[0] - mn[0]) * 0.5f),
	                                     std::max(0.01f, (mx[1] - mn[1]) * 0.5f),
	                                     std::max(0.01f, (mx[2] - mn[2]) * 0.5f)};
	for (size_t si = 0; si < mesh.subs.size(); ++si) {
		const OutSub& src = mesh.subs[si];
		zenkit::SubMesh sub;
		sub.mat.name = "MAT_" + stem + "_" + std::to_string(si);
		sub.mat.texture = src.texture;
		sub.mat.color = src.texture.empty() ? zenkit::Color {180, 180, 180, 255} : zenkit::Color {255, 255, 255, 255};
		if (src.flags & g3::MATF_NO_COLLISION) sub.mat.disable_collision = true;
		if (src.texture.empty()) sub.mat.color = zenkit::Color {180, 180, 180, 255};
		for (const auto& tri : src.tris) {
			if (tri[0] >= mrm.positions.size() || tri[1] >= mrm.positions.size() || tri[2] >= mrm.positions.size()) continue;
			const zenkit::Vec3 n = faceNormal(mrm.positions[tri[0]], mrm.positions[tri[1]], mrm.positions[tri[2]]);
			const uint16_t base = uint16_t(sub.wedges.size());
			for (int k = 0; k < 3; ++k) {
				const OutVertex& v = mesh.vertices[tri[size_t(k)]];
				zenkit::MeshWedge wd {};
				wd.normal = n;
				wd.texture = zenkit::Vec2 {v.uv[0], v.uv[1]};
				wd.index = uint16_t(tri[size_t(k)]);
				sub.wedges.push_back(wd);
			}
			sub.triangles.push_back(zenkit::MeshTriangle {{base, uint16_t(base + 1), uint16_t(base + 2)}});
		}
		if (!sub.triangles.empty()) mrm.sub_meshes.push_back(std::move(sub));
	}
	return mrm;
}

bool writeModelMeshFile(g3::Pak& pak, const BakedModel& skel, const ConvertedMesh& mesh, const std::string& stem,
                        std::vector<std::byte>& out, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	(void)pak;
	const zenkit::MultiResolutionMesh mrm = makeMrm(mesh, stem);
	std::vector<std::vector<zenkit::SoftSkinWeightEntry>> weights(mesh.vertices.size());
	std::set<int32_t> usedNodes;
	for (size_t i = 0; i < mesh.vertices.size(); ++i) {
		const OutVertex& v = mesh.vertices[i];
		if (v.bone[0] < 0 || size_t(v.bone[0]) >= skel.nodes.size()) return fail("skin bone is outside the skeleton");
		const float* p = v.pos;
		if (v.weight[1] > 0.0001f && v.bone[1] != v.bone[0]) {
			if (v.bone[1] < 0 || size_t(v.bone[1]) >= skel.nodes.size()) return fail("skin bone is outside the skeleton");
			const g3::Vec3 a = applyRigid(skel.nodes[size_t(v.bone[0])].invBind, p);
			const g3::Vec3 b = applyRigid(skel.nodes[size_t(v.bone[1])].invBind, p);
			zenkit::SoftSkinWeightEntry e0 {};
			e0.weight = v.weight[0];
			e0.position = zenkit::Vec3 {a.x, a.y, a.z};
			e0.node_index = uint8_t(v.bone[0]);
			zenkit::SoftSkinWeightEntry e1 {};
			e1.weight = v.weight[1];
			e1.position = zenkit::Vec3 {b.x, b.y, b.z};
			e1.node_index = uint8_t(v.bone[1]);
			weights[i] = {e0, e1};
			usedNodes.insert(v.bone[0]);
			usedNodes.insert(v.bone[1]);
		} else {
			const g3::Vec3 a = applyRigid(skel.nodes[size_t(v.bone[0])].invBind, p);
			zenkit::SoftSkinWeightEntry e0 {};
			e0.weight = 1.0f;
			e0.position = zenkit::Vec3 {a.x, a.y, a.z};
			e0.node_index = uint8_t(v.bone[0]);
			weights[i] = {e0};
			usedNodes.insert(v.bone[0]);
		}
	}
	const std::vector<int32_t> nodes(usedNodes.begin(), usedNodes.end());
	std::vector<zenkit::OrientedBoundingBox> bboxes;
	for (int32_t ni : nodes) {
		float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
		bool any = false;
		for (size_t vi = 0; vi < mesh.vertices.size(); ++vi) {
			const OutVertex& v = mesh.vertices[vi];
			bool belongs = v.bone[0] == ni || (v.weight[1] > 0.0001f && v.bone[1] == ni);
			if (!belongs) continue;
			any = true;
			for (int a = 0; a < 3; ++a) {
				mn[a] = std::min(mn[a], v.pos[a]);
				mx[a] = std::max(mx[a], v.pos[a]);
			}
		}
		if (!any) {
			for (int a = 0; a < 3; ++a) {
				mn[a] = mrm.bbox.min.x * (a == 0) + mrm.bbox.min.y * (a == 1) + mrm.bbox.min.z * (a == 2);
				mx[a] = mrm.bbox.max.x * (a == 0) + mrm.bbox.max.y * (a == 1) + mrm.bbox.max.z * (a == 2);
			}
		}
		zenkit::OrientedBoundingBox bb {};
		bb.center = zenkit::Vec3 {(mn[0] + mx[0]) * 0.5f, (mn[1] + mx[1]) * 0.5f, (mn[2] + mx[2]) * 0.5f};
		bb.axes[0] = zenkit::Vec3 {1, 0, 0};
		bb.axes[1] = zenkit::Vec3 {0, 1, 0};
		bb.axes[2] = zenkit::Vec3 {0, 0, 1};
		bb.half_width = zenkit::Vec3 {std::max(0.01f, (mx[0] - mn[0]) * 0.5f),
		                              std::max(0.01f, (mx[1] - mn[1]) * 0.5f),
		                              std::max(0.01f, (mx[2] - mn[2]) * 0.5f)};
		bboxes.push_back(bb);
	}

	std::vector<std::byte> soft;
	auto sw = zenkit::Write::to(&soft);
	std::vector<std::byte> payload;
	auto chunk = [&](uint16_t type, const std::vector<std::byte>& data) { writeChunk(sw.get(), type, data); };
	payload.clear();
	zenkit::Write::to(&payload)->write_uint(4);
	chunk(0xE100, payload);
	chunk(0xB100, mrmSection(mrm));
	payload.clear();
	{
		auto p = zenkit::Write::to(&payload);
		uint32_t weightBytes = 0;
		for (const auto& list : weights) weightBytes += 4u + uint32_t(list.size()) * 17u;
		p->write_uint(weightBytes);
		for (const auto& list : weights) {
			p->write_uint(uint32_t(list.size()));
			for (const zenkit::SoftSkinWeightEntry& e : list) {
				p->write_float(e.weight);
				p->write_vec3(e.position);
				p->write_ubyte(e.node_index);
			}
		}
		p->write_uint(0); // wedge normals
		p->write_ushort(uint16_t(nodes.size()));
		for (int32_t n : nodes) p->write_int(n);
		for (const zenkit::OrientedBoundingBox& bb : bboxes) bb.save(p.get());
	}
	chunk(0xB1FF, payload);
	chunk(0xE110, {});

	out.clear();
	auto w = zenkit::Write::to(&out);
	payload.clear();
	zenkit::Write::to(&payload)->write_uint(0x04030506);
	writeChunk(w.get(), 0xD000, payload);
	payload.clear();
	zenkit::Write::to(&payload)->write_ushort(0); // no rigid attachments
	writeChunk(w.get(), 0xD020, payload);
	payload.clear();
	{
		auto p = zenkit::Write::to(&payload);
		p->write_uint(0);   // checksum
		p->write_ushort(1); // one soft-skin mesh follows the chunk
	}
	writeChunk(w.get(), 0xD030, payload);
	w->write(soft.data(), soft.size());
	writeChunk(w.get(), 0xD040, {});
	return true;
}

bool writeMorphMeshFile(const ConvertedMesh& mesh, const std::string& stem, std::vector<std::byte>& out, std::string* error) {
	(void)error;
	const zenkit::MultiResolutionMesh mrm = makeMrm(mesh, stem);
	out.clear();
	auto w = zenkit::Write::to(&out);
	writeChunk(w.get(), 0xE000, {});
	std::vector<std::byte> payload;
	{
		payload.clear();
		auto p = zenkit::Write::to(&payload);
		p->write_uint(3);
		p->write_line(stem);
		writeChunk(w.get(), 0xE020, payload);
	}
	writeChunk(w.get(), 0xB100, mrmSection(mrm));
	{
		payload.clear();
		zenkit::Write::to(&payload)->write_ushort(0);
		writeChunk(w.get(), 0xE010, payload); // sources
	}
	{
		payload.clear();
		zenkit::Write::to(&payload)->write_ushort(0);
		writeChunk(w.get(), 0xE030, payload); // morph animations
	}
	return true;
}

bool writeHierarchyFile(const BakedModel& model, std::vector<std::byte>& out, std::string* error) {
	if (model.nodes.empty()) {
		if (error) *error = "model has no skeleton nodes";
		return false;
	}
	out.clear();
	auto w = zenkit::Write::to(&out);
	std::vector<std::byte> payload;
	{
		auto p = zenkit::Write::to(&payload);
		p->write_uint(3);
		p->write_ushort(uint16_t(model.nodes.size()));
		for (size_t i = 0; i < model.nodes.size(); ++i) {
			const g3::ModelNode& n = model.nodes[i];
			const g3::Quat q = g3::quatNormalize({n.restRot[0], n.restRot[1], n.restRot[2], n.restRot[3]});
			const g3::Mat34 mat = g3::mat34From(q, {n.restPos[0], n.restPos[1], n.restPos[2]});
			zenkit::Mat4 z {};
			for (int c = 0; c < 4; ++c)
				z.columns[c] = zenkit::Vec4 {mat.m[0][c], mat.m[1][c], mat.m[2][c], c == 3 ? 1.0f : 0.0f};
			p->write_line(nodeNameOf(model, i));
			p->write_short(n.parent);
			p->write_mat4(z);
		}
		p->write_vec3(zenkit::Vec3 {model.h.bbMin[0], model.h.bbMin[1], model.h.bbMin[2]});
		p->write_vec3(zenkit::Vec3 {model.h.bbMax[0], model.h.bbMax[1], model.h.bbMax[2]});
		p->write_vec3(zenkit::Vec3 {model.h.bbMin[0], model.h.bbMin[1], model.h.bbMin[2]});
		p->write_vec3(zenkit::Vec3 {model.h.bbMax[0], model.h.bbMax[1], model.h.bbMax[2]});
		p->write_vec3(zenkit::Vec3 {0, 0, 0}); // root translation is already in the root node
		p->write_uint(0);                      // checksum
	}
	writeChunk(w.get(), 0xD100, payload);
	writeChunk(w.get(), 0xD120, {});
	return true;
}

std::string clipFlags(const g3::ClipHeader& h) {
	std::string f;
	if (h.flags & g3::CLIPF_MOVES) f += 'M';
	if (h.flags & g3::CLIPF_FLY) f += 'F';
	if (f.empty()) f = ".";
	return f;
}

std::string eventNumberList(const uint16_t* frames, size_t count) {
	std::string s;
	for (size_t i = 0; i < count; ++i) {
		if (frames[i] == g3::CLIP_NO_FRAME) continue;
		if (!s.empty()) s += ' ';
		s += std::to_string(frames[i]);
	}
	return s;
}

bool writeManFile(const BakedModel& model, const BakedClip& clip, const std::string& clipName, const std::string& nextName,
                  std::vector<std::byte>& out, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	const g3::ClipHeader& h = clip.h;
	if (clip.tracks.empty() || clip.samples.size() != size_t(h.trackCount) * h.frameCount)
		return fail("clip samples do not match its header");
	int rootNode = -1;
	for (size_t i = 0; i < model.nodes.size(); ++i)
		if (model.nodes[i].parent < 0) {
			rootNode = int(i);
			break;
		}
	std::vector<uint32_t> order;
	for (uint32_t t = 0; t < h.trackCount; ++t) {
		if (int(clip.tracks[t]) == rootNode) {
			order.push_back(t);
			break;
		}
	}
	for (uint32_t t = 0; t < h.trackCount; ++t)
		if (int(clip.tracks[t]) != rootNode) order.push_back(t);
	// Write the root first when the clip animates it: OpenGothic's
	// AnimData::setupMoveTr recognizes root motion by nodeIndex[0] == 0.
	if (!order.empty() && int(clip.tracks[order[0]]) != rootNode) {
		// `order` already has no root track in this case; keep the original order.
		order.clear();
		for (uint32_t t = 0; t < h.trackCount; ++t) order.push_back(t);
	}

	struct PosSample {
		float p[3];
		float q[4];
	};
	std::vector<PosSample> samples(size_t(h.frameCount) * order.size());
	float lo = 1e30f, hi = -1e30f;
	for (uint32_t f = 0; f < h.frameCount; ++f) {
		for (size_t oi = 0; oi < order.size(); ++oi) {
			const uint32_t t = order[oi];
			const auto& src = clip.samples[size_t(f) * h.trackCount + t];
			PosSample ps {};
			for (int a = 0; a < 3; ++a) ps.p[a] = src.pos[a];
			if (int(clip.tracks[t]) == rootNode && !clip.motion.empty()) {
				ps.p[0] = clip.motion[f][0];
				ps.p[2] = clip.motion[f][2];
			}
			for (int a = 0; a < 4; ++a) ps.q[a] = src.rot[a];
			// g3 stores the standard quaternion matching the rest matrices;
			// ZenGin .MAN samples are stored conjugated relative to them.
			if (ps.q[3] < 0.0f)
				for (float& c : ps.q) c = -c;
			ps.q[0] = -ps.q[0];
			ps.q[1] = -ps.q[1];
			ps.q[2] = -ps.q[2];
			for (float c : ps.p) {
				lo = std::min(lo, c);
				hi = std::max(hi, c);
			}
			samples[size_t(f) * order.size() + oi] = ps;
		}
	}
	if (lo > hi) lo = hi = 0.0f;
	const float posScale = hi > lo ? (hi - lo) / 65535.0f : 1.0f;
	const float rotScale = (1.0f / 65535.0f) * 2.1f;
	auto quantPos = [&](float c) -> uint16_t {
		long v = std::lround((c - lo) / posScale);
		return uint16_t(std::clamp<long>(v, 0, 65535));
	};
	auto quantRot = [&](float c) -> uint16_t {
		long v = std::lround(c / rotScale + 32767.0f);
		return uint16_t(std::clamp<long>(v, 0, 65535));
	};
	out.clear();
	auto w = zenkit::Write::to(&out);
	std::vector<std::byte> payload;
	{
		auto p = zenkit::Write::to(&payload);
		p->write_ushort(0xC);
		p->write_line(clipName);
		p->write_uint(h.layer);
		p->write_uint(h.frameCount);
		p->write_uint(uint32_t(order.size()));
		p->write_float(h.fps);
		p->write_float(25.0f);
		p->write_float(lo);
		p->write_float(posScale);
		p->write_float(lo);
		p->write_float(lo);
		p->write_float(lo);
		p->write_float(hi);
		p->write_float(hi);
		p->write_float(hi);
		p->write_line(nextName);
		writeChunk(w.get(), 0xA020, payload);
	}
	payload.clear();
	{
		auto p = zenkit::Write::to(&payload);
		p->write_uint(0); // checksum
		for (uint32_t t : order) p->write_uint(clip.tracks[t]);
		for (const PosSample& s : samples) {
			for (int a = 0; a < 3; ++a) p->write_ushort(quantRot(s.q[a]));
			for (int a = 0; a < 3; ++a) p->write_ushort(quantPos(s.p[a]));
		}
		writeChunk(w.get(), 0xA090, payload);
	}
	return true;
}

std::string sfxName(const g3::ClipSfxEvent& e) {
	size_t n = 0;
	while (n < g3::CLIP_SFX_NAME && e.name[n] != 0) ++n;
	return std::string(e.name, n);
}

std::string fightModeToken(uint16_t value) {
	switch (value) {
	case 0: return "FIST";
	case 1: return "1H";
	case 2: return "2H";
	case 3: return "BOW";
	case 4: return "CBOW";
	case 5: return "MAG";
	case 6: return "NONE";
	default: return {};
	}
}

std::string buildMdsText(const ScriptAgg& agg, const std::vector<std::pair<std::string, BakedClip>>& clips) {
	std::string out;
	char line[512];
	std::snprintf(line, sizeof(line), "Model (\"%s\")\n{\n\tmeshAndTree (\"%s\" DONT_USE_MESH)\n\taniEnum\n\t{\n",
	              agg.stem.c_str(), (agg.bodyHint.empty() ? agg.stem + ".ASC" : agg.bodyHint).c_str());
	out += line;
	std::map<uint32_t, std::string> byHash;
	for (const auto& kv : agg.clips) byHash[g3::hashName(kv.first.c_str())] = kv.first;
	for (const auto& [name, clip] : clips) {
		const g3::ClipHeader& h = clip.h;
		std::string next;
		if (h.next != 0) {
			auto it = byHash.find(h.next);
			if (it != byHash.end()) next = it->second;
		}
		if (next.empty() && (h.flags & g3::CLIPF_LOOP)) next = name;
		std::snprintf(line, sizeof(line),
		              "\t\tani (\"%s\" %u \"%s\" %.4f %.4f %s \"%s\" F 0 %u FPS:%.4f) {\n",
		              name.c_str(), unsigned(h.layer), next.c_str(), double(h.blendIn), double(h.blendOut),
		              clipFlags(h).c_str(), agg.bodyHint.empty() ? agg.stem.c_str() : agg.bodyHint.c_str(),
		              unsigned(h.frameCount ? h.frameCount - 1 : 0), double(h.fps));
		out += line;
		if (h.flags & g3::CLIPF_FIGHT) {
			const g3::ClipFight& f = clip.fight;
			if (f.hits > 0) {
				const std::string list = eventNumberList(f.hit, std::min<uint32_t>(f.hits, g3::CLIP_FIGHT_BLOWS));
				if (!list.empty()) out += "\t\t\t*eventTag(0 \"DEF_OPT_FRAME\" \"" + list + "\")\n";
			}
			if (f.hitEnds > 0) {
				const std::string list = eventNumberList(f.hitEnd, std::min<uint32_t>(f.hitEnds, g3::CLIP_FIGHT_BLOWS));
				if (!list.empty()) out += "\t\t\t*eventTag(0 \"DEF_HIT_END\" \"" + list + "\")\n";
			}
			if (f.windows > 0) {
				const std::string list = eventNumberList(f.window, std::min<uint32_t>(f.windows, g3::CLIP_FIGHT_BLOWS) * 2u);
				if (!list.empty()) out += "\t\t\t*eventTag(0 \"DEF_WINDOW\" \"" + list + "\")\n";
			}
			if (f.parry[0] != g3::CLIP_NO_FRAME || f.parry[1] != g3::CLIP_NO_FRAME) {
				const std::string list = eventNumberList(f.parry, 2);
				if (!list.empty()) out += "\t\t\t*eventTag(0 \"DEF_PAR_FRAME\" \"" + list + "\")\n";
			}
			if (f.fightMode != g3::CLIP_NO_FRAME) {
				const std::string mode = fightModeToken(f.reserved);
				if (!mode.empty()) {
					std::snprintf(line, sizeof(line), "\t\t\t*eventTag(%u \"DEF_FIGHTMODE\" \"%s\")\n",
					              unsigned(f.fightMode), mode.c_str());
					out += line;
				}
			}
		}
		if (h.flags & g3::CLIPF_SOUND) {
			for (const g3::ClipSfxEvent& e : clip.sfx) {
				const std::string nm = sfxName(e);
				if (nm.empty() && e.kind < g3::CLIP_ITEM_CREATE) continue;
				if (e.kind == g3::CLIP_ITEM_CREATE || e.kind == g3::CLIP_ITEM_EXCHANGE) {
					const char* tag = e.kind == g3::CLIP_ITEM_CREATE ? "DEF_CREATE_ITEM" : "DEF_EXCHANGE_ITEM";
					std::snprintf(line, sizeof(line), "\t\t\t*eventTag(%u \"%s\" \"ZS_RIGHTHAND\" \"%s\")\n",
					              unsigned(e.frame), tag, nm.c_str());
					out += line;
				} else if (e.kind == g3::CLIP_ITEM_INSERT) {
					std::snprintf(line, sizeof(line), "\t\t\t*eventTag(%u \"DEF_INSERT_ITEM\" \"ZS_RIGHTHAND\")\n",
					              unsigned(e.frame));
					out += line;
				} else if (e.kind == g3::CLIP_ITEM_REMOVE) {
					std::snprintf(line, sizeof(line), "\t\t\t*eventTag(%u \"DEF_REMOVE_ITEM\" \"ZS_RIGHTHAND\")\n",
					              unsigned(e.frame));
					out += line;
				} else if (e.kind == g3::CLIP_ITEM_DESTROY) {
					std::snprintf(line, sizeof(line), "\t\t\t*eventTag(%u \"DEF_DESTROY_ITEM\" \"ZS_RIGHTHAND\")\n",
					              unsigned(e.frame));
					out += line;
				} else if (e.kind == g3::CLIP_ITEM_PLACE) {
					std::snprintf(line, sizeof(line), "\t\t\t*eventTag(%u \"DEF_PLACE_ITEM\" \"ZS_RIGHTHAND\")\n",
					              unsigned(e.frame));
					out += line;
				} else if (e.kind == g3::CLIP_SFX_GROUND) {
					std::snprintf(line, sizeof(line), "\t\t\t*eventSFXGrnd(%u \"%s\")\n", unsigned(e.frame), nm.c_str());
					out += line;
				} else {
					std::string sfx;
					if (e.range > 0.0f) {
						char r[64];
						std::snprintf(r, sizeof(r), " R:%.4f", double(e.range));
						sfx = r;
					}
					if (e.flags & 1u) sfx += " EMPTY_SLOT";
					std::snprintf(line, sizeof(line), "\t\t\t*eventSFX(%u \"%s\"%s)\n", unsigned(e.frame), nm.c_str(),
					              sfx.c_str());
					out += line;
				}
			}
		}
		out += "\t\t}\n";
	}
	for (const auto& kv : agg.blends) {
		const BlendPick& b = kv.second;
		std::snprintf(line, sizeof(line), "\t\taniBlend (\"%s\" \"%s\" %.4f %.4f)\n", b.name.c_str(), b.next.c_str(),
		              double(b.time), double(b.time));
		out += line;
	}
	out += "\t}\n}\n";
	return out;
}

bool writeScriptAssets(AnimState& st, const fs::path& animDir, const fs::path& animCompiled, PakVfsStats& stats,
                       std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	for (auto& kv : st.scripts) {
		ScriptAgg& agg = kv.second;
		if (agg.skeleton == nullptr) continue;
		std::vector<std::byte> mdh;
		if (!writeHierarchyFile(*agg.skeleton, mdh, error)) return false;
		const fs::path mdhPath = animCompiled / (agg.stem + ".MDH");
		if (!writeFileBytes(mdhPath, mdh.data(), mdh.size(), error)) return false;
		++stats.entries;
		stats.bytes += mdh.size();

		std::vector<std::pair<std::string, BakedClip>> clips;
		clips.reserve(agg.clips.size());
		for (const auto& c : agg.clips) {
			BakedClip bc;
			std::string err;
			if (!loadClip(st.pak, *c.second.model, c.second.refIndex, bc, &err))
				return fail("cannot translate clip " + c.first + " of " + agg.stem + ": " + err);
			clips.push_back({c.first, std::move(bc)});
		}
		std::map<uint32_t, std::string> byHash;
		for (const auto& c : agg.clips) byHash[g3::hashName(c.first.c_str())] = c.first;
		for (const auto& c : clips) {
			const std::string& name = c.first;
			const BakedClip& bc = c.second;
			std::string next;
			if (bc.h.next != 0) {
				auto it = byHash.find(bc.h.next);
				if (it != byHash.end()) next = it->second;
			}
			if (next.empty() && (bc.h.flags & g3::CLIPF_LOOP)) next = name;
			std::vector<std::byte> man;
			if (!writeManFile(*agg.skeleton, bc, name, next, man, error)) return false;
			const fs::path manPath = animCompiled / (agg.stem + "-" + name + ".MAN");
			if (!writeFileBytes(manPath, man.data(), man.size(), error)) return false;
			++stats.entries;
			stats.bytes += man.size();
		}
		const std::string mds = buildMdsText(agg, clips);
		const fs::path mdsPath = animDir / (agg.stem + ".MDS");
		if (!writeFileString(mdsPath, mds, error)) return false;
		++stats.entries;
		stats.bytes += mds.size();
	}
	return true;
}

bool writeMeshAssets(AnimState& st, const fs::path& meshDir, PakVfsStats& stats, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	for (const auto& kv : st.bodies) {
		BakedModel* m = loadModel(st, kv.second.modelHash, error);
		if (m == nullptr) return false;
		const int headNode = findNode(*m, "BIP01 HEAD");
		BodyMode mode = kv.second.mode;
		if (mode == BodyMode::HeroBody && headNode < 0) mode = BodyMode::All;
		ConvertedMesh mesh;
		std::string err;
		if (!convertMesh(st.pak, *m, false, mode, headNode, mesh, &err))
			return fail("cannot translate body " + kv.first + ": " + err);
		if (mesh.vertices.empty() || mesh.subs.empty()) continue;
		std::vector<std::byte> out;
		if (!writeModelMeshFile(st.pak, *m, mesh, kv.first, out, error)) return false;
		const fs::path dst = meshDir / (kv.first + ".MDM");
		if (!writeFileBytes(dst, out.data(), out.size(), error)) return false;
		++stats.entries;
		stats.bytes += out.size();
	}
	for (const auto& kv : st.heads) {
		BakedModel* m = loadModel(st, kv.second.modelHash, error);
		if (m == nullptr) return false;
		const int headNode = findNode(*m, "BIP01 HEAD");
		if (headNode < 0) {
			if (kv.second.mode == BodyMode::HeroHead) continue;
			return fail("head model " + kv.first + " has no BIP01 HEAD node");
		}
		ConvertedMesh mesh;
		std::string err;
		if (!convertMesh(st.pak, *m, true, kv.second.mode, headNode, mesh, &err))
			return fail("cannot translate head " + kv.first + ": " + err);
		if (mesh.vertices.empty() || mesh.subs.empty()) continue;
		std::vector<std::byte> out;
		if (!writeMorphMeshFile(mesh, kv.first, out, error)) return false;
		const fs::path dst = meshDir / (kv.first + ".MMB");
		if (!writeFileBytes(dst, out.data(), out.size(), error)) return false;
		++stats.entries;
		stats.bytes += out.size();
	}
	return true;
}

} // namespace

bool materializeBakedModels(const char* pakPath, const std::string& destDir, PakVfsStats* stats, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	g3::Pak pak;
	if (pakPath == nullptr || !pak.open(pakPath)) return fail("cannot open data.pak as G3PK");
	std::error_code ec;
	const fs::path meshDir = fs::path(destDir) / "_work" / "Data" / "Meshes" / "_compiled";
	const fs::path animDir = fs::path(destDir) / "_work" / "Data" / "Anims";
	const fs::path animCompiled = animDir / "_compiled";
	fs::create_directories(meshDir, ec);
	if (ec) return fail("cannot create mesh VFS directory: " + ec.message());
	fs::create_directories(animDir, ec);
	if (ec) return fail("cannot create anim VFS directory: " + ec.message());
	fs::create_directories(animCompiled, ec);
	if (ec) return fail("cannot create compiled anim VFS directory: " + ec.message());
	PakVfsStats st;
	for (uint32_t i = 0; i < pak.count(); ++i) {
		const g3::PakEntry& e = pak.entry(i);
		if (e.type != g3::ASSET_MODEL) continue;
		const char* rawName = pak.name(e);
		if (rawName == nullptr) continue;
		const std::string_view name(rawName);
		const std::string_view prefix = "model/item.";
		if (name.rfind(prefix, 0) != 0) continue; // static item/mover models
		if (e.size < sizeof(g3::ModelHeader)) continue;
		std::vector<uint8_t> blob;
		if (!readPakEntry(pak, e, blob, error, "static model")) return false;
		g3::ModelHeader h {};
		std::memcpy(&h, blob.data(), sizeof(h));
		if (h.magic != g3::MODEL_MAGIC || h.version != g3::MODEL_VERSION) continue;
		if (h.clipCount != 0 || h.nodeCount != 1) continue;
		if (h.flags & g3::MODELF_SHARED_MESH) {
			// Validate the rest of the model (including any name table).
			BakedModel parsed;
			std::string err;
			if (!readBakedModel(pak, e, parsed, &err)) return fail("cannot translate " + std::string(name) + ": " + err);
			zenkit::MultiResolutionMesh mrm;
			if (!buildMrm(pak, parsed.h, parsed.verts.data(), parsed.indices.data(), parsed.parts.data(), mrm, &err))
				return fail("cannot translate " + std::string(name) + ": " + err);
			std::vector<std::byte> out;
			auto w = zenkit::Write::to(&out);
			writeChunk(w.get(), 0xB100, mrmSection(mrm));
			writeChunk(w.get(), 0xB1FF, {});
			const std::string base = upperBaseName(name.substr(prefix.size()));
			if (base.empty()) continue;
			const fs::path dst = meshDir / (base + ".MRM");
			if (!writeFileBytes(dst, out.data(), out.size(), error)) return false;
			++st.entries;
			st.bytes += out.size();
			continue;
		}
		if (g3::modelBlobSize(h) > blob.size()) return fail("model blob size is malformed: " + std::string(name));
		const uint8_t* p = blob.data() + sizeof(g3::ModelHeader);
		p += size_t(h.nodeCount) * sizeof(g3::ModelNode);
		const g3::ModelPart* parts = reinterpret_cast<const g3::ModelPart*>(p);
		p += size_t(h.partCount) * sizeof(g3::ModelPart);
		p += size_t(h.clipCount) * sizeof(g3::ModelClipRef);
		p += size_t(h.blendCount) * sizeof(g3::ModelBlend);
		const g3::WorldVertex* verts = reinterpret_cast<const g3::WorldVertex*>(p);
		const uint16_t* indices = reinterpret_cast<const uint16_t*>(verts + h.vertexCount);
		zenkit::MultiResolutionMesh mrm;
		std::string err;
		if (!buildMrm(pak, h, verts, indices, parts, mrm, &err))
			return fail("cannot translate " + std::string(name) + ": " + err);
		std::vector<std::byte> out;
		auto w = zenkit::Write::to(&out);
		writeChunk(w.get(), 0xB100, mrmSection(mrm));
		writeChunk(w.get(), 0xB1FF, {});
		const std::string base = upperBaseName(name.substr(prefix.size()));
		if (base.empty()) continue;
		const fs::path dst = meshDir / (base + ".MRM");
		if (!writeFileBytes(dst, out.data(), out.size(), error)) return false;
		++st.entries;
		st.bytes += out.size();
	}

	// ---- animated characters, heads, overlays and forms ----
	std::vector<LookSourceInfo> looks;
	std::string err;
	if (!readLookInfos(pak, looks, &err)) return fail(err);
	HeroInfo hero;
	if (!readHeroInfo(pak, hero, &err)) return fail(err);
	std::vector<FormInfo> forms;
	if (!readFormInfos(pak, forms, &err)) return fail(err);

	AnimState state {pak, {}, {}, {}, {}};
	for (const LookSourceInfo& li : looks) {
		const g3::LookEntry& le = li.entry;
		if (le.rig && !li.script.empty())
			if (!addScript(state, li.script, le.rig, ensureAsc(li.armor.empty() ? li.body : li.armor), &err)) return fail(err);
		const std::string meshName = li.armor.empty() ? li.body : li.armor;
		if (le.body && !meshName.empty())
			if (!addMeshAsset(state, meshName, le.body, BodyMode::All, false, &err)) return fail(err);
		if (le.head && !li.head.empty())
			if (!addMeshAsset(state, li.head, le.head, BodyMode::All, true, &err)) return fail(err);
	}
	if (hero.have) {
		if (!addScript(state, hero.script, hero.modelHash, ensureAsc(hero.body.empty() ? hero.armor : hero.body), &err))
			return fail(err);
		if (!hero.body.empty() && !addMeshAsset(state, hero.body, hero.modelHash, BodyMode::HeroBody, false, &err))
			return fail(err);
		if (!hero.head.empty() && !addMeshAsset(state, hero.head, hero.modelHash, BodyMode::HeroHead, true, &err))
			return fail(err);
	}
	for (const FormInfo& fi : forms) {
		const std::string meshName = fi.armor.empty() ? fi.body : fi.armor;
		if (fi.script.empty() || meshName.empty()) continue;
		if (!addScript(state, fi.script, fi.model, ensureAsc(meshName), &err)) return fail(err);
		if (!addMeshAsset(state, meshName, fi.model, BodyMode::All, false, &err)) return fail(err);
	}
	const std::string ovlPrefix = "model/ovl.";
	for (uint32_t i = 0; i < pak.count(); ++i) {
		const g3::PakEntry& e = pak.entry(i);
		if (e.type != g3::ASSET_MODEL) continue;
		const char* rawName = pak.name(e);
		if (rawName == nullptr) continue;
		const std::string_view name(rawName);
		if (name.rfind(ovlPrefix, 0) != 0) continue;
		const std::string stem = upperStem(name.substr(ovlPrefix.size()));
		if (stem.empty()) continue;
		if (!addScript(state, stem, e.hash, stem + ".ASC", &err)) return fail(err);
	}
	if (!state.scripts.empty()) {
		if (!writeScriptAssets(state, animDir, animCompiled, st, &err)) return fail(err);
	}
	if (!state.bodies.empty() || !state.heads.empty()) {
		if (!writeMeshAssets(state, meshDir, st, &err)) return fail(err);
	}
	if (stats) *stats = st;
	return true;
}

} // namespace PortEngine
