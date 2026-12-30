// Port engine adapter: Tempest Device/Texture/Pixmap/CommandBuffer/Sound
// implemented on top of the port's platform services instead of a headless
// no-op. Rendering targets are real CPU surfaces (readable as images), and
// sound effects play through the port's g3::AudioOut interface.
#include "port_engine.h"
#include "audio.h"
#include "gfx.h"
#include "og_diag.h"
#include "tempest_sound_math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

// The presentation bridge reads the CPU storage of Tempest buffers and
// textures directly. They are adapter-internal resources whose only public
// API is the opaque Tempest handle; expose the handful of fields we need in
// this translation unit without touching upstream Tempest.
#define private public
#include <Tempest/AbstractGraphicsApi>
#include <Tempest/RenderState>
#include <Tempest/AccelerationStructure>
#include <Tempest/Attachment>
#include <Tempest/CommandBuffer>
#include <Tempest/Device>
#include <Tempest/Encoder>
#include <Tempest/Fence>
#include <Tempest/ODevice>
#include <Tempest/Pixmap>
#include <Tempest/Sound>
#include <Tempest/SoundDevice>
#include <Tempest/SoundEffect>
#include <Tempest/Shader>
#include <Tempest/StorageImage>
#include <Tempest/Swapchain>
#include <Tempest/Texture2d>
#undef private

#include "rg_etc1.h"
#include "../../../third_party/stb/stb_vorbis.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace Tempest {

namespace {

// ---- CPU-backed AbstractGraphicsApi resources -----------------------------
struct PortTexture final : AbstractGraphicsApi::Texture {
	uint32_t w = 1, h = 1, d = 1, mips = 1;
	TextureFormat frm = TextureFormat::RGBA8;
	std::vector<uint8_t> bytes;
	g3::gfx::Texture* ogTex = nullptr;
	bool ogTexFailed = false;
	std::vector<uint8_t> etc;
#ifdef __3DS__
	uint32_t etcKey[4] = {};
	bool etcOnDisk = false;
	bool lazy = false;
	const void* lazyNode = nullptr;
	PortEngine::LazyTexLoader lazyLoader = nullptr;
#endif
	uint16_t etcW = 0, etcH = 0;
	bool etcAlpha = false;
	~PortTexture() override {
		if (ogTex != nullptr) g3::gfx::textureDestroy(ogTex);
	}
	uint32_t mipCount() const override { return mips; }
	NonUniqResId syncId() const override { return I_All; }
};

struct PortShader final : AbstractGraphicsApi::Shader {
	std::string name;
};

struct PortPipeline final : AbstractGraphicsApi::Pipeline {
	std::string vsName, fsName;
	int cullMode = 0;
	bool zwrite = true;
	IVec3 workGroupSize() const override { return IVec3(1, 1, 1); }
	size_t sizeofBuffer(size_t, size_t) const override { return 0; }
};

struct PortCompPipeline final : AbstractGraphicsApi::CompPipeline {
	std::string name;
	int groupX = 64;
	IVec3 workGroupSize() const override { return IVec3(groupX, 1, 1); }
	size_t sizeofBuffer(size_t, size_t) const override { return 0; }
};

struct PortDescArray final : AbstractGraphicsApi::DescArray {};

// InstanceStorage uploads patch buffers on the main thread (see
// og_instancestorage.cpp); access to CPU storage is still serialized because
// InstanceStorage may be driven from a helper thread by other callers.
std::recursive_mutex g_bufferSync;

#ifdef __3DS__
// A single sequential scratch file avoids one SD file per mesh. The session
// rebuilds it from game data; offsets are never persisted across launches.
struct MeshStore {
	FILE* file = nullptr;
	std::vector<char> ioBuf;
	long end = 0;
	bool reading = false;
	~MeshStore() { if (file) std::fclose(file); }

	long append(const void* data, size_t size) {
		if (!file || size > size_t(INT32_MAX - end)) return -1;
		if (reading) {
			if (std::fseek(file, end, SEEK_SET) != 0) return -1;
			reading = false;
		}
		if (std::fwrite(data, 1, size, file) != size) {
			reading = true;
			return -1;
		}
		const long offset = end;
		end += long(size);
		if ((offset >> 22) != (end >> 22)) PortEngine::ogDiag("mesh store bytes=%ld", end);
		return offset;
	}

	bool load(long offset, void* dst, size_t size) {
		if (!file) return false;
		if (!reading) {
			if (std::fflush(file) != 0) return false;
		}
		reading = true;
		return std::fseek(file, offset, SEEK_SET) == 0 && std::fread(dst, 1, size, file) == size;
	}
};
std::shared_ptr<MeshStore> g_meshStore;
std::unordered_map<const Tempest::StorageBuffer*, std::pair<const void*, size_t>> g_cpuStorage;
#endif

struct PortBuffer final : AbstractGraphicsApi::Buffer {
	std::vector<uint8_t> bytes;
#ifdef __3DS__
	std::shared_ptr<MeshStore> store;
	long offset = 0;
	size_t length = 0;

	bool restore() {
		if (!store) return true;
		bytes.resize(length);
		if (!store->load(offset, bytes.data(), length)) return false;
		store.reset();
		return true;
	}
#endif
	void update(const void* data, size_t off, size_t size) override {
		std::lock_guard<std::recursive_mutex> lock(g_bufferSync);
#ifdef __3DS__
		if (!restore()) throw std::runtime_error("mesh store update failed");
#endif
		if (off + size > bytes.size()) bytes.resize(off + size);
		if (size && data) std::memcpy(bytes.data() + off, data, size);
	}
	void read(void* data, size_t off, size_t size) override {
		std::lock_guard<std::recursive_mutex> lock(g_bufferSync);
		if (!data) return;
#ifdef __3DS__
		if (store) {
			const size_t n = off < length ? std::min(size, length - off) : 0;
			if (n && !store->load(offset + long(off), data, n)) throw std::runtime_error("mesh store read failed");
			if (size > n) std::memset(static_cast<uint8_t*>(data) + n, 0, size - n);
			return;
		}
#endif
		if (off >= bytes.size()) { std::memset(data, 0, size); return; }
		size_t n = std::min(size, bytes.size() - off);
		std::memcpy(data, bytes.data() + off, n);
		if (n < size) std::memset(static_cast<uint8_t*>(data) + n, 0, size - n);
	}
};

PortEngine::RenderStats g_stats;
float g_camPos[3] = {0, 0, 0};
bool g_camValid = false;

static uint32_t rdU32(const std::vector<uint8_t>& b, size_t off, uint32_t def = 0) {
	if (off + 4 > b.size()) return def;
	uint32_t v = 0;
	std::memcpy(&v, b.data() + off, 4);
	return v;
}
static float rdF32(const std::vector<uint8_t>& b, size_t off, float def = 0.f) {
	if (off + 4 > b.size()) return def;
	float v = 0;
	std::memcpy(&v, b.data() + off, 4);
	return v;
}
static void wrU32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
	if (off + 4 > b.size()) b.resize(off + 4, 0);
	std::memcpy(b.data() + off, &v, 4);
}

// ---- DDS (DXT1/3/5 + raw) decoding for the CPU sampler --------------------
struct BcColor { uint8_t r, g, b, a; };
static void rgb565(uint16_t c, uint8_t out[4], uint8_t alpha) {
	const uint8_t r = uint8_t(((c >> 11) & 31) * 255 / 31);
	const uint8_t g = uint8_t(((c >> 5) & 63) * 255 / 63);
	const uint8_t b = uint8_t((c & 31) * 255 / 31);
	out[0] = r; out[1] = g; out[2] = b; out[3] = alpha;
}
static void decodeBcColorBlock(const uint8_t* src, bool dxt1, BcColor out[16]) {
	const uint16_t c0 = uint16_t(src[0] | (src[1] << 8));
	const uint16_t c1 = uint16_t(src[2] | (src[3] << 8));
	uint8_t pal[4][4];
	rgb565(c0, pal[0], 255);
	rgb565(c1, pal[1], 255);
	const bool four = !dxt1 || c0 > c1;
	if (four) {
		for (int ch = 0; ch < 3; ++ch) {
			pal[2][ch] = uint8_t((2 * pal[0][ch] + pal[1][ch]) / 3);
			pal[3][ch] = uint8_t((pal[0][ch] + 2 * pal[1][ch]) / 3);
		}
		pal[2][3] = pal[3][3] = 255;
	} else {
		for (int ch = 0; ch < 3; ++ch) pal[2][ch] = uint8_t((pal[0][ch] + pal[1][ch]) / 2);
		pal[2][3] = 255;
		pal[3][0] = pal[3][1] = pal[3][2] = 0;
		pal[3][3] = 0;
	}
	const uint32_t bits = uint32_t(src[4]) | (uint32_t(src[5]) << 8) | (uint32_t(src[6]) << 16) | (uint32_t(src[7]) << 24);
	for (int i = 0; i < 16; ++i) {
		const int idx = int((bits >> (2 * i)) & 3u);
		out[i] = {pal[idx][0], pal[idx][1], pal[idx][2], pal[idx][3]};
	}
}
static bool decodePortPixels(const uint8_t* srcBytes, size_t srcSize, uint32_t width, uint32_t height,
                             TextureFormat frm, std::vector<uint8_t>& out, uint32_t& ow, uint32_t& oh) {
	ow = std::max(1u, width);
	oh = std::max(1u, height);
	if (frm == TextureFormat::DXT1 || frm == TextureFormat::DXT3 || frm == TextureFormat::DXT5) {
		const int bw = (int(ow) + 3) / 4, bh = (int(oh) + 3) / 4;
		const int blockBytes = frm == TextureFormat::DXT1 ? 8 : 16;
		if (srcBytes == nullptr || srcSize < size_t(bw) * size_t(bh) * size_t(blockBytes)) return false;
		out.assign(size_t(ow) * oh * 4, 0);
		for (int by = 0; by < bh; ++by) {
			for (int bx = 0; bx < bw; ++bx) {
				const uint8_t* src = srcBytes + (size_t(by) * bw + bx) * blockBytes;
				uint8_t alpha[16];
				if (frm == TextureFormat::DXT1) {
					for (int i = 0; i < 16; ++i) alpha[i] = 255;
				} else if (frm == TextureFormat::DXT3) {
					for (int i = 0; i < 16; ++i) {
						const uint8_t nib = (src[i / 2] >> ((i & 1) * 4)) & 15;
						alpha[i] = uint8_t(nib * 17);
					}
				} else {
					const uint8_t a0 = src[0], a1 = src[1];
					uint8_t ap[8];
					ap[0] = a0; ap[1] = a1;
					if (a0 > a1) {
						for (int i = 0; i < 6; ++i) ap[2 + i] = uint8_t(((6 - i) * a0 + (1 + i) * a1) / 7);
					} else {
						for (int i = 0; i < 4; ++i) ap[2 + i] = uint8_t(((4 - i) * a0 + (1 + i) * a1) / 5);
						ap[6] = 0; ap[7] = 255;
					}
					uint64_t abits = 0;
					for (int i = 0; i < 6; ++i) abits |= uint64_t(src[2 + i]) << (8 * i);
					for (int i = 0; i < 16; ++i) alpha[i] = ap[(abits >> (3 * i)) & 7u];
				}
				BcColor col[16];
				decodeBcColorBlock(src + (frm == TextureFormat::DXT1 ? 0 : 8), frm == TextureFormat::DXT1, col);
				for (int py = 0; py < 4; ++py) {
					const int y = by * 4 + py;
					if (y >= int(oh)) continue;
					for (int px = 0; px < 4; ++px) {
						const int x = bx * 4 + px;
						if (x >= int(ow)) continue;
						uint8_t* d = out.data() + (size_t(y) * ow + x) * 4;
						const BcColor& c = col[py * 4 + px];
						d[0] = c.r; d[1] = c.g; d[2] = c.b;
						d[3] = frm == TextureFormat::DXT1 ? c.a : alpha[py * 4 + px];
					}
				}
			}
		}
		return true;
	}
	if (frm == TextureFormat::RGBA8) {
		if (srcBytes == nullptr || srcSize < size_t(ow) * oh * 4) return false;
		out.assign(srcBytes, srcBytes + size_t(ow) * oh * 4);
		return true;
	}
	if (frm == TextureFormat::RGB8) {
		if (srcBytes == nullptr || srcSize < size_t(ow) * oh * 3) return false;
		out.resize(size_t(ow) * oh * 4);
		for (size_t i = 0; i < size_t(ow) * oh; ++i) {
			out[i * 4 + 0] = srcBytes[i * 3 + 0];
			out[i * 4 + 1] = srcBytes[i * 3 + 1];
			out[i * 4 + 2] = srcBytes[i * 3 + 2];
			out[i * 4 + 3] = 255;
		}
		return true;
	}
	if (frm == TextureFormat::R8) {
		if (srcBytes == nullptr || srcSize < size_t(ow) * oh) return false;
		out.resize(size_t(ow) * oh * 4);
		for (size_t i = 0; i < size_t(ow) * oh; ++i) {
			out[i * 4 + 0] = out[i * 4 + 1] = out[i * 4 + 2] = srcBytes[i];
			out[i * 4 + 3] = 255;
		}
		return true;
	}
	return false;
}

