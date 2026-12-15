// Port engine boundary: headless Tempest implementation for the host harness.
//
// OpenGothic sources are compiled unmodified (g3og); this file supplies the
// subset of Tempest's engine API that they call, without a GPU/OS window.
// Rendering, input, and sound are no-ops here; the real port substitutes the
// PICA200/3DS backends behind this same boundary.
#include "port_engine.h"

#include <Tempest/AbstractGraphicsApi>
#include <Tempest/AccelerationStructure>
#include <Tempest/Application>
#include <Tempest/Attachment>
#include <Tempest/Brush>
#include <Tempest/Builtin>
#include <Tempest/CommandBuffer>
#include <Tempest/Device>
#include <Tempest/Dialog>
#include <Tempest/Event>
#include <Tempest/Fence>
#include <Tempest/Layout>
#include <Tempest/PaintDevice>
#include <Tempest/Painter>
#include <Tempest/Panel>
#include <Tempest/Pen>
#include <Tempest/Pixmap>
#include <Tempest/RenderPipeline>
#include <Tempest/Shortcut>
#include <Tempest/Sound>
#include <Tempest/SoundDevice>
#include <Tempest/SoundEffect>
#include <Tempest/Sprite>
#include <Tempest/SystemApi>
#include <Tempest/Texture2d>
#include <Tempest/TextureAtlas>
#include <Tempest/Timer>
#include <Tempest/UiOverlay>
#include <Tempest/VectorImage>
#include <Tempest/Sprite>
#include <Tempest/Font>
#include <Tempest/Widget>
#include <Tempest/Window>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <new>
#include <system_error>

