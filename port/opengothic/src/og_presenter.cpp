#include "og_presenter.h"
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
	vbo = PortEngine::tempestBufferData(mesh->vbo, &vboBytes);
	ibo = PortEngine::tempestBufferData(mesh->ibo, &iboBytes);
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
	const uint8_t* vbo = PortEngine::tempestBufferData(mesh->vbo, &vboBytes);
	const uint8_t* ibo = PortEngine::tempestBufferData(mesh->ibo, &iboBytes);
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

} // namespace

struct OpenGothicPresenter::Impl {
	struct Light {
		float dir[3] = {0, 1, 0};
		float sun[3] = {1, 1, 1};
		float sunK[3] = {0.85f, 0.85f, 0.85f};
		float amb[3] = {0.21f, 0.21f, 0.21f};
	} light;

	std::unordered_map<CacheKey, Slice, CacheKeyHash> cache;
	std::vector<DrawItem> opaque;
	std::vector<DrawItem> blended;
	std::vector<g3::gfx::OgVertex> frameVerts;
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

	void reset() {
		cache.clear();
		opaque.clear();
		blended.clear();
		frameVerts.clear();
		boneScratch.clear();
		emitSmall.clear();
		emitRemap.clear();
		emitTouched.clear();
		emitChunk.clear();
		emitCidx.clear();
		cache.clear();
		cache.reserve(512);
		cachedWorld = nullptr;
		cacheBytes = 0;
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

	void updateLight(WorldView& view) {
		Tempest::Vec3 d = view.mainLight().dir();
		float dl = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
		if (dl > 1e-8f) {
			light.dir[0] = d.x / dl; light.dir[1] = d.y / dl; light.dir[2] = d.z / dl;
		} else {
			light.dir[0] = 0.35f; light.dir[1] = 0.80f; light.dir[2] = 0.45f;
		}
		Tempest::Vec3 sc = view.mainLight().color();
		const float sm = std::max(std::fabs(sc.x), std::max(std::fabs(sc.y), std::fabs(sc.z)));
		if (sm > 1e-8f) {
			light.sun[0] = std::clamp(sc.x / sm, 0.0f, 1.0f);
			light.sun[1] = std::clamp(sc.y / sm, 0.0f, 1.0f);
			light.sun[2] = std::clamp(sc.z / sm, 0.0f, 1.0f);
		} else {
			light.sun[0] = light.sun[1] = light.sun[2] = 1.0f;
		}
		Tempest::Vec3 ac = view.ambientLight();
		const float am = std::max(std::fabs(ac.x), std::max(std::fabs(ac.y), std::fabs(ac.z)));
		if (am > 1e-8f) {
			light.amb[0] = std::clamp(0.42f * ac.x / am, 0.0f, 1.0f);
			light.amb[1] = std::clamp(0.42f * ac.y / am, 0.0f, 1.0f);
			light.amb[2] = std::clamp(0.42f * ac.z / am, 0.0f, 1.0f);
		} else {
			light.amb[0] = light.amb[1] = light.amb[2] = 0.0f;
		}
		for (int ch = 0; ch < 3; ++ch) light.sunK[ch] = light.sun[ch] * 0.85f;
	}

	void shade(const float n[3], float out[3]) const {
		const float dot = n[0] * light.dir[0] + n[1] * light.dir[1] + n[2] * light.dir[2];
		const float ndl = dot > 0.0f ? dot : 0.0f;
		const float hemi = 0.75f + 0.25f * n[1];
		float v = light.amb[0] * hemi + light.sunK[0] * ndl;
		v = v < 0.0f ? 0.0f : v; out[0] = v > 1.0f ? 1.0f : v;
		v = light.amb[1] * hemi + light.sunK[1] * ndl;
		v = v < 0.0f ? 0.0f : v; out[1] = v > 1.0f ? 1.0f : v;
		v = light.amb[2] * hemi + light.sunK[2] * ndl;
		v = v < 0.0f ? 0.0f : v; out[2] = v > 1.0f ? 1.0f : v;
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

	void drawItems(std::vector<DrawItem>& items, const uint8_t* instBuf, size_t instBytes) {
		g3::gfx::Texture* curTex = reinterpret_cast<g3::gfx::Texture*>(~uintptr_t(0));
		uint32_t curFlags = 0xFFFFFFFFu;
		float curOpacity = -1.0f;
		bool curSet = false;
		for (DrawItem& item : items) {
			Slice* slice = getSlice(item);
			if (slice == nullptr) { ++stats.clustersSkipped; continue; }
			if (!curSet || item.tex != curTex || item.gfxFlags != curFlags || item.opacity != curOpacity) {
				g3::gfx::ogSetTexture(item.tex, false);
				g3::gfx::ogSetMaterial(item.gfxFlags, item.opacity);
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
		im.cache.clear();
		im.cacheBytes = 0;
		im.cachedWorld = &world;
	}
	if (im.cacheBytes > kCacheBudget) {
		im.cache.clear();
		im.cacheBytes = 0;
	}
	im.updateLight(view);

	const DrawClusters& clusters = view.clusters();
	DrawClusters& clustersRo = const_cast<DrawClusters&>(clusters);
	const size_t clusterCount = clusters.size();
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

	for (size_t ci = 0; ci < clusterCount; ++ci) {
		const DrawClusters::Cluster& c = clustersRo[ci];
		++im.stats.clustersTotal;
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
		const Tempest::Texture2d* t2d = mat.tex;
		if (!mat.frames.empty() && mat.texAniFPSInv != 0)
			t2d = mat.frames[size_t(tick / mat.texAniFPSInv) % mat.frames.size()];
		DrawItem item;
		item.bucket = &bucket;
		item.cluster = &c;
		item.bucketId = c.bucketId;
		item.anim = anim;
		item.landscape = landscape;
		item.dist2 = dist2;
		item.tex = PortEngine::tempestTextureGfx(t2d);
		item.opacity = 1.0f;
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
	im.drawItems(im.opaque, instBuf, instBytes);
	g3::gfx::ogFlushBatch();
	if (!im.blended.empty()) {
		g3::gfx::setPass(g3::gfx::PASS_BLEND);
		im.drawItems(im.blended, instBuf, instBytes);
		g3::gfx::ogFlushBatch();
	}
	const g3::gfx::OgStats os = g3::gfx::ogStats();
	im.stats.batches = os.batches;
	im.stats.cacheEntries = uint32_t(im.cache.size());
	im.stats.cacheBytes = uint32_t(im.cacheBytes);
	g3::gfx::ogEnd();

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
