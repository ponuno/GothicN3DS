#include "og_vob_collision.h"
#include "og_collision.h"
#ifdef __3DS__
#include <3ds.h>
#include "sys.h"
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <unordered_map>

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

#ifndef __3DS__
#include "resources.h"

#include <zenkit/Model.hh>
#include <zenkit/ModelHierarchy.hh>
#include <zenkit/ModelMesh.hh>
#include <zenkit/ModelScript.hh>
#include <zenkit/MorphMesh.hh>
#include <zenkit/MultiResolutionMesh.hh>
#include <zenkit/Vfs.hh>
#include <zenkit/vobs/VirtualObject.hh>

#endif

namespace PortEngine {

namespace {
constexpr char kMagic[4] = {'G', '3', 'V', 'C'};
constexpr char kKindMagic[4] = {'G', '3', 'V', 'K'};
constexpr uint32_t kVersion = 1;
constexpr uint32_t kKindVersion = 1;
inline std::size_t align4(std::size_t n) { return (n + 3u) & ~std::size_t(3u); }

inline float vdot3(const float* a, const float* b) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
inline void vcross3(const float* a, const float* b, float* out) {
	out[0] = a[1] * b[2] - a[2] * b[1];
	out[1] = a[2] * b[0] - a[0] * b[2];
	out[2] = a[0] * b[1] - a[1] * b[0];
}
inline float clamp01f(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }

void closestPointTri(const float p[3], const float a[3], const float b[3], const float c[3], float out[3]) {
	const float ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
	const float ac[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
	const float ap[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]};
	const float d1 = vdot3(ab, ap), d2 = vdot3(ac, ap);
	if (d1 <= 0.f && d2 <= 0.f) {
		out[0] = a[0]; out[1] = a[1]; out[2] = a[2];
		return;
	}
	const float bp[3] = {p[0] - b[0], p[1] - b[1], p[2] - b[2]};
	const float d3 = vdot3(ab, bp), d4 = vdot3(ac, bp);
	if (d3 >= 0.f && d4 <= d3) {
		out[0] = b[0]; out[1] = b[1]; out[2] = b[2];
		return;
	}
	const float vc = d1 * d4 - d3 * d2;
	if (vc <= 0.f && d1 >= 0.f && d3 <= 0.f) {
		const float v = d1 / (d1 - d3);
		out[0] = a[0] + ab[0] * v; out[1] = a[1] + ab[1] * v; out[2] = a[2] + ab[2] * v;
		return;
	}
	const float cp[3] = {p[0] - c[0], p[1] - c[1], p[2] - c[2]};
	const float d5 = vdot3(ab, cp), d6 = vdot3(ac, cp);
	if (d6 >= 0.f && d5 <= d6) {
		out[0] = c[0]; out[1] = c[1]; out[2] = c[2];
		return;
	}
	const float vb = d5 * d2 - d1 * d6;
	if (vb <= 0.f && d2 >= 0.f && d6 <= 0.f) {
		const float w = d2 / (d2 - d6);
		out[0] = a[0] + ac[0] * w; out[1] = a[1] + ac[1] * w; out[2] = a[2] + ac[2] * w;
		return;
	}
	const float va = d3 * d6 - d5 * d4;
	if (va <= 0.f && (d4 - d3) >= 0.f && (d5 - d6) >= 0.f) {
		const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
		out[0] = b[0] + (c[0] - b[0]) * w;
		out[1] = b[1] + (c[1] - b[1]) * w;
		out[2] = b[2] + (c[2] - b[2]) * w;
		return;
	}
	const float denom = 1.f / (va + vb + vc);
	const float v = vb * denom, w = vc * denom;
	out[0] = a[0] + ab[0] * v + ac[0] * w;
	out[1] = a[1] + ab[1] * v + ac[1] * w;
	out[2] = a[2] + ab[2] * v + ac[2] * w;
}

void closestSegSeg(const float p1[3], const float q1[3], const float p2[3], const float q2[3],
                   float c1[3], float c2[3]) {
	const float d1[3] = {q1[0] - p1[0], q1[1] - p1[1], q1[2] - p1[2]};
	const float d2[3] = {q2[0] - p2[0], q2[1] - p2[1], q2[2] - p2[2]};
	const float r[3] = {p1[0] - p2[0], p1[1] - p2[1], p1[2] - p2[2]};
	const float a = vdot3(d1, d1), e = vdot3(d2, d2), f = vdot3(d2, r);
	float s = 0.f, t = 0.f;
	if (a > 1e-10f && e > 1e-10f) {
		const float c = vdot3(d1, r), b = vdot3(d1, d2);
		const float denom = a * e - b * b;
		s = denom > 1e-10f ? clamp01f((b * f - c * e) / denom) : 0.f;
		t = (b * s + f) / e;
		if (t < 0.f) {
			t = 0.f;
			s = clamp01f(-c / a);
		} else if (t > 1.f) {
			t = 1.f;
			s = clamp01f((b - c) / a);
		}
	} else if (a > 1e-10f) {
		s = clamp01f(-vdot3(d1, r) / a);
	} else if (e > 1e-10f) {
		t = clamp01f(f / e);
	}
	for (int k = 0; k < 3; ++k) {
		c1[k] = p1[k] + d1[k] * s;
		c2[k] = p2[k] + d2[k] * t;
	}
}

bool pointInTri(const float p[3], const float a[3], const float b[3], const float c[3], const float n[3]) {
	const float a0[3] = {a[0] - p[0], a[1] - p[1], a[2] - p[2]};
	const float b0[3] = {b[0] - p[0], b[1] - p[1], b[2] - p[2]};
	const float c0[3] = {c[0] - p[0], c[1] - p[1], c[2] - p[2]};
	float cp0[3], cp1[3], cp2[3];
	vcross3(a0, b0, cp0); vcross3(b0, c0, cp1); vcross3(c0, a0, cp2);
	const float nl2 = vdot3(n, n);
	const float tol = -1e-4f * nl2;
	return vdot3(cp0, n) >= tol && vdot3(cp1, n) >= tol && vdot3(cp2, n) >= tol;
}

bool capsuleSegTri(const float A[3], const float B[3], float R, const float a[3], const float b[3], const float c[3],
                   float out[3]) {
	float ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
	float ac[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
	float n[3];
	vcross3(ab, ac, n);
	const float nl2 = vdot3(n, n);
	if (nl2 < 1e-12f) return false;
	const float dAu = n[0] * (A[0] - a[0]) + n[1] * (A[1] - a[1]) + n[2] * (A[2] - a[2]);
	const float dBu = n[0] * (B[0] - a[0]) + n[1] * (B[1] - a[1]) + n[2] * (B[2] - a[2]);
	const float r2n = R * R * nl2;
	if ((dAu > 0.f && dBu > 0.f && dAu * dAu > r2n && dBu * dBu > r2n) ||
	    (dAu < 0.f && dBu < 0.f && dAu * dAu > r2n && dBu * dBu > r2n))
		return false;
	const float invn = 1.f / std::sqrt(nl2);
	n[0] *= invn; n[1] *= invn; n[2] *= invn;
	const float dA = dAu * invn;
	const float dB = dBu * invn;
	// Segment crossing the interior of the triangle.
	const float sd[3] = {B[0] - A[0], B[1] - A[1], B[2] - A[2]};
	const float dn = vdot3(n, sd);
	if (std::fabs(dn) > 1e-8f) {
		const float t = -dA / dn;
		if (t >= 0.f && t <= 1.f) {
			const float p[3] = {A[0] + sd[0] * t, A[1] + sd[1] * t, A[2] + sd[2] * t};
			if (pointInTri(p, a, b, c, n)) {
				const float sg = dA >= 0.f ? 1.f : -1.f;
				out[0] = n[0] * sg; out[1] = n[1] * sg; out[2] = n[2] * sg;
				return true;
			}
		}
	}
	float best = R * R;
	float bx = 0.f, by = 0.f, bz = 0.f;
	bool has = false;
	auto consider = [&](const float sp[3], const float tp[3]) {
		const float dx = sp[0] - tp[0], dy = sp[1] - tp[1], dz = sp[2] - tp[2];
		const float d2 = dx * dx + dy * dy + dz * dz;
		if (d2 < best) {
			best = d2; bx = dx; by = dy; bz = dz; has = true;
		}
	};
	float q[3];
	closestPointTri(A, a, b, c, q); consider(A, q);
	closestPointTri(B, a, b, c, q); consider(B, q);
	float sp[3], tp[3];
	closestSegSeg(A, B, a, b, sp, tp); consider(sp, tp);
	closestSegSeg(A, B, b, c, sp, tp); consider(sp, tp);
	closestSegSeg(A, B, c, a, sp, tp); consider(sp, tp);
	if (!has) return false;
	const float len = std::sqrt(best);
	if (len > 1e-5f) {
		out[0] = bx / len; out[1] = by / len; out[2] = bz / len;
	} else {
		const float s = n[0] * (A[0] - a[0]) + n[1] * (A[1] - a[1]) + n[2] * (A[2] - a[2]);
		const float sg = s >= 0.f ? 1.f : -1.f;
		out[0] = n[0] * sg; out[1] = n[1] * sg; out[2] = n[2] * sg;
	}
	return true;
}
} // namespace

#ifndef __3DS__
namespace {

using VobHeader = StaticVobCollision::Header;
using VobKindEntry = StaticVobCollision::KindEntry;
using VobInstance = StaticVobCollision::Instance;
using VobKindBlobHeader = StaticVobCollision::KindBlobHeader;

struct M34 {
	float m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
	void point(const float in[3], float out[3]) const {
		for (int r = 0; r < 3; ++r) out[r] = m[r][0] * in[0] + m[r][1] * in[1] + m[r][2] * in[2] + m[r][3];
	}
};
M34 mul34(const M34& a, const M34& b) {
	M34 o;
	for (int r = 0; r < 3; ++r) {
		for (int c = 0; c < 4; ++c) o.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c] + a.m[r][2] * b.m[2][c];
		o.m[r][3] += a.m[r][3];
	}
	return o;
}
M34 fromZen(const zenkit::Mat4& z) {
	M34 o;
	for (int c = 0; c < 4; ++c) {
		o.m[0][c] = z.columns[c].x;
		o.m[1][c] = z.columns[c].y;
		o.m[2][c] = z.columns[c].z;
	}
	return o;
}

std::string upperStr(std::string s) {
	for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
	return s;
}
std::string extensionOf(const std::string& name) {
	const size_t dot = name.rfind('.');
	return dot == std::string::npos ? std::string() : upperStr(name.substr(dot + 1));
}
std::string stripExt(std::string name) {
	const size_t dot = name.rfind('.');
	if (dot != std::string::npos) name.resize(dot);
	return name;
}

template <class T>
bool loadZenFile(const zenkit::Vfs& vfs, const std::string& name, T& out) {
	const zenkit::VfsNode* node = vfs.find(name);
	if (node == nullptr) return false;
	auto rd = node->open_read();
	out.load(rd.get());
	return true;
}

struct LocalTri {
	float p[3][3];
	uint8_t group;
};
struct LocalCollision {
	std::vector<LocalTri> tris;
};

void appendMrmCollision(LocalCollision& out, const zenkit::MultiResolutionMesh& mrm, const M34& xf,
                        const float* skinnedPos = nullptr, size_t skinnedCount = 0) {
	for (const zenkit::SubMesh& sub : mrm.sub_meshes) {
		if (sub.mat.disable_collision) continue;
		if (sub.mat.group == zenkit::MaterialGroup::WATER) continue;
		const uint8_t group = uint8_t(sub.mat.group);
		for (const zenkit::MeshTriangle& tri : sub.triangles) {
			LocalTri t {};
			t.group = group;
			bool ok = true;
			for (int k = 0; k < 3 && ok; ++k) {
				ok = tri.wedges[k] < sub.wedges.size();
				if (!ok) break;
				const zenkit::MeshWedge& w = sub.wedges[tri.wedges[k]];
				float p[3];
				if (skinnedPos != nullptr) {
					ok = size_t(w.index) < skinnedCount;
					if (!ok) break;
					p[0] = skinnedPos[size_t(w.index) * 3 + 0];
					p[1] = skinnedPos[size_t(w.index) * 3 + 1];
					p[2] = skinnedPos[size_t(w.index) * 3 + 2];
				} else {
					ok = w.index < mrm.positions.size();
					if (!ok) break;
					p[0] = mrm.positions[w.index].x;
					p[1] = mrm.positions[w.index].y;
					p[2] = mrm.positions[w.index].z;
				}
				xf.point(p, t.p[k]);
			}
			if (ok) out.tris.push_back(t);
		}
	}
}

std::vector<M34> restPose(const zenkit::ModelHierarchy& h, float base[3]) {
	const size_t n = h.nodes.size();
	std::vector<M34> local(n), world(n);
	std::vector<char> done(n, 0);
	base[0] = base[1] = base[2] = 0;
	bool haveRoot = false;
	for (size_t i = 0; i < n; ++i) {
		local[i] = fromZen(h.nodes[i].transform);
		if (h.nodes[i].parent_index >= 0 && size_t(h.nodes[i].parent_index) < n) continue;
		local[i].m[0][3] += h.root_translation.x;
		local[i].m[1][3] += h.root_translation.y;
		local[i].m[2][3] += h.root_translation.z;
		if (!haveRoot) {
			for (int a = 0; a < 3; ++a) base[a] = -local[i].m[a][3];
			haveRoot = true;
		}
	}
	for (size_t pass = 0; pass < n; ++pass) {
		bool progress = false;
		for (size_t i = 0; i < n; ++i) {
			if (done[i]) continue;
			const int parent = h.nodes[i].parent_index;
			if (parent < 0 || size_t(parent) >= n) {
				world[i] = local[i];
				for (int a = 0; a < 3; ++a) world[i].m[a][3] += base[a];
			} else if (done[size_t(parent)]) {
				world[i] = mul34(world[size_t(parent)], local[i]);
			} else {
				continue;
			}
			done[i] = 1;
			progress = true;
		}
		if (!progress) break;
	}
	return world;
}

void appendModelCollision(LocalCollision& out, const zenkit::ModelHierarchy* hierarchy, const zenkit::ModelMesh& mesh) {
	std::vector<M34> pose;
	float base[3] = {0, 0, 0};
	if (hierarchy != nullptr) pose = restPose(*hierarchy, base);
	for (const auto& kv : mesh.attachments) {
		M34 xf;
		if (hierarchy != nullptr) {
			for (size_t i = 0; i < hierarchy->nodes.size(); ++i)
				if (upperStr(hierarchy->nodes[i].name) == upperStr(kv.first)) {
					xf = pose[i];
					break;
				}
		}
		appendMrmCollision(out, kv.second, xf);
	}
	for (const zenkit::SoftSkinMesh& skin : mesh.meshes) {
		const size_t n = skin.mesh.positions.size();
		std::vector<float> positions(n * 3, 0.f);
		for (size_t i = 0; i < n; ++i) {
			float sum[3] = {0, 0, 0}, total = 0.f;
			if (i < skin.weights.size()) {
				for (const zenkit::SoftSkinWeightEntry& w : skin.weights[i]) {
					if (size_t(w.node_index) >= pose.size()) continue;
					const float lp[3] = {w.position.x, w.position.y, w.position.z};
					float wp[3];
					pose[w.node_index].point(lp, wp);
					for (int a = 0; a < 3; ++a) sum[a] += wp[a] * w.weight;
					total += w.weight;
				}
			}
			if (total > 1e-6f) {
				for (int a = 0; a < 3; ++a) positions[i * 3 + a] = sum[a] / total;
			} else {
				positions[i * 3 + 0] = skin.mesh.positions[i].x + base[0];
				positions[i * 3 + 1] = skin.mesh.positions[i].y + base[1];
				positions[i * 3 + 2] = skin.mesh.positions[i].z + base[2];
			}
		}
		appendMrmCollision(out, skin.mesh, M34 {}, positions.data(), n);
	}
}

bool loadVisualCollision(const zenkit::Vfs& vfs, const std::string& rawName, LocalCollision& out) {
	const std::string ext = extensionOf(upperStr(rawName));
	const std::string base = stripExt(upperStr(rawName));
	try {
		if (ext == "3DS") {
			zenkit::MultiResolutionMesh mrm;
			if (!loadZenFile(vfs, base + ".MRM", mrm)) return false;
			appendMrmCollision(out, mrm, M34 {});
		} else if (ext == "MMS" || ext == "MMB") {
			zenkit::MorphMesh morph;
			if (!loadZenFile(vfs, base + ".MMB", morph)) return false;
			appendMrmCollision(out, morph.mesh, M34 {});
		} else if (ext == "MDS" || ext == "ASC" || ext == "MDL" || ext == "MDM") {
			struct Candidate { std::string mesh, tree, model; };
			std::vector<Candidate> candidates;
			if (ext == "ASC" || ext == "MDL") {
				candidates.push_back({"", "", base});
				candidates.push_back({base, base, ""});
			} else if (ext != "MDS") {
				candidates.push_back({base, base, ""});
				candidates.push_back({"", "", base});
			}
			if (ext == "MDS" || ext == "ASC") {
				zenkit::ModelScript script;
				bool have = false;
				try {
					have = loadZenFile(vfs, base + ".MSB", script) || loadZenFile(vfs, base + ".MDS", script);
				} catch (...) {
					have = false;
				}
				if (have && !script.skeleton.name.empty()) {
					const std::string skel = stripExt(upperStr(script.skeleton.name));
					if (!script.skeleton.disable_mesh) {
						candidates.push_back({skel, skel, ""});
						candidates.push_back({"", "", skel});
					} else {
						const std::string tree = vfs.find(base + ".MDH") ? base : skel;
						for (const std::string& m : script.meshes) candidates.push_back({stripExt(upperStr(m)), tree, ""});
						candidates.push_back({"", "", base});
						candidates.push_back({base, base, ""});
						candidates.push_back({skel, skel, ""});
						candidates.push_back({"", "", skel});
					}
				}
			}
			candidates.push_back({base, base, ""});
			candidates.push_back({"", "", base});
			bool loaded = false;
			for (const Candidate& c : candidates) {
				zenkit::ModelHierarchy hierarchy;
				zenkit::ModelMesh mesh;
				zenkit::Model model;
				if (!c.model.empty()) {
					if (!loadZenFile(vfs, c.model + ".MDL", model)) continue;
					appendModelCollision(out, &model.hierarchy, model.mesh);
					loaded = true;
					break;
				}
				if (!loadZenFile(vfs, c.mesh + ".MDM", mesh)) continue;
				bool haveHierarchy = loadZenFile(vfs, c.tree + ".MDH", hierarchy);
				if (!haveHierarchy && loadZenFile(vfs, c.tree + ".MDL", model)) {
					hierarchy = model.hierarchy;
					haveHierarchy = true;
				}
				appendModelCollision(out, haveHierarchy ? &hierarchy : nullptr, mesh);
				loaded = true;
				break;
			}
			if (!loaded) return false;
		} else {
			return false;
		}
	} catch (...) {
		return false;
	}
	return !out.tris.empty();
}

struct PackedKind {
	VobKindEntry entry {};
	std::vector<uint8_t> blob;
};

bool writeAll(FILE* f, const void* p, std::size_t n) {
	return n == 0 || std::fwrite(p, 1, n, f) == n;
}

void quantizeKind(const LocalCollision& src, PackedKind& out) {
	float mn[3] = {1e30f, 1e30f, 1e30f};
	float mx[3] = {-1e30f, -1e30f, -1e30f};
	for (const LocalTri& t : src.tris)
		for (int k = 0; k < 3; ++k)
			for (int c = 0; c < 3; ++c) {
				mn[c] = std::min(mn[c], t.p[k][c]);
				mx[c] = std::max(mx[c], t.p[k][c]);
			}
	double step = 0.25;
	double origin[3] = {0, 0, 0};
	for (;;) {
		for (int c = 0; c < 3; ++c) origin[c] = std::round(((double(mn[c]) + double(mx[c])) * 0.5) / step) * step;
		double maxAbs = 0.0;
		for (const LocalTri& t : src.tris)
			for (int k = 0; k < 3; ++k)
				for (int c = 0; c < 3; ++c) maxAbs = std::max(maxAbs, std::fabs(double(t.p[k][c]) - origin[c]));
		if (maxAbs <= 32760.0 * step) break;
		step *= 2.0;
	}
	const float posScale = float(step);
	const float originF[3] = {float(origin[0]), float(origin[1]), float(origin[2])};

	std::vector<int16_t> partVerts;
	std::vector<uint16_t> partIdx;
	std::vector<uint8_t> partGroup;
	std::unordered_map<uint64_t, uint16_t> vmap;
	vmap.reserve(src.tris.size() * 3 + 1);
	int mnX = 32767, mnZ = 32767, mxX = -32768, mxZ = -32768;
	for (const LocalTri& t : src.tris) {
		uint16_t idx[3];
		for (int k = 0; k < 3; ++k) {
			int16_t q[3];
			for (int c = 0; c < 3; ++c) {
				const long v = std::lround((double(t.p[k][c]) - origin[c]) / step);
				q[c] = int16_t(std::clamp<long>(v, -32767, 32767));
			}
			const uint64_t key = (uint64_t(uint16_t(q[0])) << 32) | (uint64_t(uint16_t(q[1])) << 16) |
			                     uint64_t(uint16_t(q[2]));
			auto it = vmap.find(key);
			if (it == vmap.end()) {
				if (vmap.size() >= 65530) return;
				const uint16_t id = uint16_t(vmap.size());
				vmap.emplace(key, id);
				partVerts.push_back(q[0]);
				partVerts.push_back(q[1]);
				partVerts.push_back(q[2]);
				idx[k] = id;
				mnX = std::min(mnX, int(q[0])); mxX = std::max(mxX, int(q[0]));
				mnZ = std::min(mnZ, int(q[2])); mxZ = std::max(mxZ, int(q[2]));
			} else {
				idx[k] = it->second;
			}
		}
		partIdx.push_back(idx[0]);
		partIdx.push_back(idx[1]);
		partIdx.push_back(idx[2]);
		partGroup.push_back(t.group);
	}
	const uint32_t vc = uint32_t(partVerts.size() / 3);
	const uint32_t tc = uint32_t(partIdx.size() / 3);
	float cellSize = std::max(250.0f / posScale, 1.0f);
	const int spanX = mxX - mnX, spanZ = mxZ - mnZ;
	int gw = std::clamp(int(float(spanX) / cellSize) + 1, 1, 48);
	int gh = std::clamp(int(float(spanZ) / cellSize) + 1, 1, 48);
	cellSize = std::max(std::max(float(spanX + 1) / float(gw), float(spanZ + 1) / float(gh)), cellSize);
	const uint32_t gridCells = uint32_t(gw) * uint32_t(gh);
	std::vector<uint32_t> cellStart(gridCells + 1, 0);
	auto cellRange = [&](uint32_t t, int& x0, int& x1, int& z0, int& z1) {
		int tmnx = 32767, tmxx = -32768, tmnz = 32767, tmxz = -32768;
		for (int k = 0; k < 3; ++k) {
			const uint16_t vi = partIdx[size_t(t) * 3 + size_t(k)];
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
	for (uint32_t t = 0; t < tc; ++t) {
		int x0, x1, z0, z1;
		cellRange(t, x0, x1, z0, z1);
		for (int z = z0; z <= z1; ++z)
			for (int x = x0; x <= x1; ++x) {
				const uint32_t ci = uint32_t(x) * uint32_t(gh) + uint32_t(z);
				cellItems[fill[ci]++] = uint16_t(t);
			}
	}

	const std::size_t posOff = align4(sizeof(VobKindBlobHeader));
	const std::size_t idxOff = align4(posOff + size_t(vc) * 3 * sizeof(int16_t));
	const std::size_t grpOff = align4(idxOff + size_t(tc) * 3 * sizeof(uint16_t));
	const std::size_t csOff = align4(grpOff + size_t(tc) * sizeof(uint8_t));
	const std::size_t ciOff = align4(csOff + size_t(cellStart.size()) * sizeof(uint32_t));
	const std::size_t blobSize = ciOff + size_t(cellItems.size()) * sizeof(uint16_t);
	out.blob.assign(blobSize, 0);
	VobKindBlobHeader h {};
	std::memcpy(h.magic, kKindMagic, 4);
	h.version = kKindVersion;
	for (int c = 0; c < 3; ++c) h.origin[c] = originF[c];
	h.posScale = posScale;
	h.gridCell = cellSize;
	h.gridX0 = mnX;
	h.gridZ0 = mnZ;
	h.vertexCount = vc;
	h.triangleCount = tc;
	h.gridW = uint16_t(gw);
	h.gridH = uint16_t(gh);
	h.cellStartCount = uint32_t(cellStart.size());
	h.cellItemCount = uint32_t(cellItems.size());
	std::memcpy(out.blob.data(), &h, sizeof(h));
	if (vc) std::memcpy(out.blob.data() + posOff, partVerts.data(), size_t(vc) * 3 * sizeof(int16_t));
	if (tc) {
		std::memcpy(out.blob.data() + idxOff, partIdx.data(), size_t(tc) * 3 * sizeof(uint16_t));
		std::memcpy(out.blob.data() + grpOff, partGroup.data(), size_t(tc) * sizeof(uint8_t));
	}
	std::memcpy(out.blob.data() + csOff, cellStart.data(), cellStart.size() * sizeof(uint32_t));
	if (!cellItems.empty()) std::memcpy(out.blob.data() + ciOff, cellItems.data(), cellItems.size() * sizeof(uint16_t));
	for (int c = 0; c < 3; ++c) {
		out.entry.bbMin[c] = mn[c];
		out.entry.bbMax[c] = mx[c];
		out.entry.origin[c] = originF[c];
	}
	out.entry.posScale = posScale;
	out.entry.vertexCount = vc;
	out.entry.triangleCount = tc;
	out.entry.blobSize = uint32_t(out.blob.size());
}

} // namespace

bool bakeStaticVobCollision(const std::vector<std::shared_ptr<zenkit::VirtualObject>>& roots,
                            const char* outPath, VobCollisionBakeStats* statsOut, std::string* error) {
	if (statsOut) *statsOut = VobCollisionBakeStats {};
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	if (outPath == nullptr || *outPath == '\0') return fail("empty output path");
	const zenkit::Vfs& vfs = Resources::vdfsIndex();

	std::unordered_map<std::string, LocalCollision> meshCache;
	std::unordered_map<std::string, int32_t> nameToKind;
	std::vector<std::string> kindNames;
	std::vector<LocalCollision> kindMeshes;
	std::vector<VobInstance> instances;
	std::vector<StaticVobCollision::DynRecord> dynRecords;

	auto addInstance = [&](const zenkit::VirtualObject& vob, const std::string& name, bool dynamic) {
		auto mit = meshCache.find(name);
		if (mit == meshCache.end()) {
			LocalCollision lm;
			if (!loadVisualCollision(vfs, name, lm)) lm.tris.clear();
			mit = meshCache.emplace(name, std::move(lm)).first;
		}
		if (mit->second.tris.empty()) return;
		int32_t kindId = -1;
		auto kit = nameToKind.find(name);
		if (kit == nameToKind.end()) {
			kindId = int32_t(kindNames.size());
			kindNames.push_back(name);
			kindMeshes.push_back(mit->second);
			nameToKind.emplace(name, kindId);
		} else {
			kindId = kit->second;
		}
		const zenkit::Vec3* c = vob.rotation.columns;
		VobInstance inst {};
		inst.m[0][0] = c[0].x; inst.m[0][1] = c[1].x; inst.m[0][2] = c[2].x; inst.m[0][3] = vob.position.x;
		inst.m[1][0] = c[0].y; inst.m[1][1] = c[1].y; inst.m[1][2] = c[2].y; inst.m[1][3] = vob.position.y;
		inst.m[2][0] = c[0].z; inst.m[2][1] = c[1].z; inst.m[2][2] = c[2].z; inst.m[2][3] = vob.position.z;
		const LocalCollision& lm = kindMeshes[size_t(kindId)];
		float lmn[3] = {1e30f, 1e30f, 1e30f}, lmx[3] = {-1e30f, -1e30f, -1e30f};
		for (const LocalTri& t : lm.tris)
			for (int k = 0; k < 3; ++k)
				for (int q = 0; q < 3; ++q) {
					lmn[q] = std::min(lmn[q], t.p[k][q]);
					lmx[q] = std::max(lmx[q], t.p[k][q]);
				}
		for (int q = 0; q < 3; ++q) {
			inst.bbMin[q] = 1e30f;
			inst.bbMax[q] = -1e30f;
		}
		for (int mask = 0; mask < 8; ++mask) {
			const float lp[3] = {(mask & 1) ? lmx[0] : lmn[0], (mask & 2) ? lmx[1] : lmn[1], (mask & 4) ? lmx[2] : lmn[2]};
			float wp[3];
			for (int r = 0; r < 3; ++r)
				wp[r] = inst.m[r][0] * lp[0] + inst.m[r][1] * lp[1] + inst.m[r][2] * lp[2] + inst.m[r][3];
			for (int q = 0; q < 3; ++q) {
				inst.bbMin[q] = std::min(inst.bbMin[q], wp[q]);
				inst.bbMax[q] = std::max(inst.bbMax[q], wp[q]);
			}
		}
		inst.kind = uint32_t(kindId);
		if (dynamic) {
			StaticVobCollision::DynRecord rec {};
			rec.vobId = vob.id;
			rec.inst = inst;
			dynRecords.push_back(rec);
		} else {
			instances.push_back(inst);
		}
	};

	auto walk = [&](const auto& self, const zenkit::VirtualObject& vob) -> void {
		for (const auto& ch : vob.children) if (ch) self(self, *ch);
		const bool mover = vob.type == zenkit::VirtualObjectType::zCMover;
		const bool door  = vob.type == zenkit::VirtualObjectType::oCMobDoor;
		if (mover || door) {
			if (!vob.show_visual || !vob.visual || vob.visual->name.empty()) return;
			if (door ? !vob.cd_dynamic : !(vob.cd_dynamic || vob.cd_static)) return;
			const std::string name = upperStr(vob.visual->name);
			const std::string ext = extensionOf(name);
			if (ext == "PFX" || ext == "TGA") return;
			addInstance(vob, name, true);
			return;
			}
		if (!vob.cd_dynamic || !vob.show_visual || !vob.visual || vob.visual->name.empty()) return;
		if (vob.type == zenkit::VirtualObjectType::zCVobLevelCompo || vob.type == zenkit::VirtualObjectType::oCItem ||
		    vob.type == zenkit::VirtualObjectType::oCNpc)
			return;
		const std::string name = upperStr(vob.visual->name);
		const std::string ext = extensionOf(name);
		if (ext == "PFX" || ext == "TGA") return;
		addInstance(vob, name, false);
	};
	for (const auto& r : roots) if (r) walk(walk, *r);

	if (instances.empty() && dynRecords.empty()) return fail("no VOB collision instances");
	if (kindNames.size() > 65535 || kindNames.size() > 0xFFFFFFu) return fail("too many VOB collision kinds");

	std::vector<PackedKind> packed(kindMeshes.size());
	uint32_t totalVerts = 0, totalTris = 0;
	for (size_t i = 0; i < kindMeshes.size(); ++i) {
		quantizeKind(kindMeshes[i], packed[i]);
		if (packed[i].entry.triangleCount == 0 || packed[i].blob.empty())
			return fail("failed to pack VOB collision kind " + kindNames[i]);
		totalVerts += packed[i].entry.vertexCount;
		totalTris += packed[i].entry.triangleCount;
	}

	float bbMin[3] = {1e30f, 1e30f, 1e30f}, bbMax[3] = {-1e30f, -1e30f, -1e30f};
	for (const VobInstance& inst : instances)
		for (int q = 0; q < 3; ++q) {
			bbMin[q] = std::min(bbMin[q], inst.bbMin[q]);
			bbMax[q] = std::max(bbMax[q], inst.bbMax[q]);
		}
	for (const auto& rec : dynRecords)
		for (int q = 0; q < 3; ++q) {
			bbMin[q] = std::min(bbMin[q], rec.inst.bbMin[q]);
			bbMax[q] = std::max(bbMax[q], rec.inst.bbMax[q]);
		}
	float gridCell = 2000.0f;
	int gw = 1, gh = 1;
	for (;;) {
		gw = std::max(1, g3dsFloorI((bbMax[0] - bbMin[0]) / gridCell) + 1);
		gh = std::max(1, g3dsFloorI((bbMax[2] - bbMin[2]) / gridCell) + 1);
		if (int64_t(gw) * int64_t(gh) <= 120000 || gridCell >= 32000.f) break;
		gridCell *= 2.f;
	}
	if (gw > 1024 || gh > 1024) return fail("VOB spatial grid too large");
	std::vector<uint32_t> counts(size_t(gw) * size_t(gh), 0);
	auto cellRange = [&](const VobInstance& inst, int& x0, int& x1, int& z0, int& z1) {
		x0 = std::clamp(g3dsFloorI((inst.bbMin[0] - bbMin[0]) / gridCell), 0, gw - 1);
		x1 = std::clamp(g3dsFloorI((inst.bbMax[0] - bbMin[0]) / gridCell), 0, gw - 1);
		z0 = std::clamp(g3dsFloorI((inst.bbMin[2] - bbMin[2]) / gridCell), 0, gh - 1);
		z1 = std::clamp(g3dsFloorI((inst.bbMax[2] - bbMin[2]) / gridCell), 0, gh - 1);
	};
	for (const VobInstance& inst : instances) {
		int x0, x1, z0, z1;
		cellRange(inst, x0, x1, z0, z1);
		for (int z = z0; z <= z1; ++z)
			for (int x = x0; x <= x1; ++x) ++counts[size_t(x) * size_t(gh) + size_t(z)];
	}
	std::vector<uint32_t> gridStart(counts.size() + 1, 0);
	for (size_t i = 0; i < counts.size(); ++i) gridStart[i + 1] = gridStart[i] + counts[i];
	std::vector<uint32_t> gridItems(gridStart.back());
	std::vector<uint32_t> fill(gridStart.begin(), gridStart.end() - 1);
	for (uint32_t i = 0; i < instances.size(); ++i) {
		int x0, x1, z0, z1;
		cellRange(instances[i], x0, x1, z0, z1);
		for (int z = z0; z <= z1; ++z)
			for (int x = x0; x <= x1; ++x) {
				const size_t ci = size_t(x) * size_t(gh) + size_t(z);
				gridItems[fill[ci]++] = i;
			}
	}

	const uint64_t kindDirOff = sizeof(VobHeader);
	const uint64_t instOff = kindDirOff + uint64_t(packed.size()) * sizeof(VobKindEntry);
	const uint64_t gridStartOff = instOff + uint64_t(instances.size()) * sizeof(VobInstance);
	const uint64_t gridItemsOff = align4(size_t(gridStartOff + gridStart.size() * sizeof(uint32_t)));
	const uint64_t blobsOff = align4(size_t(gridItemsOff + gridItems.size() * sizeof(uint32_t)));
	uint64_t cursor = blobsOff;
	std::vector<VobKindEntry> kindEntries(packed.size());
	for (size_t i = 0; i < packed.size(); ++i) {
		cursor = align4(size_t(cursor));
		if (cursor > 0x7FFFFFFFull) return fail("VOB collision sidecar too large");
		kindEntries[i] = packed[i].entry;
		kindEntries[i].blobOffset = uint32_t(cursor);
		kindEntries[i].blobSize = uint32_t(packed[i].blob.size());
		cursor += packed[i].blob.size();
	}
	const uint64_t dynOff = align4(size_t(cursor));
	const uint64_t dynEnd = dynOff + uint64_t(dynRecords.size()) * sizeof(StaticVobCollision::DynRecord);
	if (dynEnd > 0x7FFFFFFFull) return fail("VOB collision sidecar too large");

	FILE* f = std::fopen(outPath, "wb");
	if (f == nullptr) return fail(std::string("cannot create ") + outPath);
	VobHeader h {};
	std::memcpy(h.magic, kMagic, 4);
	h.version = kVersion;
	for (int q = 0; q < 3; ++q) {
		h.bbMin[q] = bbMin[q];
		h.bbMax[q] = bbMax[q];
	}
	h.kindCount = uint32_t(packed.size());
	h.instanceCount = uint32_t(instances.size());
	h.gridMinX = bbMin[0];
	h.gridMinZ = bbMin[2];
	h.gridCell = gridCell;
	h.gridW = int32_t(gw);
	h.gridH = int32_t(gh);
	h.gridItemCount = uint32_t(gridItems.size());
	h.reserved[0] = dynRecords.empty() ? 0u : uint32_t(dynOff);
	h.reserved[1] = uint32_t(dynRecords.size());
	bool ok = true;
	ok = ok && writeAll(f, &h, sizeof(h));
	if (ok) ok = writeAll(f, kindEntries.data(), kindEntries.size() * sizeof(VobKindEntry));
	if (ok) ok = writeAll(f, instances.data(), instances.size() * sizeof(VobInstance));
	if (ok) ok = writeAll(f, gridStart.data(), gridStart.size() * sizeof(uint32_t));
	uint64_t written = gridStartOff + gridStart.size() * sizeof(uint32_t);
	if (ok) {
		const uint64_t pad = gridItemsOff - written;
		uint8_t z[4] = {0, 0, 0, 0};
		if (pad) ok = writeAll(f, z, size_t(pad));
		written = gridItemsOff;
	}
	if (ok) ok = writeAll(f, gridItems.data(), gridItems.size() * sizeof(uint32_t));
	if (ok) {
		written = gridItemsOff + gridItems.size() * sizeof(uint32_t);
		const uint64_t pad = blobsOff - written;
		uint8_t z[4] = {0, 0, 0, 0};
		if (pad) ok = writeAll(f, z, size_t(pad));
		written = blobsOff;
	}
	for (size_t i = 0; ok && i < packed.size(); ++i) {
		const uint64_t pad = uint64_t(kindEntries[i].blobOffset) - written;
		if (pad) {
			uint8_t z[4] = {0, 0, 0, 0};
			ok = writeAll(f, z, size_t(pad));
			written += pad;
		}
		if (!ok) break;
		ok = writeAll(f, packed[i].blob.data(), packed[i].blob.size());
		written += packed[i].blob.size();
	}
	if (ok && !dynRecords.empty()) {
		const uint64_t pad = dynOff - written;
		if (pad) {
			uint8_t z[4] = {0, 0, 0, 0};
			ok = writeAll(f, z, size_t(pad));
		}
		if (ok) ok = writeAll(f, dynRecords.data(), dynRecords.size() * sizeof(StaticVobCollision::DynRecord));
		written = dynEnd;
	}
	if (std::fclose(f) != 0) ok = false;
	if (!ok) return fail("failed to write VOB collision sidecar");
	if (statsOut) {
		statsOut->kinds = uint32_t(packed.size());
		statsOut->instances = uint32_t(instances.size());
		statsOut->triangles = totalTris;
		statsOut->vertices = totalVerts;
		statsOut->bytes = written;
	}
	std::fprintf(stderr, "vob collision bake: ok=1 kinds=%zu instances=%zu dynamic=%zu tris=%u verts=%u grid=%dx%d items=%zu bytes=%llu\n",
	             packed.size(), instances.size(), dynRecords.size(), totalTris, totalVerts, gw, gh, gridItems.size(),
	             (unsigned long long)written);
	std::fflush(stderr);
	return true;
}
#endif

StaticVobCollision::StaticVobCollision() = default;
StaticVobCollision::~StaticVobCollision() { close(); }

bool StaticVobCollision::readAt(uint32_t offset, void* dst, std::size_t size) const {
	if (file == nullptr) return false;
	if (std::fseek(file, long(offset), SEEK_SET) != 0) return false;
	return size == 0 || std::fread(dst, 1, size, file) == size;
}

#ifdef __3DS__
extern "C" uint64_t gOgVobSubBuilt = 0;
extern "C" uint64_t gOgVobSubUsed = 0;
extern "C" uint64_t gOgVobSubBytes = 0;
extern "C" uint64_t gOgKindTriTests = 0;
extern "C" uint64_t gOgVobCand = 0;
extern "C" uint64_t gOgVobInst = 0;
extern "C" double gOgVobQGatherMs = 0;
extern "C" double gOgVobQStaticMs = 0;
extern "C" double gOgVobQDynMs = 0;
extern "C" double gOgVobQRebuildMs = 0;
extern "C" double gOgVobQLoopMs = 0;
extern "C" double gOgVobQKindMs = 0;
extern "C" uint64_t gOgVobQCalls = 0;
extern "C" uint64_t gOgVobQRebuilds = 0;
extern "C" uint64_t gOgVobQCells = 0;
#endif
namespace {
size_t gKindSubGridBytes = 0;
uint32_t gKindSubClock = 0;
constexpr size_t kKindSubGridCap = 256u << 10;
}

void StaticVobCollision::freeKindSubGrid(const LoadedKind& kind) const {
	if (kind.sub == nullptr) return;
	gKindSubGridBytes = gKindSubGridBytes >= kind.sub->bytes ? gKindSubGridBytes - kind.sub->bytes : 0;
#ifdef __3DS__
	gOgVobSubBytes = gKindSubGridBytes;
#endif
	std::free(kind.sub->start);
	std::free(kind.sub->items);
	delete kind.sub;
	kind.sub = nullptr;
}

StaticVobCollision::KindSubGrid* StaticVobCollision::ensureKindSubGrid(const LoadedKind& kind) const {
	if (kind.sub != nullptr) {
		kind.subLastUse = ++gKindSubClock;
		return kind.sub;
		}
	if (kind.subQueries & 0x80000000u) return nullptr;
	if (++kind.subQueries < 3) return nullptr;
	const KindBlobHeader& h = kind.hdr;
	if (h.triangleCount < 48 || h.gridW == 0 || h.gridH == 0) return nullptr;
	const uint64_t baseCells = uint64_t(h.gridW) * uint64_t(h.gridH);
	if (uint64_t(h.triangleCount) <= 4ull * baseCells) return nullptr;
	int f = 1;
	for (int cand = 2; cand <= 32; cand *= 2) {
		const uint64_t sw = uint64_t(h.gridW) * uint64_t(cand);
		const uint64_t sh = uint64_t(h.gridH) * uint64_t(cand);
		if (sw * sh > 16384ull) break;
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
	const uint16_t* idx = kind.indices;
	const int16_t* pos = kind.positions;
	const uint32_t tc = h.triangleCount;
	const uint32_t vc = h.vertexCount;
	auto triRange = [&](uint32_t t, int& x0, int& x1, int& z0, int& z1) -> bool {
		const uint16_t i0 = idx[size_t(t) * 3 + 0], i1 = idx[size_t(t) * 3 + 1], i2 = idx[size_t(t) * 3 + 2];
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
	if (gKindSubGridBytes + bytes > kKindSubGridCap) {
		kind.subQueries = 0x80000000u;
		std::free(start);
		return nullptr;
		}
	uint16_t* items = static_cast<uint16_t*>(std::malloc(size_t(total) * sizeof(uint16_t)));
	if (items == nullptr) { kind.subQueries = 0x80000000u; std::free(start); return nullptr; }
	std::vector<uint32_t> fill(start, start + cells);
	for (uint32_t t = 0; t < tc; ++t) {
		int x0, x1, z0, z1;
		if (!triRange(t, x0, x1, z0, z1)) continue;
		for (int z = z0; z <= z1; ++z)
			for (int x = x0; x <= x1; ++x) {
				const size_t ci = size_t(x) * size_t(sh) + size_t(z);
				items[fill[ci]++] = uint16_t(t);
			}
	}
	KindSubGrid* sg = new (std::nothrow) KindSubGrid();
	if (sg == nullptr) { kind.subQueries = 0x80000000u; std::free(start); std::free(items); return nullptr; }
	sg->minX = float(minX);
	sg->minZ = float(minZ);
	sg->cell = scell;
	sg->w = sw;
	sg->h = sh;
	sg->start = start;
	sg->items = items;
	sg->bytes = bytes;
	kind.sub = sg;
	kind.subLastUse = ++gKindSubClock;
	gKindSubGridBytes += bytes;
#ifdef __3DS__
	gOgVobSubBytes = gKindSubGridBytes;
	++gOgVobSubBuilt;
#endif
	return sg;
}

bool StaticVobCollision::instanceInverse(uint32_t ii, const Instance& inst, bool isDyn,
                                         float inv[3][3], float invT[3], float* invScale) const {
	auto calcScale = [&]() -> float {
		const float c0 = inst.m[0][0] * inst.m[0][0] + inst.m[1][0] * inst.m[1][0] + inst.m[2][0] * inst.m[2][0];
		const float c1 = inst.m[0][1] * inst.m[0][1] + inst.m[1][1] * inst.m[1][1] + inst.m[2][1] * inst.m[2][1];
		const float c2 = inst.m[0][2] * inst.m[0][2] + inst.m[1][2] * inst.m[1][2] + inst.m[2][2] * inst.m[2][2];
		const float maxC = std::max(c0, std::max(c1, c2));
		return maxC > 1e-12f ? 1.f / std::sqrt(maxC) : 0.f;
		};
	if(isDyn) {
		if(!transformInverse(inst, inv, invT))
			return false;
		if(invScale != nullptr)
			*invScale = calcScale();
		return true;
		}
	auto& ce = invCache[(ii * 2654435761u) >> 22];
	if(ce.idx == ii) {
		std::memcpy(inv, ce.inv, sizeof(ce.inv));
		std::memcpy(invT, ce.invT, sizeof(ce.invT));
		if(invScale != nullptr) {
			if(!(ce.invScale > 0.f))
				ce.invScale = calcScale();
			*invScale = ce.invScale;
			}
		return true;
		}
	if(!transformInverse(inst, inv, invT))
		return false;
	ce.idx = ii;
	std::memcpy(ce.inv, inv, sizeof(ce.inv));
	std::memcpy(ce.invT, invT, sizeof(ce.invT));
	ce.invScale = invScale != nullptr ? calcScale() : 0.f;
	if(invScale != nullptr)
		*invScale = ce.invScale;
	return true;
}

void StaticVobCollision::close() {
	for(auto& ce : invCache) ce.idx = 0xFFFFFFFFu;
	for (auto& k : loaded) {
		freeKindSubGrid(k);
		std::free(k.data);
		k.data = nullptr;
	}
	loaded.clear();
	visitStamp.clear();
	scratch.clear();
	kinds.clear();
	instances.clear();
	dynRecords.clear();
	dynLookup.clear();
	dynRanges.clear();
	dynMoved.clear();
	dynMovedFlag.clear();
	dynCounts.clear();
	dynFill.clear();
	dynGridStart.clear();
	dynGridItems.clear();
	dynVisitStamp.clear();
	gridStart.clear();
	gridItems.clear();
	header = Header {};
	instancesCount = kindsCount = 0;
	loadedBytes = useCounter = 0;
	hits = misses = reads = bytesRead = evictions = 0;
	visitGen = 0;
	fileSize = 0;
	if (file != nullptr) {
		std::fclose(file);
		file = nullptr;
	}
}

bool StaticVobCollision::open(const char* path, std::string* error) {
	close();
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		close();
		return false;
	};
	if (path == nullptr || *path == '\0') return fail("empty VOB collision path");
	file = std::fopen(path, "rb");
	if (file == nullptr) return fail(std::string("cannot open VOB collision ") + path);
	std::setvbuf(file, nullptr, _IOFBF, 32u * 1024u);
	if (std::fseek(file, 0, SEEK_END) == 0) {
		const long sz = std::ftell(file);
		if (sz > 0) fileSize = uint64_t(sz);
	}
	std::fseek(file, 0, SEEK_SET);
	if (!readAt(0, &header, sizeof(header))) return fail("truncated VOB collision header");
	if (std::memcmp(header.magic, kMagic, 4) != 0 || header.version != kVersion)
		return fail("bad VOB collision header");
	if (header.kindCount == 0 || header.kindCount > 65535 || header.instanceCount == 0 ||
	    header.instanceCount > 200000 || header.gridW <= 0 || header.gridH <= 0 ||
	    header.gridW > 1024 || header.gridH > 1024 || !(header.gridCell > 0.f))
		return fail("invalid VOB collision dimensions");
	const uint64_t kindDirOff = sizeof(Header);
	const uint64_t instOff = kindDirOff + uint64_t(header.kindCount) * sizeof(KindEntry);
	const uint64_t gridStartOff = instOff + uint64_t(header.instanceCount) * sizeof(Instance);
	const uint64_t gridStartCount = uint64_t(header.gridW) * uint64_t(header.gridH) + 1;
	const uint64_t gridItemsOff = align4(size_t(gridStartOff + gridStartCount * sizeof(uint32_t)));
	const uint64_t gridItemsEnd = gridItemsOff + uint64_t(header.gridItemCount) * sizeof(uint32_t);
	if (gridItemsEnd > 0x7FFFFFFFull || (fileSize != 0 && gridItemsEnd > fileSize))
		return fail("truncated VOB collision index");
	kinds.resize(header.kindCount);
	instances.resize(header.instanceCount);
	gridStart.resize(size_t(gridStartCount));
	gridItems.resize(header.gridItemCount);
	if (!readAt(uint32_t(kindDirOff), kinds.data(), kinds.size() * sizeof(KindEntry)))
		return fail("truncated VOB collision kinds");
	if (!readAt(uint32_t(instOff), instances.data(), instances.size() * sizeof(Instance)))
		return fail("truncated VOB collision instances");
	if (!readAt(uint32_t(gridStartOff), gridStart.data(), gridStart.size() * sizeof(uint32_t)))
		return fail("truncated VOB collision grid");
	if (header.gridItemCount && !readAt(uint32_t(gridItemsOff), gridItems.data(), gridItems.size() * sizeof(uint32_t)))
		return fail("truncated VOB collision grid items");
	for (const auto& k : kinds) {
		if (k.posScale <= 0.f || k.triangleCount == 0 || k.vertexCount == 0 ||
		    k.blobSize < sizeof(KindBlobHeader) || k.blobOffset >= 0x7FFFFFFFu ||
		    uint64_t(k.blobOffset) + k.blobSize > 0x7FFFFFFFull ||
		    (fileSize != 0 && uint64_t(k.blobOffset) + k.blobSize > fileSize))
			return fail("invalid VOB collision kind extent");
	}
	for (const auto& inst : instances) {
		if (inst.kind >= kinds.size()) return fail("invalid VOB collision instance kind");
		for (int q = 0; q < 3; ++q)
			if (!std::isfinite(inst.m[q][0]) || !std::isfinite(inst.m[q][1]) || !std::isfinite(inst.m[q][2]) ||
			    !std::isfinite(inst.m[q][3]) || !std::isfinite(inst.bbMin[q]) || !std::isfinite(inst.bbMax[q]))
				return fail("non-finite VOB collision instance");
	}
	for (uint32_t i = 1; i < gridStart.size(); ++i)
		if (gridStart[i] < gridStart[i - 1] || gridStart[i] > header.gridItemCount)
			return fail("invalid VOB collision grid offsets");
	for (uint32_t v : gridItems)
		if (v >= instances.size()) return fail("invalid VOB collision grid item");
	// Runtime broadphase: 10 m cells instead of the file's 20 m.  The file
	// grid remains compact on disk, while queries touch far fewer instances
	// around the ship and in dense towns.
	{
		const float runtimeCell = 1000.f;
		const int rgw = std::max(1, g3dsFloorI((header.bbMax[0] - header.gridMinX) / runtimeCell) + 1);
		const int rgh = std::max(1, g3dsFloorI((header.bbMax[2] - header.gridMinZ) / runtimeCell) + 1);
		if (rgw > 0 && rgh > 0 && rgw <= 2048 && rgh <= 2048) {
			const size_t rcells = size_t(rgw) * size_t(rgh);
			std::vector<uint32_t> rcount(rcells, 0);
			auto cellRange = [&](const Instance& inst, int& x0, int& x1, int& z0, int& z1) {
				x0 = std::clamp(g3dsFloorI((inst.bbMin[0] - header.gridMinX) / runtimeCell), 0, rgw - 1);
				x1 = std::clamp(g3dsFloorI((inst.bbMax[0] - header.gridMinX) / runtimeCell), 0, rgw - 1);
				z0 = std::clamp(g3dsFloorI((inst.bbMin[2] - header.gridMinZ) / runtimeCell), 0, rgh - 1);
				z1 = std::clamp(g3dsFloorI((inst.bbMax[2] - header.gridMinZ) / runtimeCell), 0, rgh - 1);
			};
			for (const auto& inst : instances) {
				int x0, x1, z0, z1;
				cellRange(inst, x0, x1, z0, z1);
				for (int z = z0; z <= z1; ++z)
					for (int x = x0; x <= x1; ++x) ++rcount[size_t(x) * size_t(rgh) + size_t(z)];
			}
			std::vector<uint32_t> rstart(rcells + 1, 0);
			for (size_t i = 0; i < rcells; ++i) rstart[i + 1] = rstart[i] + rcount[i];
			std::vector<uint32_t> ritems(rstart[rcells]);
			std::vector<uint32_t> rfill(rstart.begin(), rstart.end() - 1);
			for (uint32_t i = 0; i < uint32_t(instances.size()); ++i) {
				int x0, x1, z0, z1;
				cellRange(instances[i], x0, x1, z0, z1);
				for (int z = z0; z <= z1; ++z)
					for (int x = x0; x <= x1; ++x) {
						const size_t ci = size_t(x) * size_t(rgh) + size_t(z);
						ritems[rfill[ci]++] = i;
					}
			}
			gridStart = std::move(rstart);
			gridItems = std::move(ritems);
			header.gridW = rgw;
			header.gridH = rgh;
			header.gridCell = runtimeCell;
			header.gridItemCount = uint32_t(gridItems.size());
		}
	}
	loaded.resize(kinds.size());
	visitStamp.assign(instances.size(), 0);
	if (header.reserved[0] != 0 || header.reserved[1] != 0) {
		const uint32_t dynOff = header.reserved[0];
		const uint32_t dynCount = header.reserved[1];
		if (dynCount > 200000 || uint64_t(dynOff) + uint64_t(dynCount) * sizeof(DynRecord) > 0x7FFFFFFFull ||
		    (fileSize != 0 && uint64_t(dynOff) + uint64_t(dynCount) * sizeof(DynRecord) > fileSize))
			return fail("invalid VOB collision dynamic table");
		dynRecords.resize(dynCount);
		if (dynCount && !readAt(dynOff, dynRecords.data(), dynRecords.size() * sizeof(DynRecord)))
			return fail("truncated VOB collision dynamic table");
		for (const auto& rec : dynRecords) {
			if (rec.inst.kind >= kinds.size()) return fail("invalid dynamic VOB collision kind");
			for (int q = 0; q < 3; ++q)
				if (!std::isfinite(rec.inst.m[q][0]) || !std::isfinite(rec.inst.m[q][1]) ||
				    !std::isfinite(rec.inst.m[q][2]) || !std::isfinite(rec.inst.m[q][3]) ||
				    !std::isfinite(rec.inst.bbMin[q]) || !std::isfinite(rec.inst.bbMax[q]))
					return fail("non-finite dynamic VOB collision instance");
		}
		dynRanges.resize(dynRecords.size());
		for (uint32_t i = 0; i < uint32_t(dynRecords.size()); ++i) calcDynRange(i);
		dynLookup.reserve(dynRecords.size());
		for (uint32_t i = 0; i < uint32_t(dynRecords.size()); ++i)
			dynLookup.push_back((uint64_t(dynRecords[i].vobId) << 32) | i);
		std::sort(dynLookup.begin(), dynLookup.end());
	}
	dynVisitStamp.assign(dynRecords.size(), 0);
	dynMovedFlag.assign(dynRecords.size(), 0);
	dynMoved.clear();
	dynDirty = true;
	instancesCount = instances.size();
	kindsCount = kinds.size();
	return true;
}

void StaticVobCollision::calcDynRange(uint32_t index) const {
	if (index >= dynRecords.size()) return;
	const int gw = header.gridW, gh = header.gridH;
	if (gw <= 0 || gh <= 0 || !(header.gridCell > 0.f)) {
		dynRanges[index] = DynRange {};
		return;
	}
	const Instance& inst = dynRecords[index].inst;
	DynRange& r = dynRanges[index];
	r.x0 = uint16_t(std::clamp(g3dsFloorI((inst.bbMin[0] - header.gridMinX) / header.gridCell), 0, gw - 1));
	r.x1 = uint16_t(std::clamp(g3dsFloorI((inst.bbMax[0] - header.gridMinX) / header.gridCell), 0, gw - 1));
	r.z0 = uint16_t(std::clamp(g3dsFloorI((inst.bbMin[2] - header.gridMinZ) / header.gridCell), 0, gh - 1));
	r.z1 = uint16_t(std::clamp(g3dsFloorI((inst.bbMax[2] - header.gridMinZ) / header.gridCell), 0, gh - 1));
}

void StaticVobCollision::rebuildDynGrid() const {
	dynDirty = false;
	for (uint32_t i : dynMoved) {
		if (i < dynMovedFlag.size()) dynMovedFlag[i] = 0;
	}
	dynMoved.clear();
	if (dynRecords.empty()) {
		dynGridStart.clear();
		dynGridItems.clear();
		return;
	}
	const int gw = header.gridW, gh = header.gridH;
	if (gw <= 0 || gh <= 0 || !(header.gridCell > 0.f)) return;
	const size_t cells = size_t(gw) * size_t(gh);
	dynCounts.assign(cells, 0);
	for (const DynRange& r : dynRanges) {
		for (int z = r.z0; z <= r.z1; ++z)
			for (int x = r.x0; x <= r.x1; ++x) ++dynCounts[size_t(x) * size_t(gh) + size_t(z)];
	}
	dynGridStart.resize(cells + 1);
	dynGridStart[0] = 0;
	for (size_t i = 0; i < cells; ++i) dynGridStart[i + 1] = dynGridStart[i] + dynCounts[i];
	dynGridItems.resize(dynGridStart[cells]);
	dynFill.assign(dynGridStart.begin(), dynGridStart.end() - 1);
	for (uint32_t i = 0; i < uint32_t(dynRecords.size()); ++i) {
		const DynRange& r = dynRanges[i];
		for (int z = r.z0; z <= r.z1; ++z)
			for (int x = r.x0; x <= r.x1; ++x) {
				const size_t ci = size_t(x) * size_t(gh) + size_t(z);
				dynGridItems[dynFill[ci]++] = i;
			}
	}
}

void StaticVobCollision::gatherDynBox(float minX, float minZ, float maxX, float maxZ,
                                      std::vector<uint32_t>& out) const {
	if (dynRecords.empty()) return;
	if (dynDirty || dynGridStart.empty()) {
#ifdef __3DS__
		const double rb0 = g3::sys::timeMs();
#endif
		rebuildDynGrid();
#ifdef __3DS__
		gOgVobQRebuildMs += g3::sys::timeMs() - rb0;
		++gOgVobQRebuilds;
#endif
	}
	if (dynGridStart.empty()) return;
	const int gw = header.gridW, gh = header.gridH;
	int x0 = std::clamp(g3dsFloorI((minX - header.gridMinX) / header.gridCell), 0, gw - 1);
	int x1 = std::clamp(g3dsFloorI((maxX - header.gridMinX) / header.gridCell), 0, gw - 1);
	int z0 = std::clamp(g3dsFloorI((minZ - header.gridMinZ) / header.gridCell), 0, gh - 1);
	int z1 = std::clamp(g3dsFloorI((maxZ - header.gridMinZ) / header.gridCell), 0, gh - 1);
	if (++dynVisitGen == 0) {
		std::fill(dynVisitStamp.begin(), dynVisitStamp.end(), 0);
		dynVisitGen = 1;
	}
	const uint32_t gen = dynVisitGen;
	auto add = [&](uint32_t idx) {
		if (idx >= dynVisitStamp.size() || dynVisitStamp[idx] == gen) return;
		dynVisitStamp[idx] = gen;
		out.push_back(kDynIndexFlag | idx);
	};
	for (int z = z0; z <= z1; ++z)
		for (int x = x0; x <= x1; ++x) {
			const size_t ci = size_t(x) * size_t(gh) + size_t(z);
			for (uint32_t k = dynGridStart[ci]; k < dynGridStart[ci + 1]; ++k) add(dynGridItems[k]);
		}
	for (uint32_t idx : dynMoved) add(idx);
}

bool StaticVobCollision::setDynamicTransform(uint32_t vobId, const float m[3][4]) {
	auto it = std::lower_bound(dynLookup.begin(), dynLookup.end(), uint64_t(vobId) << 32,
	                           [](uint64_t a, uint64_t b) { return a < b; });
	if (it == dynLookup.end() || uint32_t(*it >> 32) != vobId) return false;
	const uint32_t index = uint32_t(*it & 0xFFFFFFFFu);
	DynRecord& rec = dynRecords[index];
	bool changed = false;
	for (int r = 0; r < 3; ++r)
		for (int c = 0; c < 4; ++c) {
			if (rec.inst.m[r][c] != m[r][c]) changed = true;
			rec.inst.m[r][c] = m[r][c];
		}
	if (!changed) return true;
	++dynVersion_;
	const KindEntry& k = kinds[rec.inst.kind];
	for (int q = 0; q < 3; ++q) {
		rec.inst.bbMin[q] = 1e30f;
		rec.inst.bbMax[q] = -1e30f;
	}
	for (int mask = 0; mask < 8; ++mask) {
		const float lp[3] = {(mask & 1) ? k.bbMax[0] : k.bbMin[0],
		                     (mask & 2) ? k.bbMax[1] : k.bbMin[1],
		                     (mask & 4) ? k.bbMax[2] : k.bbMin[2]};
		for (int r = 0; r < 3; ++r) {
			const float wp = rec.inst.m[r][0] * lp[0] + rec.inst.m[r][1] * lp[1] +
			                 rec.inst.m[r][2] * lp[2] + rec.inst.m[r][3];
			rec.inst.bbMin[r] = std::min(rec.inst.bbMin[r], wp);
			rec.inst.bbMax[r] = std::max(rec.inst.bbMax[r], wp);
		}
	}
	if (index < dynRanges.size()) calcDynRange(index);
	if (index >= dynMovedFlag.size()) dynMovedFlag.resize(dynRecords.size(), 0);
	if (!dynMovedFlag[index]) {
		dynMovedFlag[index] = 1;
		dynMoved.push_back(index);
		if (dynMoved.size() >= 32) dynDirty = true;
	}
	return true;
}

bool StaticVobCollision::setDynamicActive(uint32_t vobId, bool active) {
	auto it = std::lower_bound(dynLookup.begin(), dynLookup.end(), uint64_t(vobId) << 32,
	                           [](uint64_t a, uint64_t b) { return a < b; });
	if (it == dynLookup.end() || uint32_t(*it >> 32) != vobId) return false;
	const uint32_t index = uint32_t(*it & 0xFFFFFFFFu);
	const uint32_t oldReserved = dynRecords[index].inst.reserved;
	if (active) dynRecords[index].inst.reserved &= ~kDynInactive;
	else        dynRecords[index].inst.reserved |=  kDynInactive;
	if (dynRecords[index].inst.reserved != oldReserved) ++dynVersion_;
	return true;
}

void StaticVobCollision::releaseKinds() const {
	for (auto& k : loaded) {
		freeKindSubGrid(k);
		std::free(k.data);
		k.data = nullptr;
		k.lastUse = 0;
	}
	loadedBytes = 0;
}

void StaticVobCollision::evictToFit(std::size_t need, uint32_t keep) const {
	while (loadedBytes + need > kindBudget) {
		uint32_t victim = 0;
		uint64_t oldest = std::numeric_limits<uint64_t>::max();
		bool found = false;
		for (uint32_t i = 0; i < uint32_t(loaded.size()); ++i) {
			if (i == keep || loaded[i].data == nullptr) continue;
			if (loaded[i].lastUse < oldest) {
				oldest = loaded[i].lastUse;
				victim = i;
				found = true;
			}
		}
		if (!found) break;
		freeKindSubGrid(loaded[victim]);
		std::free(loaded[victim].data);
		loaded[victim] = LoadedKind {};
		loadedBytes = loadedBytes >= kinds[victim].blobSize ? loadedBytes - kinds[victim].blobSize : 0;
		++evictions;
	}
}

const StaticVobCollision::LoadedKind* StaticVobCollision::loadKind(uint32_t index) const {
	if (index >= loaded.size()) return nullptr;
	if (loaded[index].data != nullptr) {
		loaded[index].lastUse = ++useCounter;
		++hits;
		return &loaded[index];
	}
	const KindEntry& e = kinds[index];
	if (e.blobSize > kindBudget) return nullptr;
	++misses;
	++reads;
	bytesRead += e.blobSize;
	std::size_t extra = e.blobSize;
#ifdef __3DS__
	if (linearSpaceFree() < (6u << 20))
		extra += kindBudget - std::min<std::size_t>(kindBudget, 256u << 10);
#endif
	evictToFit(extra, index);
	if (e.blobSize < sizeof(KindBlobHeader)) return nullptr;
	std::unique_ptr<uint8_t, decltype(&std::free)> buf(
	    static_cast<uint8_t*>(std::malloc(e.blobSize)), &std::free);
	if (!buf) return nullptr;
	if (!readAt(e.blobOffset, buf.get(), e.blobSize)) return nullptr;
	KindBlobHeader h {};
	std::memcpy(&h, buf.get(), sizeof(h));
	if (std::memcmp(h.magic, kKindMagic, 4) != 0 || h.version != kKindVersion ||
	    h.posScale <= 0.f || h.gridCell <= 0.f || h.vertexCount == 0 || h.triangleCount == 0 ||
	    h.gridW == 0 || h.gridH == 0 || h.gridW > 128 || h.gridH > 128)
		return nullptr;
	const std::size_t posOff = align4(sizeof(KindBlobHeader));
	const std::size_t idxOff = align4(posOff + size_t(h.vertexCount) * 3 * sizeof(int16_t));
	const std::size_t grpOff = align4(idxOff + size_t(h.triangleCount) * 3 * sizeof(uint16_t));
	const std::size_t csOff = align4(grpOff + size_t(h.triangleCount) * sizeof(uint8_t));
	const std::size_t ciOff = align4(csOff + size_t(h.cellStartCount) * sizeof(uint32_t));
	const std::size_t endOff = ciOff + size_t(h.cellItemCount) * sizeof(uint16_t);
	if (h.cellStartCount != size_t(h.gridW) * size_t(h.gridH) + 1 || endOff > e.blobSize)
		return nullptr;
	uint8_t* data = buf.release();
	LoadedKind& lk = loaded[index];
	freeKindSubGrid(lk);
	lk = LoadedKind {};
	lk.data = data;
	lk.hdr = h;
	lk.positions = reinterpret_cast<const int16_t*>(data + posOff);
	lk.indices = reinterpret_cast<const uint16_t*>(data + idxOff);
	lk.groups = data + grpOff;
	lk.cellStart = reinterpret_cast<const uint32_t*>(data + csOff);
	lk.cellItems = reinterpret_cast<const uint16_t*>(data + ciOff);
	lk.lastUse = ++useCounter;
	loadedBytes += e.blobSize;
	return &lk;
}

bool StaticVobCollision::transformInverse(const Instance& inst, float inv[3][3], float invT[3]) const {
	const float a = inst.m[0][0], b = inst.m[0][1], c = inst.m[0][2];
	const float d = inst.m[1][0], e = inst.m[1][1], f = inst.m[1][2];
	const float g = inst.m[2][0], h = inst.m[2][1], i = inst.m[2][2];
	const float A = e * i - f * h;
	const float B = -(d * i - f * g);
	const float C = d * h - e * g;
	const float det = a * A + b * B + c * C;
	if (std::fabs(det) < 1e-8f) return false;
	const float invDet = 1.f / det;
	inv[0][0] = A * invDet;
	inv[0][1] = -(b * i - c * h) * invDet;
	inv[0][2] = (b * f - c * e) * invDet;
	inv[1][0] = B * invDet;
	inv[1][1] = (a * i - c * g) * invDet;
	inv[1][2] = -(a * f - c * d) * invDet;
	inv[2][0] = C * invDet;
	inv[2][1] = -(a * h - b * g) * invDet;
	inv[2][2] = (a * e - b * d) * invDet;
	for (int r = 0; r < 3; ++r)
		invT[r] = -(inv[r][0] * inst.m[0][3] + inv[r][1] * inst.m[1][3] + inv[r][2] * inst.m[2][3]);
	return true;
}

void StaticVobCollision::gatherBox(float minX, float minZ, float maxX, float maxZ, std::vector<uint32_t>& out) const {
	out.clear();
	if (instances.empty()) return;
	const int gw = header.gridW, gh = header.gridH;
	int x0 = g3dsFloorI((minX - header.gridMinX) / header.gridCell);
	int x1 = g3dsFloorI((maxX - header.gridMinX) / header.gridCell);
	int z0 = g3dsFloorI((minZ - header.gridMinZ) / header.gridCell);
	int z1 = g3dsFloorI((maxZ - header.gridMinZ) / header.gridCell);
	x0 = std::clamp(x0, 0, gw - 1);
	x1 = std::clamp(x1, 0, gw - 1);
	z0 = std::clamp(z0, 0, gh - 1);
	z1 = std::clamp(z1, 0, gh - 1);
	if (x0 == x1 && z0 == z1) {
		const size_t ci = size_t(x0) * size_t(gh) + size_t(z0);
		out.assign(gridItems.begin() + gridStart[ci], gridItems.begin() + gridStart[ci + 1]);
		return;
	}
	if (++visitGen == 0) {
		std::fill(visitStamp.begin(), visitStamp.end(), 0);
		visitGen = 1;
	}
	const uint32_t gen = visitGen;
	auto add = [&](uint32_t idx) {
		if (idx >= visitStamp.size() || visitStamp[idx] == gen) return;
		visitStamp[idx] = gen;
		out.push_back(idx);
	};
	for (int z = z0; z <= z1; ++z)
		for (int x = x0; x <= x1; ++x) {
			const size_t ci = size_t(x) * size_t(gh) + size_t(z);
			for (uint32_t k = gridStart[ci]; k < gridStart[ci + 1]; ++k) add(gridItems[k]);
		}
}

void StaticVobCollision::gatherRay(float fromX, float fromZ, float toX, float toZ, std::vector<uint32_t>& out) const {
	out.clear();
	if (instances.empty()) return;
	const int gw = header.gridW, gh = header.gridH;
	if (gw <= 0 || gh <= 0 || !(header.gridCell > 0.f)) return;
	const float cs = header.gridCell;
	const float minX = header.gridMinX, minZ = header.gridMinZ;
	const float maxX = minX + float(gw) * cs, maxZ = minZ + float(gh) * cs;
	const float dx = toX - fromX, dz = toZ - fromZ;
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
	if (!clip(-dx, fromX - minX) || !clip(dx, maxX - fromX) || !clip(-dz, fromZ - minZ) ||
	    !clip(dz, maxZ - fromZ) || t1 < t0)
		return;
	const bool haveDyn = !dynRecords.empty();
	if (haveDyn && (dynDirty || dynGridStart.empty()))
		rebuildDynGrid();
	if (++visitGen == 0) {
		std::fill(visitStamp.begin(), visitStamp.end(), 0);
		visitGen = 1;
	}
	const uint32_t gen = visitGen;
	uint32_t dgen = 0;
	if (haveDyn) {
		if (++dynVisitGen == 0) {
			std::fill(dynVisitStamp.begin(), dynVisitStamp.end(), 0);
			dynVisitGen = 1;
		}
		dgen = dynVisitGen;
	}
	auto addStatic = [&](uint32_t idx) {
		if (idx >= visitStamp.size() || visitStamp[idx] == gen) return;
		visitStamp[idx] = gen;
		out.push_back(idx);
	};
	auto addDyn = [&](uint32_t idx) {
		if (idx >= dynVisitStamp.size() || dynVisitStamp[idx] == dgen) return;
		dynVisitStamp[idx] = dgen;
		out.push_back(kDynIndexFlag | idx);
	};
	const float ax = fromX + dx * t0, az = fromZ + dz * t0;
	const float bx = fromX + dx * t1, bz = fromZ + dz * t1;
	const float invCs = 1.f / cs;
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
	const bool haveDynGrid = haveDyn && !dynGridStart.empty();
	for (int guard = 0; guard < gw + gh + 8; ++guard) {
		const size_t ci = size_t(cx) * size_t(gh) + size_t(cz);
		for (uint32_t k = gridStart[ci]; k < gridStart[ci + 1]; ++k)
			addStatic(gridItems[k]);
		if (haveDynGrid) {
			for (uint32_t k = dynGridStart[ci]; k < dynGridStart[ci + 1]; ++k)
				addDyn(dynGridItems[k]);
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
	if (haveDyn) {
		for (uint32_t idx : dynMoved)
			addDyn(idx);
	}
}

bool StaticVobCollision::rayKind(const LoadedKind& kind, const float lf[3], const float lt[3],
                                 int cx0, int cx1, int cz0, int cz1, float& bestT, float bestN[3],
                                 uint8_t& bestGroup) const {
	(void)cx0; (void)cx1; (void)cz0; (void)cz1;
	const float dir[3] = {lt[0] - lf[0], lt[1] - lf[1], lt[2] - lf[2]};
	const float o[3] = {kind.hdr.origin[0], kind.hdr.origin[1], kind.hdr.origin[2]};
	const float sc = kind.hdr.posScale;
	const float segMinX = std::min(lf[0], lt[0]) - 0.01f, segMaxX = std::max(lf[0], lt[0]) + 0.01f;
	const float segMinY = std::min(lf[1], lt[1]) - 0.01f, segMaxY = std::max(lf[1], lt[1]) + 0.01f;
	const float segMinZ = std::min(lf[2], lt[2]) - 0.01f, segMaxZ = std::max(lf[2], lt[2]) + 0.01f;
	const float invSc = 1.f / sc;
	const int qx0i = g3dsFloorI((segMinX - o[0]) * invSc) - 2;
	const int qx1i = g3dsCeilI((segMaxX - o[0]) * invSc) + 2;
	const int qy0i = g3dsFloorI((segMinY - o[1]) * invSc) - 2;
	const int qy1i = g3dsCeilI((segMaxY - o[1]) * invSc) + 2;
	const int qz0i = g3dsFloorI((segMinZ - o[2]) * invSc) - 2;
	const int qz1i = g3dsCeilI((segMaxZ - o[2]) * invSc) + 2;
	int gw = int(kind.hdr.gridW), gh = int(kind.hdr.gridH);
	if (gw <= 0 || gh <= 0 || !(kind.hdr.gridCell > 0.f)) return false;
	float cs = kind.hdr.gridCell;
	float minX = float(kind.hdr.gridX0), minZ = float(kind.hdr.gridZ0);
	const uint32_t* gridStart = kind.cellStart;
	const uint16_t* gridItems = kind.cellItems;
	const KindSubGrid* sg = ensureKindSubGrid(kind);
	if (sg != nullptr) {
		gw = sg->w; gh = sg->h; cs = sg->cell;
		minX = sg->minX; minZ = sg->minZ;
		gridStart = sg->start; gridItems = sg->items;
	}
#ifdef __3DS__
	if (sg != nullptr) ++gOgVobSubUsed;
#endif
	const float invCs = 1.f / cs;
	const float maxX = minX + float(gw) * cs, maxZ = minZ + float(gh) * cs;
	const float qfx = (lf[0] - o[0]) * invSc, qtx = (lt[0] - o[0]) * invSc;
	const float qfz = (lf[2] - o[2]) * invSc, qtz = (lt[2] - o[2]) * invSc;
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
	uint32_t tested = 0;
	bool hit = false;
	for (int guard = 0; guard < gw + gh + 8; ++guard) {
#ifdef __3DS__
		++gOgVobQCells;
#endif
		const uint32_t cell = uint32_t(cx) * uint32_t(gh) + uint32_t(cz);
		const uint32_t e0 = gridStart[cell], e1 = gridStart[cell + 1];
		for (uint32_t e = e0; e < e1; ++e) {
			++tested;
			const uint16_t t = gridItems[e];
			if (t >= kind.hdr.triangleCount) continue;
			const uint16_t i0 = kind.indices[size_t(t) * 3 + 0];
			const uint16_t i1 = kind.indices[size_t(t) * 3 + 1];
			const uint16_t i2 = kind.indices[size_t(t) * 3 + 2];
			if (i0 >= kind.hdr.vertexCount || i1 >= kind.hdr.vertexCount || i2 >= kind.hdr.vertexCount) continue;
			const int16_t* p0 = &kind.positions[size_t(i0) * 3];
			const int16_t* p1 = &kind.positions[size_t(i1) * 3];
			const int16_t* p2 = &kind.positions[size_t(i2) * 3];
			if (std::max(int(p0[0]), std::max(int(p1[0]), int(p2[0]))) < qx0i ||
			    std::min(int(p0[0]), std::min(int(p1[0]), int(p2[0]))) > qx1i) continue;
			if (std::max(int(p0[1]), std::max(int(p1[1]), int(p2[1]))) < qy0i ||
			    std::min(int(p0[1]), std::min(int(p1[1]), int(p2[1]))) > qy1i) continue;
			if (std::max(int(p0[2]), std::max(int(p1[2]), int(p2[2]))) < qz0i ||
			    std::min(int(p0[2]), std::min(int(p1[2]), int(p2[2]))) > qz1i) continue;
			const float a[3] = {o[0] + p0[0] * sc, o[1] + p0[1] * sc, o[2] + p0[2] * sc};
			const float b[3] = {o[0] + p1[0] * sc, o[1] + p1[1] * sc, o[2] + p1[2] * sc};
			const float c[3] = {o[0] + p2[0] * sc, o[1] + p2[1] * sc, o[2] + p2[2] * sc};
			if (std::max(a[0], std::max(b[0], c[0])) < segMinX || std::min(a[0], std::min(b[0], c[0])) > segMaxX ||
			    std::max(a[1], std::max(b[1], c[1])) < segMinY || std::min(a[1], std::min(b[1], c[1])) > segMaxY ||
			    std::max(a[2], std::max(b[2], c[2])) < segMinZ || std::min(a[2], std::min(b[2], c[2])) > segMaxZ)
				continue;
			const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
			const float e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
			const float pvec[3] = {dir[1] * e2[2] - dir[2] * e2[1],
			                       dir[2] * e2[0] - dir[0] * e2[2],
			                       dir[0] * e2[1] - dir[1] * e2[0]};
			const float det = vdot3(e1, pvec);
			if (std::fabs(det) < 1e-10f) continue;
			const float invDet = 1.f / det;
			const float tvec[3] = {lf[0] - a[0], lf[1] - a[1], lf[2] - a[2]};
			const float u = vdot3(tvec, pvec) * invDet;
			if (u < -1e-4f) continue;
			const float qvec[3] = {tvec[1] * e1[2] - tvec[2] * e1[1],
			                       tvec[2] * e1[0] - tvec[0] * e1[2],
			                       tvec[0] * e1[1] - tvec[1] * e1[0]};
			const float v = vdot3(dir, qvec) * invDet;
			if (v < -1e-4f || u + v > 1.0001f) continue;
			const float tt = vdot3(e2, qvec) * invDet;
			if (tt < 0.f || tt >= bestT || tt > 1.f) continue;
			float n[3];
			vcross3(e1, e2, n);
			const float nl2 = vdot3(n, n);
			if (nl2 < 1e-12f) continue;
			const float inv = 1.f / std::sqrt(nl2);
			float nn[3] = {n[0] * inv, n[1] * inv, n[2] * inv};
			if (vdot3(nn, dir) > 0.f) {
				nn[0] = -nn[0]; nn[1] = -nn[1]; nn[2] = -nn[2];
			}
			bestT = tt;
			bestN[0] = nn[0]; bestN[1] = nn[1]; bestN[2] = nn[2];
			bestGroup = kind.groups[t];
			hit = true;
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
	gOgKindTriTests += tested;
#endif
	return hit;
}

bool StaticVobCollision::queryRay(const float from[3], const float to[3], CollisionHit& out) const {
	out = CollisionHit {};
	if (instances.empty()) return false;
	if (from[0] == to[0] && from[1] == to[1] && from[2] == to[2]) return false;
#ifdef __3DS__
	const double qT0 = g3::sys::timeMs();
	++gOgVobQCalls;
#endif
	std::vector<uint32_t>& cand = scratch;
	gatherRay(from[0], from[2], to[0], to[2], cand);
#ifdef __3DS__
	const double qT1 = g3::sys::timeMs();
	gOgVobQStaticMs += qT1 - qT0;
	gOgVobQGatherMs += qT1 - qT0;
	gOgVobCand += cand.size();
#endif
	const float segMin[3] = {std::min(from[0], to[0]), std::min(from[1], to[1]), std::min(from[2], to[2])};
	const float segMax[3] = {std::max(from[0], to[0]), std::max(from[1], to[1]), std::max(from[2], to[2])};
	bool found = false;
	float bestT = 1.f;
	float bestWorldN[3] = {0.f, 1.f, 0.f};
	uint8_t bestGroup = 0;
	float invDir[3] = {0.f, 0.f, 0.f};
	bool  parDir[3] = {false, false, false};
	for (int k = 0; k < 3; ++k) {
		const float d = to[k] - from[k];
		if (std::fabs(d) < 1e-12f) parDir[k] = true;
		else invDir[k] = 1.f / d;
	}
	auto segAabb = [&](const Instance& inst) -> bool {
		float t0 = 0.f, t1 = 1.f;
		for (int k = 0; k < 3; ++k) {
			const float mn = inst.bbMin[k] - 0.01f, mx = inst.bbMax[k] + 0.01f;
			if (parDir[k]) {
				if (from[k] < mn || from[k] > mx) return false;
				continue;
			}
			float a = (mn - from[k]) * invDir[k], b = (mx - from[k]) * invDir[k];
			if (a > b) std::swap(a, b);
			if (a > t0) t0 = a;
			if (b < t1) t1 = b;
			if (t0 > t1) return false;
		}
		return true;
	};
	for (uint32_t ii : cand) {
		const bool isDyn = (ii & kDynIndexFlag) != 0;
		const Instance& inst = isDyn ? dynRecords[size_t(ii & ~kDynIndexFlag)].inst : instances[ii];
		if (isDyn && (inst.reserved & kDynInactive)) continue;
		if (segMax[0] < inst.bbMin[0] || segMin[0] > inst.bbMax[0] ||
		    segMax[1] < inst.bbMin[1] || segMin[1] > inst.bbMax[1] ||
		    segMax[2] < inst.bbMin[2] || segMin[2] > inst.bbMax[2])
			continue;
		if (!segAabb(inst)) continue;
#ifdef __3DS__
		++gOgVobInst;
#endif
		float inv[3][3], invT[3];
		if (!instanceInverse(ii, inst, isDyn, inv, invT)) continue;
		float lf[3], lt[3];
		for (int r = 0; r < 3; ++r) {
			lf[r] = inv[r][0] * from[0] + inv[r][1] * from[1] + inv[r][2] * from[2] + invT[r];
			lt[r] = inv[r][0] * to[0] + inv[r][1] * to[1] + inv[r][2] * to[2] + invT[r];
		}
		const LoadedKind* kind = loadKind(inst.kind);
		if (kind == nullptr) continue;
		const float o[3] = {kind->hdr.origin[0], kind->hdr.origin[1], kind->hdr.origin[2]};
		const float sc = kind->hdr.posScale;
		const float invSc = 1.f / sc;
		const float qfx = (lf[0] - o[0]) * invSc, qfz = (lf[2] - o[2]) * invSc;
		const float qtx = (lt[0] - o[0]) * invSc, qtz = (lt[2] - o[2]) * invSc;
		const float minx = std::min(qfx, qtx), maxx = std::max(qfx, qtx);
		const float minz = std::min(qfz, qtz), maxz = std::max(qfz, qtz);
		const int gw = kind->hdr.gridW, gh = kind->hdr.gridH;
		const float invCs = 1.f / kind->hdr.gridCell;
		int cx0 = g3dsFloorI((minx - kind->hdr.gridX0) * invCs);
		int cx1 = g3dsFloorI((maxx - kind->hdr.gridX0) * invCs);
		int cz0 = g3dsFloorI((minz - kind->hdr.gridZ0) * invCs);
		int cz1 = g3dsFloorI((maxz - kind->hdr.gridZ0) * invCs);
		cx0 = std::clamp(cx0, 0, gw - 1); cx1 = std::clamp(cx1, 0, gw - 1);
		cz0 = std::clamp(cz0, 0, gh - 1); cz1 = std::clamp(cz1, 0, gh - 1);
		float localT = bestT;
		float localN[3] = {0.f, 1.f, 0.f};
		uint8_t localGroup = 0;
#ifdef __3DS__
		const double qK0 = g3::sys::timeMs();
		const bool khit = rayKind(*kind, lf, lt, cx0, cx1, cz0, cz1, localT, localN, localGroup);
		gOgVobQKindMs += g3::sys::timeMs() - qK0;
#else
		const bool khit = rayKind(*kind, lf, lt, cx0, cx1, cz0, cz1, localT, localN, localGroup);
#endif
		if (!khit)
			continue;
		// Local fraction equals world segment fraction for affine transforms.
		bestT = localT;
		out.movable = isDyn;
		float wn[3];
		for (int r = 0; r < 3; ++r)
			wn[r] = inst.m[r][0] * localN[0] + inst.m[r][1] * localN[1] + inst.m[r][2] * localN[2];
		const float wl2 = vdot3(wn, wn);
		if (wl2 > 1e-12f) {
			const float invl = 1.f / std::sqrt(wl2);
			wn[0] *= invl; wn[1] *= invl; wn[2] *= invl;
		}
		bestWorldN[0] = wn[0]; bestWorldN[1] = wn[1]; bestWorldN[2] = wn[2];
		bestGroup = localGroup;
		found = true;
	}
#ifdef __3DS__
	const double qT2 = g3::sys::timeMs();
	gOgVobQLoopMs += qT2 - qT1;
#endif
	if (!found) return false;
	out.hasCol = true;
	out.v[0] = from[0] + (to[0] - from[0]) * bestT;
	out.v[1] = from[1] + (to[1] - from[1]) * bestT;
	out.v[2] = from[2] + (to[2] - from[2]) * bestT;
	out.n[0] = bestWorldN[0]; out.n[1] = bestWorldN[1]; out.n[2] = bestWorldN[2];
	out.hitFraction = bestT;
	out.mat = zenkit::MaterialGroup(bestGroup);
	out.sector = nullptr;
	out.water = false;
	return true;
}

bool StaticVobCollision::rayDown(const float from[3], const float to[3], bool water, CollisionHit& out) const {
	if (water) {
		out = CollisionHit {};
		return false;
	}
	return queryRay(from, to, out);
}

bool StaticVobCollision::ray(const float from[3], const float to[3], bool water, CollisionHit& out) const {
	if (water) {
		out = CollisionHit {};
		return false;
	}
	return queryRay(from, to, out);
}

bool StaticVobCollision::capsule(float cx, float cy, float cz, float R, float halfH, float outN[3]) const {
	if (instances.empty()) return false;
	const float loY = cy - halfH - R, hiY = cy + halfH + R;
	const float ax0 = cx - R, ax1 = cx + R, az0 = cz - R, az1 = cz + R;
	std::vector<uint32_t>& cand = scratch;
	gatherBox(ax0, az0, ax1, az1, cand);
	gatherDynBox(ax0, az0, ax1, az1, cand);
	const float A[3] = {cx, cy - halfH, cz};
	const float B[3] = {cx, cy + halfH, cz};
	for (uint32_t ii : cand) {
		const bool isDyn = (ii & kDynIndexFlag) != 0;
		const Instance& inst = isDyn ? dynRecords[size_t(ii & ~kDynIndexFlag)].inst : instances[ii];
		if (isDyn && (inst.reserved & kDynInactive)) continue;
		if (ax1 < inst.bbMin[0] || ax0 > inst.bbMax[0] || hiY < inst.bbMin[1] || loY > inst.bbMax[1] ||
		    az1 < inst.bbMin[2] || az0 > inst.bbMax[2])
			continue;
		float inv[3][3], invT[3], invScale = 0.f;
		if (!instanceInverse(ii, inst, isDyn, inv, invT, &invScale)) continue;
		if (!(invScale > 0.f)) continue;
		const float localR = R * invScale;
		float lA[3], lB[3];
		for (int r = 0; r < 3; ++r) {
			lA[r] = inv[r][0] * A[0] + inv[r][1] * A[1] + inv[r][2] * A[2] + invT[r];
			lB[r] = inv[r][0] * B[0] + inv[r][1] * B[1] + inv[r][2] * B[2] + invT[r];
		}
		const LoadedKind* kind = loadKind(inst.kind);
		if (kind == nullptr) continue;
		const float o[3] = {kind->hdr.origin[0], kind->hdr.origin[1], kind->hdr.origin[2]};
		const float sc = kind->hdr.posScale;
		const float minLX = std::min(lA[0], lB[0]) - localR;
		const float maxLX = std::max(lA[0], lB[0]) + localR;
		const float minLZ = std::min(lA[2], lB[2]) - localR;
		const float maxLZ = std::max(lA[2], lB[2]) + localR;
		const float minLY = std::min(lA[1], lB[1]) - localR;
		const float maxLY = std::max(lA[1], lB[1]) + localR;
		const float invSc = 1.f / sc;
		const int qx0i = g3dsFloorI((minLX - o[0]) * invSc) - 2;
		const int qx1i = g3dsCeilI((maxLX - o[0]) * invSc) + 2;
		const int qy0i = g3dsFloorI((minLY - o[1]) * invSc) - 2;
		const int qy1i = g3dsCeilI((maxLY - o[1]) * invSc) + 2;
		const int qz0i = g3dsFloorI((minLZ - o[2]) * invSc) - 2;
		const int qz1i = g3dsCeilI((maxLZ - o[2]) * invSc) + 2;
		const float qx0 = (minLX - o[0]) * invSc, qx1 = (maxLX - o[0]) * invSc;
		const float qy0 = (minLY - o[1]) * invSc, qy1 = (maxLY - o[1]) * invSc;
		const float qz0 = (minLZ - o[2]) * invSc, qz1 = (maxLZ - o[2]) * invSc;
		const KindSubGrid* sg = ensureKindSubGrid(*kind);
		const int gw = sg != nullptr ? sg->w : int(kind->hdr.gridW);
		const int gh = sg != nullptr ? sg->h : int(kind->hdr.gridH);
		const float cs = sg != nullptr ? sg->cell : kind->hdr.gridCell;
		const float invCs = 1.f / cs;
		const float gx0 = sg != nullptr ? sg->minX : kind->hdr.gridX0;
		const float gz0 = sg != nullptr ? sg->minZ : kind->hdr.gridZ0;
		const uint32_t* gridStart = sg != nullptr ? sg->start : kind->cellStart;
		const uint16_t* gridItems = sg != nullptr ? sg->items : kind->cellItems;
		int cx0 = std::clamp(g3dsFloorI((qx0 - gx0) * invCs), 0, gw - 1);
		int cx1 = std::clamp(g3dsFloorI((qx1 - gx0) * invCs), 0, gw - 1);
		int cz0 = std::clamp(g3dsFloorI((qz0 - gz0) * invCs), 0, gh - 1);
		int cz1 = std::clamp(g3dsFloorI((qz1 - gz0) * invCs), 0, gh - 1);
		for (int gx = cx0; gx <= cx1; ++gx) {
			for (int gz = cz0; gz <= cz1; ++gz) {
				const uint32_t ci = uint32_t(gx) * uint32_t(gh) + uint32_t(gz);
				const uint32_t e0 = gridStart[ci], e1 = gridStart[ci + 1];
				for (uint32_t e = e0; e < e1; ++e) {
					const uint16_t t = gridItems[e];
					if (t >= kind->hdr.triangleCount) continue;
					const uint16_t i0 = kind->indices[size_t(t) * 3 + 0];
					const uint16_t i1 = kind->indices[size_t(t) * 3 + 1];
					const uint16_t i2 = kind->indices[size_t(t) * 3 + 2];
					if (i0 >= kind->hdr.vertexCount || i1 >= kind->hdr.vertexCount || i2 >= kind->hdr.vertexCount) continue;
					const int16_t* p0 = &kind->positions[size_t(i0) * 3];
					const int16_t* p1 = &kind->positions[size_t(i1) * 3];
					const int16_t* p2 = &kind->positions[size_t(i2) * 3];
					if (std::max(int(p0[0]), std::max(int(p1[0]), int(p2[0]))) < qx0i ||
					    std::min(int(p0[0]), std::min(int(p1[0]), int(p2[0]))) > qx1i) continue;
					if (std::max(int(p0[2]), std::max(int(p1[2]), int(p2[2]))) < qz0i ||
					    std::min(int(p0[2]), std::min(int(p1[2]), int(p2[2]))) > qz1i) continue;
					if (std::max(int(p0[1]), std::max(int(p1[1]), int(p2[1]))) < qy0i ||
					    std::min(int(p0[1]), std::min(int(p1[1]), int(p2[1]))) > qy1i) continue;
					const float x0 = o[0] + p0[0] * sc;
					const float x1 = o[0] + p1[0] * sc;
					const float x2 = o[0] + p2[0] * sc;
					if (std::max(x0, std::max(x1, x2)) < minLX || std::min(x0, std::min(x1, x2)) > maxLX) continue;
					const float z0 = o[2] + p0[2] * sc;
					const float z1 = o[2] + p1[2] * sc;
					const float z2 = o[2] + p2[2] * sc;
					if (std::max(z0, std::max(z1, z2)) < minLZ || std::min(z0, std::min(z1, z2)) > maxLZ) continue;
					const float y0 = o[1] + p0[1] * sc;
					const float y1 = o[1] + p1[1] * sc;
					const float y2 = o[1] + p2[1] * sc;
					if (std::max(y0, std::max(y1, y2)) < qy0 * sc + o[1] ||
					    std::min(y0, std::min(y1, y2)) > qy1 * sc + o[1]) continue;
					const float a[3] = {x0, y0, z0};
					const float b[3] = {x1, y1, z1};
					const float c[3] = {x2, y2, z2};
					float ln[3];
					if (!capsuleSegTri(lA, lB, localR, a, b, c, ln)) continue;
					float wn[3];
					for (int r = 0; r < 3; ++r)
						wn[r] = inst.m[r][0] * ln[0] + inst.m[r][1] * ln[1] + inst.m[r][2] * ln[2];
					const float wl2 = vdot3(wn, wn);
					if (wl2 > 1e-12f) {
						const float invl = 1.f / std::sqrt(wl2);
						wn[0] *= invl; wn[1] *= invl; wn[2] *= invl;
					}
					outN[0] = wn[0]; outN[1] = wn[1]; outN[2] = wn[2];
					return true;
				}
			}
		}
	}
	return false;
}

} // namespace PortEngine
