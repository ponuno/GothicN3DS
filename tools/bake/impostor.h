// 2D billboards for large world objects (g3ds-bake --impostor).
//
// A large static object (a tree, a bush, a house, a ship) is rendered once into a small RGBA image:
// two orthographic side views side by side (from +Z in the left tile, from +X in the right tile),
// with its own textures, alpha cut-out and the same top-down shading the 3D object gets. The
// importer then puts two crossed cut-out quads at every placement of that object and marks the
// original triangles BATCH_LOD_FULL_ONLY: the chunks draw the quads only when the cluster is far
// (the existing WORLDF_LOD / BatchLod mechanism), so near the camera the real mesh is still used.
#pragma once
#include "scene.h"

#include <vector>

namespace g3 {

struct ImpostorTri {
	float p[3][3];      // model space
	float uv[3][2];
	float n[3][3];      // model space normals (for the top-down shading; zero: face normal)
	const SrcImage* tex = nullptr; // null: the flat colour
	u8 color[3] = {255, 255, 255};
};

struct ImpostorAtlas {
	int tile = 0;
	SrcImage image;     // width = 2 * tile, height = tile: left = view from +Z, right = view from +X
	float center[3] = {0, 0, 0}; // model-space centre of what was rendered
	float half = 0;              // model-space half extent (the square that was fitted into a tile)
	u32 opaque = 0;              // texels with alpha above the cut-out
};

// Renders the triangles into the two-view atlas. `pad` is the transparent margin in tile pixels.
// Returns an empty image when there is nothing to draw.
ImpostorAtlas renderImpostorAtlas(const std::vector<ImpostorTri>& tris, int tile = 64, int pad = 1);

// Experimental far 2D LOD for large static structures of the world mesh itself (cities, houses,
// walls, roofs; g3ds-bake --impostor-world). Groups building-like opaque triangles into spatial
// cells, renders each chosen cell into the two-view atlas and replaces its triangles at distance
// by crossed cut-out quads (the same BatchLod far-only mechanism as the object impostors).
struct WorldImpostorOptions {
	bool enabled = false;
	float cellCm = 1600.0f;    // spatial cell edge, cm
	u32 minTriangles = 300;    // a cell with fewer building triangles is left alone
	float minHeight = 400.0f;  // cm: a cell must stand this tall
	u32 maxCells = 0;          // 0: no limit; otherwise the heaviest cells first
	int tile = 64;             // atlas tile edge, pixels (power of two)
};

struct WorldImpostorStats {
	u32 cells = 0;          // cells that got a billboard
	u32 candidates = 0;     // building-like cells looked at
	u32 skippedSmall = 0;   // fewer than minTriangles
	u32 skippedLow = 0;     // lower than minHeight
	u32 skippedTexture = 0; // could not render (no texture or no opaque pixels)
	u32 textures = 0;
	u64 fullTriangles = 0;
	u64 billboardTriangles = 0;
};

void buildWorldImpostors(SrcScene& scene, const WorldImpostorOptions& opt, WorldImpostorStats& stats);

} // namespace g3
