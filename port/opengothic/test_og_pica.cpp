// Verifies that the Tempest port adapter's OpenGothic material path is wired
// to the console PICA backend (platform/3ds/gfx_c3d.cpp). Compiles gfx_c3d
// against tests/mock3ds, submits a real OpenGothic-style draw through the
// Tempest Device/CommandBuffer API, and checks the recorded PICA draw call:
// WorldVertex batch packing, mvp transform via the actual PICA vertex shader
// bytecode, vertex colour/UV, RGBA8 texture tiling, and GPU memory rules.
#include "port_engine.h"
#include "gfx.h"
#include "gfx_c3d.h"
#include "mock3ds.h"

#include <Tempest/Attachment>
#include <Tempest/CommandBuffer>
#include <Tempest/Device>
#include <Tempest/Encoder>
#include <Tempest/Pixmap>
#include <Tempest/RenderState>
#include <Tempest/StorageBuffer>
#include <Tempest/Texture2d>
#include <Tempest/ZBuffer>

#include <citro3d.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace g3;

static int gFailures = 0, gChecks = 0;
#define CHECK(cond)                                                     \
	do {                                                                \
		++gChecks;                                                      \
		if (!(cond)) {                                                  \
			++gFailures;                                                \
			std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
		}                                                               \
	} while (0)

namespace {

float gMat[4][4] = {
    {0.8f, 0.1f, 0.0f, 0.2f},
    {0.0f, 0.6f, 0.2f, 0.1f},
    {0.1f, 0.0f, 0.9f, 0.3f},
    {0.0f, 0.0f, 0.01f, 1.0f},
};

const float gWorld[3][3] = {
    {-10.0f, 20.0f, 30.0f},
    {50.0f, -40.0f, 60.0f},
    {5.0f, 15.0f, 25.0f},
};
const float gUv[3][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};

struct HookCtx {
	unsigned draws = 0;
	unsigned vertices = 0;
	unsigned badClip = 0, badColor = 0, badUv = 0, badTex = 0;
	unsigned shadeFailed = 0;
	double worstClip = 0.0, worstColor = 0.0, worstUv = 0.0;
};

unsigned tiledIndex(unsigned w, unsigned x, unsigned y) {
	const unsigned h = w; // test texture is square
	const unsigned sy = h - 1u - y, ty = sy & 7u;
	const unsigned at = (x & 1u) | ((ty & 1u) << 1) | ((x & 2u) << 1) | ((ty & 2u) << 2) | ((x & 4u) << 2) | ((ty & 4u) << 3);
	return ((sy >> 3) * (w >> 3) + (x >> 3)) * 64u + at;
}

void picaHook(const mock3ds::DrawCall& call, void* user) {
	HookCtx& h = *static_cast<HookCtx*>(user);
	++h.draws;
	if (call.count != 3) return;
	if (call.tex0 == nullptr || call.tex0->fmt != GPU_RGBA8 || call.tex0->width != 8 || call.tex0->height != 8) {
		++h.badTex;
	} else {
		const unsigned idx = tiledIndex(8, 2, 3);
		const u8* px = static_cast<const u8*>(call.tex0->data) + size_t(idx) * 4;
		if (px[0] != 60 || px[1] != 90 || px[2] != 40 || px[3] != 255) ++h.badTex;
	}
	for (unsigned i = 0; i < call.count; ++i) {
		const unsigned vi = call.indices[i];
		mock3ds::ShadedVertex v;
		if (!mock3ds::shadeVertex(call, vi, v, false)) {
			++h.shadeFailed;
			continue;
		}
		++h.vertices;
		const unsigned k = i; // our test appends 3 vertices and indices 0,1,2 in order
		const float px = gWorld[k][0], py = gWorld[k][1], pz = gWorld[k][2];
		// ogBegin converts the Vulkan-style view-projection to the PICA
		// tilted-screen layout:
		//   row0 = -row1, row1 = -row0, row2 = row2 - row3, row3 = row3.
		double src[4];
		for (int r = 0; r < 4; ++r)
			src[r] = double(gMat[r][0]) * px + double(gMat[r][1]) * py + double(gMat[r][2]) * pz + double(gMat[r][3]);
		double want[4] = {-src[1], -src[0], src[2] - src[3], src[3]};
		for (int r = 0; r < 4; ++r)
			h.worstClip = std::max(h.worstClip, std::fabs(double(v.position[r]) - want[r]));
		if (std::fabs(v.position[0] - want[0]) > 0.02 || std::fabs(v.position[1] - want[1]) > 0.02 ||
		    std::fabs(v.position[2] - want[2]) > 0.02 || std::fabs(v.position[3] - want[3]) > 0.02)
			++h.badClip;
		// Scene lighting in test: sun=(0,1,0), normal=(0,1,0), sunColor=1, ambient=0 -> 0.85.
		for (int c = 0; c < 3; ++c)
			h.worstColor = std::max(h.worstColor, std::fabs(double(v.color[c]) - 0.85));
		if (std::fabs(v.color[0] - 0.85) > 0.02 || std::fabs(v.color[1] - 0.85) > 0.02 ||
		    std::fabs(v.color[2] - 0.85) > 0.02 || std::fabs(v.color[3] - 1.0) > 0.02)
			++h.badColor;
		for (int c = 0; c < 2; ++c)
			h.worstUv = std::max(h.worstUv, std::fabs(double(v.texcoord[c]) - double(gUv[k][c])));
		if (std::fabs(v.texcoord[0] - gUv[k][0]) > 0.003 || std::fabs(v.texcoord[1] - gUv[k][1]) > 0.003)
			++h.badUv;
	}
}

} // namespace

