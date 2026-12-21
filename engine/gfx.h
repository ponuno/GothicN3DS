// Rendering backend interface. Two implementations:
//   platform/3ds/gfx_c3d.cpp   - PICA200 through citro3d
//   platform/host/gfx_soft.cpp - software rasteriser that mimics the same
//                                fixed-function path (texture * vertex colour,
//                                alpha test, blending, per-vertex linear fog) for PC testing.
// The engine never touches platform APIs directly.
#pragma once
#include "g3ds/math.h"
#include "g3ds/model.h"
#include "g3ds/tex.h"
#include "g3ds/world.h"

namespace g3 {
namespace gfx {

struct Texture;
struct Mesh;

constexpr int SCREEN_W = 400; // top screen
constexpr int SCREEN_H = 240;

struct FrameDesc {
	Mat4 view;
	Vec3 eye; // the camera position `view` was built from
	float fovY;
	float zNear, zFar;
	// Linear fog on view-space depth, evaluated per vertex (like ZenGin's):
	// factor = clamp((fogEnd - z) / (fogEnd - fogStart), 0, 1), 1 = no fog.
	float fogStart, fogEnd;
	u8 fogColor[3];
	u8 clearColor[3];
	// Time-of-day tint. A vertex's light is multiplied by
	// lerp(1, dayLight, vertex.a / 255): full effect outdoors, none indoors.
	float dayLight[3];
};

enum Pass {
	PASS_WORLD, // opaque geometry: depth tested and written, back faces culled, fogged
	PASS_SKY,   // backdrop: no depth, no culling, no fog; opaque, except materials with MATF_BLEND / MATF_ADD (fix150)
	PASS_BLEND, // translucent geometry after the opaque world: depth tested but not
	            // written, both sides drawn, blended per material (MATF_BLEND / MATF_ADD)
};

struct MemStats {
	u32 meshBytes;    // vertex + index buffers (linear heap on 3DS)
	u32 textureBytes; // texture memory
	u32 meshCount;
	u32 textureCount;
};

// What the backend made of the last finished frame.
struct FrameStats {
	u32 drawsDropped;     // draw calls skipped because the GPU command buffer was full
	u32 programSwitches;  // changes between the fast and the full vertex shader in the frame (console only)
	u32 lampDraws;        // fix148: draws by the lamps' entry in the frame (console only)
	float commandBufferUse; // 0..1, share of the GPU command buffer the frame needed
	// Timing; all zero where the backend has no display to keep pace with.
	float frameMs; // from the previous frame's display sync to this one's: what the player sees
	float cpuMs;   // spent issuing the frame's draw calls
	float gpuMs;   // spent by the GPU drawing the frame before this one
	// True if the GPU draws one frame while the CPU issues the next (a frame
	// then needs the larger of the two times, not their sum).
	bool overlapped;
};

bool init();
// ---- планарные отражения в воде (этап 1: «спокойное зеркало») ----
// Отдельный проход в цель 256x256 (RGBA8 + глубина 24), отражённой камерой;
// вода сэмплит её проективно (юнит 1, tc1 = NDC*0.5+0.5). В отражении мир
// рисуется как обычно, но без воды, без блендинга, без UI/травы и без того,
// что целиком под водой. Стерео: отражение выключено (этап 2).
struct ReflParams {
	float waterY;   // уровень воды, мировые см
	float strength; // общая сила отражения 0..1 (0 — выключено)
};
bool reflectionSupported();               // консоль: да; ПК-эмулятор шейдера: этап 1 — нет
bool reflectionBegin(const FrameDesc& f, const ReflParams& p); // false — не поддерживается, кадр рисуют обычным
void reflectionEnd();                      // восстановить мир; перенос RT в текстуру — в frameEnd
Texture* reflectionTexture();              // для unit 1; null, если отражения нет
// В этом кадре зеркального прохода нет и отражение выключено совсем (настройка 0, нет воды под
// камерой, под водой, стерео): вода не должна сэмплить старую текстуру. Когда проход просто
// пропущен по частоте (reflRate), вызывать не надо — вода читает последнее отражение.
void reflectionSkip();
constexpr int REFL_W = 256, REFL_H = 256;

void shutdown();

// `data` is the PICA-native mip chain that follows the TexHeader.
Texture* textureCreate(const TexHeader& h, const u8* data);
void textureDestroy(Texture* t);
// fix186: writes a sun's mask (made from a TEX_L4 texture of one level) anew: `texels` is width x height bytes, 0..255, in
// the PICA's order (g3ds/tex.h texL4Nibble: texel n is nibble n of the TEX_L4 level). In place: a frame the GPU is still
// drawing may see part of the new values (they change little from one write to the next).
void textureUpdateMask(Texture* t, const u8* texels);
// fix201: level 0 of an ETC1 texture made by textureCreate (one level) anew: `data` as the TexHeader's (PICA order).
// The videos' pictures.
void textureUpdateEtc1(Texture* t, const u8* data);

Mesh* meshCreate(const WorldVertex* vertices, u32 vertexCount, const u16* indices, u32 indexCount);
// Simplified index-only mesh sharing `src`'s vertex buffer: each part's
// vertices are clustered by position (and first bone slot) in cells of
// `cellCm` cm, and degenerate triangles are dropped. outFirst/outCount get
// the simplified part ranges. Null if nothing useful could be built.
Mesh* meshCreateLod(const Mesh* src, const ModelPart* parts, u32 partCount, float posScale, float cellCm,
                    u32* outFirst, u32* outCount);
void meshDestroy(Mesh* m);
// Overwrites the first `vertexCount` vertices of a mesh (at most as many as it
// was made with); the indices stay. For geometry that changes every frame
// (particles): make several meshes and use them in turn, so that the one the
// GPU is still drawing is not the one written.
void meshUpdate(Mesh* m, const WorldVertex* vertices, u32 vertexCount);

void frameBegin(const FrameDesc& f);
// Hold the GPU API lock across a whole recorded frame (render thread) so UI
// texture create/destroy on the game thread cannot touch gfx globals mid-frame.
void apiLock();
void apiUnlock();
// Stereo 3D, two renders: with stereoActive() the frame is drawn twice. frameBegin starts the left eye; when its
// draw calls (the scene and the overlay) are done, eyeBegin starts the right one, which is drawn in the same way and
// ended by the one frameEnd. Where a backend has no second eye, stereoAvailable() is false and the rest does nothing.
bool stereoAvailable();
bool stereoActive();
// From the next frame on; between frames.
void stereoSet(bool on);
void eyeBegin(const FrameDesc& f);
// Starts in PASS_WORLD after frameBegin.
void setPass(Pass pass);
// "Graphics+" of world geometry, from what the vertices' w carries
// (g3ds/world.h: WORLDF_AO, WORLDF_WIND). All zero: nothing of it, as for
// everything that is not the world (the sky, particles, the overlay).
struct ChunkFx {
	float occlusion = 0.0f; // 0..1: how much of the baked ambient occlusion darkens the light
	// Sideways movement, cm, of a corner of sway 1 (one step, WORLD_WIND_UNIT)
	// at the crest of the wave. Only materials with MATF_WIND move.
	float windX = 0.0f, windZ = 0.0f;
	float windPhase = 0.0f; // 0..1: the wave's phase at the chunk's origin (see windPhaseAt)
	// Water waves (MATF_WATER materials only; needs water baked in a fine grid, g3ds-bake --water-grid): the phases
	// of the three waves at the chunk's origin (0..1, see wavePhaseAt), how high they lift the surface at the crest, cm
	// (0 = flat water, the fast shader), and how much their slopes light and darken it.
	float waveA = 0.0f, waveB = 0.0f, waveC = 0.0f, waveHeight = 0.0f, waveShade = 0.0f;
	// The chunk's water carries the waves' weight in its vertices' w (WORLDF_WATER_GRID): the corner's wind byte, 0..127,
	// of how much of the height and the shading it takes. Such water is drawn with the full shader even when still,
	// because the fast one reads the whole of w as occlusion.
	bool waterGrid = false;
	// Water only (a world with the grid): the unit vector towards the sun and the strength of the glint (0..1). The
	// vertex shader turns the waves' analytic slope into a normal, adds a soft Blinn-Phong highlight and brightens the
	// grazing facets by an F0 = 0.015625 Fresnel. Both are 0 when the sun is down (the water stays dark) and the glint
	// strength is a quality setting. PICA200 has no fragment shader here: this is per vertex, then the texture combiner.
	float waterSun[3] = {0.35f, 0.80f, 0.45f};
	float waterGlint = 0.0f;
	// The sun's shadow (g3ds-bake --sun-shadow): a mask (a TEX_L4 texture, 15 sunlit .. 0 shaded) lying flat over the
	// chunk, u = (x - sunX0) * sunScaleX, v = (z - sunZ0) * sunScaleZ in world cm. Null: none. What is drawn under its
	// dark texels is darkened by setSunShadow's strength - except cut-out, swaying, glowing and water materials, and characters.
	Texture* sun = nullptr;
	float sunX0 = 0.0f, sunZ0 = 0.0f, sunScaleX = 0.0f, sunScaleZ = 0.0f;
	// fix186: >= 0: the strength this chunk's mask is drawn with instead of setSunShadow's - 1 for a mask the clouds were
	// written into (World::updateClouds: it holds the whole darkness itself, the sun's and the clouds').
	float sunDark = -1.0f;
};
// fix148: lamps (torches, fire places) lighting the static world - point lights without normals or shadows, as
// ZenGin's dynamic lights. A corner at distance d from a lamp gets rgb * lampFalloff(d^2, range), times
// (1 + weight * (dayKeep - 1)) for its daylight weight (vertex alpha / 255): by day less of it outdoors. Added after the
// occlusion, before the fog. The draws that follow take the set until the next setLamps; only what the fast entry would
// draw takes it (not what sways, not the water, not the characters), and not a chunk drawn with its sun's mask.
constexpr u32 MAX_DRAW_LAMPS = 4;
struct DrawLamp {
	float pos[3];   // world cm
	float range;    // cm (> 0)
	float rgb[3];   // added at the lamp: 1 = the texture at full brightness; negative darkens (the flicker of a baked lamp)
};
struct LampSet {
	u32 count = 0; // 0: none
	DrawLamp lamp[MAX_DRAW_LAMPS];
	float dayKeep = 1.0f; // 0..1
};
inline float lampFalloff(float distanceSq, float range) {
	const float t = 1.0f - distanceSq / (range * range);
	return t > 0.0f ? (t * t) * (t * t) : 0.0f; // (as world_lamp.v.pica: about (1 - d / range)^2 near, a little wider far)
}
// Null or count 0: no lamps. Copied.
void setLamps(const LampSet* lamps);
// False where the backend cannot light the world with lamps (the console's plain and classic shaders).
bool lampsSupported();
// How dark a fully shaded texel of a chunk's sun mask makes what lies under it: 0 (off) .. 1 (black). For the frame.
void setSunShadow(float darkness);
// Whether this backend draws the sun's masks at all (the console's older shaders do not).
bool sunShadowSupported();
// The water's three waves (world_full.v.pica has the same numbers): directions (x, z) and wavelengths, cm; speed in
// waves a second. A and B are the long swell; C is the short cross-chop (perpendicular-ish, 70 % of A's wavelength).
// PICA200 has no sine instruction in the vertex shader, so the shader uses the smooth polynomial 4 x (1 - |x|), which
// is the parabola that best fits one sine period with one multiply and one absolute value. The runs below are that
// polynomial, not sin(); everything else (directions, speeds, amplitudes) is a true sum of travelling waves.
constexpr float WAVE_A_DIR[2] = {0.8f, 0.6f};
constexpr float WAVE_A_CM = 1400.0f;
constexpr float WAVE_A_SPEED = 0.07f;
constexpr float WAVE_B_DIR[2] = {0.6313f, 0.7755f}; // 14 degrees off A: one swell
constexpr float WAVE_B_CM = 900.0f;
constexpr float WAVE_B_SPEED = 0.10f;
constexpr float WAVE_C_DIR[2] = {0.6f, 0.8f}; // across A and B: the chop that breaks the long crests
constexpr float WAVE_C_CM = 980.0f;
constexpr float WAVE_C_SPEED = 0.13f;
constexpr int WAVE_COUNT = 3;
// Height shares of the three waves. They sum to 0.91, so the crest stays just under `waveHeight`; the shader's
// equivalent factors are 0.7 * (0.7, 0.3, 0.3) with PICA's existing constants (no room for another .constf).
constexpr float WAVE_MIX[WAVE_COUNT] = {0.49f, 0.21f, 0.21f};
inline const float* waveDir(int which) { return which == 2 ? WAVE_C_DIR : which ? WAVE_B_DIR : WAVE_A_DIR; }
inline float waveCm(int which) { return which == 2 ? WAVE_C_CM : which ? WAVE_B_CM : WAVE_A_CM; }
inline float waveSpeed(int which) { return which == 2 ? WAVE_C_SPEED : which ? WAVE_B_SPEED : WAVE_A_SPEED; }
// The water's sheen (fix140): water seen from afar mirrors the sky, close below it is dark and clear. A Fresnel by the view
// depth d: f = t / (1 + t), t = d * WATER_SHEEN_PER_CM; the colour is WATER_SHEEN_BASE + WATER_SHEEN_RANGE * f times, the fog
// factor (the horizon's colour, the sky) is cut by WATER_SHEEN_SKY * f. world_full.v.pica has the same numbers, as constants
// that the waves use too (consts.w, wc.y, wkA.z, wkA.w): change them together.
constexpr float WATER_SHEEN_PER_CM = 0.00125f;
constexpr float WATER_SHEEN_BASE = 0.7f;
constexpr float WATER_SHEEN_RANGE = 0.6f;
constexpr float WATER_SHEEN_SKY = 0.4f;
// The phase (0..1) of wave A (which = 0), B (1) or C (2) at `origin` at time `seconds`; in double, as windPhaseAt.
inline float wavePhaseAt(const float origin[3], double seconds, int which) {
	if (which < 0 || which >= WAVE_COUNT) which = 0;
	const float* d = waveDir(which);
	const double cm = double(waveCm(which));
	const double speed = double(waveSpeed(which));
	double t = seconds * speed + (double(origin[0]) * double(d[0]) + double(origin[2]) * double(d[1])) / cm;
	t -= floor(t);
	return float(t);
}
// How the waves lift the water at (x, z) at time `seconds`, as the vertex shader does: the height (cm) at full weight and
// 1 for the crest `height`; and the slope there (cm of height per cm along x and z) - `weight` 0..1 of the corner's share.
inline void waveSurfaceAt(float x, float z, double seconds, float height, float weight, float& lift, float& slopeX, float& slopeZ) {
	lift = slopeX = slopeZ = 0.0f;
	for (int k = 0; k < WAVE_COUNT; ++k) {
		const float* d = waveDir(k);
		const double cm = double(waveCm(k));
		const double speed = double(waveSpeed(k));
		double t = seconds * speed + (double(x) * double(d[0]) + double(z) * double(d[1])) / cm;
		t -= floor(t);
		const float xs = float(t + t - 1.0);
		const float edge = 1.0f - (xs < 0 ? -xs : xs);
		lift += WAVE_MIX[k] * 4.0f * xs * edge;
		// d(4 x (1 - |x|))/dx = 4 - 8 |x|; dx/dt = 2; dt/dposition = direction / wavelength
		const float dw = WAVE_MIX[k] * (4.0f - 8.0f * (xs < 0 ? -xs : xs)) * 2.0f / float(cm);
		slopeX += dw * d[0];
		slopeZ += dw * d[1];
	}
	const float s = height * weight;
	lift *= s;
	slopeX *= s;
	slopeZ *= s;
}
// The wave travels along x + z: one wave per this many cm.
constexpr float WIND_WAVE_CM = 800.0f;
// The wave's phase at `origin` at time `seconds` with `wavesPerSecond`
// passing: worked out in double, so it stays exact far from the world's
// middle and long into the game, and the wave runs on unbroken from chunk
// to chunk (the shader adds the corner's offset from the origin).
inline float windPhaseAt(const float origin[3], double seconds, float wavesPerSecond) {
	double t = seconds * double(wavesPerSecond) + (double(origin[0]) + double(origin[2])) / double(WIND_WAVE_CM);
	t -= floor(t);
	return float(t);
}

// Sets the dequantisation transform for the following draws:
// world = origin + position * posScale. `fx` (may be null: none) applies
// until the next call.
void setChunkTransform(const float origin[3], float posScale, float uvScale, const ChunkFx* fx = nullptr);
// materialFlags: MaterialFlags from world.h. A null texture draws white.
// opacity scales the alpha of blended materials; uvOffset is added to the
// texture coordinates (scrolling water).
void setMaterial(Texture* t, u32 materialFlags, float opacity = 1.0f, float uvOffsetU = 0.0f, float uvOffsetV = 0.0f);
void draw(Mesh* m, u32 firstIndex, u32 indexCount);
// Dissolve: of the draws that follow only the share `visible` (0..1) of
// their pixels is drawn, picked by a fixed 8x8 pattern on the screen (alpha
// test against a noise texture; PICA has no blending that keeps the depth
// buffer right). 1 = everything, as normal. PASS_WORLD only; frameBegin
// resets it to 1. Objects coming into their draw distance are dissolved in
// with it rather than appearing at once.
void setFade(float visible);
// False where the backend cannot dissolve (setFade then draws everything).
bool fadeSupported();
// Both faces of the following draws, not only the front (PASS_WORLD; the
// other passes draw both anyway). setPass and frameBegin end it.
void setTwoSided(bool both);
// Draw-once (PASS_BLEND): while on, a pixel is drawn at most once by the following draws - the first triangle there
// wins, the ones over it are not drawn. A flat shape made of overlapping parts (the hero's body thrown onto the
// ground) then darkens the ground evenly, not twice and thrice where an arm lies over the body. Each `true` starts
// a new shape (what an earlier one drew does not count). setPass, frameBegin and eyeBegin end it.
void setDrawOnce(bool on);

// Skinned geometry (characters). The mesh is made with meshCreate from
// vertices in the layout model.h describes: every vertex follows two of the
// `bones` of the draw call.
struct SkinDraw {
	// boneCount matrices of 12 floats (3 rows of 4): rest position in model
	// space -> position relative to `origin`.
	const float* bones;
	u32 boneCount;   // at most MODEL_PALETTE
	float origin[3]; // where the model stands in the world
	float posScale, uvScale;
	float light[3];  // colour the character is lit with, time of day included
};
// Uses the material set with setMaterial. PASS_WORLD only.
void drawSkinned(Mesh* m, u32 firstIndex, u32 indexCount, const SkinDraw& skin);
// ---- the 2D overlay: menus and the HUD ----
// Drawn last, over the picture: no depth, no fog, no culling, blended by
// alpha. A quad is an axis-aligned rectangle of the screen (pixels, origin
// top left, x1 and y1 not included) showing a rectangle of the texture
// (texels), the texel multiplied by the colour. The texture is white with
// the given coverage as alpha (and as brightness: a half-covered texel is
// half as bright, the same on both backends).
struct UiQuad {
	i16 x0, y0, x1, y1;
	u16 u0, v0, u1, v1;
	u8 rgba[4];
};
// `coverage`: w * h bytes, rows from the top, 0..255. Freed with textureDestroy.
// `smooth`: filtered and clamped at the edges (a soft shape drawn in the
// world, like the shadows under the characters) instead of texel-exact.
Texture* uiTextureCreate(u16 w, u16 h, const u8* coverage, bool smooth = false);
// A picture in colour for the overlay: `rgb565` is w * h pixels, rows from the top. Drawn through uiDraw
// like the others (the quads' colour tints it, their alpha fades it). Freed with textureDestroy.
Texture* uiTextureCreateColor(u16 w, u16 h, const u16* rgb565);
// The same with transparent parts: `rgba4` is w * h texels of 4 bits each, red in the top nibble, alpha in the bottom one.
Texture* uiTextureCreateRGBA4(u16 w, u16 h, const u16* rgba4);
// After the frame's 3D passes, before frameEnd. Quads of one alpha are one
// draw call: keep them together.
void uiDraw(Texture* t, const UiQuad* quads, u32 count);
// Most quads a frame can draw (the rest is dropped).
constexpr u32 UI_MAX_QUADS = 1500;

void frameEnd();

// The picture of the top screen's last finished frame (what is on show; the left eye in 3D), shrunk into w x h RGB565,
// rows from the top - for the picture of a saved game. Call between frames. False if the backend has no frame yet.
bool captureFrame(u16* rgb565, int w, int h);

// Destroyed textures and meshes may stay allocated until the GPU has finished
// the frame that last used them. This waits for that and frees them now. Call
// it outside a frame, before allocating a lot at once (a world switch).
void releaseDestroyed();

MemStats memStats();
FrameStats frameStats();

// ---- OpenGothic/streaming geometry bridge --------------------------------
// The Tempest port adapter submits OpenGothic world triangles in world space
// with per-vertex UV and lighting. The host software backend rasterises them
// directly; the PICA backend batches them into its existing world shader.
struct OgVertex {
	float pos[3];
	float u, v;
	float r, g, b, a;
};

struct OgStats {
	u32 trianglesSubmitted;
	u32 trianglesRasterised;
	u32 verticesSubmitted;
	u32 draws;
	u32 batches;
	u32 skipped;
};

// Creates a PICA/RGBA8 texture from top-down RGBA8 pixels (POT textures are
// resampled to the allowed 8..1024 range). Freed with textureDestroy.
Texture* ogTextureCreateRGBA(u16 w, u16 h, const u8* rgba);
// Creates a PICA ETC1/ETC1A4 texture from data already in PICA tile order
// (8x8 tiles, bottom-up rows; ETC1A4 carries 8 alpha bytes before the reversed
// ETC1 block). Used on the console to fit OpenGothic's textures in memory.
Texture* ogTextureCreateETC1(u16 w, u16 h, const u8* data, bool alpha);
// viewProject is in Tempest's column-major storage: element (row r, col c) is
// viewProject[c * 4 + r]. Must run inside frameBegin..frameEnd on the PICA
// backend; the host software backend starts immediately.
bool ogBegin(const float viewProject[16]);
void ogSetTexture(Texture* t, bool alphaTest);
// Material state of the following ogMesh/ogTriangle batches. A change flushes
// the current batch, as a texture change does. `materialFlags` is MaterialFlags.
void ogSetMaterial(u32 materialFlags, float opacity = 1.0f);
// Flushes the accumulated batch (e.g. before switching the gfx pass).
void ogFlushBatch();
void ogTriangle(const OgVertex& a, const OgVertex& b, const OgVertex& c);
// Indexed batch of transformed world-space vertices (indices refer to verts[]).
void ogMesh(const OgVertex* verts, u32 vertexCount, const u16* indices, u32 indexCount);
// Slice of the current batch for callers that fill vertices/indices in place.
// The pointers are valid until ogMeshCommit; indices must include vertexBase.
struct OgMeshSlice {
	OgVertex* verts = nullptr;
	u16* indices = nullptr;
	u16 vertexBase = 0;
};
bool ogMeshBegin(u32 vertexCount, u32 indexCount, OgMeshSlice* out);
void ogMeshCommit(u32 vertexCount, u32 indexCount);
// Persistent static geometry: material changes and direct draws of a Mesh
// created with meshCreate() from packed WorldVertex data, while ogBegin() is
// active. The mesh must outlive the frame; ogCachedMaterial also applies the
// setMaterial() state of the legacy world path on the console.
void ogCachedMaterial(Texture* t, u32 materialFlags, float opacity = 1.0f);
void ogCachedDraw(Mesh* m, const float origin[3], float posScale, float uvScale = 1.0f / 1024.0f);
// One streaming mesh for merged static world geometry: the caller writes
// WorldVertex/i16 indices directly into backend-owned linear buffers, then
// issues one ogCachedMaterial + ogMergedDraw per contiguous material range.
// ogMergedEnd() flushes the buffers and retires the mesh after the frame.
bool ogMergedBegin(u32 vertexCount, u32 indexCount, WorldVertex** verts, u16** indices);
void ogMergedDraw(u32 firstIndex, u32 indexCount, const float origin[3], float posScale,
                  float uvScale = 1.0f / 1024.0f);
void ogMergedEnd();
// Persistent merged static geometry owned by the caller (destroy with
// meshDestroy): write directly into the backend buffer, finish once, then
// draw material ranges from it every frame without touching the vertices.
bool ogMeshWriteBegin(u32 vertexCount, u32 indexCount, WorldVertex** verts, u16** indices);
Mesh* ogMeshWriteEnd();
void ogCachedDrawRange(Mesh* m, u32 firstIndex, u32 indexCount, const float origin[3], float posScale,
                       float uvScale = 1.0f / 1024.0f);
void ogEnd();
// Host software backend: 400x240 RGBA8 image, row 0 at the top. PICA: null
// (the frame goes straight to the screen).
const u8* ogFramebuffer();
OgStats ogStats();

} // namespace gfx
} // namespace g3
