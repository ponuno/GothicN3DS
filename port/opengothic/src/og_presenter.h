// Presentation bridge between OpenGothic's world state and the port's own
// PICA/software renderer.
//
// OpenGothic still owns the world objects, their meshes, textures, skeleton
// poses and instance transforms, but its GPU-driven Renderer/Shaders pipeline
// is not used. This class walks the public scene lists of WorldView and emits
// the visible geometry through the port's gfx bridge (world shaders, ETC1
// textures, per-vertex lighting and CPU skinning of the 4-weight OpenGothic
// skeleton format).
#pragma once

#include <cstdint>

namespace g3 {
struct Settings;
}

class World;
class WorldView;
class Camera;
class DrawClusters;

namespace PortEngine {

#ifdef __3DS__
void invalidateClusterDistance(const DrawClusters& clusters, uint32_t first, uint32_t count = 1);
#endif

struct PresenterStats {
	uint32_t clustersTotal = 0;
	uint32_t clustersVisible = 0;
	uint32_t clustersCulledFrustum = 0;
	uint32_t clustersCulledDistance = 0;
	uint32_t clustersSkipped = 0;
	uint32_t triangles = 0;
	uint32_t vertices = 0;
	uint32_t batches = 0;
	uint32_t skinnedClusters = 0;
	uint32_t cacheEntries = 0;
	uint32_t cacheBytes = 0;
};

class OpenGothicPresenter {
public:
	OpenGothicPresenter();
	~OpenGothicPresenter();
	OpenGothicPresenter(const OpenGothicPresenter&) = delete;
	OpenGothicPresenter& operator=(const OpenGothicPresenter&) = delete;

	// Drops decoded geometry and cached per-world state. Safe to call before
	// the OpenGothic world/resources are destroyed.
	void reset();

	// When the Legacy g3::World path draws baked landscape/static chunks, the
	// presenter skips OpenGothic's own terrain and draws only dynamic VOBs.
	void setLegacyWorld(bool on);
	void setLegacyCharacters(bool on);
	void setLegacyVobs(bool on);
	// Draws the current OpenGothic scene inside frameBegin()..frameEnd().
	// `viewProject` is the Tempest column-major Vulkan-style view-projection
	// matrix (as passed to gfx::ogBegin).
	bool render(World& world, WorldView& view, Camera& camera, const g3::Settings& settings,
	            const float viewProject[16]);

	const PresenterStats& stats() const;

private:
	struct Impl;
	Impl* impl_ = nullptr;
};

} // namespace PortEngine