int main() {
	mock3ds::reset();
	CHECK(gfx::init());
	CHECK(gfx::c3dFastShader());

	{
		Tempest::Device& dev = PortEngine::device();
		constexpr int W = 400, H = 240;
		std::vector<float> sceneWords(1140 / 4, 0.0f);
		for (int r = 0; r < 4; ++r)
			for (int c = 0; c < 4; ++c) sceneWords[c * 4 + r] = gMat[r][c];
		sceneWords[864 / 4 + 0] = 0.0f; sceneWords[864 / 4 + 1] = 1.0f; sceneWords[864 / 4 + 2] = 0.0f; // sunDir
		sceneWords[880 / 4 + 0] = 0.0f; sceneWords[880 / 4 + 1] = 0.0f; sceneWords[880 / 4 + 2] = 0.0f; // ambient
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
		ibo8[63 * 4 + 2] = 1; ibo8[63 * 4 + 3] = 3;
		Tempest::StorageBuffer ibo = dev.ssbo(ibo8.data(), ibo8.size());
		std::vector<float> verts(64 * 9, 0.0f);
		for (int i = 0; i < 3; ++i) {
			float* p = verts.data() + size_t(i) * 9;
			p[0] = gWorld[i][0]; p[1] = gWorld[i][1]; p[2] = gWorld[i][2];
			p[3] = 0.0f; p[4] = 1.0f; p[5] = 0.0f;
			p[6] = gUv[i][0]; p[7] = gUv[i][1]; p[8] = 0.0f;
		}
		Tempest::StorageBuffer vbo = dev.ssbo(verts.data(), verts.size() * sizeof(float));
		const uint32_t indWords[5] = {192, 1, 0, 0, 0};
		Tempest::StorageBuffer indirect = dev.ssbo(indWords, sizeof(indWords));
		Tempest::Pixmap texPm(8, 8, Tempest::TextureFormat::RGBA8);
		auto* tp = static_cast<uint8_t*>(texPm.data());
		for (int y = 0; y < 8; ++y)
			for (int x = 0; x < 8; ++x) {
				uint8_t* p = tp + (size_t(y) * 8 + x) * 4;
				p[0] = uint8_t(x * 30); p[1] = uint8_t(y * 30); p[2] = 40; p[3] = 255;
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

		gfx::FrameDesc fd {};
		fd.eye = {1000.37f, 200.62f, -300.12f};
		fd.view = identity();
		fd.fovY = 1.0f; fd.zNear = 20.0f; fd.zFar = 20000.0f;
		fd.fogStart = 0.0f; fd.fogEnd = 0.0f;
		fd.dayLight[0] = fd.dayLight[1] = fd.dayLight[2] = 1.0f;
		gfx::frameBegin(fd);

		HookCtx ctx;
		mock3ds::setDrawHook(picaHook, &ctx);
		Tempest::CommandBuffer cb = dev.commandBuffer();
		{
			auto enc = cb.startEncoding(dev);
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
		mock3ds::setDrawHook(nullptr, nullptr);
		gfx::frameEnd();
		const g3::gfx::OgStats os = gfx::ogStats();
		CHECK(ctx.draws == 1);
		CHECK(ctx.vertices == 3);
		CHECK(ctx.badClip == 0 && ctx.shadeFailed == 0);
		CHECK(ctx.badColor == 0 && ctx.badUv == 0 && ctx.badTex == 0);
		CHECK(os.trianglesSubmitted == 1 && os.draws == 1 && os.batches == 1);
		std::printf("  PICA OpenGothic draw: %u draw, %u vertices shaded, clip err %.4g, colour %.4g, uv %.4g\n",
		            ctx.draws, ctx.vertices, ctx.worstClip, ctx.worstColor, ctx.worstUv);

		// The presenter draws world geometry, rigid attachments, then CPU-skinned
		// bodies. The last draw must not inherit the attachment's local transform.
		WorldVertex vertices[3] = {};
		for (int i = 0; i < 3; ++i) {
			vertices[i].x = i16(gWorld[i][0]);
			vertices[i].y = i16(gWorld[i][1]);
			vertices[i].z = i16(gWorld[i][2]);
		}
		const u16 indices[] = {0, 1, 2};
		auto* mesh = gfx::meshCreate(vertices, 3, indices, 3);
		CHECK(mesh != nullptr);
		gfx::frameBegin(fd);
		CHECK(gfx::ogBegin(sceneWords.data()));
		const float origin[3] = {};
		const float bone[] = {1,0,0,0, 0,1,0,0, 0,0,1,0};
		gfx::SkinDraw skin {bone, 1, {100, 200, 300}, 0.01f, 1.f / 1024, {1, 1, 1}};
		gfx::ogCachedMaterial(nullptr, 0);
		gfx::ogCachedDraw(mesh, origin, 1);
		gfx::drawSkinned(mesh, 0, 3, skin);
		HookCtx body;
		mock3ds::setDrawHook(picaHook, &body);
		gfx::ogCachedDraw(mesh, origin, 1);
		mock3ds::setDrawHook(nullptr, nullptr);
		CHECK(body.vertices == 3 && body.badClip == 0);
		gfx::ogEnd();
		gfx::frameEnd();
		gfx::meshDestroy(mesh);
	}
	gfx::shutdown();
	CHECK(mock3ds::violations() == 0);
	CHECK(mock3ds::counters().linearBlocks == 0);
	std::printf("OpenGothic PICA bridge: %d checks, %d failures\n", gChecks, gFailures);
	return gFailures ? 1 : 0;
}
