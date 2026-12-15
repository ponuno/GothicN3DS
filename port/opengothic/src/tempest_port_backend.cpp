// Port engine adapter: Tempest Device/Texture/Pixmap/CommandBuffer/Sound
// implemented on top of the port's platform services instead of a headless
// no-op. Rendering targets are real CPU surfaces (readable as images), and
// sound effects play through the port's g3::AudioOut interface.
#include "port_engine.h"
#include "audio.h"

#include <Tempest/AbstractGraphicsApi>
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

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace Tempest {

namespace {

// ---- CPU-backed AbstractGraphicsApi resources -----------------------------
struct PortTexture final : AbstractGraphicsApi::Texture {
	uint32_t w = 1, h = 1, d = 1, mips = 1;
	TextureFormat frm = TextureFormat::RGBA8;
	std::vector<uint8_t> bytes;
	uint32_t mipCount() const override { return mips; }
	NonUniqResId syncId() const override { return I_All; }
};

struct PortShader final : AbstractGraphicsApi::Shader {};
struct PortPipeline final : AbstractGraphicsApi::Pipeline {
	IVec3 workGroupSize() const override { return IVec3(1, 1, 1); }
	size_t sizeofBuffer(size_t, size_t) const override { return 0; }
};
struct PortCompPipeline final : AbstractGraphicsApi::CompPipeline {
	IVec3 workGroupSize() const override { return IVec3(1, 1, 1); }
	size_t sizeofBuffer(size_t, size_t) const override { return 0; }
};
struct PortDescArray final : AbstractGraphicsApi::DescArray {};

struct PortBuffer final : AbstractGraphicsApi::Buffer {
	std::vector<uint8_t> bytes;
	void update(const void* data, size_t off, size_t size) override {
		if (off + size > bytes.size()) bytes.resize(off + size);
		if (size && data) std::memcpy(bytes.data() + off, data, size);
	}
	void read(void* data, size_t off, size_t size) override {
		if (!data) return;
		if (off >= bytes.size()) { std::memset(data, 0, size); return; }
		size_t n = std::min(size, bytes.size() - off);
		std::memcpy(data, bytes.data() + off, n);
		if (n < size) std::memset(static_cast<uint8_t*>(data) + n, 0, size - n);
	}
};

struct PortCommandBuffer final : AbstractGraphicsApi::CommandBuffer {
	bool recording = false;
	AbstractGraphicsApi::Texture* colorTarget = nullptr;
	AbstractGraphicsApi::Texture* depthTarget = nullptr;
	Vec4 clearColor = {};
	AbstractGraphicsApi::Texture* bindTex[32] = {};

	void blitFullscreen() {
		auto* dst = dynamic_cast<PortTexture*>(colorTarget);
		if (dst == nullptr || dst->bytes.empty()) return;
		PortTexture* src = nullptr;
		for (size_t i = 0; i < 32; ++i) {
			auto* t = dynamic_cast<PortTexture*>(bindTex[i]);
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

	void beginRendering(const Detail::FrameBufferDesc& fbo, size_t fboSize, uint32_t, uint32_t) override {
		if (recording == false) recording = true;
		colorTarget = fboSize > 0 ? fbo.att[0] : nullptr;
		for (size_t i = 0; i < fboSize; ++i) {
			if (fbo.desc[i].load != Tempest::AccessOp::Clear) continue;
			auto* tex = dynamic_cast<PortTexture*>(fbo.att[i]);
			if (tex == nullptr) continue;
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
			for (size_t px = 0; px < pixels; ++px)
				for (size_t ch = 0; ch < bpp; ++ch)
					tex->bytes[px * bpp + ch] = rgba[ch < 4 ? ch : 3];
		}
	}
	void endRendering() override {}
	void barrier(const AbstractGraphicsApi::SyncDesc&, const AbstractGraphicsApi::BarrierDesc*, size_t) override {}
	void generateMipmap(AbstractGraphicsApi::Texture&, uint32_t, uint32_t, uint32_t) override {}
	void copy(AbstractGraphicsApi::Buffer&, size_t, AbstractGraphicsApi::Texture&, uint32_t, uint32_t, uint32_t) override {}
	bool isRecording() const override { return recording; }
	void begin() override { recording = true; }
	void end() override { recording = false; }
	void reset() override { recording = false; }
	void setPipeline(AbstractGraphicsApi::Pipeline&) override {}
	void setComputePipeline(AbstractGraphicsApi::CompPipeline&) override {}
	void setBinding(size_t id, AbstractGraphicsApi::Texture* tex, uint32_t, const ComponentMapping&, const Sampler&) override {
		if (id < 32) bindTex[id] = tex;
	}
	void setBinding(size_t id, AbstractGraphicsApi::Buffer*, size_t) override {
		if (id < 32) bindTex[id] = nullptr;
	}
	void setBinding(size_t id, AbstractGraphicsApi::DescArray*) override {
		if (id < 32) bindTex[id] = nullptr;
	}
	void setBinding(size_t id, AbstractGraphicsApi::AccelerationStructure*) override {
		if (id < 32) bindTex[id] = nullptr;
	}
	void setBinding(size_t, const Sampler&) override {}
	void setPushData(const void*, size_t) override {}
	void setDebugMarker(std::string_view) override {}
	void setViewport(const Rect&) override {}
	void setScissor(const Rect&) override {}
	void dispatchMesh(size_t, size_t, size_t) override {}
	void dispatchMeshIndirect(const AbstractGraphicsApi::Buffer&, size_t) override {}
	void draw(const AbstractGraphicsApi::Buffer* vbo, size_t, size_t, size_t vertexCount, size_t, size_t) override {
		if (vbo == nullptr && vertexCount >= 3) blitFullscreen();
	}
	void drawIndexed(const AbstractGraphicsApi::Buffer*, size_t, size_t, const AbstractGraphicsApi::Buffer&, Detail::IndexClass, size_t, size_t, size_t, size_t) override {}
	void drawIndirect(const AbstractGraphicsApi::Buffer&, size_t) override {}
	void dispatch(size_t, size_t, size_t) override {}
	void dispatchIndirect(const AbstractGraphicsApi::Buffer&, size_t) override {}
};

size_t bytesFor(TextureFormat f, uint32_t w, uint32_t h, uint32_t d, uint32_t mips) {
	(void)mips;
	return std::max<size_t>(1, size_t(w) * size_t(h) * size_t(d)) * std::max<size_t>(1, Pixmap::bppForFormat(f));
}

} // namespace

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
	auto* t = new PortTexture();
	t->w = std::max(1u, pm.w()); t->h = std::max(1u, pm.h()); t->d = 1; t->mips = 1;
	t->frm = pm.format() == TextureFormat::Undefined ? TextureFormat::RGBA8 : pm.format();
	const size_t want = bytesFor(t->frm, t->w, t->h, 1, 1);
	t->bytes.assign(want, 0);
	if (pm.data() && pm.dataSize()) std::memcpy(t->bytes.data(), pm.data(), std::min(want, pm.dataSize()));
	AbstractGraphicsApi::PTexture p(t);
	return Texture2d(std::move(p), t->w, t->h, 1, t->frm);
}

Attachment Device::attachment(TextureFormat frm, const uint32_t w, const uint32_t h, const bool) {
	auto* t = new PortTexture();
	t->w = std::max(1u, w); t->h = std::max(1u, h); t->d = 1; t->mips = 1;
	t->frm = frm == TextureFormat::Undefined ? TextureFormat::RGBA8 : frm;
	t->bytes.assign(bytesFor(t->frm, t->w, t->h, 1, 1), 0);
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
	t->frm = frm; t->bytes.assign(size_t(t->w) * t->h * 4, 0);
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
	t->frm = frm; t->bytes.assign(bytesFor(frm, t->w, t->h, 1, 1), 0);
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
	t->frm = frm; t->bytes.assign(bytesFor(frm, t->w, t->h, t->d, 1), 0);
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

Shader Device::shader(RFile&) { return shader(nullptr, 0); }
Shader Device::shader(const char*) { return shader(nullptr, 0); }
Shader Device::shader(const char16_t*) { return shader(nullptr, 0); }
Shader Device::shader(const void*, const size_t) {
	AbstractGraphicsApi::PShader p(new PortShader());
	return Shader(*this, std::move(p));
}

RenderPipeline Device::pipeline(Topology, const RenderState&, const Shader&, const Shader&) {
	AbstractGraphicsApi::PPipeline p(new PortPipeline());
	return RenderPipeline(std::move(p));
}
RenderPipeline Device::pipeline(Topology, const RenderState&, const Shader&, const Shader&, const Shader&, const Shader&) {
	AbstractGraphicsApi::PPipeline p(new PortPipeline());
	return RenderPipeline(std::move(p));
}
RenderPipeline Device::pipeline(Topology, const RenderState&, const Shader&, const Shader&, const Shader&) {
	AbstractGraphicsApi::PPipeline p(new PortPipeline());
	return RenderPipeline(std::move(p));
}
RenderPipeline Device::pipeline(const RenderState&, const Shader&, const Shader&, const Shader&) {
	AbstractGraphicsApi::PPipeline p(new PortPipeline());
	return RenderPipeline(std::move(p));
}
ComputePipeline Device::pipeline(const Shader&) {
	AbstractGraphicsApi::PCompPipeline p(new PortCompPipeline());
	return ComputePipeline(std::move(p));
}
const Builtin& Device::builtin() const { return builtins; }

Detail::VideoBuffer Device::createVideoBuffer(const void* data, size_t size, MemUsage, BufferHeap) {
	AbstractGraphicsApi::PBuffer buf(new PortBuffer());
	Detail::VideoBuffer vb(std::move(buf), size);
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
	std::vector<uint8_t> pcm;
	uint32_t frequency = 0;
	uint8_t channels = 1;
	float volume = 1.0f;
	float maxDistance = 0.0f;
	bool playing = false;
	bool finished = true;
	bool paused = false;
	uint32_t channel = 0;
	void* block = nullptr;
	g3::AudioOut* out = nullptr;
	uint64_t durationMs = 0;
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
SoundEffect::SoundEffect(SoundEffect&& s) = default;
SoundEffect::~SoundEffect() {
	if (impl && impl->out && impl->block) {
		impl->out->stop(impl->channel);
		impl->out->freeSamples(impl->block);
	}
}
SoundEffect& SoundEffect::operator=(SoundEffect&& s) = default;
void SoundEffect::play() {
	if (!impl || impl->pcm.empty()) return;
	impl->out = g_audioOut;
	impl->playing = true;
	impl->finished = false;
	impl->paused = false;
	if (impl->out) {
		static uint32_t nextCh = 0;
		impl->channel = (nextCh++) % std::max<uint32_t>(1, impl->out->channels());
		impl->block = impl->out->allocSamples(uint32_t(impl->pcm.size()));
		if (impl->block) {
			std::memcpy(impl->block, impl->pcm.data(), impl->pcm.size());
			uint64_t frames = impl->pcm.size() / (size_t(impl->channels) * 2u);
			impl->out->start(impl->channel, reinterpret_cast<const int16_t*>(impl->block), uint32_t(frames),
			                 impl->frequency, false, impl->volume, impl->volume, 1.0f);
		}
	}
}
void SoundEffect::pause() { if (impl) impl->paused = true; }
bool SoundEffect::isEmpty() const { return !impl || impl->pcm.empty(); }
bool SoundEffect::isFinished() const {
	if (!impl) return true;
	if (impl->out && impl->block) {
		if (impl->out->playing(impl->channel)) return false;
		impl->finished = true;
		return true;
	}
	return impl->finished;
}
uint64_t SoundEffect::timeLength() const { return impl ? impl->durationMs : 0; }
uint64_t SoundEffect::currentTime() const { return 0; }
void SoundEffect::setPosition(const Vec3&) {}
void SoundEffect::setPosition(float, float, float) {}
void SoundEffect::setMaxDistance(float d) { if (impl) impl->maxDistance = d; }
void SoundEffect::setVolume(float val) {
	if (!impl) return;
	impl->volume = val;
	if (impl->out && impl->block) impl->out->set(impl->channel, val, val, 1.0f);
}
float SoundEffect::volume() const { return impl ? impl->volume : 0.f; }
Vec3 SoundEffect::position() const { return Vec3(); }
float SoundEffect::x() const { return 0; }
float SoundEffect::y() const { return 0; }
float SoundEffect::z() const { return 0; }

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
SoundEffect SoundDevice::load(std::unique_ptr<SoundProducer>&&) { return SoundEffect(); }
void SoundDevice::process() {}
void SoundDevice::suspend() {}
void SoundDevice::setListenerPosition(const Vec3&) {}
void SoundDevice::setListenerPosition(float, float, float) {}
void SoundDevice::setListenerDirection(const Vec3&, const Vec3&) {}
void SoundDevice::setListenerDirection(float, float, float, float, float, float) {}
void SoundDevice::setGlobalVolume(float) {}

} // namespace Tempest

namespace PortEngine {
void setAudioOut(g3::AudioOut* out) { Tempest::g_audioOut = out; }
g3::AudioOut* audioOut() { return Tempest::g_audioOut; }
} // namespace PortEngine
