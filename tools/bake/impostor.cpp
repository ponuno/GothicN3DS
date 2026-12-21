#include "impostor.h"
#include "g3ds/world.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace g3 {

namespace {

struct V3 {
	float x, y, z;
};

V3 sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float len(V3 a) { return std::sqrt(dot(a, a)); }

// Bilinear texture sample with wrap; returns false if the texel is cut out (alpha < 0.5).
bool sampleTex(const SrcImage& img, float u, float v, u8 out[4]) {
	if (img.width <= 0 || img.height <= 0 || img.rgba.size() < size_t(img.width) * size_t(img.height) * 4) return false;
	u -= std::floor(u);
	v -= std::floor(v);
	const float fx = u * float(img.width) - 0.5f;
	const float fy = v * float(img.height) - 0.5f;
	const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
	const float tx = fx - float(x0), ty = fy - float(y0);
	auto at = [&](int x, int y, int c) -> float {
		x %= img.width;
		if (x < 0) x += img.width;
		y %= img.height;
		if (y < 0) y += img.height;
		return float(img.rgba[(size_t(y) * size_t(img.width) + size_t(x)) * 4 + size_t(c)]);
	};
	float rgba[4];
	for (int c = 0; c < 4; ++c) {
		const float a = at(x0, y0, c) + (at(x0 + 1, y0, c) - at(x0, y0, c)) * tx;
		const float b = at(x0, y0 + 1, c) + (at(x0 + 1, y0 + 1, c) - at(x0, y0 + 1, c)) * tx;
		rgba[c] = a + (b - a) * ty;
	}
	if (rgba[3] < 127.5f) return false;
	out[0] = u8(std::clamp(rgba[0] + 0.5f, 0.0f, 255.0f));
	out[1] = u8(std::clamp(rgba[1] + 0.5f, 0.0f, 255.0f));
	out[2] = u8(std::clamp(rgba[2] + 0.5f, 0.0f, 255.0f));
	out[3] = 255;
	return true;
}

// Fills RGB of fully transparent texels from opaque neighbours (within one tile), so bilinear
// filtering and mip levels do not pull in black across the cut-out edge.
void bleedTile(std::vector<u8>& px, int w, int h, int x0, int y0) {
	std::vector<u8> known(size_t(w) * size_t(h), 0);
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x) known[size_t(y) * w + x] = px[(size_t(y0 + y) * size_t(w * 2) + size_t(x0 + x)) * 4 + 3] > 0;
	for (int pass = 0; pass < 4; ++pass) {
		std::vector<u8> next = known;
		bool any = false;
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x) {
				const size_t i = size_t(y) * w + x;
				if (known[i]) continue;
				int r = 0, g = 0, b = 0, n = 0;
				static const int off[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
				for (const auto& o : off) {
					const int nx = x + o[0], ny = y + o[1];
					if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
					const size_t j = size_t(ny) * w + nx;
					if (!known[j]) continue;
					const size_t p = (size_t(y0 + ny) * size_t(w * 2) + size_t(x0 + nx)) * 4;
					r += px[p + 0];
					g += px[p + 1];
					b += px[p + 2];
					++n;
				}
				if (!n) continue;
				const size_t p = (size_t(y0 + y) * size_t(w * 2) + size_t(x0 + x)) * 4;
				px[p + 0] = u8(r / n);
				px[p + 1] = u8(g / n);
				px[p + 2] = u8(b / n);
				next[i] = 1;
				any = true;
			}
		known.swap(next);
		if (!any) break;
	}
}

} // namespace

