#include "og_presenter.h"
#include "og_diag.h"
#include "og_terrain.h"
#include "port_engine.h"
#include "sys.h"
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

#ifdef __3DS__
// Only cache definite distance rejects. A moving or recycled cluster becomes
// a candidate again immediately, independently of camera motion.
static const DrawClusters* distanceOwner = nullptr;
static std::vector<uint32_t> farMask;
static Tempest::Vec3 distanceEye;
static float distanceLimit = 0;
static bool bvhDirty = false;

struct ClusterBvh3ds {
	struct Node {
		float minx=0, miny=0, minz=0, maxx=0, maxy=0, maxz=0, maxR=0;
		uint32_t first=0, count=0, sub=0;
		int32_t left=-1, right=-1;
	};
	std::vector<Node> nodes;
	std::vector<uint32_t> order;
	std::vector<uint8_t> dynMark;
	std::vector<uint32_t> dynList;
	const DrawClusters* owner = nullptr;
	size_t ownerSize = 0;
	int32_t root = -1;
	int32_t roots[4] = { -1, -1, -1, -1 };
	float reach[4] = { 0, 0, 0, 0 };
	bool terrainActive = false;
	std::vector<uint8_t> cats;

	int32_t buildRec(DrawClusters& cl, int l, int r) {
		const int32_t idx = int32_t(nodes.size());
		nodes.emplace_back();
		Node n;
		n.first = uint32_t(l);
		n.sub = uint32_t(r - l);
		if (r - l <= 4) {
			float mnx=1e30f,mny=1e30f,mnz=1e30f,mxx=-1e30f,mxy=-1e30f,mxz=-1e30f,mr=0.f;
			for (int i = l; i < r; ++i) {
				const auto& c = cl[order[size_t(i)]];
				const float r0 = std::max(c.r, 0.f);
				if (c.pos.x-r0 < mnx) mnx = c.pos.x-r0;
				if (c.pos.y-r0 < mny) mny = c.pos.y-r0;
				if (c.pos.z-r0 < mnz) mnz = c.pos.z-r0;
				if (c.pos.x+r0 > mxx) mxx = c.pos.x+r0;
				if (c.pos.y+r0 > mxy) mxy = c.pos.y+r0;
				if (c.pos.z+r0 > mxz) mxz = c.pos.z+r0;
				if (r0 > mr) mr = r0;
			}
			n.minx=mnx; n.miny=mny; n.minz=mnz; n.maxx=mxx; n.maxy=mxy; n.maxz=mxz; n.maxR=mr;
			n.count = uint32_t(r - l);
			nodes[size_t(idx)] = n;
			return idx;
		}
		float cx0=1e30f,cx1=-1e30f,cy0=1e30f,cy1=-1e30f,cz0=1e30f,cz1=-1e30f;
		for (int i = l; i < r; ++i) {
			const auto& c = cl[order[size_t(i)]];
			if (c.pos.x < cx0) cx0 = c.pos.x;
			if (c.pos.x > cx1) cx1 = c.pos.x;
			if (c.pos.y < cy0) cy0 = c.pos.y;
			if (c.pos.y > cy1) cy1 = c.pos.y;
			if (c.pos.z < cz0) cz0 = c.pos.z;
			if (c.pos.z > cz1) cz1 = c.pos.z;
		}
		const float ex = cx1 - cx0, ey = cy1 - cy0, ez = cz1 - cz0;
		const int axis = (ex >= ey && ex >= ez) ? 0 : (ey >= ez ? 1 : 2);
		const int mid = (l + r) >> 1;
		auto cmp = [&](uint32_t a, uint32_t b) {
			const auto& ca = cl[a]; const auto& cb = cl[b];
			return axis == 0 ? ca.pos.x < cb.pos.x : (axis == 1 ? ca.pos.y < cb.pos.y : ca.pos.z < cb.pos.z);
		};
		std::nth_element(order.begin() + l, order.begin() + mid, order.begin() + r, cmp);
		const int32_t left = buildRec(cl, l, mid);
		const int32_t right = buildRec(cl, mid, r);
		const Node& ln = nodes[size_t(left)];
		const Node& rn = nodes[size_t(right)];
		n.minx = std::min(ln.minx, rn.minx); n.miny = std::min(ln.miny, rn.miny); n.minz = std::min(ln.minz, rn.minz);
		n.maxx = std::max(ln.maxx, rn.maxx); n.maxy = std::max(ln.maxy, rn.maxy); n.maxz = std::max(ln.maxz, rn.maxz);
		n.maxR = std::max(ln.maxR, rn.maxR);
		n.left = left; n.right = right;
		n.count = 0;
		nodes[size_t(idx)] = n;
		return idx;
	}

	void build(DrawClusters& cl, size_t count, const std::vector<uint8_t>& catVec,
	           const float lim[4], bool terrActive) {
		owner = &cl; ownerSize = count;
		terrainActive = terrActive;
		for (int k = 0; k < 4; ++k) reach[k] = lim[k];
		const size_t n = count;
		cats = catVec;
		order.resize(n);
		size_t begin[5] = { 0, 0, 0, 0, 0 };
		for (size_t i = 0; i < n; ++i) {
			const uint8_t c = cats[i];
			if (c < 4) ++begin[c + 1];
		}
		for (int k = 1; k < 5; ++k) begin[k] += begin[k - 1];
		size_t cur[4] = { begin[0], begin[1], begin[2], begin[3] };
		for (size_t i = 0; i < n; ++i) {
			const uint8_t c = cats[i];
			if (c < 4) order[cur[c]++] = uint32_t(i);
		}
		nodes.clear();
		nodes.reserve(n * 4 / 5 + 128);
		dynMark.assign(n, 0);
		dynList.clear();
		root = -1;
		for (int c = 0; c < 4; ++c)
			roots[c] = (begin[c] < begin[c + 1]) ? buildRec(cl, int(begin[c]), int(begin[c + 1])) : -1;
	}

	const Node* node(int32_t idx) const { return &nodes[size_t(idx)]; }
};

static ClusterBvh3ds clusterBvh;

struct TerrainBvh3ds {
	struct Node {
		float minx=0, miny=0, minz=0, maxx=0, maxy=0, maxz=0, maxR=0;
		uint32_t first=0, count=0, sub=0;
		int32_t left=-1, right=-1;
	};
	std::vector<Node> nodes;
	std::vector<uint32_t> order;
	const std::vector<PortEngine::TerrainChunk>* owner = nullptr;
	const void* terrPtr = nullptr;
	uint32_t revision = 0;
	int32_t root = -1;

	int32_t buildRec(const std::vector<PortEngine::TerrainChunk>& ch, int l, int r) {
		const int32_t idx = int32_t(nodes.size());
		nodes.emplace_back();
		Node n;
		n.first = uint32_t(l);
		n.sub = uint32_t(r - l);
		if (r - l <= 4) {
			float mnx=1e30f,mny=1e30f,mnz=1e30f,mxx=-1e30f,mxy=-1e30f,mxz=-1e30f,mr=0.f;
			for (int i = l; i < r; ++i) {
				const auto& c = ch[order[size_t(i)]];
				const float r0 = std::max(c.radius, 0.f);
				const float cx = c.center[0], cy = c.center[1], cz = c.center[2];
				if (cx-r0 < mnx) mnx = cx-r0;
				if (cy-r0 < mny) mny = cy-r0;
				if (cz-r0 < mnz) mnz = cz-r0;
				if (cx+r0 > mxx) mxx = cx+r0;
				if (cy+r0 > mxy) mxy = cy+r0;
				if (cz+r0 > mxz) mxz = cz+r0;
				if (r0 > mr) mr = r0;
			}
			n.minx=mnx; n.miny=mny; n.minz=mnz; n.maxx=mxx; n.maxy=mxy; n.maxz=mxz; n.maxR=mr;
			n.count = uint32_t(r - l);
			nodes[size_t(idx)] = n;
			return idx;
		}
		float cx0=1e30f,cx1=-1e30f,cy0=1e30f,cy1=-1e30f,cz0=1e30f,cz1=-1e30f;
		for (int i = l; i < r; ++i) {
			const auto& c = ch[order[size_t(i)]];
			if (c.center[0] < cx0) cx0 = c.center[0];
			if (c.center[0] > cx1) cx1 = c.center[0];
			if (c.center[1] < cy0) cy0 = c.center[1];
			if (c.center[1] > cy1) cy1 = c.center[1];
			if (c.center[2] < cz0) cz0 = c.center[2];
			if (c.center[2] > cz1) cz1 = c.center[2];
		}
		const float ex = cx1 - cx0, ey = cy1 - cy0, ez = cz1 - cz0;
		const int axis = (ex >= ey && ex >= ez) ? 0 : (ey >= ez ? 1 : 2);
		const int mid = (l + r) >> 1;
		auto cmp = [&](uint32_t a, uint32_t b) {
			const auto& ca = ch[a]; const auto& cb = ch[b];
			return axis == 0 ? ca.center[0] < cb.center[0] : (axis == 1 ? ca.center[1] < cb.center[1] : ca.center[2] < cb.center[2]);
		};
		std::nth_element(order.begin() + l, order.begin() + mid, order.begin() + r, cmp);
		const int32_t left = buildRec(ch, l, mid);
		const int32_t right = buildRec(ch, mid, r);
		const Node& ln = nodes[size_t(left)];
		const Node& rn = nodes[size_t(right)];
		n.minx = std::min(ln.minx, rn.minx); n.miny = std::min(ln.miny, rn.miny); n.minz = std::min(ln.minz, rn.minz);
		n.maxx = std::max(ln.maxx, rn.maxx); n.maxy = std::max(ln.maxy, rn.maxy); n.maxz = std::max(ln.maxz, rn.maxz);
		n.maxR = std::max(ln.maxR, rn.maxR);
		n.left = left; n.right = right; n.count = 0;
		nodes[size_t(idx)] = n;
		return idx;
	}

