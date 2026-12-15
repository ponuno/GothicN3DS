// Tests the port's Tempest engine adapter (CPU Device/Texture/Pixmap/
// CommandBuffer + AudioOut-backed Sound) without the OpenGothic game data.
#include "port_engine.h"
#include "pak_vfs.h"
#include "commandline.h"
#include "graphics/mesh/protomesh.h"
#include "graphics/shaders.h"
#include "resources.h"
#include "audio_host.h"
#include "daedalus.h"
#include "script_src.h"
#include "og_script.h"
#include "g3ds/base.h"
#include "g3ds/game.h"
#include "g3ds/model.h"
#include "g3ds/pak.h"
#include "g3ds/tex.h"
#include "g3ds/world.h"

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

#include <zenkit/DaedalusVm.hh>
#include <zenkit/MultiResolutionMesh.hh>
#include <zenkit/Stream.hh>
#include <zenkit/World.hh>
#include <zenkit/vobs/Misc.hh>
#include <zenkit/vobs/MovableObject.hh>
#include <zenkit/vobs/Trigger.hh>
#include <zenkit/vobs/VirtualObject.hh>

#include <algorithm>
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

struct TestPakItem {
	std::string name;
	uint16_t type = g3::ASSET_BLOB;
	std::vector<uint8_t> payload;
};

static bool writePak(const std::string& path, std::vector<TestPakItem> items) {
	std::sort(items.begin(), items.end(), [](const TestPakItem& a, const TestPakItem& b) {
		return g3::hashName(a.name.c_str()) < g3::hashName(b.name.c_str());
	});
	g3::PakHeader h {};
	h.magic = g3::PAK_MAGIC;
	h.version = g3::PAK_VERSION;
	h.entryCount = uint32_t(items.size());
	std::vector<g3::PakEntry> table;
	std::string names;
	uint64_t offset = sizeof(g3::PakHeader);
	for (auto& it : items) {
		g3::PakEntry e {};
		e.hash = g3::hashName(it.name.c_str());
		e.offset = uint32_t(offset);
		e.packedSize = uint32_t(it.payload.size());
		e.size = uint32_t(it.payload.size());
		e.type = it.type;
		e.codec = g3::PAK_RAW;
		e.nameOffset = uint32_t(names.size());
		names += it.name;
		names.push_back('\0');
		table.push_back(e);
		offset += (uint64_t(it.payload.size()) + 3) & ~3ull;
	}
	h.tableOffset = uint32_t(offset);
	h.namesOffset = h.tableOffset + uint32_t(table.size() * sizeof(g3::PakEntry));
	h.namesSize = uint32_t(names.size());
	FILE* f = std::fopen(path.c_str(), "wb");
	if (f == nullptr) return false;
	std::fwrite(&h, sizeof(h), 1, f);
	const char pad[4] = {};
	for (const auto& it : items) {
		if (!it.payload.empty()) std::fwrite(it.payload.data(), 1, it.payload.size(), f);
		std::fwrite(pad, 1, (4 - (it.payload.size() & 3)) & 3, f);
	}
	if (!table.empty()) std::fwrite(table.data(), sizeof(g3::PakEntry), table.size(), f);
	std::fwrite(names.data(), 1, names.size(), f);
	std::fclose(f);
	return true;
}