static bool decodePortTexture(const PortTexture& t, std::vector<uint8_t>& out, uint32_t& ow, uint32_t& oh) {
	return decodePortPixels(t.bytes.data(), t.bytes.size(), t.w, t.h, t.frm, out, ow, oh);
}

static void encodeEtc1Texture(PortTexture& t, const uint8_t* rgba, uint32_t w, uint32_t h) {
	const auto nextPot = [](uint32_t v) {
		uint32_t r = 8;
		while (r < v && r < 1024) r <<= 1;
		return r;
	};
	const uint32_t tw = nextPot(w);
	const uint32_t th = nextPot(h);
	// Sample directly from the decoded source when resizing to avoid a second
	// full-size RGBA scratch copy on the console heap.
	const bool resample = (w != tw || h != th);
	size_t transparent = 0;
	for (uint32_t y = 0; y < th; ++y) {
		const uint32_t sy = uint32_t(y) * h / th;
		for (uint32_t x = 0; x < tw; ++x) {
			const uint32_t sx = uint32_t(x) * w / tw;
			const uint8_t* p = &rgba[(size_t(sy) * w + sx) * 4];
			if (p[3] < 250) ++transparent;
		}
	}
	const bool alpha = transparent * 500 > size_t(tw) * th;

	static std::once_flag once;
	std::call_once(once, [] { rg_etc1::pack_etc1_block_init(); });
	rg_etc1::etc1_pack_params params;
	params.m_quality = rg_etc1::cLowQuality;
	params.m_dithering = false;

	const size_t blockBytes = alpha ? 16 : 8;
	const uint32_t cols = tw / 8, rows = th / 8;
	t.etcW = uint16_t(tw);
	t.etcH = uint16_t(th);
	t.etcAlpha = alpha;
	t.etc.resize(size_t(cols) * rows * 4 * blockBytes);
	uint8_t* o = t.etc.data();
	for (uint32_t ty = 0; ty < rows; ++ty) {
		for (uint32_t tx = 0; tx < cols; ++tx) {
			for (uint32_t sub = 0; sub < 4; ++sub) {
				const uint32_t bx = tx * 8 + (sub & 1) * 4;
				const uint32_t by = ty * 8 + (sub >> 1) * 4; // stored bottom-up
				uint32_t block[16];
				uint8_t alpha4[16];
				for (uint32_t y = 0; y < 4; ++y) {
					const uint32_t srcY = th - 1 - (by + y);
					const uint32_t sy = resample ? uint32_t(srcY) * h / th : srcY;
					for (uint32_t x = 0; x < 4; ++x) {
						const uint32_t sx = resample ? uint32_t(bx + x) * w / tw : bx + x;
						const uint8_t* p = &rgba[(size_t(sy) * w + sx) * 4];
						uint8_t q[4] = {p[0], p[1], p[2], 255};
						std::memcpy(&block[y * 4 + x], q, 4);
						alpha4[x * 4 + y] = uint8_t((p[3] * 15 + 127) / 255);
					}
				}
				if (alpha) {
					for (int i = 0; i < 8; ++i) *o++ = uint8_t(alpha4[i * 2] | (alpha4[i * 2 + 1] << 4));
				}
				uint8_t etc[8];
				rg_etc1::pack_etc1_block(etc, block, params);
				for (int i = 7; i >= 0; --i) *o++ = etc[i];
			}
		}
	}
}

// ---- Persistent ETC1 cache ------------------------------------------------
// Encoding is dominated by rg_etc1 per 4x4 block and is far too slow on the
// console CPU (seconds per 512x512 texture). The host harness fills the same
// cache directory with identical keys; the console only encodes misses.
static std::string g_texCacheDir;
#ifdef __3DS__
struct DdsOverride {
	const void* data = nullptr;
	size_t size = 0;
};
DdsOverride g_ddsOverride;
#endif

static void pixmapKey(const Pixmap& pm, uint32_t out[4]) {
	uint32_t h1 = 2166136261u, h2 = 0x9e3779b9u;
	auto mixWord = [&](uint32_t v) {
		h1 = (h1 ^ v) * 16777619u;
		h2 ^= v + 0x7f4a7c15u + (h2 << 6) + (h2 >> 2);
		h2 = (h2 << 13) | (h2 >> 19);
	};
	const uint32_t w = pm.w(), h = pm.h();
	mixWord(w); mixWord(h); mixWord(uint32_t(pm.format())); mixWord(uint32_t(pm.dataSize()));
	const uint8_t* p = static_cast<const uint8_t*>(pm.data());
	const size_t n = pm.dataSize();
	if (p != nullptr) {
		size_t i = 0;
		for (; i + 4 <= n; i += 4) {
			uint32_t v = uint32_t(p[i]) | (uint32_t(p[i + 1]) << 8) | (uint32_t(p[i + 2]) << 16) | (uint32_t(p[i + 3]) << 24);
			mixWord(v);
		}
		for (; i < n; ++i) mixWord(p[i]);
	}
	out[0] = w; out[1] = h; out[2] = h1; out[3] = h2;
}

static std::string etcCachePath(const uint32_t key[4]) {
	char name[64];
	std::snprintf(name, sizeof(name), "etc_%08x_%08x_%08x_%08x.etc1", key[0], key[1], key[2], key[3]);
	return g_texCacheDir + "/" + name;
}

static bool loadEtcCache(const uint32_t key[4], PortTexture& t, bool metadataOnly = false) {
	if (g_texCacheDir.empty()) return false;
	FILE* f = std::fopen(etcCachePath(key).c_str(), "rb");
	if (f == nullptr) return false;
	uint8_t hdr[16] = {};
	bool ok = std::fread(hdr, 1, sizeof(hdr), f) == sizeof(hdr) && std::memcmp(hdr, "G3E1", 4) == 0;
	if (ok) {
		const uint16_t w = uint16_t(hdr[4] | (hdr[5] << 8));
		const uint16_t h = uint16_t(hdr[6] | (hdr[7] << 8));
		const uint8_t alpha = hdr[8];
		uint32_t size = 0;
		std::memcpy(&size, hdr + 12, 4);
		const size_t want = size_t(w / 4) * size_t(h / 4) * (alpha ? 16 : 8);
		if (w >= 8 && h >= 8 && (w & 7u) == 0 && (h & 7u) == 0 && w <= 1024 && h <= 1024 && size == want) {
			t.etcW = w; t.etcH = h; t.etcAlpha = alpha != 0;
			if (metadataOnly) {
				ok = std::fseek(f, 0, SEEK_END) == 0 && std::ftell(f) == long(sizeof(hdr) + size);
			} else {
				t.etc.resize(size);
				ok = std::fread(t.etc.data(), 1, size, f) == size;
			}
		} else {
			ok = false;
		}
	}
	std::fclose(f);
	if (!ok) { t.etc.clear(); t.etcW = t.etcH = 0; t.etcAlpha = false; }
	return ok;
}

