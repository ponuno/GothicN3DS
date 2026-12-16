#include "og_presenter.h"
#include "og_terrain.h"
#include "port_engine.h"
#include "gfx.h"
#include "g3ds/math.h"
#include "settings.h"

#include "camera.h"
#include "graphics/drawbuckets.h"
#include "graphics/drawclusters.h"
#include "graphics/mesh/submesh/animmesh.h"
#include "graphics/mesh/submesh/packedmesh.h"
#include "graphics/mesh/submesh/staticmesh.h"
#include "graphics/worldview.h"
#include "resources.h"
#include "world/world.h"

#include <Tempest/StorageBuffer>
#include <Tempest/Texture2d>
#include <Tempest/Vec>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace PortEngine {

namespace {

constexpr uint32_t kOgMaxVerts = 3072;
constexpr uint32_t kOgMaxIndices = 3072;
constexpr size_t kCacheBudget = 12u << 20;

static_assert(sizeof(Resources::Vertex) == 36, "OpenGothic static vertex layout");
static_assert(sizeof(Resources::VertexA) == 92, "OpenGothic skinned vertex layout");

struct StaticVert {
	float pos[3];
	float norm[3];
	float uv[2];
};

struct SkinVert {
	float norm[3];
	float uv[2];
	float pos[4][3];
	uint8_t bone[4];
	float weight[4];
};

struct Slice {
	bool anim = false;
	uint32_t bonesCount = 0;
	std::vector<StaticVert> sv;
	std::vector<uint32_t> si;
	std::vector<SkinVert> av;
	std::vector<uint32_t> ai;

	size_t bytes() const {
		return sv.capacity() * sizeof(StaticVert) + si.capacity() * sizeof(uint32_t) +
		       av.capacity() * sizeof(SkinVert) + ai.capacity() * sizeof(uint32_t);
	}
};

struct CacheKey {
	uint32_t bucket = 0;
	uint32_t firstMeshlet = 0;
	uint32_t meshletCount = 0;
	bool operator==(const CacheKey& o) const {
		return bucket == o.bucket && firstMeshlet == o.firstMeshlet && meshletCount == o.meshletCount;
	}
};

struct CacheKeyHash {
	size_t operator()(const CacheKey& k) const {
		uint64_t h = uint64_t(k.bucket) * 0x9E3779B97F4A7C15ull;
		h ^= uint64_t(k.firstMeshlet) * 0xBF58476D1CE4E5B9ull + (h << 6) + (h >> 2);
		h ^= uint64_t(k.meshletCount) * 0x94D049BB133111EBull + (h << 6) + (h >> 2);
		return size_t(h ^ (h >> 32));
	}
};

struct CachedMesh;

struct DrawItem {
	const DrawBuckets::Bucket* bucket = nullptr;
	const DrawClusters::Cluster* cluster = nullptr;
	uint32_t bucketId = 0;
	bool anim = false;
	bool landscape = false;
	bool blended = false;
	uint32_t gfxFlags = 0;
	float opacity = 1.0f;
	float dist2 = 0.0f;
	g3::gfx::Texture* tex = nullptr;
	CachedMesh* cached = nullptr;
	Slice* slice = nullptr;
	uint32_t clusterIndex = 0;
};

static float rdF32(const uint8_t* p) {
	float v = 0.0f;
	std::memcpy(&v, p, sizeof(v));
	return v;
}

static uint32_t rdU32(const uint8_t* p) {
	uint32_t v = 0;
	std::memcpy(&v, p, sizeof(v));
	return v;
}

static void transformPos(const float m[12], const float p[3], float out[3]) {
	out[0] = m[0] * p[0] + m[3] * p[1] + m[6] * p[2] + m[9];
	out[1] = m[1] * p[0] + m[4] * p[1] + m[7] * p[2] + m[10];
	out[2] = m[2] * p[0] + m[5] * p[1] + m[8] * p[2] + m[11];
}

static void normalizeNorm(float n[3]) {
	const float l2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
	if (l2 <= 1e-12f) {
		n[0] = 0.0f; n[1] = 1.0f; n[2] = 0.0f;
		return;
	}
	// Most normals are already unit length (rotation-only instance matrices
	// and landscape normals): avoid a slow VFP sqrt and division per vertex.
	if (l2 >= 0.98f && l2 <= 1.02f) {
		return;
	}
	const float inv = 1.0f / std::sqrt(l2);
	n[0] *= inv; n[1] *= inv; n[2] *= inv;
}

static void transformNorm(const float m[12], const float n[3], float out[3]) {
	out[0] = m[0] * n[0] + m[3] * n[1] + m[6] * n[2];
	out[1] = m[1] * n[0] + m[4] * n[1] + m[7] * n[2];
	out[2] = m[2] * n[0] + m[5] * n[1] + m[8] * n[2];
	normalizeNorm(out);
}

static void transformBone(const float* m, const float p[3], float out[3]) {
	// Tempest::Matrix4x4 stores transposed column-vector data: the four
	// multipliers for x are at 0, 4, 8, 12 (same convention as the CPU
	// Tempest adapter used for skinned meshlets).
	out[0] = m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12];
	out[1] = m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13];
	out[2] = m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14];
}

static bool decodeStatic(const StaticMesh* mesh, uint32_t firstMeshlet, uint32_t meshletCount, Slice& out) {
	if (mesh == nullptr) return false;
	const uint8_t* vbo = nullptr;
	const uint8_t* ibo = nullptr;
	size_t vboBytes = 0, iboBytes = 0;
	std::vector<uint8_t> vertexData, indexData;
	vbo = PortEngine::tempestBufferData(mesh->vbo, &vboBytes, &vertexData);
	ibo = PortEngine::tempestBufferData(mesh->ibo, &iboBytes, &indexData);
	if (vbo == nullptr || ibo == nullptr) return false;
	const uint32_t meshletVerts = PackedMesh::MaxVert;
	const uint32_t meshletIndices = PackedMesh::MaxInd;
	for (uint32_t mi = 0; mi < meshletCount; ++mi) {
		const uint64_t m = uint64_t(firstMeshlet) + mi;
		const uint64_t ib = m * meshletIndices * 4u;
		if (ib + uint64_t(meshletIndices) * 4u > iboBytes) break;
		uint16_t remap[PackedMesh::MaxVert];
		std::memset(remap, 0xff, sizeof(remap));
		for (uint32_t p = 0; p < 64; ++p) {
			const uint32_t i0 = rdU32(ibo + ib + size_t(p) * 12u + 0u);
			const uint32_t i1 = rdU32(ibo + ib + size_t(p) * 12u + 4u);
			const uint32_t i2 = rdU32(ibo + ib + size_t(p) * 12u + 8u);
			if (i0 == i1 || i1 == i2 || i0 == i2) continue;
			uint32_t glob[3] = {i0, i1, i2};
			bool ok = true;
			uint16_t localIdx[3] = {};
			for (int k = 0; k < 3; ++k) {
				// PackedMesh flushes 64 vertices per meshlet; indices are global
				// vertex numbers. Accept local ones too for robustness.
				uint32_t local = 0xFFFFFFFFu;
				if (glob[k] >= m * meshletVerts && glob[k] < m * meshletVerts + meshletVerts)
					local = uint32_t(glob[k] - m * meshletVerts);
				else if (glob[k] < meshletVerts)
					local = glob[k];
				if (local == 0xFFFFFFFFu) { ok = false; break; }
				if (remap[local] == 0xFFFF) {
					const uint64_t vg = m * meshletVerts + local;
					if ((vg + 1u) * sizeof(Resources::Vertex) > vboBytes || out.sv.size() >= 65000u) {
						ok = false;
						break;
					}
					const uint8_t* vp = vbo + size_t(vg) * sizeof(Resources::Vertex);
					StaticVert sv {};
					sv.pos[0] = rdF32(vp + 0 * 4); sv.pos[1] = rdF32(vp + 1 * 4); sv.pos[2] = rdF32(vp + 2 * 4);
					sv.norm[0] = rdF32(vp + 3 * 4); sv.norm[1] = rdF32(vp + 4 * 4); sv.norm[2] = rdF32(vp + 5 * 4);
					sv.uv[0] = rdF32(vp + 6 * 4); sv.uv[1] = rdF32(vp + 7 * 4);
					remap[local] = uint16_t(out.sv.size());
					out.sv.push_back(sv);
				}
				localIdx[k] = remap[local];
			}
			if (!ok) continue;
			out.si.push_back(localIdx[0]);
			out.si.push_back(localIdx[1]);
			out.si.push_back(localIdx[2]);
		}
	}
	return !out.si.empty();
}