ImpostorAtlas renderImpostorAtlas(const std::vector<ImpostorTri>& tris, int tile, int pad) {
	ImpostorAtlas out;
	if (tris.empty() || tile < 8 || (tile & (tile - 1)) != 0) return out;
	tile = std::clamp(tile, 8, 256);
	pad = std::clamp(pad, 0, tile / 4);

	float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
	for (const ImpostorTri& t : tris)
		for (int k = 0; k < 3; ++k)
			for (int a = 0; a < 3; ++a) {
				lo[a] = std::min(lo[a], t.p[k][a]);
				hi[a] = std::max(hi[a], t.p[k][a]);
			}
	float half = 0;
	for (int a = 0; a < 3; ++a) half = std::max(half, (hi[a] - lo[a]) * 0.5f);
	if (!(half > 1e-4f)) return out;
	out.tile = tile;
	out.half = half;
	for (int a = 0; a < 3; ++a) out.center[a] = (lo[a] + hi[a]) * 0.5f;

	const int ss = 2; // supersampling: crisp cut-out edges at 400x240
	const int S = tile * ss;
	const int padS = pad * ss;
	const float inner = float(S - 2 * padS);

	out.image.width = 2 * tile;
	out.image.height = tile;
	out.image.rgba.assign(size_t(2 * tile) * size_t(tile) * 4, 0);

	std::vector<float> zbuf(size_t(S) * size_t(S));
	std::vector<u8> hdr(size_t(S) * size_t(S) * 4);

	for (int view = 0; view < 2; ++view) {
		std::fill(zbuf.begin(), zbuf.end(), -std::numeric_limits<float>::infinity());
		std::fill(hdr.begin(), hdr.end(), 0);

		for (const ImpostorTri& t : tris) {
			float sx[3], sy[3], sz[3];
			float uvw[3][2], nrm[3][3];
			V3 faceN {};
			{
				V3 a {t.p[0][0], t.p[0][1], t.p[0][2]};
				V3 b {t.p[1][0], t.p[1][1], t.p[1][2]};
				V3 c {t.p[2][0], t.p[2][1], t.p[2][2]};
				faceN = cross(sub(b, a), sub(c, a));
				const float fl = len(faceN);
				if (fl > 1e-12f) {
					faceN.x /= fl;
					faceN.y /= fl;
					faceN.z /= fl;
				}
			}
			for (int k = 0; k < 3; ++k) {
				const float lx = (t.p[k][0] - out.center[0]) / half;
				const float ly = (t.p[k][1] - out.center[1]) / half;
				const float lz = (t.p[k][2] - out.center[2]) / half;
				// View 0: camera on +Z looking -Z: x right, y up, depth z.
				// View 1: camera on +X looking -X: z right, y up, depth x.
				const float px = view == 0 ? lx : lz;
				const float py = ly;
				const float pz = view == 0 ? lz : lx;
				sx[k] = float(padS) + (px + 1.0f) * 0.5f * inner;
				sy[k] = float(padS) + (1.0f - py) * 0.5f * inner;
				sz[k] = pz;
				uvw[k][0] = t.uv[k][0];
				uvw[k][1] = t.uv[k][1];
				for (int a = 0; a < 3; ++a) nrm[k][a] = t.n[k][a];
			}
			const float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sy[1] - sy[0]) * (sx[2] - sx[0]);
			if (std::fabs(area) < 1e-8f) continue;
			const int x0 = std::max(0, int(std::floor(std::min({sx[0], sx[1], sx[2]}))));
			const int x1 = std::min(S - 1, int(std::ceil(std::max({sx[0], sx[1], sx[2]}))));
			const int y0 = std::max(0, int(std::floor(std::min({sy[0], sy[1], sy[2]}))));
			const int y1 = std::min(S - 1, int(std::ceil(std::max({sy[0], sy[1], sy[2]}))));
			if (x0 > x1 || y0 > y1) continue;
			const float invArea = 1.0f / area;
			for (int py = y0; py <= y1; ++py) {
				const float fy = float(py) + 0.5f;
				for (int px = x0; px <= x1; ++px) {
					const float fx = float(px) + 0.5f;
					const float w0 = ((sx[1] - fx) * (sy[2] - fy) - (sy[1] - fy) * (sx[2] - fx)) * invArea;
					const float w1 = ((sx[2] - fx) * (sy[0] - fy) - (sy[2] - fy) * (sx[0] - fx)) * invArea;
					const float w2 = 1.0f - w0 - w1;
					if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;
					const float z = w0 * sz[0] + w1 * sz[1] + w2 * sz[2];
					const size_t zi = size_t(py) * size_t(S) + size_t(px);
					if (z <= zbuf[zi]) continue;

					u8 rgba[4];
					if (t.tex != nullptr) {
						const float u = w0 * uvw[0][0] + w1 * uvw[1][0] + w2 * uvw[2][0];
						const float v = w0 * uvw[0][1] + w1 * uvw[1][1] + w2 * uvw[2][1];
						if (!sampleTex(*t.tex, u, v, rgba)) continue;
					} else {
						rgba[0] = t.color[0];
						rgba[1] = t.color[1];
						rgba[2] = t.color[2];
						rgba[3] = 255;
					}
					// The same gentle top-down shade the importer gives 3D objects.
					V3 n {
					    w0 * nrm[0][0] + w1 * nrm[1][0] + w2 * nrm[2][0],
					    w0 * nrm[0][1] + w1 * nrm[1][1] + w2 * nrm[2][1],
					    w0 * nrm[0][2] + w1 * nrm[1][2] + w2 * nrm[2][2],
					};
					const float nl = len(n);
					const V3 nn = nl > 1e-6f ? V3 {n.x / nl, n.y / nl, n.z / nl} : faceN;
					const float shade = 0.82f + 0.18f * std::clamp(nn.y, -1.0f, 1.0f);
					zbuf[zi] = z;
					u8* dst = &hdr[zi * 4];
					dst[0] = u8(std::clamp(float(rgba[0]) * shade + 0.5f, 0.0f, 255.0f));
					dst[1] = u8(std::clamp(float(rgba[1]) * shade + 0.5f, 0.0f, 255.0f));
					dst[2] = u8(std::clamp(float(rgba[2]) * shade + 0.5f, 0.0f, 255.0f));
					dst[3] = 255;
				}
			}
		}

		// Box-filter the supersampled view into the tile; alpha is coverage.
		for (int y = 0; y < tile; ++y)
			for (int x = 0; x < tile; ++x) {
				float r = 0, g = 0, b = 0;
				int n = 0;
				for (int sy2 = 0; sy2 < ss; ++sy2)
					for (int sx2 = 0; sx2 < ss; ++sx2) {
						const u8* p = &hdr[(size_t(y * ss + sy2) * size_t(S) + size_t(x * ss + sx2)) * 4];
						if (p[3] == 0) continue;
						r += float(p[0]);
						g += float(p[1]);
						b += float(p[2]);
						++n;
					}
				if (n == 0) continue;
				const float cov = float(n) / float(ss * ss);
				u8* dst = &out.image.rgba[(size_t(y) * size_t(2 * tile) + size_t(view * tile + x)) * 4];
				dst[0] = u8(std::clamp(r / float(n) + 0.5f, 0.0f, 255.0f));
				dst[1] = u8(std::clamp(g / float(n) + 0.5f, 0.0f, 255.0f));
				dst[2] = u8(std::clamp(b / float(n) + 0.5f, 0.0f, 255.0f));
				dst[3] = u8(std::clamp(cov * 255.0f + 0.5f, 0.0f, 255.0f));
				if (cov >= 0.5f) ++out.opaque;
			}
		bleedTile(out.image.rgba, tile, tile, view * tile, 0);
	}
	if (out.opaque == 0) {
		out.image = SrcImage {};
		out.tile = 0;
		out.half = 0;
	}
	return out;
}


