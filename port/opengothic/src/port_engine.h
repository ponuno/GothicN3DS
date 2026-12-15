#pragma once

namespace Tempest {
class Device;
}

// Port engine boundary used by the headless host harness.
namespace PortEngine {

// Returns the placeholder Tempest::Device used by the host engine shims.
Tempest::Device& device();

} // namespace PortEngine
