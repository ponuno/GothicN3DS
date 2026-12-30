#include "og_collision.h"
#ifdef __3DS__
#include "og_diag.h"
#include <3ds.h>
#endif

#include <zenkit/Mesh.hh>
#include <zenkit/world/WayNet.hh>
#ifndef __3DS__
#include <g3ds/pak.h>
#include <g3ds/world.h>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <limits>
#include <new>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef __3DS__
// ARMv6 VFP has no round-to-integral instruction; libm floorf/ceilf calls
// are expensive in the collision inner loops. Coordinates are well inside
// the int32 range here.
static inline int g3dsFloorI(float x) {
	int i = int(x);
	return i - (x < float(i) ? 1 : 0);
	}
static inline int g3dsCeilI(float x) {
	int i = int(x);
	return i + (x > float(i) ? 1 : 0);
	}
#define G3DS_FLOOR_CEIL_HELPERS 1
#else
static inline int g3dsFloorI(float x) { return int(std::floor(x)); }
static inline int g3dsCeilI(float x) { return int(std::ceil(x)); }
#endif

#ifdef __3DS__
#include "og_diag.h"

extern "C" uint64_t gOgColHits = 0;
extern "C" uint64_t gOgColMisses = 0;
extern "C" uint64_t gOgColCapsuleCalls = 0;
extern "C" uint64_t gOgColCandCount = 0;
extern "C" uint64_t gOgColRayCalls = 0;
extern "C" uint64_t gOgColSubBuilt = 0;
extern "C" uint64_t gOgColSubUsed = 0;
extern "C" uint64_t gOgColTriTests = 0;
extern "C" uint64_t gOgColSubBytes = 0;
extern "C" uint64_t gOgColCapTris = 0;
extern "C" uint64_t gOgColDownTris = 0;
extern "C" uint64_t gOgColCapLoop = 0;
extern "C" uint64_t gOgColCapBlobs = 0;
extern "C" uint64_t gOgColCapCand = 0;
#endif