static bool saveEtcCache(const uint32_t key[4], const PortTexture& t) {
	if (g_texCacheDir.empty() || t.etc.empty()) return false;
	std::error_code ec;
	std::filesystem::create_directories(g_texCacheDir, ec);
	FILE* f = std::fopen(etcCachePath(key).c_str(), "wb");
	if (f == nullptr) return false;
	uint8_t hdr[16] = {'G', '3', 'E', '1', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
	hdr[4] = uint8_t(t.etcW & 0xff); hdr[5] = uint8_t(t.etcW >> 8);
	hdr[6] = uint8_t(t.etcH & 0xff); hdr[7] = uint8_t(t.etcH >> 8);
	hdr[8] = t.etcAlpha ? 1 : 0;
	const uint32_t size = uint32_t(t.etc.size());
	std::memcpy(hdr + 12, &size, 4);
	const bool written = std::fwrite(hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
	                     std::fwrite(t.etc.data(), 1, t.etc.size(), f) == t.etc.size();
	return std::fclose(f) == 0 && written;
}

static bool etcCacheExists(const uint32_t key[4]) {
	if (g_texCacheDir.empty()) return false;
	FILE* f = std::fopen(etcCachePath(key).c_str(), "rb");
	if (!f) return false;
	std::fclose(f);
	return true;
}

#ifdef __3DS__
static void fillTextureFromDds3ds(PortTexture& t, const uint8_t* raw, size_t size);
#endif

static g3::gfx::Texture* portOgTexture(PortTexture* t) {
	if (t == nullptr) return nullptr;
	if (t->ogTex != nullptr) return t->ogTex;
	if (t->ogTexFailed) return nullptr;
#ifdef __3DS__
	if (t->lazy) {
		t->lazy = false;
		std::vector<uint8_t> raw;
		if (t->lazyLoader != nullptr && t->lazyLoader(t->lazyNode, raw)) {
			fillTextureFromDds3ds(*t, raw.data(), raw.size());
		} else {
			t->ogTexFailed = true;
		}
		t->lazyNode = nullptr;
		if (t->ogTex != nullptr) return t->ogTex;
		if (t->ogTexFailed) return nullptr;
	}
	if (t->etcOnDisk && !loadEtcCache(t->etcKey, *t)) return nullptr;
	if (!t->etc.empty()) {
		t->ogTex = g3::gfx::ogTextureCreateETC1(t->etcW, t->etcH, t->etc.data(), t->etcAlpha);
		std::vector<uint8_t>().swap(t->etc);
		if (t->ogTex == nullptr) t->ogTexFailed = true;
		return t->ogTex;
	}
	return nullptr;
#else
	std::vector<uint8_t> rgba;
	uint32_t w = 0, h = 0;
	if (!decodePortTexture(*t, rgba, w, h)) {
		rgba.assign(4, 255);
		w = h = 1;
	}
	t->ogTex = g3::gfx::ogTextureCreateRGBA(uint16_t(w), uint16_t(h), rgba.data());
	return t->ogTex;
#endif
}

struct SceneUbo {
	float viewProj[16] = {};
	float sunDir[3] = {0, 1, 0};
	float sunCol[3] = {1, 1, 1};
	float ambCol[3] = {0.3f, 0.3f, 0.3f};
	bool valid = false;
};

struct InstXform {
	float m[12] = {};
	float fatness = 0;
	uint32_t animPtr = 0;
	bool valid = false;
};

static bool isMainMaterialPipeline(const PortPipeline& p) {
	if (p.vsName.rfind("main_", 0) != 0) return false;
	if (p.vsName.rfind("main_pfx", 0) == 0) return false; // particle path not handled yet
	if (p.fsName.rfind("main_", 0) != 0) return false;
	if (p.fsName.find("_g") == std::string::npos) return false;
	if (p.fsName.find("_slot") == std::string::npos) return false;
	return true;
}

struct PortCommandBuffer final : AbstractGraphicsApi::CommandBuffer {
	bool recording = false;
	std::vector<PortTexture*> colorTargets;
	PortTexture* depthTarget = nullptr;
	Vec4 clearColor = {};
	PortTexture* bindTex[32] = {};
	PortBuffer*  bindBuf[32] = {};
	size_t       bindBufOff[32] = {};
	PortPipeline* curPipe = nullptr;
	PortCompPipeline* curComp = nullptr;
	uint8_t push[128] = {};
	size_t  pushSize = 0;
	uint32_t fbW = 0, fbH = 0;

	bool sceneStarted = false;
	bool gbufferReset = false;
	SceneUbo scene;

	void blitFullscreen() {
		if (colorTargets.empty()) return;
		auto* dst = colorTargets[0];
		if (dst == nullptr || dst->bytes.empty()) return;
		PortTexture* src = nullptr;
		for (size_t i = 0; i < 32; ++i) {
			auto* t = bindTex[i];
			if (t == nullptr || t->bytes.empty()) continue;
			if (src == nullptr) src = t;
			if (t->w == dst->w && t->h == dst->h) { src = t; break; }
		}
		if (src == nullptr) return;
		const size_t sbpp = std::max<size_t>(1, Pixmap::bppForFormat(src->frm));
		const size_t dbpp = std::max<size_t>(4, Pixmap::bppForFormat(dst->frm));
		if (dst->bytes.size() < size_t(dst->w) * dst->h * dbpp) dst->bytes.resize(size_t(dst->w) * dst->h * dbpp);
		for (uint32_t y = 0; y < dst->h; ++y) {
			uint32_t sy = src->h == dst->h ? y : (y * src->h) / dst->h;
			for (uint32_t x = 0; x < dst->w; ++x) {
				uint32_t sx = src->w == dst->w ? x : (x * src->w) / dst->w;
				const size_t si = (size_t(sy) * src->w + sx) * sbpp;
				const size_t di = (size_t(y) * dst->w + x) * dbpp;
				for (size_t c = 0; c < dbpp; ++c)
					dst->bytes[di + c] = c < 3 ? (c < sbpp ? src->bytes[si + std::min(c, sbpp - 1)] : 0) : 255;
			}
		}
	}

	void copySoftScene() {
		if (colorTargets.empty() || !sceneStarted) return;
		auto* dst = colorTargets[0];
		if (dst == nullptr) return;
		const uint8_t* src = g3::gfx::ogFramebuffer();
		if (src == nullptr) return;
		constexpr uint32_t SW = g3::gfx::SCREEN_W, SH = g3::gfx::SCREEN_H;
		const size_t want = size_t(dst->w) * dst->h * 4;
		if (dst->bytes.size() < want) dst->bytes.resize(want, 0);
		for (uint32_t y = 0; y < dst->h; ++y) {
			const uint32_t sy = dst->h == SH ? y : (y * SH) / std::max(1u, dst->h);
			for (uint32_t x = 0; x < dst->w; ++x) {
				const uint32_t sx = dst->w == SW ? x : (x * SW) / std::max(1u, dst->w);
				const uint8_t* s = src + (size_t(sy) * SW + sx) * 4;
				uint8_t* d = dst->bytes.data() + (size_t(y) * dst->w + x) * 4;
				d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255;
			}
		}
		++g_stats.fullscreenPasses;
	}

	void beginRendering(const Detail::FrameBufferDesc& fbo, size_t fboSize, uint32_t w, uint32_t h) override {
		if (recording == false) recording = true;
		fbW = w; fbH = h;
		colorTargets.clear();
		depthTarget = nullptr;
		bool gbuf = false;
		std::vector<PortTexture*> colors;
		for (size_t i = 0; i < fboSize; ++i) {
			auto* tex = dynamic_cast<PortTexture*>(fbo.att[i]);
			const bool isDepth = fbo.desc[i].zbuffer != nullptr;
			if (isDepth) depthTarget = tex;
			else if (tex != nullptr) colors.push_back(tex);
#ifndef __3DS__
			if (fbo.desc[i].load == Tempest::AccessOp::Clear && tex != nullptr) {
				const Vec4 c = fbo.desc[i].clear;
				const uint8_t rgba[4] = {
					uint8_t(std::clamp(c.x, 0.f, 1.f) * 255.f + 0.5f),
					uint8_t(std::clamp(c.y, 0.f, 1.f) * 255.f + 0.5f),
					uint8_t(std::clamp(c.z, 0.f, 1.f) * 255.f + 0.5f),
					uint8_t(std::clamp(c.w, 0.f, 1.f) * 255.f + 0.5f),
				};
				const size_t bpp = std::max<size_t>(1, Pixmap::bppForFormat(tex->frm));
				const size_t pixels = std::max<size_t>(1, size_t(tex->w) * tex->h * tex->d);
				if (tex->bytes.size() < pixels * bpp) tex->bytes.resize(pixels * bpp, 0);
				if (isDepth) {
					if (tex->frm == TextureFormat::Depth16) {
						const uint16_t d = uint16_t(std::clamp(c.x, 0.f, 1.f) * 65535.f + 0.5f);
						for (size_t px = 0; px < pixels; ++px)
							memcpy(tex->bytes.data() + px * bpp, &d, sizeof(d));
					} else {
						const float d = std::clamp(c.x, 0.f, 1.f);
						for (size_t px = 0; px < pixels; ++px)
							memcpy(tex->bytes.data() + px * bpp, &d, sizeof(d));
					}
				} else {
					for (size_t px = 0; px < pixels; ++px)
						for (size_t ch = 0; ch < bpp; ++ch)
							tex->bytes[px * bpp + ch] = rgba[ch < 4 ? ch : 3];
				}
			}
#endif
		}
		colorTargets = std::move(colors);
		if (colorTargets.size() == 2 && colorTargets[0] != nullptr && colorTargets[1] != nullptr &&
		    colorTargets[0]->frm == TextureFormat::RGBA8 && colorTargets[1]->frm == TextureFormat::R32U && depthTarget != nullptr) {
			gbuf = true;
		}
		if (gbuf) {
			sceneStarted = false;
			gbufferReset = true;
		}
	}
	void endRendering() override {}
	void barrier(const AbstractGraphicsApi::SyncDesc&, const AbstractGraphicsApi::BarrierDesc*, size_t) override {}
	void generateMipmap(AbstractGraphicsApi::Texture&, uint32_t, uint32_t, uint32_t) override {}
	void copy(AbstractGraphicsApi::Buffer&, size_t, AbstractGraphicsApi::Texture&, uint32_t, uint32_t, uint32_t) override {}
	bool isRecording() const override { return recording; }
	void begin() override {
		recording = true;
		g_stats = PortEngine::RenderStats {};
		sceneStarted = false;
	}
	void end() override { g3::gfx::ogEnd(); recording = false; }
	void reset() override { recording = false; }
	void setPipeline(AbstractGraphicsApi::Pipeline& p) override {
		curPipe = dynamic_cast<PortPipeline*>(&p);
	}
	void setComputePipeline(AbstractGraphicsApi::CompPipeline& p) override {
		curComp = dynamic_cast<PortCompPipeline*>(&p);
	}
	void setBinding(size_t id, AbstractGraphicsApi::Texture* tex, uint32_t, const ComponentMapping&, const Sampler&) override {
		if (id < 32) {
			bindTex[id] = dynamic_cast<PortTexture*>(tex);
			bindBuf[id] = nullptr;
			bindBufOff[id] = 0;
		}
	}
	void setBinding(size_t id, AbstractGraphicsApi::Buffer* buf, size_t off) override {
		if (id < 32) {
			bindBuf[id] = dynamic_cast<PortBuffer*>(buf);
			bindBufOff[id] = off;
			bindTex[id] = nullptr;
		}
	}
	void setBinding(size_t id, AbstractGraphicsApi::DescArray*) override {
		if (id < 32) { bindTex[id] = nullptr; bindBuf[id] = nullptr; bindBufOff[id] = 0; }
	}
	void setBinding(size_t id, AbstractGraphicsApi::AccelerationStructure*) override {
		if (id < 32) { bindTex[id] = nullptr; bindBuf[id] = nullptr; bindBufOff[id] = 0; }
	}
	void setBinding(size_t, const Sampler&) override {}
	void setPushData(const void* data, size_t size) override {
		pushSize = std::min(size, sizeof(push));
		std::memset(push, 0, sizeof(push));
		if (data && pushSize) std::memcpy(push, data, pushSize);
	}
	void setDebugMarker(std::string_view) override {}
	void setViewport(const Rect&) override {}
	void setScissor(const Rect&) override {}
	void dispatchMesh(size_t, size_t, size_t) override {}
	void dispatchMeshIndirect(const AbstractGraphicsApi::Buffer&, size_t) override {}

	void draw(const AbstractGraphicsApi::Buffer* vbo, size_t, size_t, size_t vertexCount, size_t, size_t) override {
		if (vbo != nullptr || vertexCount < 3) return;
		if (curPipe != nullptr && curPipe->fsName.find("tonemapping") != std::string::npos) {
			copySoftScene();
			g3::gfx::ogEnd();
			return;
		}
		blitFullscreen();
	}
	void drawIndexed(const AbstractGraphicsApi::Buffer*, size_t, size_t, const AbstractGraphicsApi::Buffer&, Detail::IndexClass, size_t, size_t, size_t, size_t) override {}
	void drawIndirect(const AbstractGraphicsApi::Buffer& indirect, size_t offset) override {
		if (curPipe == nullptr || !isMainMaterialPipeline(*curPipe)) return;
		auto* ind = dynamic_cast<PortBuffer*>(const_cast<AbstractGraphicsApi::Buffer*>(&indirect));
		if (ind == nullptr) return;
		if (offset + 20 > ind->bytes.size()) return;
		auto* sceneBuf = bindBuf[0];
		auto* payload = bindBuf[1];
		auto* instBuf = bindBuf[2];
		auto* bucketBuf = bindBuf[3];
		auto* iboBuf = bindBuf[4];
		auto* vboBuf = bindBuf[5];
		if (sceneBuf == nullptr || payload == nullptr || instBuf == nullptr || bucketBuf == nullptr ||
		    iboBuf == nullptr || vboBuf == nullptr) return;
#ifdef __3DS__
		{
			std::lock_guard<std::recursive_mutex> lock(g_bufferSync);
			if (!iboBuf->restore() || !vboBuf->restore()) return;
		}
#endif
		if (!sceneStarted) {
			startScene(sceneBuf->bytes);
			if (!sceneStarted) return;
		}
		const PortPipeline& pipe = *curPipe;
		const uint32_t instanceCount = rdU32(ind->bytes, offset + 4);
		const uint32_t writeOffset = rdU32(ind->bytes, offset + 16);
		if (instanceCount == 0) return;
		(void)pushSize;
		const uint32_t payloadBase = writeOffset;
		const bool isLnd = pipe.vsName.find("main_lnd") == 0;
		const bool isAni = pipe.vsName.find("main_ani") == 0;
		const bool isMph = pipe.vsName.find("main_mph") == 0;
		const bool isObj = isLnd || isAni || isMph || pipe.vsName.find("main_obj") == 0;
		if (!isObj) return;
		const bool alphaTest = pipe.fsName.find("_at") != std::string::npos;

		g3::gfx::Texture* ogTex = portOgTexture(bindTex[6]);
		g3::gfx::ogSetTexture(ogTex, alphaTest);
#ifndef __3DS__
		static int gDbgPipeCount = 0;
		if (gDbgPipeCount < 24) {
			++gDbgPipeCount;
			std::fprintf(stderr, "ogdraw#%d vs=%s fs=%s inst=%u isLnd=%d isAni=%d tex=%p\n", gDbgPipeCount,
			             pipe.vsName.c_str(), pipe.fsName.c_str(), instanceCount, isLnd ? 1 : 0, isAni ? 1 : 0,
			             (void*)ogTex);
		}
#endif

		constexpr float kFarCullDist = 5000.0f;
		const float farCull2 = kFarCullDist * kFarCullDist;
		for (uint32_t ii = 0; ii < instanceCount; ++ii) {
			const size_t po = size_t(payloadBase + ii) * 16;
			if (po + 16 > payload->bytes.size()) break;
			const uint32_t instanceId = rdU32(payload->bytes, po + 0);
			const uint32_t meshletId = rdU32(payload->bytes, po + 4);
			const uint32_t bucketId = rdU32(payload->bytes, po + 8);
			if (bucketBuf->bytes.size() < size_t(bucketId + 1) * 64) continue;
			InstXform obj;
			if (!isLnd) {
				const size_t io = size_t(instanceId) * 64;
				if (instanceId == 0xffffffffu || io + 64 > instBuf->bytes.size()) continue;
				for (int k = 0; k < 12; ++k) obj.m[k] = rdF32(instBuf->bytes, io + size_t(k) * 4);
				obj.fatness = rdF32(instBuf->bytes, io + 48);
				obj.animPtr = rdU32(instBuf->bytes, io + 52);
				obj.valid = true;
				if (g_camValid) {
					const float dx = obj.m[9] - g_camPos[0];
					const float dy = obj.m[10] - g_camPos[1];
					const float dz = obj.m[11] - g_camPos[2];
					if (dx * dx + dy * dy + dz * dz > farCull2) {
						++g_stats.farCulledInstances;
						continue;
					}
				}
			}
			const size_t iboBase = size_t(meshletId) * 64 * 4;
			if (iboBase + 64 * 4 > iboBuf->bytes.size()) continue;
			const uint32_t lastWord = rdU32(iboBuf->bytes, iboBase + 63 * 4);
			uint32_t primCount = 64;
			if ((lastWord & 0xffu) == ((lastWord >> 8) & 0xffu)) {
				primCount = (lastWord >> 16) & 0xffu;
				if (primCount == 0) continue;
				if (primCount > 64) primCount = 64;
			}
			auto fetchVertex = [&](uint32_t vi, float pos[3], float norm[3], float uv[2]) -> bool {
				const size_t base = (size_t(meshletId) * 64 + vi) * 9 * 4;
				if (base + 9 * 4 > vboBuf->bytes.size()) return false;
				for (int k = 0; k < 3; ++k) pos[k] = rdF32(vboBuf->bytes, base + size_t(k) * 4);
				for (int k = 0; k < 3; ++k) norm[k] = rdF32(vboBuf->bytes, base + size_t(3 + k) * 4);
				uv[0] = rdF32(vboBuf->bytes, base + 6 * 4);
				uv[1] = rdF32(vboBuf->bytes, base + 7 * 4);
				return true;
			};
			auto worldVertex = [&](uint32_t vi, float outPos[3], float outNorm[3], float outUv[2]) -> bool {
				if (!isAni) {
					float vp[3], vn[3];
					if (!fetchVertex(vi, vp, vn, outUv)) return false;
					if (isLnd) {
						for (int k = 0; k < 3; ++k) { outPos[k] = vp[k]; outNorm[k] = vn[k]; }
					} else {
						if (!obj.valid) return false;
						const float px = vp[0], py = vp[1], pz = vp[2];
						outPos[0] = obj.m[0] * px + obj.m[3] * py + obj.m[6] * pz + obj.m[9];
						outPos[1] = obj.m[1] * px + obj.m[4] * py + obj.m[7] * pz + obj.m[10];
						outPos[2] = obj.m[2] * px + obj.m[5] * py + obj.m[8] * pz + obj.m[11];
						const float nx = obj.m[0] * vn[0] + obj.m[3] * vn[1] + obj.m[6] * vn[2];
						const float ny = obj.m[1] * vn[0] + obj.m[4] * vn[1] + obj.m[7] * vn[2];
						const float nz = obj.m[2] * vn[0] + obj.m[5] * vn[1] + obj.m[8] * vn[2];
						const float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
						if (nl > 1e-8f) { outNorm[0] = nx / nl; outNorm[1] = ny / nl; outNorm[2] = nz / nl; }
						else { outNorm[0] = 0; outNorm[1] = 1; outNorm[2] = 0; }
						outPos[0] += outNorm[0] * obj.fatness;
						outPos[1] += outNorm[1] * obj.fatness;
						outPos[2] += outNorm[2] * obj.fatness;
					}
					return true;
				}
				// skinned vertex (Resources::VertexA layout, 23 floats)
				const size_t base = (size_t(meshletId) * 64 + vi) * 23 * 4;
				if (base + 23 * 4 > vboBuf->bytes.size()) return false;
				if (!obj.valid) return false;
				float vn[3];
				for (int k = 0; k < 3; ++k) vn[k] = rdF32(vboBuf->bytes, base + size_t(k) * 4);
				outUv[0] = rdF32(vboBuf->bytes, base + 3 * 4);
				outUv[1] = rdF32(vboBuf->bytes, base + 4 * 4);
				const float nx = obj.m[0] * vn[0] + obj.m[3] * vn[1] + obj.m[6] * vn[2];
				const float ny = obj.m[1] * vn[0] + obj.m[4] * vn[1] + obj.m[7] * vn[2];
				const float nz = obj.m[2] * vn[0] + obj.m[5] * vn[1] + obj.m[8] * vn[2];
				const float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
				if (nl > 1e-8f) { outNorm[0] = nx / nl; outNorm[1] = ny / nl; outNorm[2] = nz / nl; }
				else { outNorm[0] = 0; outNorm[1] = 1; outNorm[2] = 0; }
				uint32_t boneWord = rdU32(vboBuf->bytes, base + 18 * 4);
				uint8_t boneId[4] = {
					uint8_t(boneWord & 0xff), uint8_t((boneWord >> 8) & 0xff),
					uint8_t((boneWord >> 16) & 0xff), uint8_t((boneWord >> 24) & 0xff)
				};
				float w4[4];
				for (int k = 0; k < 4; ++k) w4[k] = rdF32(vboBuf->bytes, base + size_t(19 + k) * 4);
				float sum[3] = {0, 0, 0};
				for (int k = 0; k < 4; ++k) {
					if (w4[k] == 0.0f) continue;
					const uint32_t boneIdx = obj.animPtr + boneId[k];
					const size_t mo = size_t(boneIdx) * 64;
					if (mo + 64 > instBuf->bytes.size()) continue;
					const float p0 = rdF32(vboBuf->bytes, base + size_t(6 + k * 3 + 0) * 4);
					const float p1 = rdF32(vboBuf->bytes, base + size_t(6 + k * 3 + 1) * 4);
					const float p2 = rdF32(vboBuf->bytes, base + size_t(6 + k * 3 + 2) * 4);
					float tx = rdF32(instBuf->bytes, mo + 0 * 4) * p0 + rdF32(instBuf->bytes, mo + 4 * 4) * p1 +
					           rdF32(instBuf->bytes, mo + 8 * 4) * p2 + rdF32(instBuf->bytes, mo + 12 * 4);
					float ty = rdF32(instBuf->bytes, mo + 1 * 4) * p0 + rdF32(instBuf->bytes, mo + 5 * 4) * p1 +
					           rdF32(instBuf->bytes, mo + 9 * 4) * p2 + rdF32(instBuf->bytes, mo + 13 * 4);
					float tz = rdF32(instBuf->bytes, mo + 2 * 4) * p0 + rdF32(instBuf->bytes, mo + 6 * 4) * p1 +
					           rdF32(instBuf->bytes, mo + 10 * 4) * p2 + rdF32(instBuf->bytes, mo + 14 * 4);
					sum[0] += tx * w4[k]; sum[1] += ty * w4[k]; sum[2] += tz * w4[k];
				}
				outPos[0] = sum[0] + outNorm[0] * obj.fatness;
				outPos[1] = sum[1] + outNorm[1] * obj.fatness;
				outPos[2] = sum[2] + outNorm[2] * obj.fatness;
				return true;
			};
			// Decode each meshlet vertex once; meshlet indices address 64 slots.
			uint8_t vmap[64];
			std::memset(vmap, 0xff, sizeof(vmap));
			g3::gfx::OgVertex localV[64];
			uint16_t localI[192];
			uint32_t localVCount = 0, localICount = 0;
			for (uint32_t p = 0; p < primCount; ++p) {
				const uint32_t w = rdU32(iboBuf->bytes, iboBase + size_t(p) * 4);
				const uint32_t idx3[3] = {w & 0xffu, (w >> 8) & 0xffu, (w >> 16) & 0xffu};
				uint16_t triMap[3] = {};
				bool ok = true;
				for (int k = 0; k < 3; ++k) {
					const uint32_t vi = idx3[k];
					if (vi >= 64) { ok = false; break; }
					if (vmap[vi] == 0xff) {
						float wp[3], wn[3], uv[2];
						if (!worldVertex(vi, wp, wn, uv) || localVCount >= 64) { ok = false; break; }
						g3::gfx::OgVertex& sv = localV[localVCount];
						sv.pos[0] = wp[0]; sv.pos[1] = wp[1]; sv.pos[2] = wp[2];
						const float ndl = std::max(0.0f, wn[0] * scene.sunDir[0] + wn[1] * scene.sunDir[1] + wn[2] * scene.sunDir[2]);
						const float hemi = 0.75f + 0.25f * wn[1];
						for (int ch = 0; ch < 3; ++ch) {
							float l = scene.ambCol[ch] * hemi + scene.sunCol[ch] * (0.85f * ndl);
							(&sv.r)[ch] = std::clamp(l, 0.0f, 1.0f);
						}
						sv.a = 1.0f;
						sv.u = uv[0];
						sv.v = uv[1];
						vmap[vi] = uint8_t(localVCount);
						triMap[k] = uint16_t(localVCount);
						++localVCount;
					} else {
						triMap[k] = vmap[vi];
					}
				}
				if (!ok) continue;
				localI[localICount++] = triMap[0];
				localI[localICount++] = triMap[1];
				localI[localICount++] = triMap[2];
			}
			if (localICount > 0) {
				g3::gfx::ogMesh(localV, localVCount, localI, localICount);
				g_stats.sceneTriangles += localICount / 3;
			}
			++g_stats.sceneInstances;
		}
		++g_stats.sceneDrawCalls;
	}

	void startScene(const std::vector<uint8_t>& ubo) {
		if (ubo.size() < 1140) return;
		sceneStarted = true;
		for (int i = 0; i < 16; ++i) scene.viewProj[i] = rdF32(ubo, size_t(i) * 4);
		for (int i = 0; i < 3; ++i) scene.sunDir[i] = rdF32(ubo, 864 + size_t(i) * 4);
		const float sdlen = std::sqrt(scene.sunDir[0] * scene.sunDir[0] + scene.sunDir[1] * scene.sunDir[1] +
		                               scene.sunDir[2] * scene.sunDir[2]);
		if (sdlen > 1e-8f) {
			for (int i = 0; i < 3; ++i) scene.sunDir[i] /= sdlen;
		} else {
			scene.sunDir[0] = 0; scene.sunDir[1] = 1; scene.sunDir[2] = 0;
		}
		float sun[3], amb[3];
		for (int i = 0; i < 3; ++i) sun[i] = std::max(0.0f, rdF32(ubo, 896 + size_t(i) * 4));
		for (int i = 0; i < 3; ++i) amb[i] = std::max(0.0f, rdF32(ubo, 880 + size_t(i) * 4));
		const float sp = std::max({sun[0], sun[1], sun[2], 1e-6f});
		const float ap = std::max({amb[0], amb[1], amb[2], 1e-6f});
		for (int i = 0; i < 3; ++i) {
			scene.sunCol[i] = std::clamp(sun[i] / sp, 0.0f, 1.0f);
			scene.ambCol[i] = std::clamp(0.42f * amb[i] / ap, 0.0f, 1.0f);
		}
		sceneStarted = g3::gfx::ogBegin(scene.viewProj);
	}

	void runCompute(size_t gx, size_t gy, size_t gz) {
		if (curComp == nullptr) return;
		std::lock_guard<std::recursive_mutex> lock(g_bufferSync);
		const std::string& n = curComp->name;
		if (n == "copy.comp.sprv") {
			auto* dst = bindBuf[0];
			auto* src = bindBuf[1];
			if (!dst || !src) return;
			const size_t count = std::min(dst->bytes.size(), src->bytes.size());
			if (count) std::memcpy(dst->bytes.data(), src->bytes.data(), count);
			return;
		}
		if (n == "patch.comp.sprv") {
			auto* dst = bindBuf[0];
			auto* src = bindBuf[1];
			if (!dst || !src) return;
			const size_t paths = gx;
			for (size_t g = 0; g < paths; ++g) {
				const size_t po = g * 12;
				if (po + 12 > src->bytes.size()) break;
				const uint32_t dw = rdU32(src->bytes, po + 0);
				const uint32_t sw = rdU32(src->bytes, po + 4);
				const uint32_t wc = rdU32(src->bytes, po + 8);
				if (size_t(dw + wc) * 4 > dst->bytes.size() || size_t(sw + wc) * 4 > src->bytes.size()) continue;
				if (wc) std::memmove(dst->bytes.data() + size_t(dw) * 4, src->bytes.data() + size_t(sw) * 4, size_t(wc) * 4);
			}
			return;
		}
		if (n == "cluster_patch.comp.sprv") {
			auto* dst = bindBuf[0];
			auto* src = bindBuf[1];
			auto* idx = bindBuf[2];
			if (!dst || !src || !idx) return;
			uint32_t count = 0;
			if (pushSize >= 4) std::memcpy(&count, push, 4);
			for (uint32_t i = 0; i < count; ++i) {
				const uint32_t id = rdU32(idx->bytes, size_t(i) * 4);
				const size_t so = size_t(i) * 32;
				const size_t doff = size_t(id) * 32;
				if (so + 32 > src->bytes.size() || doff + 32 > dst->bytes.size()) continue;
				std::memcpy(dst->bytes.data() + doff, src->bytes.data() + so, 32);
			}
			return;
		}
		if (n == "cluster_init.comp.sprv") {
			auto* ind = bindBuf[4];
			if (!ind) return;
			const size_t maxInv = gx * size_t(curComp->groupX);
			const size_t words = ind->bytes.size() / 4;
			const size_t count = std::min(words / 5, maxInv);
			for (size_t i = 0; i < count; ++i) {
				wrU32(ind->bytes, i * 20 + 0, 192);
				wrU32(ind->bytes, i * 20 + 4, 0);
			}
			return;
		}
		if (n == "visibility_pass_hiz.comp.sprv") {
			runVisibility();
			return;
		}
		(void)gy; (void)gz;
	}

	void runVisibility() {
		auto* sceneBuf = bindBuf[0];
		auto* payload = bindBuf[1];
		auto* instBuf = bindBuf[2];
		auto* bucketBuf = bindBuf[3];
		auto* ind = bindBuf[4];
		auto* clusters = bindBuf[5];
		(void)instBuf; (void)bucketBuf;
		if (!sceneBuf || !payload || !ind || !clusters) return;
		uint32_t clusterCount = 0;
		if (pushSize >= 8) std::memcpy(&clusterCount, push + 4, 4);
		float znear = 0.0f;
		if (pushSize >= 12) std::memcpy(&znear, push + 8, 4);
		(void)znear;
		const size_t maxClusters = std::min<size_t>(clusterCount, clusters->bytes.size() / 32);
		for (size_t cid = 0; cid < maxClusters; ++cid) {
			++g_stats.visibilityClusters;
			const size_t co = cid * 32;
			const float px = rdF32(clusters->bytes, co + 0);
			const float py = rdF32(clusters->bytes, co + 4);
			const float pz = rdF32(clusters->bytes, co + 8);
			const float r = rdF32(clusters->bytes, co + 12);
			if (!(r > 0.0f)) continue;
			bool culled = false;
			for (int i = 0; i < 6; ++i) {
				const size_t fo = 912 + size_t(i) * 16;
				const float a = rdF32(sceneBuf->bytes, fo + 0);
				const float b = rdF32(sceneBuf->bytes, fo + 4);
				const float c = rdF32(sceneBuf->bytes, fo + 8);
				const float d = rdF32(sceneBuf->bytes, fo + 12);
				if (px * a + py * b + pz * c + d <= -r) { culled = true; break; }
			}
			if (culled) continue;
			const uint32_t word = rdU32(clusters->bytes, co + 16);
			const uint32_t cmdId = word & 0xffffu;
			const uint32_t bucketId = word >> 16;
			const uint32_t firstMesh = rdU32(clusters->bytes, co + 20);
			const int32_t mcount = int32_t(rdU32(clusters->bytes, co + 24));
			const uint32_t instId = rdU32(clusters->bytes, co + 28);
			if (mcount <= 0) continue;
			const size_t io = size_t(cmdId) * 20;
			if (io + 20 > ind->bytes.size()) continue;
			const uint32_t writeOff = rdU32(ind->bytes, io + 16);
			const uint32_t instCount = rdU32(ind->bytes, io + 4);
			const size_t base = size_t(writeOff) + instCount;
			const size_t need = (base + size_t(mcount)) * 16;
			if (payload->bytes.size() < need) payload->bytes.resize(need, 0);
			for (int32_t m = 0; m < mcount; ++m) {
				const size_t po = (base + size_t(m)) * 16;
				wrU32(payload->bytes, po + 0, instId);
				wrU32(payload->bytes, po + 4, firstMesh + uint32_t(m));
				wrU32(payload->bytes, po + 8, bucketId);
				wrU32(payload->bytes, po + 12, 0);
			}
			wrU32(ind->bytes, io + 4, instCount + uint32_t(mcount));
			++g_stats.visibleClusters;
		}
	}

	void dispatch(size_t x, size_t y, size_t z) override { runCompute(x, y, z); }
	void dispatchIndirect(const AbstractGraphicsApi::Buffer&, size_t) override {}
};

size_t bytesFor(TextureFormat f, uint32_t w, uint32_t h, uint32_t d, uint32_t mips) {
	(void)mips;
	return std::max<size_t>(1, size_t(w) * size_t(h) * size_t(d)) * std::max<size_t>(1, Pixmap::bppForFormat(f));
}

} // namespace

#ifdef __3DS__
PortTexture* makeTextureFromDds3ds(const uint8_t* raw, size_t size);
#endif

// ---- Pixmap (real CPU image with PNG I/O) ---------------------------------
struct Pixmap::Impl {
	uint32_t w = 0, h = 0, mips = 1;
	TextureFormat frm = TextureFormat::Undefined;
	std::vector<uint8_t> px;
};

void Pixmap::Deleter::operator()(Impl* ptr) { delete ptr; }
Pixmap::Pixmap() : impl(new Impl()) {}
Pixmap::Pixmap(uint32_t w, uint32_t h, TextureFormat f) : impl(new Impl()) {
	impl->w = w; impl->h = h; impl->frm = f;
	size_t bpp = std::max<size_t>(1, bppForFormat(f));
	impl->px.assign(size_t(w) * size_t(h) * bpp, 0);
}
Pixmap::Pixmap(IDevice& input) : impl(new Impl()) {
	try {
		size_t sz = input.size();
		if (sz == 0 || sz > 128u * 1024u * 1024u) return;
		std::vector<uint8_t> raw(sz);
		size_t got = input.read(raw.data(), raw.size());
		if (got < 4) return;
		// Minimal DDS reader: enough to expose real dimensions/format/data to
		// the port renderer for compressed and uncompressed textures.
		if (got >= 128 && std::memcmp(raw.data(), "DDS ", 4) == 0) {
			uint32_t h = 0, w = 0, mips = 1;
			std::memcpy(&h, raw.data() + 12, 4);
			std::memcpy(&w, raw.data() + 16, 4);
			std::memcpy(&mips, raw.data() + 28, 4);
			uint32_t fourcc = 0;
			std::memcpy(&fourcc, raw.data() + 84, 4);
			TextureFormat f = TextureFormat::RGBA8;
			if (fourcc == 0x31545844u) f = TextureFormat::DXT1; // DXT1
			else if (fourcc == 0x33545844u) f = TextureFormat::DXT3;
			else if (fourcc == 0x35545844u) f = TextureFormat::DXT5;
			else {
				uint32_t bitCount = 0, rm = 0;
				std::memcpy(&bitCount, raw.data() + 88, 4);
				std::memcpy(&rm, raw.data() + 92, 4);
				if (bitCount == 32) f = TextureFormat::RGBA8;
				else if (bitCount == 24) f = TextureFormat::RGB8;
				else if (bitCount == 8) f = TextureFormat::R8;
				(void)rm;
			}
			impl->w = std::max(1u, w); impl->h = std::max(1u, h); impl->frm = f;
			impl->mips = std::max(1u, mips);
			impl->px.assign(raw.begin() + 128, raw.end());
			return;
		}
		// Fallback: a 1x1 grey image if the container is unsupported.
		impl->w = 1; impl->h = 1; impl->frm = TextureFormat::RGBA8;
		impl->px.assign(4, 0x80);
	} catch (...) {
		impl->px.clear();
	}
}
Pixmap::Pixmap(const Pixmap& src) : impl(src.impl ? new Impl(*src.impl) : new Impl()) {}
Pixmap::Pixmap(Pixmap&& p) = default;
Pixmap& Pixmap::operator=(Pixmap&& p) = default;
Pixmap& Pixmap::operator=(const Pixmap& src) {
	if (this != &src) impl.reset(src.impl ? new Impl(*src.impl) : new Impl());
	return *this;
}
Pixmap::~Pixmap() = default;

uint32_t Pixmap::w() const { return impl ? impl->w : 0; }
uint32_t Pixmap::h() const { return impl ? impl->h : 0; }
uint32_t Pixmap::mipCount() const { return impl ? impl->mips : 0; }
bool Pixmap::isEmpty() const { return !impl || impl->w == 0 || impl->h == 0 || impl->px.empty(); }
const void* Pixmap::data() const { return impl ? impl->px.data() : nullptr; }
void* Pixmap::data() { return impl ? impl->px.data() : nullptr; }
size_t Pixmap::dataSize() const { return impl ? impl->px.size() : 0; }
TextureFormat Pixmap::format() const { return impl ? impl->frm : TextureFormat::Undefined; }
uint32_t Pixmap::bpp() const { return uint32_t(bppForFormat(format())); }

void Pixmap::save(const char* path, const char* ext) const {
	if (!path || isEmpty()) return;
	int comp = int(std::min<size_t>(4, bppForFormat(impl->frm)));
	(void)ext;
	stbi_write_png(path, int(impl->w), int(impl->h), comp, impl->px.data(), int(impl->w) * comp);
}

static void pixmapWriteCallback(void* ctx, void* data, int size) {
	auto* out = reinterpret_cast<ODevice*>(ctx);
	if (out && data && size > 0) out->write(data, size_t(size));
}

void Pixmap::save(ODevice& fout, const char* ext) const {
	(void)ext;
	if (isEmpty()) return;
	int comp = int(std::min<size_t>(4, bppForFormat(impl->frm)));
	stbi_write_png_to_func(pixmapWriteCallback, &fout, int(impl->w), int(impl->h), comp, impl->px.data(), int(impl->w) * comp);
}

size_t Pixmap::bppForFormat(TextureFormat f) {
	switch (f) {
		case TextureFormat::R8: return 1;
		case TextureFormat::RG8: return 2;
		case TextureFormat::RGB8: return 3;
		case TextureFormat::RGBA8: return 4;
		case TextureFormat::R16: return 2;
		case TextureFormat::RG16: return 4;
		case TextureFormat::RGB16: return 6;
		case TextureFormat::RGBA16: case TextureFormat::R32F: case TextureFormat::RG32F: return 8;
		case TextureFormat::RGB32F: return 12;
		case TextureFormat::RGBA32F: return 16;
		case TextureFormat::R32U: return 4;
		case TextureFormat::RG32U: return 8;
		case TextureFormat::RGB32U: return 12;
		case TextureFormat::RGBA32U: return 16;
		case TextureFormat::Depth16: return 2;
		case TextureFormat::Depth24x8: case TextureFormat::Depth24S8: case TextureFormat::Depth32F: return 4;
		case TextureFormat::DXT1: return 1;
		case TextureFormat::DXT3: case TextureFormat::DXT5: return 2;
		case TextureFormat::R11G11B10UF: return 4;
		case TextureFormat::RGBA16F: return 8;
		default: return 4;
	}
}
size_t Pixmap::blockSizeForFormat(TextureFormat) { return 4; }
uint8_t Pixmap::componentCount(TextureFormat f) {
	switch (f) {
		case TextureFormat::R8: case TextureFormat::R16: case TextureFormat::R32F: case TextureFormat::R32U: return 1;
		case TextureFormat::RG8: case TextureFormat::RG16: case TextureFormat::RG32F: case TextureFormat::RG32U: return 2;
		case TextureFormat::RGB8: case TextureFormat::RGB16: case TextureFormat::RGB32F: case TextureFormat::RGB32U: return 3;
		case TextureFormat::RGBA8: case TextureFormat::RGBA16: case TextureFormat::RGBA32F: case TextureFormat::RGBA32U: return 4;
		default: return 4;
	}
}
Size Pixmap::blockCount(TextureFormat, uint32_t w, uint32_t h) { return Size(int(w), int(h)); }

// ---- Device (CPU texture/framebuffer adapter) -----------------------------
static AbstractGraphicsApi::Props g_props = []() {
	AbstractGraphicsApi::Props p;
	std::snprintf(p.name, sizeof(p.name), "Gothic3DS port software adapter");
	p.type = DeviceType::Cpu;
	p.setSamplerFormats(~0ull);
	p.setAttachFormats(~0ull);
	p.setDepthFormats(~0ull);
	p.setStorageFormats(~0ull);
	p.setAtomicFormats(~0ull);
	return p;
}();

void Device::waitIdle() {}
const Device::Props& Device::properties() const { return g_props; }
Swapchain Device::swapchain(SystemApi::Window*) const { return Swapchain(nullptr); }
void Device::present(Swapchain&) {}
Fence Device::submit(const CommandBuffer&) { return Fence(); }

CommandBuffer Device::commandBuffer() {
	return CommandBuffer(*this, new PortCommandBuffer());
}

Texture2d Device::texture(const Pixmap& pm, const bool) {
#ifdef __3DS__
	if (g_ddsOverride.data != nullptr) {
		auto* t = makeTextureFromDds3ds(static_cast<const uint8_t*>(g_ddsOverride.data), g_ddsOverride.size);
		AbstractGraphicsApi::PTexture p(t);
		return Texture2d(std::move(p), t->w, t->h, 1, t->frm);
	}
#endif
	auto* t = new PortTexture();
	t->w = std::max(1u, pm.w()); t->h = std::max(1u, pm.h()); t->d = 1; t->mips = 1;
	t->frm = pm.format() == TextureFormat::Undefined ? TextureFormat::RGBA8 : pm.format();
#ifdef __3DS__
	// Most VOB textures are outside the first frame. Keep just the cache key
	// until the presenter needs to upload the texture to linear memory.
	pixmapKey(pm, t->etcKey);
	t->etcOnDisk = pm.data() && pm.dataSize() && loadEtcCache(t->etcKey, *t, true);
	if (!t->etcOnDisk) {
		std::vector<uint8_t> rgba;
		uint32_t dw = 0, dh = 0;
		bool ok = pm.data() && pm.dataSize() &&
		          decodePortPixels(static_cast<const uint8_t*>(pm.data()), pm.dataSize(), t->w, t->h, t->frm, rgba, dw, dh);
		if (ok) {
			encodeEtc1Texture(*t, rgba.data(), dw, dh);
		} else {
			const uint8_t white[4] = {255, 255, 255, 255};
			encodeEtc1Texture(*t, white, 1, 1);
		}
		t->etcOnDisk = pm.data() && pm.dataSize() && saveEtcCache(t->etcKey, *t);
		if (t->etcOnDisk) std::vector<uint8_t>().swap(t->etc);
	}
#else
	const size_t want = bytesFor(t->frm, t->w, t->h, 1, 1);
	t->bytes.assign(want, 0);
	if (pm.data() && pm.dataSize()) std::memcpy(t->bytes.data(), pm.data(), std::min(want, pm.dataSize()));
	if (!g_texCacheDir.empty() && pm.data() && pm.dataSize()) {
		uint32_t key[4] = {};
		pixmapKey(pm, key);
		if (!etcCacheExists(key)) {
			std::vector<uint8_t> rgba;
			uint32_t dw = 0, dh = 0;
			if (decodePortPixels(static_cast<const uint8_t*>(pm.data()), pm.dataSize(), t->w, t->h, t->frm, rgba, dw, dh)) {
				PortTexture tmp;
				encodeEtc1Texture(tmp, rgba.data(), dw, dh);
				saveEtcCache(key, tmp);
			}
		}
	}
#endif
	AbstractGraphicsApi::PTexture p(t);
	return Texture2d(std::move(p), t->w, t->h, 1, t->frm);
}

Attachment Device::attachment(TextureFormat frm, const uint32_t w, const uint32_t h, const bool) {
	auto* t = new PortTexture();
	t->w = std::max(1u, w); t->h = std::max(1u, h); t->d = 1; t->mips = 1;
	t->frm = frm == TextureFormat::Undefined ? TextureFormat::RGBA8 : frm;
#ifndef __3DS__
	t->bytes.assign(bytesFor(t->frm, t->w, t->h, 1, 1), 0);
#endif
	AbstractGraphicsApi::PTexture p(t);
	Texture2d tx(std::move(p), t->w, t->h, 1, t->frm);
	return Attachment(std::move(tx));
}
Attachment Device::attachment(TextureFormat frm, const Size sz, const bool mips) {
	return attachment(frm, uint32_t(std::max(1, sz.w)), uint32_t(std::max(1, sz.h)), mips);
}

ZBuffer Device::zbuffer(TextureFormat frm, const uint32_t w, const uint32_t h) {
	auto* t = new PortTexture();
	t->w = std::max(1u, w); t->h = std::max(1u, h); t->d = 1; t->mips = 1;
	t->frm = frm;
#ifndef __3DS__
	t->bytes.assign(size_t(t->w) * t->h * 4, 0);
#endif
	AbstractGraphicsApi::PTexture p(t);
	Texture2d tx(std::move(p), t->w, t->h, 1, frm);
	return ZBuffer(std::move(tx), false);
}
ZBuffer Device::zbuffer(TextureFormat frm, const Size sz) {
	return zbuffer(frm, uint32_t(std::max(1, sz.w)), uint32_t(std::max(1, sz.h)));
}

StorageImage Device::image2d(TextureFormat frm, const uint32_t w, const uint32_t h, const bool) {
	auto* t = new PortTexture();
	t->w = std::max(1u, w); t->h = std::max(1u, h); t->d = 1; t->mips = 1;
	t->frm = frm;
#ifndef __3DS__
	t->bytes.assign(bytesFor(frm, t->w, t->h, 1, 1), 0);
#endif
	AbstractGraphicsApi::PTexture p(t);
	Texture2d tx(std::move(p), t->w, t->h, 1, frm);
	return StorageImage(std::move(tx));
}
StorageImage Device::image2d(TextureFormat frm, const Size sz, const bool mips) {
	return image2d(frm, uint32_t(std::max(1, sz.w)), uint32_t(std::max(1, sz.h)), mips);
}
StorageImage Device::image3d(TextureFormat frm, const uint32_t w, const uint32_t h, const uint32_t d, const bool) {
	auto* t = new PortTexture();
	t->w = std::max(1u, w); t->h = std::max(1u, h); t->d = std::max(1u, d); t->mips = 1;
	t->frm = frm;
#ifndef __3DS__
	t->bytes.assign(bytesFor(frm, t->w, t->h, t->d, 1), 0);
#endif
	AbstractGraphicsApi::PTexture p(t);
	Texture2d tx(std::move(p), t->w, t->h, t->d, frm);
	return StorageImage(std::move(tx));
}

Pixmap Device::readPixels(const Texture2d& t, uint32_t mip) {
	Pixmap pm;
	if (t.impl.handler == nullptr) return pm;
	auto* tex = dynamic_cast<PortTexture*>(t.impl.handler);
	if (tex == nullptr) return pm;
	uint32_t w = t.w(), h = t.h();
	for (uint32_t i = 0; i < mip; ++i) { w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; }
	pm = Pixmap(w, h, tex->frm);
	size_t n = std::min(pm.dataSize(), tex->bytes.size());
	if (n) std::memcpy(pm.data(), tex->bytes.data(), n);
	return pm;
}
Pixmap Device::readPixels(const Attachment& a, uint32_t mip) {
	return readPixels(textureCast<const Texture2d&>(a), mip);
}
Pixmap Device::readPixels(const StorageImage& s, uint32_t mip) {
	return readPixels(s.tImpl, mip);
}
DescriptorArray Device::descriptors(const std::vector<const StorageBuffer*>&) {
	return DescriptorArray(*this, new PortDescArray());
}
DescriptorArray Device::descriptors(const std::vector<const Texture2d*>&) {
	return DescriptorArray(*this, new PortDescArray());
}
AccelerationStructure Device::blas(const std::vector<RtGeometry>&) { return AccelerationStructure(); }
AccelerationStructure Device::blas(const RtGeometry*, size_t) { return AccelerationStructure(); }
AccelerationStructure Device::tlas(const std::vector<RtInstance>&) { return AccelerationStructure(); }

static const std::string& shaderNameOfHandler(const AbstractGraphicsApi::Shader* h) {
	static const std::string empty;
	if (h == nullptr) return empty;
	auto* ps = dynamic_cast<const PortShader*>(h);
	return ps ? ps->name : empty;
}

static PortPipeline* makePortPipeline(const RenderState& st, const std::string& vsName, const std::string& fsName) {
	auto* p = new PortPipeline();
	p->vsName = vsName;
	p->fsName = fsName;
	p->cullMode = int(st.cullFaceMode());
	p->zwrite = st.isZWriteEnabled();
	return p;
}

Shader Device::shader(RFile&) { return shader(nullptr, 0); }
Shader Device::shader(const char*) { return shader(nullptr, 0); }
Shader Device::shader(const char16_t*) { return shader(nullptr, 0); }
Shader Device::shader(const void* source, const size_t length) {
	auto* ps = new PortShader();
	if (source != nullptr && length > 0)
		ps->name.assign(static_cast<const char*>(source), length);
	AbstractGraphicsApi::PShader p(ps);
	return Shader(*this, std::move(p));
}

RenderPipeline Device::pipeline(Topology, const RenderState& st, const Shader& vs, const Shader& fs) {
	AbstractGraphicsApi::PPipeline p(makePortPipeline(st, shaderNameOfHandler(vs.impl.handler),
	                                                  shaderNameOfHandler(fs.impl.handler)));
	return RenderPipeline(std::move(p));
}
RenderPipeline Device::pipeline(Topology, const RenderState& st, const Shader& vs, const Shader&, const Shader&, const Shader& fs) {
	AbstractGraphicsApi::PPipeline p(makePortPipeline(st, shaderNameOfHandler(vs.impl.handler),
	                                                  shaderNameOfHandler(fs.impl.handler)));
	return RenderPipeline(std::move(p));
}
RenderPipeline Device::pipeline(Topology, const RenderState& st, const Shader& vs, const Shader&, const Shader& fs) {
	AbstractGraphicsApi::PPipeline p(makePortPipeline(st, shaderNameOfHandler(vs.impl.handler),
	                                                  shaderNameOfHandler(fs.impl.handler)));
	return RenderPipeline(std::move(p));
}
RenderPipeline Device::pipeline(const RenderState& st, const Shader&, const Shader& ms, const Shader& fs) {
	AbstractGraphicsApi::PPipeline p(makePortPipeline(st, shaderNameOfHandler(ms.impl.handler),
	                                                  shaderNameOfHandler(fs.impl.handler)));
	return RenderPipeline(std::move(p));
}
ComputePipeline Device::pipeline(const Shader& comp) {
	auto* p = new PortCompPipeline();
	p->name = shaderNameOfHandler(comp.impl.handler);
	if (p->name == "patch.comp.sprv" || p->name == "cluster_init.comp.sprv")
		p->groupX = 32;
	else if (p->name == "copy.comp.sprv" || p->name == "cluster_patch.comp.sprv" ||
	         p->name.rfind("visibility_pass", 0) == 0)
		p->groupX = 64;
	else
		p->groupX = 64;
	AbstractGraphicsApi::PCompPipeline pp(p);
	return ComputePipeline(std::move(pp));
}
const Builtin& Device::builtin() const { return builtins; }

Detail::VideoBuffer Device::createVideoBuffer(const void* data, size_t size, MemUsage usage, BufferHeap) {
	auto* pb = new PortBuffer();
	AbstractGraphicsApi::PBuffer buf(pb);
	Detail::VideoBuffer vb(std::move(buf), size);
#ifdef __3DS__
	const auto common = MemUsage::StorageBuffer | MemUsage::Transfer;
	if (data && size >= 512 && (usage == (common | MemUsage::VertexBuffer) ||
	                            usage == (common | MemUsage::IndexBuffer))) {
		std::lock_guard<std::recursive_mutex> lock(g_bufferSync);
		if (g_meshStore && (pb->offset = g_meshStore->append(data, size)) >= 0) {
			pb->store = g_meshStore;
			pb->length = size;
			return vb;
		}
	}
#endif
	if (size) vb.update(data, 0, size);
	return vb;
}

// ---- Sound (real WAV decode + platform AudioOut) --------------------------
static g3::AudioOut* g_audioOut = nullptr;

Sound::Sound(IDevice& input) {
	try {
		size_t sz = input.size();
		if (sz == 0 || sz > 64u * 1024u * 1024u) return;
		std::vector<uint8_t> raw(sz);
		size_t got = input.read(raw.data(), raw.size());
		if (got < 12) return;
		if (std::memcmp(raw.data(), "OggS", 4) == 0) {
			// Archolos 2.0 speech recordings have .WAV names but are Ogg Vorbis.
			int err = 0;
			stb_vorbis* v = stb_vorbis_open_memory(raw.data(), int(got), &err, nullptr);
			if (!v) return;
			struct CloseOgg {
				stb_vorbis* v;
				~CloseOgg() { stb_vorbis_close(v); }
			} closeOgg {v};
			const stb_vorbis_info info = stb_vorbis_get_info(v);
			if (info.channels < 1 || info.channels > 8 || info.sample_rate < 1000 || info.sample_rate > 192000) return;
			std::vector<int16_t> mono;
			const int total = stb_vorbis_stream_length_in_samples(v);
			if (total > 0) mono.reserve(size_t(total));
			std::vector<int16_t> chunk(4096 * size_t(info.channels));
			for (;;) {
				const int frames = stb_vorbis_get_samples_short_interleaved(
				    v, info.channels, chunk.data(), int(chunk.size()));
				if (frames <= 0) break;
				for (int i = 0; i < frames; ++i) {
					int sum = 0;
					for (int c = 0; c < info.channels; ++c)
						sum += chunk[size_t(i) * size_t(info.channels) + size_t(c)];
					mono.push_back(int16_t(sum / info.channels));
				}
			}
			if (mono.empty()) return;
			data = std::make_shared<Data>();
			data->frequency = uint32_t(info.sample_rate);
			data->format = 1; // mono 16-bit PCM, matching AudioOut channels
			data->byteSize = uint32_t(mono.size() * sizeof(int16_t));
			data->ptr = std::make_unique<char[]>(data->byteSize);
			std::memcpy(data->ptr.get(), mono.data(), data->byteSize);
			return;
		}
		if (std::memcmp(raw.data(), "RIFF", 4) != 0 || std::memcmp(raw.data() + 8, "WAVE", 4) != 0) return;
		uint16_t channels = 1, bits = 16;
		uint32_t rate = 22050;
		const uint8_t* pcm = nullptr;
		uint32_t pcmSize = 0;
		size_t at = 12;
		while (at + 8 <= got) {
			const uint8_t* id = raw.data() + at;
			uint32_t len = 0; std::memcpy(&len, raw.data() + at + 4, 4);
			at += 8;
			if (at + len > got) len = uint32_t(got - at);
			if (std::memcmp(id, "fmt ", 4) == 0 && len >= 16) {
				uint16_t fmt = 0; std::memcpy(&fmt, raw.data() + at, 2);
				std::memcpy(&channels, raw.data() + at + 2, 2);
				std::memcpy(&rate, raw.data() + at + 4, 4);
				std::memcpy(&bits, raw.data() + at + 14, 2);
				if (fmt != 1) return;
			} else if (std::memcmp(id, "data", 4) == 0) {
				pcm = raw.data() + at; pcmSize = len; break;
			}
			at += len + (len & 1u);
		}
		if (!pcm || pcmSize == 0) return;
		data = std::make_shared<Data>();
		data->frequency = rate;
		data->format = channels; // our convention: channels count, 16-bit PCM
		if (bits == 16) {
			data->byteSize = pcmSize;
			data->ptr = std::make_unique<char[]>(pcmSize);
			std::memcpy(data->ptr.get(), pcm, pcmSize);
		} else if (bits == 8) {
			std::vector<int16_t> tmp(pcmSize);
			for (uint32_t i = 0; i < pcmSize; ++i) tmp[i] = int16_t((int(pcm[i]) - 128) << 8);
			data->byteSize = uint32_t(tmp.size() * sizeof(int16_t));
			data->ptr = std::make_unique<char[]>(data->byteSize);
			std::memcpy(data->ptr.get(), tmp.data(), data->byteSize);
		}
	} catch (...) {
		data.reset();
	}
}
Sound::Data::~Data() = default;
bool Sound::isEmpty() const { return !data; }
uint64_t Sound::timeLength() const {
	if (!data || data->frequency == 0) return 0;
	uint64_t frames = data->byteSize / (uint64_t(data->format > 0 ? data->format : 1) * 2);
	return frames * 1000u / data->frequency;
}
size_t Sound::byteSize() const { return data ? data->byteSize : 0; }
uint32_t Sound::frequency() const { return data ? data->frequency : 0; }
uint8_t Sound::channelsCount() const { return data ? uint8_t(data->format) : 0; }
uint8_t Sound::bitsPerSample() const { return 16; }

SoundProducer::SoundProducer(uint16_t f, uint16_t c) : frequency(f), channels(c) {}

struct SoundEffect::Impl {
	// Shared listener/global-volume state. SoundDevice and SoundEffect are both
	// main-thread objects, but the loader worker may construct/destroy sounds,
	// so all state and the active-effect registry are guarded by sync.
	struct PortAudioState {
		float listenerPos[3] = {0.0f, 0.0f, 0.0f};
		float listenerFront[3] = {0.0f, 0.0f, -1.0f};
		float listenerUp[3] = {0.0f, 1.0f, 0.0f};
		float globalVolume = 1.0f;
		std::vector<Impl*> active;
		std::vector<Impl*> channelOwner;
		g3::AudioOut* outForChannels = nullptr;
		std::recursive_mutex sync;
	};

	std::vector<uint8_t> pcm;
	uint32_t frequency = 0;
	uint8_t channels = 1;
	float volume = 1.0f;
	float maxDistance = 0.0f;
	float pos[3] = {0.0f, 0.0f, 0.0f};
	bool positional = false;
	bool playing = false;
	bool finished = true;
	bool paused = false;
	bool registered = false;
	uint32_t channel = 0;
	void* block = nullptr;
	g3::AudioOut* out = nullptr;
	uint64_t durationMs = 0;
	// SoundDevice::load(unique_ptr<SoundProducer>) transfers ownership; the
	// music provider in OpenGothic keeps a raw pointer to this producer, so it
	// must stay alive for as long as the SoundEffect does.
	std::unique_ptr<SoundProducer> producer;

	static PortAudioState& audioState() {
		static PortAudioState st;
		return st;
	}

	TempestPortSound::Gain gainLocked() const {
		const PortAudioState& st = audioState();
		if (producer != nullptr) {
			const float v = TempestPortSound::clampVolume(volume);
			return {v, v};
		}
		if (!positional) {
			return TempestPortSound::centerGain(volume, st.globalVolume);
		}
		TempestPortSound::Listener l;
		l.x = st.listenerPos[0]; l.y = st.listenerPos[1]; l.z = st.listenerPos[2];
		l.frontX = st.listenerFront[0]; l.frontY = st.listenerFront[1]; l.frontZ = st.listenerFront[2];
		l.upX = st.listenerUp[0]; l.upY = st.listenerUp[1]; l.upZ = st.listenerUp[2];
		return TempestPortSound::positionalGain(pos[0], pos[1], pos[2], l, volume, maxDistance, st.globalVolume);
	}

	bool ownsChannelLocked() const {
		const PortAudioState& st = audioState();
		if (out == nullptr || block == nullptr) return false;
		if (out != st.outForChannels) return false;
		if (channel >= st.channelOwner.size()) return false;
		return st.channelOwner[channel] == this;
	}

	void applyGainLocked() {
		if (!ownsChannelLocked()) return;
		const TempestPortSound::Gain g = gainLocked();
		out->set(channel, g.left, g.right, 1.0f);
	}

	void registerActiveLocked() {
		if (registered) return;
		audioState().active.push_back(this);
		registered = true;
	}

	void unregisterActiveLocked() {
		if (!registered) return;
		auto& act = audioState().active;
		auto it = std::find(act.begin(), act.end(), this);
		if (it != act.end()) act.erase(it);
		registered = false;
	}

	void clearChannelOwnerLocked() {
		PortAudioState& st = audioState();
		if (out == st.outForChannels && channel < st.channelOwner.size() && st.channelOwner[channel] == this)
			st.channelOwner[channel] = nullptr;
	}

	void releasePlaybackLocked() {
		unregisterActiveLocked();
		PortAudioState& st = audioState();
		if (out != nullptr && block != nullptr) {
			if (out == st.outForChannels && channel < st.channelOwner.size() && st.channelOwner[channel] == this) {
				out->stop(channel);
				st.channelOwner[channel] = nullptr;
			}
			out->freeSamples(block);
		}
		block = nullptr;
		out = nullptr;
		playing = false;
		finished = true;
		paused = false;
	}

	static void updateActiveLocked() {
		PortAudioState& st = audioState();
		for (Impl* p : st.active)
			if (p != nullptr) p->applyGainLocked();
	}
};

SoundEffect::SoundEffect() : impl(new Impl()) {}
SoundEffect::SoundEffect(SoundDevice&, const Sound& src) : impl(new Impl()) {
	if (!src.data) return;
	impl->frequency = src.data->frequency;
	impl->channels = uint8_t(std::max<int>(1, src.data->format));
	impl->pcm.resize(src.data->byteSize);
	if (src.data->ptr && src.data->byteSize)
		std::memcpy(impl->pcm.data(), src.data->ptr.get(), src.data->byteSize);
	if (impl->frequency > 0) {
		uint64_t frames = impl->pcm.size() / (size_t(impl->channels) * 2u);
		impl->durationMs = frames * 1000u / impl->frequency;
	}
}
SoundEffect::SoundEffect(SoundDevice&, std::unique_ptr<SoundProducer>&& src) : impl(new Impl()) {
	impl->producer = std::move(src);
	impl->finished = true;
}
SoundEffect::SoundEffect(SoundEffect&& s) = default;
SoundEffect::~SoundEffect() {
	if (!impl) return;
	auto& st = Impl::audioState();
	std::lock_guard<std::recursive_mutex> lock(st.sync);
	impl->releasePlaybackLocked();
}
SoundEffect& SoundEffect::operator=(SoundEffect&& s) {
	if (this == &s) return *this;
	// unique_ptr::operator= would destroy the old Impl directly and leak the
	// linear-heap sample block while the DSP channel still references it.
	if (impl) {
		auto& st = Impl::audioState();
		std::lock_guard<std::recursive_mutex> lock(st.sync);
		impl->releasePlaybackLocked();
	}
	impl = std::move(s.impl);
	return *this;
}
void SoundEffect::play() {
	if (!impl || impl->pcm.empty() || impl->producer != nullptr) return;
	auto& st = Impl::audioState();
	std::lock_guard<std::recursive_mutex> lock(st.sync);
	impl->releasePlaybackLocked();
	impl->out = g_audioOut;
	impl->playing = false;
	impl->finished = true;
	impl->paused = false;
	if (impl->out == nullptr) return;

	const uint32_t nch = std::max<uint32_t>(1, impl->out->channels());
	if (st.outForChannels != impl->out) {
		st.outForChannels = impl->out;
		st.channelOwner.assign(nch, nullptr);
	} else if (st.channelOwner.size() < nch) {
		st.channelOwner.resize(nch, nullptr);
	}

	static uint32_t nextCh = 0;
	impl->channel = (nextCh++) % nch;
	if (impl->channel < st.channelOwner.size() && st.channelOwner[impl->channel] != nullptr &&
	    st.channelOwner[impl->channel] != impl.get()) {
		// The channel is stolen from an older effect: retire it now so it can
		// no longer overwrite the new effect's gains or stop its channel.
		st.channelOwner[impl->channel]->releasePlaybackLocked();
	}

	impl->block = impl->out->allocSamples(uint32_t(impl->pcm.size()));
	if (impl->block == nullptr) {
		impl->out = nullptr;
		return;
	}
	std::memcpy(impl->block, impl->pcm.data(), impl->pcm.size());
	const uint64_t frames = impl->pcm.size() / (size_t(impl->channels) * 2u);
	impl->out->publishSamples(impl->block, uint32_t(impl->pcm.size()));
	const TempestPortSound::Gain g = impl->gainLocked();
	impl->out->start(impl->channel, reinterpret_cast<const int16_t*>(impl->block), uint32_t(frames),
	                 impl->frequency, false, g.left, g.right, 1.0f);
	if (impl->channel < st.channelOwner.size()) st.channelOwner[impl->channel] = impl.get();
	impl->playing = true;
	impl->finished = false;
	impl->registerActiveLocked();
}
void SoundEffect::pause() { if (impl) impl->paused = true; }
bool SoundEffect::isEmpty() const { return !impl || impl->pcm.empty(); }
bool SoundEffect::isFinished() const {
	if (!impl) return true;
	auto& st = Impl::audioState();
	std::lock_guard<std::recursive_mutex> lock(st.sync);
	if (impl->out && impl->block) {
		if (impl->out->playing(impl->channel)) return false;
		impl->finished = true;
		impl->playing = false;
		impl->unregisterActiveLocked();
		impl->clearChannelOwnerLocked();
		return true;
	}
	return impl->finished;
}
uint64_t SoundEffect::timeLength() const { return impl ? impl->durationMs : 0; }
uint64_t SoundEffect::currentTime() const { return 0; }
void SoundEffect::setPosition(const Vec3& p) { setPosition(p.x, p.y, p.z); }
void SoundEffect::setPosition(float x, float y, float z) {
	if (!impl) return;
	auto& st = Impl::audioState();
	std::lock_guard<std::recursive_mutex> lock(st.sync);
	impl->pos[0] = x; impl->pos[1] = y; impl->pos[2] = z;
	impl->positional = true;
	if (impl->producer == nullptr) impl->applyGainLocked();
}
void SoundEffect::setMaxDistance(float d) {
	if (!impl) return;
	auto& st = Impl::audioState();
	std::lock_guard<std::recursive_mutex> lock(st.sync);
	impl->maxDistance = d;
	if (impl->producer == nullptr) impl->applyGainLocked();
}
void SoundEffect::setVolume(float val) {
	if (!impl) return;
	auto& st = Impl::audioState();
	std::lock_guard<std::recursive_mutex> lock(st.sync);
	impl->volume = val;
	if (impl->producer == nullptr) impl->applyGainLocked();
}
float SoundEffect::volume() const { return impl ? impl->volume : 0.f; }
Vec3 SoundEffect::position() const {
	return impl ? Vec3(impl->pos[0], impl->pos[1], impl->pos[2]) : Vec3();
}
float SoundEffect::x() const { return impl ? impl->pos[0] : 0.f; }
float SoundEffect::y() const { return impl ? impl->pos[1] : 0.f; }
float SoundEffect::z() const { return impl ? impl->pos[2] : 0.f; }

struct SoundDevice::Data {};
SoundDevice::SoundDevice() : data(new Data()) {}
SoundDevice::SoundDevice(std::string_view) : data(new Data()) {}
SoundDevice::~SoundDevice() = default;
std::vector<SoundDevice::Props> SoundDevice::devices() { return {}; }
void* SoundDevice::context() { return nullptr; }
SoundEffect SoundDevice::load(const char*) { return SoundEffect(); }
SoundEffect SoundDevice::load(IDevice& input) {
	Sound snd(input);
	return load(snd);
}
SoundEffect SoundDevice::load(const Sound& snd) { return SoundEffect(*this, snd); }
SoundEffect SoundDevice::load(std::unique_ptr<SoundProducer>&& p) { return SoundEffect(*this, std::move(p)); }
void SoundDevice::process() {}
void SoundDevice::suspend() {}
void SoundDevice::setListenerPosition(const Vec3& p) { setListenerPosition(p.x, p.y, p.z); }
void SoundDevice::setListenerPosition(float x, float y, float z) {
	auto& st = SoundEffect::Impl::audioState();
	std::lock_guard<std::recursive_mutex> lock(st.sync);
	st.listenerPos[0] = x; st.listenerPos[1] = y; st.listenerPos[2] = z;
	SoundEffect::Impl::updateActiveLocked();
}
void SoundDevice::setListenerDirection(const Vec3& front, const Vec3& up) {
	setListenerDirection(front.x, front.y, front.z, up.x, up.y, up.z);
}
void SoundDevice::setListenerDirection(float fx, float fy, float fz, float ux, float uy, float uz) {
	auto& st = SoundEffect::Impl::audioState();
	std::lock_guard<std::recursive_mutex> lock(st.sync);
	st.listenerFront[0] = fx; st.listenerFront[1] = fy; st.listenerFront[2] = fz;
	st.listenerUp[0] = ux; st.listenerUp[1] = uy; st.listenerUp[2] = uz;
	SoundEffect::Impl::updateActiveLocked();
}
void SoundDevice::setGlobalVolume(float v) {
	auto& st = SoundEffect::Impl::audioState();
	std::lock_guard<std::recursive_mutex> lock(st.sync);
	st.globalVolume = TempestPortSound::clampVolume(v);
	SoundEffect::Impl::updateActiveLocked();
}

#ifdef __3DS__
namespace {
void fillTextureFromDds3ds(PortTexture& t, const uint8_t* raw, size_t size) {
	uint32_t w = 1, h = 1;
	TextureFormat frm = TextureFormat::RGBA8;
	static const uint8_t grey[4] = {0x80, 0x80, 0x80, 0x80};
	const uint8_t* body = grey;
	size_t bodySize = 4;
	if (raw != nullptr && size >= 128 && std::memcmp(raw, "DDS ", 4) == 0) {
		uint32_t mips = 1, fourcc = 0;
		std::memcpy(&h, raw + 12, 4);
		std::memcpy(&w, raw + 16, 4);
		std::memcpy(&mips, raw + 28, 4);
		std::memcpy(&fourcc, raw + 84, 4);
		if (fourcc == 0x31545844u) frm = TextureFormat::DXT1;
		// DXT2/DXT4 have the same block layout as DXT3/DXT5 (only the alpha
		// premultiplication convention differs); decode them with the matching
		// block format instead of treating the body as raw RGBA8.
		else if (fourcc == 0x32545844u || fourcc == 0x33545844u) frm = TextureFormat::DXT3;
		else if (fourcc == 0x34545844u || fourcc == 0x35545844u) frm = TextureFormat::DXT5;
		else {
			uint32_t bitCount = 0;
			std::memcpy(&bitCount, raw + 88, 4);
			if (bitCount == 32) frm = TextureFormat::RGBA8;
			else if (bitCount == 24) frm = TextureFormat::RGB8;
			else if (bitCount == 8) frm = TextureFormat::R8;
		}
		(void)mips;
		w = std::max(1u, w);
		h = std::max(1u, h);
		body = raw + 128;
		bodySize = size - 128;
	}
	t.w = w; t.h = h; t.d = 1; t.mips = 1; t.frm = frm;
	t.etc.clear(); t.ogTex = nullptr; t.ogTexFailed = false;
	t.etcW = t.etcH = 0; t.etcAlpha = false;

	uint32_t h1 = 2166136261u, h2 = 0x9e3779b9u;
	auto mixWord = [&](uint32_t v) {
		h1 = (h1 ^ v) * 16777619u;
		h2 ^= v + 0x7f4a7c15u + (h2 << 6) + (h2 >> 2);
		h2 = (h2 << 13) | (h2 >> 19);
	};
	mixWord(w); mixWord(h); mixWord(uint32_t(frm)); mixWord(uint32_t(bodySize));
	size_t i = 0;
	for (; i + 4 <= bodySize; i += 4) {
		uint32_t v = uint32_t(body[i]) | (uint32_t(body[i + 1]) << 8) |
		             (uint32_t(body[i + 2]) << 16) | (uint32_t(body[i + 3]) << 24);
		mixWord(v);
	}
	for (; i < bodySize; ++i) mixWord(body[i]);
	t.etcKey[0] = w; t.etcKey[1] = h; t.etcKey[2] = h1; t.etcKey[3] = h2;

	t.etcOnDisk = loadEtcCache(t.etcKey, t, true);
	if (!t.etcOnDisk) {
		std::vector<uint8_t> rgba;
		uint32_t dw = 0, dh = 0;
		if (decodePortPixels(body, bodySize, w, h, frm, rgba, dw, dh)) {
			encodeEtc1Texture(t, rgba.data(), dw, dh);
		} else {
			const uint8_t white[4] = {255, 255, 255, 255};
			encodeEtc1Texture(t, white, 1, 1);
		}
		t.etcOnDisk = saveEtcCache(t.etcKey, t);
		if (t.etcOnDisk) std::vector<uint8_t>().swap(t.etc);
	}
}
} // namespace

PortTexture* makeTextureFromDds3ds(const uint8_t* raw, size_t size) {
	auto* t = new PortTexture();
	fillTextureFromDds3ds(*t, raw, size);
	return t;
}

static Texture2d makeLazyTexture3dsImpl(const void* resolvedNode, uint32_t w, uint32_t h,
                                        uint32_t format, PortEngine::LazyTexLoader loader) {
	auto* t = new PortTexture();
	t->w = std::max(1u, w);
	t->h = std::max(1u, h);
	t->d = 1;
	t->mips = 1;
	t->frm = TextureFormat(format);
#ifdef __3DS__
	t->lazy = true;
	t->lazyNode = resolvedNode;
	t->lazyLoader = loader;
#endif
	AbstractGraphicsApi::PTexture p(t);
	return Texture2d(std::move(p), t->w, t->h, 1, t->frm);
}
#endif
} // namespace Tempest

