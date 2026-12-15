// Reusable OpenGothic runtime loop for the port's platform entry points.
//
// The host harness and the 3DS main both use the same Gothic/Resources/
// CommandLine/GameSession/Renderer lifecycle; the platform supplies the
// Tempest adapter (CPU/PICA), audio output and the data.pak source.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace Tempest {
class Attachment;
class Device;
}

class Camera;
class GameSession;
class World;
class Npc;

namespace PortEngine {

struct OpenGothicConfig {
	const char* pakPath = nullptr;    // optional G3PK data.pak (with vfs/ + baked assets)
	const char* vfsRoot = nullptr;    // already materialized OpenGothic root
	const char* tempParent = nullptr; // optional parent directory for materialization
	const char* world = nullptr;      // optional world override (default: Gothic::defaultWorld())
	int argc = 0;                     // optional explicit OpenGothic CommandLine arguments
	const char** argv = nullptr;
	uint32_t width = 400;
	uint32_t height = 240;
	bool forceG1 = true; // added when arguments are generated from vfsRoot
};

struct OpenGothicInput {
	float lookX = 0.0f; // -1..1 (right positive), applied to the camera
	float lookY = 0.0f; // -1..1 (down positive)
	float moveX = 0.0f; // free-camera movement, -1..1
	float moveY = 0.0f;
};

class OpenGothicRuntime {
public:
	OpenGothicRuntime();
	~OpenGothicRuntime();
	OpenGothicRuntime(const OpenGothicRuntime&) = delete;
	OpenGothicRuntime& operator=(const OpenGothicRuntime&) = delete;

	bool start(const OpenGothicConfig& cfg, std::string* error = nullptr);
	void stop();
	bool active() const;

	// Advances OpenGothic by dtMs. Safe after a world transition: the
	// session is looked up through Gothic::inst() every time.
	void tick(uint32_t dtMs, const OpenGothicInput& input = OpenGothicInput {});
	// Encodes and submits one Renderer::draw call into the runtime target.
	bool render(uint8_t frameId = 0);

	Tempest::Attachment* target();
	Tempest::Device& device();
	const std::string& rootPath() const;

	GameSession* session();
	World* world();
	Npc* player();
	Camera* camera();
	const std::string& worldName() const;
	uint32_t npcCount() const;
	bool hasPlayer() const;

private:
	struct Impl;
	Impl* impl_ = nullptr;
};

} // namespace PortEngine
