// Tests the port's Tempest engine adapter (CPU Device/Texture/Pixmap/
// CommandBuffer + AudioOut-backed Sound) without the OpenGothic game data.
#include "port_engine.h"
#include "audio_host.h"

#include <Tempest/Attachment>
#include <Tempest/CommandBuffer>
#include <Tempest/Device>
#include <Tempest/Encoder>
#include <Tempest/File>
#include <Tempest/MemReader>
#include <Tempest/Pixmap>
#include <Tempest/Sound>
#include <Tempest/SoundDevice>
#include <Tempest/SoundEffect>
#include <Tempest/Texture2d>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int gFailures = 0, gChecks = 0;
#define CHECK(cond)                                                     \
	do {                                                                \
		++gChecks;                                                      \
		if (!(cond)) {                                                  \
			++gFailures;                                                \
			std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
		}                                                               \
	} while (0)

int main(int argc, char** argv) {
	Tempest::Device& dev = PortEngine::device();

	// Pixmap -> Device texture -> readPixels round trip.
	Tempest::Pixmap pm(2, 2, Tempest::TextureFormat::RGBA8);
	auto* px = static_cast<uint8_t*>(pm.data());
	px[0] = 10; px[1] = 20; px[2] = 30; px[3] = 255;
	px[4] = 40; px[5] = 50; px[6] = 60; px[7] = 255;
	px[8] = 70; px[9] = 80; px[10] = 90; px[11] = 128;
	px[12] = 200; px[13] = 210; px[14] = 220; px[15] = 64;
	Tempest::Texture2d tex = dev.texture(pm);
	CHECK(!tex.isEmpty());
	CHECK(tex.w() == 2 && tex.h() == 2);
	Tempest::Pixmap back = dev.readPixels(tex);
	CHECK(back.w() == 2 && back.h() == 2 && back.format() == Tempest::TextureFormat::RGBA8);
	const auto* bp = static_cast<const uint8_t*>(back.data());
	CHECK(bp && std::memcmp(bp, px, 16) == 0);

	// Attachment render target + Pixmap PNG save (optional argv[1]).
	Tempest::Attachment att = dev.attachment(Tempest::TextureFormat::RGBA8, 4, 4, false);
	CHECK(!att.isEmpty());
	CHECK(att.w() == 4 && att.h() == 4);
	Tempest::Pixmap attPm = dev.readPixels(att);
	CHECK(attPm.w() == 4 && attPm.h() == 4);
	if (argc > 1) {
		pm.save(argv[1], "png");
		Tempest::RFile rd(argv[1]);
		CHECK(rd.size() > 8);
		uint8_t sig[8] = {};
		rd.read(sig, sizeof(sig));
		CHECK(sig[0] == 0x89 && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G');
	}

	// CommandBuffer creation and encoding entry points.
	Tempest::CommandBuffer cb = dev.commandBuffer();
	{
		Tempest::Encoder<Tempest::CommandBuffer> enc = cb.startEncoding(dev);
		enc.setViewport(0, 0, 4, 4);
		enc.setScissor(0, 0, 4, 4);
		enc.setDebugMarker("port-backend");
	}

	// WAV (16-bit mono 8000 Hz, 4 samples) through Sound -> SoundDevice ->
	// SoundEffect -> g3::HostAudio.
	static const uint8_t wav[] = {
		'R','I','F','F', 44,0,0,0, 'W','A','V','E',
		'f','m','t',' ', 16,0,0,0, 1,0, 1,0, 0x40,0x1F,0,0, 0x80,0x3E,0,0, 2,0, 16,0,
		'd','a','t','a', 8,0,0,0, 1,0, 2,0, 3,0, 4,0
	};
	Tempest::MemReader rd(wav, sizeof(wav));
	Tempest::Sound snd(rd);
	CHECK(!snd.isEmpty());
	CHECK(snd.byteSize() == 8);
	CHECK(snd.frequency() == 8000);

	g3::HostAudio audio;
	PortEngine::setAudioOut(&audio);
	Tempest::SoundDevice sd;
	Tempest::SoundEffect eff = sd.load(snd);
	CHECK(!eff.isEmpty());
	CHECK(eff.timeLength() == 0 || eff.timeLength() < 1000);
	eff.setVolume(0.5f);
	CHECK(eff.volume() == 0.5f);
	eff.play();
	CHECK(audio.startedCount() == 1);
	CHECK(audio.last().rate == 8000 && audio.last().frames == 4);
	CHECK(!eff.isFinished());
	audio.advance(1.0f);
	CHECK(eff.isFinished());
	PortEngine::setAudioOut(nullptr);

	std::printf("OpenGothic port backend: %d checks, %d failures\n", gChecks, gFailures);
	return gFailures ? 1 : 0;
}
