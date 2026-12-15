#pragma once

namespace g3 {
class AudioOut;
}

namespace Tempest {
class Device;
}

#include <cstdint>

// Port engine boundary used by the headless host harness.
namespace PortEngine {

struct RenderStats {
	uint64_t visibilityClusters = 0;
	uint64_t visibleClusters    = 0;
	uint64_t sceneDrawCalls     = 0;
	uint64_t sceneInstances     = 0;
	uint64_t sceneTriangles     = 0;
	uint64_t fullscreenPasses   = 0;
};

// Returns the Tempest::Device backed by the port's software engine.
Tempest::Device& device();

// Routes Tempest::SoundEffect playback to the platform audio interface (may
// be null: silent host).
void setAudioOut(g3::AudioOut* out);
g3::AudioOut* audioOut();

// OpenGothic-path counters from the last recorded command buffer.
RenderStats renderStats();

} // namespace PortEngine