	void build(const PortEngine::Terrain& terr) {
		const auto& ch = terr.chunks();
		owner = &ch; terrPtr = &terr; revision = terr.revision();
		const size_t n = ch.size();
		order.resize(n);
		for (size_t i = 0; i < n; ++i) order[i] = uint32_t(i);
		nodes.clear();
		nodes.reserve(n * 4 / 5 + 128);
		root = -1;
		if (n != 0) root = buildRec(ch, 0, int(n));
	}
};

static TerrainBvh3ds terrainBvh;

void invalidateClusterDistance(const DrawClusters& clusters, uint32_t first, uint32_t count) {
	if (clusterBvh.owner == &clusters) {
		// A cluster that has been updated/moved is processed outside the static
		// BVH from now on, so its stale BVH bounds never have to force a rebuild.
		for (uint32_t i = first; i - first < count && i < clusterBvh.dynMark.size(); ++i) {
			if (clusterBvh.dynMark[i] == 0) {
				clusterBvh.dynMark[i] = 1;
				clusterBvh.dynList.push_back(i);
			}
		}
	}
	if (distanceOwner != &clusters) return;
	for (uint32_t i = first; i - first < count && i / 32 < farMask.size(); ++i)
		farMask[i / 32] &= ~(1u << (i % 32));
}
#endif

