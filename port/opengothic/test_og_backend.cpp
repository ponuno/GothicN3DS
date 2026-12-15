// Tests the port's Tempest engine adapter (CPU Device/Texture/Pixmap/
// CommandBuffer + AudioOut-backed Sound) without the OpenGothic game data.
#include "port_engine.h"
#include "pak_vfs.h"
#include "commandline.h"
#include "resources.h"
#include "audio_host.h"
#include "g3ds/base.h"
#include "g3ds/pak.h"
#include "g3ds/tex.h"

#include <Tempest/Attachment>
#include <Tempest/CommandBuffer>
#include <Tempest/Device>
#include <Tempest/Encoder>
#include <Tempest/File>
#include <Tempest/MemReader>
#include <Tempest/Pixmap>
#include <Tempest/RenderState>
#include <Tempest/Sound>
#include <Tempest/SoundDevice>
#include <Tempest/SoundEffect>
#include <Tempest/StorageBuffer>
#include <Tempest/Texture2d>
#include <Tempest/ZBuffer>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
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

	// OpenGothic-style main material draw: named shaders + storage-buffer scene
	// data -> CPU visibility payload -> real gfx_soft triangle rasterization ->
	// OpenGothic tonemapping pass copies the scene into the result attachment.
	{
		constexpr int W = 400, H = 240;
		std::vector<float> sceneWords(1140 / 4, 0.0f);
		sceneWords[0] = 1.0f; sceneWords[5] = 1.0f; sceneWords[10] = 1.0f; sceneWords[15] = 1.0f; // viewProject
		sceneWords[864 / 4 + 0] = 0.0f; sceneWords[864 / 4 + 1] = 0.0f; sceneWords[864 / 4 + 2] = 1.0f; // sunDir
		sceneWords[880 / 4 + 0] = 1.0f; sceneWords[880 / 4 + 1] = 1.0f; sceneWords[880 / 4 + 2] = 1.0f; // ambient
		sceneWords[896 / 4 + 0] = 1.0f; sceneWords[896 / 4 + 1] = 1.0f; sceneWords[896 / 4 + 2] = 1.0f; // sunColor
		Tempest::StorageBuffer scene = dev.ssbo(sceneWords.data(), sceneWords.size() * sizeof(float));
		const uint32_t payloadWords[4] = {0, 0, 0, 0};
		Tempest::StorageBuffer payload = dev.ssbo(payloadWords, sizeof(payloadWords));
		const float instWords[16] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0};
		Tempest::StorageBuffer instances = dev.ssbo(instWords, sizeof(instWords));
		const uint8_t bucketWords[64] = {};
		Tempest::StorageBuffer buckets = dev.ssbo(bucketWords, sizeof(bucketWords));
		std::vector<uint8_t> ibo8(64 * 4, 0);
		ibo8[0] = 0; ibo8[1] = 1; ibo8[2] = 2;
		ibo8[63 * 4 + 2] = 1; ibo8[63 * 4 + 3] = 3; // sentinel: 1 primitive, 3 vertices
		Tempest::StorageBuffer ibo = dev.ssbo(ibo8.data(), ibo8.size());
		std::vector<float> verts(64 * 9, 0.0f);
		auto setV = [&](int i, float x, float y, float z, float u, float v) {
			float* p = verts.data() + size_t(i) * 9;
			p[0] = x; p[1] = y; p[2] = z;
			p[3] = 0; p[4] = 0; p[5] = 1;
			p[6] = u; p[7] = v; p[8] = 0;
		};
		setV(0, -0.5f, -0.5f, 0.5f, 0.0f, 0.0f);
		setV(1, 0.0f, 0.5f, 0.5f, 0.5f, 1.0f);
		setV(2, 0.5f, -0.5f, 0.5f, 1.0f, 0.0f);
		Tempest::StorageBuffer vbo = dev.ssbo(verts.data(), verts.size() * sizeof(float));
		const uint32_t indWords[5] = {192, 1, 0, 0, 0};
		Tempest::StorageBuffer indirect = dev.ssbo(indWords, sizeof(indWords));
		Tempest::Pixmap texPm(2, 2, Tempest::TextureFormat::RGBA8);
		for (int i = 0; i < 4; ++i) {
			auto* p = static_cast<uint8_t*>(texPm.data()) + i * 4;
			p[0] = 230; p[1] = 90; p[2] = 40; p[3] = 255;
		}
		Tempest::Texture2d tex = dev.texture(texPm);
		const char* vsn = "main_obj_slot.vert.sprv";
		const char* fsn = "main_obj_g_slot.frag.sprv";
		const char* tvn = "triangle.vert.sprv";
		const char* tfn = "tonemapping.frag.sprv";
		Tempest::Shader vs = dev.shader(vsn, std::strlen(vsn));
		Tempest::Shader fs = dev.shader(fsn, std::strlen(fsn));
		Tempest::Shader tvs = dev.shader(tvn, std::strlen(tvn));
		Tempest::Shader tfs = dev.shader(tfn, std::strlen(tfn));
		Tempest::RenderState rs;
		Tempest::RenderPipeline matPipe = dev.pipeline(Tempest::Triangles, rs, vs, fs);
		Tempest::RenderPipeline tonePipe = dev.pipeline(Tempest::Triangles, Tempest::RenderState(), tvs, tfs);
		Tempest::Attachment gbufD = dev.attachment(Tempest::TextureFormat::RGBA8, W, H, false);
		Tempest::Attachment gbufN = dev.attachment(Tempest::TextureFormat::R32U, W, H, false);
		Tempest::ZBuffer zb = dev.zbuffer(Tempest::TextureFormat::Depth32F, W, H);
		Tempest::Attachment result = dev.attachment(Tempest::TextureFormat::RGBA8, W, H, false);
		Tempest::CommandBuffer gcb = dev.commandBuffer();
		{
			auto enc = gcb.startEncoding(dev);
			enc.setFramebuffer({{gbufD, Tempest::Vec4(), Tempest::Preserve}, {gbufN, Tempest::Vec4(), Tempest::Preserve}},
			                   {zb, Tempest::Preserve, Tempest::Preserve});
			enc.setPipeline(matPipe);
			enc.setBinding(0, scene);
			enc.setBinding(1, payload);
			enc.setBinding(2, instances);
			enc.setBinding(3, buckets);
			enc.setBinding(4, ibo);
			enc.setBinding(5, vbo);
			enc.setBinding(6, tex);
			enc.drawIndirect(indirect, 0);
			enc.setFramebuffer({{result, Tempest::Discard, Tempest::Preserve}});
			enc.setPipeline(tonePipe);
			enc.draw(nullptr, 0, 3);
		}
		Tempest::Pixmap frame = dev.readPixels(result);
		CHECK(frame.w() == W && frame.h() == H);
		const auto* px = static_cast<const uint8_t*>(frame.data());
		const uint8_t* center = px + (size_t(H / 2) * W + W / 2) * 4;
		CHECK(!(center[0] == 58 && center[1] == 86 && center[2] == 128)); // not the sky clear colour
		CHECK(center[0] > center[2]);
		const auto st = PortEngine::renderStats();
		CHECK(st.sceneDrawCalls == 1);
		CHECK(st.sceneTriangles == 1);
		CHECK(st.fullscreenPasses == 1);
	}

	// G3PK data.pak with a vfs/ tree -> materialiser -> unmodified OpenGothic
	// Resources mounts the extracted tree and reads the file through ZenKit Vfs.
	{
		namespace fs = std::filesystem;
		std::string gRoot;
		for (int i = 1; i + 1 < argc; ++i)
			if (std::strcmp(argv[i], "-g") == 0) gRoot = argv[i + 1];
		const fs::path root = gRoot.empty() ? (fs::temp_directory_path() / "g3ds_og_pakvfs_test") : fs::path(gRoot);
		std::error_code ec;
		fs::remove_all(root, ec);
		fs::create_directories(root, ec);
		const std::string pakPath = (root / "bridge.pak").string();
		const char payloadText[] = "hello-pak-vfs";
		const uint32_t textSize = uint32_t(sizeof(payloadText) - 1);
		const std::string entryName = "vfs/_work/Data/Probe.TXT";
		g3::PakHeader h {};
		h.magic = g3::PAK_MAGIC;
		h.version = g3::PAK_VERSION;
		h.entryCount = 1;
		h.tableOffset = uint32_t(sizeof(g3::PakHeader) + ((textSize + 3) & ~3u));
		h.namesOffset = h.tableOffset + uint32_t(sizeof(g3::PakEntry));
		h.namesSize = uint32_t(entryName.size() + 1);
		g3::PakEntry e {};
		e.hash = g3::hashName(entryName.c_str());
		e.offset = uint32_t(sizeof(g3::PakHeader));
		e.packedSize = textSize;
		e.size = textSize;
		e.type = g3::ASSET_BLOB;
		e.codec = g3::PAK_RAW;
		e.nameOffset = 0;
		FILE* f = std::fopen(pakPath.c_str(), "wb");
		CHECK(f != nullptr);
		if (f != nullptr) {
			std::fwrite(&h, sizeof(h), 1, f);
			std::fwrite(payloadText, 1, textSize, f);
			const char pad[4] = {};
			std::fwrite(pad, 1, (4 - (textSize & 3)) & 3, f);
			std::fwrite(&e, sizeof(e), 1, f);
			std::fwrite(entryName.c_str(), 1, entryName.size() + 1, f);
			std::fclose(f);
		}
		uint32_t nEntries = 0;
		CHECK(PortEngine::dataPakHasVfs(pakPath.c_str(), &nEntries));
		CHECK(nEntries == 1);
		const std::string dest = root.string();
		PortEngine::PakVfsStats st;
		std::string err;
		CHECK(PortEngine::materializeDataPakVfs(pakPath.c_str(), dest, &st, &err));
		CHECK(st.entries == 1 && st.bytes == textSize);
		{
			std::ifstream in((root / "_work" / "Data" / "Probe.TXT").string(), std::ios::binary);
			std::string got((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			CHECK(got == "hello-pak-vfs");
		}
		// Baked ASSET_TEXTURE -> DDS in the VFS tree -> OpenGothic Resources.
		const std::string texPakPath = (root / "baked_tex.pak").string();
		g3::TexHeader texHeader {};
		uint8_t texData[32] = {};
		g3::texSolid(200, 100, 50, texHeader, texData);
		std::vector<uint8_t> texPayload(sizeof(texHeader) + sizeof(texData));
		std::memcpy(texPayload.data(), &texHeader, sizeof(texHeader));
		std::memcpy(texPayload.data() + sizeof(texHeader), texData, sizeof(texData));
		const std::string texEntry = "tex/syn_probe";
		g3::PakHeader th {};
		th.magic = g3::PAK_MAGIC;
		th.version = g3::PAK_VERSION;
		th.entryCount = 1;
		th.tableOffset = uint32_t(sizeof(g3::PakHeader) + ((texPayload.size() + 3) & ~size_t(3)));
		th.namesOffset = th.tableOffset + uint32_t(sizeof(g3::PakEntry));
		th.namesSize = uint32_t(texEntry.size() + 1);
		g3::PakEntry te {};
		te.hash = g3::hashName(texEntry.c_str());
		te.offset = uint32_t(sizeof(g3::PakHeader));
		te.packedSize = uint32_t(texPayload.size());
		te.size = uint32_t(texPayload.size());
		te.type = g3::ASSET_TEXTURE;
		te.codec = g3::PAK_RAW;
		FILE* tf = std::fopen(texPakPath.c_str(), "wb");
		CHECK(tf != nullptr);
		if (tf != nullptr) {
			std::fwrite(&th, sizeof(th), 1, tf);
			std::fwrite(texPayload.data(), 1, texPayload.size(), tf);
			const char pad[4] = {};
			std::fwrite(pad, 1, (4 - (texPayload.size() & 3)) & 3, tf);
			std::fwrite(&te, sizeof(te), 1, tf);
			std::fwrite(texEntry.c_str(), 1, texEntry.size() + 1, tf);
			std::fclose(tf);
		}
		PortEngine::PakVfsStats texSt;
		CHECK(PortEngine::materializeBakedTextures(texPakPath.c_str(), dest, &texSt, &err));
		CHECK(texSt.entries == 1);
		{
			std::ifstream in((root / "_work" / "Data" / "Textures" / "_compiled" / "SYN_PROBE.DDS").string(), std::ios::binary);
			char sig[4] = {};
			in.read(sig, 4);
			CHECK(in.gcount() == 4 && std::memcmp(sig, "DDS ", 4) == 0);
		}
		if (!gRoot.empty()) {
			fs::create_directories(root / "Data", ec);
			fs::create_directories(root / "_work" / "Data" / "Scripts" / "_compiled", ec);
			std::vector<const char*> cmdArgs;
			for (int i = 0; i < argc; ++i) cmdArgs.push_back(argv[i]);
			CommandLine cmdLine(argc, cmdArgs.data());
			Resources resources(PortEngine::device());
			Resources::mountWork(root / "_work");
			CHECK(Resources::hasFile("Probe.TXT"));
			std::vector<uint8_t> dat;
			CHECK(Resources::getFileData("Probe.TXT", dat));
			CHECK(std::string(dat.begin(), dat.end()) == "hello-pak-vfs");
			const Tempest::Texture2d* tex = Resources::loadTexture("SYN_PROBE.DDS");
			CHECK(tex != nullptr && !tex->isEmpty());
			if (tex != nullptr && !tex->isEmpty()) {
				CHECK(tex->w() == 8 && tex->h() == 8);
				Tempest::Pixmap pm = PortEngine::device().readPixels(*tex);
				const auto* p = static_cast<const uint8_t*>(pm.data());
				CHECK(p != nullptr && p[0] > 150 && p[1] > 60 && p[2] < 100);
			}
		}
		fs::remove_all(root, ec);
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
