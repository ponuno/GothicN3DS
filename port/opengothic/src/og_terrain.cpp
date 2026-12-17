#include "og_terrain.h"
#include "og_diag.h"

#include "resources.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace PortEngine {

namespace {

struct Tri {
	uint32_t key = 0;
	uint32_t vid[3] = {};
	uint32_t fid[3] = {};
};

static inline uint32_t hashKey(uint64_t k) {
	k ^= k >> 33;
	k *= 0xff51afd7ed558ccdull;
	k ^= k >> 33;
	return uint32_t(k);
}

static inline int8_t packNorm(float v) {
	v = std::clamp(v, -1.0f, 1.0f);
	int i = int(v * 127.0f + (v >= 0.0f ? 0.5f : -0.5f));
	return int8_t(std::clamp(i, -127, 127));
}

} // namespace

Terrain& terrain() {
	static Terrain t;
	return t;
}

void Terrain::clear() {
	vertices_.clear();
	indices_.clear();
	chunks_.clear();
	materials_.clear();
	loaded_.clear();
	for (int i = 0; i < 3; ++i) min_[i] = max_[i] = 0.0f;
	++revision_;
}

void Terrain::bounds(float mn[3], float mx[3]) const {
	for (int i = 0; i < 3; ++i) {
		mn[i] = min_[i];
		mx[i] = max_[i];
	}
}

Material* Terrain::getMaterial(uint32_t id) {
	if (id >= loaded_.size()) return nullptr;
	if (!loaded_[id]) {
		if (id >= materials_.size()) return nullptr;
		loaded_[id] = std::make_unique<Material>(materials_[id], true);
	}
	return loaded_[id].get();
}