namespace {

constexpr uint32_t kOgMaxVerts = 3072;
constexpr uint32_t kOgMaxIndices = 3072;
constexpr size_t kCacheBudget = 2u << 20;

static_assert(sizeof(Resources::Vertex) == 36, "OpenGothic static vertex layout");
static_assert(sizeof(Resources::VertexA) == 92, "OpenGothic skinned vertex layout");

struct StaticVert {
	float pos[3];
	float norm[3];
	float uv[2];
};

struct SkinVert {
	float norm[3];
	float pos[4][3];
	uint8_t bone[4];
	float weight[4];
	uint16_t pu = 0, pv = 0;
	uint8_t acount = 0;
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

static bool decodeStatic(const StaticMesh* mesh, uint32_t firstMeshlet, uint32_t meshletCount, Slice& out,
                         std::vector<uint8_t>& vertexData, std::vector<uint8_t>& indexData) {
	if (mesh == nullptr) return false;
	const uint8_t* vbo = nullptr;
	const uint8_t* ibo = nullptr;
	size_t vboBytes = 0, iboBytes = 0;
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

static bool decodeAnim(const AnimMesh* mesh, uint32_t firstMeshlet, uint32_t meshletCount, Slice& out,
                       std::vector<uint8_t>& vertexData, std::vector<uint8_t>& indexData) {
	if (mesh == nullptr) return false;
	size_t vboBytes = 0, iboBytes = 0;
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
					const float rawU = rdF32(vp + 3 * 4), rawV = rdF32(vp + 4 * 4);
					const float pu = rawU - 32.0f * float(int(rawU * (1.0f / 32.0f)));
					const float pv = rawV - 32.0f * float(int(rawV * (1.0f / 32.0f)));
					int piu = int(pu * 1024.0f + 0.5f); if (piu > 32767) piu = 32767; if (piu < -32767) piu = -32767;
					int piv = int(pv * 1024.0f + 0.5f); if (piv > 32767) piv = 32767; if (piv < -32767) piv = -32767;
					sv.pu = uint16_t(int16_t(piu));
					sv.pv = uint16_t(int16_t(piv));
					for (int j = 0; j < 4; ++j) {
						sv.pos[j][0] = rdF32(vp + size_t(6 + j * 3 + 0) * 4);
						sv.pos[j][1] = rdF32(vp + size_t(6 + j * 3 + 1) * 4);
						sv.pos[j][2] = rdF32(vp + size_t(6 + j * 3 + 2) * 4);
						sv.weight[j] = rdF32(vp + size_t(19 + j) * 4);
					}
					std::memcpy(sv.bone, vp + 18 * 4, 4);
					uint8_t ac = 0;
					for (int j = 0; j < 4; ++j) {
						if (sv.weight[j] > 1e-5f && sv.bone[j] < out.bonesCount) {
							if (ac != j) {
								sv.bone[ac] = sv.bone[j];
								sv.weight[ac] = sv.weight[j];
								sv.pos[ac][0] = sv.pos[j][0]; sv.pos[ac][1] = sv.pos[j][1]; sv.pos[ac][2] = sv.pos[j][2];
							}
							++ac;
						}
					}
					sv.acount = ac;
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
	// Persistent static GPU mesh for this cluster (WorldVertex layout). It is
	// rebuilt/updated in place only when the packed CPU vertices change (light
	// generation, instance transform or slice change), never per frame.
	g3::gfx::Mesh* gpuMesh = nullptr;
	uint32_t gpuBytes = 0;
	uint32_t gpuVertexCount = 0;
	uint32_t gpuIndexCount = 0;
	uint32_t gpuRevision = 0;
	uint32_t gpuLightGen = 0;
	bool valid = false;
	bool streaming = false;
};


struct AnimSkinBase {
	uint8_t instM[48] = {};
	uint32_t lightGen = 0;
	uint32_t lastFrame = 0;
	uint32_t bucket = 0, firstMeshlet = 0, meshletCount = 0, instanceId = 0;
	std::vector<g3::WorldVertex> base;
};

constexpr size_t kMeshCacheBudget = 2u << 20;
// Linear-heap budgets for persistent GPU geometry. Terrain and static objects
// are merged into per-material/texture batches, created lazily for visible
// geometry and evicted LRU when over budget; anything that does not fit falls
// back to per-cluster/streaming paths.
constexpr size_t kTerrainMeshBudget = 1280u << 10;
constexpr size_t kStaticGpuBudget = 1024u << 10;

inline uint32_t floatBits(float v) {
	uint32_t u = 0;
	std::memcpy(&u, &v, sizeof(u));
	return u;
}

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
	// One entry per cached cluster, allocated lazily. A dense array would cost
	// more than 3 MB on the console for ~20k clusters before drawing anything.
	std::vector<std::unique_ptr<CachedMesh>> meshSlots;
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
	// 1 byte per bucket: bit0 ready, bit1 has a mesh, bit2 animated. Lets the
	// cluster loop decide distance reach without touching the large Bucket.
	std::vector<uint8_t> bucketInfo;
	// Persistent terrain batch (one per contiguous material-state run of the
	// sorted visible chunk list). Keyed by the run's first material id; its
	// geometry is rebuilt only when the visible chunk set or light changes.
	struct TerrainBatch {
		g3::gfx::Mesh* mesh = nullptr;
		uint32_t firstMaterial = 0;
		uint32_t lightGen = 0;
		uint32_t lastFrame = 0;
		uint32_t bytes = 0;
		uint32_t itemCount = 0;
		uint32_t totalVerts = 0;
		uint32_t totalIndices = 0;
		uint64_t hash = 0;
		g3::gfx::Texture* tex = nullptr;
		uint32_t flags = 0;
		float opacity = 1.0f;
		float origin[3] = {};
		float scale = 1.0f;
	};
	std::vector<TerrainBatch> terrainBatches;
	size_t terrainBatchBytes = 0;
	uint32_t terrainRevisionKey = 0;
	bool legacyWorld = false;
	bool legacyCharacters = false;
	bool legacyVobs = false;
	// Persistent merged static batches, one per visible material state
	// (texture + flags + opacity). Vertices are copied from the per-cluster
	// CachedMesh CPU cache only when the visible cluster set or light changes.
	struct StaticBatchEntry {
		g3::gfx::Mesh* mesh = nullptr;
		g3::gfx::Texture* tex = nullptr;
		uint32_t flags = 0;
		uint32_t opacityBits = 0;
		uint32_t lightGen = 0;
		uint32_t lastFrame = 0;
		uint32_t bytes = 0;
		uint32_t itemCount = 0;
		uint32_t totalVerts = 0;
		uint32_t totalIndices = 0;
		uint64_t hash = 0;
	};
	std::vector<StaticBatchEntry> staticBatches;
	std::vector<DrawItem*> staticItems;
	struct TerrainViewItem {
		uint32_t ci = 0;
		g3::gfx::Texture* tex = nullptr;
		uint32_t flags = 0;
		float opacity = 1.0f;
	};
	std::vector<TerrainViewItem> terrainView;
	size_t staticGpuBytes = 0;
	struct TrimOld {
		uint32_t last = 0;
		uint32_t slot = 0;
	};
	std::vector<TrimOld> trimOld;
	std::vector<uint8_t> decodeVboScratch;
	std::vector<uint8_t> decodeIboScratch;
	std::vector<g3::WorldVertex> mergeVerts;
	std::vector<uint16_t> mergeIndices;
	std::vector<g3::WorldVertex> skinOut;
	std::vector<uint16_t> skinIdxOut;
	std::unordered_map<uint32_t, AnimSkinBase> animSkinBases;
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

	void destroyCachedGpu(CachedMesh& cm) {
		if (cm.gpuMesh != nullptr) {
			if (staticGpuBytes >= cm.gpuBytes) staticGpuBytes -= cm.gpuBytes;
			else staticGpuBytes = 0;
			g3::gfx::meshDestroy(cm.gpuMesh);
			cm.gpuMesh = nullptr;
		}
		cm.gpuBytes = 0;
		cm.gpuVertexCount = 0;
		cm.gpuIndexCount = 0;
		cm.gpuRevision = 0;
		cm.gpuLightGen = 0;
	}

	void destroyTerrainBatchMesh(TerrainBatch& b) {
		if (b.mesh != nullptr) {
			g3::gfx::meshDestroy(b.mesh);
			b.mesh = nullptr;
			if (terrainBatchBytes >= b.bytes) terrainBatchBytes -= b.bytes;
			else terrainBatchBytes = 0;
		}
		b.bytes = 0;
		b.hash = 0;
		b.itemCount = 0;
		b.totalVerts = 0;
		b.totalIndices = 0;
		b.lightGen = 0;
	}

	void clearTerrainCache() {
		for (auto& b : terrainBatches) destroyTerrainBatchMesh(b);
		terrainBatches.clear();
		terrainView.clear();
		terrainBatchBytes = 0;
	}

	void destroyStaticBatchMesh(StaticBatchEntry& b) {
		if (b.mesh != nullptr) {
			g3::gfx::meshDestroy(b.mesh);
			b.mesh = nullptr;
			if (staticGpuBytes >= b.bytes) staticGpuBytes -= b.bytes;
			else staticGpuBytes = 0;
		}
		b.bytes = 0;
		b.hash = 0;
		b.itemCount = 0;
		b.totalVerts = 0;
		b.totalIndices = 0;
		b.lightGen = 0;
	}

	void clearMeshCache() {
		for (auto& slot : meshSlots) {
			if (!slot) continue;
			if (slot->skinMesh != nullptr) {
				g3::gfx::meshDestroy(slot->skinMesh);
				slot->skinMesh = nullptr;
			}
			destroyCachedGpu(*slot);
		}
		meshSlots.clear();
		meshCacheBytes = 0;
		for (auto& b : staticBatches) destroyStaticBatchMesh(b);
		staticBatches.clear();
		staticItems.clear();
		staticGpuBytes = 0;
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

	bool bucketInfoGet(size_t bid, const std::vector<DrawBuckets::Bucket>& buckets, bool& anim) {
		if (bid >= buckets.size()) return false;
		if (bid >= bucketInfo.size()) bucketInfo.resize(bid + 1, 0);
		uint8_t f = bucketInfo[bid];
		if ((f & 1u) == 0) {
			const DrawBuckets::Bucket& b = buckets[bid];
			f = 1u;
			if (b.staticMesh != nullptr || b.animMesh != nullptr) {
				f |= 2u;
				if (b.animMesh != nullptr) f |= 4u;
			}
			bucketInfo[bid] = f;
		}
		anim = (f & 4u) != 0;
		return (f & 2u) != 0;
	}

	void reset() {
		bucketTex.clear();
		bucketInfo.clear();
		clearTerrainCache();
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
		staticItems.clear();
		staticBatches.clear();
		trimOld.clear();
		animSkinBases.clear();
		std::vector<uint8_t>().swap(decodeVboScratch);
		std::vector<uint8_t>().swap(decodeIboScratch);
		std::vector<g3::WorldVertex>().swap(skinOut);
		std::vector<uint16_t>().swap(skinIdxOut);
		std::vector<g3::gfx::OgVertex>().swap(frameVerts);
		std::vector<g3::gfx::OgVertex>().swap(terrainVerts);
		std::vector<uint16_t>().swap(emitSmall);
		std::vector<g3::WorldVertex>().swap(mergeVerts);
		std::vector<uint16_t>().swap(mergeIndices);
		cache.clear();
		// Reset is also used during low-memory recovery. Release the bucket
		// array without allocating a replacement until the next draw.
		decltype(cache){}.swap(cache);
		cachedWorld = nullptr;
		cacheBytes = 0;
		terrainRevisionKey = 0;
		staticGpuBytes = 0;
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
			ok = decodeAnim(item.bucket->animMesh, key.firstMeshlet, key.meshletCount, s,
			                decodeVboScratch, decodeIboScratch);
		else
			ok = decodeStatic(item.bucket->staticMesh, key.firstMeshlet, key.meshletCount, s,
			                  decodeVboScratch, decodeIboScratch);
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
			for (int k = 0; k < sv.acount; ++k) {
				const float w = sv.weight[k];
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
			ov.u = float(sv.pu) * (1.0f / 1024.0f); ov.v = float(sv.pv) * (1.0f / 1024.0f);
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

	bool makeStaticGpuRoom(size_t need) {
		if (staticGpuBytes + need <= kStaticGpuBudget) return true;
		const size_t target = kStaticGpuBudget * 3 / 4;
		trimOld.clear();
		for (size_t i = 0; i < staticBatches.size(); ++i) {
			const StaticBatchEntry& b = staticBatches[i];
			if (b.mesh == nullptr || b.lastFrame == frameSerial) continue;
			trimOld.push_back(TrimOld {b.lastFrame, uint32_t(i)});
		}
		std::sort(trimOld.begin(), trimOld.end(), [](const TrimOld& a, const TrimOld& b) {
			return a.last < b.last;
		});
		for (const TrimOld& e : trimOld) {
			if (staticGpuBytes + need <= target) break;
			if (e.slot >= staticBatches.size()) continue;
			StaticBatchEntry& b = staticBatches[e.slot];
			if (b.mesh == nullptr) continue;
			destroyStaticBatchMesh(b);
		}
		if (staticGpuBytes + need <= kStaticGpuBudget) return true;
		trimOld.clear();
		for (size_t i = 0; i < meshSlots.size(); ++i) {
			if (!meshSlots[i]) continue;
			const CachedMesh& cm = *meshSlots[i];
			if (cm.gpuMesh == nullptr || cm.lastFrame == frameSerial) continue;
			trimOld.push_back(TrimOld {cm.lastFrame, uint32_t(i)});
		}
		std::sort(trimOld.begin(), trimOld.end(), [](const TrimOld& a, const TrimOld& b) {
			return a.last < b.last;
		});
		for (const TrimOld& e : trimOld) {
			if (staticGpuBytes + need <= target) break;
			if (e.slot >= meshSlots.size() || !meshSlots[e.slot]) continue;
			CachedMesh& cm = *meshSlots[e.slot];
			if (cm.gpuMesh == nullptr) continue;
			destroyCachedGpu(cm);
		}
		return staticGpuBytes + need <= kStaticGpuBudget;
	}

	bool ensureCachedGpu(CachedMesh& cm) {
		if (!cm.valid || cm.vertexCount == 0 || cm.indexCount == 0 ||
		    cm.verts.size() != cm.vertexCount || cm.indices.size() != cm.indexCount)
			return false;
		if (cm.gpuMesh != nullptr && cm.gpuRevision == cm.revision && cm.gpuLightGen == cm.lightGen)
			return true;
		// Rebuild rather than meshUpdate() in place: with overlapped frames the
		// GPU may still be reading the previous frame's buffer. The old mesh is
		// retired through the backend graveyard at frame end.
		if (cm.gpuMesh != nullptr) destroyCachedGpu(cm);
		const size_t need = size_t(cm.vertexCount) * sizeof(g3::WorldVertex) +
		                    size_t(cm.indexCount) * sizeof(uint16_t);
		if (!makeStaticGpuRoom(need)) return false;
		g3::WorldVertex* vp = nullptr;
		uint16_t* ip = nullptr;
		if (!g3::gfx::ogMeshWriteBegin(cm.vertexCount, cm.indexCount, &vp, &ip)) return false;
		std::memcpy(vp, cm.verts.data(), size_t(cm.vertexCount) * sizeof(g3::WorldVertex));
		std::memcpy(ip, cm.indices.data(), size_t(cm.indexCount) * sizeof(uint16_t));
		g3::gfx::Mesh* mesh = g3::gfx::ogMeshWriteEnd();
		if (mesh == nullptr) return false;
		cm.gpuMesh = mesh;
		cm.gpuBytes = uint32_t(need);
		cm.gpuVertexCount = cm.vertexCount;
		cm.gpuIndexCount = cm.indexCount;
		cm.gpuRevision = cm.revision;
		cm.gpuLightGen = cm.lightGen;
		staticGpuBytes += need;
		return true;
	}

	CachedMesh* getCachedMesh(const DrawItem& item, const uint8_t* instBuf, size_t instBytes) {
		const bool hasInst = !item.landscape;
		InstDesc inst {};
		if (hasInst && !readInst(instBuf, instBytes, item.cluster->instanceId, inst)) return nullptr;
		const uint32_t ci = item.clusterIndex;
		if (ci >= meshSlots.size()) meshSlots.resize(size_t(ci) + 1);
		if (!meshSlots[ci]) meshSlots[ci] = std::make_unique<CachedMesh>();
		CachedMesh& cm = *meshSlots[ci];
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
		destroyCachedGpu(cm);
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
		trimOld.clear();
		for (size_t i = 0; i < meshSlots.size(); ++i) {
			if (!meshSlots[i]) continue;
			const CachedMesh& cm = *meshSlots[i];
			if (!cm.valid || cm.lastFrame == frameSerial) continue;
			trimOld.push_back(TrimOld {cm.lastFrame, uint32_t(i)});
		}
		std::sort(trimOld.begin(), trimOld.end(), [](const TrimOld& a, const TrimOld& b) { return a.last < b.last; });
		const size_t target = kMeshCacheBudget * 3 / 4;
		for (const TrimOld& e : trimOld) {
			if (meshCacheBytes <= target) break;
			if (e.slot >= meshSlots.size() || !meshSlots[e.slot]) continue;
			CachedMesh& cm = *meshSlots[e.slot];
			if (!cm.valid) continue;
			if (cm.skinMesh != nullptr) { g3::gfx::meshDestroy(cm.skinMesh); cm.skinMesh = nullptr; }
			destroyCachedGpu(cm);
			meshCacheBytes -= cm.bytes;
			cm.valid = false;
			cm.streaming = false;
			cm.bytes = 0;
			cm.vertexCount = cm.indexCount = 0;
			// Actually return the heap allocation: clear() keeps capacity, and
			// the console heap is tight.
			std::vector<g3::WorldVertex>().swap(cm.verts);
			std::vector<uint16_t>().swap(cm.indices);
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

	__attribute__((noinline))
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
		const float* const boneBase = boneScratch.data();
		const float im0 = inst.m[0], im1 = inst.m[1], im2 = inst.m[2];
		const float im3 = inst.m[3], im4 = inst.m[4], im5 = inst.m[5];
		const float im6 = inst.m[6], im7 = inst.m[7], im8 = inst.m[8];
		const float ldx = appliedLight.dir[0], ldy = appliedLight.dir[1], ldz = appliedLight.dir[2];
		const float amb0 = appliedLight.amb[0], amb1 = appliedLight.amb[1], amb2 = appliedLight.amb[2];
		const float sun0 = appliedLight.sunK[0], sun1 = appliedLight.sunK[1], sun2 = appliedLight.sunK[2];
		AnimSkinBase* skinBase = nullptr;
		if (fatness == 0.0f) {
			const uint32_t ci = item.clusterIndex;
			auto it = animSkinBases.find(ci);
			if (it != animSkinBases.end()) {
				AnimSkinBase& b = it->second;
				if (b.lightGen == lightGeneration && b.bucket == item.bucketId &&
				    b.firstMeshlet == item.cluster->firstMeshlet &&
				    b.meshletCount == item.cluster->meshletCount &&
				    b.instanceId == item.cluster->instanceId &&
				    b.base.size() == slice.av.size() &&
				    std::memcmp(b.instM, inst.m, sizeof(inst.m)) == 0) {
					b.lastFrame = frameSerial;
					skinBase = &b;
				}
			}
			if (skinBase == nullptr) {
				if (animSkinBases.size() >= 12) {
					uint32_t oldKey = 0, oldest = 0xFFFFFFFFu;
					for (const auto& kv : animSkinBases)
						if (kv.second.lastFrame < oldest) { oldest = kv.second.lastFrame; oldKey = kv.first; }
					animSkinBases.erase(oldKey);
				}
				AnimSkinBase& b = animSkinBases[ci];
				b.lightGen = lightGeneration;
				std::memcpy(b.instM, inst.m, sizeof(inst.m));
				b.bucket = item.bucketId;
				b.firstMeshlet = item.cluster->firstMeshlet;
				b.meshletCount = item.cluster->meshletCount;
				b.instanceId = item.cluster->instanceId;
				b.lastFrame = frameSerial;
				b.base.resize(slice.av.size());
				g3::WorldVertex* bp = b.base.data();
				for (size_t i = 0; i < slice.av.size(); ++i) {
					const SkinVert& sv = slice.av[i];
					const float nx = sv.norm[0], ny = sv.norm[1], nz = sv.norm[2];
					float wx = im0 * nx + im3 * ny + im6 * nz;
					float wy = im1 * nx + im4 * ny + im7 * nz;
					float wz = im2 * nx + im5 * ny + im8 * nz;
					const float l2 = wx * wx + wy * wy + wz * wz;
					if (l2 <= 1e-12f) {
						wx = 0.0f; wy = 1.0f; wz = 0.0f;
					} else if (!(l2 >= 0.98f && l2 <= 1.02f)) {
						const float invn = 1.0f / std::sqrt(l2);
						wx *= invn; wy *= invn; wz *= invn;
					}
					float dot = wx * ldx + wy * ldy + wz * ldz;
					if (dot < 0.0f) dot = 0.0f;
					const float hemi = 0.75f + 0.25f * wy;
					float c0 = amb0 * hemi + sun0 * dot;
					float c1 = amb1 * hemi + sun1 * dot;
					float c2 = amb2 * hemi + sun2 * dot;
					if (c0 < 0.0f) c0 = 0.0f; else if (c0 > 1.0f) c0 = 1.0f;
					if (c1 < 0.0f) c1 = 0.0f; else if (c1 > 1.0f) c1 = 1.0f;
					if (c2 < 0.0f) c2 = 0.0f; else if (c2 > 1.0f) c2 = 1.0f;
					g3::WorldVertex& w = bp[i];
					w.x = 0; w.y = 0; w.z = 0; w.w = 1;
					w.u = sv.pu; w.v = sv.pv;
					w.r = cachePackU8(c0); w.g = cachePackU8(c1); w.b = cachePackU8(c2); w.a = 255;
				}
				skinBase = &b;
			}
		}
		skinOut.resize(slice.av.size());
		g3::WorldVertex* const outV = skinOut.data();
		g3::WorldVertex* const baseV = skinBase != nullptr ? skinBase->base.data() : nullptr;
		for (size_t i = 0; i < slice.av.size(); ++i) {
			const SkinVert& sv = slice.av[i];
			float bx = 0.0f, by = 0.0f, bz = 0.0f;
			const int ac = sv.acount;
			for (int k = 0; k < ac; ++k) {
				const float w = sv.weight[k];
				const float* m = boneBase + size_t(sv.bone[k]) * 16u;
				const float px = sv.pos[k][0], py = sv.pos[k][1], pz = sv.pos[k][2];
				bx += (m[0] * px + m[4] * py + m[8] * pz + m[12]) * w;
				by += (m[1] * px + m[5] * py + m[9] * pz + m[13]) * w;
				bz += (m[2] * px + m[6] * py + m[10] * pz + m[14]) * w;
			}
			g3::WorldVertex& w = outV[i];
			if (baseV != nullptr) {
				w = baseV[i];
				w.x = cachePackI16((bx - ox) * inv);
				w.y = cachePackI16((by - oy) * inv);
				w.z = cachePackI16((bz - oz) * inv);
			} else {
				const float nx = sv.norm[0], ny = sv.norm[1], nz = sv.norm[2];
				float wx = im0 * nx + im3 * ny + im6 * nz;
				float wy = im1 * nx + im4 * ny + im7 * nz;
				float wz = im2 * nx + im5 * ny + im8 * nz;
				const float l2 = wx * wx + wy * wy + wz * wz;
				if (l2 <= 1e-12f) {
					wx = 0.0f; wy = 1.0f; wz = 0.0f;
				} else if (!(l2 >= 0.98f && l2 <= 1.02f)) {
					const float invn = 1.0f / std::sqrt(l2);
					wx *= invn; wy *= invn; wz *= invn;
				}
				if (fatness != 0.0f) {
					bx += wx * fatness; by += wy * fatness; bz += wz * fatness;
				}
				w.x = cachePackI16((bx - ox) * inv);
				w.y = cachePackI16((by - oy) * inv);
				w.z = cachePackI16((bz - oz) * inv);
				w.w = 1;
				w.u = sv.pu;
				w.v = sv.pv;
				float dot = wx * ldx + wy * ldy + wz * ldz;
				if (dot < 0.0f) dot = 0.0f;
				const float hemi = 0.75f + 0.25f * wy;
				float c0 = amb0 * hemi + sun0 * dot;
				float c1 = amb1 * hemi + sun1 * dot;
				float c2 = amb2 * hemi + sun2 * dot;
				if (c0 < 0.0f) c0 = 0.0f; else if (c0 > 1.0f) c0 = 1.0f;
				if (c1 < 0.0f) c1 = 0.0f; else if (c1 > 1.0f) c1 = 1.0f;
				if (c2 < 0.0f) c2 = 0.0f; else if (c2 > 1.0f) c2 = 1.0f;
				w.r = cachePackU8(c0);
				w.g = cachePackU8(c1);
				w.b = cachePackU8(c2);
				w.a = 255;
			}
		}
		std::memcpy(dstV, outV, slice.av.size() * sizeof(g3::WorldVertex));
		skinIdxOut.resize(slice.ai.size());
		for (size_t i = 0; i < slice.ai.size(); ++i) {
			if (slice.ai[i] > 0xFFFFu) return false;
			skinIdxOut[i] = uint16_t(base + uint16_t(slice.ai[i]));
		}
		std::memcpy(dstI, skinIdxOut.data(), slice.ai.size() * sizeof(uint16_t));
		outIndices = uint32_t(slice.ai.size());
		return true;
	}

	StaticBatchEntry* findStaticBatch(g3::gfx::Texture* tex, uint32_t flags, uint32_t opacityBits) {
		StaticBatchEntry* reuseSlot = nullptr;
		for (auto& b : staticBatches) {
			if (b.tex == tex && b.flags == flags && b.opacityBits == opacityBits) return &b;
			if (b.mesh == nullptr && b.lastFrame != frameSerial && reuseSlot == nullptr) reuseSlot = &b;
		}
		if (reuseSlot != nullptr) {
			destroyStaticBatchMesh(*reuseSlot);
			*reuseSlot = StaticBatchEntry {};
			reuseSlot->tex = tex;
			reuseSlot->flags = flags;
			reuseSlot->opacityBits = opacityBits;
			return reuseSlot;
		}
		staticBatches.emplace_back();
		StaticBatchEntry& b = staticBatches.back();
		b.tex = tex;
		b.flags = flags;
		b.opacityBits = opacityBits;
		return &b;
	}

	bool buildStaticBatch(StaticBatchEntry& b, size_t start, size_t end, uint64_t hash) {
		uint32_t tv = 0, ti = 0;
		for (size_t k = start; k < end; ++k) {
			const CachedMesh& cm = *staticItems[k]->cached;
			tv += cm.vertexCount;
			ti += cm.indexCount;
			if (tv > 65000u || ti > (1u << 20)) return false;
		}
		if (tv == 0 || ti < 3) return false;
		const size_t need = size_t(tv) * sizeof(g3::WorldVertex) + size_t(ti) * sizeof(uint16_t);
		if (!makeStaticGpuRoom(need)) return false;
		g3::WorldVertex* vp = nullptr;
		uint16_t* ip = nullptr;
		if (!g3::gfx::ogMeshWriteBegin(tv, ti, &vp, &ip)) return false;
		uint32_t vo = 0, io = 0;
		for (size_t k = start; k < end; ++k) {
			CachedMesh& cm = *staticItems[k]->cached;
			std::memcpy(vp + vo, cm.verts.data(), size_t(cm.vertexCount) * sizeof(g3::WorldVertex));
			uint16_t* dst = ip + io;
			const uint16_t* src = cm.indices.data();
			const uint16_t base = uint16_t(vo);
			for (uint32_t j = 0; j < cm.indexCount; ++j) dst[j] = uint16_t(base + src[j]);
			vo += cm.vertexCount;
			io += cm.indexCount;
		}
		g3::gfx::Mesh* mesh = g3::gfx::ogMeshWriteEnd();
		if (mesh == nullptr) return false;
		b.mesh = mesh;
		b.bytes = uint32_t(need);
		b.totalVerts = tv;
		b.totalIndices = ti;
		b.itemCount = uint32_t(end - start);
		b.lightGen = lightGeneration;
		b.lastFrame = frameSerial;
		b.hash = hash;
		staticGpuBytes += need;
		return true;
	}

	uint64_t hashStaticRun(size_t start, size_t end) const {
		uint64_t h = 1469598103934665603ull;
		auto mix = [&](uint64_t v) {
			h ^= v;
			h *= 1099511628211ull;
			h ^= h >> 32;
		};
		mix(lightGeneration);
		mix(uint64_t(end - start));
		for (size_t k = start; k < end; ++k) {
			const DrawItem& it = *staticItems[k];
			const CachedMesh& cm = *it.cached;
			const DrawClusters::Cluster& c = *it.cluster;
			mix(it.bucketId);
			mix(c.firstMeshlet);
			mix(c.meshletCount);
			mix(c.instanceId);
			mix(cm.revision);
			mix(cm.vertexCount);
			mix(cm.indexCount);
		}
		return h;
	}

	bool drawCachedSingle(DrawItem& item) {
		CachedMesh& cm = *item.cached;
		if (!ensureCachedGpu(cm)) {
			if (item.slice == nullptr) item.slice = getSlice(item);
			item.cached = nullptr;
			return false;
		}
		g3::gfx::ogCachedMaterial(item.tex, item.gfxFlags, item.opacity);
		g3::gfx::ogCachedDrawRange(cm.gpuMesh, 0, cm.indexCount, sceneOrigin, sceneScale);
		stats.triangles += cm.indexCount / 3;
		stats.vertices += cm.vertexCount;
		return true;
	}

	void drawOpaqueItems(std::vector<DrawItem>& items, const uint8_t* instBuf, size_t instBytes) {
		resolveOpaqueItems(items, instBuf, instBytes);

		// Non-streaming static clusters are merged into persistent batches per
		// material state (texture/flags/opacity) in the already sorted order.
		// A batch is rebuilt only when its visible cluster set or light changes.
		staticItems.clear();
		staticItems.reserve(items.size());
		for (DrawItem& item : items)
			if (item.cached != nullptr && !item.cached->streaming) staticItems.push_back(&item);
		size_t ss = 0;
		while (ss < staticItems.size()) {
			const DrawItem& first = *staticItems[ss];
			const uint32_t firstOpacity = floatBits(first.opacity);
			size_t se = ss + 1;
			while (se < staticItems.size()) {
				const DrawItem& it = *staticItems[se];
				if (it.tex != first.tex || it.gfxFlags != first.gfxFlags ||
				    floatBits(it.opacity) != firstOpacity)
					break;
				++se;
			}
			uint32_t tv = 0, ti = 0;
			bool fits = true;
			for (size_t k = ss; k < se; ++k) {
				const CachedMesh& cm = *staticItems[k]->cached;
				if (cm.vertexCount == 0 || cm.indexCount < 3) { fits = false; break; }
				tv += cm.vertexCount;
				ti += cm.indexCount;
				if (tv > 65000u || ti > (1u << 20)) { fits = false; break; }
			}
			if (!fits || tv == 0 || ti < 3) {
				for (size_t k = ss; k < se; ++k) drawCachedSingle(*staticItems[k]);
				ss = se;
				continue;
			}
			const uint64_t h = hashStaticRun(ss, se);
			StaticBatchEntry* b = findStaticBatch(first.tex, first.gfxFlags, firstOpacity);
			bool reusable = b->mesh != nullptr && b->hash == h && b->itemCount == uint32_t(se - ss) &&
			                b->lightGen == lightGeneration && b->totalIndices == ti;
			if (!reusable) {
				if (b->mesh != nullptr) destroyStaticBatchMesh(*b);
				reusable = buildStaticBatch(*b, ss, se, h);
			}
			if (reusable && b->mesh != nullptr) {
				b->lastFrame = frameSerial;
				g3::gfx::ogCachedMaterial(first.tex, first.gfxFlags, first.opacity);
				g3::gfx::ogCachedDrawRange(b->mesh, 0, b->totalIndices, sceneOrigin, sceneScale);
				stats.triangles += b->totalIndices / 3;
				stats.vertices += b->totalVerts;
			} else {
				for (size_t k = ss; k < se; ++k) drawCachedSingle(*staticItems[k]);
			}
			ss = se;
		}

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
		size_t start = 0;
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
			animRanges.clear();
			g3::WorldVertex* vp = nullptr;
			uint16_t* ip = nullptr;
			const bool began = g3::gfx::ogMergedBegin(tv, ti, &vp, &ip);
			if (!began) {
				for (size_t k = start; k < end; ++k) {
					DrawItem& it = *cachedItems[k];
					if (it.slice != nullptr) drawAnim(it, *it.slice, instBuf, instBytes);
				}
				start = end;
				continue;
			}
			// Skin directly into the backend's merged buffer: no intermediate
			// mergeVerts/mergeIndices copies.
			uint32_t vo = 0, io = 0;
			for (size_t k = start; k < end; ++k) {
				DrawItem& item = *cachedItems[k];
				uint32_t ic = 0, vc = 0;
				if (item.cached != nullptr && item.cached->streaming) {
					CachedMesh& cm = *item.cached;
					vc = cm.vertexCount;
					ic = cm.indexCount;
					if (vc == 0 || ic < 3) continue;
					std::memcpy(vp + vo, cm.verts.data(), size_t(vc) * sizeof(g3::WorldVertex));
					uint16_t* dst = ip + io;
					const uint16_t* src = cm.indices.data();
					const uint16_t base = uint16_t(vo);
					for (uint32_t j = 0; j < ic; ++j) dst[j] = uint16_t(base + src[j]);
				} else {
					Slice& sl = *item.slice;
					vc = uint32_t(sl.av.size());
					if (!writeSkinnedPacked(item, sl, instBuf, instBytes, vp + vo,
					                        ip + io, uint16_t(vo), ic)) {
						++stats.clustersSkipped;
						continue;
					}
					++stats.skinnedClusters;
				}
				if (ic == 0) continue;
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
			if (io == 0) {
				g3::gfx::ogMergedEnd();
				start = end;
				continue;
			}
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
			if (item.cached != nullptr) continue;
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
#ifdef __3DS__
		if (terrainBvh.terrPtr != &terr || terrainBvh.revision != terr.revision() ||
		    terrainBvh.owner != &chunks)
			terrainBvh.build(terr);
		auto addChunk = [&](uint32_t i) {
			const PortEngine::TerrainChunk& ch = chunks[i];
			const float dx = ch.center[0] - eye.x;
			const float dy = ch.center[1] - eye.y;
			const float dz = ch.center[2] - eye.z;
			const float lim = drawCm + ch.radius;
			if (dx * dx + dy * dy + dz * dz > lim * lim) return;
			for (int p = 0; p < 6; ++p) {
				const float* pl = frustum.p[p];
				if (pl[0] * ch.center[0] + pl[1] * ch.center[1] + pl[2] * ch.center[2] + pl[3] <
				    -ch.radius * planeLen[p])
					return;
			}
			Material* mat = terr.getMaterial(ch.material);
			if (mat == nullptr) return;
			if (mat->alpha == Material::Solid || mat->alpha == Material::AlphaTest)
				terrainOpaque.push_back(i);
			else
				terrainBlended.push_back(i);
		};
		int32_t stack[128];
		int sp = 0;
		if (terrainBvh.root >= 0) stack[sp++] = terrainBvh.root;
		while (sp > 0) {
			const auto& n = terrainBvh.nodes[size_t(stack[--sp])];
			bool out = false;
			for (int p = 0; p < 6; ++p) {
				const float* pl = frustum.p[p];
				const float px = pl[0] >= 0.0f ? n.maxx : n.minx;
				const float py = pl[1] >= 0.0f ? n.maxy : n.miny;
				const float pz = pl[2] >= 0.0f ? n.maxz : n.minz;
				if (pl[0] * px + pl[1] * py + pl[2] * pz + pl[3] < 0.0f) { out = true; break; }
			}
			if (out) continue;
			const float dxn = eye.x < n.minx ? n.minx - eye.x : (eye.x > n.maxx ? eye.x - n.maxx : 0.0f);
			const float dyn = eye.y < n.miny ? n.miny - eye.y : (eye.y > n.maxy ? eye.y - n.maxy : 0.0f);
			const float dzn = eye.z < n.minz ? n.minz - eye.z : (eye.z > n.maxz ? eye.z - n.maxz : 0.0f);
			const float lim = drawCm;
			if (dxn * dxn + dyn * dyn + dzn * dzn > lim * lim) continue;
			if (n.left < 0) {
				const uint32_t e = n.first + n.count;
				for (uint32_t k = n.first; k < e; ++k)
					addChunk(terrainBvh.order[k]);
			} else {
				stack[sp++] = n.left;
				stack[sp++] = n.right;
			}
		}
#else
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
#endif
		auto cmp = [&terr](uint32_t a, uint32_t b) {
			const auto& ca = terr.chunks()[a];
			const auto& cb = terr.chunks()[b];
			if (ca.material != cb.material) return ca.material < cb.material;
			return a < b;
		};
		std::sort(terrainOpaque.begin(), terrainOpaque.end(), cmp);
		std::sort(terrainBlended.begin(), terrainBlended.end(), cmp);
	}

	static float terrainChunkScale(const PortEngine::TerrainChunk& ch) {
		const float s = ch.radius / 30000.0f;
		const float minS = 1.0f / 16384.0f;
		return s > minS ? s : minS;
	}

	void packTerrainChunk(const PortEngine::TerrainChunk& ch, const PortEngine::TerrainVertex* src,
	                      const float origin[3], float scale, g3::WorldVertex* dst) const {
		const float inv = 1.0f / scale;
		const float ox = origin[0], oy = origin[1], oz = origin[2];
		for (uint32_t i = 0; i < ch.vertexCount; ++i) {
			const PortEngine::TerrainVertex& tv = src[i];
			float wn[3] = {float(tv.norm[0]) * (1.0f / 127.0f),
			               float(tv.norm[1]) * (1.0f / 127.0f),
			               float(tv.norm[2]) * (1.0f / 127.0f)};
			normalizeNorm(wn);
			float wp[3];
			for (int c = 0; c < 3; ++c)
				wp[c] = ch.origin[c] + float(tv.pos[c]) * ch.scale[c];
			g3::WorldVertex& w = dst[i];
			w.x = cachePackI16((wp[0] - ox) * inv);
			w.y = cachePackI16((wp[1] - oy) * inv);
			w.z = cachePackI16((wp[2] - oz) * inv);
			w.w = 1;
			const float u0 = PortEngine::terrainHalfToFloat(tv.uv[0]);
			const float v0 = PortEngine::terrainHalfToFloat(tv.uv[1]);
			const float u = u0 - 32.0f * float(int(u0 * (1.0f / 32.0f)));
			const float v = v0 - 32.0f * float(int(v0 * (1.0f / 32.0f)));
			w.u = cachePackI16(u * 1024.0f);
			w.v = cachePackI16(v * 1024.0f);
			float col[3];
			shadeWith(appliedLight, wn, col);
			w.r = cachePackU8(col[0]);
			w.g = cachePackU8(col[1]);
			w.b = cachePackU8(col[2]);
			w.a = 255;
		}
	}

	bool makeTerrainRoom(size_t need) {
		if (terrainBatchBytes + need <= kTerrainMeshBudget) return true;
		trimOld.clear();
		for (size_t i = 0; i < terrainBatches.size(); ++i) {
			const TerrainBatch& b = terrainBatches[i];
			if (b.mesh == nullptr || b.lastFrame == frameSerial) continue;
			trimOld.push_back(TrimOld {b.lastFrame, uint32_t(i)});
		}
		std::sort(trimOld.begin(), trimOld.end(), [](const TrimOld& a, const TrimOld& b) {
			return a.last < b.last;
		});
		const size_t target = kTerrainMeshBudget * 3 / 4;
		for (const TrimOld& o : trimOld) {
			if (terrainBatchBytes + need <= target) break;
			if (o.slot >= terrainBatches.size()) continue;
			TerrainBatch& b = terrainBatches[o.slot];
			if (b.mesh == nullptr) continue;
			destroyTerrainBatchMesh(b);
		}
		return terrainBatchBytes + need <= kTerrainMeshBudget;
	}

	TerrainBatch* findTerrainBatch(uint32_t firstMaterial) {
		TerrainBatch* reuseSlot = nullptr;
		for (auto& b : terrainBatches) {
			if (b.firstMaterial == firstMaterial) return &b;
			if (b.mesh == nullptr && b.lastFrame != frameSerial && reuseSlot == nullptr) reuseSlot = &b;
		}
		if (reuseSlot != nullptr) {
			destroyTerrainBatchMesh(*reuseSlot);
			*reuseSlot = TerrainBatch {};
			reuseSlot->firstMaterial = firstMaterial;
			return reuseSlot;
		}
		terrainBatches.emplace_back();
		TerrainBatch& b = terrainBatches.back();
		b.firstMaterial = firstMaterial;
		return &b;
	}

	void drawTerrainChunkCpu(const PortEngine::TerrainChunk& ch, const PortEngine::TerrainVertex* verts,
	                         const uint16_t* indices) {
		terrainVerts.resize(ch.vertexCount);
		for (uint32_t i = 0; i < ch.vertexCount; ++i) {
			const PortEngine::TerrainVertex& tv = verts[i];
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
		g3::gfx::ogMesh(terrainVerts.data(), ch.vertexCount, indices, ch.indexCount);
		stats.triangles += ch.indexCount / 3;
		stats.vertices += ch.vertexCount;
	}

	void drawTerrainList(const std::vector<uint32_t>& list, uint64_t tick) {
		if (list.empty()) return;
		PortEngine::Terrain& terr = PortEngine::terrain();
		if (terrainRevisionKey != terr.revision()) {
			clearTerrainCache();
			terrainRevisionKey = terr.revision();
		}
		const auto& chunks = terr.chunks();
		const auto& verts = terr.vertices();
		const auto& indices = terr.indices();
		terrainView.clear();
		if (terrainView.capacity() < list.size()) terrainView.reserve(list.size());
		uint32_t curMatId = 0xFFFFFFFFu;
		g3::gfx::Texture* curTex = nullptr;
		uint32_t curFlags = 0;
		float curOpacity = 1.0f;
		bool curHave = false;
		for (uint32_t ci : list) {
			const PortEngine::TerrainChunk& ch = chunks[ci];
			if (!curHave || ch.material != curMatId) {
				curMatId = ch.material;
				Material* mat = terr.getMaterial(ch.material);
				if (mat == nullptr) { curHave = false; continue; }
				if (!mat->frames.empty() && mat->texAniFPSInv != 0) {
					const Tempest::Texture2d* t2d = mat->frames[size_t(tick / mat->texAniFPSInv) % mat->frames.size()];
					curTex = PortEngine::tempestTextureGfx(t2d);
				} else {
					curTex = PortEngine::tempestTextureGfx(mat->tex);
				}
				curFlags = 0;
				curOpacity = 1.0f;
				switch (mat->alpha) {
					case Material::Solid: break;
					case Material::AlphaTest: curFlags = g3::MATF_ALPHA_TEST; break;
					case Material::AdditiveLight:
						curFlags = g3::MATF_ADD;
						curOpacity = std::clamp(mat->alphaWeight, 0.0f, 1.0f);
						break;
					case Material::Transparent:
					case Material::Water:
					case Material::Multiply:
					case Material::Multiply2:
					case Material::Ghost:
						curFlags = g3::MATF_BLEND;
						curOpacity = std::clamp(mat->alphaWeight, 0.0f, 1.0f);
						break;
				}
				curHave = true;
			}
			if (!curHave) continue;
			terrainView.push_back(TerrainViewItem {ci, curTex, curFlags, curOpacity});
		}

		size_t vs = 0;
		while (vs < terrainView.size()) {
			const TerrainViewItem& vf = terrainView[vs];
			const uint32_t firstOpacity = floatBits(vf.opacity);
			size_t ve = vs + 1;
			while (ve < terrainView.size()) {
				const TerrainViewItem& v = terrainView[ve];
				if (v.tex != vf.tex || v.flags != vf.flags || floatBits(v.opacity) != firstOpacity) break;
				++ve;
			}
			uint32_t tv = 0, ti = 0;
			bool fits = true;
			for (size_t k = vs; k < ve; ++k) {
				const PortEngine::TerrainChunk& ch = chunks[terrainView[k].ci];
				tv += ch.vertexCount;
				ti += ch.indexCount;
				if (tv > 65000u || ti > (1u << 20)) { fits = false; break; }
			}
			if (!fits || tv == 0 || ti < 3) {
				g3::gfx::ogCachedMaterial(vf.tex, vf.flags, vf.opacity);
				for (size_t k = vs; k < ve; ++k) {
					const uint32_t ci = terrainView[k].ci;
					const PortEngine::TerrainChunk& ch = chunks[ci];
					drawTerrainChunkCpu(ch, verts.data() + ch.firstVertex, indices.data() + ch.firstIndex);
				}
				vs = ve;
				continue;
			}

			uint64_t h = 1469598103934665603ull;
			auto mix = [&](uint64_t v) {
				h ^= v;
				h *= 1099511628211ull;
				h ^= h >> 32;
			};
			mix(lightGeneration);
			mix(uint64_t(ve - vs));
			for (size_t k = vs; k < ve; ++k) mix(terrainView[k].ci);
			const uint32_t firstMaterial = chunks[terrainView[vs].ci].material;
			TerrainBatch* b = findTerrainBatch(firstMaterial);
			bool reusable = b->mesh != nullptr && b->hash == h && b->lightGen == lightGeneration &&
			                b->itemCount == uint32_t(ve - vs) && b->totalIndices == ti;
			if (!reusable) {
				if (b->mesh != nullptr) destroyTerrainBatchMesh(*b);
				float lo[3] = {1e30f, 1e30f, 1e30f};
				float hi[3] = {-1e30f, -1e30f, -1e30f};
				for (size_t k = vs; k < ve; ++k) {
					const PortEngine::TerrainChunk& ch = chunks[terrainView[k].ci];
					for (int c = 0; c < 3; ++c) {
						lo[c] = std::min(lo[c], ch.center[c] - ch.radius);
						hi[c] = std::max(hi[c], ch.center[c] + ch.radius);
					}
				}
				float origin[3];
				float extent = 0.0f;
				for (int c = 0; c < 3; ++c) {
					origin[c] = (lo[c] + hi[c]) * 0.5f;
					extent = std::max(extent, hi[c] - lo[c]);
				}
				float scale = extent > 1e-6f ? (extent * 1.02f) / 60000.0f : (1.0f / 16384.0f);
				if (scale < 1.0f / 16384.0f) scale = 1.0f / 16384.0f;
				const size_t need = size_t(tv) * sizeof(g3::WorldVertex) +
				                    size_t(ti) * sizeof(uint16_t);
				if (makeTerrainRoom(need)) {
					g3::WorldVertex* vp = nullptr;
					uint16_t* ip = nullptr;
					if (g3::gfx::ogMeshWriteBegin(tv, ti, &vp, &ip)) {
						uint32_t vo = 0, io = 0;
						for (size_t k = vs; k < ve; ++k) {
							const uint32_t ci = terrainView[k].ci;
							const PortEngine::TerrainChunk& ch = chunks[ci];
							packTerrainChunk(ch, verts.data() + ch.firstVertex, origin, scale, vp + vo);
							const uint16_t* src = indices.data() + ch.firstIndex;
							uint16_t*       dst = ip + io;
							const uint16_t  base = uint16_t(vo);
							for (uint32_t j = 0; j < ch.indexCount; ++j)
								dst[j] = uint16_t(base + src[j]);
							vo += ch.vertexCount;
							io += ch.indexCount;
						}
						g3::gfx::Mesh* mesh = g3::gfx::ogMeshWriteEnd();
						if (mesh != nullptr) {
							b->mesh = mesh;
							b->bytes = uint32_t(need);
							for (int c = 0; c < 3; ++c) b->origin[c] = origin[c];
							b->scale = scale;
							b->hash = h;
							b->lightGen = lightGeneration;
							b->itemCount = uint32_t(ve - vs);
							b->totalVerts = tv;
							b->totalIndices = ti;
							b->lastFrame = frameSerial;
							terrainBatchBytes += need;
							reusable = true;
						}
					}
				}
			}
			if (reusable && b->mesh != nullptr) {
				b->tex = vf.tex;
				b->flags = vf.flags;
				b->opacity = vf.opacity;
				b->lastFrame = frameSerial;
				g3::gfx::ogCachedMaterial(vf.tex, vf.flags, vf.opacity);
				g3::gfx::ogCachedDrawRange(b->mesh, 0, b->totalIndices, b->origin, b->scale);
				stats.triangles += b->totalIndices / 3;
				stats.vertices += b->totalVerts;
			} else {
				g3::gfx::ogCachedMaterial(vf.tex, vf.flags, vf.opacity);
				for (size_t k = vs; k < ve; ++k) {
					const uint32_t ci = terrainView[k].ci;
					const PortEngine::TerrainChunk& ch = chunks[ci];
					drawTerrainChunkCpu(ch, verts.data() + ch.firstVertex, indices.data() + ch.firstIndex);
				}
			}
			vs = ve;
		}
	}
};

OpenGothicPresenter::OpenGothicPresenter() : impl_(new Impl()) {}
OpenGothicPresenter::~OpenGothicPresenter() {
	delete impl_;
}

void OpenGothicPresenter::reset() {
#ifdef __3DS__
	distanceOwner = nullptr;
	clusterBvh = ClusterBvh3ds();
	terrainBvh = TerrainBvh3ds();
#endif
	if (impl_) impl_->reset();
}

void OpenGothicPresenter::setLegacyWorld(bool on) {
	if (impl_) impl_->legacyWorld = on;
}

void OpenGothicPresenter::setLegacyCharacters(bool on) {
	if (impl_) impl_->legacyCharacters = on;
}

void OpenGothicPresenter::setLegacyVobs(bool on) {
	if (impl_) impl_->legacyVobs = on;
}

const PresenterStats& OpenGothicPresenter::stats() const { return impl_->stats; }

bool OpenGothicPresenter::render(World& world, WorldView& view, Camera& camera, const g3::Settings& settings,
                                 const float viewProject[16]) {
	Impl& im = *impl_;
	im.stats = PresenterStats {};
	im.opaque.clear();
	im.blended.clear();
	if (im.legacyVobs) {
		if (!g3::gfx::ogBegin(viewProject)) return false;
		g3::gfx::ogEnd();
		return true;
	}
	if (im.cachedWorld != &world) {
#ifdef __3DS__
		distanceOwner = nullptr;
#endif
		im.clearMeshCache();
		im.clearTerrainCache();
		im.cache.clear();
		im.cacheBytes = 0;
		im.bucketTex.clear();
		im.bucketInfo.clear();
		im.cachedWorld = &world;
		if (im.cachedWorld != nullptr && PortEngine::terrain().active() && !im.legacyWorld) {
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
	PortEngine::Terrain& terr = PortEngine::terrain();
	if (im.terrainRevisionKey != terr.revision()) {
		im.clearTerrainCache();
		im.terrainRevisionKey = terr.revision();
	}
	const bool terrainActive = terr.active() && !im.legacyWorld;
	if (terrainActive) im.collectTerrain(frustum, planeLen, eye, drawCm);

#ifdef __3DS__
	{
		float lim[4];
		lim[0] = drawCm;
		lim[1] = std::min(drawCm, mediumCm);
		lim[2] = std::min(drawCm, smallCm);
		lim[3] = std::min(drawCm, npcCm + 500.0f);
		bool needBuild = clusterBvh.owner != &clusters || clusterBvh.ownerSize != clusterCount ||
		                 clusterBvh.terrainActive != terrainActive;
		for (int k = 0; k < 4 && !needBuild; ++k)
			if (clusterBvh.reach[k] != lim[k]) needBuild = true;
		if (needBuild) {
			clusterBvh.cats.resize(clusterCount);
			for (size_t ci = 0; ci < clusterCount; ++ci) {
				const DrawClusters::Cluster& c = clustersRo[ci];
				uint8_t cat = 255;
				if (!(terrainActive && c.instanceId == 0xFFFFFFFFu) && c.meshletCount != 0 && c.r > 0.0f) {
					bool anim = false;
					if (!im.bucketInfoGet(c.bucketId, buckets, anim)) cat = 255;
					else if (anim) cat = 3;
					else if (c.instanceId == 0xFFFFFFFFu) cat = 0;
					else if (c.r < 250.0f) cat = 2;
					else if (c.r < 600.0f) cat = 1;
					else cat = 0;
				}
				clusterBvh.cats[ci] = cat;
			}
			clusterBvh.build(clustersRo, clusterCount, clusterBvh.cats, lim, terrainActive);
		}
		bvhDirty = false;
	}
#endif
	im.stats.clustersTotal = uint32_t(clusterCount);
	auto processCluster = [&](size_t ci) {
		const DrawClusters::Cluster& c = clustersRo[ci];
		if (terrainActive && c.instanceId == 0xFFFFFFFFu) return;
		if (c.meshletCount == 0 || c.r <= 0.0f) return;
		const float cx = c.pos.x, cy = c.pos.y, cz = c.pos.z;
		const float r = c.r;
		// Loose distance and frustum cull before touching the (large, sparse)
		// bucket record: most clusters are far outside the draw distance.
		const float maxLim = drawCm + r;
		const float dx = cx - eye.x, dy = cy - eye.y, dz = cz - eye.z;
		const float dist2 = dx * dx + dy * dy + dz * dz;
		if (dist2 > maxLim * maxLim) {
			++im.stats.clustersCulledDistance;
			return;
		}
		bool outFrustum = false;
		for (int p = 0; p < 6; ++p) {
			const float* pl = frustum.p[p];
			// The plane normals from the projection matrix are not unit
			// length: scale the sphere radius by the plane's normal length.
			if (pl[0] * cx + pl[1] * cy + pl[2] * cz + pl[3] < -r * planeLen[p]) { outFrustum = true; break; }
		}
		if (outFrustum) { ++im.stats.clustersCulledFrustum; return; }
		bool anim = false;
		if (!im.bucketInfoGet(c.bucketId, buckets, anim)) { ++im.stats.clustersSkipped; return; }
		const bool landscape = (c.instanceId == 0xFFFFFFFFu);
		float reach = drawCm;
		if (anim) reach = std::min(reach, npcCm + 500.0f);
		else if (!landscape) {
			if (r < 250.0f) reach = std::min(reach, smallCm);
			else if (r < 600.0f) reach = std::min(reach, mediumCm);
		}
		const float lim = reach + r;
		if (dist2 > lim * lim) { ++im.stats.clustersCulledDistance; return; }

		const DrawBuckets::Bucket& bucket = buckets[c.bucketId];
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
		if (anim && im.legacyCharacters) { ++im.stats.clustersSkipped; return; }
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
		};
#ifdef __3DS__
	int32_t stack[128];
	for (int cat = 0; cat < 4; ++cat) {
		const int32_t rootIdx = clusterBvh.roots[cat];
		if (rootIdx < 0) continue;
		const float reachCat = clusterBvh.reach[cat];
		int sp = 0;
		stack[sp++] = rootIdx;
		while (sp > 0) {
			const int32_t ni = stack[--sp];
			const auto& n = *clusterBvh.node(ni);
			bool out = false;
			for (int p = 0; p < 6; ++p) {
				const float* pl = frustum.p[p];
				const float px = pl[0] >= 0.0f ? n.maxx : n.minx;
				const float py = pl[1] >= 0.0f ? n.maxy : n.miny;
				const float pz = pl[2] >= 0.0f ? n.maxz : n.minz;
				if (pl[0] * px + pl[1] * py + pl[2] * pz + pl[3] < 0.0f) { out = true; break; }
			}
			if (out) { im.stats.clustersCulledFrustum += n.sub; continue; }
			const float dxn = eye.x < n.minx ? n.minx - eye.x : (eye.x > n.maxx ? eye.x - n.maxx : 0.0f);
			const float dyn = eye.y < n.miny ? n.miny - eye.y : (eye.y > n.maxy ? eye.y - n.maxy : 0.0f);
			const float dzn = eye.z < n.minz ? n.minz - eye.z : (eye.z > n.maxz ? eye.z - n.maxz : 0.0f);
			const float lim = reachCat;
			if (dxn * dxn + dyn * dyn + dzn * dzn > lim * lim) {
				im.stats.clustersCulledDistance += n.sub;
				continue;
			}
			if (n.left < 0) {
				const uint32_t e = n.first + n.count;
				for (uint32_t k = n.first; k < e; ++k) {
					const uint32_t ci = clusterBvh.order[k];
					if (clusterBvh.dynMark[ci] == 0)
						processCluster(ci);
				}
			} else {
				stack[sp++] = n.left;
				stack[sp++] = n.right;
			}
		}
	}
	for (uint32_t ci : clusterBvh.dynList)
		processCluster(ci);
#else
	for (size_t ci = 0; ci < clusterCount; ++ci)
		processCluster(ci);
#endif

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