namespace Tempest {

// ---- placeholder Device ---------------------------------------------------
// The harness never creates a backend; Device methods that OG code calls at
// startup are answered with empty handles. Device is allocated as zeroed
// storage so no backend-specific constructor is needed in this headless mode.
class HeadlessDevice {
public:
	alignas(Device) unsigned char storage[sizeof(Device)] = {};
};

static HeadlessDevice& headlessDeviceStorage() {
	static HeadlessDevice d;
	return d;
}

// (Device methods below deliberately ignore `this`; see port_engine.h.)

// ---- Pixmap ---------------------------------------------------------------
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
Pixmap::Pixmap(IDevice&) : impl(new Impl()) {}
Pixmap::Pixmap(const Pixmap& src) : impl(src.impl ? new Impl(*src.impl) : new Impl()) {}
Pixmap::Pixmap(Pixmap&& p) = default;
Pixmap& Pixmap::operator=(Pixmap&& p) = default;
Pixmap& Pixmap::operator=(const Pixmap& src) {
	if (this != &src) impl.reset(src.impl ? new Impl(*src.impl) : new Impl());
	return *this;
}
Pixmap::~Pixmap() = default;

void Pixmap::save(const char*, const char*) const {}
void Pixmap::save(ODevice&, const char*) const {}
uint32_t Pixmap::w() const { return impl ? impl->w : 0; }
uint32_t Pixmap::h() const { return impl ? impl->h : 0; }
uint32_t Pixmap::bpp() const { return uint32_t(bppForFormat(format())); }
uint32_t Pixmap::mipCount() const { return impl ? impl->mips : 0; }
bool Pixmap::isEmpty() const { return !impl || impl->w == 0 || impl->h == 0 || impl->px.empty(); }
const void* Pixmap::data() const { return impl ? impl->px.data() : nullptr; }
void* Pixmap::data() { return impl ? impl->px.data() : nullptr; }
size_t Pixmap::dataSize() const { return impl ? impl->px.size() : 0; }
TextureFormat Pixmap::format() const { return impl ? impl->frm : TextureFormat::Undefined; }
size_t Pixmap::bppForFormat(TextureFormat f) {
	switch (f) {
		case TextureFormat::R8: return 1;
		case TextureFormat::RG8: return 2;
		case TextureFormat::RGB8: return 3;
		case TextureFormat::RGBA8: return 4;
		case TextureFormat::R16: return 2;
		case TextureFormat::RG16: return 4;
		case TextureFormat::RGB16: return 6;
		case TextureFormat::RGBA16: case TextureFormat::R32F: return 8;
		case TextureFormat::RG32F: return 8;
		case TextureFormat::RGB32F: return 12;
		case TextureFormat::RGBA32F: return 16;
		case TextureFormat::R32U: return 4;
		case TextureFormat::RG32U: return 8;
		case TextureFormat::RGB32U: return 12;
		case TextureFormat::RGBA32U: return 16;
		case TextureFormat::Depth16: return 2;
		case TextureFormat::Depth24x8: case TextureFormat::Depth24S8: return 4;
		case TextureFormat::Depth32F: return 4;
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

// ---- Sound ----------------------------------------------------------------
Sound::Sound(IDevice&) {}
bool Sound::isEmpty() const { return !data; }
uint64_t Sound::timeLength() const { return 0; }
size_t Sound::byteSize() const { return data ? data->byteSize : 0; }

SoundProducer::SoundProducer(uint16_t f, uint16_t c) : frequency(f), channels(c) {}

struct SoundEffect::Impl {
	bool finished = true;
	float vol = 0.f;
};
SoundEffect::SoundEffect() : impl(new Impl()) {}
SoundEffect::SoundEffect(SoundEffect&& s) = default;
SoundEffect::~SoundEffect() = default;
SoundEffect& SoundEffect::operator=(SoundEffect&& s) = default;
void SoundEffect::play() {}
void SoundEffect::pause() {}
bool SoundEffect::isEmpty() const { return !impl; }
bool SoundEffect::isFinished() const { return true; }
uint64_t SoundEffect::timeLength() const { return 0; }
uint64_t SoundEffect::currentTime() const { return 0; }
void SoundEffect::setPosition(const Vec3&) {}
void SoundEffect::setPosition(float, float, float) {}
void SoundEffect::setMaxDistance(float) {}
void SoundEffect::setVolume(float) { if (impl) impl->vol = 0; }
float SoundEffect::volume() const { return 0; }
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
SoundEffect SoundDevice::load(IDevice&) { return SoundEffect(); }
SoundEffect SoundDevice::load(const Sound&) { return SoundEffect(); }
SoundEffect SoundDevice::load(std::unique_ptr<SoundProducer>&&) { return SoundEffect(); }
void SoundDevice::process() {}
void SoundDevice::suspend() {}
void SoundDevice::setListenerPosition(const Vec3&) {}
void SoundDevice::setListenerPosition(float, float, float) {}
void SoundDevice::setListenerDirection(const Vec3&, const Vec3&) {}
void SoundDevice::setListenerDirection(float, float, float, float, float, float) {}
void SoundDevice::setGlobalVolume(float) {}

// ---- 2D / painter ---------------------------------------------------------
Brush::Brush() {}
Brush::Brush(const Color& c, PaintDevice::Blend b) : color(c), blend(b) {}
Brush::Brush(const Texture2d& t, PaintDevice::Blend b, ClampMode c) : blend(b), clamp(c) { (void)t; }
Brush::Brush(const Texture2d& t, const Color& c, PaintDevice::Blend b, ClampMode cl) : color(c), blend(b), clamp(cl) { (void)t; }
Brush::Brush(const Sprite&, PaintDevice::Blend b) : blend(b) {}
Brush::Brush(const Sprite&, const Color& c, PaintDevice::Blend b) : color(c), blend(b) {}
Pen::Pen(const Color& c, PaintDevice::Blend b, float w) : color(c), blend(b), penW(w) {}

Painter::Painter(PaintEvent& ev, Mode) : dev(ev.device()), ta([&]() -> TextureAtlas& {
	// PaintEvent stores the atlas privately; this constructor is only used by
	// UI code that is a no-op in headless mode. We obtain it via the paint
	// event's viewport hack-free path: TextureAtlas is stored right after dev;
	// however to stay strictly within the public API we keep a process-wide
	// dummy atlas for headless painters.
	static TextureAtlas* dummy = nullptr;
	if (!dummy) {
		alignas(TextureAtlas) static unsigned char buf[sizeof(TextureAtlas)] = {};
		dummy = reinterpret_cast<TextureAtlas*>(buf);
	}
	return *dummy;
}()) {}
Painter::~Painter() {}
void Painter::setScissor(int, int, int, int) {}
void Painter::setBrush(const Brush&) {}
void Painter::setPen(const Pen&) {}
void Painter::setFont(const Font&) {}
void Painter::translate(int, int) {}
void Painter::rotate(float) {}
void Painter::pushState() {}
void Painter::popState() {}
void Painter::drawRect(int, int, int, int) {}
void Painter::drawRect(int, int, int, int, float, float, float, float) {}
void Painter::drawRect(int, int, int, int, int, int, int, int) {}
void Painter::drawLine(int, int, int, int) {}

TextureAtlas::TextureAtlas(Device& device) : device(device), alloc(provider) {}
TextureAtlas::~TextureAtlas() {}
void VectorImage::clear() {}
void VectorImage::Mesh::draw(Encoder<CommandBuffer>&) const {}
void VectorImage::Mesh::update(Device&, const VectorImage&, BufferHeap) {}
void VectorImage::addPoint(const PaintDevice::Point&) {}
void VectorImage::commitPoints() {}
void VectorImage::beginPaint(bool, uint32_t, uint32_t) {}
void VectorImage::endPaint() {}
size_t VectorImage::pushState() { return 0; }
void VectorImage::popState(size_t) {}
void VectorImage::setState(const TexPtr&, const Color&, TextureFormat, ClampMode) {}
void VectorImage::setState(const Sprite&, const Color&) {}
void VectorImage::setTopology(Topology) {}
void VectorImage::setBlend(const Blend) {}

// ---- UI -------------------------------------------------------------------
Size SizePolicy::maxWidgetSize() { return Size(0x7FFFFFFF, 0x7FFFFFFF); }
Sprite::Sprite() {}
FontElement::FontElement() {}
FontElement::FontElement(std::nullptr_t) {}
Layout::Layout() {}
Widget::Widget() {}
Widget::~Widget() {}
void Widget::setLayout(Layout* l) { lay = l; }
void Widget::setLayout(Orientation) noexcept {}
void Widget::setGeometry(int x, int y, int w, int h) { wrect = Rect(x, y, w, h); }
void Widget::resize(int w, int h) { wrect.w = w; wrect.h = h; }
void Widget::resize(const BasicSize<int>& s) { resize(s.w, s.h); }
void Widget::setPosition(int x, int y) { wrect.x = x; wrect.y = y; }
void Widget::setVisible(bool v) { wstate.visible = v; }
void Widget::setFocus(bool) {}
void Widget::setFocusPolicy(FocusPolicy f) { fcPolicy = f; }
void Widget::setCursorShape(CursorShape c) { wstate.cursor = c; }
void Widget::setMargins(const Margin& m) { marg = m; }
void Widget::setSizeHint(const BasicSize<int>& s) { szHint = s; }
void Widget::setSizePolicy(SizePolicyType t) { (void)t; }
void Widget::update() noexcept {}
void Widget::removeAllWidgets() { wx.clear(); }
Widget* Widget::takeWidget(Widget*) { return nullptr; }
Widget& Widget::implAddWidget(Widget* w, size_t) { if (w) { w->ow = this; wx.push_back(w); } return *w; }
Rect Widget::clientRect() const { return Rect(wrect.x, wrect.y, wrect.w, wrect.h); }
void Widget::paintEvent(PaintEvent&) {}
void Widget::dispatchPaintEvent(PaintEvent&) {}
void Widget::resizeEvent(SizeEvent&) {}
void Widget::mouseDownEvent(MouseEvent&) {}
void Widget::mouseUpEvent(MouseEvent&) {}
void Widget::mouseMoveEvent(MouseEvent&) {}
void Widget::mouseDragEvent(MouseEvent&) {}
void Widget::mouseWheelEvent(MouseEvent&) {}
void Widget::mouseDoubleClickEvent(MouseEvent&) {}
void Widget::mouseEnterEvent(MouseEvent&) {}
void Widget::mouseLeaveEvent(MouseEvent&) {}
void Widget::keyDownEvent(KeyEvent&) {}
void Widget::keyRepeatEvent(KeyEvent&) {}
void Widget::keyUpEvent(KeyEvent&) {}
void Widget::focusEvent(FocusEvent&) {}
void Widget::closeEvent(CloseEvent&) {}
void Widget::metricsEvent(DisplayMetricsEvent&) {}
void Widget::polishEvent(PolishEvent&) {}

Window::Window() {} // NOLINT
Window::Window(ShowMode) {}
Window::~Window() = default;
void Window::setWindowTitle(const char*) {}
void Window::setCursorPosition(const BasicPoint<int, 2>&) {}
void Window::setCursorPosition(int, int) {}
void Window::dispatchPaintEvent(VectorImage&, TextureAtlas&) {}
void Window::closeEvent(CloseEvent& e) { e.ignore(); }
void Window::render() {}

Panel::Panel() {}
void Panel::mouseDownEvent(MouseEvent&) {}
void Panel::paintEvent(PaintEvent&) {}
void Panel::mouseDragEvent(MouseEvent&) {}
void Panel::mouseMoveEvent(MouseEvent&) {}
void Panel::mouseUpEvent(MouseEvent&) {}
void Panel::mouseWheelEvent(MouseEvent&) {}
Dialog::Dialog() {}
Dialog::~Dialog() = default;
int Dialog::exec() { return 0; }
void Dialog::close() {}
void Dialog::closeEvent(CloseEvent& e) { e.ignore(); }
void Dialog::showEvent() {}
void Dialog::paintEvent(PaintEvent&) {}
void Dialog::keyDownEvent(KeyEvent&) {}
void Dialog::keyUpEvent(KeyEvent&) {}
void Dialog::paintShadow(PaintEvent&) {}

Shortcut::Shortcut(Widget& w, Event::Modifier md, KeyEvent::KeyType key) { m.owner = &w; m.modifier = md; m.key = key; }
Shortcut::Shortcut(Shortcut&& s) { m = s.m; s.m.owner = nullptr; }
Shortcut::~Shortcut() {}
Shortcut& Shortcut::operator=(Shortcut&& s) { m = s.m; s.m.owner = nullptr; return *this; }

Timer::Timer() {}
Timer::~Timer() {}
void Timer::start(uint64_t t) { m.interval = t; }
void Timer::stop() { m.running = false; }

bool Application::isRunning() { return false; }
void Application::processEvents() {}
void Application::sleep(const uint32_t) {}
uint64_t Application::tickCount() {
	using namespace std::chrono;
	static const auto t0 = steady_clock::now();
	return uint64_t(duration_cast<milliseconds>(steady_clock::now() - t0).count());
}
void SystemApi::exit() {}
void SystemApi::addOverlay(UiOverlay*) {}
bool SystemApi::isFullscreen(SystemApi::Window*) { return false; }
bool SystemApi::setAsFullscreen(SystemApi::Window*, bool) { return false; }
float SystemApi::uiScale(SystemApi::Window*) { return 1.f; }

UiOverlay::UiOverlay() {}
UiOverlay::~UiOverlay() = default;

// ---- Device methods (headless) -------------------------------------------
static AbstractGraphicsApi::Props g_nullProps;

Builtin::Builtin(Device& d) : device(d) {}
Device::Impl::Impl(AbstractGraphicsApi& a, std::string_view) : api(a) {}
Device::Impl::Impl(AbstractGraphicsApi& a, DeviceType) : api(a) {}
Device::Impl::~Impl() = default;
Device::Device(AbstractGraphicsApi& a) : api(a), impl(a, std::string_view()), dev(nullptr), builtins(*this) {}
Device::Device(AbstractGraphicsApi& a, std::string_view n) : api(a), impl(a, n), dev(nullptr), builtins(*this) {}
Device::Device(AbstractGraphicsApi& a, DeviceType t) : api(a), impl(a, t), dev(nullptr), builtins(*this) {}
Device::~Device() {}

void Device::waitIdle() {}
const Device::Props& Device::properties() const { return g_nullProps; }
Swapchain Device::swapchain(SystemApi::Window*) const { return Swapchain(nullptr); }
void Device::present(Swapchain&) {}
Fence Device::submit(const CommandBuffer&) { return Fence(); }
CommandBuffer Device::commandBuffer() { return CommandBuffer(); }
Pixmap Device::readPixels(const Texture2d&, uint32_t) { return Pixmap(); }
Texture2d Device::texture(const Pixmap&, const bool) { return Texture2d(); }
Attachment Device::attachment(TextureFormat, const uint32_t, const uint32_t, const bool) { return Attachment(); }
Attachment Device::attachment(TextureFormat, const Size, const bool) { return Attachment(); }
ZBuffer Device::zbuffer(TextureFormat, const uint32_t, const uint32_t) { return ZBuffer(); }
ZBuffer Device::zbuffer(TextureFormat, const Size) { return ZBuffer(); }
StorageImage Device::image2d(TextureFormat, const uint32_t, const uint32_t, const bool) { return StorageImage(); }
StorageImage Device::image2d(TextureFormat, const Size, const bool) { return StorageImage(); }
StorageImage Device::image3d(TextureFormat, const uint32_t, const uint32_t, const uint32_t, const bool) { return StorageImage(); }
DescriptorArray Device::descriptors(const std::vector<const StorageBuffer*>&) { return DescriptorArray(); }
DescriptorArray Device::descriptors(const std::vector<const Texture2d*>&) { return DescriptorArray(); }
AccelerationStructure Device::blas(const std::vector<RtGeometry>&) { return AccelerationStructure(); }
AccelerationStructure Device::blas(const RtGeometry*, size_t) { return AccelerationStructure(); }
AccelerationStructure Device::tlas(const std::vector<RtInstance>&) { return AccelerationStructure(); }
namespace {
struct HeadlessBuffer final : AbstractGraphicsApi::Buffer {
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
} // namespace

Detail::VideoBuffer Device::createVideoBuffer(const void* data, size_t size, MemUsage, BufferHeap) {
	AbstractGraphicsApi::PBuffer buf(new HeadlessBuffer());
	Detail::VideoBuffer vb(std::move(buf), size);
	if (size) vb.update(data, 0, size);
	return vb;
}

} // namespace Tempest

namespace PortEngine {
Tempest::Device& device() {
	// A placeholder AbstractGraphicsApi (never dereferenced by the headless
	// Device stubs) and a Device constructed with its default member values.
	alignas(Tempest::AbstractGraphicsApi) static unsigned char apiStorage[sizeof(Tempest::AbstractGraphicsApi)] = {};
	alignas(Tempest::Device) static unsigned char storage[sizeof(Tempest::Device)] = {};
	static Tempest::Device* dev = nullptr;
	if (dev == nullptr) {
		auto& api = *reinterpret_cast<Tempest::AbstractGraphicsApi*>(apiStorage);
		dev = new (storage) Tempest::Device(api);
	}
	return *dev;
}
} // namespace PortEngine