void Terrain::build(const zenkit::Mesh& mesh) {
	clear();
	const auto& pos = mesh.vertices;
	const auto& feat = mesh.features;
	const auto& vi = mesh.polygons.vertex_indices;
	const auto& fi = mesh.polygons.feature_indices;
	const auto& mi = mesh.polygons.material_indices;
	ogDiag("terrain in pos=%u feat=%u vi=%u fi=%u mi=%u mats=%u",
	       unsigned(pos.size()), unsigned(feat.size()), unsigned(vi.size()), unsigned(fi.size()),
	       unsigned(mi.size()), unsigned(mesh.materials.size()));
	const size_t triCount = std::min(mi.size(), std::min(vi.size() / 3, fi.size() / 3));
	if (triCount == 0 || pos.empty() || feat.empty() || mesh.materials.empty()) return;

	float mn[3] = {pos[0].x, pos[0].y, pos[0].z};
	float mx[3] = {mn[0], mn[1], mn[2]};
	for (const auto& p : pos) {
		mn[0] = std::min(mn[0], p.x); mn[1] = std::min(mn[1], p.y); mn[2] = std::min(mn[2], p.z);
		mx[0] = std::max(mx[0], p.x); mx[1] = std::max(mx[1], p.y); mx[2] = std::max(mx[2], p.z);
	}
	for (int i = 0; i < 3; ++i) { min_[i] = mn[i]; max_[i] = mx[i]; }
	materials_ = mesh.materials;
	loaded_.resize(materials_.size());

	const float extX = std::max(1.0f, mx[0] - mn[0]);
	const float extZ = std::max(1.0f, mx[2] - mn[2]);
	const float cellSize = std::max(2000.0f, std::max(extX, extZ) / 32.0f);
	const int gridMax = 64;

	std::vector<Tri> tris;
	tris.reserve(triCount);
	const uint32_t matCount = uint32_t(materials_.size());
	for (size_t t = 0; t < triCount; ++t) {
		const uint32_t m = mi[t];
		if (m >= matCount) continue;
		const size_t i0 = t * 3;
		const uint32_t v0 = vi[i0 + 0], v1 = vi[i0 + 1], v2 = vi[i0 + 2];
		const uint32_t f0 = fi[i0 + 0], f1 = fi[i0 + 1], f2 = fi[i0 + 2];
		if (v0 >= pos.size() || v1 >= pos.size() || v2 >= pos.size()) continue;
		if (f0 >= feat.size() || f1 >= feat.size() || f2 >= feat.size()) continue;
		if (v0 == v1 || v1 == v2 || v0 == v2) continue;

		const auto& p0 = pos[v0];
		const auto& p1 = pos[v1];
		const auto& p2 = pos[v2];
		const float cx = (p0.x + p1.x + p2.x) * (1.0f / 3.0f);
		const float cz = (p0.z + p1.z + p2.z) * (1.0f / 3.0f);
		int gx = int((cx - mn[0]) / cellSize);
		int gz = int((cz - mn[2]) / cellSize);
		gx = std::clamp(gx, 0, gridMax - 1);
		gz = std::clamp(gz, 0, gridMax - 1);
		const uint32_t cell = uint32_t(gz * gridMax + gx);
		Tri tri;
		tri.key = cell * matCount + m;
		tri.vid[0] = v0; tri.vid[1] = v1; tri.vid[2] = v2;
		tri.fid[0] = f0; tri.fid[1] = f1; tri.fid[2] = f2;
		tris.push_back(tri);
	}
	ogDiag("terrain tris ready=%u", unsigned(tris.size()));
	if (tris.empty()) return;
	std::sort(tris.begin(), tris.end(), [](const Tri& a, const Tri& b) { return a.key < b.key; });

	constexpr size_t kMapSize = 8192;
	std::vector<uint64_t> mapKeys(kMapSize, ~uint64_t(0));
	std::vector<uint16_t> mapVals(kMapSize, 0);
	std::vector<uint32_t> mapTouched;
	mapTouched.reserve(4096);
	indices_.reserve(tris.size() * 3);
	vertices_.reserve(std::min<size_t>(tris.size() * 3, 330000u));
	chunks_.reserve(tris.size() / 4 + 1);
	std::vector<float> chunkPos;
	chunkPos.reserve(3072 * 3);

	size_t cur = 0;
	while (cur < tris.size()) {
		const uint32_t key = tris[cur].key;
		const uint32_t firstVertex = uint32_t(vertices_.size());
		const uint32_t firstIndex = uint32_t(indices_.size());
		float cmn[3] = {1e30f, 1e30f, 1e30f};
		float cmx[3] = {-1e30f, -1e30f, -1e30f};
		mapTouched.clear();
		chunkPos.clear();

		size_t k = cur;
		while (k < tris.size() && tris[k].key == key) {
			if (indices_.size() - firstIndex + 3 > 3072u || vertices_.size() - firstVertex + 3 > 3072u)
				break;
			const Tri& t = tris[k];
			uint16_t local[3] = {};
			bool ok = true;
			for (int c = 0; c < 3; ++c) {
				const uint64_t vkey = (uint64_t(t.vid[c]) << 32) | uint64_t(t.fid[c]);
				uint32_t slot = hashKey(vkey) & uint32_t(kMapSize - 1);
				while (mapKeys[slot] != ~uint64_t(0) && mapKeys[slot] != vkey)
					slot = (slot + 1) & uint32_t(kMapSize - 1);
				if (mapKeys[slot] == ~uint64_t(0)) {
					const uint32_t lid = uint32_t(vertices_.size() - firstVertex);
					if (lid >= 3072u) { ok = false; break; }
					mapKeys[slot] = vkey;
					mapVals[slot] = uint16_t(lid);
					mapTouched.push_back(slot);
					TerrainVertex tv {};
					const auto& p = pos[t.vid[c]];
					const auto& f = feat[t.fid[c]];
					tv.uv[0] = terrainFloatToHalf(f.texture.x);
					tv.uv[1] = terrainFloatToHalf(f.texture.y);
					const float nx = f.normal.x, ny = f.normal.y, nz = f.normal.z;
					const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
					if (len > 1e-6f) {
						tv.norm[0] = packNorm(nx / len);
						tv.norm[1] = packNorm(ny / len);
						tv.norm[2] = packNorm(nz / len);
					} else {
						tv.norm[1] = 127;
					}
					vertices_.push_back(tv);
					chunkPos.push_back(p.x); chunkPos.push_back(p.y); chunkPos.push_back(p.z);
					cmn[0] = std::min(cmn[0], p.x); cmn[1] = std::min(cmn[1], p.y); cmn[2] = std::min(cmn[2], p.z);
					cmx[0] = std::max(cmx[0], p.x); cmx[1] = std::max(cmx[1], p.y); cmx[2] = std::max(cmx[2], p.z);
				}
				local[c] = mapVals[slot];
			}
			if (!ok) break;
			indices_.push_back(local[0]);
			indices_.push_back(local[1]);
			indices_.push_back(local[2]);
			++k;
		}
		for (uint32_t slot : mapTouched) mapKeys[slot] = ~uint64_t(0);

		const uint32_t vcount = uint32_t(vertices_.size() - firstVertex);
		const uint32_t icount = uint32_t(indices_.size() - firstIndex);
		if (icount != 0) {
			TerrainChunk ch;
			ch.firstVertex = firstVertex;
			ch.vertexCount = vcount;
			ch.firstIndex = firstIndex;
			ch.indexCount = icount;
			ch.material = key % matCount;
			ch.center[0] = (cmn[0] + cmx[0]) * 0.5f;
			ch.center[1] = (cmn[1] + cmx[1]) * 0.5f;
			ch.center[2] = (cmn[2] + cmx[2]) * 0.5f;
			const float dx = cmx[0] - cmn[0], dy = cmx[1] - cmn[1], dz = cmx[2] - cmn[2];
			ch.radius = std::sqrt(dx * dx + dy * dy + dz * dz) * 0.5f;
			for (int c = 0; c < 3; ++c) {
				const float span = cmx[c] - cmn[c];
				ch.origin[c] = cmn[c];
				ch.scale[c] = span > 1e-6f ? span / 65535.0f : 0.0f;
			}
			for (uint32_t i = 0; i < vcount; ++i) {
				const float* p = &chunkPos[size_t(i) * 3];
				for (int c = 0; c < 3; ++c) {
					const float rel = ch.scale[c] > 0.0f ? (p[c] - ch.origin[c]) / ch.scale[c] : 0.0f;
					vertices_[size_t(firstVertex) + i].pos[c] = uint16_t(std::clamp(rel, 0.0f, 65535.0f) + 0.5f);
				}
			}
			chunks_.push_back(ch);
		}
		if (k == cur) ++k;
		cur = k;
	}
	ogDiag("terrain done chunks=%u verts=%u idx=%u", unsigned(chunks_.size()),
	       unsigned(vertices_.size()), unsigned(indices_.size()));
}

} // namespace PortEngine
