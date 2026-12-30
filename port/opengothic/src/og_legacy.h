// Legacy renderer bridge for the OpenGothic runtime.
//
// OpenGothic owns the game state (VM, AI, physics, scripts). The expensive
// 3DS rendering path is the port's Legacy renderer: baked G3WD chunks streamed
// by g3::World, with the Legacy PICA shaders, detail tiers, LOD, visibility
// table, front-to-back chunk ordering and GPU memory budgets. This module
// opens the Legacy world from the same G3PK archive and draws it in the frame
// prepared by OpenGothicRuntime.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <Tempest/Matrix4x4>
#include "settings.h"

namespace g3 {
struct Mat4;
struct Vec3;
struct Settings;
class Pak;
}

class World;

namespace PortEngine {

struct LegacyStats {
	uint32_t chunksTotal = 0;
	uint32_t chunksLoaded = 0;
	uint32_t chunksDrawn = 0;
	uint32_t drawCalls = 0;
	uint32_t triangles = 0;
	uint32_t blendedDrawCalls = 0;
	uint32_t lodChunks = 0;
	uint32_t farTriangles = 0;
	uint32_t residentBytes = 0;
	uint32_t collisionBytes = 0;
	uint32_t loadFailures = 0;
	uint32_t charCandidates = 0;
	uint32_t charKeyMiss = 0;
	uint32_t charModelWait = 0;
	uint32_t charDrawn = 0;
	uint32_t vobDrawn = 0;
	bool active = false;
	bool hasFar = false;
};

#ifdef __3DS__
// Per-frame immutable scene data captured on the game thread. The render
// thread draws from this snapshot while the game thread advances the next
// tick; no Npc/Item/Interactive pointer is dereferenced on the render thread.
struct LegacyCharDraw {
	uint32_t symbol = 0;
	float    pos[3] = {};
	bool     isPlayer = false;
	bool     hasSkel = false;
	bool     armorEmpty = true;
	bool     bodyNonEmpty = false;
	uint32_t keyArmor = 0, keyBody = 0;
	int32_t  bodyTex = 0, skin = 0, headTex = 0, teethTex = 0;
	uint8_t  moveHint = 0;
	bool     aiBusy = false;
	std::string script, body, head, armor;
	std::vector<uint32_t> skelHashes;
	std::vector<Tempest::Matrix4x4> bones;
	};

struct LegacyObjDraw {
	std::string visual;
	Tempest::Matrix4x4 matrix;
	float radius = 0.f;
	};

struct LegacyFrameSnapshot {
	g3::Settings settings;
	float view[16] = {};
	float proj[16] = {};
	float eye[3] = {};
	float fovY = 1.0471976f;
	float zNear = 10.f, zFar = 14000.f, drawCm = 12000.f;
	float hour = 12.f;
	float fogColor[3] = {};
	float clearColor[3] = {};
	float dayLight[3] = {1.f, 1.f, 1.f};
	uint32_t nowMs = 0;
	bool  menuOpen = false;
	bool  showFps = false;
	float displayedFps = 0.f;
	std::string status, menuMessage, showcaseVisual;
	std::vector<LegacyCharDraw> chars;
	std::vector<LegacyObjDraw>  objs;
	};
#endif

// The runtime sets this before constructing an OpenGothic world so the
// OpenGothic world loader can skip building its own visual terrain when the
// Legacy baked world will draw it.
bool legacyWorldEnabled();
void setLegacyWorldEnabled(bool on);
bool legacyVobStreaming();
void setLegacyVobStreaming(bool on);
void setLegacyVobTreeOffset(uint32_t offset);
uint32_t legacyVobTreeOffset();
// Converts OpenGothic's Tempest view (Vulkan-style +Y down, stored column-major)
// to the Legacy left-handed +Y-up view convention used by viewLH().
g3::Mat4 legacyViewFromOpenGothic(const float view[16]);

class LegacyScene {
public:
	LegacyScene();
	~LegacyScene();
	LegacyScene(const LegacyScene&) = delete;
	LegacyScene& operator=(const LegacyScene&) = delete;

	// Opens `world/<name>` from `pakPath` (G3PK with baked Legacy assets).
	// `worldName` may be OpenGothic's "world.zen"; the extension and directory
	// are stripped and the name is lower-cased. Returns false when the archive
	// has no such Legacy world.
	static bool probe(const char* pakPath, std::string_view worldName, const g3::Pak* sharedPak = nullptr);
	// `sharedPak`, when opened from the same `pakPath`, supplies the entry and
	// name tables so this scene does not allocate a second copy of them (the
	// 3DS UI keeps legacy.pak open for the whole session).
	bool open(const char* pakPath, std::string_view worldName, const g3::Settings& settings, bool console,
	          const g3::Pak* sharedPak = nullptr);
	void close();
	bool active() const;
	bool indoor() const;

	void applySettings(const g3::Settings& settings);

	// Loads the chunks around the starting camera synchronously (loading screen).
	void preload(float eyeX, float eyeY, float eyeZ);
	// Camera/scene update. `timeMs` drives texture animation and scrolling.
	void update(const float eye[3], const g3::Settings& settings, uint32_t timeMs);

	// Draws the opaque world (PASS_WORLD must be current).
	void drawOpaque(const g3::Mat4& viewProj, float eyeX, float eyeY, float eyeZ, uint32_t timeMs, bool reflection = false,
	                float waterY = 0.0f);
	// Draws translucent world geometry (PASS_BLEND must be current).
	void drawBlended();
	// Draws OpenGothic characters through the Legacy baked models and the
	// Legacy skinned PICA path (PASS_WORLD must be current).
	void drawCharacters(::World& world, const float light[3], const float eye[3], const g3::Mat4& viewProj,
	                    uint32_t timeMs);
	// Draws world items and moving movers/doors through the Legacy baked
	// model/item.* entries (PASS_WORLD must be current).
	void drawObjects(::World& world, const float light[3], const float eye[3], const g3::Mat4& viewProj,
	                 uint32_t timeMs, const g3::Settings& settings);
#ifdef __3DS__
	// Captures mutable game state for the render thread (game thread only).
	void capture(::World& world, const float eye[3], const g3::Settings& settings, LegacyFrameSnapshot& out);
	// Draws a captured snapshot on the render thread.
	void drawCharacters(const LegacyFrameSnapshot& frame, const float light[3], const float eye[3],
	                    const g3::Mat4& viewProj, uint32_t timeMs);
	void drawObjects(const LegacyFrameSnapshot& frame, const float light[3], const float eye[3],
	                 const g3::Mat4& viewProj, uint32_t timeMs);
#endif
	// Draws the selected inventory item's model turning in the top-screen info box.
	void drawItemShowcase(std::string_view visual, const float eye[3], const float front[3], const float right[3],
	                      const float up[3], float fovY, int screenW, int screenH, int infoX0, int infoX1, int infoY0,
	                      int infoY1, int modelW, float angle);

	// Sky dome and time-of-day lighting (drawn in PASS_SKY..PASS_WORLD).
	void drawSky(float cameraX, float cameraY, float cameraZ, float radius, float hour, uint32_t timeMs);
	void setWaterFrame(float hour, float waterGlint, bool indoor);

	LegacyStats stats() const;
	std::string worldName() const;

private:
	struct Impl;
	Impl* impl_ = nullptr;
};

} // namespace PortEngine