namespace PortEngine {
#ifdef __3DS__
Tempest::Texture2d textureFromDds3ds(const void* data, size_t size) {
	Tempest::g_ddsOverride.data = data;
	Tempest::g_ddsOverride.size = size;
	static Tempest::Pixmap emptyPm;
	Tempest::Texture2d res = device().texture(emptyPm, false);
	Tempest::g_ddsOverride = {};
	return res;
}

Tempest::Texture2d createLazyTexture3ds(const void* resolvedNode, uint32_t w, uint32_t h,
                                        uint32_t format, LazyTexLoader loader) {
	return Tempest::makeLazyTexture3dsImpl(resolvedNode, w, h, format, loader);
}
#endif
void setAudioOut(g3::AudioOut* out) { Tempest::g_audioOut = out; }
g3::AudioOut* audioOut() { return Tempest::g_audioOut; }
RenderStats renderStats() { return Tempest::g_stats; }
void setRenderStats(const RenderStats& stats) { Tempest::g_stats = stats; }
const uint8_t* tempestBufferData(const Tempest::StorageBuffer& buf, size_t* size, std::vector<uint8_t>* scratch) {
	if (size) *size = 0;
#ifdef __3DS__
	{
		std::lock_guard<std::recursive_mutex> lock(Tempest::g_bufferSync);
		auto it = Tempest::g_cpuStorage.find(&buf);
		if (it != Tempest::g_cpuStorage.end()) {
			if (size) *size = it->second.second;
			return static_cast<const uint8_t*>(it->second.first);
		}
	}
#endif
	auto* pb = dynamic_cast<Tempest::PortBuffer*>(buf.impl.impl.handler);
	if (pb == nullptr) return nullptr;
#ifdef __3DS__
	std::lock_guard<std::recursive_mutex> lock(Tempest::g_bufferSync);
	if (pb->store && scratch) {
		scratch->resize(pb->length);
		if (!pb->store->load(pb->offset, scratch->data(), pb->length)) return nullptr;
		if (size) *size = pb->length;
		return scratch->data();
	}
	if (!pb->restore()) return nullptr;
#endif
	if (size) *size = pb->bytes.size();
	return pb->bytes.data();
}
g3::gfx::Texture* tempestTextureGfx(const Tempest::Texture2d* tex) {
	if (tex == nullptr || tex->impl.handler == nullptr) return nullptr;
	auto* pt = dynamic_cast<Tempest::PortTexture*>(tex->impl.handler);
	if (pt == nullptr) return nullptr;
	return Tempest::portOgTexture(pt);
}
void bindCpuStorage(const Tempest::StorageBuffer& buf, const void* data, size_t size) {
#ifdef __3DS__
	std::lock_guard<std::recursive_mutex> lock(Tempest::g_bufferSync);
	if (data) Tempest::g_cpuStorage[&buf] = {data, size};
	else Tempest::g_cpuStorage.erase(&buf);
#else
	(void)buf; (void)data; (void)size;
#endif
}
void setTextureCacheDir(const std::string& dir) {
	Tempest::g_texCacheDir = dir;
#ifdef __3DS__
	std::lock_guard<std::recursive_mutex> lock(Tempest::g_bufferSync);
	Tempest::g_meshStore = std::make_shared<Tempest::MeshStore>();
	if (!dir.empty()) {
		Tempest::g_meshStore->file = std::fopen((dir + ".mesh.tmp").c_str(), "w+b");
		if (Tempest::g_meshStore->file) {
			Tempest::g_meshStore->ioBuf.resize(16 * 1024);
			std::setvbuf(Tempest::g_meshStore->file, Tempest::g_meshStore->ioBuf.data(), _IOFBF,
			             Tempest::g_meshStore->ioBuf.size());
		}
	}
	ogDiag("mesh store open=%d", int(Tempest::g_meshStore->file != nullptr));
#endif
}
void setSceneCamera(float x, float y, float z) {
	Tempest::g_camPos[0] = x;
	Tempest::g_camPos[1] = y;
	Tempest::g_camPos[2] = z;
	Tempest::g_camValid = true;
}
} // namespace PortEngine