static bool decodeAnim(const AnimMesh* mesh, uint32_t firstMeshlet, uint32_t meshletCount, Slice& out) {
	if (mesh == nullptr) return false;
	size_t vboBytes = 0, iboBytes = 0;
	std::vector<uint8_t> vertexData, indexData;
	const uint8_t* vbo = PortEngine::tempestBufferData(mesh->vbo, &vboBytes, &vertexData);
	const uint8_t* ibo = PortEngine::tempestBufferData(mesh->ibo, &iboBytes, &indexData);
	if (vbo == nullptr || ibo == nullptr) return false;
	out.bonesCount = uint32_t(mesh->bonesCount);
	const uint32_t meshletVerts = PackedMesh::MaxVert;
	const uint32_t meshletIndices = PackedMesh::MaxInd;
	for (uint32_t mi = 0; mi < meshletCount; ++mi) {
		const uint64_t m = uint64_t(firstMeshlet) + mi;
		const uint64_t ib = m * meshletIndices * 4u;
		if (ib + uint64_t(meshletIndices) * 4u > iboBytes) break;
		uint16_t remap[PackedMesh::MaxVert];
		std::memset(remap, 0xff, sizeof(remap));
		for (uint32_t p = 0; p < 64; ++p) {
			const uint32_t i0 = rdU32(ibo + ib + size_t(p) * 12u + 0u);
			const uint32_t i1 = rdU32(ibo + ib + size_t(p) * 12u + 4u);
			const uint32_t i2 = rdU32(ibo + ib + size_t(p) * 12u + 8u);
			if (i0 == i1 || i1 == i2 || i0 == i2) continue;
			uint32_t glob[3] = {i0, i1, i2};
			bool ok = true;
			uint16_t localIdx[3] = {};
			for (int k = 0; k < 3; ++k) {
				uint32_t local = 0xFFFFFFFFu;
				if (glob[k] >= m * meshletVerts && glob[k] < m * meshletVerts + meshletVerts)
					local = uint32_t(glob[k] - m * meshletVerts);
				else if (glob[k] < meshletVerts)
					local = glob[k];
				if (local == 0xFFFFFFFFu) { ok = false; break; }
				if (remap[local] == 0xFFFF) {
					const uint64_t vg = m * meshletVerts + local;
					if ((vg + 1u) * sizeof(Resources::VertexA) > vboBytes || out.av.size() >= 65000u) {
						ok = false;
						break;
					}
					const uint8_t* vp = vbo + size_t(vg) * sizeof(Resources::VertexA);
					SkinVert sv {};
					sv.norm[0] = rdF32(vp + 0 * 4); sv.norm[1] = rdF32(vp + 1 * 4); sv.norm[2] = rdF32(vp + 2 * 4);
					sv.uv[0] = rdF32(vp + 3 * 4); sv.uv[1] = rdF32(vp + 4 * 4);
					for (int j = 0; j < 4; ++j) {
						sv.pos[j][0] = rdF32(vp + size_t(6 + j * 3 + 0) * 4);
						sv.pos[j][1] = rdF32(vp + size_t(6 + j * 3 + 1) * 4);
						sv.pos[j][2] = rdF32(vp + size_t(6 + j * 3 + 2) * 4);
						sv.weight[j] = rdF32(vp + size_t(19 + j) * 4);
					}
					std::memcpy(sv.bone, vp + 18 * 4, 4);
					remap[local] = uint16_t(out.av.size());
					out.av.push_back(sv);
				}
				localIdx[k] = remap[local];
			}
			if (!ok) continue;
			out.ai.push_back(localIdx[0]);
			out.ai.push_back(localIdx[1]);
			out.ai.push_back(localIdx[2]);
		}
	}
	return !out.ai.empty();
}

struct InstDesc {
	float m[12] = {};
	float fatness = 0.0f;
	uint32_t animPtr = 0;
};

static bool readInst(const uint8_t* buf, size_t size, uint32_t id, InstDesc& out) {
	if (id == 0xFFFFFFFFu) return false;
	const size_t off = size_t(id) * 64u;
	if (buf == nullptr || off + 64u > size) return false;
	std::memcpy(out.m, buf + off, 48);
	out.fatness = rdF32(buf + off + 48);
	out.animPtr = rdU32(buf + off + 52);
	return true;
}

struct MeshKey {
	uint32_t bucket = 0;
	uint32_t firstMeshlet = 0;
	uint32_t meshletCount = 0;
	uint32_t instanceId = 0;
	bool operator==(const MeshKey& o) const {
		return bucket == o.bucket && firstMeshlet == o.firstMeshlet &&
		       meshletCount == o.meshletCount && instanceId == o.instanceId;
	}
};

struct MeshKeyHash {
	size_t operator()(const MeshKey& k) const {
		uint64_t h = uint64_t(k.bucket) * 0x9E3779B97F4A7C15ull;
		h ^= uint64_t(k.firstMeshlet) * 0xBF58476D1CE4E5B9ull + (h << 6) + (h >> 2);
		h ^= uint64_t(k.meshletCount) * 0x94D049BB133111EBull + (h << 6) + (h >> 2);
		h ^= uint64_t(k.instanceId) * 0xD6E8FEB86659FD93ull + (h << 6) + (h >> 2);
		return size_t(h ^ (h >> 32));
	}
};

struct CachedMesh {
	std::vector<g3::WorldVertex> verts;
	std::vector<uint16_t> indices;
	bool hasInst = false;
	float instM[12] = {};
	float fatness = 0.0f;
	uint32_t vertexCount = 0;
	uint32_t indexCount = 0;
	uint32_t lightGen = 0;
	uint32_t lastFrame = 0;
	uint32_t revision = 0;
	size_t bytes = 0;
	MeshKey key;
	uint32_t lastInstChangeFrame = 0;
	g3::gfx::Mesh* skinMesh = nullptr;
	float skinCenter[3] = {0.0f, 0.0f, 0.0f};
	float skinScale = 1.0f;
	bool valid = false;
	bool streaming = false;
};

constexpr size_t kMeshCacheBudget = 5u << 20;

inline int16_t cachePackI16(float v) {
	int i = int(v + (v >= 0.0f ? 0.5f : -0.5f));
	if (i > 32767) i = 32767;
	if (i < -32767) i = -32767;
	return int16_t(i);
}
inline uint8_t cachePackU8(float v) { return uint8_t(int(v * 255.0f + 0.5f)); }

} // namespace

struct OpenGothicPresenter::Impl {
	struct Light {
		float dir[3] = {0, 1, 0};
		float sun[3] = {1, 1, 1};
		float sunK[3] = {0.85f, 0.85f, 0.85f};
		float amb[3] = {0.21f, 0.21f, 0.21f};
	} light;

	std::unordered_map<CacheKey, Slice, CacheKeyHash> cache;
	std::vector<CachedMesh> meshSlots;
	size_t meshCacheBytes = 0;
	std::vector<g3::WorldVertex> packVerts;
	std::vector<uint16_t> packIndices;
	Light appliedLight;
	bool hasAppliedLight = false;
	uint32_t lightGeneration = 1;
	uint32_t frameSerial = 0;
	float sceneOrigin[3] = {0.0f, 0.0f, 0.0f};
	float sceneScale = 1.0f / 1024.0f;
	std::vector<DrawItem> opaque;
	std::vector<DrawItem> blended;
	std::vector<DrawItem*> cachedItems;
	struct BucketTex {
		const Tempest::Texture2d* src = nullptr;
		g3::gfx::Texture* tex = nullptr;
	};
	std::vector<BucketTex> bucketTex;
	struct StaticRange {
		g3::gfx::Texture* tex = nullptr;
		uint32_t flags = 0;
		float opacity = 1.0f;
		uint32_t first = 0;
		uint32_t count = 0;
	};
	struct StaticBatch {
		g3::gfx::Mesh* mesh = nullptr;
		std::vector<StaticRange> ranges;
		uint64_t hash = 0;
		uint32_t itemCount = 0;
		uint32_t lightGen = 0;
		uint32_t totalVerts = 0;
		uint32_t totalIndices = 0;
	};
	StaticBatch staticBatch;
	std::vector<g3::WorldVertex> mergeVerts;
	std::vector<uint16_t> mergeIndices;
	struct PendingRange {
		g3::gfx::Texture* tex = nullptr;
		uint32_t flags = 0;
		float opacity = 1.0f;
		uint32_t first = 0;
		uint32_t count = 0;
	};
	std::vector<PendingRange> animRanges;
	std::vector<g3::gfx::OgVertex> frameVerts;
	std::vector<g3::gfx::OgVertex> terrainVerts;
	std::vector<uint32_t> terrainOpaque;
	std::vector<uint32_t> terrainBlended;
	std::vector<float> boneScratch;
	// Scratch storage for emit(); reused across clusters to keep the per-frame
	// heap traffic near zero.
	std::vector<uint16_t> emitSmall;
	std::vector<uint16_t> emitRemap;
	std::vector<uint32_t> emitTouched;
	std::vector<g3::gfx::OgVertex> emitChunk;
	std::vector<uint16_t> emitCidx;
	const World* cachedWorld = nullptr;
	PresenterStats stats;
	size_t cacheBytes = 0;

	void clearStaticBatch() {
		if (staticBatch.mesh != nullptr) g3::gfx::meshDestroy(staticBatch.mesh);
		staticBatch.mesh = nullptr;
		staticBatch.ranges.clear();
		staticBatch.hash = 0;
		staticBatch.itemCount = 0;
		staticBatch.lightGen = 0;
		staticBatch.totalVerts = 0;
		staticBatch.totalIndices = 0;
	}

	void clearMeshCache() {
		clearStaticBatch();
		for (CachedMesh& cm : meshSlots)
			if (cm.skinMesh != nullptr) g3::gfx::meshDestroy(cm.skinMesh);
		meshSlots.clear();
		meshCacheBytes = 0;
	}

	void computeSceneFrame(const DrawClusters& clustersConst) {
		DrawClusters& clusters = const_cast<DrawClusters&>(clustersConst);
		float lo[3] = {1e30f, 1e30f, 1e30f};
		float hi[3] = {-1e30f, -1e30f, -1e30f};
		bool any = false;
		for (size_t i = 0; i < clusters.size(); ++i) {
			const DrawClusters::Cluster& c = clusters[i];
			if (!(c.r > 0.0f)) continue;
			const float p[3] = {c.pos.x, c.pos.y, c.pos.z};
			for (int k = 0; k < 3; ++k) {
				if (!(p[k] > -1e20f && p[k] < 1e20f)) continue;
				lo[k] = std::min(lo[k], p[k] - c.r);
				hi[k] = std::max(hi[k], p[k] + c.r);
			}
			any = true;
		}
		if (!any) {
			sceneOrigin[0] = sceneOrigin[1] = sceneOrigin[2] = 0.0f;
			sceneScale = 1.0f / 1024.0f;
			return;
		}
		float extent = 0.0f;
		for (int k = 0; k < 3; ++k) {
			sceneOrigin[k] = (lo[k] + hi[k]) * 0.5f;
			extent = std::max(extent, hi[k] - lo[k]);
		}
		extent = extent * 1.12f + 1000.0f;
		sceneScale = extent / 60000.0f;
		if (sceneScale < 1.0f / 16384.0f) sceneScale = 1.0f / 16384.0f;
	}

