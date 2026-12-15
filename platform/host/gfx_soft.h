// Host-only extras of the software backend.
#pragma once
#include "gfx.h"

namespace g3 {
namespace gfx {

struct SoftStats {
	u32 trianglesSubmitted;
	u32 trianglesClipped;   // fully outside the frustum
	u32 trianglesBackface;  // wound clockwise on screen
	u32 trianglesRasterised;
	u32 pixelsTested;       // fragments that reached the depth test
	u32 pixelsWritten;      // fragments that passed it (overdraw = written / screen)
	u32 skinnedTriangles;   // of characters ...
	u32 skinnedBackface;    // ... turned away from the camera ...
	u32 skinnedPixels;      // ... and the fragments of theirs that passed the depth test
	u32 lampDraws;          // fix148: world draws lit by lamps (setLamps)
};

// Stereo test aid: how many times eyeBegin was called, and the view of the left eye (frameBegin) and of the right (eyeBegin) last time.
struct SoftEyes {
	u32 count;
	Mat4 left, right;
};
SoftEyes softEyes();

// RGBA8, SCREEN_W x SCREEN_H, row 0 at the top.
const u8* softFramebuffer();
SoftStats softStats();

// ---- OpenGothic Tempest-adapter bridge --------------------------------
// OpenGothic's renderer submits clip-space triangles through its Tempest
// pipeline descriptors.  The port adapter identifies the OpenGothic material
// pass and feeds the decoded geometry here, so the same software PICA path
// (clipping, sub-pixel fill rules, depth test, texture sampling, alpha test)
// draws the world instead of a pass-through blit.
struct SoftOgVertex {
	float clip[4];
	float u, v;
	float r, g, b, a;
	float fog;
};
Texture* softOgTextureCreate(u16 w, u16 h, const u8* rgba);
void softOgBegin();
void softOgSetTexture(Texture* t, bool alphaTest);
void softOgTriangle(const SoftOgVertex& a, const SoftOgVertex& b, const SoftOgVertex& c);
// Debug aid for checking the winding of freshly imported data.
void softSetCulling(bool enabled);
// Test aid: mesh and texture creation fails once the total would exceed
// `bytes` (0 = no limit), like a full linear heap on the console.
void softSetMemoryLimit(u32 bytes);

} // namespace gfx
} // namespace g3
