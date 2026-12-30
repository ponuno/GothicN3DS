// Text and rectangles over the picture (menus, the HUD), drawn through the
// backend's 2D overlay (gfx::uiDraw) with the font of engine/ui_font.h.
//
// Quads are collected during the frame and drawn by flush(), in the order
// they were added (a panel first, then the text on it).
#pragma once
#include "gfx.h"

namespace g3 {
#ifdef G3DS_RG52
namespace gfx {
struct UiTriangle {
	struct Vertex { float x, y, u, v; } vertices[3];
	u32 rgba;
	int blend;
};
void uiTriangle(Texture* texture, const UiTriangle& triangle);
}
#endif

// Colours are 0xRRGGBBAA.
namespace ui {
constexpr u32 WHITE = 0xFFFFFFFFu, GREY = 0xB4B4B4FFu, DARK = 0x707070FFu, GOLD = 0xE8C77AFFu, RED = 0xC8463CFFu,
              GREEN = 0x78C850FFu, BLACK = 0x000000FFu, PANEL = 0x141210C8u, SHADE = 0x00000080u;
enum Size { TEXT = 0, TITLE = 1 };
enum Align { LEFT, CENTER, RIGHT };

// The font, for drawing it elsewhere (the bottom screen draws it itself).
struct GlyphBox {
	int x, y, w, h;    // in the atlas
	int left, top;     // from the pen at the top of the line
	int advance;
};
// The glyph of a character ('?' for one the font lacks); false for none at all.
bool glyph(u32 code, int size, GlyphBox& out);
// How much of a texel of the atlas the glyphs cover, 0..15.
int coverage(int x, int y);
// The game's own font ("font/ui" of the archive, g3ds/font.h), used before the
// built-in one: set before Ui::init(). False (and the built-in font stays) if
// the data is damaged; clearGameFont() goes back to the built-in one.
bool setGameFont(const void* data, u32 size);
void clearGameFont();
} // namespace ui

class Ui {
public:
	Ui() = default;
	~Ui() { release(); }
	Ui(const Ui&) = delete;
	Ui& operator=(const Ui&) = delete;

	// Makes the font texture. False if the backend could not (then nothing is drawn).
	bool init();
	void release();
	bool ready() const { return _font != nullptr; }

	// Text (UTF-8; Latin, Cyrillic and a few signs - others show as '?')
	// with its top at `y`. Returns the width it took. A one-pixel shadow
	// under it keeps it readable over a bright sky.
	int text(int x, int y, const char* utf8, u32 rgba = ui::WHITE, int size = ui::TEXT, int align = ui::LEFT, bool shadow = true);
	int measure(const char* utf8, int size = ui::TEXT) const;
	static int lineHeight(int size = ui::TEXT);
	void rect(int x0, int y0, int x1, int y1, u32 rgba);
	// A picture of the inventory (ItemIcon), `scale` times its 16 pixels: its
	// shape dark, shaded in `tint` (0xRRGGBBAA, the alpha ignored) over it.
	void icon(int x, int y, u8 icon, u32 tint, int scale, u8 alpha = 255);
	// An outline one pixel wide.
	void frame(int x0, int y0, int x1, int y1, u32 rgba);
	// fix213: a box in the game's own manner - warm dark ground, a bronze edge with a black line inside it.
	void box(int x0, int y0, int x1, int y1, u32 fill = 0x120D08CCu);
	// A key of a control hint in such a box, its meaning after it. Returns the width taken.
	struct KeyHint {
		const char* key;
		const char* what;
		bool on = true;
	};
	int keyHint(int x, int y, const char* key, const char* what, u32 colour = ui::WHITE, bool on = true);
	// The same hints centred on `cx` (an optional word before them); returns the width taken.
	int keyHints(int cx, int y, const KeyHint* hints, int count, u32 colour = ui::WHITE, const char* prefix = nullptr,
	             u32 back = 0);
	int keyHintsWidth(const KeyHint* hints, int count) const;
	// A bar filled to `share` (0..1) of its width.
	void bar(int x0, int y0, int x1, int y1, float share, u32 fill, u32 back = 0x000000A0u);

	// A picture in colour (gfx::uiTextureCreateColor) over the whole screen, faded to `alpha`: what was added
	// before is drawn first, so it lies over that and under what comes after.
	void picture(gfx::Texture* tex, int texW, int texH, u8 alpha);
	// The same into a rectangle of the screen: texels (0, 0)..(texW, texH) of `tex` drawn over x0, y0 .. x1, y1, tinted
	// by `rgba` (white: as it is; its alpha fades it).
	void picture(gfx::Texture* tex, int texW, int texH, int x0, int y0, int x1, int y1, u32 rgba);
	// fix192: texels (u0, v0)..(u1, v1) of `tex` over x0, y0 .. x1, y1 (a part of a picture, made larger: the map).
	void pictureRegion(gfx::Texture* tex, int u0, int v0, int u1, int v1, int x0, int y0, int x1, int y1, u32 rgba);

	// Draws what was added and starts over. Call between the 3D passes and
	// gfx::frameEnd.
	void flush();
	// Deferred recording (console): build the frame's draw list on the game
	// thread and replay it on the render thread. Quads and pictures stay in
	// order; no gfx call is made until replay().
	void beginDeferred();
	void replay();
#ifdef G3DS_RG52
	void triangle(gfx::Texture* texture, const gfx::UiTriangle& triangle);
#endif
	u32 pending() const { return _count; }
	u32 dropped() const { return _dropped; }

private:
	struct Op { gfx::Texture* tex; u32 first, count; };
#ifdef G3DS_RG52
	static constexpr u32 MAX_OPS = 256;
	gfx::UiTriangle _triangles[MAX_OPS];
#else
	static constexpr u32 MAX_OPS = 32;
#endif
	void quad(int x0, int y0, int x1, int y1, int u0, int v0, int u1, int v1, u32 rgba);
	void pictureQuad(gfx::Texture* tex, int x0, int y0, int x1, int y1,
	                 int u0, int v0, int u1, int v1, u32 rgba);

	gfx::Texture* _font = nullptr;
	gfx::UiQuad _quads[gfx::UI_MAX_QUADS];
	Op _ops[MAX_OPS] = {};
	u32 _count = 0, _dropped = 0;
	u32 _opCount = 0, _batchStart = 0;
	bool _deferred = false;
};

// The next character of a UTF-8 string (advancing `s`); 0 at its end.
u32 utf8Next(const char*& s);

// A text of the game's scripts as UTF-8. The scripts are in the code page of
// the copy of the game: 1251 for a Russian one, 1252 for the German, English
// and the like; which it is is told from the text (Cyrillic text is nearly
// all upper half). Letters of 1252 the font lacks lose their marks ("ä" ->
// "a"). Text that is valid UTF-8 already stays as it is. Always ends `out`.
void scriptText(const char* in, char* out, u32 size);

} // namespace g3
