#pragma once

#include <zenkit/Material.hh>
#include <zenkit/Mesh.hh>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

class Material;

namespace PortEngine {

// Compact, platform-neutral landscape mesh. OpenGothic's PackedMesh keeps a
// fixed 64-vertex / 64-triangle meshlet layout (about 3.3 KB per meshlet even
// for a handful of triangles); full Gothic worlds split into thousands of
// material groups and do not fit the console heap in that layout.
struct TerrainVertex {
	uint16_t pos[3];
	uint16_t uv[2];
	int8_t norm[3];
	uint8_t pad;
};
static_assert(sizeof(TerrainVertex) == 14, "compact terrain vertex");

struct TerrainChunk {
	uint32_t firstVertex = 0;
	uint32_t vertexCount = 0;
	uint32_t firstIndex = 0;
	uint32_t indexCount = 0;
	uint32_t material = 0;
	float center[3] = {};
	float radius = 0.0f;
	float origin[3] = {};
	float scale[3] = {};
};

static inline uint16_t terrainFloatToHalf(float f) {
	uint32_t x = 0;
	std::memcpy(&x, &f, 4);
	const uint32_t sign = (x >> 16) & 0x8000u;
	const int32_t  exp  = int32_t((x >> 23) & 0xffu) - 127 + 15;
	const uint32_t mant = (x >> 13) & 0x3ffu;
	if (exp <= 0) {
		int32_t shift = 14 - exp;
		if (shift >= 11) return uint16_t(sign);
		uint32_t m = (0x400u | mant) >> shift;
		return uint16_t(sign | m);
	}
	if (exp >= 31) return uint16_t(sign | 0x7c00u);
	return uint16_t(sign | (uint32_t(exp) << 10) | mant);
}

static inline float terrainHalfToFloat(uint16_t h) {
	const uint32_t sign = (uint32_t(h) & 0x8000u) << 16;
	uint32_t exp = (h >> 10) & 0x1fu;
	uint32_t mant = h & 0x3ffu;
	uint32_t x = 0;
	if (exp == 0) {
		if (mant == 0) {
			x = sign;
		} else {
			exp = 1;
			while ((mant & 0x400u) == 0) { mant <<= 1; --exp; }
			mant &= 0x3ffu;
			x = sign | ((exp + 127 - 15) << 23) | (mant << 13);
		}
	} else if (exp == 31) {
		x = sign | 0x7f800000u | (mant << 13);
	} else {
		x = sign | ((exp + 127 - 15) << 23) | (mant << 13);
	}
	float f = 0.0f;
	std::memcpy(&f, &x, 4);
	return f;
}

class Terrain {
public:
	void clear();
	void build(const zenkit::Mesh& mesh);

	bool active() const { return !chunks_.empty(); }
	// Bumped whenever the terrain geometry is rebuilt (or cleared), so that
	// caches keyed by chunk index can be dropped/recreated safely.
	uint32_t revision() const { return revision_; }
	const std::vector<TerrainVertex>& vertices() const { return vertices_; }
	const std::vector<uint16_t>& indices() const { return indices_; }
	const std::vector<TerrainChunk>& chunks() const { return chunks_; }
	const std::vector<zenkit::Material>& rawMaterials() const { return materials_; }
	Material* getMaterial(uint32_t id);

	void bounds(float mn[3], float mx[3]) const;

private:
	std::vector<TerrainVertex> vertices_;
	std::vector<uint16_t> indices_;
	std::vector<TerrainChunk> chunks_;
	std::vector<zenkit::Material> materials_;
	std::vector<std::unique_ptr<Material>> loaded_;
	float min_[3] = {};
	float max_[3] = {};
	uint32_t revision_ = 0;
};

Terrain& terrain();

} // namespace PortEngine
