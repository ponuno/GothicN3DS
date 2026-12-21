// Legacy 3DS interface for the OpenGothic runtime.
//
// The port reuses the original port's InventoryPanel/Canvas and InventoryView
// model (engine/panel.*, engine/inventory.*) but fills it from OpenGothic's
// World/Npc/Item/GameScript state.  The old DialogMenu/InventoryMenu widgets are
// never shown: PortUi owns the bottom screen, dialogue pipe, containers,
// lockpicking, trade and document pages.
#pragma once

#include "og_runtime.h"
#include "ui/chapterscreen.h"
#include "ui/documentmenu.h"

#include <cstdint>
#include <memory>
#include <string_view>

class AiOuputPipe;
class Focus;
class Gothic;
class GthFont;
class Interactive;
class Npc;
class Camera;

namespace g3 {
class Canvas;
class Ui;
}

namespace PortEngine {

class PortUi {
public:
	PortUi();
	~PortUi();
	PortUi(const PortUi&) = delete;
	PortUi& operator=(const PortUi&) = delete;

	// Opens uiPakPath (data.pak: pic/*, icon/*, font/ui) and creates the panel.
	bool init(const char* uiPakPath);
	void shutdown();
	// Called when a new world/session is installed.
	void reset();
	void bindGothic(Gothic& gothic);
	void unbindGothic(Gothic& gothic);

	// Per-frame input/presentation, called around Gothic::tick().
	// `capture` is true when the Legacy UI owns the game controls for this frame.
	void preTick(Gothic& gothic, uint32_t dtMs, float dtSec, const OpenGothicPanelInput& in, bool& capture);
	void postTick(Gothic& gothic, uint32_t dtMs, float dtSec);
	// The world focus and combat target shown by the top-screen HUD.
	void setHudState(const Focus& focus, const Npc* target, bool locked);
	// The selected item's visual when the top-screen showcase model is up.
	bool showcaseVisual(std::string_view& visual) const;
	// Draws the top-screen overlay into the shared port Ui (before Ui::flush()).
	void drawTop(g3::Ui& ui, Gothic& gothic);
	// Redraws the bottom canvas if needed; true when the canvas changed.
	bool drawBottom();
	const g3::Canvas* canvas() const;

	// Focus interaction hook for the runtime's A button routing.
	bool wantsFocusAction(const Focus& focus, const Npc& player) const;
	void handleFocusAction(Gothic& gothic, const Focus& focus);

	// Signals callbacks (bound to Gothic).
	void onDialogPipe(Npc& player, Npc& npc, AiOuputPipe*& out);
	bool isNpcInDialog(const Npc* npc) const;
	void onPrint(std::string_view msg);
	void onPrintScreen(std::string_view msg, int x, int y, int time, const GthFont& font);
	void onShowDocument(const DocumentMenu::Show& doc);
	void onIntroChapter(const ChapterScreen::Show& chapter);

	// State queries (platform/tests).
	bool pageOpen() const;
	bool dialogActive() const;
	bool applyDialogCamera(Camera& camera) const;
	bool trading() const;
	bool documentActive() const;
	uint32_t page() const;
	uint32_t viewVersion() const;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace PortEngine
