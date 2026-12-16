#pragma once

namespace g3 {
class AudioOut;
}

namespace Tempest {
class Device;
class StorageBuffer;
class Texture2d;
}

namespace g3 {
namespace gfx {
struct Texture;
}
}

#include <cstddef>
#include <cstdint>
#include <string>

// Port engine boundary used by the headless host harness.
namespace PortEngine {

struct RenderStats {
	uint64_t visibilityClusters = 0;
	uint64_t visibleClusters    = 0;
	uint64_t sceneDrawCalls     = 0;
	uint64_t sceneInstances     = 0;
	uint64_t sceneTriangles     = 0;
	uint64_t fullscreenPasses   = 0;
	uint64_t farCulledInstances = 0;
	uint64_t farCulledTriangles = 0;
};

// Returns the Tempest::Device backed by the port's software engine.
Tempest::Device& device();

// Routes Tempest::SoundEffect playback to the platform audio interface (may
// be null: silent host).
void setAudioOut(g3::AudioOut* out);
g3::AudioOut* audioOut();

// OpenGothic-path counters from the last recorded command buffer.
RenderStats renderStats();

// Persistent ETC1 cache shared by the host baking run and the console.
void setTextureCacheDir(const std::string& dir);

// World-space camera eye for CPU-side distance culling of scene instances.
void setSceneCamera(float x, float y, float z);

// Access to the CPU-side bytes of a Tempest storage/vertex/index buffer
// created by the port adapter. Used by the presentation bridge to read the
// meshes and per-object/bone data owned by OpenGothic's world objects without
// going through OpenGothic's GPU-driven Renderer.
const uint8_t* tempestBufferData(const Tempest::StorageBuffer& buf, size_t* size);

// Converts/caches a Tempest texture as a renderer texture (ETC1 cache on the
// console, RGBA8 on the host). Returns null for a missing texture.
g3::gfx::Texture* tempestTextureGfx(const Tempest::Texture2d* tex);

// Presentation statistics from the port renderer (filled by the bridge).
void setRenderStats(const RenderStats& stats);

} // namespace PortEngine
