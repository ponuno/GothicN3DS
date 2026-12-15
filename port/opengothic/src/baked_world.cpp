// Baked world assets (G3WD world index, G3CH chunks, G3WN waynet) ->
// compiled ZenGin .ZEN files that unmodified OpenGothic's World loader reads.
#include "pak_vfs.h"
#include "g3ds/game.h"
#include "g3ds/pak.h"
#include "g3ds/world.h"

#include <zenkit/Archive.hh>
#include <zenkit/Mesh.hh>
#include <zenkit/Stream.hh>
#include <zenkit/World.hh>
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

bool translateWorld(g3::Pak& pak, const g3::PakEntry& worldEntry, std::vector<uint8_t>& zenOut,
                    std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	const std::string worldName = upperBaseName(pak.name(worldEntry));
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
	world.way_net = translateWayNet(pak, std::string(pak.name(worldEntry)));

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