	void reset() {
		bucketTex.clear();
		clearMeshCache();
		cache.clear();
		opaque.clear();
		blended.clear();
		frameVerts.clear();
		terrainVerts.clear();
		terrainOpaque.clear();
		terrainBlended.clear();
		boneScratch.clear();
		emitSmall.clear();
		emitRemap.clear();
		emitTouched.clear();
		emitChunk.clear();
		emitCidx.clear();
		packVerts.clear();
		packIndices.clear();
		mergeVerts.clear();
		mergeIndices.clear();
		animRanges.clear();
		cache.reserve(512);
		cachedWorld = nullptr;
		cacheBytes = 0;
		hasAppliedLight = false;
		lightGeneration = 1;
		frameSerial = 0;
		stats = PresenterStats {};
	}

	Slice* getSlice(const DrawItem& item) {
		CacheKey key {item.bucketId, item.cluster->firstMeshlet, item.cluster->meshletCount};
		auto it = cache.find(key);
		if (it != cache.end()) return &it->second;
		Slice s;
		bool ok = false;
		if (item.anim)
			ok = decodeAnim(item.bucket->animMesh, key.firstMeshlet, key.meshletCount, s);
		else
			ok = decodeStatic(item.bucket->staticMesh, key.firstMeshlet, key.meshletCount, s);
		if (!ok) return nullptr;
		s.anim = item.anim;
		Slice& ref = cache.emplace(key, std::move(s)).first->second;
		cacheBytes += ref.bytes();
		return &ref;
	}

	static float lightDiff(const Light& a, const Light& b) {
		float d = 0.0f;
		for (int i = 0; i < 3; ++i) {
			d = std::max(d, std::fabs(a.dir[i] - b.dir[i]));
			d = std::max(d, std::fabs(a.sunK[i] - b.sunK[i]));
			d = std::max(d, std::fabs(a.amb[i] - b.amb[i]));
		}
		return d;
	}

	void updateLight(WorldView& view) {
		Light next;
		Tempest::Vec3 d = view.mainLight().dir();
		const float dl = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
		if (dl > 1e-8f) {
			next.dir[0] = d.x / dl; next.dir[1] = d.y / dl; next.dir[2] = d.z / dl;
		} else {
			next.dir[0] = 0.35f; next.dir[1] = 0.80f; next.dir[2] = 0.45f;
		}
		Tempest::Vec3 sc = view.mainLight().color();
		const float sm = std::max(std::fabs(sc.x), std::max(std::fabs(sc.y), std::fabs(sc.z)));
		if (sm > 1e-8f) {
			next.sun[0] = std::clamp(sc.x / sm, 0.0f, 1.0f);
			next.sun[1] = std::clamp(sc.y / sm, 0.0f, 1.0f);
			next.sun[2] = std::clamp(sc.z / sm, 0.0f, 1.0f);
		} else {
			next.sun[0] = next.sun[1] = next.sun[2] = 1.0f;
		}
		Tempest::Vec3 ac = view.ambientLight();
		const float am = std::max(std::fabs(ac.x), std::max(std::fabs(ac.y), std::fabs(ac.z)));
		if (am > 1e-8f) {
			next.amb[0] = std::clamp(0.42f * ac.x / am, 0.0f, 1.0f);
			next.amb[1] = std::clamp(0.42f * ac.y / am, 0.0f, 1.0f);
			next.amb[2] = std::clamp(0.42f * ac.z / am, 0.0f, 1.0f);
		} else {
			next.amb[0] = next.amb[1] = next.amb[2] = 0.0f;
		}
		for (int ch = 0; ch < 3; ++ch) next.sunK[ch] = next.sun[ch] * 0.85f;
		light = next;
		if (!hasAppliedLight || lightDiff(light, appliedLight) > 0.02f) {
			appliedLight = light;
			hasAppliedLight = true;
			++lightGeneration;
		}
	}

	static void shadeWith(const Light& L, const float n[3], float out[3]) {
		const float dot = n[0] * L.dir[0] + n[1] * L.dir[1] + n[2] * L.dir[2];
		const float ndl = dot > 0.0f ? dot : 0.0f;
		const float hemi = 0.75f + 0.25f * n[1];
		float v = L.amb[0] * hemi + L.sunK[0] * ndl;
		v = v < 0.0f ? 0.0f : v; out[0] = v > 1.0f ? 1.0f : v;
		v = L.amb[1] * hemi + L.sunK[1] * ndl;
		v = v < 0.0f ? 0.0f : v; out[1] = v > 1.0f ? 1.0f : v;
		v = L.amb[2] * hemi + L.sunK[2] * ndl;
		v = v < 0.0f ? 0.0f : v; out[2] = v > 1.0f ? 1.0f : v;
	}

	void shade(const float n[3], float out[3]) const {
		shadeWith(light, n, out);
	}

