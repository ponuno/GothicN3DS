// Reusable OpenGothic runtime loop for the port's platform entry points.
//
// OpenGothic owns the world, objects and game logic; the port's own renderer
// (gfx_c3d / gfx_soft) presents the scene and the port's settings/UI over it.
#pragma once

#include "settings.h"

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

namespace g3 {
class Canvas;
}

namespace PortEngine {

class PortUi;

struct OpenGothicConfig {
	const char* pakPath = nullptr;     // optional G3PK data.pak (with vfs/ + baked assets)
	const char* legacyPakPath = nullptr; // G3PK with baked Legacy G3WD/G3CH assets (defaults to pakPath)
	const char* collisionDir = nullptr;  // directory with <world>.col compact collision caches (defaults to legacy pak dir/collision)
	bool legacyWorld = true;           // draw the static baked world with Legacy g3::World
	const char* uiPakPath = nullptr;   // optional G3PK data.pak for legacy UI assets (defaults to pakPath)
	const char* vfsRoot = nullptr;     // already materialized OpenGothic root
	const char* tempParent = nullptr;  // optional parent directory for materialization
	const char* world = nullptr;       // optional world override (default: Gothic::defaultWorld())
	const char* settingsPath = nullptr; // optional port settings.bin
	int argc = 0;                      // optional explicit OpenGothic CommandLine arguments
	const char** argv = nullptr;
	uint32_t width = 400;
	uint32_t height = 240;
	const char* modIni = nullptr; // optional System INI filename for generated -game: arguments
	bool startMenu = true;         // show the Legacy start screen (script/menu + startscreen) at startup
};

// Platform-neutral held buttons mapped to OpenGothic actions by the runtime.
enum OpenGothicButton : uint32_t {
	OGButton_Forward     = 1u << 0,
	OGButton_Back        = 1u << 1,
	OGButton_Left        = 1u << 2,
	OGButton_Right       = 1u << 3,
	OGButton_RotateL     = 1u << 4,
	OGButton_RotateR     = 1u << 5,
	OGButton_Jump        = 1u << 6,
	OGButton_Action      = 1u << 7,
	OGButton_Weapon      = 1u << 8,
	OGButton_Parade      = 1u << 9,
	OGButton_Walk        = 1u << 10,
	OGButton_Sneak       = 1u << 11,
	OGButton_ActionLeft  = 1u << 12,
	OGButton_ActionRight = 1u << 13,
	OGButton_LookBack    = 1u << 14,
	OGButton_FirstPerson = 1u << 15,
	// Legacy 3DS controller layout.
	OGButton_Cycle       = 1u << 16, // ZL: next weapon / bow / spell
	OGButton_Focus       = 1u << 17, // ZR: lock / unlock the target
	OGButton_DpadUp      = 1u << 18,
	OGButton_DpadDown    = 1u << 19,
	OGButton_DpadLeft    = 1u << 20,
	OGButton_DpadRight   = 1u << 21,
};

// Raw input for the Legacy 3DS UI (bottom touch screen and panel buttons).
struct OpenGothicPanelInput {
#ifdef G3DS_RG52
	int radialSlot = -1;
	bool selectHeld = false;
#endif
	bool touching = false;
	int touchX = 0, touchY = 0;
	bool up = false, down = false, left = false, right = false;
	bool confirm = false, back = false, assign = false;
	bool prevTab = false, nextTab = false;
	bool drop = false, dropAll = false;
	bool select = false; // SELECT pressed (opens/closes the panel)
	bool quickMenu = false;
	bool torch = false;
};

struct OpenGothicInput {
	// C-Stick: -1..1, right positive, up positive. The runtime applies the
	// "invert Y" setting and the camera speed just like the Legacy engine.
	float lookX = 0.0f;
	float lookY = 0.0f;
	// Circle Pad: -1..1, right positive, up positive.
	float moveX = 0.0f;
	float moveY = 0.0f;
	uint32_t buttons = 0; // held OpenGothicButton bits
	OpenGothicPanelInput panel;
};

// Input for the port's own settings menu (engine/menu.h).
struct OpenGothicMenuInput {
	bool up = false, down = false, left = false, right = false;
	bool confirm = false, back = false, close = false, rename = false;
};

enum class OpenGothicMenuResult : uint8_t {
	None,
	Closed,
	Changed,
	Exit,
};

enum class OpenGothicStartMenuResult : uint8_t {
	None,
	Closed,
	Changed,
	Exit,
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
	// Presents the OpenGothic world through the port's renderer and draws
	// the port's UI (settings menu/HUD) inside one gfx frame.
	bool render(uint8_t frameId = 0);

	// Port settings and the pause/settings menu (engine/settings.h, menu.h).
	g3::Settings& settings();
	const g3::Settings& settings() const;
	void applySettings();
	bool saveSettings();
	bool quickSave();
	bool quickLoad();
	void trimMemory();
	bool menuOpen() const;
	void openMenu();
	void closeMenu();
	OpenGothicMenuResult menuInput(const OpenGothicMenuInput& in);
	// Legacy main menu (script/menu's MENU_MAIN over STARTSCREEN), shown at
	// startup until New Game, Continue, Load or Exit. The options and load
	// pages reuse the port's own g3::Menu over the start screen.
	bool startMenuActive() const;
	bool videoActive() const;
	void openStartMenu();
	OpenGothicStartMenuResult startMenuInput(const OpenGothicMenuInput& in);
	// Opens the Archolos 2.0 credits (MOTD then BASE) over the game, closing
	// the pause menu if needed. False when data.pak has no credits assets.
	bool openCredits();
	bool creditsActive() const;

	Tempest::Attachment* target();
	Tempest::Device& device();
	const std::string& rootPath() const;

	// Legacy bottom screen: draw/update the panel and retrieve its canvas.
	bool updateBottomScreen();
	const g3::Canvas* bottomCanvas() const;
	bool uiPageOpen() const;
	uint32_t uiPage() const;
	PortUi* ui();
	const PortUi* ui() const;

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