static bool writeSingleEntryPak(const std::string& path, const std::string& entryName, uint16_t assetType,
                                const std::vector<uint8_t>& payload) {
	return writePak(path, {TestPakItem {entryName, assetType, payload}});
}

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
		// Baked ASSET_SCRIPT (G3SC) -> ZenGin GOTHIC.DAT -> OpenGothic script VM.
		const std::string scriptSrc =
		    "const int ANSWER = 42;\n"
		    "const float HALF = 0.5;\n"
		    "const string GREETING = \"hello-og\";\n"
		    "const int ITFO_TESTITEM = 1;\n"
		    "const int ITMI_TESTKEY = 2;\n"
		    "const int TESTCHEST = 3;\n"
		    "var int COUNTER;\n"
		    "extern func int TESTEXTERN(var int X);\n"
		    "func int ADD(var int A, var int B) { return A + B; }\n"
		    "func int TESTCALL() { return ADD(ANSWER, 8); }\n"
		    "func int EXTCALL() { return TESTEXTERN(21); }\n";
		g3::SrcScript compiled;
		g3::compileDaedalus(scriptSrc, compiled);
		g3::ScriptBakeResult bakeResult;
		const std::vector<uint8_t> scriptImage = g3::bakeScript(compiled, bakeResult);
		CHECK(!scriptImage.empty());
		std::vector<uint8_t> dat;
		CHECK(PortEngine::bakedScriptToDat(scriptImage.data(), scriptImage.size(), dat, &err));
		CHECK(dat.size() > 16 && dat[0] == 50);
		{
			g3::og::Script vm;
			CHECK(vm.loadMemory(dat.data(), dat.size(), true));
			if (vm.loaded()) {
				CHECK(vm.hasSymbol("ANSWER"));
				CHECK(vm.hasSymbol("GREETING"));
				CHECK(vm.hasSymbol("ADD"));
				CHECK(vm.hasSymbol("TESTCALL"));
				CHECK(vm.hasSymbol("TESTEXTERN"));
				CHECK(vm.callInt("TESTCALL") == 50);
				vm.vm().register_external("TESTEXTERN", [](int x) { return x * 2; });
				CHECK(vm.callInt("EXTCALL") == 42);
				const auto* ans = vm.vm().find_symbol_by_name("ANSWER");
				CHECK(ans != nullptr && ans->get_int(0) == 42);
				const auto* half = vm.vm().find_symbol_by_name("HALF");
				CHECK(half != nullptr && std::fabs(half->get_float(0) - 0.5f) < 1e-6f);
				const auto* greet = vm.vm().find_symbol_by_name("GREETING");
				CHECK(greet != nullptr && greet->get_string(0) == "hello-og");
			}
		}
		const std::string scriptPakPath = (root / "baked_script.pak").string();
		CHECK(writeSingleEntryPak(scriptPakPath, "script/gothic", g3::ASSET_SCRIPT, scriptImage));
		PortEngine::PakVfsStats scriptSt;
		CHECK(PortEngine::materializeBakedScripts(scriptPakPath.c_str(), dest, &scriptSt, &err));
		CHECK(scriptSt.entries == 1);
		{
			const std::string datPath = (root / "_work" / "Data" / "Scripts" / "_compiled" / "GOTHIC.DAT").string();
			std::ifstream in(datPath, std::ios::binary);
			std::vector<uint8_t> onDisk((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			CHECK(onDisk == dat);
			g3::og::Script fromFile;
			CHECK(fromFile.loadFile(datPath.c_str(), true));
			CHECK(fromFile.loaded() && fromFile.callInt("TESTCALL") == 50);
		}
		// Baked static ASSET_MODEL (shared G3MS mesh) -> ZenGin .MRM -> ZenKit/Resources.
		{
			const uint32_t meshHash = g3::hashName("mesh/testitem");
			g3::ModelHeader mh {};
			mh.magic = g3::MODEL_MAGIC;
			mh.version = g3::MODEL_VERSION;
			mh.nodeCount = 1;
			mh.partCount = 1;
			mh.clipCount = 0;
			mh.flags = g3::MODELF_SHARED_MESH;
			mh.vertexCount = 3;
			mh.indexCount = 3;
			mh.posScale = 0.01f;
			mh.uvScale = 1.0f / 1024.0f;
			mh.bbMin[0] = 0.0f; mh.bbMin[1] = 0.0f; mh.bbMin[2] = 0.0f;
			mh.bbMax[0] = 20.0f; mh.bbMax[1] = 30.0f; mh.bbMax[2] = 10.0f;
			mh.reserved = meshHash;
			g3::ModelNode node {};
			node.parent = -1;
			g3::ModelPart part {};
			part.texture = g3::hashName("tex/mat_probe");
			part.boneCount = 1;
			part.firstIndex = 0;
			part.indexCount = 3;
			part.bones[0] = 0;
			std::vector<uint8_t> modelBlob(sizeof(mh) + sizeof(node) + sizeof(part));
			uint8_t* mp = modelBlob.data();
			std::memcpy(mp, &mh, sizeof(mh)); mp += sizeof(mh);
			std::memcpy(mp, &node, sizeof(node)); mp += sizeof(node);
			std::memcpy(mp, &part, sizeof(part));

			g3::MeshHeader sh {};
			sh.magic = g3::MESH_MAGIC;
			sh.version = g3::MESH_VERSION;
			sh.vertexCount = 3;
			sh.indexCount = 3;
			std::vector<uint8_t> meshBlob(g3::meshBlobSize(3, 3), 0);
			uint8_t* sp = meshBlob.data();
			std::memcpy(sp, &sh, sizeof(sh)); sp += sizeof(sh);
			g3::WorldVertex wv[3] {};
			wv[0].x = 0; wv[0].y = 0; wv[0].z = 0; wv[0].w = 1; wv[0].u = 0; wv[0].v = 0;
			wv[1].x = 2000; wv[1].y = 3000; wv[1].z = 0; wv[1].w = 1; wv[1].u = 1024; wv[1].v = 0;
			wv[2].x = 0; wv[2].y = 0; wv[2].z = 1000; wv[2].w = 1; wv[2].u = 0; wv[2].v = 1024;
			std::memcpy(sp, wv, sizeof(wv)); sp += sizeof(wv);
			const uint16_t midx[3] = {0, 1, 2};
			std::memcpy(sp, midx, sizeof(midx));

			g3::TexHeader th { };
			uint8_t td[32] = {};
			g3::texSolid(200, 100, 50, th, td);
			std::vector<uint8_t> texPayload(sizeof(th) + sizeof(td));
			std::memcpy(texPayload.data(), &th, sizeof(th));
			std::memcpy(texPayload.data() + sizeof(th), td, sizeof(td));

			const std::string modelPak = (root / "baked_model.pak").string();
			CHECK(writePak(modelPak, {
			    TestPakItem {"tex/mat_probe", g3::ASSET_TEXTURE, texPayload},
			    TestPakItem {"mesh/testitem", g3::ASSET_MODEL, meshBlob},
			    TestPakItem {"model/item.testitem", g3::ASSET_MODEL, modelBlob},
			}));
			PortEngine::PakVfsStats modelSt, modelTexSt;
			CHECK(PortEngine::materializeBakedTextures(modelPak.c_str(), dest, &modelTexSt, &err));
			CHECK(PortEngine::materializeBakedModels(modelPak.c_str(), dest, &modelSt, &err));
			CHECK(modelSt.entries == 1 && modelTexSt.entries == 1);
			const std::string mrmPath = (root / "_work" / "Data" / "Meshes" / "_compiled" / "TESTITEM.MRM").string();
			std::ifstream min(mrmPath, std::ios::binary);
			std::vector<uint8_t> mrmBytes((std::istreambuf_iterator<char>(min)), std::istreambuf_iterator<char>());
			CHECK(mrmBytes.size() > 100);
			auto mrd = zenkit::Read::from(reinterpret_cast<const std::byte*>(mrmBytes.data()), mrmBytes.size());
			CHECK(mrd != nullptr);
			if (mrd != nullptr) {
				zenkit::MultiResolutionMesh loaded;
				loaded.load(mrd.get());
				CHECK(loaded.positions.size() == 3);
				CHECK(loaded.sub_meshes.size() == 1);
				if (loaded.sub_meshes.size() == 1) {
					const zenkit::SubMesh& sub = loaded.sub_meshes[0];
					CHECK(sub.triangles.size() == 1);
					CHECK(sub.wedges.size() == 3);
					CHECK(sub.mat.texture == "MAT_PROBE.DDS");
					CHECK(std::fabs(loaded.positions[1].x - 20.0f) < 1e-4f);
					CHECK(std::fabs(loaded.positions[1].y - 30.0f) < 1e-4f);
					CHECK(std::fabs(sub.wedges[1].texture.x - 1.0f) < 1e-5f);
					CHECK(sub.wedges[0].normal.x < -0.6f && sub.wedges[0].normal.y > 0.4f);
				}
			}
		}
		// Baked ASSET_WORLD + ASSET_CHUNK (+ waynet) -> ZenGin .ZEN -> ZenKit World.
		{
			const std::string worldEntry = "world/synworld";
			g3::WorldHeader wh {};
			wh.magic = g3::WORLD_MAGIC;
			wh.version = g3::WORLD_VERSION;
			wh.chunkSize = 1000.0f;
			wh.chunkCount = 1;
			wh.materialCount = 2;
			wh.triangleCount = 2;
			wh.bbMin[0] = 100.0f; wh.bbMin[1] = 50.0f; wh.bbMin[2] = 200.0f;
			wh.bbMax[0] = 101.0f; wh.bbMax[1] = 50.0f; wh.bbMax[2] = 201.0f;
			wh.spawnPos[0] = 100.5f; wh.spawnPos[1] = 50.0f; wh.spawnPos[2] = 200.5f;
			wh.spawnYaw = 0.0f;
			wh.textureCount = 1;
			g3::WorldMaterial wm[2] {};
			wm[0].texture = 0;
			wm[0].flags = g3::MATF_ALPHA_TEST;
			wm[0].group = 4; // earth
			wm[0].frameCount = 1;
			wm[0].opacity = 255;
			wm[1].texture = 0;
			wm[1].flags = g3::MATF_BLEND;
			wm[1].group = 2; // stone
			wm[1].frameCount = 1;
			wm[1].opacity = 200;
			wm[1].scroll[0] = 4096; // one repeat per second
			const uint32_t texHash = g3::hashName("tex/mat_probe");
			g3::ChunkInfo ci {};
			ci.bbMin[0] = 100.0f; ci.bbMin[1] = 50.0f; ci.bbMin[2] = 200.0f;
			ci.bbMax[0] = 101.0f; ci.bbMax[1] = 50.0f; ci.bbMax[2] = 201.0f;
			ci.entryHash = g3::hashName("world/synworld/0");
			ci.vertexCount = 4;
			ci.batchCount = 2;
			ci.indexCount = 6;
			ci.size = g3::chunkBlobSize(ci.batchCount, ci.vertexCount, ci.indexCount);
			std::vector<uint8_t> worldBlob(g3::worldBlobSize(wh));
			uint8_t* wp = worldBlob.data();
			std::memcpy(wp, &wh, sizeof(wh)); wp += sizeof(wh);
			std::memcpy(wp, wm, sizeof(wm)); wp += sizeof(wm);
			std::memcpy(wp, &texHash, 4); wp += 4;
			std::memcpy(wp, &ci, sizeof(ci));

			g3::ChunkHeader ch {};
			ch.magic = g3::CHUNK_MAGIC;
			ch.batchCount = 2;
			ch.vertexCount = 4;
			ch.indexCount = 6;
			ch.origin[0] = 100.0f; ch.origin[1] = 50.0f; ch.origin[2] = 200.0f;
			ch.posScale = 0.5f;
			ch.uvScale = 1.0f / 1024.0f;
			g3::ChunkBatch cbatches[2] {};
			cbatches[0].material = 0; cbatches[0].firstIndex = 0; cbatches[0].indexCount = 3;
			cbatches[1].material = 1; cbatches[1].firstIndex = 3; cbatches[1].indexCount = 3;
			g3::WorldVertex wv[4] {};
			wv[0].x = 0; wv[0].y = 0; wv[0].z = 0; wv[0].w = 1; wv[0].u = 0; wv[0].v = 0;
			wv[0].r = 10; wv[0].g = 20; wv[0].b = 30; wv[0].a = 255;
			wv[1].x = 2; wv[1].z = 0; wv[1].w = 1; wv[1].u = 1024; wv[1].v = 0;
			wv[2].x = 2; wv[2].z = 2; wv[2].w = 1; wv[2].u = 1024; wv[2].v = 1024;
			wv[3].x = 0; wv[3].z = 2; wv[3].w = 1; wv[3].u = 0; wv[3].v = 1024;
			uint16_t idx[6] = {0, 1, 2, 0, 2, 3};
			std::vector<uint8_t> chunkBlob(ci.size);
			uint8_t* cp = chunkBlob.data();
			std::memcpy(cp, &ch, sizeof(ch)); cp += sizeof(ch);
			std::memcpy(cp, cbatches, sizeof(cbatches)); cp += sizeof(cbatches);
			std::memcpy(cp, wv, sizeof(wv)); cp += sizeof(wv);
			std::memcpy(cp, idx, sizeof(idx));

			// G3WN waynet: WP_A -- WP_B and a free START point.
			g3::WayNetHeader neth {};
			neth.magic = g3::WAYNET_MAGIC;
			neth.version = g3::WAYNET_VERSION;
			neth.nodeCount = 2;
			neth.edgeCount = 2;
			neth.freeCount = 1;
			const std::string netNames = std::string("WP_A\0", 5) + std::string("WP_B\0", 5) + std::string("START\0", 6);
			neth.nameBytes = uint32_t(netNames.size());
			g3::WayNode wn[2] {};
			wn[0].pos[0] = 100.0f; wn[0].pos[1] = 50.0f; wn[0].pos[2] = 200.0f; wn[0].yaw = 0.0f;
			wn[0].nameHash = g3::hashName("WP_A"); wn[0].name = 0; wn[0].firstEdge = 0; wn[0].edgeCount = 1;
			wn[1].pos[0] = 105.0f; wn[1].pos[1] = 50.0f; wn[1].pos[2] = 205.0f; wn[1].yaw = 1.5707963f;
			wn[1].nameHash = g3::hashName("WP_B"); wn[1].name = 5; wn[1].firstEdge = 1; wn[1].edgeCount = 1;
			uint16_t netEdges[2] = {1, 0};
			g3::FreePoint fp {};
			fp.pos[0] = 110.0f; fp.pos[1] = 50.0f; fp.pos[2] = 210.0f; fp.yaw = 1.5707963f; fp.name = 10;
			std::vector<uint8_t> netBlob;
			netBlob.resize(sizeof(neth) + sizeof(wn) + sizeof(netEdges) + sizeof(fp) + netNames.size());
			uint8_t* np = netBlob.data();
			std::memcpy(np, &neth, sizeof(neth)); np += sizeof(neth);
			std::memcpy(np, wn, sizeof(wn)); np += sizeof(wn);
			std::memcpy(np, netEdges, sizeof(netEdges)); np += sizeof(netEdges);
			std::memcpy(np, &fp, sizeof(fp)); np += sizeof(fp);
			std::memcpy(np, netNames.data(), netNames.size());

			g3::TexHeader texH {};
			uint8_t texD[32] = {};
			g3::texSolid(200, 100, 50, texH, texD);
			std::vector<uint8_t> texPayload(sizeof(texH) + sizeof(texD));
			std::memcpy(texPayload.data(), &texH, sizeof(texH));
			std::memcpy(texPayload.data() + sizeof(texH), texD, sizeof(texD));

			// Baked world objects: one item, a bed filed as a door, a locked
			// container and script/mover/door triggers.
			auto appendPod = [](std::vector<uint8_t>& v, const auto& pod) {
				const size_t at = v.size();
				v.resize(at + sizeof(pod));
				std::memcpy(v.data() + at, &pod, sizeof(pod));
			};
			std::vector<uint8_t> itemsBlob;
			{
				g3::ItemsHeader ih {};
				ih.magic = g3::ITEMS_MAGIC;
				ih.version = g3::ITEMS_VERSION;
				ih.count = 1;
				g3::WorldItem wi {};
				wi.pos[0] = 1; wi.pos[1] = 2; wi.pos[2] = 3;
				wi.rot[1] = 0.70710678f; wi.rot[3] = 0.70710678f; // 90 degrees around Y
				wi.instance = g3::hashName("ITFO_TESTITEM");
				wi.amount = 1;
				appendPod(itemsBlob, ih);
				appendPod(itemsBlob, wi);
			}
			std::vector<uint8_t> mobsBlob, mobInfoBlob, chestsBlob, triggersBlob;
			{
				g3::MobsHeader mh {};
				mh.magic = g3::MOBS_MAGIC;
				mh.version = g3::MOBS_VERSION;
				mh.mobCount = 2;
				mh.slotCount = 2;
				std::string names;
				auto addName = [&](const char* text) {
					const uint32_t at = uint32_t(names.size());
					names += text;
					names.push_back('\0');
					return at;
				};
				const uint32_t bedOff = addName("BEDLOW");
				const uint32_t chestOff = addName("CHESTBIG");
				g3::WorldMob mobs[2] {};
				mobs[0].pos[0] = 10; mobs[0].pos[1] = 20; mobs[0].pos[2] = 30;
				mobs[0].yaw = 1.5707963f;
				mobs[0].schemeHash = g3::hashName("BEDLOW");
				mobs[0].scheme = bedOff;
				mobs[0].firstSlot = 0; mobs[0].slotCount = 1; mobs[0].states = 1;
				mobs[1].pos[0] = 40; mobs[1].pos[1] = 50; mobs[1].pos[2] = 60;
				mobs[1].yaw = 0.0f;
				mobs[1].schemeHash = g3::hashName("CHESTBIG");
				mobs[1].scheme = chestOff;
				mobs[1].firstSlot = 1; mobs[1].slotCount = 1; mobs[1].states = 0;
				g3::MobSlot slots[2] {};
				slots[0].pos[0] = 12; slots[0].pos[1] = 20; slots[0].pos[2] = 32; slots[0].kind = g3::MOB_SLOT_FRONT;
				slots[1].pos[0] = 42; slots[1].pos[1] = 50; slots[1].pos[2] = 62;
				while (names.size() % 4) names.push_back('\0');
				mh.nameBytes = uint32_t(names.size());
				appendPod(mobsBlob, mh);
				for (const auto& m : mobs) appendPod(mobsBlob, m);
				for (const auto& s : slots) appendPod(mobsBlob, s);
				mobsBlob.insert(mobsBlob.end(), names.begin(), names.end());

				std::string infoNames(1, '\0');
				auto addInfo = [&](const char* text) {
					const uint32_t at = uint32_t(infoNames.size());
					infoNames += text;
					infoNames.push_back('\0');
					return at;
				};
				const uint32_t focusBed = addInfo("BED");
				const uint32_t focusChest = addInfo("Chest");
				const uint32_t ownerName = addInfo("TESTOWNER");
				const uint32_t guildName = addInfo("GIL_TEST");
				while (infoNames.size() % 4) infoNames.push_back('\0');
				g3::MobInfoHeader ih {};
				ih.magic = g3::MOBINFO_MAGIC;
				ih.version = g3::MOBINFO_VERSION;
				ih.count = 2;
				ih.nameBytes = uint32_t(infoNames.size());
				g3::WorldMobInfo infos[2] {};
				infos[0].focus = focusBed;
				infos[0].kind = g3::MOBKIND_DOOR; // a bed filed as a door
				infos[1].focus = focusChest;
				infos[1].kind = g3::MOBKIND_CONTAINER;
				infos[1].owner = ownerName;
				infos[1].ownerGuild = guildName;
				appendPod(mobInfoBlob, ih);
				for (const auto& i : infos) appendPod(mobInfoBlob, i);
				mobInfoBlob.insert(mobInfoBlob.end(), infoNames.begin(), infoNames.end());

				std::string chestNames;
				auto addChestName = [&](const char* text) {
					const uint32_t at = uint32_t(chestNames.size());
					chestNames += text;
					chestNames.push_back('\0');
					return at;
				};
				const uint32_t pickOff = addChestName("LRRL");
				const uint32_t contentsOff = addChestName("ITFO_TESTITEM:3");
				while (chestNames.size() % 4) chestNames.push_back('\0');
				g3::ChestsHeader chh {};
				chh.magic = g3::CHESTS_MAGIC;
				chh.version = g3::CHESTS_VERSION;
				chh.count = 1;
				chh.nameBytes = uint32_t(chestNames.size());
				g3::WorldChest chest {};
				chest.mob = 1;
				chest.flags = g3::CHEST_LOCKED;
				chest.key = g3::hashName("ITMI_TESTKEY");
				chest.pick = pickOff;
				chest.contents = contentsOff;
				chest.name = g3::hashName("TESTCHEST");
				appendPod(chestsBlob, chh);
				appendPod(chestsBlob, chest);
				chestsBlob.insert(chestsBlob.end(), chestNames.begin(), chestNames.end());

				std::string tnames(1, '\0');
				auto addTName = [&](const char* text) {
					const uint32_t at = uint32_t(tnames.size());
					tnames += text;
					tnames.push_back('\0');
					return at;
				};
				const uint32_t nStart = addTName("EVT_START");
				const uint32_t nTarget = addTName("EVT_TARGET");
				const uint32_t nScript = addTName("EVT_SCRIPT");
				const uint32_t nFunction = addTName("EVT_FUNCTION");
				const uint32_t nGate = addTName("EVT_GATE");
				const uint32_t nGateVis = addTName("oc_lob_gate_big");
				const uint32_t nSfxOpen = addTName("SFX_OPEN");
				const uint32_t nDoor = addTName("EVT_DOOR");
				const uint32_t nDoorKey = addTName("ITKE_TESTKEY");
				const uint32_t nDoorVis = addTName("door_wooden");
				const uint32_t nDoorPick = addTName("RLRL");
				while (tnames.size() % 4) tnames.push_back('\0');
				g3::TriggersHeader th {};
				th.magic = g3::TRIGGERS_MAGIC;
				th.version = g3::TRIGGERS_VERSION;
				th.count = 4;
				th.keyCount = 4;
				th.nameBytes = uint32_t(tnames.size());
				th.collisionTris = 0;
				g3::WorldTrigger trigs[4] {};
				trigs[0].kind = g3::TRG_WORLDSTART;
				trigs[0].flags = g3::TRGF_FIRE_ONCE;
				trigs[0].name = nStart;
				trigs[0].target = nTarget;
				trigs[0].maxActivations = -1;
				trigs[1].kind = g3::TRG_SCRIPT;
				trigs[1].flags = g3::TRGF_START_ENABLED | g3::TRGF_REACT_TRIGGER | g3::TRGF_RESPOND_PC;
				trigs[1].name = nScript;
				trigs[1].target = nFunction;
				trigs[1].maxActivations = -1;
				trigs[1].bbMin[0] = 0; trigs[1].bbMin[1] = 0; trigs[1].bbMin[2] = 0;
				trigs[1].bbMax[0] = 10; trigs[1].bbMax[1] = 10; trigs[1].bbMax[2] = 10;
				trigs[2].kind = g3::TRG_MOVER;
				trigs[2].behavior = 1;
				trigs[2].flags = g3::TRGF_START_ENABLED | g3::TRGF_SEND_UNTRIGGER | g3::TRGF_REACT_TRIGGER | g3::TRGF_AUTO_ROTATE;
				trigs[2].name = nGate;
				trigs[2].target = nTarget;
				trigs[2].visual = nGateVis;
				trigs[2].maxActivations = -1;
				trigs[2].retriggerDelay = 0.5f;
				trigs[2].fireDelay = 0.25f;
				trigs[2].first = 0;
				trigs[2].count = 2;
				trigs[2].speedMode = 1;
				trigs[2].lerp = 1;
				trigs[2].speed = 0.002f;
				trigs[2].stayOpen = 3.0f;
				trigs[2].sfx[0] = nSfxOpen;
				trigs[3].kind = g3::TRG_DOOR;
				trigs[3].flags = g3::TRGF_START_ENABLED | g3::TRGF_LOCKED;
				trigs[3].name = nDoor;
				trigs[3].target = nDoorKey;
				trigs[3].visual = nDoorVis;
				trigs[3].maxActivations = -1;
				trigs[3].first = 2;
				trigs[3].count = 2;
				trigs[3].sfx[0] = nDoorPick;
				g3::MoverKey keys[4] {};
				keys[0].pos[0] = 100; keys[0].pos[1] = 0; keys[0].pos[2] = 200; keys[0].rot[3] = 1;
				keys[1].pos[0] = 110; keys[1].pos[1] = 0; keys[1].pos[2] = 200; keys[1].rot[3] = 1;
				keys[2].pos[0] = 50; keys[2].pos[1] = 0; keys[2].pos[2] = 60; keys[2].rot[3] = 1;
				keys[3].pos[0] = 55; keys[3].pos[1] = 0; keys[3].pos[2] = 60; keys[3].rot[3] = 1;
				appendPod(triggersBlob, th);
				for (const auto& tr : trigs) appendPod(triggersBlob, tr);
				for (const auto& k : keys) appendPod(triggersBlob, k);
				triggersBlob.insert(triggersBlob.end(), tnames.begin(), tnames.end());
			}

			const std::string worldPak = (root / "baked_world.pak").string();
			CHECK(writePak(worldPak, {
			    TestPakItem {"tex/mat_probe", g3::ASSET_TEXTURE, texPayload},
			    TestPakItem {"script/gothic", g3::ASSET_SCRIPT, scriptImage},
			    TestPakItem {worldEntry + "/0", g3::ASSET_CHUNK, chunkBlob},
			    TestPakItem {worldEntry + "/waynet", g3::ASSET_META, netBlob},
			    TestPakItem {worldEntry + "/items", g3::ASSET_META, itemsBlob},
			    TestPakItem {worldEntry + "/mobs", g3::ASSET_META, mobsBlob},
			    TestPakItem {worldEntry + "/mobinfo", g3::ASSET_META, mobInfoBlob},
			    TestPakItem {worldEntry + "/chests", g3::ASSET_META, chestsBlob},
			    TestPakItem {worldEntry + "/triggers", g3::ASSET_META, triggersBlob},
			    TestPakItem {worldEntry, g3::ASSET_WORLD, worldBlob},
			}));
			PortEngine::PakVfsStats worldSt, worldTexSt;
			CHECK(PortEngine::materializeBakedTextures(worldPak.c_str(), dest, &worldTexSt, &err));
			CHECK(worldTexSt.entries == 1);
			CHECK(PortEngine::materializeBakedWorlds(worldPak.c_str(), dest, &worldSt, &err));
			CHECK(worldSt.entries == 1);
			const std::string zenPath = (root / "_work" / "Data" / "Worlds" / "SYNWORLD.ZEN").string();
			std::ifstream in(zenPath, std::ios::binary);
			std::vector<uint8_t> zen((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			CHECK(zen.size() > 100);
			auto rd = zenkit::Read::from(reinterpret_cast<const std::byte*>(zen.data()), zen.size());
			CHECK(rd != nullptr);
			if (rd != nullptr) {
				zenkit::World loaded;
				loaded.load(rd.get(), zenkit::GameVersion::GOTHIC_1);
				CHECK(loaded.world_mesh.vertices.size() == 4);
				CHECK(loaded.world_mesh.features.size() == 4);
				CHECK(loaded.world_mesh.geometry.size() == 2);
				CHECK(loaded.world_mesh.materials.size() == 2);
				if (loaded.world_mesh.materials.size() == 2) {
					CHECK(loaded.world_mesh.materials[0].texture == "MAT_PROBE.DDS");
					CHECK(loaded.world_mesh.materials[1].texture == "MAT_PROBE.DDS");
					// (ZenKit's G1 material format carries no alpha_func field.)
					CHECK(loaded.world_mesh.materials[0].group == zenkit::MaterialGroup::EARTH);
					CHECK(loaded.world_mesh.materials[1].group == zenkit::MaterialGroup::STONE);
					CHECK(loaded.world_mesh.materials[1].texture_anim_map_mode == zenkit::AnimationMapping::LINEAR);
					CHECK(std::fabs(loaded.world_mesh.materials[1].texture_anim_map_dir.x - 0.001f) < 1e-6f);
				}
				if (loaded.world_mesh.vertices.size() == 4 && loaded.world_mesh.features.size() == 4) {
					CHECK(std::fabs(loaded.world_mesh.vertices[0].x - 100.0f) < 1e-4f);
					CHECK(std::fabs(loaded.world_mesh.vertices[0].y - 50.0f) < 1e-4f);
					CHECK(std::fabs(loaded.world_mesh.vertices[0].z - 200.0f) < 1e-4f);
					CHECK(std::fabs(loaded.world_mesh.vertices[2].x - 101.0f) < 1e-4f);
					CHECK(std::fabs(loaded.world_mesh.vertices[2].z - 201.0f) < 1e-4f);
					CHECK(std::fabs(loaded.world_mesh.features[2].texture.x - 1.0f) < 1e-5f);
					CHECK(std::fabs(loaded.world_mesh.features[2].texture.y - 1.0f) < 1e-5f);
					CHECK(loaded.world_mesh.features[0].light == 0xFF0A141Eu);
					CHECK(loaded.world_mesh.features[0].normal.y > 0.99f);
					CHECK(loaded.world_mesh.features[2].normal.y > 0.99f);
				}
				CHECK(loaded.world_bsp_tree.nodes.size() == 1);
				CHECK(loaded.way_net != nullptr);
				if (loaded.way_net != nullptr) {
					CHECK(loaded.way_net->points.size() == 3);
					CHECK(loaded.way_net->edges.size() == 1);
					const zenkit::WayPoint* startPt = nullptr;
					for (const auto& pt : loaded.way_net->points)
						if (pt->name == "START") startPt = pt.get();
					CHECK(startPt != nullptr && startPt->free_point);
					if (startPt != nullptr) {
						CHECK(std::fabs(startPt->position.x - 110.0f) < 1e-4f);
						CHECK(startPt->direction.x > 0.99f);
					}
				}
				const zenkit::VItem* item = nullptr;
				const zenkit::VBed* bed = nullptr;
				const zenkit::VContainer* container = nullptr;
				const zenkit::VTriggerWorldStart* worldStart = nullptr;
				const zenkit::VTriggerScript* triggerScript = nullptr;
				const zenkit::VMover* mover = nullptr;
				const zenkit::VDoor* door = nullptr;
				for (const auto& vp : loaded.world_vobs) {
					if (auto p = std::dynamic_pointer_cast<zenkit::VItem>(vp)) item = p.get();
					else if (auto p = std::dynamic_pointer_cast<zenkit::VBed>(vp)) bed = p.get();
					else if (auto p = std::dynamic_pointer_cast<zenkit::VContainer>(vp)) container = p.get();
					else if (auto p = std::dynamic_pointer_cast<zenkit::VTriggerWorldStart>(vp)) worldStart = p.get();
					else if (auto p = std::dynamic_pointer_cast<zenkit::VTriggerScript>(vp)) triggerScript = p.get();
					else if (auto p = std::dynamic_pointer_cast<zenkit::VMover>(vp)) mover = p.get();
					else if (auto p = std::dynamic_pointer_cast<zenkit::VDoor>(vp)) door = p.get();
				}
				CHECK(loaded.world_vobs.size() == 7);
				CHECK(item != nullptr);
				if (item != nullptr) {
					CHECK(item->instance == "ITFO_TESTITEM");
					CHECK(std::fabs(item->position.x - 1.0f) < 1e-4f && std::fabs(item->position.y - 2.0f) < 1e-4f &&
					      std::fabs(item->position.z - 3.0f) < 1e-4f);
					CHECK(item->rotation.columns[2].x > 0.999f); // 90 degrees around Y
				}
				CHECK(bed != nullptr);
				if (bed != nullptr) {
					CHECK(bed->name == "BED" && bed->state_count == 1);
					CHECK(bed->visual != nullptr && !bed->show_visual);
					CHECK(std::fabs(bed->position.x - 10.0f) < 1e-4f && bed->rotation.columns[2].x > 0.999f);
				}
				CHECK(container != nullptr);
				if (container != nullptr) {
					CHECK(container->name == "Chest");
					CHECK(container->locked && container->key == "ITMI_TESTKEY");
					CHECK(container->pick_string == "LRRL");
					CHECK(container->contents == "ITFO_TESTITEM:3");
					CHECK(container->vob_name == "TESTCHEST");
					CHECK(container->owner == "TESTOWNER" && container->owner_guild == "GIL_TEST");
					CHECK(container->visual != nullptr && !container->show_visual);
				}
				CHECK(worldStart != nullptr);
				if (worldStart != nullptr) {
					CHECK(worldStart->target == "EVT_TARGET" && worldStart->fire_once);
					CHECK(worldStart->vob_name == "EVT_START");
				}
				CHECK(triggerScript != nullptr);
				if (triggerScript != nullptr) {
					CHECK(triggerScript->function == "EVT_FUNCTION");
					CHECK(triggerScript->start_enabled && triggerScript->react_to_on_trigger && triggerScript->respond_to_pc);
					CHECK(triggerScript->vob_name == "EVT_SCRIPT");
					CHECK(std::fabs(triggerScript->bbox.max.x - 10.0f) < 1e-4f);
				}
				CHECK(mover != nullptr);
				if (mover != nullptr) {
					CHECK(mover->keyframes.size() == 2);
					CHECK(std::fabs(mover->position.x - 100.0f) < 1e-4f);
					CHECK(mover->visual != nullptr && mover->visual->name == "oc_lob_gate_big.3DS" && mover->show_visual);
					CHECK(mover->behavior == zenkit::MoverBehavior::TRIGGER_CONTROL);
					CHECK(mover->lerp_mode == zenkit::MoverLerpType::LINEAR);
					CHECK(mover->speed_mode == zenkit::MoverSpeedType::SLOW_START_END); // (autoRotate is G2-only in ZenKit)
					CHECK(std::fabs(mover->speed - 0.002f) < 1e-5f && std::fabs(mover->stay_open_time_sec - 3.0f) < 1e-4f);
					CHECK(mover->sfx_open_start == "SFX_OPEN");
					if (mover->keyframes.size() == 2) CHECK(std::fabs(mover->keyframes[1].position.x - 110.0f) < 1e-4f);
				}
				CHECK(door != nullptr);
				if (door != nullptr) {
					CHECK(door->locked && door->key == "ITKE_TESTKEY" && door->pick_string == "RLRL");
					CHECK(door->visual != nullptr && door->visual->name == "door_wooden.3DS" && door->show_visual);
					CHECK(std::fabs(door->position.x - 50.0f) < 1e-4f && door->vob_name == "EVT_DOOR");
				}
			}
		}
		if (!gRoot.empty()) {
			fs::create_directories(root / "Data", ec);
			fs::create_directories(root / "_work" / "Data" / "Scripts" / "_compiled", ec);
			std::vector<const char*> cmdArgs;
			for (int i = 0; i < argc; ++i) cmdArgs.push_back(argv[i]);
			CommandLine cmdLine(argc, cmdArgs.data());
			Resources resources(PortEngine::device());
			Shaders shaders;
			shaders.waitCompiler();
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
			const ProtoMesh* itemMesh = Resources::loadMesh("TESTITEM.3DS");
			CHECK(itemMesh != nullptr);
			if (itemMesh != nullptr) CHECK(itemMesh->bbox() != nullptr);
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
