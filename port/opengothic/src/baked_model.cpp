// Static baked character/item models (G3MD with no clips) -> ZenGin MRM
// files that unmodified OpenGothic's Resources::loadMesh reads for item and
// mover visuals.
#include "pak_vfs.h"
#include "g3ds/model.h"
#include "g3ds/pak.h"
#include "g3ds/world.h"

#include <zenkit/Archive.hh>
#include <zenkit/Material.hh>
#include <zenkit/MultiResolutionMesh.hh>
#include <zenkit/Stream.hh>

#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace PortEngine {

namespace {

std::string upperBaseName(std::string_view entryName) {
	const size_t slash = entryName.find_last_of("/\\");
	std::string base(slash == std::string_view::npos ? entryName : entryName.substr(slash + 1));
	for (char& c : base) c = char(std::toupper(static_cast<unsigned char>(c)));
	return base;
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

void writeChunk(zenkit::Write* out, uint16_t type, const std::vector<std::byte>& payload) {
	out->write_ushort(type);
	out->write_uint(uint32_t(payload.size()));
	if (!payload.empty()) out->write(payload.data(), payload.size());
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

bool buildMrm(g3::Pak& pak, const g3::ModelHeader& h, const g3::WorldVertex* verts, const uint16_t* indices,
              const g3::ModelPart* parts, const std::string& modelName, zenkit::MultiResolutionMesh& mrm,
              std::string* error) {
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
		if (part.flags & g3::MATF_ADD)
			sub.mat.alpha_func = zenkit::AlphaFunction::ADD;
		else if (part.flags & g3::MATF_BLEND)
			sub.mat.alpha_func = zenkit::AlphaFunction::BLEND;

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
				nx /= len; ny /= len; nz /= len;
			} else {
				nx = 0; ny = 1; nz = 0;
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
	(void)modelName;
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
	const fs::path outDir = fs::path(destDir) / "_work" / "Data" / "Meshes" / "_compiled";
	fs::create_directories(outDir, ec);
	if (ec) return fail("cannot create mesh VFS directory: " + ec.message());
	PakVfsStats st;
	for (uint32_t i = 0; i < pak.count(); ++i) {
		const g3::PakEntry& e = pak.entry(i);
		if (e.type != g3::ASSET_MODEL) continue;
		const char* rawName = pak.name(e);
		if (rawName == nullptr) continue;
		const std::string_view name(rawName);
		const std::string_view prefix = "model/item.";
		if (name.rfind(prefix, 0) != 0) continue; // only static item/mover models for now
		if (e.size < sizeof(g3::ModelHeader)) continue;
		std::vector<uint8_t> blob(e.size);
		if (!pak.read(e, blob.data())) return fail("cannot read model " + std::string(name));
		g3::ModelHeader h {};
		std::memcpy(&h, blob.data(), sizeof(h));
		if (h.magic != g3::MODEL_MAGIC || h.version != g3::MODEL_VERSION) continue;
		if (h.clipCount != 0 || h.nodeCount != 1) continue;
		if (g3::modelBlobSize(h) != blob.size()) return fail("model blob size is malformed: " + std::string(name));
		const uint8_t* p = blob.data() + sizeof(g3::ModelHeader);
		p += size_t(h.nodeCount) * sizeof(g3::ModelNode);
		const g3::ModelPart* parts = reinterpret_cast<const g3::ModelPart*>(p);
		p += size_t(h.partCount) * sizeof(g3::ModelPart);
		p += size_t(h.clipCount) * sizeof(g3::ModelClipRef);
		p += size_t(h.blendCount) * sizeof(g3::ModelBlend);

		const g3::WorldVertex* verts = nullptr;
		const uint16_t* indices = nullptr;
		std::vector<uint8_t> sharedBlob;
		if (h.flags & g3::MODELF_SHARED_MESH) {
			const g3::PakEntry* me = pak.find(h.reserved);
			if (me == nullptr || me->type != g3::ASSET_MODEL || me->size < sizeof(g3::MeshHeader))
				return fail("shared mesh is missing for " + std::string(name));
			sharedBlob.resize(me->size);
			if (!pak.read(*me, sharedBlob.data())) return fail("cannot read shared mesh for " + std::string(name));
			g3::MeshHeader mh {};
			std::memcpy(&mh, sharedBlob.data(), sizeof(mh));
			if (mh.magic != g3::MESH_MAGIC || mh.version != g3::MESH_VERSION ||
			    sharedBlob.size() != g3::meshBlobSize(mh.vertexCount, mh.indexCount) || mh.vertexCount != h.vertexCount ||
			    mh.indexCount != h.indexCount)
				return fail("shared mesh is malformed for " + std::string(name));
			verts = reinterpret_cast<const g3::WorldVertex*>(sharedBlob.data() + sizeof(g3::MeshHeader));
			indices = reinterpret_cast<const uint16_t*>(verts + mh.vertexCount);
		} else {
			verts = reinterpret_cast<const g3::WorldVertex*>(p);
			indices = reinterpret_cast<const uint16_t*>(verts + h.vertexCount);
		}

		zenkit::MultiResolutionMesh mrm;
		std::string err;
		if (!buildMrm(pak, h, verts, indices, parts, std::string(name), mrm, &err))
			return fail(std::string("cannot translate ") + std::string(name) + ": " + err);

		std::vector<std::byte> out;
		auto w = zenkit::Write::to(&out);
		writeChunk(w.get(), 0xB100, mrmSection(mrm));
		writeChunk(w.get(), 0xB1FF, {});

		const std::string base = upperBaseName(name.substr(prefix.size()));
		if (base.empty()) continue;
		const fs::path dst = outDir / (base + ".MRM");
		std::ofstream of(dst, std::ios::binary | std::ios::trunc);
		if (!of) return fail("cannot create " + dst.string());
		of.write(reinterpret_cast<const char*>(out.data()), std::streamsize(out.size()));
		of.close();
		if (!of) return fail("cannot write " + dst.string());
		++st.entries;
		st.bytes += out.size();
	}
	if (stats) *stats = st;
	return true;
}

} // namespace PortEngine