	void emit(const std::vector<g3::gfx::OgVertex>& verts, const uint32_t* idx, size_t idxCount) {
		if (idxCount < 3 || verts.empty()) return;
		if (verts.size() <= kOgMaxVerts && idxCount <= kOgMaxIndices) {
			emitSmall.resize(idxCount);
			for (size_t i = 0; i < idxCount; ++i) {
				if (idx[i] >= verts.size()) return;
				emitSmall[i] = uint16_t(idx[i]);
			}
			g3::gfx::ogMesh(verts.data(), uint32_t(verts.size()), emitSmall.data(), uint32_t(emitSmall.size()));
			stats.triangles += uint32_t(idxCount / 3);
			stats.vertices += uint32_t(verts.size());
			return;
		}
		// Large slices are streamed in chunks that fit PICA's 3072-element
		// batch buffers. Re-map source vertices per chunk.
		emitRemap.assign(verts.size(), 0xFFFF);
		emitTouched.clear();
		emitChunk.clear();
		emitCidx.clear();
		emitChunk.reserve(kOgMaxVerts);
		emitCidx.reserve(kOgMaxIndices);
		emitTouched.reserve(1024);
		auto remap = emitRemap.data();
		auto flush = [&]() {
			if (emitCidx.empty()) return;
			g3::gfx::ogMesh(emitChunk.data(), uint32_t(emitChunk.size()), emitCidx.data(),
			                uint32_t(emitCidx.size()));
			stats.triangles += uint32_t(emitCidx.size() / 3);
			stats.vertices += uint32_t(emitChunk.size());
			for (uint32_t t : emitTouched) remap[t] = 0xFFFF;
			emitTouched.clear();
			emitChunk.clear();
			emitCidx.clear();
		};
		for (size_t t = 0; t + 2 < idxCount; t += 3) {
			const uint32_t i0 = idx[t], i1 = idx[t + 1], i2 = idx[t + 2];
			if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) continue;
			const uint32_t src[3] = {i0, i1, i2};
			uint32_t newCount = 0;
			for (int k = 0; k < 3; ++k)
				if (remap[src[k]] == 0xFFFF) ++newCount;
			if (emitCidx.size() + 3 > kOgMaxIndices || emitChunk.size() + newCount > kOgMaxVerts) {
				flush();
				newCount = 0;
				for (int k = 0; k < 3; ++k)
					if (remap[src[k]] == 0xFFFF) ++newCount;
				if (newCount > kOgMaxVerts) continue;
			}
			for (int k = 0; k < 3; ++k) {
				if (remap[src[k]] == 0xFFFF) {
					const uint16_t local = uint16_t(emitChunk.size());
					remap[src[k]] = local;
					emitTouched.push_back(src[k]);
					emitChunk.push_back(verts[src[k]]);
				}
				emitCidx.push_back(remap[src[k]]);
			}
		}
		flush();
	}

	void drawStatic(const DrawItem& item, const Slice& slice, const uint8_t* instBuf, size_t instBytes,
	                bool hasInst) {
		if (slice.sv.empty() || slice.si.empty()) return;
		InstDesc inst {};
		if (hasInst && !readInst(instBuf, instBytes, item.cluster->instanceId, inst)) return;
		g3::gfx::OgMeshSlice direct;
		const bool directOk = slice.sv.size() <= kOgMaxVerts && slice.si.size() <= kOgMaxIndices &&
		                      g3::gfx::ogMeshBegin(uint32_t(slice.sv.size()), uint32_t(slice.si.size()), &direct);
		if (!directOk) {
			frameVerts.resize(slice.sv.size());
			direct.verts = frameVerts.data();
		}
		g3::gfx::OgVertex* dst = direct.verts;
		if (!hasInst) {
			// Landscape: vertices are already in world space and share one
			// lighting state; no per-vertex branches for instance/fatness.
			for (size_t i = 0; i < slice.sv.size(); ++i) {
				const StaticVert& sv = slice.sv[i];
				float wn[3] = {sv.norm[0], sv.norm[1], sv.norm[2]};
				normalizeNorm(wn);
				g3::gfx::OgVertex& ov = dst[i];
				ov.pos[0] = sv.pos[0]; ov.pos[1] = sv.pos[1]; ov.pos[2] = sv.pos[2];
				ov.u = sv.uv[0]; ov.v = sv.uv[1];
				float c[3];
				shade(wn, c);
				ov.r = c[0]; ov.g = c[1]; ov.b = c[2]; ov.a = 1.0f;
			}
		} else {
			const float* m = inst.m;
			const float fatness = inst.fatness;
			if (fatness == 0.0f) {
				for (size_t i = 0; i < slice.sv.size(); ++i) {
					const StaticVert& sv = slice.sv[i];
					float wp[3], wn[3];
					transformPos(m, sv.pos, wp);
					transformNorm(m, sv.norm, wn);
					g3::gfx::OgVertex& ov = dst[i];
					ov.pos[0] = wp[0]; ov.pos[1] = wp[1]; ov.pos[2] = wp[2];
					ov.u = sv.uv[0]; ov.v = sv.uv[1];
					float c[3];
					shade(wn, c);
					ov.r = c[0]; ov.g = c[1]; ov.b = c[2]; ov.a = 1.0f;
				}
			} else {
				for (size_t i = 0; i < slice.sv.size(); ++i) {
					const StaticVert& sv = slice.sv[i];
					float wp[3], wn[3];
					transformPos(m, sv.pos, wp);
					transformNorm(m, sv.norm, wn);
					wp[0] += wn[0] * fatness; wp[1] += wn[1] * fatness; wp[2] += wn[2] * fatness;
					g3::gfx::OgVertex& ov = dst[i];
					ov.pos[0] = wp[0]; ov.pos[1] = wp[1]; ov.pos[2] = wp[2];
					ov.u = sv.uv[0]; ov.v = sv.uv[1];
					float c[3];
					shade(wn, c);
					ov.r = c[0]; ov.g = c[1]; ov.b = c[2]; ov.a = 1.0f;
				}
			}
		}
		if (directOk) {
			const uint16_t base = direct.vertexBase;
			const uint32_t* si = slice.si.data();
			for (size_t i = 0; i < slice.si.size(); ++i) direct.indices[i] = uint16_t(base + si[i]);
			g3::gfx::ogMeshCommit(uint32_t(slice.sv.size()), uint32_t(slice.si.size()));
			stats.triangles += uint32_t(slice.si.size() / 3);
			stats.vertices += uint32_t(slice.sv.size());
		} else {
			emit(frameVerts, slice.si.data(), slice.si.size());
		}
	}

	void drawAnim(const DrawItem& item, const Slice& slice, const uint8_t* instBuf, size_t instBytes) {
		if (slice.av.empty() || slice.ai.empty()) return;
		InstDesc inst {};
		if (!readInst(instBuf, instBytes, item.cluster->instanceId, inst)) return;
		const uint32_t bonesCount = slice.bonesCount;
		if (bonesCount == 0) return;
		const size_t boneOff = size_t(inst.animPtr) * 64u;
		const size_t boneBytes = size_t(bonesCount) * 64u;
		if (boneOff + boneBytes > instBytes) return;
		boneScratch.resize(boneBytes / 4u);
		std::memcpy(boneScratch.data(), instBuf + boneOff, boneBytes);
		g3::gfx::OgMeshSlice direct;
		const bool directOk = slice.av.size() <= kOgMaxVerts && slice.ai.size() <= kOgMaxIndices &&
		                      g3::gfx::ogMeshBegin(uint32_t(slice.av.size()), uint32_t(slice.ai.size()), &direct);
		if (!directOk) {
			frameVerts.resize(slice.av.size());
			direct.verts = frameVerts.data();
		}
		g3::gfx::OgVertex* dst = direct.verts;
		for (size_t i = 0; i < slice.av.size(); ++i) {
			const SkinVert& sv = slice.av[i];
			float wp[3] = {0, 0, 0};
			for (int k = 0; k < 4; ++k) {
				const float w = sv.weight[k];
				if (w == 0.0f) continue;
				if (sv.bone[k] >= bonesCount) continue;
				float tp[3];
				transformBone(boneScratch.data() + size_t(sv.bone[k]) * 16u, sv.pos[k], tp);
				wp[0] += tp[0] * w; wp[1] += tp[1] * w; wp[2] += tp[2] * w;
			}
			float wn[3];
			transformNorm(inst.m, sv.norm, wn);
			if (inst.fatness != 0.0f) {
				wp[0] += wn[0] * inst.fatness; wp[1] += wn[1] * inst.fatness; wp[2] += wn[2] * inst.fatness;
			}
			g3::gfx::OgVertex& ov = dst[i];
			ov.pos[0] = wp[0]; ov.pos[1] = wp[1]; ov.pos[2] = wp[2];
			ov.u = sv.uv[0]; ov.v = sv.uv[1];
			float c[3];
			shade(wn, c);
			ov.r = c[0]; ov.g = c[1]; ov.b = c[2]; ov.a = 1.0f;
		}
		if (directOk) {
			const uint16_t base = direct.vertexBase;
			const uint32_t* ai = slice.ai.data();
			for (size_t i = 0; i < slice.ai.size(); ++i) direct.indices[i] = uint16_t(base + ai[i]);
			g3::gfx::ogMeshCommit(uint32_t(slice.av.size()), uint32_t(slice.ai.size()));
			stats.triangles += uint32_t(slice.ai.size() / 3);
			stats.vertices += uint32_t(slice.av.size());
		} else {
			emit(frameVerts, slice.ai.data(), slice.ai.size());
		}
	}

	void setCachedBytes(CachedMesh& cm) {
		const size_t nb = cm.verts.capacity() * sizeof(g3::WorldVertex) +
		                  cm.indices.capacity() * sizeof(uint16_t);
		if (nb >= cm.bytes) meshCacheBytes += nb - cm.bytes;
		else meshCacheBytes -= cm.bytes - nb;
		cm.bytes = nb;
	}

	bool writeStaticPacked(CachedMesh& cm, const Slice& slice, bool hasInst, const InstDesc& inst) {
		cm.verts.resize(slice.sv.size());
		cm.indices.resize(slice.si.size());
		const float inv = 1.0f / sceneScale;
		const float ox = sceneOrigin[0], oy = sceneOrigin[1], oz = sceneOrigin[2];
		for (size_t i = 0; i < slice.sv.size(); ++i) {
			const StaticVert& sv = slice.sv[i];
			float wp[3], wn[3];
			if (!hasInst) {
				wp[0] = sv.pos[0]; wp[1] = sv.pos[1]; wp[2] = sv.pos[2];
				wn[0] = sv.norm[0]; wn[1] = sv.norm[1]; wn[2] = sv.norm[2];
				normalizeNorm(wn);
			} else {
				transformPos(inst.m, sv.pos, wp);
				transformNorm(inst.m, sv.norm, wn);
				if (inst.fatness != 0.0f) {
					wp[0] += wn[0] * inst.fatness; wp[1] += wn[1] * inst.fatness; wp[2] += wn[2] * inst.fatness;
				}
			}
			g3::WorldVertex& w = cm.verts[i];
			w.x = cachePackI16((wp[0] - ox) * inv);
			w.y = cachePackI16((wp[1] - oy) * inv);
			w.z = cachePackI16((wp[2] - oz) * inv);
			w.w = 1;
			const float u = sv.uv[0] - 32.0f * float(int(sv.uv[0] * (1.0f / 32.0f)));
			const float vv = sv.uv[1] - 32.0f * float(int(sv.uv[1] * (1.0f / 32.0f)));
			w.u = cachePackI16(u * 1024.0f);
			w.v = cachePackI16(vv * 1024.0f);
			float c[3];
			shadeWith(appliedLight, wn, c);
			w.r = cachePackU8(c[0]);
			w.g = cachePackU8(c[1]);
			w.b = cachePackU8(c[2]);
			w.a = 255;
		}
		for (size_t i = 0; i < slice.si.size(); ++i) {
			if (slice.si[i] > 0xFFFFu) return false;
			cm.indices[i] = uint16_t(slice.si[i]);
		}
		return true;
	}

	bool buildSkinMesh(CachedMesh& cm, const Slice& slice, const InstDesc& inst) {
		if (slice.sv.empty() || slice.si.empty() || slice.sv.size() > 65000 || slice.si.size() > 65535) return false;
		float lo[3] = {slice.sv[0].pos[0], slice.sv[0].pos[1], slice.sv[0].pos[2]};
		float hi[3] = {lo[0], lo[1], lo[2]};
		for (size_t i = 1; i < slice.sv.size(); ++i) {
			const StaticVert& sv = slice.sv[i];
			for (int k = 0; k < 3; ++k) {
				const float v = sv.pos[k];
				if (v < lo[k]) lo[k] = v;
				if (v > hi[k]) hi[k] = v;
			}
		}
		float extent = 0.0f;
		for (int k = 0; k < 3; ++k) {
			cm.skinCenter[k] = (lo[k] + hi[k]) * 0.5f;
			if (hi[k] - lo[k] > extent) extent = hi[k] - lo[k];
		}
		cm.skinScale = extent / 60000.0f;
		if (cm.skinScale < 1.0f / 16384.0f) cm.skinScale = 1.0f / 16384.0f;
		const float inv = 1.0f / cm.skinScale;
		const float ox = cm.skinCenter[0], oy = cm.skinCenter[1], oz = cm.skinCenter[2];
		mergeVerts.resize(slice.sv.size());
		for (size_t i = 0; i < slice.sv.size(); ++i) {
			const StaticVert& sv = slice.sv[i];
			float wn[3];
			transformNorm(inst.m, sv.norm, wn);
			float c[3];
			shadeWith(appliedLight, wn, c);
			float lum = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
			if (lum < 0.0f) lum = 0.0f;
			if (lum > 1.0f) lum = 1.0f;
			g3::WorldVertex& w = mergeVerts[i];
			w.x = cachePackI16((sv.pos[0] - ox) * inv);
			w.y = cachePackI16((sv.pos[1] - oy) * inv);
			w.z = cachePackI16((sv.pos[2] - oz) * inv);
			w.w = 1;
			const float u = sv.uv[0] - 32.0f * float(int(sv.uv[0] * (1.0f / 32.0f)));
			const float vv = sv.uv[1] - 32.0f * float(int(sv.uv[1] * (1.0f / 32.0f)));
			w.u = cachePackI16(u * 1024.0f);
			w.v = cachePackI16(vv * 1024.0f);
			w.r = 0;
			w.g = 0;
			w.b = 0;
			w.a = uint8_t(int(lum * 255.0f + 0.5f));
		}
		mergeIndices.resize(slice.si.size());
		for (size_t i = 0; i < slice.si.size(); ++i) {
			if (slice.si[i] > 0xFFFFu) return false;
			mergeIndices[i] = uint16_t(slice.si[i]);
		}
		g3::WorldVertex* vp = nullptr;
		uint16_t* ip = nullptr;
		if (!g3::gfx::ogMeshWriteBegin(uint32_t(slice.sv.size()), uint32_t(slice.si.size()), &vp, &ip))
			return false;
		std::memcpy(vp, mergeVerts.data(), slice.sv.size() * sizeof(g3::WorldVertex));
		std::memcpy(ip, mergeIndices.data(), slice.si.size() * sizeof(uint16_t));
		g3::gfx::Mesh* mesh = g3::gfx::ogMeshWriteEnd();
		if (mesh == nullptr) return false;
		if (cm.skinMesh != nullptr) g3::gfx::meshDestroy(cm.skinMesh);
		cm.skinMesh = mesh;
		cm.vertexCount = uint32_t(slice.sv.size());
		cm.indexCount = uint32_t(slice.si.size());
		return true;
	}

	CachedMesh* getCachedMesh(const DrawItem& item, const uint8_t* instBuf, size_t instBytes) {
		const bool hasInst = !item.landscape;
		InstDesc inst {};
		if (hasInst && !readInst(instBuf, instBytes, item.cluster->instanceId, inst)) return nullptr;
		const uint32_t ci = item.clusterIndex;
		if (ci >= meshSlots.size()) meshSlots.resize(size_t(ci) + 1);
		CachedMesh& cm = meshSlots[ci];
		const MeshKey key {item.bucketId, item.cluster->firstMeshlet, item.cluster->meshletCount,
		                   item.cluster->instanceId};
		if (cm.valid && cm.key == key) {
			const bool lightDirty = cm.lightGen != lightGeneration;
			bool instDirty = false;
			if (hasInst) {
				if (!cm.hasInst || std::memcmp(cm.instM, inst.m, sizeof(inst.m)) != 0 || cm.fatness != inst.fatness)
					instDirty = true;
			}
			if (instDirty && cm.vertexCount != 0 && !lightDirty) {
				const bool consecutive = cm.lastInstChangeFrame != 0 && cm.lastInstChangeFrame + 1u == frameSerial;
				if (consecutive && !cm.streaming) {
					Slice* slice = getSlice(item);
					if (slice != nullptr && buildSkinMesh(cm, *slice, inst)) {
						cm.streaming = true;
						cm.lastInstChangeFrame = frameSerial;
						cm.hasInst = hasInst;
						if (hasInst) {
							std::memcpy(cm.instM, inst.m, sizeof(inst.m));
							cm.fatness = inst.fatness;
						}
						cm.lightGen = lightGeneration;
						cm.lastFrame = frameSerial;
						return &cm;
					}
				} else if (!cm.streaming) {
					cm.lastInstChangeFrame = frameSerial;
				}
			}
			if (cm.streaming) {
				if (!instDirty && !lightDirty && frameSerial > cm.lastInstChangeFrame + 45u &&
				    cm.skinMesh != nullptr) {
					Slice* slice = getSlice(item);
					if (slice != nullptr && writeStaticPacked(cm, *slice, hasInst, inst)) {
						g3::gfx::meshDestroy(cm.skinMesh);
						cm.skinMesh = nullptr;
						cm.streaming = false;
						cm.lastInstChangeFrame = 0;
						cm.vertexCount = uint32_t(slice->sv.size());
						cm.indexCount = uint32_t(slice->si.size());
						cm.lightGen = lightGeneration;
						++cm.revision;
						setCachedBytes(cm);
						cm.lastFrame = frameSerial;
						return &cm;
					}
				} else {
					if (instDirty) {
						cm.lastInstChangeFrame = frameSerial;
						cm.hasInst = hasInst;
						if (hasInst) {
							std::memcpy(cm.instM, inst.m, sizeof(inst.m));
							cm.fatness = inst.fatness;
						}
					}
					if (lightDirty || cm.skinMesh == nullptr) {
						Slice* slice = getSlice(item);
						if (slice != nullptr) buildSkinMesh(cm, *slice, inst);
						cm.lightGen = lightGeneration;
					}
					cm.lastFrame = frameSerial;
					if (cm.skinMesh != nullptr) return &cm;
				}
			}
			if (instDirty) {
				cm.hasInst = hasInst;
				if (hasInst) {
					std::memcpy(cm.instM, inst.m, sizeof(inst.m));
					cm.fatness = inst.fatness;
				}
			}
			if (lightDirty || cm.vertexCount == 0 || cm.verts.empty()) {
				Slice* slice = getSlice(item);
				if (slice == nullptr || slice->sv.empty() || slice->si.empty()) return nullptr;
				if (slice->sv.size() > 65000 || slice->si.size() > 65535) return nullptr;
				if (!writeStaticPacked(cm, *slice, hasInst, inst)) return nullptr;
				cm.vertexCount = uint32_t(slice->sv.size());
				cm.indexCount = uint32_t(slice->si.size());
				cm.lightGen = lightGeneration;
				++cm.revision;
				setCachedBytes(cm);
			}
			cm.lastFrame = frameSerial;
			return &cm;
		}
		if (cm.skinMesh != nullptr) {
			g3::gfx::meshDestroy(cm.skinMesh);
			cm.skinMesh = nullptr;
		}
		cm.valid = true;
		cm.streaming = false;
		cm.key = key;
		cm.vertexCount = cm.indexCount = 0;
		cm.revision = 0;
		cm.lastInstChangeFrame = 0;
		cm.hasInst = hasInst;
		if (hasInst) {
			std::memcpy(cm.instM, inst.m, sizeof(inst.m));
			cm.fatness = inst.fatness;
		}
		Slice* slice = getSlice(item);
		if (slice == nullptr || slice->sv.empty() || slice->si.empty()) { cm.valid = false; return nullptr; }
		if (slice->sv.size() > 65000 || slice->si.size() > 65535) { cm.valid = false; return nullptr; }
		if (!writeStaticPacked(cm, *slice, hasInst, inst)) { cm.valid = false; return nullptr; }
		cm.vertexCount = uint32_t(slice->sv.size());
		cm.indexCount = uint32_t(slice->si.size());
		cm.lightGen = lightGeneration;
		cm.lastFrame = frameSerial;
		++cm.revision;
		setCachedBytes(cm);
		return &cm;
	}
	void trimMeshCache() {
		if (meshCacheBytes <= kMeshCacheBudget) return;
		struct Old {
			uint32_t last = 0;
			uint32_t slot = 0;
		};
		std::vector<Old> old;
		old.reserve(meshSlots.size());
		for (size_t i = 0; i < meshSlots.size(); ++i) {
			const CachedMesh& cm = meshSlots[i];
			if (!cm.valid || cm.lastFrame == frameSerial) continue;
			old.push_back(Old {cm.lastFrame, uint32_t(i)});
		}
		std::sort(old.begin(), old.end(), [](const Old& a, const Old& b) { return a.last < b.last; });
		const size_t target = kMeshCacheBudget * 3 / 4;
		for (const Old& e : old) {
			if (meshCacheBytes <= target) break;
			CachedMesh& cm = meshSlots[e.slot];
			if (!cm.valid) continue;
			if (cm.skinMesh != nullptr) { g3::gfx::meshDestroy(cm.skinMesh); cm.skinMesh = nullptr; }
			meshCacheBytes -= cm.bytes;
			cm.valid = false;
			cm.streaming = false;
			cm.bytes = 0;
			cm.vertexCount = cm.indexCount = 0;
			cm.verts.clear();
			cm.indices.clear();
		}
	}
	void resolveOpaqueItems(std::vector<DrawItem>& items, const uint8_t* instBuf, size_t instBytes) {
		for (DrawItem& item : items) {
			item.cached = nullptr;
			item.slice = nullptr;
			if (!item.anim) {
				item.cached = getCachedMesh(item, instBuf, instBytes);
				if (item.cached != nullptr) continue;
			}
			item.slice = getSlice(item);
		}
	}

	bool writeSkinnedPacked(const DrawItem& item, const Slice& slice, const uint8_t* instBuf, size_t instBytes,
	                        g3::WorldVertex* dstV, uint16_t* dstI, uint16_t base, uint32_t& outIndices) {
		if (slice.av.empty() || slice.ai.empty()) return false;
		InstDesc inst {};
		if (!readInst(instBuf, instBytes, item.cluster->instanceId, inst)) return false;
		const uint32_t bonesCount = slice.bonesCount;
		if (bonesCount == 0) return false;
		const size_t boneOff = size_t(inst.animPtr) * 64u;
		const size_t boneBytes = size_t(bonesCount) * 64u;
		if (boneOff + boneBytes > instBytes) return false;
		boneScratch.resize(boneBytes / 4u);
		std::memcpy(boneScratch.data(), instBuf + boneOff, boneBytes);
		const float inv = 1.0f / sceneScale;
		const float ox = sceneOrigin[0], oy = sceneOrigin[1], oz = sceneOrigin[2];
		const float fatness = inst.fatness;
		for (size_t i = 0; i < slice.av.size(); ++i) {
			const SkinVert& sv = slice.av[i];
			float wp[3] = {0, 0, 0};
			for (int k = 0; k < 4; ++k) {
				const float w = sv.weight[k];
				if (w == 0.0f || sv.bone[k] >= bonesCount) continue;
				float tp[3];
				transformBone(boneScratch.data() + size_t(sv.bone[k]) * 16u, sv.pos[k], tp);
				wp[0] += tp[0] * w; wp[1] += tp[1] * w; wp[2] += tp[2] * w;
			}
			float wn[3];
			transformNorm(inst.m, sv.norm, wn);
			if (fatness != 0.0f) {
				wp[0] += wn[0] * fatness; wp[1] += wn[1] * fatness; wp[2] += wn[2] * fatness;
			}
			g3::WorldVertex& w = dstV[i];
			w.x = cachePackI16((wp[0] - ox) * inv);
			w.y = cachePackI16((wp[1] - oy) * inv);
			w.z = cachePackI16((wp[2] - oz) * inv);
			w.w = 1;
			const float u = sv.uv[0] - 32.0f * float(int(sv.uv[0] * (1.0f / 32.0f)));
			const float vv = sv.uv[1] - 32.0f * float(int(sv.uv[1] * (1.0f / 32.0f)));
			w.u = cachePackI16(u * 1024.0f);
			w.v = cachePackI16(vv * 1024.0f);
			float c[3];
			shadeWith(appliedLight, wn, c);
			w.r = cachePackU8(c[0]);
			w.g = cachePackU8(c[1]);
			w.b = cachePackU8(c[2]);
			w.a = 255;
		}
		for (size_t i = 0; i < slice.ai.size(); ++i) {
			if (slice.ai[i] > 0xFFFFu) return false;
			dstI[i] = uint16_t(base + uint16_t(slice.ai[i]));
		}
		outIndices = uint32_t(slice.ai.size());
		return true;
	}

	void drawOpaqueItems(std::vector<DrawItem>& items, const uint8_t* instBuf, size_t instBytes) {
		resolveOpaqueItems(items, instBuf, instBytes);
		cachedItems.clear();
		cachedItems.reserve(items.size());
		for (DrawItem& item : items)
			if (item.cached != nullptr && !item.cached->streaming) cachedItems.push_back(&item);

		if (!cachedItems.empty()) {
			uint64_t h = 1469598103934665603ull;
			auto mix = [&](uint64_t v) {
				h ^= v;
				h *= 1099511628211ull;
				h ^= h >> 32;
			};
			mix(lightGeneration);
			mix(cachedItems.size());
			uint32_t totalV = 0, totalI = 0;
			for (DrawItem* ip : cachedItems) {
				const DrawItem& it = *ip;
				const CachedMesh& cm = *it.cached;
				const DrawClusters::Cluster& c = *it.cluster;
				mix(it.bucketId);
				mix(c.firstMeshlet);
				mix(c.meshletCount);
				mix(c.instanceId);
				mix(uintptr_t(it.tex));
				mix(it.gfxFlags);
				uint32_t ob = 0;
				std::memcpy(&ob, &it.opacity, sizeof(ob));
				mix(ob);
				mix(cm.revision);
				mix(cm.vertexCount);
				mix(cm.indexCount);
				totalV += cm.vertexCount;
				totalI += cm.indexCount;
			}
			StaticBatch& sb = staticBatch;
			const bool reusable = sb.mesh != nullptr && sb.hash == h &&
			                      sb.itemCount == cachedItems.size() && sb.lightGen == lightGeneration;
			if (!reusable) {
				if (sb.mesh != nullptr) g3::gfx::meshDestroy(sb.mesh);
				sb.mesh = nullptr;
				sb.ranges.clear();
				sb.hash = 0;
				sb.itemCount = 0;
				sb.totalVerts = sb.totalIndices = 0;
				if (totalV <= 65000u && totalI <= (1u << 20)) {
					mergeVerts.resize(totalV);
					mergeIndices.resize(totalI);
					uint32_t vo = 0, io = 0;
					size_t k = 0;
					while (k < cachedItems.size()) {
						DrawItem& first = *cachedItems[k];
						const uint32_t firstIndex = io;
						const uint32_t rFlags = first.gfxFlags;
						const float rOpacity = first.opacity;
						g3::gfx::Texture* rTex = first.tex;
						do {
							CachedMesh& cm = *cachedItems[k]->cached;
							std::memcpy(mergeVerts.data() + vo, cm.verts.data(), size_t(cm.vertexCount) * sizeof(g3::WorldVertex));
							uint16_t* dst = mergeIndices.data() + io;
							const uint16_t* src = cm.indices.data();
							const uint16_t base = uint16_t(vo);
							for (uint32_t j = 0; j < cm.indexCount; ++j) dst[j] = uint16_t(base + src[j]);
							vo += cm.vertexCount;
							io += cm.indexCount;
							++k;
						} while (k < cachedItems.size() &&
						         cachedItems[k]->tex == rTex &&
						         cachedItems[k]->gfxFlags == rFlags &&
						         cachedItems[k]->opacity == rOpacity);
						StaticRange r;
						r.tex = rTex; r.flags = rFlags; r.opacity = rOpacity;
						r.first = firstIndex; r.count = io - firstIndex;
						sb.ranges.push_back(r);
					}
					g3::WorldVertex* vp = nullptr;
					uint16_t* ip = nullptr;
					if (g3::gfx::ogMeshWriteBegin(totalV, totalI, &vp, &ip)) {
						std::memcpy(vp, mergeVerts.data(), size_t(totalV) * sizeof(g3::WorldVertex));
						std::memcpy(ip, mergeIndices.data(), size_t(totalI) * sizeof(uint16_t));
						g3::gfx::Mesh* mesh = g3::gfx::ogMeshWriteEnd();
						if (mesh != nullptr) {
							sb.mesh = mesh;
							sb.hash = h;
							sb.itemCount = uint32_t(cachedItems.size());
							sb.lightGen = lightGeneration;
							sb.totalVerts = totalV;
							sb.totalIndices = totalI;
						}
					}
					if (sb.mesh == nullptr) sb.ranges.clear();
				}
			}
			if (sb.mesh != nullptr) {
				for (const StaticRange& r : sb.ranges) {
					g3::gfx::ogCachedMaterial(r.tex, r.flags, r.opacity);
					g3::gfx::ogCachedDrawRange(sb.mesh, r.first, r.count, sceneOrigin, sceneScale);
				}
				stats.vertices += sb.totalVerts;
				stats.triangles += sb.totalIndices / 3;
			} else {
				for (DrawItem* ip : cachedItems) {
					DrawItem& it = *ip;
					if (it.slice == nullptr) it.slice = getSlice(it);
					it.cached = nullptr;
				}
			}
		}
		size_t start = 0;

		g3::gfx::Texture* streamTex = nullptr;
		uint32_t streamFlags = 0;
		float streamOpacity = 0.0f;
		bool streamSet = false;
		for (DrawItem& item : items) {
			if (item.cached == nullptr || !item.cached->streaming || item.cached->skinMesh == nullptr) continue;
			CachedMesh& cm = *item.cached;
			if (!streamSet || item.tex != streamTex || item.gfxFlags != streamFlags || item.opacity != streamOpacity) {
				g3::gfx::ogCachedMaterial(item.tex, item.gfxFlags, item.opacity);
				streamTex = item.tex; streamFlags = item.gfxFlags; streamOpacity = item.opacity;
				streamSet = true;
			}
			InstDesc inst {};
			if (!readInst(instBuf, instBytes, item.cluster->instanceId, inst)) continue;
			float pal[12];
			pal[0] = inst.m[0]; pal[1] = inst.m[3]; pal[2] = inst.m[6]; pal[3] = 0.0f;
			pal[4] = inst.m[1]; pal[5] = inst.m[4]; pal[6] = inst.m[7]; pal[7] = 0.0f;
			pal[8] = inst.m[2]; pal[9] = inst.m[5]; pal[10] = inst.m[8]; pal[11] = 0.0f;
			float wc[3];
			transformPos(inst.m, cm.skinCenter, wc);
			g3::gfx::SkinDraw sd {};
			sd.bones = pal;
			sd.boneCount = 1;
			sd.origin[0] = wc[0]; sd.origin[1] = wc[1]; sd.origin[2] = wc[2];
			sd.posScale = cm.skinScale;
			sd.uvScale = 1.0f / 1024.0f;
			sd.light[0] = sd.light[1] = sd.light[2] = 1.0f;
			g3::gfx::drawSkinned(cm.skinMesh, 0, cm.indexCount, sd);
			stats.triangles += cm.indexCount / 3;
			stats.vertices += cm.vertexCount;
		}

		cachedItems.clear();
		for (DrawItem& item : items) {
			if (item.cached != nullptr) {
				if (item.cached->streaming && item.cached->skinMesh == nullptr) cachedItems.push_back(&item);
				continue;
			}
			if (item.slice == nullptr) { ++stats.clustersSkipped; continue; }
			if (item.anim) cachedItems.push_back(&item);
		}
		start = 0;
		while (start < cachedItems.size()) {
			uint32_t tv = 0, ti = 0;
			size_t end = start;
			while (end < cachedItems.size()) {
				DrawItem* it = cachedItems[end];
				const uint32_t cv = (it->cached != nullptr) ? it->cached->vertexCount
				                                            : uint32_t(it->slice->av.size());
				const uint32_t cix = (it->cached != nullptr) ? it->cached->indexCount
				                                             : uint32_t(it->slice->ai.size());
				if (tv + cv > 65000u || ti + cix > (1u << 20)) break;
				tv += cv;
				ti += cix;
				++end;
			}
			if (end == start) { ++stats.clustersSkipped; ++start; continue; }
			mergeVerts.resize(tv);
			mergeIndices.resize(ti);
			animRanges.clear();
			uint32_t vo = 0, io = 0;
			for (size_t k = start; k < end; ++k) {
				DrawItem& item = *cachedItems[k];
				uint32_t ic = 0, vc = 0;
				if (item.cached != nullptr && item.cached->streaming) {
					CachedMesh& cm = *item.cached;
					vc = cm.vertexCount;
					ic = cm.indexCount;
					std::memcpy(mergeVerts.data() + vo, cm.verts.data(), size_t(vc) * sizeof(g3::WorldVertex));
					uint16_t* dst = mergeIndices.data() + io;
					const uint16_t* src = cm.indices.data();
					const uint16_t base = uint16_t(vo);
					for (uint32_t j = 0; j < ic; ++j) dst[j] = uint16_t(base + src[j]);
				} else {
					Slice& sl = *item.slice;
					vc = uint32_t(sl.av.size());
					if (!writeSkinnedPacked(item, sl, instBuf, instBytes, mergeVerts.data() + vo,
					                        mergeIndices.data() + io, uint16_t(vo), ic)) {
						++stats.clustersSkipped;
						continue;
					}
					++stats.skinnedClusters;
				}
				if (!animRanges.empty() && animRanges.back().tex == item.tex &&
				    animRanges.back().flags == item.gfxFlags && animRanges.back().opacity == item.opacity) {
					animRanges.back().count += ic;
				} else {
					PendingRange r;
					r.tex = item.tex; r.flags = item.gfxFlags; r.opacity = item.opacity;
					r.first = io; r.count = ic;
					animRanges.push_back(r);
				}
				vo += vc;
				io += ic;
				stats.triangles += ic / 3;
				stats.vertices += vc;
			}
			if (io == 0) { start = end; continue; }
			g3::WorldVertex* vp = nullptr;
			uint16_t* ip = nullptr;
			if (!g3::gfx::ogMergedBegin(tv, ti, &vp, &ip)) {
				for (size_t k = start; k < end; ++k) {
					DrawItem& it = *cachedItems[k];
					if (it.slice != nullptr) drawAnim(it, *it.slice, instBuf, instBytes);
				}
				start = end;
				continue;
			}
			std::memcpy(vp, mergeVerts.data(), size_t(tv) * sizeof(g3::WorldVertex));
			std::memcpy(ip, mergeIndices.data(), size_t(ti) * sizeof(uint16_t));
			for (const PendingRange& r : animRanges) {
				g3::gfx::ogCachedMaterial(r.tex, r.flags, r.opacity);
				g3::gfx::ogMergedDraw(r.first, r.count, sceneOrigin, sceneScale);
			}
			g3::gfx::ogMergedEnd();
			start = end;
		}

		g3::gfx::Texture* curTex = nullptr;
		uint32_t curFlags = 0;
		float curOpacity = 0.0f;
		bool curSet = false;
		for (DrawItem& item : items) {
			if (item.anim) continue;
			if (item.cached != nullptr && !item.cached->streaming) continue;
			if (item.cached != nullptr && item.cached->streaming) continue;
			Slice* slice = item.slice;
			if (slice == nullptr) continue;
			if (!curSet || item.tex != curTex || item.gfxFlags != curFlags || item.opacity != curOpacity) {
				g3::gfx::ogCachedMaterial(item.tex, item.gfxFlags, item.opacity);
				curTex = item.tex;
				curFlags = item.gfxFlags;
				curOpacity = item.opacity;
				curSet = true;
			}
			drawStatic(item, *slice, instBuf, instBytes, !item.landscape);
		}
	}

	void drawBlendedItems(std::vector<DrawItem>& items, const uint8_t* instBuf, size_t instBytes) {
		g3::gfx::Texture* curTex = nullptr;
		uint32_t curFlags = 0;
		float curOpacity = 0.0f;
		bool curSet = false;
		for (DrawItem& item : items) {
			Slice* slice = getSlice(item);
			if (slice == nullptr) { ++stats.clustersSkipped; continue; }
			if (!curSet || item.tex != curTex || item.gfxFlags != curFlags || item.opacity != curOpacity) {
				g3::gfx::ogCachedMaterial(item.tex, item.gfxFlags, item.opacity);
				curTex = item.tex;
				curFlags = item.gfxFlags;
				curOpacity = item.opacity;
				curSet = true;
			}
			const bool hasInst = !item.landscape;
			if (item.anim) {
				drawAnim(item, *slice, instBuf, instBytes);
				++stats.skinnedClusters;
			} else {
				drawStatic(item, *slice, instBuf, instBytes, hasInst);
			}
		}
	}

	void collectTerrain(const g3::Frustum& frustum, const float planeLen[6], const Tempest::Vec3& eye,
	                    float drawCm) {
		terrainOpaque.clear();
		terrainBlended.clear();
		PortEngine::Terrain& terr = PortEngine::terrain();
		if (!terr.active()) return;
		const auto& chunks = terr.chunks();
		for (uint32_t i = 0; i < chunks.size(); ++i) {
			const PortEngine::TerrainChunk& ch = chunks[i];
			const float dx = ch.center[0] - eye.x;
			const float dy = ch.center[1] - eye.y;
			const float dz = ch.center[2] - eye.z;
			const float lim = drawCm + ch.radius;
			if (dx * dx + dy * dy + dz * dz > lim * lim) continue;
			bool out = false;
			for (int p = 0; p < 6; ++p) {
				const float* pl = frustum.p[p];
				if (pl[0] * ch.center[0] + pl[1] * ch.center[1] + pl[2] * ch.center[2] + pl[3] <
				    -ch.radius * planeLen[p]) {
					out = true;
					break;
				}
			}
			if (out) continue;
			Material* mat = terr.getMaterial(ch.material);
			if (mat == nullptr) continue;
			if (mat->alpha == Material::Solid || mat->alpha == Material::AlphaTest)
				terrainOpaque.push_back(i);
			else
				terrainBlended.push_back(i);
		}
		auto cmp = [&terr](uint32_t a, uint32_t b) {
			const auto& ca = terr.chunks()[a];
			const auto& cb = terr.chunks()[b];
			if (ca.material != cb.material) return ca.material < cb.material;
			return a < b;
		};
		std::sort(terrainOpaque.begin(), terrainOpaque.end(), cmp);
		std::sort(terrainBlended.begin(), terrainBlended.end(), cmp);
	}

	void drawTerrainList(const std::vector<uint32_t>& list, uint64_t tick) {
		if (list.empty()) return;
		PortEngine::Terrain& terr = PortEngine::terrain();
		const auto& chunks = terr.chunks();
		const auto& verts = terr.vertices();
		const auto& indices = terr.indices();
		g3::gfx::Texture* curTex = nullptr;
		uint32_t curFlags = 0;
		float curOpacity = 0.0f;
		bool curSet = false;
		for (uint32_t ci : list) {
			const PortEngine::TerrainChunk& ch = chunks[ci];
			Material* mat = terr.getMaterial(ch.material);
			if (mat == nullptr) continue;
			g3::gfx::Texture* tex = nullptr;
			if (!mat->frames.empty() && mat->texAniFPSInv != 0) {
				const Tempest::Texture2d* t2d = mat->frames[size_t(tick / mat->texAniFPSInv) % mat->frames.size()];
				tex = PortEngine::tempestTextureGfx(t2d);
			} else {
				tex = PortEngine::tempestTextureGfx(mat->tex);
			}
			uint32_t flags = 0;
			float opacity = 1.0f;
			switch (mat->alpha) {
				case Material::Solid: break;
				case Material::AlphaTest: flags = g3::MATF_ALPHA_TEST; break;
				case Material::AdditiveLight:
					flags = g3::MATF_ADD;
					opacity = std::clamp(mat->alphaWeight, 0.0f, 1.0f);
					break;
				case Material::Transparent:
				case Material::Water:
				case Material::Multiply:
				case Material::Multiply2:
				case Material::Ghost:
					flags = g3::MATF_BLEND;
					opacity = std::clamp(mat->alphaWeight, 0.0f, 1.0f);
					break;
			}
			if (!curSet || tex != curTex || flags != curFlags || opacity != curOpacity) {
				g3::gfx::ogCachedMaterial(tex, flags, opacity);
				curTex = tex; curFlags = flags; curOpacity = opacity; curSet = true;
			}
			terrainVerts.resize(ch.vertexCount);
			for (uint32_t i = 0; i < ch.vertexCount; ++i) {
				const PortEngine::TerrainVertex& tv = verts[size_t(ch.firstVertex) + i];
				float wn[3] = {float(tv.norm[0]) * (1.0f / 127.0f),
				               float(tv.norm[1]) * (1.0f / 127.0f),
				               float(tv.norm[2]) * (1.0f / 127.0f)};
				normalizeNorm(wn);
				g3::gfx::OgVertex& ov = terrainVerts[i];
				for (int c = 0; c < 3; ++c)
					ov.pos[c] = ch.origin[c] + float(tv.pos[c]) * ch.scale[c];
				ov.u = PortEngine::terrainHalfToFloat(tv.uv[0]);
				ov.v = PortEngine::terrainHalfToFloat(tv.uv[1]);
				float c[3];
				shade(wn, c);
				ov.r = c[0]; ov.g = c[1]; ov.b = c[2]; ov.a = 1.0f;
			}
			g3::gfx::ogMesh(terrainVerts.data(), ch.vertexCount,
			                indices.data() + ch.firstIndex, ch.indexCount);
			stats.triangles += ch.indexCount / 3;
			stats.vertices += ch.vertexCount;
		}
	}
};