namespace {

std::string lowerStr(std::string s) {
	for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

// Materials that make up the static structures of the world mesh (houses, city walls, roofs,
// monastery/harbour/ship structures). Terrain, foliage, water, props and decals are left alone.
bool buildingMaterial(const SrcMaterial& m) {
	if (m.water || m.blend != SrcBlend::Opaque) return false;
	const std::string s = lowerStr(m.name + " " + m.texture);
	static const char* const kBad[] = {
	    "ground", "boden", "dirt", "erde", "grass", "gras", "leave", "leaf", "needle", "nadel", "bark", "rinde",
	    "water", "wasser", "foam", "sky", "himmel", "decal", "carpet", "teppich", "cloth", "tuch", "bed", "bett",
	    "table", "tisch", "chair", "stuhl", "chest", "truhe", "barrel", "fass", "crate", "kiste", "sack", "item",
	    "it_", "itm", "food", "tree", "bush", "plant", "fern", "farn", "reed", "schilf", "flower", "blume",
	    "mushroom", "pilz", "rock", "stein", "boulder", "cliff", "klippe", "cave", "hoehle", "hole", "pfad", "path",
	    "way_", "weg_", "road", "strasse", "pflaster", "tile", "ivy", "efeu", "liana", "moss", "moos", "straw", "stroh",
	    "fabric", "flag", "segel", "sail", "rope", "seil", "net", "fishingnet", "chain", "kette", "lamp", "laterne",
	    "lantern", "candle", "kerze", "fire", "feuer", "torch", "fackel", "blood", "blut", "corpse", "leiche",
	    "skeleton", "skelett", "weapon", "waffe", "armor", "ruestung", "scroll", "book", "buch", "bottle", "flasche",
	    "mug", "krug", "plate", "teller", "pot", "topf", "pan", "pfanne", "tool", "werkzeug", "furniture", "moebel",
	    "wardrobe", "schrank", "shelf", "regal", "sign", "schild", "picture", "bild", "map", "karte",
	};
	static const char* const kGood[] = {
	    "city", "haus", "house", "roof", "dach", "wall", "wand", "mauer", "monastery", "kloster", "harbour", "hafen",
	    "ship", "schiff", "burg", "tower", "turm", "fachwerk", "brick", "ziegel", "woodbeam", "holzwand", "holzbalk",
	    "oldcamp_wall", "orcwall", "tentwall", "tentroof", "maya_wall", "maya_roof", "palace", "palast", "cathedral",
	    "temple", "kirche", "chapel", "kapelle", "window", "fenster", "door", "tuer", "gate", "stairs", "treppe",
	    "bridge", "bruecke", "strong_stonewall", "stonewall", "woodwall", "wood_ornament", "clocktower", "balken",
	};
	for (const char* b : kBad)
		if (s.find(b) != std::string::npos) return false;
	for (const char* g : kGood)
		if (s.find(g) != std::string::npos) return true;
	return false;
}

} // namespace

void buildWorldImpostors(SrcScene& scene, const WorldImpostorOptions& opt, WorldImpostorStats& stats) {
	stats = WorldImpostorStats {};
	if (!opt.enabled || scene.worldTriangles == 0 || scene.worldTriangles > scene.triangles.size()) return;
	const size_t worldCount = scene.worldTriangles;
	const float cell = std::max(opt.cellCm, 400.0f);
	// Which triangles are building-like world mesh triangles.
	std::vector<char> isBuilding(scene.materials.size(), 0);
	for (size_t i = 0; i < scene.materials.size(); ++i) isBuilding[i] = buildingMaterial(scene.materials[i]) ? 1 : 0;
	struct Cell {
		std::vector<u32> tris;
		float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
	};
	std::map<std::tuple<int, int, int>, Cell> cells;
	for (size_t i = 0; i < worldCount; ++i) {
		const SrcTriangle& t = scene.triangles[i];
		if (t.material >= isBuilding.size() || !isBuilding[t.material]) continue;
		const float cx = (t.v[0].pos[0] + t.v[1].pos[0] + t.v[2].pos[0]) / 3.0f;
		const float cy = (t.v[0].pos[1] + t.v[1].pos[1] + t.v[2].pos[1]) / 3.0f;
		const float cz = (t.v[0].pos[2] + t.v[1].pos[2] + t.v[2].pos[2]) / 3.0f;
		Cell& c = cells[{int(std::floor(cx / cell)), int(std::floor(cy / cell)), int(std::floor(cz / cell))}];
		c.tris.push_back(u32(i));
		for (int k = 0; k < 3; ++k)
			for (int a = 0; a < 3; ++a) {
				c.lo[a] = std::min(c.lo[a], t.v[k].pos[a]);
				c.hi[a] = std::max(c.hi[a], t.v[k].pos[a]);
			}
	}
	stats.candidates = u32(cells.size());
	struct Candidate {
		u32 count;
		std::tuple<int, int, int> key;
	};
	std::vector<Candidate> chosen;
	for (const auto& kv : cells) {
		const Cell& c = kv.second;
		if (c.tris.size() < opt.minTriangles) { ++stats.skippedSmall; continue; }
		const float height = c.hi[1] - c.lo[1];
		if (height < opt.minHeight) { ++stats.skippedLow; continue; }
		chosen.push_back({u32(c.tris.size()), kv.first});
	}
	std::sort(chosen.begin(), chosen.end(), [](const Candidate& a, const Candidate& b) {
		if (a.count != b.count) return a.count > b.count;
		return a.key < b.key;
	});
	if (opt.maxCells > 0 && chosen.size() > opt.maxCells) chosen.resize(opt.maxCells);

	std::map<std::string, SrcImage> texCache;
	u32 made = 0;
	for (const Candidate& cand : chosen) {
		const Cell& c = cells[cand.key];
		std::vector<ImpostorTri> tris;
		tris.reserve(c.tris.size());
		double sr = 0, sg = 0, sb = 0, sa = 0;
		size_t corners = 0;
		for (u32 idx : c.tris) {
			const SrcTriangle& t = scene.triangles[idx];
			const SrcMaterial& sm = scene.materials[t.material];
			const SrcImage* tex = nullptr;
			if (!sm.texture.empty() && scene.loadTexture) {
				auto it = texCache.find(sm.texture);
				if (it == texCache.end()) {
					SrcImage img;
					bool ok = false;
					try {
						ok = scene.loadTexture(sm.texture, img);
					} catch (const std::exception&) {
						ok = false;
					}
					if (!ok) img = SrcImage {};
					it = texCache.emplace(sm.texture, std::move(img)).first;
				}
				if (it->second.width > 0 && it->second.height > 0) tex = &it->second;
			}
			ImpostorTri it;
			for (int k = 0; k < 3; ++k) {
				for (int a = 0; a < 3; ++a) {
					it.p[k][a] = t.v[k].pos[a];
					it.n[k][a] = 0;
				}
				it.uv[k][0] = t.v[k].uv[0];
				it.uv[k][1] = t.v[k].uv[1];
				sr += t.v[k].rgba[0];
				sg += t.v[k].rgba[1];
				sb += t.v[k].rgba[2];
				sa += t.v[k].rgba[3];
				++corners;
			}
			it.tex = tex;
			if (sm.hasColor) {
				it.color[0] = sm.color[0];
				it.color[1] = sm.color[1];
				it.color[2] = sm.color[2];
			} else {
				it.color[0] = it.color[1] = it.color[2] = 255;
			}
			tris.push_back(it);
		}
		// The importer's own light: the mean of the cell's corners, so the card matches the walls around it.
		u8 light[4] = {128, 128, 128, 255};
		if (corners) {
			const double n = double(corners);
			light[0] = u8(std::clamp(sr / n, 0.0, 255.0));
			light[1] = u8(std::clamp(sg / n, 0.0, 255.0));
			light[2] = u8(std::clamp(sb / n, 0.0, 255.0));
			light[3] = u8(std::clamp(sa / n, 0.0, 255.0));
		}
		ImpostorAtlas atlas = renderImpostorAtlas(tris, opt.tile, 1);
		if (atlas.opaque == 0) { ++stats.skippedTexture; continue; }
		const std::string texName = "G3IMPW_" + std::to_string(made) + ".TGA";
		scene.images[texName] = atlas.image;
		SrcMaterial bm;
		bm.name = "G3IMPW_" + std::to_string(made);
		bm.texture = texName;
		bm.noCollision = true;
		bm.impostor = true;
		bm.blend = SrcBlend::Opaque;
		const u32 matIndex = u32(scene.materials.size());
		scene.materials.push_back(bm);
		++made;
		++stats.cells;
		++stats.textures;
		stats.fullTriangles += c.tris.size();
		stats.billboardTriangles += 8;
		const float h = std::max(atlas.half * 1.04f, 1.0f);
		const float c0 = atlas.center[0], c1 = atlas.center[1], c2 = atlas.center[2];
		auto addTri = [&](const SrcVertex& a, const SrcVertex& b, const SrcVertex& cc) {
			SrcTriangle t;
			t.v[0] = a; t.v[1] = b; t.v[2] = cc;
			t.material = matIndex;
			t.detail = DETAIL_ALWAYS;
			t.lod = 2;
			scene.triangles.push_back(t);
		};
		auto wv = [&](float x, float y, float z, float u, float v) {
			SrcVertex sv {};
			sv.pos[0] = x; sv.pos[1] = y; sv.pos[2] = z;
			sv.uv[0] = u; sv.uv[1] = v;
			sv.rgba[0] = light[0]; sv.rgba[1] = light[1]; sv.rgba[2] = light[2]; sv.rgba[3] = light[3];
			return sv;
		};
		auto addQuad = [&](const SrcVertex& tl, const SrcVertex& tr, const SrcVertex& br, const SrcVertex& bl) {
			addTri(tl, tr, br); addTri(tl, br, bl);
			addTri(tl, br, tr); addTri(tl, bl, br);
		};
		addQuad(wv(c0 - h, c1 + h, c2, 0.0f, 0.0f), wv(c0 + h, c1 + h, c2, 0.5f, 0.0f),
		        wv(c0 + h, c1 - h, c2, 0.5f, 1.0f), wv(c0 - h, c1 - h, c2, 0.0f, 1.0f));
		addQuad(wv(c0, c1 + h, c2 - h, 0.5f, 0.0f), wv(c0, c1 + h, c2 + h, 1.0f, 0.0f),
		        wv(c0, c1 - h, c2 + h, 1.0f, 1.0f), wv(c0, c1 - h, c2 - h, 0.5f, 1.0f));
		for (u32 idx : c.tris) scene.triangles[idx].lod = 1;
	}
	if (stats.cells) {
		scene.hasImpostors = true;
		scene.impostorTextures += stats.textures;
		scene.impostorFullTriangles += stats.fullTriangles;
		scene.impostorTriangles += stats.billboardTriangles;
		scene.notes.push_back("2D world impostors (--impostor-world): " + std::to_string(stats.cells) + " cells of " +
		                      std::to_string(stats.candidates) + " candidates, " + std::to_string(stats.fullTriangles) +
		                      " full triangles -> " + std::to_string(stats.billboardTriangles) + " billboard triangles, " +
		                      std::to_string(stats.textures) + " textures");
	}
}

} // namespace g3