namespace PortEngine {

namespace {
bool gSkipWorldMeshForCollision = false;
std::string gCollisionCacheDir;
}

void setSkipWorldMeshForCollision(bool skip) { gSkipWorldMeshForCollision = skip; }
bool skipWorldMeshForCollision() { return gSkipWorldMeshForCollision; }

void setCollisionCacheDir(const char* dir) { gCollisionCacheDir = dir != nullptr ? dir : ""; }
const std::string& collisionCacheDir() { return gCollisionCacheDir; }

std::string collisionCachePathForWorld(const char* dir, std::string_view worldName) {
	std::string name(worldName);
	const size_t slash = name.find_last_of("/\\");
	if (slash != std::string::npos) name.erase(0, slash + 1);
	const size_t dot = name.find_last_of('.');
	if (dot != std::string::npos) name.erase(dot);
	for (char& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
	std::string out = dir != nullptr ? dir : "";
	if (!out.empty() && out.back() != '/' && out.back() != '\\') out.push_back('/');
	out += name;
	out += ".col";
	return out;
}

namespace {

constexpr char kCacheMagic[4] = {'G', '3', 'C', 'L'};
constexpr char kBlobMagic[4] = {'G', '3', 'C', 'B'};
constexpr uint32_t kCacheVersion = 2;
constexpr uint32_t kBlobVersion = 2;
constexpr uint32_t kBlobFlagWater = 1u << 0;
constexpr uint32_t kBlobFlagSolid = 1u << 1;

inline std::size_t align4(std::size_t n) { return (n + 3u) & ~std::size_t(3u); }

inline float vdot(const float* a, const float* b) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
inline void vcross(const float* a, const float* b, float* out) {
	out[0] = a[1] * b[2] - a[2] * b[1];
	out[1] = a[2] * b[0] - a[0] * b[2];
	out[2] = a[0] * b[1] - a[1] * b[0];
}
inline float clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }

void closestPointTri(const float p[3], const float a[3], const float b[3], const float c[3], float out[3]) {
	float ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
	float ac[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
	float ap[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]};
	float d1 = vdot(ab, ap), d2 = vdot(ac, ap);
	if (d1 <= 0.f && d2 <= 0.f) {
		out[0] = a[0]; out[1] = a[1]; out[2] = a[2];
		return;
	}
	float bp[3] = {p[0] - b[0], p[1] - b[1], p[2] - b[2]};
	float d3 = vdot(ab, bp), d4 = vdot(ac, bp);
	if (d3 >= 0.f && d4 <= d3) {
		out[0] = b[0]; out[1] = b[1]; out[2] = b[2];
		return;
	}
	float vc = d1 * d4 - d3 * d2;
	if (vc <= 0.f && d1 >= 0.f && d3 <= 0.f) {
		float v = d1 / (d1 - d3);
		out[0] = a[0] + ab[0] * v; out[1] = a[1] + ab[1] * v; out[2] = a[2] + ab[2] * v;
		return;
	}
	float cp[3] = {p[0] - c[0], p[1] - c[1], p[2] - c[2]};
	float d5 = vdot(ab, cp), d6 = vdot(ac, cp);
	if (d6 >= 0.f && d5 <= d6) {
		out[0] = c[0]; out[1] = c[1]; out[2] = c[2];
		return;
	}
	float vb = d5 * d2 - d1 * d6;
	if (vb <= 0.f && d2 >= 0.f && d6 <= 0.f) {
		float w = d2 / (d2 - d6);
		out[0] = a[0] + ac[0] * w; out[1] = a[1] + ac[1] * w; out[2] = a[2] + ac[2] * w;
		return;
	}
	float va = d3 * d6 - d5 * d4;
	if (va <= 0.f && (d4 - d3) >= 0.f && (d5 - d6) >= 0.f) {
		float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
		out[0] = b[0] + (c[0] - b[0]) * w;
		out[1] = b[1] + (c[1] - b[1]) * w;
		out[2] = b[2] + (c[2] - b[2]) * w;
		return;
	}
	float denom = 1.f / (va + vb + vc);
	float v = vb * denom, w = vc * denom;
	out[0] = a[0] + ab[0] * v + ac[0] * w;
	out[1] = a[1] + ab[1] * v + ac[1] * w;
	out[2] = a[2] + ab[2] * v + ac[2] * w;
}

void closestSegSeg(const float p1[3], const float q1[3], const float p2[3], const float q2[3],
                   float c1[3], float c2[3]) {
	float d1[3] = {q1[0] - p1[0], q1[1] - p1[1], q1[2] - p1[2]};
	float d2[3] = {q2[0] - p2[0], q2[1] - p2[1], q2[2] - p2[2]};
	float r[3] = {p1[0] - p2[0], p1[1] - p2[1], p1[2] - p2[2]};
	float a = vdot(d1, d1), e = vdot(d2, d2), f = vdot(d2, r);
	float s = 0.f, t = 0.f;
	if (a > 1e-10f && e > 1e-10f) {
		float c = vdot(d1, r), b = vdot(d1, d2);
		float denom = a * e - b * b;
		s = denom > 1e-10f ? clamp01((b * f - c * e) / denom) : 0.f;
		t = (b * s + f) / e;
		if (t < 0.f) {
			t = 0.f;
			s = clamp01(-c / a);
		} else if (t > 1.f) {
			t = 1.f;
			s = clamp01((b - c) / a);
		}
	} else if (a > 1e-10f) {
		s = clamp01(-vdot(d1, r) / a);
	} else if (e > 1e-10f) {
		t = clamp01(f / e);
	}
	for (int k = 0; k < 3; ++k) {
		c1[k] = p1[k] + d1[k] * s;
		c2[k] = p2[k] + d2[k] * t;
	}
}

bool capsuleTri(const float cx, const float cy, const float cz, const float lo, const float hi, const float R,
                const float* a, const float* b, const float* c, float out[3]) {
	float ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
	float ac[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
	float n[3];
	vcross(ab, ac, n);
	float nl2 = vdot(n, n);
	if (nl2 < 1e-12f) return false;
	const float dx = cx - a[0], dz = cz - a[2];
	const float d0u = n[0] * dx + n[1] * (lo - a[1]) + n[2] * dz;
	const float d1u = n[0] * dx + n[1] * (hi - a[1]) + n[2] * dz;
	const float r2n = R * R * nl2;
	if ((d0u > 0.f && d1u > 0.f && d0u * d0u > r2n && d1u * d1u > r2n) ||
	    (d0u < 0.f && d1u < 0.f && d0u * d0u > r2n && d1u * d1u > r2n))
		return false;
	float invn = 1.f / std::sqrt(nl2);
	n[0] *= invn; n[1] *= invn; n[2] *= invn;
	const float seg0[3] = {cx, lo, cz};
	const float seg1[3] = {cx, hi, cz};
	if (std::fabs(n[1]) > 1e-5f) {
		float y = a[1] - (n[0] * (cx - a[0]) + n[2] * (cz - a[2])) / n[1];
		if (y >= lo && y <= hi) {
			const float p[3] = {cx, y, cz};
			float a0[3] = {a[0] - p[0], a[1] - p[1], a[2] - p[2]};
			float b0[3] = {b[0] - p[0], b[1] - p[1], b[2] - p[2]};
			float c0[3] = {c[0] - p[0], c[1] - p[1], c[2] - p[2]};
			float cp0[3], cp1[3], cp2[3];
			vcross(a0, b0, cp0); vcross(b0, c0, cp1); vcross(c0, a0, cp2);
			float tol = -1e-4f * std::sqrt(nl2);
			if (vdot(cp0, n) >= tol && vdot(cp1, n) >= tol && vdot(cp2, n) >= tol) {
				float s = n[0] * (cx - a[0]) + n[1] * (cy - a[1]) + n[2] * (cz - a[2]);
				float sg = s >= 0.f ? 1.f : -1.f;
				out[0] = n[0] * sg; out[1] = n[1] * sg; out[2] = n[2] * sg;
				return true;
			}
		}
	}
	float best = R * R;
	float bx = 0.f, by = 0.f, bz = 0.f;
	bool has = false;
	auto consider = [&](float sx, float sy, float sz, float tx, float ty, float tz) {
		float dx = sx - tx, dy = sy - ty, dz = sz - tz;
		float d2 = dx * dx + dy * dy + dz * dz;
		if (d2 < best) { best = d2; bx = dx; by = dy; bz = dz; has = true; }
	};
	float q[3];
	closestPointTri(seg0, a, b, c, q); consider(cx, lo, cz, q[0], q[1], q[2]);
	closestPointTri(seg1, a, b, c, q); consider(cx, hi, cz, q[0], q[1], q[2]);
	float sp[3], tp[3];
	closestSegSeg(seg0, seg1, a, b, sp, tp); consider(sp[0], sp[1], sp[2], tp[0], tp[1], tp[2]);
	closestSegSeg(seg0, seg1, b, c, sp, tp); consider(sp[0], sp[1], sp[2], tp[0], tp[1], tp[2]);
	closestSegSeg(seg0, seg1, c, a, sp, tp); consider(sp[0], sp[1], sp[2], tp[0], tp[1], tp[2]);
	if (std::fabs(n[1]) < 1e-3f) {
		float nh = std::sqrt(n[0] * n[0] + n[2] * n[2]);
		if (nh > 1e-5f) {
			float d = (n[0] * (cx - a[0]) + n[2] * (cz - a[2])) / nh;
			if (std::fabs(d) < R) {
				float footx = cx - n[0] * d / nh;
				float footz = cz - n[2] * d / nh;
				float ux = -n[2] / nh, uz = n[0] / nh;
				float ta = 0.f;
				float tb = ux * (b[0] - a[0]) + uz * (b[2] - a[2]);
				float tc = ux * (c[0] - a[0]) + uz * (c[2] - a[2]);
				float tq = ux * (footx - a[0]) + uz * (footz - a[2]);
				float ymin = 1e30f, ymax = -1e30f;
				bool any = false;
				auto edgeY = [&](float t1, float y1, float t2, float y2) {
					if (t1 == t2) {
						if (std::fabs(t1 - tq) < 1e-5f) {
							float ya = y1 < y2 ? y1 : y2, yb = y1 < y2 ? y2 : y1;
							if (!any) { ymin = ya; ymax = yb; any = true; }
							else { if (ya < ymin) ymin = ya; if (yb > ymax) ymax = yb; }
						}
						return;
					}
					if ((t1 - tq) * (t2 - tq) <= 0.f) {
						float y = y1 + (y2 - y1) * (tq - t1) / (t2 - t1);
						if (!any) { ymin = y; ymax = y; any = true; }
						else { if (y < ymin) ymin = y; if (y > ymax) ymax = y; }
					}
				};
				edgeY(ta, a[1], tb, b[1]);
				edgeY(tb, b[1], tc, c[1]);
				edgeY(tc, c[1], ta, a[1]);
				if (any && ymax >= lo && ymin <= hi) {
					float sy = lo > ymin ? lo : ymin;
					if (sy > hi) sy = hi;
					consider(cx, sy, cz, footx, sy, footz);
				}
			}
		}
	}
	if (has) {
		float len = std::sqrt(best);
		if (len > 1e-5f) {
			out[0] = bx / len; out[1] = by / len; out[2] = bz / len;
		} else {
			float s = n[0] * (cx - a[0]) + n[1] * (cy - a[1]) + n[2] * (cz - a[2]);
			float sg = s >= 0.f ? 1.f : -1.f;
			out[0] = n[0] * sg; out[1] = n[1] * sg; out[2] = n[2] * sg;
		}
		return true;
	}
	return false;
}

struct BakeTri {
	uint32_t i0, i1, i2; // already in PhysicVbo winding (0, 2, 1)
	uint16_t mat;
	uint16_t water;
};

struct OutChunk {
	WorldCollisionCache::ChunkEntry entry;
	std::vector<uint8_t> blob;
};

bool writeAll(FILE* f, const void* p, std::size_t n) {
	return n == 0 || std::fwrite(p, 1, n, f) == n;
}

} // namespace

bool bakeWorldCollision(const zenkit::Mesh& mesh, const char* worldName, const char* outPath,
                        CollisionBakeStats* statsOut, std::string* error, float gridCellCm) {
	if (statsOut) *statsOut = CollisionBakeStats {};
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	if (outPath == nullptr || *outPath == '\0') return fail("empty output path");

	const auto& vbo = mesh.vertices;
	const auto& ibo = mesh.polygons.vertex_indices;
	const auto& mid = mesh.polygons.material_indices;
	const auto& srcMats = mesh.materials;

	struct MatDef {
		uint32_t group = 0;
		std::string name;
	};
	std::vector<MatDef> mats;
	std::map<std::pair<uint32_t, std::string>, uint32_t> matMap;
	std::vector<int32_t> srcToMat(srcMats.size(), -1);
	for (std::size_t i = 0; i < srcMats.size(); ++i) {
		const auto& m = srcMats[i];
		if (m.disable_collision) continue;
		const uint32_t group = uint32_t(m.group);
		const std::string sector = m.name.find(':') == std::string::npos ? std::string() : m.name;
		auto key = std::make_pair(group, sector);
		auto it = matMap.find(key);
		if (it == matMap.end()) {
			const uint32_t id = uint32_t(mats.size());
			mats.push_back(MatDef {group, sector});
			it = matMap.emplace(std::move(key), id).first;
		}
		srcToMat[i] = int32_t(it->second);
	}

	std::vector<BakeTri> tris;
	const std::size_t rawTriCount = std::min(ibo.size() / 3, mid.size());
	tris.reserve(rawTriCount);
	float bbMin[3] = {1e30f, 1e30f, 1e30f};
	float bbMax[3] = {-1e30f, -1e30f, -1e30f};
	uint32_t waterTris = 0;
	for (std::size_t t = 0; t < rawTriCount; ++t) {
		const uint32_t sm = mid[t];
		if (sm >= srcToMat.size() || srcToMat[sm] < 0) continue;
		const uint32_t a = ibo[t * 3 + 0], b = ibo[t * 3 + 1], c = ibo[t * 3 + 2];
		if (a >= vbo.size() || b >= vbo.size() || c >= vbo.size()) continue;
		// PhysicVbo::addIndex swaps the last two indices of every triangle.
		BakeTri bt {};
		bt.i0 = a;
		bt.i1 = c;
		bt.i2 = b;
		bt.mat = uint16_t(srcToMat[sm]);
		bt.water = uint16_t(mats[bt.mat].group == uint32_t(zenkit::MaterialGroup::WATER) ? 1u : 0u);
		if (bt.water) ++waterTris;
		for (uint32_t vi : {bt.i0, bt.i1, bt.i2}) {
			const auto& p = vbo[vi];
			const float v[3] = {p.x, p.y, p.z};
			for (int k = 0; k < 3; ++k) {
				bbMin[k] = std::min(bbMin[k], v[k]);
				bbMax[k] = std::max(bbMax[k], v[k]);
			}
		}
		tris.push_back(bt);
	}
	if (tris.empty()) return fail("mesh has no collision triangles");
	if (mats.size() > 65535) return fail("too many collision materials");

	const float chunkSize = 4000.0f;
	const float positionStep = 0.125f;
	if (!(gridCellCm > 0.0f) || !std::isfinite(gridCellCm)) return fail("invalid collision grid cell size");
	const float gridMinX = std::floor(bbMin[0] / chunkSize) * chunkSize;
	const float gridMinZ = std::floor(bbMin[2] / chunkSize) * chunkSize;
	const int gridW = std::max(1, g3dsFloorI((bbMax[0] - gridMinX) / chunkSize) + 1);
	const int gridH = std::max(1, g3dsFloorI((bbMax[2] - gridMinZ) / chunkSize) + 1);
	if (gridW > 2048 || gridH > 2048) return fail("collision grid is too large");

	std::unordered_map<uint64_t, std::vector<uint32_t>> cells;
	cells.reserve(std::min<std::size_t>(tris.size() / 4 + 16, 200000));
	for (uint32_t i = 0; i < uint32_t(tris.size()); ++i) {
		const auto& t = tris[i];
		const auto& a = vbo[t.i0];
		const auto& b = vbo[t.i1];
		const auto& c = vbo[t.i2];
		const float cx = (a.x + b.x + c.x) / 3.0f;
		const float cz = (a.z + b.z + c.z) / 3.0f;
		int gx = g3dsFloorI((cx - gridMinX) / chunkSize);
		int gz = g3dsFloorI((cz - gridMinZ) / chunkSize);
		gx = std::clamp(gx, 0, gridW - 1);
		gz = std::clamp(gz, 0, gridH - 1);
		const uint64_t key = (uint64_t(uint32_t(gx)) << 32) | uint32_t(gz);
		cells[key].push_back(i);
	}

	// Subdivide dense cells by triangle centroid. Keep the parent grid and
	// quantization origin: sparse areas need no extra directory entries.
	CollisionBakeStats stats;
	stats.triangles = uint32_t(tris.size());
	stats.waterTriangles = waterTris;
	stats.materials = uint32_t(mats.size());
	stats.chunks = uint32_t(cells.size());
	float maxWaterY = -1e30f;

	std::vector<OutChunk> outChunks;
	outChunks.reserve(cells.size());

	for (auto& kv : cells) {
		const int gx = int(kv.first >> 32);
		const int gz = int(uint32_t(kv.first));
		auto& list = kv.second;
		if (list.empty()) continue;

		float cmn[3] = {1e30f, 1e30f, 1e30f};
		float cmx[3] = {-1e30f, -1e30f, -1e30f};
		for (uint32_t ti : list) {
			const auto& t = tris[ti];
			for (uint32_t vi : {t.i0, t.i1, t.i2}) {
				const auto& p = vbo[vi];
				const float v[3] = {p.x, p.y, p.z};
				for (int k = 0; k < 3; ++k) {
					cmn[k] = std::min(cmn[k], v[k]);
					cmx[k] = std::max(cmx[k], v[k]);
				}
			}
		}

		double step = double(positionStep);
		double origin[3] = {0.0, 0.0, 0.0};
		for (;;) {
			for (int k = 0; k < 3; ++k) {
				const double centre = (double(cmn[k]) + double(cmx[k])) * 0.5;
				origin[k] = std::round(centre / step) * step;
			}
			double maxAbs = 0.0;
			for (uint32_t ti : list) {
				const auto& t = tris[ti];
				for (uint32_t vi : {t.i0, t.i1, t.i2}) {
					const auto& p = vbo[vi];
					const double v[3] = {p.x, p.y, p.z};
					for (int k = 0; k < 3; ++k) maxAbs = std::max(maxAbs, std::fabs(v[k] - origin[k]));
				}
			}
			if (maxAbs <= 32760.0 * step) break;
			step *= 2.0;
		}
		if (step > double(positionStep)) ++stats.coarsenedChunks;
		const float posScale = float(step);
		stats.maxPosError = std::max(stats.maxPosError, posScale * 0.5f);
		const float originF[3] = {float(origin[0]), float(origin[1]), float(origin[2])};
		const int divisions = list.size() > 1024 ? 4 : list.size() > 256 ? 2 : 1;
		auto tile = [&](uint32_t ti) {
			const auto& t = tris[ti];
			const auto& a = vbo[t.i0];
			const auto& b = vbo[t.i1];
			const auto& c = vbo[t.i2];
			const float scale = float(divisions) / chunkSize;
			const int x = int(((a.x+b.x+c.x)/3.f - (gridMinX+gx*chunkSize))*scale);
			const int z = int(((a.z+b.z+c.z)/3.f - (gridMinZ+gz*chunkSize))*scale);
			return std::clamp(x,0,divisions-1)*divisions + std::clamp(z,0,divisions-1);
		};
		if (divisions > 1)
			std::stable_sort(list.begin(), list.end(), [&](uint32_t a, uint32_t b) { return tile(a) < tile(b); });

		std::vector<int16_t> partVerts;
		std::vector<uint16_t> partIdx;
		std::vector<uint16_t> partMat;
		partVerts.reserve(4096 * 3);
		partIdx.reserve(4096 * 3);
		partMat.reserve(4096);
		std::unordered_map<uint64_t, uint16_t> vmap;
		vmap.reserve(4096);

		auto flushPart = [&]() {
			if (partIdx.empty()) return;
			const uint32_t vc = uint32_t(partVerts.size() / 3);
			const uint32_t tc = uint32_t(partIdx.size() / 3);
			// Bound the barycentric epsilon in world units: a point outside the
			// triangle's XZ box by more than 1e-4 * its longest edge cannot
			// pass the tolerance check in rayDown/waterSurface.
			float maxEdge = 0.f;
			for (uint32_t t = 0; t < tc; ++t) {
				const int16_t* q[3] = {&partVerts[size_t(partIdx[t * 3 + 0]) * 3],
				                       &partVerts[size_t(partIdx[t * 3 + 1]) * 3],
				                       &partVerts[size_t(partIdx[t * 3 + 2]) * 3]};
				for (int e = 0; e < 3; ++e) {
					const int16_t* u = q[e];
					const int16_t* v = q[(e + 1) % 3];
					const float dx = float(u[0] - v[0]) * posScale;
					const float dy = float(u[1] - v[1]) * posScale;
					const float dz = float(u[2] - v[2]) * posScale;
					maxEdge = std::max(maxEdge, std::sqrt(dx * dx + dy * dy + dz * dz));
				}
			}
			const float rayMargin = maxEdge > 0.f ? 1e-4f * maxEdge + 0.01f : 0.f;
			int mnX = 32767, mnZ = 32767, mxX = -32768, mxZ = -32768;
			int mnY = 32767, mxY = -32768;
			for (uint32_t i = 0; i < vc; ++i) {
				const int16_t* p = &partVerts[i * 3];
				mnX = std::min(mnX, int(p[0])); mxX = std::max(mxX, int(p[0]));
				mnY = std::min(mnY, int(p[1])); mxY = std::max(mxY, int(p[1]));
				mnZ = std::min(mnZ, int(p[2])); mxZ = std::max(mxZ, int(p[2]));
			}
			float cellSize = std::max(gridCellCm / posScale, 1.0f);
			const int spanX = mxX - mnX, spanZ = mxZ - mnZ;
			int gw = std::clamp(int(float(spanX) / cellSize) + 1, 1, 48);
			int gh = std::clamp(int(float(spanZ) / cellSize) + 1, 1, 48);
			cellSize = std::max(std::max(float(spanX + 1) / float(gw), float(spanZ + 1) / float(gh)), cellSize);
			const uint32_t gridCells = uint32_t(gw) * uint32_t(gh);
			std::vector<uint32_t> cellStart(gridCells + 1, 0);

			auto cellRange = [&](uint32_t t, int& x0, int& x1, int& z0, int& z1) {
				int tmnx = 32767, tmxx = -32768, tmnz = 32767, tmxz = -32768;
				for (int k = 0; k < 3; ++k) {
					const uint16_t vi = partIdx[t * 3 + uint32_t(k)];
					const int16_t* p = &partVerts[size_t(vi) * 3];
					tmnx = std::min(tmnx, int(p[0])); tmxx = std::max(tmxx, int(p[0]));
					tmnz = std::min(tmnz, int(p[2])); tmxz = std::max(tmxz, int(p[2]));
				}
				x0 = std::clamp(int(float(tmnx - mnX) / cellSize), 0, gw - 1);
				x1 = std::clamp(int(float(tmxx - mnX) / cellSize), 0, gw - 1);
				z0 = std::clamp(int(float(tmnz - mnZ) / cellSize), 0, gh - 1);
				z1 = std::clamp(int(float(tmxz - mnZ) / cellSize), 0, gh - 1);
			};

			for (uint32_t t = 0; t < tc; ++t) {
				int x0, x1, z0, z1;
				cellRange(t, x0, x1, z0, z1);
				for (int z = z0; z <= z1; ++z)
					for (int x = x0; x <= x1; ++x) ++cellStart[uint32_t(x) * uint32_t(gh) + uint32_t(z) + 1];
			}
			for (uint32_t i = 1; i <= gridCells; ++i) cellStart[i] += cellStart[i - 1];
			std::vector<uint16_t> cellItems(cellStart.back());
			std::vector<uint32_t> fill(cellStart.begin(), cellStart.end() - 1);
			bool hasWater = false;
			bool hasSolid = false;
			for (uint32_t t = 0; t < tc; ++t) {
				const bool isWater = mats[partMat[t]].group == uint32_t(zenkit::MaterialGroup::WATER);
				if (isWater) hasWater = true;
				else hasSolid = true;
				int x0, x1, z0, z1;
				cellRange(t, x0, x1, z0, z1);
				for (int z = z0; z <= z1; ++z)
					for (int x = x0; x <= x1; ++x) {
						const uint32_t ci = uint32_t(x) * uint32_t(gh) + uint32_t(z);
						cellItems[fill[ci]++] = uint16_t(t);
					}
			}

			const std::size_t posOff = align4(sizeof(WorldCollisionCache::BlobHeader));
			const std::size_t idxOff = align4(posOff + size_t(vc) * 3 * sizeof(int16_t));
			const std::size_t matOff = align4(idxOff + size_t(tc) * 3 * sizeof(uint16_t));
			const std::size_t csOff = align4(matOff + size_t(tc) * sizeof(uint16_t));
			const std::size_t ciOff = align4(csOff + size_t(cellStart.size()) * sizeof(uint32_t));
			const std::size_t blobSize = ciOff + size_t(cellItems.size()) * sizeof(uint16_t);
			if (blobSize > 0x7FFFFFFFu) return;

			std::vector<uint8_t> blob(blobSize, 0);
			WorldCollisionCache::BlobHeader h {};
			std::memcpy(h.magic, kBlobMagic, 4);
			h.version = kBlobVersion;
			for (int k = 0; k < 3; ++k) h.origin[k] = originF[k];
			h.posScale = posScale;
			h.gridCell = cellSize;
			h.gridX0 = mnX;
			h.gridZ0 = mnZ;
			h.vertexCount = vc;
			h.triangleCount = tc;
			h.gridW = uint16_t(gw);
			h.gridH = uint16_t(gh);
			h.flags = (hasWater ? kBlobFlagWater : 0u) | (hasSolid ? kBlobFlagSolid : 0u);
			h.cellItemCount = uint32_t(cellItems.size());
			h.cellStartCount = uint32_t(cellStart.size());
			std::memcpy(&h.reserved, &rayMargin, sizeof(h.reserved));
			std::memcpy(blob.data(), &h, sizeof(h));
			std::memcpy(blob.data() + posOff, partVerts.data(), size_t(vc) * 3 * sizeof(int16_t));
			std::memcpy(blob.data() + idxOff, partIdx.data(), size_t(tc) * 3 * sizeof(uint16_t));
			std::memcpy(blob.data() + matOff, partMat.data(), size_t(tc) * sizeof(uint16_t));
			std::memcpy(blob.data() + csOff, cellStart.data(), cellStart.size() * sizeof(uint32_t));
			std::memcpy(blob.data() + ciOff, cellItems.data(), cellItems.size() * sizeof(uint16_t));

			OutChunk oc {};
			oc.entry.gx = gx;
			oc.entry.gz = gz;
			for (int k = 0; k < 3; ++k) {
				oc.entry.bbMin[k] = originF[k] + float(mnX) * posScale;
				oc.entry.bbMax[k] = originF[k] + float(mnX) * posScale; // overwritten below
			}
			// Exact world bounds from quantized vertices.
			for (int k = 0; k < 3; ++k) {
				oc.entry.bbMin[k] = 1e30f;
				oc.entry.bbMax[k] = -1e30f;
			}
			for (uint32_t i = 0; i < vc; ++i) {
				const int16_t* p = &partVerts[i * 3];
				const float w[3] = {originF[0] + float(p[0]) * posScale,
				                    originF[1] + float(p[1]) * posScale,
				                    originF[2] + float(p[2]) * posScale};
				for (int k = 0; k < 3; ++k) {
					oc.entry.bbMin[k] = std::min(oc.entry.bbMin[k], w[k]);
					oc.entry.bbMax[k] = std::max(oc.entry.bbMax[k], w[k]);
				}
				if (hasWater) maxWaterY = std::max(maxWaterY, w[1]);
			}
			oc.entry.size = uint32_t(blob.size());
			oc.entry.triangleCount = tc;
			oc.entry.vertexCount = vc;
			oc.entry.hasWater = hasWater ? 1u : 0u;
			oc.entry.hasSolid = hasSolid ? 1u : 0u;
			oc.blob = std::move(blob);
			outChunks.push_back(std::move(oc));

			++stats.parts;
			stats.vertices += vc;
			partVerts.clear();
			partIdx.clear();
			partMat.clear();
			vmap.clear();
		};

		int currentTile = -1;
		for (uint32_t ti : list) {
			if (divisions > 1) {
				const int next = tile(ti);
				if (next != currentTile) flushPart();
				currentTile = next;
			}
			const auto& t = tris[ti];
			float qf[3][3];
			int16_t q[3][3];
			uint64_t keys[3];
			for (int c = 0; c < 3; ++c) {
				const uint32_t idx = c == 0 ? t.i0 : (c == 1 ? t.i1 : t.i2);
				const auto& p = vbo[idx];
				qf[c][0] = (p.x - originF[0]) / posScale;
				qf[c][1] = (p.y - originF[1]) / posScale;
				qf[c][2] = (p.z - originF[2]) / posScale;
				for (int k = 0; k < 3; ++k) {
					const long v = std::lround(qf[c][k]);
					q[c][k] = int16_t(std::clamp<long>(v, -32767, 32767));
				}
				keys[c] = (uint64_t(uint16_t(q[c][0])) << 32) | (uint64_t(uint16_t(q[c][1])) << 16) |
				          uint64_t(uint16_t(q[c][2]));
			}
			// Conservative check: flush before a triangle could overflow the part.
			int newVerts = 0;
			for (int c = 0; c < 3; ++c) {
				bool seen = false;
				for (int p = 0; p < c; ++p)
					if (keys[p] == keys[c]) seen = true;
				if (!seen && vmap.find(keys[c]) == vmap.end()) ++newVerts;
			}
			// Keep each streamed blob small enough for the fragmented console
			// heap: one dense 40 m cell used to produce ~900 KB parts.
			constexpr std::size_t kMaxPartTris = 2048;
			if (!partIdx.empty() &&
			    (partVerts.size() / 3 + uint32_t(newVerts) > 65530 || partIdx.size() / 3 >= kMaxPartTris ||
			     vmap.size() >= 65530))
				flushPart();

			uint16_t idxLocal[3];
			for (int c = 0; c < 3; ++c) {
				auto it = vmap.find(keys[c]);
				if (it == vmap.end()) {
					const uint16_t lid = uint16_t(vmap.size());
					vmap.emplace(keys[c], lid);
					partVerts.push_back(q[c][0]);
					partVerts.push_back(q[c][1]);
					partVerts.push_back(q[c][2]);
					idxLocal[c] = lid;
				} else {
					idxLocal[c] = it->second;
				}
			}
			partIdx.push_back(idxLocal[0]);
			partIdx.push_back(idxLocal[1]);
			partIdx.push_back(idxLocal[2]);
			partMat.push_back(t.mat);
		}
		flushPart();
	}

	std::vector<uint8_t> names;
	names.push_back(0);
	std::vector<uint32_t> nameOffs(mats.size(), 0);
	for (std::size_t i = 0; i < mats.size(); ++i) {
		if (mats[i].name.empty()) {
			nameOffs[i] = 0;
			continue;
		}
		nameOffs[i] = uint32_t(names.size());
		names.insert(names.end(), mats[i].name.begin(), mats[i].name.end());
		names.push_back(0);
	}

	const uint64_t headerBytes = sizeof(WorldCollisionCache::Header);
	const uint64_t matsOff = headerBytes;
	const uint64_t namesOff = matsOff + uint64_t(mats.size()) * sizeof(WorldCollisionCache::MaterialEntry);
	const uint64_t dirOff = align4(size_t(namesOff + names.size()));
	const uint64_t blobsOff = align4(size_t(dirOff + uint64_t(outChunks.size()) * sizeof(WorldCollisionCache::ChunkEntry)));
	uint64_t cursor = blobsOff;
	for (auto& oc : outChunks) {
		cursor = align4(size_t(cursor));
		if (cursor > 0x7FFFFFFFull) return fail("collision cache is too large for 32-bit file offsets");
		oc.entry.offset = uint32_t(cursor);
		cursor += oc.blob.size();
	}
	if (cursor > 0x7FFFFFFFull) return fail("collision cache is too large for 32-bit file offsets");

	FILE* f = std::fopen(outPath, "wb");
	if (f == nullptr) return fail(std::string("cannot create ") + outPath);
	WorldCollisionCache::Header h {};
	std::memcpy(h.magic, kCacheMagic, 4);
	h.version = kCacheVersion;
	h.chunkSize = chunkSize;
	h.positionStep = positionStep;
	for (int k = 0; k < 3; ++k) {
		h.bbMin[k] = bbMin[k];
		h.bbMax[k] = bbMax[k];
	}
	h.gridMinX = gridMinX;
	h.gridMinZ = gridMinZ;
	h.gridW = gridW;
	h.gridH = gridH;
	h.chunkCount = uint32_t(outChunks.size());
	h.materialCount = uint32_t(mats.size());
	h.nameBytes = uint32_t(names.size());
	h.maxWaterY = (waterTris != 0) ? maxWaterY : -1e30f;
	h.waterCount = waterTris;

	std::vector<WorldCollisionCache::MaterialEntry> matEntries(mats.size());
	for (std::size_t i = 0; i < mats.size(); ++i)
		matEntries[i] = WorldCollisionCache::MaterialEntry {mats[i].group, nameOffs[i]};
	std::vector<WorldCollisionCache::ChunkEntry> dir(outChunks.size());
	for (std::size_t i = 0; i < outChunks.size(); ++i) dir[i] = outChunks[i].entry;

	bool ok = true;
	ok = ok && writeAll(f, &h, sizeof(h));
	if (ok) ok = writeAll(f, matEntries.data(), matEntries.size() * sizeof(WorldCollisionCache::MaterialEntry));
	if (ok) ok = writeAll(f, names.data(), names.size());
	// pad to dirOff
	if (ok) {
		const uint64_t pos = matsOff + uint64_t(matEntries.size()) * sizeof(WorldCollisionCache::MaterialEntry) + names.size();
		const uint64_t pad = dirOff - pos;
		uint8_t zero[4] = {0, 0, 0, 0};
		if (pad) ok = writeAll(f, zero, std::size_t(pad));
	}
	if (ok) ok = writeAll(f, dir.data(), dir.size() * sizeof(WorldCollisionCache::ChunkEntry));
	uint64_t written = dirOff + dir.size() * sizeof(WorldCollisionCache::ChunkEntry);
	if (ok) {
		const uint64_t pad = blobsOff - written;
		uint8_t zero[4] = {0, 0, 0, 0};
		if (pad) ok = writeAll(f, zero, std::size_t(pad));
		written = blobsOff;
	}
	for (auto& oc : outChunks) {
		if (!ok) break;
		const uint64_t pad = uint64_t(oc.entry.offset) - written;
		if (pad) {
			uint8_t zero[4] = {0, 0, 0, 0};
			ok = writeAll(f, zero, std::size_t(pad));
			written += pad;
		}
		if (!ok) break;
		ok = writeAll(f, oc.blob.data(), oc.blob.size());
		written += oc.blob.size();
	}
	if (std::fclose(f) != 0) ok = false;
	if (!ok) return fail("failed to write collision cache");
	stats.chunks = uint32_t(outChunks.size());
	stats.bytes = written;
	if (statsOut) *statsOut = stats;
	(void)worldName;
	return true;
}

bool bakeWaypointGround(const zenkit::WayNet& net, const std::vector<WaypointGroundQuery>& freePoints,
                        const std::vector<WaypointGroundQuery>& startPoints, const char* collisionPath,
                        const char* outPath, uint32_t* outCount, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	if (outPath == nullptr || *outPath == '\0') return fail("empty waypoint ground output path");
	if (collisionPath == nullptr || *collisionPath == '\0') return fail("empty collision cache path");
	WorldCollisionCache cache;
	cache.setMemoryBudget(16u << 20);
	if (!cache.open(collisionPath, error)) return false;

	const uint32_t counts[3] = {uint32_t(net.points.size()), uint32_t(freePoints.size()),
	                            uint32_t(startPoints.size())};
	const uint32_t total = counts[0] + counts[1] + counts[2];
	struct Query {
		float x, y, z;
		uint32_t group;
		uint32_t index;
	};
	std::vector<Query> queries;
	queries.reserve(total);
	for (uint32_t i = 0; i < counts[0]; ++i) {
		const auto& p = net.points[i]->position;
		queries.push_back({p.x, p.y, p.z, 0, i});
	}
	for (uint32_t i = 0; i < counts[1]; ++i)
		queries.push_back({freePoints[i].x, freePoints[i].y, freePoints[i].z, 1, i});
	for (uint32_t i = 0; i < counts[2]; ++i)
		queries.push_back({startPoints[i].x, startPoints[i].y, startPoints[i].z, 2, i});

	const float cs = std::max(1.0f, cache.chunkSizeXZ());
	std::sort(queries.begin(), queries.end(), [cs](const Query& a, const Query& b) {
		const int ax = g3dsFloorI(a.x / cs), bx = g3dsFloorI(b.x / cs);
		if (ax != bx) return ax < bx;
		const int az = g3dsFloorI(a.z / cs), bz = g3dsFloorI(b.z / cs);
		if (az != bz) return az < bz;
		if (a.group != b.group) return a.group < b.group;
		return a.index < b.index;
	});
	std::vector<WaypointGroundEntry> entries(total);
	uint32_t hits = 0;
	for (const Query& q : queries) {
		WaypointGroundEntry e {};
		e.pos[0] = q.x; e.pos[1] = q.y; e.pos[2] = q.z;
		const float from[3] = {q.x, q.y, q.z};
		const float to[3] = {q.x, q.y - 20000.f, q.z};
		CollisionHit hit;
		const uint32_t dst = (q.group == 0 ? 0u : (q.group == 1 ? counts[0] : counts[0] + counts[1])) + q.index;
		if (cache.rayDown(from, to, false, hit)) {
			e.ground[0] = hit.v[0]; e.ground[1] = hit.v[1]; e.ground[2] = hit.v[2];
			e.hasCol = 1;
			++hits;
		} else {
			e.ground[0] = q.x; e.ground[1] = q.y; e.ground[2] = q.z;
			e.hasCol = 0;
		}
		entries[dst] = e;
	}
	FILE* f = std::fopen(outPath, "wb");
	if (f == nullptr) return fail(std::string("cannot create ") + outPath);
	WaypointGroundHeader h {};
	std::memcpy(h.magic, "G3WP", 4);
	h.version = 2;
	for (int i = 0; i < 3; ++i) h.counts[i] = counts[i];
	bool ok = writeAll(f, &h, sizeof(h));
	if (ok && total != 0) ok = writeAll(f, entries.data(), size_t(total) * sizeof(WaypointGroundEntry));
	if (std::fclose(f) != 0) ok = false;
	if (!ok) return fail("failed to write waypoint ground cache");
	if (outCount) *outCount = total;
	std::fprintf(stderr, "waypoint ground bake: way=%u free=%u start=%u hits=%u misses=%u bytes=%zu\n",
	             counts[0], counts[1], counts[2], hits, total - hits,
	             sizeof(WaypointGroundHeader) + size_t(total) * sizeof(WaypointGroundEntry));
	std::fflush(stderr);
	return true;
}

#ifndef __3DS__
bool bakeLegacyWorldCollision(const char* pakPath, const char* worldName, const zenkit::Mesh* terrainMesh,
                              const char* outPath, CollisionBakeStats* statsOut, std::string* error, float gridCellCm) {
	if (statsOut) *statsOut = CollisionBakeStats {};
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	if (pakPath == nullptr || *pakPath == '\0') return fail("empty Legacy pak path");
	if (outPath == nullptr || *outPath == '\0') return fail("empty output path");
	std::string stem(worldName != nullptr ? worldName : "");
	const size_t slash = stem.find_last_of("/\\");
	if (slash != std::string::npos) stem.erase(0, slash + 1);
	const size_t dot = stem.find_last_of('.');
	if (dot != std::string::npos) stem.erase(dot);
	for (char& c : stem) c = char(std::tolower(static_cast<unsigned char>(c)));
	if (stem.empty()) return fail("empty world name");

	g3::Pak pak;
	if (!pak.open(pakPath)) return fail(std::string("cannot open Legacy pak ") + pakPath);
	const std::string entryName = "world/" + stem;
	const g3::PakEntry* we = pak.find(entryName.c_str());
	if (we == nullptr || we->type != g3::ASSET_WORLD || we->size < sizeof(g3::WorldHeader))
		return fail("missing Legacy world asset: " + entryName);

	std::vector<uint8_t> wb(we->size);
	if (!pak.read(*we, wb.data())) return fail("cannot read Legacy world asset");
	g3::WorldHeader wh {};
	std::memcpy(&wh, wb.data(), sizeof(wh));
	if (wh.magic != g3::WORLD_MAGIC || wh.version < 3 || wh.chunkCount == 0 || wh.chunkCount > 200000 ||
	    wh.materialCount > 65535 || g3::worldBlobSize(wh) != wb.size())
		return fail("invalid Legacy world header");

	const uint8_t* p = wb.data() + sizeof(g3::WorldHeader);
	const g3::WorldMaterial* wmats = reinterpret_cast<const g3::WorldMaterial*>(p);
	p += size_t(wh.materialCount) * sizeof(g3::WorldMaterial);
	p += size_t(wh.textureCount) * sizeof(uint32_t);
	p += size_t(wh.portalCount) * sizeof(g3::WorldPortal);
	p += size_t(wh.ladderCount) * sizeof(g3::WorldLadder);
	const g3::ChunkInfo* chunks = reinterpret_cast<const g3::ChunkInfo*>(p);

	zenkit::Mesh mesh;
	mesh.materials.resize(wh.materialCount);
	for (uint32_t i = 0; i < wh.materialCount; ++i) {
		const uint32_t g = wmats[i].group;
		mesh.materials[i].group = g <= uint32_t(zenkit::MaterialGroup::SNOW)
			? zenkit::MaterialGroup(uint8_t(g)) : zenkit::MaterialGroup::UNDEFINED;
		mesh.materials[i].disable_collision = false;
	}
	const size_t estTris = size_t(wh.triangleCount);
	mesh.vertices.reserve(estTris * 3 / 2);
	mesh.polygons.vertex_indices.reserve(estTris * 3);
	mesh.polygons.material_indices.reserve(estTris);

	struct RefTri { float p[3][3]; };
	std::vector<RefTri> refTris;
	std::unordered_map<uint64_t, std::vector<uint32_t>> refCells;
	auto cellKey = [](float x, float y, float z) -> uint64_t {
		const long ix = long(std::floor(x / 16.0f)) + 32768;
		const long iy = long(std::floor(y / 16.0f)) + 32768;
		const long iz = long(std::floor(z / 16.0f)) + 32768;
		const uint64_t cx = uint64_t(uint16_t(std::clamp<long>(ix, 0, 65535)));
		const uint64_t cy = uint64_t(uint16_t(std::clamp<long>(iy, 0, 65535)));
		const uint64_t cz = uint64_t(uint16_t(std::clamp<long>(iz, 0, 65535)));
		return (cx << 32) | (cy << 16) | cz;
	};
	if (terrainMesh != nullptr) {
		const auto& tv = terrainMesh->vertices;
		const auto& ti = terrainMesh->polygons.vertex_indices;
		const auto& tm = terrainMesh->polygons.material_indices;
		const auto& tmat = terrainMesh->materials;
		const size_t n = std::min(ti.size() / 3, tm.size());
		refTris.reserve(n);
		for (size_t t = 0; t < n; ++t) {
			const uint32_t sm = tm[t];
			if (sm >= tmat.size() || tmat[sm].disable_collision) continue;
			if (tmat[sm].group == zenkit::MaterialGroup::WATER) continue;
			const uint32_t ia = ti[t * 3 + 0], ib = ti[t * 3 + 1], ic = ti[t * 3 + 2];
			if (ia >= tv.size() || ib >= tv.size() || ic >= tv.size()) continue;
			RefTri rt {};
			for (int k = 0; k < 3; ++k) {
				rt.p[0][k] = tv[ia][k];
				rt.p[1][k] = tv[ib][k];
				rt.p[2][k] = tv[ic][k];
			}
			const uint32_t idx = uint32_t(refTris.size());
			refTris.push_back(rt);
			const float cx = (rt.p[0][0] + rt.p[1][0] + rt.p[2][0]) / 3.0f;
			const float cy = (rt.p[0][1] + rt.p[1][1] + rt.p[2][1]) / 3.0f;
			const float cz = (rt.p[0][2] + rt.p[1][2] + rt.p[2][2]) / 3.0f;
			refCells[cellKey(cx, cy, cz)].push_back(idx);
		}
	}
	auto matchesTerrain = [&](const zenkit::Vec3& a, const zenkit::Vec3& b, const zenkit::Vec3& c) -> bool {
		if (terrainMesh == nullptr) return false;
		const float p[3][3] = {{a.x, a.y, a.z}, {b.x, b.y, b.z}, {c.x, c.y, c.z}};
		const float cx = (a.x + b.x + c.x) / 3.0f, cy = (a.y + b.y + c.y) / 3.0f, cz = (a.z + b.z + c.z) / 3.0f;
		const int x0 = g3dsFloorI((cx - 0.75f) / 16.0f), x1 = g3dsFloorI((cx + 0.75f) / 16.0f);
		const int y0 = g3dsFloorI((cy - 0.75f) / 16.0f), y1 = g3dsFloorI((cy + 0.75f) / 16.0f);
		const int z0 = g3dsFloorI((cz - 0.75f) / 16.0f), z1 = g3dsFloorI((cz + 0.75f) / 16.0f);
		for (int gx = x0; gx <= x1; ++gx)
			for (int gy = y0; gy <= y1; ++gy)
				for (int gz = z0; gz <= z1; ++gz) {
					const uint64_t key = (uint64_t(uint16_t(std::clamp<long>(long(gx) + 32768, 0, 65535))) << 32) |
					                     (uint64_t(uint16_t(std::clamp<long>(long(gy) + 32768, 0, 65535))) << 16) |
					                     uint64_t(uint16_t(std::clamp<long>(long(gz) + 32768, 0, 65535)));
					auto it = refCells.find(key);
					if (it == refCells.end()) continue;
					for (uint32_t ri : it->second) {
						const RefTri& r = refTris[ri];
						bool used[3] = {false, false, false};
						bool all = true;
						for (int i = 0; i < 3 && all; ++i) {
							bool found = false;
							for (int j = 0; j < 3; ++j) {
								if (used[j]) continue;
								const float dx = p[i][0] - r.p[j][0], dy = p[i][1] - r.p[j][1], dz = p[i][2] - r.p[j][2];
								if (dx * dx + dy * dy + dz * dz <= 0.75f * 0.75f) {
									used[j] = true;
									found = true;
									break;
								}
							}
							all = found;
						}
						if (all) return true;
					}
				}
		return false;
	};

	std::vector<uint8_t> cbuf;
	uint32_t usedChunks = 0;
	size_t terrainSkipped = 0;
	for (uint32_t ci = 0; ci < wh.chunkCount; ++ci) {
		const g3::ChunkInfo& info = chunks[ci];
		const g3::PakEntry* ce = pak.find(info.entryHash);
		if (ce == nullptr || ce->type != g3::ASSET_CHUNK || ce->size != info.size)
			return fail("missing Legacy chunk blob");
		cbuf.resize(ce->size);
		if (!pak.read(*ce, cbuf.data())) return fail("cannot read Legacy chunk blob");
		g3::ChunkHeader ch {};
		if (cbuf.size() < sizeof(ch)) return fail("truncated Legacy chunk");
		std::memcpy(&ch, cbuf.data(), sizeof(ch));
		if (ch.magic != g3::CHUNK_MAGIC || ch.vertexCount != info.vertexCount || ch.batchCount != info.batchCount ||
		    ch.indexCount != info.indexCount || ch.indexCount % 3 != 0 ||
		    cbuf.size() != size_t(g3::chunkBlobSize(ch.batchCount, ch.vertexCount, ch.indexCount)) ||
		    !(ch.posScale > 0.f))
			return fail("invalid Legacy chunk header");
		const g3::ChunkBatch* batches = reinterpret_cast<const g3::ChunkBatch*>(cbuf.data() + sizeof(ch));
		const g3::WorldVertex* verts = reinterpret_cast<const g3::WorldVertex*>(batches + ch.batchCount);
		const uint16_t* indices = reinterpret_cast<const uint16_t*>(verts + ch.vertexCount);
		++usedChunks;
		for (uint32_t b = 0; b < ch.batchCount; ++b) {
			const g3::ChunkBatch& batch = batches[b];
			if (batch.material >= wh.materialCount) continue;
			if (g3::batchLod(batch.detail) == g3::BATCH_LOD_FAR_ONLY) continue;
			if (batch.firstIndex > ch.indexCount || batch.indexCount > ch.indexCount - batch.firstIndex) continue;
			const g3::WorldMaterial& wm = wmats[batch.material];
			const bool water = ((wm.flags & g3::MATF_WATER) != 0) ||
			                   wm.group == uint8_t(zenkit::MaterialGroup::WATER);
			const bool solid = !water && (wm.flags & g3::MATF_NO_COLLISION) == 0;
			if (!solid) continue;
			for (uint32_t k = 0; k + 2 < batch.indexCount; k += 3) {
				const uint32_t ia = indices[batch.firstIndex + k + 0];
				const uint32_t ib = indices[batch.firstIndex + k + 1];
				const uint32_t ic = indices[batch.firstIndex + k + 2];
				if (ia >= ch.vertexCount || ib >= ch.vertexCount || ic >= ch.vertexCount) continue;
				const g3::WorldVertex* vs[3] = {&verts[ia], &verts[ib], &verts[ic]};
				zenkit::Vec3 p[3];
				for (int q = 0; q < 3; ++q) {
					p[q] = zenkit::Vec3(ch.origin[0] + float(vs[q]->x) * ch.posScale,
					                    ch.origin[1] + float(vs[q]->y) * ch.posScale,
					                    ch.origin[2] + float(vs[q]->z) * ch.posScale);
				}
				if (matchesTerrain(p[0], p[1], p[2])) {
					++terrainSkipped;
					continue;
				}
				const uint32_t base = uint32_t(mesh.vertices.size());
				mesh.vertices.push_back(p[0]);
				mesh.vertices.push_back(p[1]);
				mesh.vertices.push_back(p[2]);
				mesh.polygons.vertex_indices.push_back(base + 0);
				mesh.polygons.vertex_indices.push_back(base + 1);
				mesh.polygons.vertex_indices.push_back(base + 2);
				mesh.polygons.material_indices.push_back(batch.material);
			}
		}
	}
	pak.close();
	std::fprintf(stderr, "legacy collision input: chunks=%u verts=%zu tris=%zu terrainSkipped=%zu\n",
	             usedChunks, mesh.vertices.size(), mesh.polygons.vertex_indices.size() / 3, terrainSkipped);
	std::fflush(stderr);
	const bool ok = bakeWorldCollision(mesh, worldName, outPath, statsOut, error, gridCellCm);
	if (ok && std::getenv("G3DS_OG_VERIFY_COLLISION") != nullptr) {
		std::string verr;
		const bool vok = verifyWorldCollision(mesh, outPath, &verr);
		std::fprintf(stderr, "legacy collision verify: ok=%d%s%s\n", vok ? 1 : 0,
		             vok ? "" : " error=", vok ? "" : verr.c_str());
		std::fflush(stderr);
		if (!vok) {
			if (error) *error = verr.empty() ? "collision verify failed" : verr;
			return false;
		}
	}
	return ok;
}
#endif

bool verifyWorldCollision(const zenkit::Mesh& mesh, const char* cachePath, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	WorldCollisionCache cache;
	if (!cache.open(cachePath, error)) return false;
	const auto& vbo = mesh.vertices;
	const auto& ibo = mesh.polygons.vertex_indices;
	const auto& mid = mesh.polygons.material_indices;
	const auto& srcMats = mesh.materials;
	struct RefTri {
		float a[3], b[3], c[3];
		zenkit::MaterialGroup group;
		std::string sector;
		bool water;
	};
	std::vector<RefTri> tri;
	const std::size_t rawN = std::min(ibo.size() / 3, mid.size());
	tri.reserve(rawN);
	for (std::size_t t = 0; t < rawN; ++t) {
		const uint32_t sm = mid[t];
		if (sm >= srcMats.size() || srcMats[sm].disable_collision) continue;
		const uint32_t i0 = ibo[t * 3 + 0], i1 = ibo[t * 3 + 1], i2 = ibo[t * 3 + 2];
		if (i0 >= vbo.size() || i1 >= vbo.size() || i2 >= vbo.size()) continue;
		RefTri r {};
		const auto& a = vbo[i0];
		const auto& b = vbo[i2];
		const auto& c = vbo[i1];
		r.a[0] = a.x; r.a[1] = a.y; r.a[2] = a.z;
		r.b[0] = b.x; r.b[1] = b.y; r.b[2] = b.z;
		r.c[0] = c.x; r.c[1] = c.y; r.c[2] = c.z;
		r.group = srcMats[sm].group;
		r.sector = srcMats[sm].name.find(':') == std::string::npos ? std::string() : srcMats[sm].name;
		r.water = r.group == zenkit::MaterialGroup::WATER;
		tri.push_back(std::move(r));
	}
	auto bruteRayDown = [&](const float from[3], const float to[3], bool water, CollisionHit& out) {
		out = CollisionHit {};
		const float dx = from[0], dz = from[2], fy = from[1], ty = to[1];
		const bool up = ty > fy;
		const float yLo = up ? fy : ty, yHi = up ? ty : fy;
		float bestY = up ? std::numeric_limits<float>::infinity() : -std::numeric_limits<float>::infinity();
		float bestN[3] = {0, 1, 0};
		const RefTri* bt = nullptr;
		bool found = false;
		for (const auto& r : tri) {
			if (r.water != water) continue;
			const float* a = r.a; const float* b = r.b; const float* c = r.c;
			const float minx = std::min(a[0], std::min(b[0], c[0]));
			const float maxx = std::max(a[0], std::max(b[0], c[0]));
			const float minz = std::min(a[2], std::min(b[2], c[2]));
			const float maxz = std::max(a[2], std::max(b[2], c[2]));
			if (dx < minx || dx > maxx || dz < minz || dz > maxz) continue;
			const float miny = std::min(a[1], std::min(b[1], c[1]));
			const float maxy = std::max(a[1], std::max(b[1], c[1]));
			if (maxy < yLo || miny > yHi) continue;
			float ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
			float ac[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
			float n[3]; vcross(ab, ac, n);
			if (std::fabs(n[1]) < 1e-9f) continue;
			const float y = a[1] - (n[0] * (dx - a[0]) + n[2] * (dz - a[2])) / n[1];
			if (y > yHi || y < yLo) continue;
			if (up ? y >= bestY : y <= bestY) continue;
			const float da = n[0] * (dx - a[0]) + n[1] * (fy - a[1]) + n[2] * (dz - a[2]);
			if (da <= 0.f) continue;
			const float pt[3] = {dx, y, dz};
			const float a0[3] = {a[0] - pt[0], a[1] - pt[1], a[2] - pt[2]};
			const float b0[3] = {b[0] - pt[0], b[1] - pt[1], b[2] - pt[2]};
			const float c0[3] = {c[0] - pt[0], c[1] - pt[1], c[2] - pt[2]};
			float cp0[3], cp1[3], cp2[3];
			vcross(a0, b0, cp0); vcross(b0, c0, cp1); vcross(c0, a0, cp2);
			const float nl2 = vdot(n, n);
			const float tol = -1e-4f * nl2;
			if (vdot(cp0, n) < tol || vdot(cp1, n) < tol || vdot(cp2, n) < tol) continue;
			bestY = y; bestN[0] = n[0]; bestN[1] = n[1]; bestN[2] = n[2]; bt = &r; found = true;
		}
		if (!found) return false;
		const float inv = 1.f / std::sqrt(vdot(bestN, bestN));
		out.hasCol = true;
		out.v[0] = dx; out.v[1] = bestY; out.v[2] = dz;
		out.n[0] = bestN[0] * inv; out.n[1] = bestN[1] * inv; out.n[2] = bestN[2] * inv;
		out.hitFraction = (ty != fy) ? (fy - bestY) / (fy - ty) : 0.f;
		out.mat = bt->group;
		out.water = water;
		return true;
	};
	int tested = 0, mismatches = 0;
	const std::size_t landN = tri.size();
	for (int sample = 0; sample < 24 && landN > 0; ++sample) {
		const std::size_t t = (landN / 24) * std::size_t(sample) + landN / 48;
		const RefTri& r = tri[std::min(t, landN - 1)];
		if (r.water) continue;
		const float x = (r.a[0] + r.b[0] + r.c[0]) / 3.f;
		const float y = (r.a[1] + r.b[1] + r.c[1]) / 3.f;
		const float z = (r.a[2] + r.b[2] + r.c[2]) / 3.f;
		const float from[3] = {x, y + 1200.f, z};
		const float to[3] = {x, y - 1200.f, z};
		CollisionHit ref {};
		const bool refHit = bruteRayDown(from, to, false, ref);
		CollisionHit got {};
		const bool gotHit = cache.rayDown(from, to, false, got);
		++tested;
		if (refHit != gotHit || (refHit && (std::fabs(ref.v[1] - got.v[1]) > 1.0f || ref.mat != got.mat))) {
			++mismatches;
			std::fprintf(stderr, "collision verify raydown mismatch at %.1f %.1f: ref=%d y=%.3f got=%d y=%.3f mat=%d/%d\n",
			             x, z, refHit ? 1 : 0, ref.v[1], gotHit ? 1 : 0, got.v[1], int(ref.mat), int(got.mat));
		}
	}
	// Arbitrary segment rays.
	for (int sample = 0; sample < 16 && landN > 0; ++sample) {
		const std::size_t t = (landN / 16) * std::size_t(sample) + landN / 32;
		const RefTri& r = tri[std::min(t, landN - 1)];
		if (r.water) continue;
		const float x = (r.a[0] + r.b[0] + r.c[0]) / 3.f;
		const float y = (r.a[1] + r.b[1] + r.c[1]) / 3.f;
		const float z = (r.a[2] + r.b[2] + r.c[2]) / 3.f;
		const float from[3] = {x - 250.f, y + 900.f, z - 250.f};
		const float to[3] = {x + 250.f, y - 900.f, z + 250.f};
		CollisionHit ref {};
		// brute nearest front-face segment hit
		const float dir[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
		float bestT = 1.f;
		bool refHit = false;
		RefTri const* refTri = nullptr;
		for (const auto& q : tri) {
			if (q.water) continue;
			const float* a = q.a; const float* b = q.b; const float* c = q.c;
			float ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
			float ac[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
			float n[3]; vcross(ab, ac, n);
			const float den = vdot(n, dir);
			if (den >= -1e-9f) continue;
			const float af[3] = {a[0] - from[0], a[1] - from[1], a[2] - from[2]};
			const float tt = vdot(n, af) / den;
			if (tt < 0.f || tt >= bestT || tt > 1.f) continue;
			const float pt[3] = {from[0] + dir[0] * tt, from[1] + dir[1] * tt, from[2] + dir[2] * tt};
			const float a0[3] = {a[0] - pt[0], a[1] - pt[1], a[2] - pt[2]};
			const float b0[3] = {b[0] - pt[0], b[1] - pt[1], b[2] - pt[2]};
			const float c0[3] = {c[0] - pt[0], c[1] - pt[1], c[2] - pt[2]};
			float cp0[3], cp1[3], cp2[3];
			vcross(a0, b0, cp0); vcross(b0, c0, cp1); vcross(c0, a0, cp2);
			const float nl2 = vdot(n, n);
			const float tol = -1e-4f * nl2;
			if (vdot(cp0, n) < tol || vdot(cp1, n) < tol || vdot(cp2, n) < tol) continue;
			bestT = tt; refHit = true; refTri = &q;
		}
		if (refHit) {
			ref.hasCol = true; ref.hitFraction = bestT;
			ref.v[0] = from[0] + dir[0] * bestT; ref.v[1] = from[1] + dir[1] * bestT; ref.v[2] = from[2] + dir[2] * bestT;
			ref.mat = refTri->group;
		}
		CollisionHit got {};
		const bool gotHit = cache.ray(from, to, false, got);
		++tested;
		if (refHit != gotHit || (refHit && (std::fabs(ref.hitFraction - got.hitFraction) > 2e-3f || ref.mat != got.mat))) {
			++mismatches;
			std::fprintf(stderr, "collision verify ray mismatch at %.1f %.1f: ref=%d t=%.4f got=%d t=%.4f mat=%d/%d\n",
			             x, z, refHit ? 1 : 0, ref.hitFraction, gotHit ? 1 : 0, got.hitFraction, int(ref.mat), int(got.mat));
		}
	}
	// Water surface checks.
	int waterTested = 0;
	for (int sample = 0; sample < 12 && landN > 0; ++sample) {
		// find a water triangle near evenly spaced positions
		RefTri const* wr = nullptr;
		for (std::size_t k = std::size_t(sample) * landN / 12; k < landN; ++k) {
			if (tri[k].water) { wr = &tri[k]; break; }
		}
		if (wr == nullptr) continue;
		const float x = (wr->a[0] + wr->b[0] + wr->c[0]) / 3.f;
		const float y = (wr->a[1] + wr->b[1] + wr->c[1]) / 3.f;
		const float z = (wr->a[2] + wr->b[2] + wr->c[2]) / 3.f;
		const float probeY = y + 100.f;
		const float sy = probeY - 200.f;
		const float ty = probeY + 20000.f;
		bool refFound = false;
		float refY = 1e30f;
		for (const auto& r : tri) {
			if (!r.water) continue;
			const float* a = r.a; const float* b = r.b; const float* c = r.c;
			if (x < std::min(a[0], std::min(b[0], c[0])) || x > std::max(a[0], std::max(b[0], c[0])) ||
			    z < std::min(a[2], std::min(b[2], c[2])) || z > std::max(a[2], std::max(b[2], c[2]))) continue;
			float ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
			float ac[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
			float n[3]; vcross(ab, ac, n);
			if (std::fabs(n[1]) < 1e-9f) continue;
			const float wy = a[1] - (n[0] * (x - a[0]) + n[2] * (z - a[2])) / n[1];
			if (wy < sy || wy > ty || wy >= refY) continue;
			const float da = n[0] * (x - a[0]) + n[1] * (sy - a[1]) + n[2] * (z - a[2]);
			if (da <= 0.f) continue;
			const float pt[3] = {x, wy, z};
			const float a0[3] = {a[0] - pt[0], a[1] - pt[1], a[2] - pt[2]};
			const float b0[3] = {b[0] - pt[0], b[1] - pt[1], b[2] - pt[2]};
			const float c0[3] = {c[0] - pt[0], c[1] - pt[1], c[2] - pt[2]};
			float cp0[3], cp1[3], cp2[3];
			vcross(a0, b0, cp0); vcross(b0, c0, cp1); vcross(c0, a0, cp2);
			const float nl2 = vdot(n, n);
			const float tol = -1e-4f * nl2;
			if (vdot(cp0, n) < tol || vdot(cp1, n) < tol || vdot(cp2, n) < tol) continue;
			refY = wy; refFound = true;
		}
		float gotY = 0.f;
		const bool gotFound = cache.waterSurface(x, probeY, z, 200.f, gotY);
		++waterTested;
		++tested;
		if (refFound != gotFound || (refFound && std::fabs(refY - gotY) > 1.0f)) {
			++mismatches;
			std::fprintf(stderr, "collision verify water mismatch at %.1f %.1f: ref=%d y=%.3f got=%d y=%.3f\n",
			             x, z, refFound ? 1 : 0, refY, gotFound ? 1 : 0, gotY);
		}
	}
	std::fprintf(stderr, "collision verify: tested=%d water=%d mismatches=%d hits=%zu misses=%zu cached=%zu\n",
	             tested, waterTested, mismatches, cache.cacheHits(), cache.cacheMisses(), cache.cachedBytes());
	return mismatches == 0;
}

WorldCollisionCache::WorldCollisionCache() = default;
WorldCollisionCache::~WorldCollisionCache() { close(); }

bool WorldCollisionCache::readAt(uint32_t offset, void* dst, std::size_t size) const {
#ifdef __3DS__
	OgProf _p(42);
#endif
		if (file == nullptr) return false;
		if (std::fseek(file, long(offset), SEEK_SET) != 0) return false;
		++reads;
		bytesRead += size;
		return size == 0 || std::fread(dst, 1, size, file) == size;
	}

	const uint8_t* WorldCollisionCache::fileBlock(uint32_t blockIndex) const {
		int victim = -1;
		bool victimEmpty = false;
		for (uint32_t i = 0; i < kReadBlockSlots; ++i) {
			if (readBlocks[i].index == blockIndex) {
				readBlocks[i].lastUse = ++readUse;
				return readBlocks[i].data;
			}
			if (readBlocks[i].data == nullptr) {
				if (!victimEmpty) {
					victim = int(i);
					victimEmpty = true;
				}
				continue;
			}
			if (!victimEmpty && (victim < 0 || readBlocks[i].lastUse < readBlocks[victim].lastUse))
				victim = int(i);
		}
		if (victim < 0) return nullptr;
		ReadBlock& slot = readBlocks[victim];
		if (slot.data == nullptr) {
			slot.data = static_cast<uint8_t*>(std::malloc(kReadBlockSize));
			if (slot.data == nullptr) return nullptr;
		}
		const uint64_t base = uint64_t(blockIndex) * kReadBlockSize;
		if (base >= fileSize) return nullptr;
		std::size_t amount = kReadBlockSize;
		if (base + amount > fileSize) amount = std::size_t(fileSize - base);
		if (!readAt(uint32_t(base), slot.data, amount)) {
			slot.index = 0xFFFFFFFFu;
			return nullptr;
		}
		if (amount < kReadBlockSize) std::memset(slot.data + amount, 0, kReadBlockSize - amount);
		slot.index = blockIndex;
		slot.lastUse = ++readUse;
		return slot.data;
	}

	bool WorldCollisionCache::readBlockCached(uint32_t offset, void* dst, std::size_t size) const {
		uint8_t* out = static_cast<uint8_t*>(dst);
		std::size_t done = 0;
		while (done < size) {
			const uint32_t off = uint32_t(offset + done);
			const uint32_t bi = off / kReadBlockSize;
			const uint32_t inBlock = off % kReadBlockSize;
			std::size_t chunk = kReadBlockSize - inBlock;
			if (chunk > size - done) chunk = size - done;
			const uint8_t* blk = fileBlock(bi);
			if (blk == nullptr) return false;
			std::memcpy(out + done, blk + inBlock, chunk);
			done += chunk;
		}
		return true;
	}

namespace {
size_t gColSubGridBytes = 0;
uint32_t gColSubClock = 0;
constexpr size_t kColSubGridCap = 256u << 10;
}

void WorldCollisionCache::destroyBlob(Blob* b) const {
	if (b == nullptr) return;
	if (b->sub != nullptr) {
		gColSubGridBytes = gColSubGridBytes >= b->sub->bytes ? gColSubGridBytes - b->sub->bytes : 0;
#ifdef __3DS__
		gOgColSubBytes = gColSubGridBytes;
#endif
		std::free(b->sub->start);
		std::free(b->sub->items);
		delete b->sub;
		b->sub = nullptr;
		for(size_t i=0;i<subBlobs.size();++i) {
			if(subBlobs[i] == b) {
				subBlobs[i] = subBlobs.back();
				subBlobs.pop_back();
				break;
				}
			}
	}
	std::free(b->data);
	delete b;
}

WorldCollisionCache::SubGrid* WorldCollisionCache::ensureSubGrid(Blob* b) const {
	if (b == nullptr) return nullptr;
	if (b->sub != nullptr) {
		b->subLastUse = ++gColSubClock;
		return b->sub;
		}
	if (b->subQueries & 0x80000000u) return nullptr;
	if (++b->subQueries < 3) return nullptr;
	const BlobHeader& h = b->hdr;
	if (h.triangleCount < 48 || h.gridW == 0 || h.gridH == 0) return nullptr;
	const uint64_t baseCells = uint64_t(h.gridW) * uint64_t(h.gridH);
	// Dense VOB chunks can hold >2000 triangles in a 2x2 base grid.  A fixed
	// 4x split still leaves 30+ candidates per cell; choose a finer split
	// adaptively so cell scans stay short, while sparse terrain chunks keep
	// using their base grid (where cells already hold only a few triangles).
	if (uint64_t(h.triangleCount) <= 4ull * baseCells) return nullptr;
	int f = 1;
	for (int cand = 2; cand <= 32; cand *= 2) {
		const uint64_t sw = uint64_t(h.gridW) * uint64_t(cand);
		const uint64_t sh = uint64_t(h.gridH) * uint64_t(cand);
		if (sw * sh > 4096ull) break;
		f = cand;
		if (uint64_t(h.triangleCount) <= 4ull * sw * sh) break;
		}
	if (f <= 1) return nullptr;
	const int sw = int(h.gridW) * f;
	const int sh = int(h.gridH) * f;
	const float scell = h.gridCell / float(f);
	if (!(scell > 0.f)) return nullptr;
	const uint32_t cells = uint32_t(sw) * uint32_t(sh);
	uint32_t* start = static_cast<uint32_t*>(std::calloc(cells + 1, sizeof(uint32_t)));
	if (start == nullptr) return nullptr;
	const int32_t minX = h.gridX0, minZ = h.gridZ0;
	const uint16_t* idx = b->indices;
	const int16_t* pos = b->positions;
	const uint32_t tc = h.triangleCount;
	const uint32_t vc = h.vertexCount;
	std::vector<uint32_t> fill;
	try {
		fill.resize(cells, 0);
		} catch(const std::bad_alloc&) {
		std::free(start);
		return nullptr;
		}
	auto triRange = [&](uint32_t t, int& x0, int& x1, int& z0, int& z1) -> bool {
		const uint16_t i0 = idx[t * 3 + 0], i1 = idx[t * 3 + 1], i2 = idx[t * 3 + 2];
		if (i0 >= vc || i1 >= vc || i2 >= vc) return false;
		const int16_t* p0 = &pos[size_t(i0) * 3];
		const int16_t* p1 = &pos[size_t(i1) * 3];
		const int16_t* p2 = &pos[size_t(i2) * 3];
		const int mnx = std::min(int(p0[0]), std::min(int(p1[0]), int(p2[0])));
		const int mxx = std::max(int(p0[0]), std::max(int(p1[0]), int(p2[0])));
		const int mnz = std::min(int(p0[2]), std::min(int(p1[2]), int(p2[2])));
		const int mxz = std::max(int(p0[2]), std::max(int(p1[2]), int(p2[2])));
		x0 = std::clamp(int(float(mnx - minX) / scell), 0, sw - 1);
		x1 = std::clamp(int(float(mxx - minX) / scell), 0, sw - 1);
		z0 = std::clamp(int(float(mnz - minZ) / scell), 0, sh - 1);
		z1 = std::clamp(int(float(mxz - minZ) / scell), 0, sh - 1);
		return true;
	};
	for (uint32_t t = 0; t < tc; ++t) {
		int x0, x1, z0, z1;
		if (!triRange(t, x0, x1, z0, z1)) continue;
		for (int z = z0; z <= z1; ++z)
			for (int x = x0; x <= x1; ++x) ++start[size_t(x) * size_t(sh) + size_t(z) + 1];
	}
	for (uint32_t i = 1; i <= cells; ++i) start[i] += start[i - 1];
	const uint32_t total = start[cells];
	const size_t bytes = size_t(cells + 1) * sizeof(uint32_t) + size_t(total) * sizeof(uint16_t);
	// Evict least-recently-used sub-grids instead of permanently disabling
	// acceleration for the rest of the world when the cap is reached.
	while (gColSubGridBytes + bytes > kColSubGridCap && !subBlobs.empty()) {
		size_t best = size_t(-1);
		uint32_t bestUse = 0xFFFFFFFFu;
		for (size_t i = 0; i < subBlobs.size(); ++i) {
			Blob* v = subBlobs[i];
			if (v == nullptr || v == b || v->sub == nullptr) continue;
			if (v->subLastUse < bestUse) {
				bestUse = v->subLastUse;
				best = i;
				}
			}
		if (best == size_t(-1)) break;
		Blob* v = subBlobs[best];
		SubGrid* sg = v->sub;
		gColSubGridBytes = gColSubGridBytes >= sg->bytes ? gColSubGridBytes - sg->bytes : 0;
		std::free(sg->start);
		std::free(sg->items);
		delete sg;
		v->sub = nullptr;
		subBlobs[best] = subBlobs.back();
		subBlobs.pop_back();
		}
#ifdef __3DS__
	gOgColSubBytes = gColSubGridBytes;
#endif
	if (gColSubGridBytes + bytes > kColSubGridCap) {
		b->subQueries = 0x80000000u;
		std::free(start);
		return nullptr;
		}
	uint16_t* items = static_cast<uint16_t*>(std::malloc(size_t(total) * sizeof(uint16_t)));
	if (items == nullptr) { b->subQueries = 0x80000000u; std::free(start); return nullptr; }
	std::memcpy(fill.data(), start, cells * sizeof(uint32_t));
	for (uint32_t t = 0; t < tc; ++t) {
		int x0, x1, z0, z1;
		if (!triRange(t, x0, x1, z0, z1)) continue;
		for (int z = z0; z <= z1; ++z)
			for (int x = x0; x <= x1; ++x) {
				const size_t ci = size_t(x) * size_t(sh) + size_t(z);
				items[fill[ci]++] = uint16_t(t);
			}
	}
	SubGrid* sg = new (std::nothrow) SubGrid();
	if (sg == nullptr) { b->subQueries = 0x80000000u; std::free(start); std::free(items); return nullptr; }
	sg->minX = float(minX);
	sg->minZ = float(minZ);
	sg->cell = scell;
	sg->w = sw;
	sg->h = sh;
	sg->start = start;
	sg->items = items;
	sg->bytes = bytes;
	b->sub = sg;
	b->subLastUse = ++gColSubClock;
	gColSubGridBytes += bytes;
	try {
		subBlobs.push_back(b);
		} catch(const std::bad_alloc&) {
		b->sub = nullptr;
		gColSubGridBytes -= bytes;
		std::free(start);
		std::free(items);
		delete sg;
		return nullptr;
		}
#ifdef __3DS__
	gOgColSubBytes = gColSubGridBytes;
	++gOgColSubBuilt;
#endif
	return sg;
}

void WorldCollisionCache::close() {
	for (auto& st : states) {
		if (st.blob != nullptr) {
			destroyBlob(st.blob);
			st.blob = nullptr;
		}
	}
	states.clear();
	subBlobs.clear();
	gColSubGridBytes = 0;
#ifdef __3DS__
	gOgColSubBytes = 0;
#endif
	visitStamp.clear();
	gridStart.clear();
	gridItems.clear();
	bigItems.clear();
	entries.clear();
	materials.clear();
	names.clear();
	header = Header {};
	for (uint32_t i = 0; i < kReadBlockSlots; ++i) {
		std::free(readBlocks[i].data);
		readBlocks[i].data = nullptr;
		readBlocks[i].index = 0xFFFFFFFFu;
		readBlocks[i].lastUse = 0;
	}
	readUse = 0;
	fileSize = 0;
	if (file != nullptr) {
		std::fclose(file);
		file = nullptr;
	}
	loadedBytes = 0;
	useCounter = 0;
	clockHand = 0;
	hits = misses = 0;
	bytesRead = reads = evictions = 0;
	missSolidOnlyCount = missWaterOnlyCount = missMixedCount = 0;
	layerSkips = 0;
	visitGen = 0;
}

bool WorldCollisionCache::open(const char* path, std::string* error) {
	close();
	if (path == nullptr || *path == '\0') {
		if (error) *error = "empty collision cache path";
		return false;
	}
	file = std::fopen(path, "rb");
	if (file == nullptr) {
		if (error) *error = std::string("cannot open collision cache ") + path;
		return false;
	}
#ifdef __3DS__
	std::setvbuf(file, nullptr, _IONBF, 0);
#endif
	if (std::fseek(file, 0, SEEK_END) == 0) {
		const long sz = std::ftell(file);
		if (sz > 0) fileSize = uint64_t(sz);
	}
	std::fseek(file, 0, SEEK_SET);
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		close();
		return false;
	};
	if (!readAt(0, &header, sizeof(header))) return fail("truncated collision cache header");
	if (std::memcmp(header.magic, kCacheMagic, 4) != 0 || header.version != kCacheVersion)
		return fail("bad collision cache header");
	if (header.chunkSize <= 0.f || header.positionStep <= 0.f || header.chunkCount > 200000 ||
	    header.materialCount > 65535 || header.nameBytes > (16u << 20) || header.gridW <= 0 ||
	    header.gridH <= 0 || header.gridW > 4096 || header.gridH > 4096 ||
	    !std::isfinite(header.chunkSize) || !std::isfinite(header.positionStep))
		return fail("invalid collision cache dimensions");
	const uint64_t matsOff = sizeof(Header);
	const uint64_t namesOff = matsOff + uint64_t(header.materialCount) * sizeof(MaterialEntry);
	const uint64_t dirOff = align4(size_t(namesOff + header.nameBytes));
	const uint64_t dirEnd = dirOff + uint64_t(header.chunkCount) * sizeof(ChunkEntry);
	if (dirEnd > 0x7FFFFFFFull || (fileSize != 0 && dirEnd > fileSize))
		return fail("truncated collision directory");
	if (header.nameBytes == 0) return fail("empty collision material names");
	materials.resize(header.materialCount);
	names.resize(header.nameBytes, 0);
	entries.resize(header.chunkCount);
	if (!readAt(uint32_t(matsOff), materials.data(), materials.size() * sizeof(MaterialEntry)))
		return fail("truncated collision materials");
	if (!readAt(uint32_t(namesOff), names.data(), header.nameBytes))
		return fail("truncated collision names");
	if (names[header.nameBytes - 1] != 0) return fail("unterminated collision material names");
	if (!readAt(uint32_t(dirOff), entries.data(), entries.size() * sizeof(ChunkEntry)))
		return fail("truncated collision directory");
	for (const auto& e : entries) {
		if (e.offset >= 0x7FFFFFFFu || e.size < sizeof(BlobHeader) || uint64_t(e.offset) + e.size > 0x7FFFFFFFull ||
		    (fileSize != 0 && uint64_t(e.offset) + e.size > fileSize))
			return fail("invalid collision chunk extent");
		if (e.hasWater > 1 || e.hasSolid > 1)
			return fail("invalid collision chunk flags");
		if (e.hasWater == 0 && e.hasSolid == 0)
			return fail("empty collision chunk flags");
	}
	for (const auto& m : materials) {
		if (m.nameOffset >= header.nameBytes) return fail("invalid collision material name offset");
		if (!std::memchr(names.data() + m.nameOffset, 0, names.size() - m.nameOffset))
			return fail("unterminated collision material name");
		if (m.group > uint32_t(zenkit::MaterialGroup::SNOW) &&
		    m.group != uint32_t(zenkit::MaterialGroup::NONE))
			return fail("invalid collision material group");
	}
	states.resize(entries.size());
	visitStamp.assign(entries.size(), 0);
	visitGen = 0;
	// Runtime broadphase: 20 m cells cut chunk-candidate checks in dense
	// areas without changing the on-disk 40 m chunk layout.
	if (header.chunkSize > 2000.f) {
		const float rc = 2000.f;
		const int rgw = std::max(1, g3dsFloorI((header.bbMax[0] - header.gridMinX) / rc) + 1);
		const int rgh = std::max(1, g3dsFloorI((header.bbMax[2] - header.gridMinZ) / rc) + 1);
		if (rgw > 0 && rgh > 0 && rgw <= 4096 && rgh <= 4096) {
			header.chunkSize = rc;
			header.gridW = rgw;
			header.gridH = rgh;
		}
	}
	buildBroadphase();
	loadedBytes = 0;
	useCounter = 0;
	clockHand = 0;
	return true;
}

void WorldCollisionCache::buildBroadphase() {
	gridStart.clear();
	gridItems.clear();
	bigItems.clear();
	const int gw = std::max(1, header.gridW);
	const int gh = std::max(1, header.gridH);
	const std::size_t cells = size_t(gw) * size_t(gh);
	std::vector<uint32_t> counts(cells, 0);
	std::vector<uint8_t> isBig(entries.size(), 0);
	auto cellRange = [&](const ChunkEntry& e, int& x0, int& x1, int& z0, int& z1) {
		x0 = std::clamp(g3dsFloorI((e.bbMin[0] - header.gridMinX) / header.chunkSize), 0, gw - 1);
		x1 = std::clamp(g3dsFloorI((e.bbMax[0] - header.gridMinX) / header.chunkSize), 0, gw - 1);
		z0 = std::clamp(g3dsFloorI((e.bbMin[2] - header.gridMinZ) / header.chunkSize), 0, gh - 1);
		z1 = std::clamp(g3dsFloorI((e.bbMax[2] - header.gridMinZ) / header.chunkSize), 0, gh - 1);
	};
	for (uint32_t i = 0; i < uint32_t(entries.size()); ++i) {
		int x0, x1, z0, z1;
		cellRange(entries[i], x0, x1, z0, z1);
		const int64_t span = int64_t(x1 - x0 + 1) * int64_t(z1 - z0 + 1);
		if (span > 256) {
			isBig[i] = 1;
			bigItems.push_back(i);
			continue;
		}
		for (int z = z0; z <= z1; ++z)
			for (int x = x0; x <= x1; ++x) ++counts[size_t(x) * size_t(gh) + size_t(z)];
	}
	gridStart.assign(cells + 1, 0);
	for (std::size_t i = 0; i < cells; ++i) gridStart[i + 1] = gridStart[i] + counts[i];
	gridItems.resize(gridStart.back());
	std::vector<uint32_t> fill(gridStart.begin(), gridStart.end() - 1);
	for (uint32_t i = 0; i < uint32_t(entries.size()); ++i) {
		if (isBig[i]) continue;
		int x0, x1, z0, z1;
		cellRange(entries[i], x0, x1, z0, z1);
		for (int z = z0; z <= z1; ++z)
			for (int x = x0; x <= x1; ++x) {
				const size_t ci = size_t(x) * size_t(gh) + size_t(z);
				gridItems[fill[ci]++] = i;
			}
	}
}

void WorldCollisionCache::gatherBox(float minX, float minZ, float maxX, float maxZ,
                                    std::vector<uint32_t>& out) const {
	out.clear();
	if (entries.empty()) return;
	const int gw = std::max(1, header.gridW);
	const int gh = std::max(1, header.gridH);
	int x0 = g3dsFloorI((minX - header.gridMinX) / header.chunkSize);
	int x1 = g3dsFloorI((maxX - header.gridMinX) / header.chunkSize);
	int z0 = g3dsFloorI((minZ - header.gridMinZ) / header.chunkSize);
	int z1 = g3dsFloorI((maxZ - header.gridMinZ) / header.chunkSize);
	x0 = std::clamp(x0, 0, gw - 1);
	x1 = std::clamp(x1, 0, gw - 1);
	z0 = std::clamp(z0, 0, gh - 1);
	z1 = std::clamp(z1, 0, gh - 1);
	// Each cell contains unique entries; bigItems is disjoint from the grid.
	if (x0 == x1 && z0 == z1) {
		const size_t ci = size_t(x0) * size_t(gh) + size_t(z0);
		out.assign(gridItems.begin() + gridStart[ci], gridItems.begin() + gridStart[ci + 1]);
		out.insert(out.end(), bigItems.begin(), bigItems.end());
		return;
	}
	if (++visitGen == 0) {
		std::fill(visitStamp.begin(), visitStamp.end(), 0);
		visitGen = 1;
	}
	const uint32_t gen = visitGen;
	auto add = [&](uint32_t e) {
		if (e >= visitStamp.size() || visitStamp[e] == gen) return;
		visitStamp[e] = gen;
		out.push_back(e);
	};
	for (int z = z0; z <= z1; ++z)
		for (int x = x0; x <= x1; ++x) {
			const size_t ci = size_t(x) * size_t(gh) + size_t(z);
			for (uint32_t k = gridStart[ci]; k < gridStart[ci + 1]; ++k) add(gridItems[k]);
		}
	for (uint32_t e : bigItems) add(e);
}

void WorldCollisionCache::gatherSegment(const float from[3], const float to[3],
                                        std::vector<uint32_t>& out) const {
	out.clear();
	if (entries.empty()) return;
	const int gw = std::max(1, header.gridW);
	const int gh = std::max(1, header.gridH);
	const float cs = header.chunkSize;
	const float minX = header.gridMinX, minZ = header.gridMinZ;
	const float maxX = minX + float(gw) * cs, maxZ = minZ + float(gh) * cs;
	float dx = to[0] - from[0], dz = to[2] - from[2];
	float t0 = 0.f, t1 = 1.f;
	auto clip = [&](float p, float q) {
		if (p == 0.f) return q >= 0.f;
		const float t = q / p;
		if (p < 0.f) {
			if (t > t1) return false;
			if (t > t0) t0 = t;
		} else {
			if (t < t0) return false;
			if (t < t1) t1 = t;
		}
		return true;
	};
	if (!clip(-dx, from[0] - minX) || !clip(dx, maxX - from[0]) || !clip(-dz, from[2] - minZ) ||
	    !clip(dz, maxZ - from[2]) || t1 < t0)
		return;

	if (++visitGen == 0) {
		std::fill(visitStamp.begin(), visitStamp.end(), 0);
		visitGen = 1;
	}
	const uint32_t gen = visitGen;
	auto add = [&](uint32_t e) {
		if (e >= visitStamp.size() || visitStamp[e] == gen) return;
		visitStamp[e] = gen;
		out.push_back(e);
	};
	for (uint32_t e : bigItems) add(e);

	const float ax = from[0] + dx * t0, az = from[2] + dz * t0;
	const float bx = from[0] + dx * t1, bz = from[2] + dz * t1;
	float u = (ax - minX) / cs, v = (az - minZ) / cs;
	int cx = std::clamp(g3dsFloorI(u), 0, gw - 1);
	int cz = std::clamp(g3dsFloorI(v), 0, gh - 1);
	const float sdx = bx - ax, sdz = bz - az;
	const int stepX = sdx > 0.f ? 1 : (sdx < 0.f ? -1 : 0);
	const int stepZ = sdz > 0.f ? 1 : (sdz < 0.f ? -1 : 0);
	const float INF = std::numeric_limits<float>::infinity();
	const float deltaX = stepX != 0 ? std::fabs(cs / sdx) : INF;
	const float deltaZ = stepZ != 0 ? std::fabs(cs / sdz) : INF;
	auto distToEdgeX = [&](int cell) {
		if (stepX > 0) return (minX + float(cell + 1) * cs - ax) / sdx;
		return (minX + float(cell) * cs - ax) / sdx;
	};
	auto distToEdgeZ = [&](int cell) {
		if (stepZ > 0) return (minZ + float(cell + 1) * cs - az) / sdz;
		return (minZ + float(cell) * cs - az) / sdz;
	};
	float tMaxX = stepX != 0 ? distToEdgeX(cx) : INF;
	float tMaxZ = stepZ != 0 ? distToEdgeZ(cz) : INF;
	// Tiny nudge for rays starting exactly on a grid line.
	if (tMaxX < 0.f) tMaxX = 0.f;
	if (tMaxZ < 0.f) tMaxZ = 0.f;
	for (int guard = 0; guard < gw + gh + 8; ++guard) {
		const size_t ci = size_t(cx) * size_t(gh) + size_t(cz);
		for (uint32_t k = gridStart[ci]; k < gridStart[ci + 1]; ++k) add(gridItems[k]);
		if ((stepX == 0 || tMaxX > 1.f) && (stepZ == 0 || tMaxZ > 1.f)) break;
		if (tMaxX < tMaxZ) {
			if (stepX == 0) break;
			cx += stepX;
			if (cx < 0 || cx >= gw) break;
			tMaxX += deltaX;
		} else {
			if (stepZ == 0) break;
			cz += stepZ;
			if (cz < 0 || cz >= gh) break;
			tMaxZ += deltaZ;
		}
	}
}

void WorldCollisionCache::evictToFit(std::size_t extra, uint32_t keep) const {
	if (states.empty()) return;
	const uint32_t n = uint32_t(states.size());
	while (loadedBytes + extra > budget) {
		Blob* victim = nullptr;
		uint32_t victimIdx = 0;
		// Second-chance clock: hits set ref, the hand clears it on the first
		// pass and evicts on the next. Amortized O(1) per eviction instead of
		// scanning all chunk states for every loaded blob.
		for (uint32_t scanned = 0; scanned < n * 2u; ++scanned) {
			const uint32_t i = clockHand;
			clockHand = (i + 1u == n) ? 0u : (i + 1u);
			if (i == keep || states[i].blob == nullptr) continue;
			if (states[i].ref) {
				states[i].ref = 0;
				continue;
			}
			victim = states[i].blob;
			victimIdx = i;
			break;
		}
		if (victim == nullptr) break;
		const ChunkEntry& e = entries[victimIdx];
		const std::size_t victimBytes = std::size_t(e.size) + sizeof(Blob);
		loadedBytes = loadedBytes >= victimBytes ? loadedBytes - victimBytes : 0;
		++evictions;
		destroyBlob(victim);
		states[victimIdx].blob = nullptr;
		states[victimIdx].ref = 0;
	}
}

WorldCollisionCache::Blob* WorldCollisionCache::loadBlob(uint32_t index) const {
#ifdef __3DS__
	OgProf _p(41);
#endif
	if (index >= states.size()) return nullptr;
	if (states[index].blob != nullptr) {
		states[index].ref = 1;
		++hits;
#ifdef __3DS__
		++gOgColHits;
#endif
		return states[index].blob;
	}
	++misses;
#ifdef __3DS__
	++gOgColMisses;
#endif
	const ChunkEntry& e = entries[index];
	if (e.hasWater && e.hasSolid) ++missMixedCount;
	else if (e.hasWater) ++missWaterOnlyCount;
	else ++missSolidOnlyCount;
	// Account for the blob header object as well as its file data.  Evict
	// before allocating so loading a new chunk does not transiently exceed
	// the cache budget.
	const std::size_t needBytes = std::size_t(e.size) + sizeof(Blob);
	if (needBytes > budget) return nullptr;
	std::size_t extra = needBytes;
#ifdef __3DS__
	// A single post-load tick can visit the whole world before the next
	// frame-level memory check. Evict cold chunks while there is still
	// room for VM, animation and GPU allocations.
	if (linearSpaceFree() < (6u << 20))
		extra += budget - std::min<std::size_t>(budget, 512u << 10);
#endif
	evictToFit(extra, index);
	uint8_t* data = static_cast<uint8_t*>(std::malloc(e.size));
	if (data == nullptr) return nullptr;
	const bool ok = readBlockCached(e.offset, data, e.size);
	if (!ok) {
		std::free(data);
		return nullptr;
	}
	BlobHeader bh {};
	std::memcpy(&bh, data, sizeof(bh));
	if (std::memcmp(bh.magic, kBlobMagic, 4) != 0 || bh.version != kBlobVersion ||
	    bh.posScale <= 0.f || bh.gridCell <= 0.f || bh.vertexCount > 65535 || bh.gridW == 0 || bh.gridH == 0 ||
	    bh.gridW > 128 || bh.gridH > 128 || (bh.flags & (kBlobFlagWater | kBlobFlagSolid)) == 0 || (bh.flags & ~3u) != 0) {
		std::free(data);
		return nullptr;
	}
	const std::size_t posOff = align4(sizeof(BlobHeader));
	const std::size_t idxOff = align4(posOff + size_t(bh.vertexCount) * 3 * sizeof(int16_t));
	const std::size_t matOff = align4(idxOff + size_t(bh.triangleCount) * 3 * sizeof(uint16_t));
	const std::size_t csOff = align4(matOff + size_t(bh.triangleCount) * sizeof(uint16_t));
	const std::size_t ciOff = align4(csOff + size_t(bh.cellStartCount) * sizeof(uint32_t));
	const std::size_t endOff = ciOff + size_t(bh.cellItemCount) * sizeof(uint16_t);
	if (bh.cellStartCount != size_t(bh.gridW) * size_t(bh.gridH) + 1 || endOff > e.size) {
		std::free(data);
		return nullptr;
	}

	Blob* blob = new (std::nothrow) Blob();
	if (blob == nullptr) {
		std::free(data);
		return nullptr;
	}
	blob->data = data;
	blob->hdr = bh;
	blob->positions = reinterpret_cast<const int16_t*>(blob->data + posOff);
	blob->indices = reinterpret_cast<const uint16_t*>(blob->data + idxOff);
	blob->materials = reinterpret_cast<const uint16_t*>(blob->data + matOff);
	blob->cellStart = reinterpret_cast<const uint32_t*>(blob->data + csOff);
	blob->cellItems = reinterpret_cast<const uint16_t*>(blob->data + ciOff);
	float rayMargin = 0.f;
	std::memcpy(&rayMargin, &bh.reserved, sizeof(rayMargin));
	if (!(rayMargin > 0.f) || !std::isfinite(rayMargin) || rayMargin > 1000.f) rayMargin = 0.f;
	blob->rayMargin = rayMargin;
	blob->lastUse = ++useCounter;

	states[index].blob = blob;
	states[index].ref = 1;
	loadedBytes += needBytes;
	return blob;
}

void WorldCollisionCache::releaseLoaded() const {
	for (auto& st : states) {
		if (st.blob != nullptr) {
			destroyBlob(st.blob);
			st.blob = nullptr;
		}
		st.ref = 0;
	}
	loadedBytes = 0;
	clockHand = 0;
}

std::string_view WorldCollisionCache::validateSectorName(std::string_view name) const {
	if (name.empty()) return {};
	for (const auto& m : materials) {
		if (m.nameOffset >= names.size()) continue;
		const char* s = names.data() + m.nameOffset;
		if (*s == '\0') continue;
		if (name == s) return std::string_view(s);
	}
	return {};
}

bool WorldCollisionCache::rayDown(const float from[3], const float to[3], bool water, CollisionHit& out) const {
	out = CollisionHit {};
	if (entries.empty()) return false;
	if (std::fabs(from[0] - to[0]) > 1e-3f || std::fabs(from[2] - to[2]) > 1e-3f)
		return ray(from, to, water, out);

	const float dx = from[0], dz = from[2];
	const float fy = from[1], ty = to[1];
	const bool up = ty > fy;
	const float yLo = up ? fy : ty;
	const float yHi = up ? ty : fy;
	float bestY = up ? std::numeric_limits<float>::infinity() : -std::numeric_limits<float>::infinity();
	float bestN[3] = {0.f, 1.f, 0.f};
	uint16_t bestMat = 0;
	bool found = false;

	std::vector<uint32_t>& cand = scratch;
	gatherBox(dx, dz, dx, dz, cand);
	for (uint32_t ei : cand) {
		const ChunkEntry& e = entries[ei];
		if (dx < e.bbMin[0] || dx > e.bbMax[0] || dz < e.bbMin[2] || dz > e.bbMax[2]) continue;
		if (e.bbMax[1] < yLo || e.bbMin[1] > yHi) continue;
		if (water ? e.hasWater == 0 : e.hasSolid == 0) { ++layerSkips; continue; }
		Blob* b = loadBlob(ei);
		if (b == nullptr) continue;
		if (water ? (b->hdr.flags & kBlobFlagWater) == 0 : (b->hdr.flags & kBlobFlagSolid) == 0) continue;
		const float invSc = 1.f / b->hdr.posScale;
		const float qx = (dx - b->hdr.origin[0]) * invSc;
		const float qz = (dz - b->hdr.origin[2]) * invSc;
		const float invGCell = 1.f / b->hdr.gridCell;
		const int cx = g3dsFloorI((qx - float(b->hdr.gridX0)) * invGCell);
		const int cz = g3dsFloorI((qz - float(b->hdr.gridZ0)) * invGCell);
		if (cx < 0 || cz < 0 || cx >= int(b->hdr.gridW) || cz >= int(b->hdr.gridH)) continue;
		const float o[3] = {b->hdr.origin[0], b->hdr.origin[1], b->hdr.origin[2]};
		const float sc = b->hdr.posScale;
		const float margin = b->rayMargin;
		const bool mixed = (b->hdr.flags & (kBlobFlagWater | kBlobFlagSolid)) == (kBlobFlagWater | kBlobFlagSolid);
		const int qx0i = margin > 0.f ? g3dsFloorI((dx - margin - o[0]) * invSc) - 2 : 0;
		const int qx1i = margin > 0.f ? g3dsCeilI((dx + margin - o[0]) * invSc) + 2 : 0;
		const int qz0i = margin > 0.f ? g3dsFloorI((dz - margin - o[2]) * invSc) - 2 : 0;
		const int qz1i = margin > 0.f ? g3dsCeilI((dz + margin - o[2]) * invSc) + 2 : 0;
		SubGrid* sg = margin > 0.f ? ensureSubGrid(b) : nullptr;
		int c0x = cx, c1x = cx, c0z = cz, c1z = cz, ghLoop = int(b->hdr.gridH);
		const uint32_t* gridStart = b->cellStart;
		const uint16_t* gridItems = b->cellItems;
		if (sg != nullptr) {
			const int f = sg->w / int(b->hdr.gridW);
			const float mq = margin * invSc + 1.f;
			const float invSgCell = 1.f / sg->cell;
			const float loX = (qx - mq - sg->minX) * invSgCell;
			const float hiX = (qx + mq - sg->minX) * invSgCell;
			const float loZ = (qz - mq - sg->minZ) * invSgCell;
			const float hiZ = (qz + mq - sg->minZ) * invSgCell;
			c0x = std::clamp(g3dsFloorI(loX), cx * f, cx * f + f - 1);
			c1x = std::clamp(g3dsFloorI(hiX), cx * f, cx * f + f - 1);
			c0z = std::clamp(g3dsFloorI(loZ), cz * f, cz * f + f - 1);
			c1z = std::clamp(g3dsFloorI(hiZ), cz * f, cz * f + f - 1);
			ghLoop = sg->h;
			gridStart = sg->start;
			gridItems = sg->items;
		}
		for (int gx = c0x; gx <= c1x; ++gx) {
		for (int gz = c0z; gz <= c1z; ++gz) {
		const uint32_t ci = uint32_t(gx) * uint32_t(ghLoop) + uint32_t(gz);
		const uint32_t e0 = gridStart[ci], e1 = gridStart[ci + 1];
		for (uint32_t k = e0; k < e1; ++k) {
			const uint16_t t = gridItems[k];
			if (t >= b->hdr.triangleCount) continue;
			uint16_t mi = 0;
			if (mixed) {
				mi = b->materials[t];
				if (mi >= materials.size()) continue;
				const bool isWater = materials[mi].group == uint32_t(zenkit::MaterialGroup::WATER);
				if (isWater != water) continue;
			}
			const uint16_t i0 = b->indices[t * 3 + 0], i1 = b->indices[t * 3 + 1], i2 = b->indices[t * 3 + 2];
			if (i0 >= b->hdr.vertexCount || i1 >= b->hdr.vertexCount || i2 >= b->hdr.vertexCount) continue;
#ifdef __3DS__
			++gOgColDownTris;
#endif
			const int16_t* p0 = &b->positions[size_t(i0) * 3];
			const int16_t* p1 = &b->positions[size_t(i1) * 3];
			const int16_t* p2 = &b->positions[size_t(i2) * 3];
			if (margin > 0.f) {
				if (std::max(int(p0[0]), std::max(int(p1[0]), int(p2[0]))) < qx0i ||
				    std::min(int(p0[0]), std::min(int(p1[0]), int(p2[0]))) > qx1i) continue;
			}
			const float x0 = o[0] + p0[0] * sc;
			const float x1 = o[0] + p1[0] * sc;
			const float x2 = o[0] + p2[0] * sc;
			if (margin > 0.f &&
			    (std::max(x0, std::max(x1, x2)) < dx - margin || std::min(x0, std::min(x1, x2)) > dx + margin))
				continue;
			const float z0 = o[2] + p0[2] * sc;
			const float z1 = o[2] + p1[2] * sc;
			const float z2 = o[2] + p2[2] * sc;
			if (margin > 0.f) {
				if (std::max(int(p0[2]), std::max(int(p1[2]), int(p2[2]))) < qz0i ||
				    std::min(int(p0[2]), std::min(int(p1[2]), int(p2[2]))) > qz1i) continue;
				if (std::max(z0, std::max(z1, z2)) < dz - margin || std::min(z0, std::min(z1, z2)) > dz + margin)
					continue;
			}
			const float y0 = o[1] + p0[1] * sc;
			const float y1 = o[1] + p1[1] * sc;
			const float y2 = o[1] + p2[1] * sc;
			const float abx = x1 - x0, aby = y1 - y0, abz = z1 - z0;
			const float acx = x2 - x0, acy = y2 - y0, acz = z2 - z0;
			const float D = abx * acz - abz * acx;
			if (std::fabs(D) < 1e-9f) continue;
			const float dxa = dx - x0, dza = dz - z0;
			const float invD = 1.f / D;
			const float w1 = (dxa * acz - acx * dza) * invD;
			const float w2 = (abx * dza - abz * dxa) * invD;
			const float w0 = 1.f - w1 - w2;
			if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
			const float y = w0 * y0 + w1 * y1 + w2 * y2;
			if (y > yHi || y < yLo) continue;
			if (up ? y >= bestY : y <= bestY) continue;
			const float ny = -D;
			if (ny * (fy - y) <= 0.f) continue;
			if (!mixed) {
				mi = b->materials[t];
				if (mi >= materials.size()) continue;
			}
			bestY = y;
			bestN[0] = aby * acz - abz * acy;
			bestN[1] = ny;
			bestN[2] = abx * acy - aby * acx;
			bestMat = mi;
			found = true;
		}
		}
		}
	}
	if (!found) return false;
	const float inv = 1.f / std::sqrt(vdot(bestN, bestN));
	out.hasCol = true;
	out.v[0] = dx; out.v[1] = bestY; out.v[2] = dz;
	out.n[0] = bestN[0] * inv; out.n[1] = bestN[1] * inv; out.n[2] = bestN[2] * inv;
	out.hitFraction = (ty != fy) ? (fy - bestY) / (fy - ty) : 0.f;
	const auto& m = materials[bestMat];
	out.mat = zenkit::MaterialGroup(uint8_t(m.group));
	out.sector = names.data() + std::min<size_t>(m.nameOffset, names.size() - 1);
	out.water = water;
	return true;
}

bool WorldCollisionCache::rayChunkSegment(uint32_t entryIndex, const float from[3], const float to[3], bool water,
                                          CollisionHit& best) const {
	const ChunkEntry& e = entries[entryIndex];
	const float segMin[3] = {std::min(from[0], to[0]), std::min(from[1], to[1]), std::min(from[2], to[2])};
	const float segMax[3] = {std::max(from[0], to[0]), std::max(from[1], to[1]), std::max(from[2], to[2])};
	for (int k = 0; k < 3; ++k)
		if (segMax[k] < e.bbMin[k] || segMin[k] > e.bbMax[k]) return false;
	if (water ? e.hasWater == 0 : e.hasSolid == 0) { ++layerSkips; return false; }
	Blob* b = loadBlob(entryIndex);
	if (b == nullptr) return false;
	if (water ? (b->hdr.flags & kBlobFlagWater) == 0 : (b->hdr.flags & kBlobFlagSolid) == 0) return false;
	const float dir[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
	const float o[3] = {b->hdr.origin[0], b->hdr.origin[1], b->hdr.origin[2]};
	const float sc = b->hdr.posScale;
	const float segMinX = std::min(from[0], to[0]) - 0.01f, segMaxX = std::max(from[0], to[0]) + 0.01f;
	const float segMinY = std::min(from[1], to[1]) - 0.01f, segMaxY = std::max(from[1], to[1]) + 0.01f;
	const float segMinZ = std::min(from[2], to[2]) - 0.01f, segMaxZ = std::max(from[2], to[2]) + 0.01f;
	const bool mixed = (b->hdr.flags & (kBlobFlagWater | kBlobFlagSolid)) == (kBlobFlagWater | kBlobFlagSolid);
	bool hit = false;
	uint32_t tested = 0;
	auto testTri = [&](uint32_t t) {
		++tested;
		uint16_t mi = 0;
		if (mixed) {
			mi = b->materials[t];
			if (mi >= materials.size()) return;
			const bool isWater = materials[mi].group == uint32_t(zenkit::MaterialGroup::WATER);
			if (isWater != water) return;
		}
		const uint16_t i0 = b->indices[t * 3 + 0], i1 = b->indices[t * 3 + 1], i2 = b->indices[t * 3 + 2];
		if (i0 >= b->hdr.vertexCount || i1 >= b->hdr.vertexCount || i2 >= b->hdr.vertexCount) return;
		const int16_t* p0 = &b->positions[size_t(i0) * 3];
		const int16_t* p1 = &b->positions[size_t(i1) * 3];
		const int16_t* p2 = &b->positions[size_t(i2) * 3];
		const float a[3] = {o[0] + p0[0] * sc, o[1] + p0[1] * sc, o[2] + p0[2] * sc};
		const float bb[3] = {o[0] + p1[0] * sc, o[1] + p1[1] * sc, o[2] + p1[2] * sc};
		const float c[3] = {o[0] + p2[0] * sc, o[1] + p2[1] * sc, o[2] + p2[2] * sc};
		if (std::max(a[0], std::max(bb[0], c[0])) < segMinX || std::min(a[0], std::min(bb[0], c[0])) > segMaxX ||
		    std::max(a[1], std::max(bb[1], c[1])) < segMinY || std::min(a[1], std::min(bb[1], c[1])) > segMaxY ||
		    std::max(a[2], std::max(bb[2], c[2])) < segMinZ || std::min(a[2], std::min(bb[2], c[2])) > segMaxZ)
			return;
		float ab[3] = {bb[0] - a[0], bb[1] - a[1], bb[2] - a[2]};
		float ac[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
		float n[3];
		vcross(ab, ac, n);
		const float denom = vdot(n, dir);
		if (denom >= -1e-9f) return;
		const float af[3] = {a[0] - from[0], a[1] - from[1], a[2] - from[2]};
		const float tt = vdot(n, af) / denom;
		if (tt < 0.f || tt > best.hitFraction || tt > 1.f) return;
		const float pt[3] = {from[0] + dir[0] * tt, from[1] + dir[1] * tt, from[2] + dir[2] * tt};
		const float a0[3] = {a[0] - pt[0], a[1] - pt[1], a[2] - pt[2]};
		const float b0[3] = {bb[0] - pt[0], bb[1] - pt[1], bb[2] - pt[2]};
		const float c0[3] = {c[0] - pt[0], c[1] - pt[1], c[2] - pt[2]};
		float cp0[3], cp1[3], cp2[3];
		vcross(a0, b0, cp0); vcross(b0, c0, cp1); vcross(c0, a0, cp2);
		const float nl2 = vdot(n, n);
		const float tol = -1e-4f * nl2;
		if (vdot(cp0, n) < tol || vdot(cp1, n) < tol || vdot(cp2, n) < tol) return;
		if (!mixed) {
			mi = b->materials[t];
			if (mi >= materials.size()) return;
		}
		best.hasCol = true;
		best.v[0] = pt[0]; best.v[1] = pt[1]; best.v[2] = pt[2];
		const float inv = 1.f / std::sqrt(nl2);
		best.n[0] = n[0] * inv; best.n[1] = n[1] * inv; best.n[2] = n[2] * inv;
		best.hitFraction = tt;
		const auto& m = materials[mi];
		best.mat = zenkit::MaterialGroup(uint8_t(m.group));
		best.sector = names.data() + std::min<size_t>(m.nameOffset, names.size() - 1);
		best.water = water;
		hit = true;
	};
	// Walk only the blob cells overlapped by the segment's xz projection instead
	// of testing every triangle of the 40 m chunk.
	SubGrid* sg = ensureSubGrid(b);
#ifdef __3DS__
	if (sg != nullptr) ++gOgColSubUsed;
#endif
	const int gw = sg != nullptr ? sg->w : int(b->hdr.gridW);
	const int gh = sg != nullptr ? sg->h : int(b->hdr.gridH);
	const float cs = sg != nullptr ? sg->cell : b->hdr.gridCell;
	const float minX = sg != nullptr ? sg->minX : float(b->hdr.gridX0);
	const float minZ = sg != nullptr ? sg->minZ : float(b->hdr.gridZ0);
	const uint32_t* gridStart = sg != nullptr ? sg->start : b->cellStart;
	const uint16_t* gridItems = sg != nullptr ? sg->items : b->cellItems;
	const float invSc = 1.f / sc;
	const float invCs = 1.f / cs;
	const float maxX = minX + float(gw) * cs, maxZ = minZ + float(gh) * cs;
	const float qfx = (from[0] - o[0]) * invSc, qfz = (from[2] - o[2]) * invSc;
	const float qtx = (to[0] - o[0]) * invSc, qtz = (to[2] - o[2]) * invSc;
	const float dxq = qtx - qfx, dzq = qtz - qfz;
	float t0 = 0.f, t1 = 1.f;
	auto clip = [&](float p, float q) {
		if (p == 0.f) return q >= 0.f;
		const float t = q / p;
		if (p < 0.f) {
			if (t > t1) return false;
			if (t > t0) t0 = t;
		} else {
			if (t < t0) return false;
			if (t < t1) t1 = t;
		}
		return true;
	};
	if (!clip(-dxq, qfx - minX) || !clip(dxq, maxX - qfx) || !clip(-dzq, qfz - minZ) ||
	    !clip(dzq, maxZ - qfz) || t1 < t0)
		return false;
	const float ax = qfx + dxq * t0, az = qfz + dzq * t0;
	const float bx = qfx + dxq * t1, bz = qfz + dzq * t1;
	int cx = std::clamp(g3dsFloorI((ax - minX) * invCs), 0, gw - 1);
	int cz = std::clamp(g3dsFloorI((az - minZ) * invCs), 0, gh - 1);
	const float sdx = bx - ax, sdz = bz - az;
	const int stepX = sdx > 0.f ? 1 : (sdx < 0.f ? -1 : 0);
	const int stepZ = sdz > 0.f ? 1 : (sdz < 0.f ? -1 : 0);
	const float INF = std::numeric_limits<float>::infinity();
	const float invSdx = stepX != 0 ? 1.f / sdx : INF;
	const float invSdz = stepZ != 0 ? 1.f / sdz : INF;
	const float deltaX = stepX != 0 ? std::fabs(cs * invSdx) : INF;
	const float deltaZ = stepZ != 0 ? std::fabs(cs * invSdz) : INF;
	auto distToEdgeX = [&](int cell) {
		if (stepX > 0) return (minX + float(cell + 1) * cs - ax) * invSdx;
		return (minX + float(cell) * cs - ax) * invSdx;
	};
	auto distToEdgeZ = [&](int cell) {
		if (stepZ > 0) return (minZ + float(cell + 1) * cs - az) * invSdz;
		return (minZ + float(cell) * cs - az) * invSdz;
	};
	float tMaxX = stepX != 0 ? distToEdgeX(cx) : INF;
	float tMaxZ = stepZ != 0 ? distToEdgeZ(cz) : INF;
	if (tMaxX < 0.f) tMaxX = 0.f;
	if (tMaxZ < 0.f) tMaxZ = 0.f;
	for (int guard = 0; guard < gw + gh + 8; ++guard) {
		const size_t ci = size_t(cx) * size_t(gh) + size_t(cz);
		for (uint32_t k = gridStart[ci]; k < gridStart[ci + 1]; ++k) {
			const uint16_t t = gridItems[k];
			if (t < b->hdr.triangleCount) testTri(t);
		}
		if ((stepX == 0 || tMaxX > 1.f) && (stepZ == 0 || tMaxZ > 1.f)) break;
		if (tMaxX < tMaxZ) {
			if (stepX == 0) break;
			cx += stepX;
			if (cx < 0 || cx >= gw) break;
			tMaxX += deltaX;
		} else {
			if (stepZ == 0) break;
			cz += stepZ;
			if (cz < 0 || cz >= gh) break;
			tMaxZ += deltaZ;
		}
	}
#ifdef __3DS__
	gOgColTriTests += tested;
#endif
	return hit;
}

bool WorldCollisionCache::ray(const float from[3], const float to[3], bool water, CollisionHit& out) const {
	out = CollisionHit {};
	if (entries.empty()) return false;
	std::vector<uint32_t>& cand = scratch;
	gatherSegment(from, to, cand);
#ifdef __3DS__
	gOgColCandCount += cand.size();
	++gOgColRayCalls;
#endif
	for (uint32_t ei : cand)
		rayChunkSegment(ei, from, to, water, out);
	return out.hasCol;
}

int WorldCollisionCache::rayCrossings(const float from[3], const float to[3], bool water) const {
	if (entries.empty()) return 0;
	if (from[0] == to[0] && from[1] == to[1] && from[2] == to[2]) return 0;
	const float minX = std::min(from[0], to[0]), maxX = std::max(from[0], to[0]);
	const float minZ = std::min(from[2], to[2]), maxZ = std::max(from[2], to[2]);
	std::vector<uint32_t>& cand = scratch;
	gatherSegment(from, to, cand);
	const float dir[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
	int count = 0;
	for (uint32_t ei : cand) {
		const ChunkEntry& e = entries[ei];
		const float segMin[3] = {minX, std::min(from[1], to[1]), minZ};
		const float segMax[3] = {maxX, std::max(from[1], to[1]), maxZ};
		bool skip = false;
		for (int k = 0; k < 3; ++k) if (segMax[k] < e.bbMin[k] || segMin[k] > e.bbMax[k]) skip = true;
		if (skip) continue;
		if (water ? e.hasWater == 0 : e.hasSolid == 0) { ++layerSkips; continue; }
		Blob* b = loadBlob(ei);
		if (b == nullptr) continue;
		if (water ? (b->hdr.flags & kBlobFlagWater) == 0 : (b->hdr.flags & kBlobFlagSolid) == 0) continue;
		const float o[3] = {b->hdr.origin[0], b->hdr.origin[1], b->hdr.origin[2]};
		const float sc = b->hdr.posScale;
		const bool mixed = (b->hdr.flags & (kBlobFlagWater | kBlobFlagSolid)) == (kBlobFlagWater | kBlobFlagSolid);
		for (uint32_t t = 0; t < b->hdr.triangleCount; ++t) {
			if (mixed) {
				const uint16_t mi = b->materials[t];
				if (mi >= materials.size()) continue;
				const bool isWater = materials[mi].group == uint32_t(zenkit::MaterialGroup::WATER);
				if (isWater != water) continue;
			}
			const uint16_t i0 = b->indices[t * 3 + 0], i1 = b->indices[t * 3 + 1], i2 = b->indices[t * 3 + 2];
			if (i0 >= b->hdr.vertexCount || i1 >= b->hdr.vertexCount || i2 >= b->hdr.vertexCount) continue;
			const int16_t* p0 = &b->positions[size_t(i0) * 3];
			const int16_t* p1 = &b->positions[size_t(i1) * 3];
			const int16_t* p2 = &b->positions[size_t(i2) * 3];
			const float a[3] = {o[0] + p0[0] * sc, o[1] + p0[1] * sc, o[2] + p0[2] * sc};
			const float bb[3] = {o[0] + p1[0] * sc, o[1] + p1[1] * sc, o[2] + p1[2] * sc};
			const float c[3] = {o[0] + p2[0] * sc, o[1] + p2[1] * sc, o[2] + p2[2] * sc};
			float ab[3] = {bb[0] - a[0], bb[1] - a[1], bb[2] - a[2]};
			float ac[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
			float n[3];
			vcross(ab, ac, n);
			const float denom = vdot(n, dir);
			if (denom >= -1e-9f) continue;
			const float af[3] = {a[0] - from[0], a[1] - from[1], a[2] - from[2]};
			const float tt = vdot(n, af) / denom;
			if (tt < 0.f || tt > 1.f) continue;
			const float pt[3] = {from[0] + dir[0] * tt, from[1] + dir[1] * tt, from[2] + dir[2] * tt};
			const float a0[3] = {a[0] - pt[0], a[1] - pt[1], a[2] - pt[2]};
			const float b0[3] = {bb[0] - pt[0], bb[1] - pt[1], bb[2] - pt[2]};
			const float c0[3] = {c[0] - pt[0], c[1] - pt[1], c[2] - pt[2]};
			float cp0[3], cp1[3], cp2[3];
			vcross(a0, b0, cp0); vcross(b0, c0, cp1); vcross(c0, a0, cp2);
			const float nl2 = vdot(n, n);
			const float tol = -1e-4f * nl2;
			if (vdot(cp0, n) < tol || vdot(cp1, n) < tol || vdot(cp2, n) < tol) continue;
			++count;
		}
	}
	return count;
}

bool WorldCollisionCache::capsule(float cx, float cy, float cz, float R, float halfH, float outN[3]) const {
#ifdef __3DS__
	OgProf _p(40);
	++gOgColCapsuleCalls;
#endif
	if (entries.empty()) return false;
	const float lo = cy - halfH, hi = cy + halfH;
	std::vector<uint32_t>& cand = scratch;
	gatherBox(cx - R, cz - R, cx + R, cz + R, cand);
#ifdef __3DS__
	gOgColCapCand += cand.size();
#endif
	for (uint32_t ei : cand) {
		const ChunkEntry& e = entries[ei];
		if (e.bbMax[0] < cx - R || e.bbMin[0] > cx + R || e.bbMax[2] < cz - R || e.bbMin[2] > cz + R ||
		    e.bbMax[1] < lo - R || e.bbMin[1] > hi + R)
			continue;
		if (e.hasSolid == 0) { ++layerSkips; continue; }
		Blob* b = loadBlob(ei);
		if (b == nullptr) continue;
		if ((b->hdr.flags & kBlobFlagSolid) == 0) continue;
#ifdef __3DS__
		++gOgColCapBlobs;
#endif
		const float o[3] = {b->hdr.origin[0], b->hdr.origin[1], b->hdr.origin[2]};
		const float sc = b->hdr.posScale;
		const float bx = cx - R, bX = cx + R;
		const float bz = cz - R, bZ = cz + R;
		const float by = lo - R, bY = hi + R;
		const bool mixed = (b->hdr.flags & (kBlobFlagWater | kBlobFlagSolid)) == (kBlobFlagWater | kBlobFlagSolid);
		// Conservative quantized bounds reject distant triangles with integer
		// comparisons before converting vertices to world floats.
		const float invSc = 1.f / sc;
		const int qx0i = g3dsFloorI((bx - o[0]) * invSc) - 2;
		const int qx1i = g3dsCeilI((bX - o[0]) * invSc) + 2;
		const int qz0i = g3dsFloorI((bz - o[2]) * invSc) - 2;
		const int qz1i = g3dsCeilI((bZ - o[2]) * invSc) + 2;
		const int qy0i = g3dsFloorI((by - o[1]) * invSc) - 2;
		const int qy1i = g3dsCeilI((bY - o[1]) * invSc) + 2;
		const float qminX = (bx - o[0]) * invSc, qmaxX = (bX - o[0]) * invSc;
		const float qminZ = (bz - o[2]) * invSc, qmaxZ = (bZ - o[2]) * invSc;
		SubGrid* sg = ensureSubGrid(b);
		const int gw = sg != nullptr ? sg->w : int(b->hdr.gridW);
		const int gh = sg != nullptr ? sg->h : int(b->hdr.gridH);
		const float cell = sg != nullptr ? sg->cell : b->hdr.gridCell;
		const float invCell = 1.f / cell;
		const float gx0 = sg != nullptr ? sg->minX : float(b->hdr.gridX0);
		const float gz0 = sg != nullptr ? sg->minZ : float(b->hdr.gridZ0);
		const uint32_t* gridStart = sg != nullptr ? sg->start : b->cellStart;
		const uint16_t* gridItems = sg != nullptr ? sg->items : b->cellItems;
		int c0x = g3dsFloorI((qminX - gx0) * invCell);
		int c1x = g3dsFloorI((qmaxX - gx0) * invCell);
		int c0z = g3dsFloorI((qminZ - gz0) * invCell);
		int c1z = g3dsFloorI((qmaxZ - gz0) * invCell);
		c0x = std::clamp(c0x, 0, gw - 1);
		c1x = std::clamp(c1x, 0, gw - 1);
		c0z = std::clamp(c0z, 0, gh - 1);
		c1z = std::clamp(c1z, 0, gh - 1);
		for (int gx = c0x; gx <= c1x; ++gx) {
			for (int gz = c0z; gz <= c1z; ++gz) {
				const uint32_t ci = uint32_t(gx) * uint32_t(gh) + uint32_t(gz);
				const uint32_t e0 = gridStart[ci], e1 = gridStart[ci + 1];
				for (uint32_t k = e0; k < e1; ++k) {
					const uint16_t t = gridItems[k];
					if (t >= b->hdr.triangleCount) continue;
#ifdef __3DS__
					++gOgColCapLoop;
#endif
					if (mixed) {
						const uint16_t mi = b->materials[t];
						if (mi >= materials.size()) continue;
						if (materials[mi].group == uint32_t(zenkit::MaterialGroup::WATER)) continue;
					}
					const uint16_t i0 = b->indices[t * 3 + 0], i1 = b->indices[t * 3 + 1], i2 = b->indices[t * 3 + 2];
					if (i0 >= b->hdr.vertexCount || i1 >= b->hdr.vertexCount || i2 >= b->hdr.vertexCount) continue;
					const int16_t* p0 = &b->positions[size_t(i0) * 3];
					const int16_t* p1 = &b->positions[size_t(i1) * 3];
					const int16_t* p2 = &b->positions[size_t(i2) * 3];
					if (std::max(int(p0[0]), std::max(int(p1[0]), int(p2[0]))) < qx0i ||
					    std::min(int(p0[0]), std::min(int(p1[0]), int(p2[0]))) > qx1i) continue;
					if (std::max(int(p0[2]), std::max(int(p1[2]), int(p2[2]))) < qz0i ||
					    std::min(int(p0[2]), std::min(int(p1[2]), int(p2[2]))) > qz1i) continue;
					if (std::max(int(p0[1]), std::max(int(p1[1]), int(p2[1]))) < qy0i ||
					    std::min(int(p0[1]), std::min(int(p1[1]), int(p2[1]))) > qy1i) continue;
					const float x0 = o[0] + p0[0] * sc;
					const float x1 = o[0] + p1[0] * sc;
					const float x2 = o[0] + p2[0] * sc;
					const float maxx = std::max(x0, std::max(x1, x2));
					const float minx = std::min(x0, std::min(x1, x2));
					if (maxx < bx || minx > bX) continue;
					const float z0 = o[2] + p0[2] * sc;
					const float z1 = o[2] + p1[2] * sc;
					const float z2 = o[2] + p2[2] * sc;
					const float maxz = std::max(z0, std::max(z1, z2));
					const float minz = std::min(z0, std::min(z1, z2));
					if (maxz < bz || minz > bZ) continue;
					const float y0 = o[1] + p0[1] * sc;
					const float y1 = o[1] + p1[1] * sc;
					const float y2 = o[1] + p2[1] * sc;
					const float maxy = std::max(y0, std::max(y1, y2));
					const float miny = std::min(y0, std::min(y1, y2));
					if (maxy < by || miny > bY) continue;
					const float a[3] = {x0, y0, z0};
					const float bb[3] = {x1, y1, z1};
					const float c[3] = {x2, y2, z2};
#ifdef __3DS__
					++gOgColCapTris;
#endif
					if (capsuleTri(cx, cy, cz, lo, hi, R, a, bb, c, outN)) return true;
				}
			}
		}
	}
	return false;
}

bool WorldCollisionCache::waterSurface(float x, float y, float z, float stepHeight, float& outY) const {
	if (entries.empty() || !hasWater()) return false;
	std::vector<uint32_t>& cand = scratch;
	gatherBox(x, z, x, z, cand);
	const float sy = y - stepHeight;
	const float ty = y + 20000.f;
	bool found = false;
	float bestY = 1e30f;
	for (uint32_t ei : cand) {
		const ChunkEntry& e = entries[ei];
		if (!e.hasWater) { ++layerSkips; continue; }
		if (x < e.bbMin[0] || x > e.bbMax[0] || z < e.bbMin[2] || z > e.bbMax[2]) continue;
		if (e.bbMax[1] < sy || e.bbMin[1] > ty) continue;
		Blob* b = loadBlob(ei);
		if (b == nullptr || (b->hdr.flags & kBlobFlagWater) == 0) continue;
		const float o[3] = {b->hdr.origin[0], b->hdr.origin[1], b->hdr.origin[2]};
		const float sc = b->hdr.posScale;
		const float qx = (x - o[0]) / sc, qz = (z - o[2]) / sc;
		const int cx = g3dsFloorI((qx - float(b->hdr.gridX0)) / b->hdr.gridCell);
		const int cz = g3dsFloorI((qz - float(b->hdr.gridZ0)) / b->hdr.gridCell);
		if (cx < 0 || cz < 0 || cx >= int(b->hdr.gridW) || cz >= int(b->hdr.gridH)) continue;
		const float margin = b->rayMargin;
		const bool mixed = (b->hdr.flags & (kBlobFlagWater | kBlobFlagSolid)) == (kBlobFlagWater | kBlobFlagSolid);
		const float invSc = 1.f / sc;
		const int qx0i = margin > 0.f ? g3dsFloorI((x - margin - o[0]) * invSc) - 2 : 0;
		const int qx1i = margin > 0.f ? g3dsCeilI((x + margin - o[0]) * invSc) + 2 : 0;
		const int qz0i = margin > 0.f ? g3dsFloorI((z - margin - o[2]) * invSc) - 2 : 0;
		const int qz1i = margin > 0.f ? g3dsCeilI((z + margin - o[2]) * invSc) + 2 : 0;
		SubGrid* sg = margin > 0.f ? ensureSubGrid(b) : nullptr;
		int c0x = cx, c1x = cx, c0z = cz, c1z = cz, ghLoop = int(b->hdr.gridH);
		const uint32_t* gridStart = b->cellStart;
		const uint16_t* gridItems = b->cellItems;
		if (sg != nullptr) {
			const int f = sg->w / int(b->hdr.gridW);
			const float mq = margin / sc + 1.f;
			c0x = std::clamp(g3dsFloorI((qx - mq - sg->minX) / sg->cell), cx * f, cx * f + f - 1);
			c1x = std::clamp(g3dsFloorI((qx + mq - sg->minX) / sg->cell), cx * f, cx * f + f - 1);
			c0z = std::clamp(g3dsFloorI((qz - mq - sg->minZ) / sg->cell), cz * f, cz * f + f - 1);
			c1z = std::clamp(g3dsFloorI((qz + mq - sg->minZ) / sg->cell), cz * f, cz * f + f - 1);
			ghLoop = sg->h;
			gridStart = sg->start;
			gridItems = sg->items;
		}
		for (int gx = c0x; gx <= c1x; ++gx) {
		for (int gz = c0z; gz <= c1z; ++gz) {
		const uint32_t ci = uint32_t(gx) * uint32_t(ghLoop) + uint32_t(gz);
		const uint32_t e0 = gridStart[ci], e1 = gridStart[ci + 1];
		for (uint32_t k = e0; k < e1; ++k) {
			const uint16_t t = gridItems[k];
			if (t >= b->hdr.triangleCount) continue;
			if (mixed) {
				const uint16_t mi = b->materials[t];
				if (mi >= materials.size()) continue;
				if (materials[mi].group != uint32_t(zenkit::MaterialGroup::WATER)) continue;
			}
			const uint16_t i0 = b->indices[t * 3 + 0], i1 = b->indices[t * 3 + 1], i2 = b->indices[t * 3 + 2];
			if (i0 >= b->hdr.vertexCount || i1 >= b->hdr.vertexCount || i2 >= b->hdr.vertexCount) continue;
			const int16_t* p0 = &b->positions[size_t(i0) * 3];
			const int16_t* p1 = &b->positions[size_t(i1) * 3];
			const int16_t* p2 = &b->positions[size_t(i2) * 3];
			if (margin > 0.f) {
				if (std::max(int(p0[0]), std::max(int(p1[0]), int(p2[0]))) < qx0i ||
				    std::min(int(p0[0]), std::min(int(p1[0]), int(p2[0]))) > qx1i) continue;
				if (std::max(int(p0[2]), std::max(int(p1[2]), int(p2[2]))) < qz0i ||
				    std::min(int(p0[2]), std::min(int(p1[2]), int(p2[2]))) > qz1i) continue;
			}
			const float x0 = o[0] + p0[0] * sc;
			const float x1 = o[0] + p1[0] * sc;
			const float x2 = o[0] + p2[0] * sc;
			if (margin > 0.f &&
			    (std::max(x0, std::max(x1, x2)) < x - margin || std::min(x0, std::min(x1, x2)) > x + margin))
				continue;
			const float z0 = o[2] + p0[2] * sc;
			const float z1 = o[2] + p1[2] * sc;
			const float z2 = o[2] + p2[2] * sc;
			if (margin > 0.f &&
			    (std::max(z0, std::max(z1, z2)) < z - margin || std::min(z0, std::min(z1, z2)) > z + margin))
				continue;
			const float y0 = o[1] + p0[1] * sc;
			const float y1 = o[1] + p1[1] * sc;
			const float y2 = o[1] + p2[1] * sc;
			const float ymin = std::min(y0, std::min(y1, y2));
			const float ymax = std::max(y0, std::max(y1, y2));
			if (ymin > ty || ymax < sy) continue;
			const float abx = x1 - x0, abz = z1 - z0;
			const float acx = x2 - x0, acz = z2 - z0;
			const float D = abx * acz - abz * acx;
			if (std::fabs(D) < 1e-9f) continue;
			const float dxa = x - x0, dza = z - z0;
			const float invD = 1.f / D;
			const float w1 = (dxa * acz - acx * dza) * invD;
			const float w2 = (abx * dza - abz * dxa) * invD;
			const float w0 = 1.f - w1 - w2;
			if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
			const float wy = w0 * y0 + w1 * y1 + w2 * y2;
			if (wy < sy || wy > ty || wy >= bestY) continue;
			if ((-D) * (sy - wy) <= 0.f) continue;
			bestY = wy;
			found = true;
		}
		}
		}
	}
	if (!found) return false;
	outY = bestY;
	return true;
}

} // namespace PortEngine