OpenGothicPresenter::OpenGothicPresenter() : impl_(new Impl()) {}
OpenGothicPresenter::~OpenGothicPresenter() {
	delete impl_;
}

void OpenGothicPresenter::reset() {
	if (impl_) impl_->reset();
}

const PresenterStats& OpenGothicPresenter::stats() const { return impl_->stats; }

bool OpenGothicPresenter::render(World& world, WorldView& view, Camera& camera, const g3::Settings& settings,
                                 const float viewProject[16]) {
	Impl& im = *impl_;
	im.stats = PresenterStats {};
	im.opaque.clear();
	im.blended.clear();
	if (im.cachedWorld != &world) {
		im.clearMeshCache();
		im.cache.clear();
		im.cacheBytes = 0;
		im.bucketTex.clear();
		im.cachedWorld = &world;
		if (im.cachedWorld != nullptr && PortEngine::terrain().active()) {
			float mn[3], mx[3];
			PortEngine::terrain().bounds(mn, mx);
			float extent = 0.0f;
			for (int k = 0; k < 3; ++k) {
				im.sceneOrigin[k] = (mn[k] + mx[k]) * 0.5f;
				extent = std::max(extent, mx[k] - mn[k]);
			}
			extent = extent * 1.12f + 1000.0f;
			im.sceneScale = extent / 60000.0f;
			if (im.sceneScale < 1.0f / 16384.0f) im.sceneScale = 1.0f / 16384.0f;
		} else {
			im.computeSceneFrame(view.clusters());
		}
	}
	if (im.cacheBytes > kCacheBudget) {
		im.clearMeshCache();
		im.cache.clear();
		im.cacheBytes = 0;
	}
	im.updateLight(view);
	++im.frameSerial;
	if (im.frameSerial == 0) im.frameSerial = 1;

	const DrawClusters& clusters = view.clusters();
	DrawClusters& clustersRo = const_cast<DrawClusters&>(clusters);
	const size_t clusterCount = clusters.size();
	if (im.meshSlots.size() < clusterCount) im.meshSlots.resize(clusterCount);
	const DrawBuckets& db = view.drawBuckets();
	const std::vector<DrawBuckets::Bucket>& buckets = const_cast<DrawBuckets&>(db).buckets();
	size_t instBytes = 0;
	const uint8_t* instBuf = PortEngine::tempestBufferData(view.instanceSsbo(), &instBytes);

	g3::Mat4 vpCol {};
	std::memcpy(vpCol.m, viewProject, sizeof(vpCol.m));
	const g3::Frustum frustum = g3::frustumFromViewProj(vpCol);
	float planeLen[6];
	for (int p = 0; p < 6; ++p) {
		const float* pl = frustum.p[p];
		planeLen[p] = std::sqrt(pl[0] * pl[0] + pl[1] * pl[1] + pl[2] * pl[2]);
		if (planeLen[p] < 1e-12f) planeLen[p] = 1.0f;
	}

	const Tempest::Vec3 eye = camera.originLwc();
	const float drawCm = std::max(1000.0f, float(settings.drawMetres) * 100.0f);
	const float smallCm = settings.smallObjectsCm();
	const float mediumCm = settings.mediumObjectsCm();
	const float npcCm = settings.npcRangeCm();
	const uint64_t tick = world.tickCount();
	const bool terrainActive = PortEngine::terrain().active();
	if (terrainActive) im.collectTerrain(frustum, planeLen, eye, drawCm);

	for (size_t ci = 0; ci < clusterCount; ++ci) {
		const DrawClusters::Cluster& c = clustersRo[ci];
		++im.stats.clustersTotal;
		if (terrainActive && c.instanceId == 0xFFFFFFFFu) continue;
		if (c.meshletCount == 0 || c.r <= 0.0f) continue;
		if (size_t(c.bucketId) >= buckets.size()) { ++im.stats.clustersSkipped; continue; }
		const DrawBuckets::Bucket& bucket = buckets[c.bucketId];
		if (bucket.staticMesh == nullptr && bucket.animMesh == nullptr) {
			++im.stats.clustersSkipped;
			continue;
		}
		const bool anim = bucket.animMesh != nullptr;
		const bool landscape = (c.instanceId == 0xFFFFFFFFu);
		const float cx = c.pos.x, cy = c.pos.y, cz = c.pos.z;
		const float r = c.r;
		const float dx = cx - eye.x, dy = cy - eye.y, dz = cz - eye.z;
		const float dist2 = dx * dx + dy * dy + dz * dz;
		float reach = drawCm;
		if (anim) reach = std::min(reach, npcCm + 500.0f);
		else if (!landscape) {
			if (r < 250.0f) reach = std::min(reach, smallCm);
			else if (r < 600.0f) reach = std::min(reach, mediumCm);
		}
		const float lim = reach + r;
		if (dist2 > lim * lim) { ++im.stats.clustersCulledDistance; continue; }
		bool outFrustum = false;
		for (int p = 0; p < 6; ++p) {
			const float* pl = frustum.p[p];
			// The plane normals from the projection matrix are not unit
			// length: scale the sphere radius by the plane's normal length.
			if (pl[0] * cx + pl[1] * cy + pl[2] * cz + pl[3] < -r * planeLen[p]) { outFrustum = true; break; }
		}
		if (outFrustum) { ++im.stats.clustersCulledFrustum; continue; }

		const Material& mat = bucket.mat;
		g3::gfx::Texture* tex = nullptr;
		if (!mat.frames.empty() && mat.texAniFPSInv != 0) {
			const Tempest::Texture2d* t2d = mat.frames[size_t(tick / mat.texAniFPSInv) % mat.frames.size()];
			tex = PortEngine::tempestTextureGfx(t2d);
		} else {
			if (c.bucketId >= im.bucketTex.size()) im.bucketTex.resize(size_t(c.bucketId) + 1);
			auto& bt = im.bucketTex[c.bucketId];
			if (bt.src != mat.tex) {
				bt.src = mat.tex;
				bt.tex = PortEngine::tempestTextureGfx(mat.tex);
			}
			tex = bt.tex;
		}
		DrawItem item;
		item.bucket = &bucket;
		item.cluster = &c;
		item.bucketId = c.bucketId;
		item.anim = anim;
		item.landscape = landscape;
		item.dist2 = dist2;
		item.tex = tex;
		item.opacity = 1.0f;
		item.clusterIndex = uint32_t(ci);
		switch (mat.alpha) {
			case Material::Solid:
				break;
			case Material::AlphaTest:
				item.gfxFlags = g3::MATF_ALPHA_TEST;
				break;
			case Material::AdditiveLight:
				item.blended = true;
				item.gfxFlags = g3::MATF_ADD;
				item.opacity = std::clamp(mat.alphaWeight, 0.0f, 1.0f);
				break;
			case Material::Transparent:
			case Material::Water:
			case Material::Multiply:
			case Material::Multiply2:
			case Material::Ghost:
				item.blended = true;
				item.gfxFlags = g3::MATF_BLEND;
				item.opacity = std::clamp(mat.alphaWeight, 0.0f, 1.0f);
				break;
		}
		if (item.blended) im.blended.push_back(item);
		else im.opaque.push_back(item);
	}

	std::sort(im.opaque.begin(), im.opaque.end(), [](const DrawItem& a, const DrawItem& b) {
		if (a.tex != b.tex) return uintptr_t(a.tex) < uintptr_t(b.tex);
		if (a.gfxFlags != b.gfxFlags) return a.gfxFlags < b.gfxFlags;
		if (a.opacity != b.opacity) return a.opacity < b.opacity;
		if (a.bucketId != b.bucketId) return a.bucketId < b.bucketId;
		return a.cluster->firstMeshlet < b.cluster->firstMeshlet;
	});
	std::sort(im.blended.begin(), im.blended.end(), [](const DrawItem& a, const DrawItem& b) {
		if (a.dist2 != b.dist2) return a.dist2 > b.dist2;
		return a.bucketId < b.bucketId;
	});
	im.stats.clustersVisible = uint32_t(im.opaque.size() + im.blended.size());

	if (!g3::gfx::ogBegin(viewProject)) return false;
	g3::gfx::setPass(g3::gfx::PASS_WORLD);
	im.drawTerrainList(im.terrainOpaque, tick);
	im.drawOpaqueItems(im.opaque, instBuf, instBytes);
	g3::gfx::ogFlushBatch();
	if (!im.blended.empty() || !im.terrainBlended.empty()) {
		g3::gfx::setPass(g3::gfx::PASS_BLEND);
		im.drawTerrainList(im.terrainBlended, tick);
		im.drawBlendedItems(im.blended, instBuf, instBytes);
		g3::gfx::ogFlushBatch();
	}
	const g3::gfx::OgStats os = g3::gfx::ogStats();
	im.stats.batches = os.batches;
	im.stats.cacheEntries = uint32_t(im.cache.size());
	im.stats.cacheBytes = uint32_t(im.cacheBytes);
	g3::gfx::ogEnd();
	im.trimMeshCache();

	RenderStats rs {};
	rs.visibilityClusters = im.stats.clustersTotal;
	rs.visibleClusters = im.stats.clustersVisible;
	rs.sceneDrawCalls = os.draws;
	rs.sceneInstances = im.stats.clustersVisible;
	rs.sceneTriangles = im.stats.triangles;
	rs.farCulledInstances = im.stats.clustersCulledDistance;
	PortEngine::setRenderStats(rs);
	return true;
}

} // namespace PortEngine
