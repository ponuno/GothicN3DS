#pragma once

namespace g3 {
class AudioOut;
}

namespace Tempest {
class Device;
}

// Port engine boundary used by the headless host harness.
namespace PortEngine {

// Returns the Tempest::Device backed by the port's software engine.
Tempest::Device& device();

// Routes Tempest::SoundEffect playback to the platform audio interface (may
// be null: silent host).
void setAudioOut(g3::AudioOut* out);
g3::AudioOut* audioOut();

} // namespace PortEngine
