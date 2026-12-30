#include "lang.h"
#include "panel.h"

#include "g3ds/pak.h"
#include "g3ds/pic.h"
#include "g3ds/script.h"
#include "icons.h"
#include "ui.h"
#include "ui_icons.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace g3 {

namespace {

// The colours of Gothic Classic's console inventory.
constexpr u32 BG_TOP = 0x1E1710FFu, BG_BOTTOM = 0x100B07FFu;
constexpr u32 CELL_FILL = 0x0D0906A0u;     // a cell, darker than the ground
constexpr u32 CELL_LINE = 0x94764AB0u;     // its thin grey edge
constexpr u32 SEL_TOP = 0x93702FFFu, SEL_BOTTOM = 0x3F2D10FFu, SEL_EDGE = 0xF2DC9AFFu;
constexpr u32 TAB_TOP = 0x4D3B22FFu, TAB_BOTTOM = 0x2B2012FFu, TAB_LIGHT = 0xA48649FFu, TAB_DARK = 0x130D06FFu;
constexpr u32 TAB_ON = 0x7F5F2FFFu;
constexpr u32 PILL = 0xC9B58AFFu, PILL_TEXT = 0x1E160BFFu;
constexpr u32 TEXT = 0xE2D8BEFFu, TEXT_DIM = 0xA39878FFu, TITLE = 0xF4E8CAFFu, WARN = 0xE2604EFFu, GOLD = 0xE8C77AFFu;
constexpr u32 HP = 0xB0261EFFu, HP_LIGHT = 0xD8584AFFu, MANA = 0x2A4CBCFFu, MANA_LIGHT = 0x5A7CE8FFu;

// The quick slots' keys, as on the PC's keyboard.
const char* const kKeys[QUICK_SLOTS] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"};
const char* const kPageTitles[] = {"", "Инвентарь", "Дневник", "Персонаж", "Сундук", "Замок", "Разговор"};

// The signs of the tabs, in the order of ItemTab.
const char* const kTabNames[ITEM_TABS] = {"Всё", "Оружие", "Снаряжение", "Магия", "Зелья", "Еда", "Прочее"};

// The same names in the order of the script categories (CategoryOrder of the
// Android port): all, weapons, armor, magic, jewelry, food, potions, docs, misc.
const char* const kCategoryFallback[InventoryView::MAX_CATEGORIES] = {
    "Всё", "Оружие", "Снаряжение", "Магия", "Украшения", "Еда", "Зелья", "Документы", "Прочее"};

int panelTabCount(const InventoryView& v) {
	return v.hasCategories && v.categoryCount >= 1 && v.categoryCount <= InventoryView::MAX_CATEGORIES
	           ? int(v.categoryCount)
	           : int(ITEM_TABS);
}

const char* panelCategoryName(const InventoryView& v, u32 tab) {
	if (!v.hasCategories || tab >= InventoryView::MAX_CATEGORIES) return nullptr;
	if (v.categoryNames[tab][0] == 0) return nullptr;
	return v.categoryNames[tab];
}

// Does an item belong to the current inventory category? With the scripts'
// categories the mask from INV_CAT_GROUPS decides; an empty mask keeps the
// built-in rule of the Android port for each category.
bool panelItemInTab(const InventoryView& v, const ItemEntry& e, u32 tab) {
	if (!v.hasCategories) return tab == TAB_ALL || tabOf(e.kind) == tab;
	if (tab == 0) return true;
	if (tab >= u32(v.categoryCount)) return true;
	const u32 mask = tab < InventoryView::MAX_CATEGORIES ? v.categoryMask[tab] : 0;
	if (mask != 0) return (e.mainFlags & mask) != 0;
	const bool weapons = e.kind == IK_MELEE || e.kind == IK_RANGED || e.kind == IK_AMMO;
	const bool armor = e.kind == IK_ARMOR;
	const bool jewelry = e.kind == IK_AMULET || e.kind == IK_RING;
	const bool magic = e.kind == IK_RUNE || e.kind == IK_SCROLL;
	const bool food = e.kind == IK_FOOD;
	const bool potion = e.kind == IK_POTION;
	const bool docs = e.kind == IK_DOC;
	switch (tab) {
	case 1: return weapons;
	case 2: return armor;
	case 3: return magic;
	case 4: return jewelry;
	case 5: return food;
	case 6: return potion;
	case 7: return docs;
	case 8: return !weapons && !armor && !jewelry && !magic && !food && !potion && !docs;
	default: return true;
	}
}

// The diary's four pages: current, completed, failed, notes.
int diaryTabOf(const InventoryView::Topic& t) {
	if (t.section == 1) return 3;
	if (t.status == 2) return 1;
	if (t.status == 3 || t.status == 4) return 2;
	return 0;
}

// Where the game's LOG_BACK puts its rows and columns, in the 512x512
// picture (see the texture): horizontal rules at y=78,141,204,267,330,393,
// the column divider at x=188. The panel scales the layout to its 320x240
// screen. Four diary tabs sit in the first four rows; the chapter/day/time
// use the two rows under them.
constexpr int kLogTabs[5] = {10, 78, 141, 204, 267};
constexpr int kLogInfo[3] = {267, 330, 393};
constexpr int kLogListX0 = 200, kLogListX1 = 492, kLogListY0 = 40, kLogListY1 = 448;
constexpr int kLogTextX0 = 40, kLogTextX1 = 472, kLogTextY0 = 40, kLogTextY1 = 440;
int logX(int x) { return x * Canvas::W / 512; }
int logY(int y) { return y * Canvas::H / 512; }
int logRowTextY(int y0, int y1) { return (logY(y0) + logY(y1)) / 2 - 6; }

constexpr int kDiaryRowH = 15;
int diaryRows(const InventoryView& v, int tab, int* out) {
	int n = 0;
	for (u32 t = 0; t < v.topicCount && n < InventoryView::DIARY_TOPICS; ++t)
		if (diaryTabOf(v.topics[t]) == tab) out[n++] = int(t);
	return n;
}
u8 channel(u32 rgba, int shift) { return u8(rgba >> shift); }

u32 lerp(u32 a, u32 b, int t /*0..256*/) {
	u32 out = 0;
	for (int s = 0; s < 32; s += 8) {
		const int ca = channel(a, s), cb = channel(b, s);
		out |= u32(ca + ((cb - ca) * t >> 8)) << s;
	}
	return out;
}

// The roles of icons.h as colours (`tint` for the item's own).
u32 roleColour(char role, u32 tint) {
	switch (role) {
	case '#': return 0x1A1410FFu;
	case 'x': return lerp(tint, 0x000000FFu, 110);
	case 'o': return tint;
	case '+': return lerp(tint, 0xFFFFFFFFu, 115);
	case 'w': return 0xF5F0E1FFu;
	case 'm': return 0xC4C8D0FFu;
	case 'M': return 0x707480FFu;
	case 'b': return 0x96623AFFu;
	case 'B': return 0x5C3A1CFFu;
	case 'g': return 0xE8C77AFFu;
	case 'G': return 0x60A848FFu;
	case 'r': return 0xC83C32FFu;
	case 'p': return 0xE8DCBEFFu;
	case 'P': return 0xB0A080FFu;
	case 'k': return 0x28201AFFu;
	default: return 0;
	}
}

} // namespace

// ---- Canvas ----

bool Canvas::init() {
	if (_px) return true;
	_px = static_cast<u16*>(malloc(sizeof(u16) * W * H));
	if (_px) memset(_px, 0, sizeof(u16) * W * H);
	unclip();
	markDirty(0, 0, W, H);
	return _px != nullptr;
}

void Canvas::release() {
	free(_px);
	_px = nullptr;
}

void Canvas::clip(int x0, int y0, int x1, int y1) {
	_cx0 = clamp(x0, 0, W);
	_cy0 = clamp(y0, 0, H);
	_cx1 = clamp(x1, _cx0, W);
	_cy1 = clamp(y1, _cy0, H);
}

void Canvas::blend(int x, int y, u32 rgba, int alpha) {
	if (!_px || x < _cx0 || y < _cy0 || x >= _cx1 || y >= _cy1 || alpha <= 0) return;
	markDirty(x, y, x + 1, y + 1);
	u16& d = _px[y * W + x];
	if (alpha >= 255) {
		d = rgb565(rgba);
		return;
	}
	const int r0 = (d >> 11) << 3, g0 = ((d >> 5) & 63) << 2, b0 = (d & 31) << 3;
	const int r = r0 + ((int(channel(rgba, 24)) - r0) * alpha >> 8);
	const int g = g0 + ((int(channel(rgba, 16)) - g0) * alpha >> 8);
	const int b = b0 + ((int(channel(rgba, 8)) - b0) * alpha >> 8);
	d = u16(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

void Canvas::clear(u32 rgba) {
	if (!_px) return;
	markDirty(0, 0, W, H);
	const u16 c = rgb565(rgba);
	for (int i = 0; i < W * H; ++i) _px[i] = c;
}

void Canvas::fill(int x0, int y0, int x1, int y1, u32 rgba) {
	const int a = channel(rgba, 0);
	x0 = max(x0, _cx0);
	y0 = max(y0, _cy0);
	x1 = min(x1, _cx1);
	y1 = min(y1, _cy1);
	if (!_px || x1 <= x0 || y1 <= y0 || a == 0) return;
	x0 = max(x0, _cx0); y0 = max(y0, _cy0); x1 = min(x1, _cx1); y1 = min(y1, _cy1);
	if (x1 <= x0 || y1 <= y0) return;
	markDirty(x0, y0, x1, y1);
	if (a == 255) {
		const u16 c = rgb565(rgba);
		for (int y = y0; y < y1; ++y)
			for (int x = x0; x < x1; ++x) _px[y * W + x] = c;
		return;
	}
	for (int y = y0; y < y1; ++y)
		for (int x = x0; x < x1; ++x) blend(x, y, rgba, a);
}

void Canvas::gradient(int x0, int y0, int x1, int y1, u32 top, u32 bottom) {
	const int h = max(y1 - y0 - 1, 1);
	for (int y = y0; y < y1; ++y) fill(x0, y, x1, y + 1, lerp(top, bottom, (y - y0) * 256 / h));
}

void Canvas::frame(int x0, int y0, int x1, int y1, u32 rgba, int width) {
	fill(x0, y0, x1, y0 + width, rgba);
	fill(x0, y1 - width, x1, y1, rgba);
	fill(x0, y0 + width, x0 + width, y1 - width, rgba);
	fill(x1 - width, y0 + width, x1, y1 - width, rgba);
}

void Canvas::disc(int cx, int cy, int r, u32 rgba) {
	const int a = channel(rgba, 0);
	for (int y = -r; y <= r; ++y)
		for (int x = -r; x <= r; ++x) {
			// A soft edge: the share of the pixel inside, roughly.
			const int d2 = x * x + y * y, in = r * r, out = (r + 1) * (r + 1);
			if (d2 <= in) blend(cx + x, cy + y, rgba, a);
			else if (d2 < out) blend(cx + x, cy + y, rgba, a * (out - d2) / (out - in));
		}
}

int Canvas::measure(const char* s, int size) {
	int w = 0;
	ui::GlyphBox g;
	for (u32 c; s && (c = utf8Next(s)) != 0;)
		if (ui::glyph(c, size, g)) w += g.advance;
	return w;
}

int Canvas::text(int x, int y, const char* s, u32 rgba, int size, int align, int maxWidth, bool shadow) {
	if (!s) return 0;
	ui::GlyphBox dots;
	const bool haveDots = ui::glyph(0x2026, size, dots);
	int width = measure(s, size);
	const bool cut = maxWidth > 0 && width > maxWidth;
	if (cut) width = maxWidth;
	if (align == ui::CENTER) x -= width / 2;
	else if (align == ui::RIGHT) x -= width;
	const int a = channel(rgba, 0);
	for (int pass = shadow ? 0 : 1; pass < 2; ++pass) {
		const u32 colour = pass == 0 ? 0x000000FFu : rgba;
		const int alpha = pass == 0 ? a * 3 / 4 : a;
		int pen = x + (pass == 0 ? 1 : 0);
		const int top = y + (pass == 0 ? 1 : 0);
		const auto glyphAt = [&](const ui::GlyphBox& g) {
			for (int gy = 0; gy < g.h; ++gy)
				for (int gx = 0; gx < g.w; ++gx) {
					const int cov = ui::coverage(g.x + gx, g.y + gy);
					if (cov) blend(pen + g.left + gx, top + g.top + gy, colour, alpha * cov / 15);
				}
		};
		for (const char* p = s; const u32 c = utf8Next(p);) {
			ui::GlyphBox g;
			if (!ui::glyph(c, size, g)) continue;
			if (cut && pen - x + g.advance + (haveDots ? dots.advance : 0) > maxWidth) {
				if (haveDots) glyphAt(dots);
				break;
			}
			glyphAt(g);
			pen += g.advance;
		}
	}
	return width;
}

void Canvas::icon(int x, int y, u8 which, u32 tint, int scale, int mode) {
	if (which >= icons::COUNT) return;
	if (!tint) tint = 0xB4B4B4FFu;
	const int alpha = mode == ICON_MONO ? channel(tint, 0) : 255;
	for (int py = 0; py < icons::SIZE; ++py)
		for (int px = 0; px < icons::SIZE; ++px) {
			const char role = icons::kPixels[which][py][px];
			if (role == '.') continue;
			u32 c;
			if (mode == ICON_MONO) {
				if (role == '#') continue;
				c = tint;
			} else {
				c = roleColour(role, tint | 0xFF);
				if (mode == ICON_DIM) {
					const int l = (channel(c, 24) * 3 + channel(c, 16) * 5 + channel(c, 8) * 2) / 20;
					c = (u32(l) << 24) | (u32(l) << 16) | (u32(l) << 8) | 0xFF;
				}
			}
			for (int sy = 0; sy < scale; ++sy)
				for (int sx = 0; sx < scale; ++sx) blend(x + px * scale + sx, y + py * scale + sy, c, alpha);
		}
}

void Canvas::buttonIcon(int x, int y, u8 which, u32 tint, int scale) {
	if (which >= ui_icons::COUNT) return;
	if (!tint) tint = 0xB4B4B4FFu;
	const int alpha = channel(tint, 0);
	for (int py = 0; py < ui_icons::SIZE; ++py)
		for (int px = 0; px < ui_icons::SIZE; ++px) {
			const u8 coverage = ui_icons::kCoverage[which][py][px];
			if (!coverage) continue;
			const int a = alpha * coverage / 255;
			if (!a) continue;
			for (int sy = 0; sy < scale; ++sy)
				for (int sx = 0; sx < scale; ++sx) blend(x + px * scale + sx, y + py * scale + sy, tint, a);
		}
}

// ---- pictures ----

void Canvas::picture(int x, int y, int w, int h, const u16* rgb, const u8* alpha, int pw, int ph, bool dim) {
	if (!rgb || !alpha || pw <= 0 || ph <= 0) return;
	// Scaled to fit, its shape kept, in the middle.
	const int s256 = min(w * 256 / pw, h * 256 / ph);
	const int dw = pw * s256 / 256, dh = ph * s256 / 256;
	const int ox = x + (w - dw) / 2, oy = y + (h - dh) / 2;
	for (int dy = 0; dy < dh; ++dy) {
		const int sy = dy * ph / dh;
		for (int dx = 0; dx < dw; ++dx) {
			const int sx = dx * pw / dw;
			const int a = alpha[sy * pw + sx];
			if (!a) continue;
			const u16 c = rgb[sy * pw + sx];
			u32 r = u32((c >> 11) << 3), g = u32(((c >> 5) & 63) << 2), b = u32((c & 31) << 3);
			if (dim) r = g = b = (r * 3 + g * 5 + b * 2) / 20;
			blend(ox + dx, oy + dy, (r << 24) | (g << 16) | (b << 8) | 0xFF, a);
		}
	}
}

void Canvas::pictureStretch(int x, int y, int w, int h, const u16* rgb, const u8* alpha, int pw, int ph, bool dim) {
	if (!rgb || !alpha || pw <= 0 || ph <= 0 || w <= 0 || h <= 0) return;
	for (int dy = 0; dy < h; ++dy) {
		const int sy0 = dy * ph / h, sy1 = max(sy0 + 1, (dy + 1) * ph / h);
		for (int dx = 0; dx < w; ++dx) {
			const int sx0 = dx * pw / w, sx1 = max(sx0 + 1, (dx + 1) * pw / w);
			u32 sr = 0, sg = 0, sb = 0, sa = 0;
			int texels = 0;
			for (int sy = sy0; sy < sy1 && sy < ph; ++sy)
				for (int sx = sx0; sx < sx1 && sx < pw; ++sx) {
					const u32 a = alpha[sy * pw + sx];
					++texels;
					if (!a) continue;
					const u16 c = rgb[sy * pw + sx];
					sr += u32((c >> 11) & 31) * a;
					sg += u32((c >> 5) & 63) * a;
					sb += u32(c & 31) * a;
					sa += a;
				}
			if (!texels || !sa) continue;
			u32 r = sr / sa, g = sg / sa, b = sb / sa;
			r = r * 255 / 31;
			g = g * 255 / 63;
			b = b * 255 / 31;
			if (dim) r = g = b = (r * 3 + g * 5 + b * 2) / 20;
			blend(x + dx, y + dy, (r << 24) | (g << 16) | (b << 8) | 0xFF, int(sa / u32(texels)));
		}
	}
}

int Canvas::paragraph(int x, int y, int width, const char* s, u32 rgba, int maxLines) {

	if (!s) return 0;
	const int line = Ui::lineHeight(ui::TEXT);
	int lines = 0;
	char buf[256];
	while (*s && (maxLines <= 0 || lines < maxLines)) {
		while (*s == ' ') ++s;
		// As many words as fit.
		size_t n = 0, lastBreak = 0;
		const char* p = s;
		while (*p && *p != '\n') {
			const char* q = p;
			utf8Next(q);
			const size_t len = size_t(q - s);
			if (len >= sizeof(buf)) break;
			memcpy(buf, s, len);
			buf[len] = 0;
			if (measure(buf) > width) break;
			n = len;
			if (*q == ' ' || *q == 0 || *q == '\n') lastBreak = len;
			p = q;
		}
		if (*p && *p != '\n' && lastBreak) n = lastBreak; // (a word that does not fit goes to the next line)
		if (n == 0) n = size_t(p - s) ? size_t(p - s) : 1;
		memcpy(buf, s, n);
		buf[n] = 0;
		text(x, y + lines * line, buf, rgba, ui::TEXT, ui::LEFT, 0, true);
		++lines;
		s += n;
		if (*s == '\n') ++s;
	}
	return lines * line;
}

int ItemPictures::find(u16 visual) const {
	for (u32 i = 0; i < _count; ++i)
		if (_pics[i].visual == visual) return int(i);
	return -1;
}

int ItemPictures::add(u16 visual, int w, int h, const u8* rgba) {
	if (_count >= CAPACITY || w <= 0 || h <= 0 || w > 256 || h > 256 || !rgba) return -1;
	ItemPicture& p = _pics[_count];
	p.rgb = static_cast<u16*>(malloc(sizeof(u16) * size_t(w * h)));
	p.alpha = static_cast<u8*>(malloc(size_t(w * h)));
	if (!p.rgb || !p.alpha) {
		free(p.rgb);
		free(p.alpha);
		p = ItemPicture();
		return -1;
	}
	for (int i = 0; i < w * h; ++i) {
		const u8* c = rgba + size_t(i) * 4;
		p.rgb[i] = u16(((c[0] >> 3) << 11) | ((c[1] >> 2) << 5) | (c[2] >> 3));
		p.alpha[i] = c[3];
	}
	p.visual = visual;
	p.w = u16(w);
	p.h = u16(h);
	return int(_count++);
}

void ItemPictures::release() {
	for (u32 i = 0; i < _count; ++i) {
		free(_pics[i].rgb);
		free(_pics[i].alpha);
		_pics[i] = ItemPicture();
	}
	_count = 0;
}

// ---- the original interface's pictures ----

bool loadPanelPicture(Pak& pak, const char* name, ItemPicture& out) {
	free(out.rgb);
	free(out.alpha);
	out = ItemPicture();
	if (!name || !*name) return false;
	char entry[80];
	snprintf(entry, sizeof(entry), "pic/%s", name);
	const PakEntry* e = pak.find(entry);
	if (!e || e->size < sizeof(PicHeader)) return false;
	u8* blob = static_cast<u8*>(pak.readAlloc(*e));
	if (!blob) return false;
	PicHeader h;
	memcpy(&h, blob, sizeof(h));
	const auto pot = [](u32 v) { return v >= 8 && v <= 1024 && (v & (v - 1)) == 0; };
	if (h.magic != PIC_MAGIC || h.version != PIC_VERSION || !pot(h.texW) || !pot(h.texH) || h.width < 1 || h.height < 1 ||
	    h.width > h.texW || h.height > h.texH || e->size < sizeof(h) + size_t(h.texW) * h.texH * 2) {
		free(blob);
		return false;
	}
	const int w = h.width, ht = h.height;
	out.rgb = static_cast<u16*>(malloc(sizeof(u16) * size_t(w) * ht));
	out.alpha = static_cast<u8*>(malloc(size_t(w) * ht));
	if (!out.rgb || !out.alpha) {
		free(out.rgb);
		free(out.alpha);
		out = ItemPicture();
		free(blob);
		return false;
	}
	const u16* src = reinterpret_cast<const u16*>(blob + sizeof(h));
	for (int y = 0; y < ht; ++y)
		for (int x = 0; x < w; ++x) {
			const u16 c = src[size_t(y) * h.texW + size_t(x)];
			const size_t i = size_t(y) * w + size_t(x);
			if (h.format == PIC_RGBA4) {
				const u8 r = u8(((c >> 12) & 15) * 17), g = u8(((c >> 8) & 15) * 17), b = u8(((c >> 4) & 15) * 17);
				out.rgb[i] = u16(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
				out.alpha[i] = u8((c & 15) * 17);
			} else {
				out.rgb[i] = c;
				out.alpha[i] = 255;
			}
		}
	out.w = u16(w);
	out.h = u16(ht);
	free(blob);
	return true;
}

bool PanelSkin::load(Pak& pak) {
	const auto pic = [&](const char* name, ItemPicture& out) { return loadPanelPicture(pak, name, out); };
	bool any = false;
	any |= pic("bar_back", barBack);
	any |= pic("bar_health", barHealth);
	any |= pic("bar_mana", barMana);
	any |= pic("bar_misc", barMisc);
	any |= pic("inv_slot", slot);
	any |= pic("inv_slot_highlighted", slotChosen);
	any |= pic("inv_slot_equipped", slotEquipped);
	any |= pic("inv_titel", title);
	any |= pic("log_back", logBack);
	return any;
}

void PanelSkin::release() {
	ItemPicture* all[] = {&barBack, &barHealth, &barMana, &barMisc, &slot, &slotChosen, &slotEquipped, &title, &logBack};
	for (ItemPicture* p : all) {
		free(p->rgb);
		free(p->alpha);
		*p = ItemPicture();
	}
}


// ---- the panel ----

void InventoryPanel::openPage(PanelPage p) {
	if (p >= PANEL_PAGES || p == _page) return;
	_page = p;
	_assigning = false;
	_inspect = p == PAGE_INVENTORY || p == PAGE_CHEST ? kInspectTime : 0.0f;
	if (p == PAGE_CHEST) {
		_side = 0;
		_scroll = 0;
		_selected = 0xFFFFFFFFu;
		_filteredVersion = 0xFFFFFFFFu;
	}
	_topic = -1;
	_listScroll = 0;
	if (p == PAGE_DIALOG) {
		_talkCursor = 0;
		_talkTop = 0;
		_talkVersion = 0xFFFFFFFFu;
	}
	_dirty = true;
}

void InventoryPanel::setSide(int side) {
	side = side ? 1 : 0;
	if (side == _side) return;
	_side = u8(side);
	_scroll = 0;
	_selected = 0xFFFFFFFFu;
	_inspect = kInspectTime;
	_filteredVersion = 0xFFFFFFFFu;
	_dirty = true;
}

void InventoryPanel::stripCentre(int k, int& x, int& y) {
	x = 2 + k * 105 + 52;
	y = TABS_Y + TABS_H / 2;
}

void InventoryPanel::lockCentre(int k, int& x, int& y) {
	x = k ? 240 : 80;
	y = 168;
}

void InventoryPanel::setTab(ItemTab t) {
	if (t >= ITEM_TABS || t == _tab) return;
	_tab = u8(t);
	_scroll = 0;
	_dirty = true;
}

void InventoryPanel::setCategory(u32 index, const InventoryView& v) {
	const u32 count = u32(panelTabCount(v));
	if (count == 0) return;
	if (index >= count) index = 0;
	if (index == _tab) return;
	_tab = u8(index);
	_scroll = 0;
	_dirty = true;
	refilter(v);
}

const char* InventoryPanel::tabTitle(const InventoryView& v) const {
	if (v.hasCategories) {
		if (const char* n = panelCategoryName(v, _tab)) return n;
		if (_tab < InventoryView::MAX_CATEGORIES) return kCategoryFallback[_tab];
		return kCategoryFallback[0];
	}
	return kTabNames[_tab < ITEM_TABS ? _tab : 0];
}

void InventoryPanel::refilter(const InventoryView& v) {
	if (v.hasCategories && _tab >= u32(v.categoryCount)) {
		_tab = 0;
		_scroll = 0;
	}
	if (!v.hasCategories && _tab >= ITEM_TABS) {
		_tab = 0;
		_scroll = 0;
	}
	if (_filteredVersion == v.version && _filteredTab == _tab && _filteredPage == _page && _filteredSide == _side) return;
	_filteredVersion = v.version;
	_filteredTab = _tab;
	_filteredPage = _page;
	_filteredSide = _side;
	_shownCount = 0;
	const ItemEntry* list = items(v);
	const u32 total = itemCount(v);
	for (u32 i = 0; i < total && _shownCount < INVENTORY_MAX; ++i)
		if ((_page == PAGE_CHEST && !(v.chest.trade && (list[i].flags & ITEMF_NOSELL))) || (_page != PAGE_CHEST && panelItemInTab(v, list[i], _tab)))
			_shown[_shownCount++] = i;
	_scroll = clamp(_scroll, 0, maxScroll());
	_dirty = true;
}

const ItemEntry* InventoryPanel::entryOf(const InventoryView& v, u32 symbol) const {
	const ItemEntry* list = items(v);
	const u32 total = itemCount(v);
	for (u32 i = 0; i < total; ++i)
		if (list[i].symbol == symbol) return &list[i];
	return nullptr;
}

int InventoryPanel::maxScroll() const {
	const int rows = int((_shownCount + COLS - 1) / COLS);
	return max(rows * CELL_H - GRID_H, 0);
}

void InventoryPanel::keepInSight(u32 index) {
	const int top = int(index / COLS) * CELL_H;
	if (top < _scroll) _scroll = top;
	if (top + CELL_H > _scroll + GRID_H) _scroll = top + CELL_H - GRID_H;
	_scroll = clamp(_scroll, 0, maxScroll());
}

void InventoryPanel::tileCentre(u32 n, int& x, int& y) const {
	x = GRID_X + int(n % COLS) * CELL_W + CELL_W / 2;
	y = GRID_Y + int(n / COLS) * CELL_H - _scroll + CELL_H / 2;
}

void InventoryPanel::slotCentre(int slot, int& x, int& y) {
	x = SLOT_X + (slot % 5) * SLOT_W + SLOT_W / 2;
	y = SLOT_Y + (slot / 5) * (SLOT_H + 2) + SLOT_H / 2;
}

bool InventoryPanel::dropButton(int k, u32 count, int& x0, int& x1) {
	if (count > 1) {
		x0 = k ? 162 : 8;
		x1 = k ? Canvas::W - 8 : 158;
		return k == 0 || k == 1;
	}
	x0 = 8;
	x1 = Canvas::W - 8;
	return k == 0;
}

void InventoryPanel::buttonCentre(int k, int& x, int& y) {
	x = 6 + k * (BUTTON_W + 7) + BUTTON_W / 2;
	y = BUTTON_Y + BUTTON_H / 2;
}

void InventoryPanel::stripButtonCentre(int k, int& x, int& y) {
	if (k == 0) x = 2 + PILL_W / 2;
	else if (k == 2) x = Canvas::W - 2 - PILL_W / 2;
	else x = (TITLE_X0 + TITLE_X1) / 2;
	y = TABS_Y + TABS_H / 2;
}

void InventoryPanel::titleCentre(int& x, int& y) { stripButtonCentre(1, x, y); }

InventoryPanel::Hit InventoryPanel::hitTest(int x, int y) const {
	Hit h;
	const auto inSlot = [&](int& slot) {
		for (int k = 0; k < QUICK_SLOTS; ++k) {
			int cx, cy;
			slotCentre(k, cx, cy);
			if (abs(x - cx) <= SLOT_W / 2 && abs(y - cy) <= SLOT_H / 2) {
				slot = k;
				return true;
			}
		}
		return false;
	};
	if (_page == PAGE_PLAY) {
		if (inSlot(h.index)) h.region = R_SLOT;
		else if (y >= BUTTON_Y && y < BUTTON_Y + BUTTON_H)
			for (int k = 0; k < 3; ++k) {
				int cx, cy;
				buttonCentre(k, cx, cy);
				if (abs(x - cx) <= BUTTON_W / 2) {
					h.region = R_BUTTON;
					h.index = k;
				}
			}
		return h;
	}
	if (_page == PAGE_DOC) {
		// The left half turns back, the right half on; the arrow at the top puts the book down.
		// (fix192: a map's thirds: smaller, larger, put away.)
		if (y < BARS_H) h.region = x < BACK_W ? R_BACK : R_BARS;
		else {
			h.region = R_DOC;
			h.index = _view && _view->doc.map ? min(x * 3 / Canvas::W, 2) : x < Canvas::W / 3 ? 0 : 1;
		}
		return h;
	}
	if (_page == PAGE_DIALOG) {
		// (The talk is left by the talk's own ways, not by the back arrow.)
		if (y >= TALK_Y) {
			h.region = R_TALK;
			h.index = (y - TALK_Y) / TALK_ROW + _talkTop;
		}
		return h;
	}
	if (_page == PAGE_DIARY) {
		// The frame's corner holds the back arrow; the left column, the four tabs.
		if (y < logY(32)) {
			h.region = x < logX(36) ? R_BACK : R_NONE;
			return h;
		}
		if (x < logX(kLogListX0)) {
			for (int i = 0; i < 4; ++i)
				if (y >= logY(kLogTabs[i]) && y < logY(kLogTabs[i + 1])) {
					h.region = R_DIARY_TAB;
					h.index = i;
				}
			return h;
		}
		if (y >= logY(kLogListY0) && y < logY(kLogListY1)) h.region = R_LIST;
		return h;
	}
	if (y < BARS_H) {
		h.region = x < BACK_W ? R_BACK : R_BARS;
		return h;
	}
	if (_assigning) {
		h.region = R_PICKER;
		if (!inSlot(h.index) && y >= DROP_Y && y < DROP_Y + DROP_H) {
			// (fix192) The drop buttons: 100 one, 101 all.
			const ItemEntry* sel = _view ? entryOf(*_view, _selected) : nullptr;
			const u32 count = sel ? u32(max(sel->count, i32(1))) : 1u;
			for (int k = 0; k < 2; ++k) {
				int x0, x1;
				if (dropButton(k, count, x0, x1) && x >= x0 && x < x1) h.index = 100 + k;
			}
		}
		return h;
	}
	if (_page == PAGE_LOCK) {
		for (int k = 0; k < 2; ++k) {
			int cx, cy;
			lockCentre(k, cx, cy);
			if (abs(x - cx) <= 68 && abs(y - cy) <= 40) {
				h.region = R_LOCK;
				h.index = k;
			}
		}
		return h;
	}
	if (!gridPage()) {
		h.region = R_LIST;
		return h;
	}
	if (_page == PAGE_CHEST && y >= TABS_Y && y < TABS_Y + TABS_H) {
		h.region = R_STRIP;
		h.index = clamp((x - 2) / 105, 0, 2);
	} else if (y >= TABS_Y && y < TABS_Y + TABS_H) {
		if (x < TITLE_X0 - 2) h.region = R_PREV_TAB;
		else if (x >= TITLE_X1 + 2) h.region = R_NEXT_TAB;
		else {
			h.region = R_KIND;
			h.index = _tab;
		}
	} else if (y >= GRID_Y && y < GRID_Y + GRID_H) {
		h.region = R_GRID;
		const int col = (x - GRID_X) / CELL_W, row = (y - GRID_Y + _scroll) / CELL_H;
		const u32 n = u32(row * COLS + col);
		if (x >= GRID_X && col < COLS && n < _shownCount) {
			h.region = R_TILE;
			h.index = int(n);
		}
	}
	return h;
}

PanelCommand InventoryPanel::update(const PanelInput& in, const InventoryView& v, float dt) {
	PanelCommand cmd;
	_view = &v;
	refilter(v);
	if (_flash > 0.0f && (_flash -= dt) <= 0.0f) _dirty = true;
	if (_inspect > 0.0f && !_assigning && !gridPage()) _inspect = 0.0f;
	const ItemEntry* sel = entryOf(v, _selected);
	if (_assigning && !sel) {
		_assigning = false; // (used up meanwhile)
		_dirty = true;
	}
	const auto use = [&](const ItemEntry* e) {
		if (e && _page == PAGE_CHEST) {
			// Over to the other side: all of the stack (a trader's wares one at a time: the strip's
			// third button and X do the whole stack).
			cmd.type = PANEL_CHEST_MOVE;
			cmd.symbol = e->symbol;
			cmd.amount = v.chest.trade ? 1 : e->count;
			cmd.slot = _side == 0 ? 0 : 1;
			_inspect = kInspectTime;
			_dirty = true;
			return;
		}
		if (!e || !(e->flags & ITEMF_ACTION)) return;
		cmd.type = PANEL_USE;
		cmd.symbol = e->symbol;
		_flash = 0.25f;
		_flashSymbol = e->symbol;
		_inspect = kInspectTime;
		_dirty = true;
	};
	const auto choose = [&](u32 symbol) {
		_selected = symbol;
		sel = entryOf(v, symbol);
		_inspect = kInspectTime;
		_dirty = true;
	};
	const auto drop = [&](bool all) {
		// (fix192) Down on the ground: one of the chosen thing, or all of it.
		_assigning = false;
		_dirty = true;
		if (!sel || _page != PAGE_INVENTORY) return;
		cmd.type = PANEL_DROP;
		cmd.symbol = sel->symbol;
		cmd.amount = all ? max(sel->count, i32(1)) : 1;
		_flash = 0.25f;
		_flashSymbol = sel->symbol;
		_inspect = kInspectTime;
	};
	const auto assign = [&](int slot) {
		_assigning = false;
		_dirty = true;
		_inspect = kInspectTime;
		if (!sel || !(sel->flags & ITEMF_QUICK) || slot < 0) return;
		// The same thing again in its own slot: the slot is emptied.
		cmd.type = v.quick[slot] == sel->symbol ? u8(PANEL_CLEAR_SLOT) : u8(PANEL_ASSIGN);
		cmd.slot = u8(slot);
		cmd.symbol = sel->symbol;
		_flash = 0.3f;
		_flashSlot = slot;
	};
	const auto close = [&]() {
		const u8 was = _page;
		openPage(PAGE_PLAY);
		cmd.type = was == PAGE_CHEST  ? u8(PANEL_CHEST_CLOSE)
		           : was == PAGE_LOCK ? u8(PANEL_LOCK_CANCEL)
		           : was == PAGE_DOC  ? u8(PANEL_DOC_CLOSE)
		                              : u8(PANEL_CURSOR_OFF);
	};
	const auto nextPage = [&](int step) {
		// L / R on the diary and the character: the pages round.
		const int p = (int(_page) - 1 + step + 3) % 3 + 1;
		openPage(PanelPage(p));
	};

	// ---- the buttons (a page open) ----
	if (_page == PAGE_DIALOG) {
		const TalkView& t = v.talk;
		if (_talkVersion != t.version) {
			_talkVersion = t.version;
			_talkCursor = 0;
			_talkTop = 0;
			_dirty = true;
		}
		if (t.choosing && t.count) {
			const int before = _talkCursor;
			if (in.down) _talkCursor = min(_talkCursor + 1, int(t.count) - 1);
			if (in.up) _talkCursor = max(_talkCursor - 1, 0);
			if (_talkCursor < _talkTop) _talkTop = _talkCursor;
			if (_talkCursor >= _talkTop + TALK_ROWS) _talkTop = _talkCursor - TALK_ROWS + 1;
			if (before != _talkCursor) {
				_dirty = true;
				_talkScroll = 0.0f; // (fix202: the chosen line starts from its beginning)
			}
			// fix202: a chosen line wider than its box runs along (wait, run to its end, wait, back to the start).
			if (_talkCursor < int(t.count) && _talkCursor < int(TALK_ITEMS)) {
				const int room = Canvas::W - 6 - 6 - 12;
				const int over = Canvas::measure(t.items[_talkCursor], ui::TEXT) - room;
				if (over > 0) {
					const float runFor = float(over) / 40.0f; // (40 pixels a second)
					const float cycle = 1.2f + runFor + 1.2f;
					_talkScroll += dt;
					if (_talkScroll >= cycle) _talkScroll = 0.0f;
					const int shift = _talkScroll < 1.2f ? 0 : _talkScroll < 1.2f + runFor ? int((_talkScroll - 1.2f) * 40.0f) : over;
					if (shift != _talkShift) {
						_talkShift = shift;
						_talkScrollDirty = true;
					}
				} else if (_talkShift) {
					_talkShift = 0;
					_dirty = true;
				}
			}
			if (in.confirm) {
				cmd.type = PANEL_TALK_CHOOSE;
				cmd.slot = u8(_talkCursor);
			}
		} else if (in.confirm) {
			cmd.type = PANEL_TALK_SKIP;
		}
		if (in.back) cmd.type = PANEL_TALK_LEAVE;
	} else if (_page == PAGE_DOC && v.doc.map) {
		// fix192: a map: A larger (round to the whole again), L / R smaller and larger, the D-Pad moves it; B puts it away.
		cmd.type = PANEL_MAP;
		cmd.slot = in.confirm ? 6 : in.prevTab ? 0 : in.nextTab ? 1 : in.left ? 2 : in.right ? 3 : in.up ? 4 : in.down ? 5 : 255;
		if (cmd.slot == 255) cmd = PanelCommand();
		if (in.back) close();
	} else if (_page == PAGE_DOC) {
		// A book: the pages turn with L / R, the D-Pad and A; B puts it down.
		if (in.left || in.prevTab || in.up) {
			cmd.type = PANEL_DOC_PAGE;
			cmd.slot = 0;
		} else if (in.right || in.nextTab || in.confirm || in.down) {
			cmd.type = PANEL_DOC_PAGE;
			cmd.slot = 1;
		}
		if (in.back) close();
	} else if (open()) {
		const ItemEntry* list = items(v);
		if (_page == PAGE_LOCK) {
			// The pick: left or right.
			if (in.left || in.prevTab) {
				cmd.type = PANEL_LOCK_PICK;
				cmd.slot = 0;
			} else if (in.right || in.nextTab) {
				cmd.type = PANEL_LOCK_PICK;
				cmd.slot = 1;
			}
		} else if (gridPage()) {
			if (!sel && _shownCount) choose(list[_shown[0]].symbol);
			int at = -1;
			for (u32 i = 0; i < _shownCount; ++i)
				if (list[_shown[i]].symbol == _selected) at = int(i);
			const bool wasAssigning = _assigning; // (A that picks a slot must not also use the thing)
			if (_assigning) {
				// The ten slots: the D-Pad walks them, A picks.
				const int before = _pickerSlot;
				if (in.left && _pickerSlot % 5 > 0) --_pickerSlot;
				if (in.right && _pickerSlot % 5 < 4) ++_pickerSlot;
				if (in.up && _pickerSlot >= 5) _pickerSlot -= 5;
				if (in.down && _pickerSlot < 5) _pickerSlot += 5;
				if (before != _pickerSlot) _dirty = true;
				if (in.confirm) assign(_pickerSlot);
			} else if (_shownCount && (in.up || in.down || in.left || in.right)) {
				int n = at < 0 ? 0 : at;
				if (in.left && n % COLS > 0) --n;
				if (in.right && n % COLS < COLS - 1 && u32(n + 1) < _shownCount) ++n;
				if (in.up && n >= COLS) n -= COLS;
				if (in.down) {
					if (u32(n + COLS) < _shownCount) n += COLS;
					else if (u32((n / COLS + 1) * COLS) < _shownCount) n = int(_shownCount) - 1; // (to the last, shorter row)
				}
				choose(list[_shown[n]].symbol);
				keepInSight(u32(n));
			}
			if (_page == PAGE_CHEST) {
				// L and R: the chest's things or the pack's. X: everything out of the chest.
				if (in.prevTab || in.nextTab) setSide(_side ? 0 : 1);
				if (in.assign && v.chest.trade) {
					if (const ItemEntry* e = entryOf(v, _selected)) {
						cmd.type = PANEL_CHEST_MOVE;
						cmd.symbol = e->symbol;
						cmd.amount = e->count;
						cmd.slot = _side == 0 ? 0 : 1;
						_dirty = true;
					}
				} else if (in.assign && _side == 0 && v.chest.count) {
					cmd.type = PANEL_CHEST_ALL;
				}
				if (in.confirm) use(entryOf(v, _selected));
			} else {
				const u32 tabCount = u32(panelTabCount(v));
				if (in.prevTab && !wasAssigning) setCategory((_tab + tabCount - 1) % tabCount, v);
				if (in.nextTab && !wasAssigning) setCategory((_tab + 1) % tabCount, v);
				if (in.confirm && !wasAssigning) use(sel);
				if (in.assign && sel && (sel->flags & ITEMF_QUICK)) {
					_assigning = !_assigning;
					_dirty = true;
				}
				if ((in.drop || in.dropAll) && sel) drop(in.dropAll); // (fix192: Y)
			}
		} else {
			if (_page == PAGE_DIARY && (in.prevTab || in.nextTab)) {
				setDiaryTab((_diaryTab + (in.nextTab ? 1 : 3)) % 4, v);
			} else if (_page == PAGE_CHARACTER && (in.prevTab || in.nextTab)) {
				turnCharacter(in.nextTab ? 1 : -1, v.sheet.talentCount, v.sheet.skillCount);
			} else {
				if (in.prevTab) nextPage(-1);
				if (in.nextTab) nextPage(1);
			}
			if (_page == PAGE_CHARACTER && in.assign) turnCharacter(1, v.sheet.talentCount, v.sheet.skillCount);
			if (_page == PAGE_DIARY) {
				// The D-Pad walks the names; L / R turn the four pages.
				if (in.up) moveDiarySelection(-1, v);
				if (in.down) moveDiarySelection(1, v);
			}
		}
		if (in.back) {
			if (_assigning) _assigning = false;
			else close();
			_dirty = true;
		}
		if (in.up || in.down || in.left || in.right || in.prevTab || in.nextTab) _inspect = kInspectTime;
	}

	// ---- the touch screen ----
	if (in.touching && !_touching) {
		_touching = true;
		_start = hitTest(in.x, in.y);
		_startX = _x = in.x;
		_startY = _y = in.y;
		_startScroll = gridPage() ? _scroll : _listScroll;
		_held = 0;
		_moved = _longDone = false;
		if (_start.region == R_SLOT || _start.region == R_BUTTON || _start.region == R_PICKER || _start.region == R_STRIP ||
		    _start.region == R_LOCK || _start.region == R_TALK || _start.region == R_DOC || _start.region == R_KIND ||
		    _start.region == R_PREV_TAB || _start.region == R_NEXT_TAB || _start.region == R_DIARY_TAB)
			_dirty = true; // (pressed)
		if (_start.region == R_TALK && v.talk.choosing && _start.index >= 0 && u32(_start.index) < v.talk.count) _talkCursor = _start.index;
	} else if (in.touching) {
		_held += dt;
		_x = in.x;
		_y = in.y;
		const int dx = _x - _startX, dy = _y - _startY;
		if (!_moved && dx * dx + dy * dy > 49) _moved = true;
		if (_moved && (_start.region == R_TILE || _start.region == R_GRID)) {
			const int to = clamp(_startScroll - dy, 0, maxScroll());
			if (to != _scroll) {
				_scroll = to;
				_dirty = true;
			}
		}
		if (_moved && _start.region == R_LIST) {
			int to = max(_startScroll - dy, 0);
			if (_page == PAGE_DIARY) to = min(to, max(_diaryListMax, 0));
			if (to != _listScroll) {
				_listScroll = to;
				_dirty = true;
			}
		}
		if (!_moved && !_longDone && _held > 0.5f && _start.region == R_TILE && _page == PAGE_INVENTORY) {
			// Held on a thing: chosen, and the ten slots come up.
			_longDone = true;
			choose(items(v)[_shown[_start.index]].symbol);
			if (sel) _assigning = true; // (fix192: any thing - the slots for those that may go there, the drop buttons for all)
		}
		if (!_moved && !_longDone && _held > 0.7f && _start.region == R_KIND && _page == PAGE_INVENTORY) {
			// Held on the kind's name: the report (the debug numbers) instead of the inventory.
			_longDone = true;
			cmd.type = PANEL_REPORT;
		}
	} else if (_touching) {
		_touching = false;
		const Hit end = hitTest(_x, _y);
		if (_start.region == R_PICKER) {
			if (end.region == R_PICKER && end.index >= 100 && end.index == _start.index) drop(end.index == 101);
			else if (end.region == R_PICKER && end.index >= 0 && end.index < 100 && end.index == _start.index) assign(end.index);
			else if (end.index < 0 && _start.index < 0) _assigning = false; // (a tap beside the slots: never mind)
		} else if (_moved) {
			if (gridPage()) _scroll = clamp((_scroll + CELL_H / 2) / CELL_H * CELL_H, 0, maxScroll()); // (on a whole row)
		} else if (!_longDone && end.region == _start.region && end.index == _start.index) {
			switch (end.region) {
			case R_SLOT:
				cmd.type = PANEL_USE_SLOT;
				cmd.slot = u8(end.index);
				_flash = 0.25f;
				_flashSlot = end.index;
				break;
			case R_BUTTON: openPage(PanelPage(PAGE_INVENTORY + end.index)); break;
			case R_STRIP:
				if (end.index < 2) setSide(end.index);
				else if (v.chest.trade) {
					if (const ItemEntry* e = entryOf(v, _selected)) {
						cmd.type = PANEL_CHEST_MOVE;
						cmd.symbol = e->symbol;
						cmd.amount = e->count;
						cmd.slot = _side == 0 ? 0 : 1;
						_inspect = kInspectTime;
						_dirty = true;
					}
				} else if (_side == 0 && v.chest.count) cmd.type = PANEL_CHEST_ALL;
				break;
			case R_TALK:
				if (v.talk.choosing && end.index >= 0 && u32(end.index) < v.talk.count) {
					cmd.type = PANEL_TALK_CHOOSE;
					cmd.slot = u8(end.index);
				} else if (!v.talk.choosing) {
					cmd.type = PANEL_TALK_SKIP;
				}
				break;
			case R_DOC:
				if (v.doc.map) {
					// (fix192) A map: smaller, larger, put away.
					if (end.index == 2) close();
					else {
						cmd.type = PANEL_MAP;
						cmd.slot = u8(end.index);
					}
					break;
				}
				cmd.type = PANEL_DOC_PAGE;
				cmd.slot = u8(end.index);
				break;
			case R_LOCK:
				cmd.type = PANEL_LOCK_PICK;
				cmd.slot = u8(end.index);
				_flash = 0.15f;
				_flashSlot = 100 + end.index;
				break;
			case R_DIARY_TAB: setDiaryTab(end.index, v); break;
			case R_BACK:
			case R_BARS: close(); break;
			case R_KIND:
				// A tap on the kind's name goes on to the next kind (a long press was the report).
				setCategory((_tab + 1) % u32(panelTabCount(v)), v);
				break;
			case R_PREV_TAB: setCategory((_tab + u32(panelTabCount(v)) - 1) % u32(panelTabCount(v)), v); break;
			case R_NEXT_TAB: setCategory((_tab + 1) % u32(panelTabCount(v)), v); break;
			case R_TILE: {
				const ItemEntry& e = items(v)[_shown[end.index]];
				if (e.symbol == _selected && _inspect > 0.0f) use(&e);
				else choose(e.symbol);
				break;
			}
			case R_LIST:
				if (_page == PAGE_DIARY) {
					// A tap on a name chooses it; its text is on the top screen.
					for (u32 t = 0; t < v.topicCount && t < InventoryView::DIARY_TOPICS; ++t)
						if (diaryTabOf(v.topics[t]) == _diaryTab && _y >= _topicY[t] && _y < _topicY[t] + kDiaryRowH) {
							_topic = int(t);
							break;
						}
				}
				break;
			default: break;
			}
		}
		_dirty = true;
	}
	if (_page == PAGE_DIARY) ensureDiarySelection(v);
	return cmd;
}

// ---- drawing ----

void InventoryPanel::cell(int x, int y, int w, int h, bool chosen, bool lit, bool equipped) {
	const ItemPicture* frame = nullptr;
	if (_skin) {
		if (chosen || lit) frame = _skin->bar(_skin->slotChosen);
		if (!frame && equipped) frame = _skin->bar(_skin->slotEquipped);
		if (!frame) frame = _skin->bar(_skin->slot);
	}
	if (frame) {
		// The game's own slot frame, stretched to the cell (its dark middle is
		// part of the picture), a pixel short of the cell's edges on each side.
		_canvas.pictureStretch(x + 1, y + 1, w - 2, h - 2, frame->rgb, frame->alpha, frame->w, frame->h);
	} else if (chosen) {
		_canvas.gradient(x + 1, y + 1, x + w, y + h, SEL_TOP, SEL_BOTTOM);
	} else {
		_canvas.fill(x + 1, y + 1, x + w, y + h, lit ? 0x3A5E8870u : CELL_FILL);
		_canvas.frame(x, y, x + w, y + h, CELL_LINE);
	}
	if (chosen) _canvas.frame(x, y, x + w, y + h, SEL_EDGE);
}

void InventoryPanel::drawThing(int x, int y, int w, int h, i16 pic, u8 icon, u32 tint, bool dim) {
	const ItemPicture* p = _pictures ? _pictures->get(pic) : nullptr;
	if (p) {
		_canvas.picture(x, y, w, h, p->rgb, p->alpha, p->w, p->h, dim);
		return;
	}
	// No picture baked (an older data.pak): the drawn sign.
	const int scale = min(w, h) >= 32 ? 2 : 1;
	_canvas.icon(x + (w - 16 * scale) / 2, y + (h - 16 * scale) / 2, icon, tint, scale, dim ? Canvas::ICON_DIM : Canvas::ICON_NORMAL);
}

bool InventoryPanel::draw(const InventoryView& v, bool force) {
	refilter(v);
	if (!_canvas.ready()) return false;
	if (!force && !_dirty && v.version == _drawnVersion) {
		if (!_talkScrollDirty) return false;
		if (_page == PAGE_DIALOG && v.talk.choosing && !_assigning) {
			// The selected row has an opaque background. Scrolling its text
			// needs neither a full-screen gradient nor a redraw of other rows.
			_talkScrollDirty = false;
			_canvas.unclip();
			drawDialog(v, true);
			return true;
		}
	}
	_talkScrollDirty = false;
	_dirty = false;
	_drawnVersion = v.version;
	_canvas.unclip();
	_canvas.gradient(0, 0, Canvas::W, Canvas::H, BG_TOP, BG_BOTTOM);
	if (_page != PAGE_DIARY) drawBars(v, open());
	switch (_page) {
	case PAGE_INVENTORY:
		drawGrid(v);
		drawTabs(v);
		break;
	case PAGE_DIARY: drawDiary(v); break;
	case PAGE_CHARACTER: drawCharacter(v); break;
	case PAGE_CHEST:
		drawGrid(v);
		drawStrip(v);
		break;
	case PAGE_LOCK: drawLock(v); break;
	case PAGE_DIALOG: drawDialog(v); break;
	case PAGE_DOC: drawDoc(v); break;
	default: drawPlay(v); break;
	}
	if (_assigning) drawPicker(v);
	return true;
}

void InventoryPanel::drawBars(const InventoryView& v, bool header) {
	// Health on the left, mana on the right: the game's own pictures (BAR_BACK
	// behind BAR_HEALTH / BAR_MANA), as OpenGothic draws them - the frame
	// stretched to the bar's size, the fill squashed into its inner part. An
	// archive without them falls back to the colours the panel had before.
	const ItemPicture* back = _skin ? _skin->bar(_skin->barBack) : nullptr;
	const auto bar = [&](int x0, int x1, i32 value, i32 most, const ItemPicture* fill, u32 fillColour, u32 light) {
		const int w = x1 - x0;
		const int h = max(6, w * 32 / 256);
		const int y0 = clamp(12 - h / 2, 0, Canvas::H - h), y1 = y0 + h;
		if (back) {
			_canvas.pictureStretch(x0, y0, w, h, back->rgb, back->alpha, back->w, back->h);
		} else {
			_canvas.fill(x0 - 3, y0 - 3, x1 + 3, y1 + 3, 0x2A2C30FFu);
			_canvas.frame(x0 - 3, y0 - 3, x1 + 3, y1 + 3, 0x95866AFFu);
			_canvas.fill(x0 - 5, y0 - 1, x0 - 3, y1 + 1, 0x95866AFFu); // (the end caps of the frame)
			_canvas.fill(x1 + 3, y0 - 1, x1 + 5, y1 + 1, 0x95866AFFu);
			_canvas.fill(x0, y0, x1, y1, 0x101010FFu);
		}
		if (most <= 0) return;
		const int pad = 9 * w / 256;
		const int innerH = h * 24 / 32, innerY = y0 + (h - innerH) / 2;
		const int innerW = int((long long)(w - 2 * pad) * clamp(value, i32(0), most) / most);
		if (innerW <= 0) return;
		if (fill) {
			_canvas.pictureStretch(x0 + pad, innerY, innerW, innerH, fill->rgb, fill->alpha, fill->w, fill->h);
		} else {
			_canvas.gradient(x0 + pad, innerY, x0 + pad + innerW, innerY + innerH, light, fillColour);
			_canvas.fill(x0 + pad, innerY + 1, x0 + pad + innerW, innerY + 2, lerp(light, 0xFFFFFFFFu, 90));
		}
	};
	// (The page's own header: the back arrow; on the pages without a strip of
	// kinds its name stands before the bars.)
	if (!header) {
		bar(4, 156, v.hp, v.hpMax, _skin ? _skin->bar(_skin->barHealth) : nullptr, HP, HP_LIGHT);
		bar(164, 316, v.mana, v.manaMax, _skin ? _skin->bar(_skin->barMana) : nullptr, MANA, MANA_LIGHT);
		return;
	}
	if (_page != PAGE_DIALOG) {
		_canvas.fill(2, 2, BACK_W - 4, BARS_H - 1, 0x2A2E34FFu);
		_canvas.frame(2, 2, BACK_W - 4, BARS_H - 1, CELL_LINE);
		_canvas.text((BACK_W - 2) / 2, 5, "\xE2\x97\x80", TITLE, ui::TEXT, ui::CENTER);
	}
	if (_page == PAGE_INVENTORY || _page == PAGE_CHEST) {
		// The kind (or the chest's side) is named in the strip under the bars.
		bar(44, 176, v.hp, v.hpMax, _skin ? _skin->bar(_skin->barHealth) : nullptr, HP, HP_LIGHT);
		bar(184, 316, v.mana, v.manaMax, _skin ? _skin->bar(_skin->barMana) : nullptr, MANA, MANA_LIGHT);
		return;
	}
	_canvas.text(_page == PAGE_DIALOG ? 8 : BACK_W + 2, 5, tr(kPageTitles[_page]), TITLE, ui::TEXT, ui::LEFT, 84, true);
	bar(140, 222, v.hp, v.hpMax, _skin ? _skin->bar(_skin->barHealth) : nullptr, HP, HP_LIGHT);
	bar(238, 311, v.mana, v.manaMax, _skin ? _skin->bar(_skin->barMana) : nullptr, MANA, MANA_LIGHT);
}

void InventoryPanel::slotTile(int slot, const InventoryView& v, bool picker) {
	int cx, cy;
	slotCentre(slot, cx, cy);
	const int x = cx - SLOT_W / 2 + 1, y = cy - SLOT_H / 2, w = SLOT_W - 3, h = SLOT_H;
	const bool pressed = _touching && !_moved && (_start.region == R_SLOT || _start.region == R_PICKER) && _start.index == slot;
	const bool lit = (_flash > 0.0f && _flashSlot == slot) || pressed || (picker && _pickerSlot == slot) || (!picker && _choiceSlot == slot);
	// A key of a keyboard, in the game's own slot frame.
	const ItemPicture* frame = nullptr;
	if (_skin) frame = _skin->bar(lit ? _skin->slotChosen : _skin->slot);
	if (frame) {
		_canvas.pictureStretch(x, y, w, h, frame->rgb, frame->alpha, frame->w, frame->h);
		if (lit) _canvas.frame(x, y, x + w, y + h, SEL_EDGE);
	} else {
		if (lit) _canvas.gradient(x, y, x + w, y + h, SEL_TOP, SEL_BOTTOM);
		else _canvas.gradient(x, y, x + w, y + h, 0x262A30F0u, 0x14171AF0u);
		_canvas.frame(x, y, x + w, y + h, lit ? SEL_EDGE : CELL_LINE);
		_canvas.fill(x + 1, y + 1, x + w - 1, y + 2, 0xFFFFFF18u);
	}
	_canvas.text(x + 4, y + 1, kKeys[slot], lit ? TITLE : TEXT_DIM, ui::TEXT, ui::LEFT, 0, true);
	if (v.quick[slot] == SCRIPT_NONE) return;
	const bool none = v.quickCount[slot] <= 0;
	drawThing(x + 8, y + 8, w - 16, h - 14, v.quickPicture[slot], v.quickIcon[slot], v.quickTint[slot], none);
	char n[16];
	snprintf(n, sizeof(n), "%ld", static_cast<long>(v.quickCount[slot]));
	if (v.quickCount[slot] != 1) _canvas.text(x + w - 4, y + h - 15, n, none ? WARN : TEXT, ui::TEXT, ui::RIGHT, 0, true);
}

int InventoryPanel::keyHint(int x, int y, const char* key, const char* what, u32 ink, bool on) {
	const int lh = max(Ui::lineHeight(), 15);
	const int kw = max(Canvas::measure(key) + 10, lh + 2);
	if (on) {
		_canvas.fill(x, y, x + kw, y + lh, 0x120D08E0u);
		_canvas.frame(x, y, x + kw, y + lh, TAB_LIGHT);
		_canvas.fill(x + 1, y + 1, x + kw - 1, y + 2, 0xFFFFFF18u);
	} else {
		_canvas.fill(x, y, x + kw, y + lh, 0x0E0B08A0u);
		_canvas.frame(x, y, x + kw, y + lh, 0x5A4E36A0u);
	}
	_canvas.text(x + kw / 2, y + 1, key, on ? TITLE : TEXT_DIM, ui::TEXT, ui::CENTER, 0, true);
	int w = kw;
	if (what && *what) w += 5 + _canvas.text(x + kw + 5, y + 1, what, on ? ink : TEXT_DIM, ui::TEXT, ui::LEFT, 0, true);
	return w;
}

int InventoryPanel::keyHintsWidth(const KeyHint* hints, int count) const {
	const int lh = max(Ui::lineHeight(), 15);
	int w = 0;
	for (int i = 0; i < count; ++i) {
		w += max(Canvas::measure(hints[i].key) + 10, lh + 2);
		if (hints[i].what && *hints[i].what) w += 5 + Canvas::measure(hints[i].what);
		if (i + 1 < count) w += 10;
	}
	return w;
}

int InventoryPanel::keyHints(int cx, int y, const KeyHint* hints, int count, u32 ink) {
	const int total = keyHintsWidth(hints, count);
	int x = cx - total / 2;
	for (int i = 0; i < count; ++i) {
		x += keyHint(x, y, hints[i].key, hints[i].what, ink, hints[i].on);
		if (i + 1 < count) x += 10;
	}
	return total;
}

void InventoryPanel::drawCharacterPager() {
	const int y = Canvas::H - 19;
	keyHint(6, y, "L", nullptr, TEXT_DIM);
	const int kw = max(Canvas::measure("R") + 10, max(Ui::lineHeight(), 15) + 2);
	keyHint(Canvas::W - 6 - kw, y, "R", nullptr, TEXT_DIM);
}

void InventoryPanel::drawPlay(const InventoryView& v) {
	for (int k = 0; k < QUICK_SLOTS; ++k) slotTile(k, v, false);
	static const u8 kIcons[3] = {ui_icons::INVENTORY, ui_icons::DIARY, ui_icons::CHARACTER};
	static const char* const kNames[3] = {"Инвентарь", "Дневник", "Персонаж"};
	for (int k = 0; k < 3; ++k) {
		int cx, cy;
		buttonCentre(k, cx, cy);
		const int x0 = cx - BUTTON_W / 2, y0 = BUTTON_Y, x1 = x0 + BUTTON_W, y1 = y0 + BUTTON_H;
		const bool pressed = _touching && !_moved && _start.region == R_BUTTON && _start.index == k;
		_canvas.gradient(x0, y0, x1, y1, pressed ? SEL_TOP : TAB_TOP, pressed ? SEL_BOTTOM : TAB_BOTTOM);
		_canvas.frame(x0, y0, x1, y1, pressed ? SEL_EDGE : TAB_LIGHT);
		_canvas.fill(x0 + 1, y1 - 2, x1 - 1, y1 - 1, TAB_DARK);
		_canvas.buttonIcon(cx - 16, y0 + 12, kIcons[k], 0xF2DC9AFFu);
		_canvas.text(cx, y0 + 52, tr(kNames[k]), TITLE, ui::TEXT, ui::CENTER, 0, true);
	}
	if (v.messageTime > 0.0f && v.message[0])
		_canvas.text(Canvas::W / 2, BUTTON_Y - 17, v.message, GOLD, ui::TEXT, ui::CENTER, Canvas::W - 8, true);
}

void InventoryPanel::drawTabs(const InventoryView& v) {
	// The strip above the cells: L | the kind's name on the game's title plate | R.
	const int y0 = TABS_Y, y1 = TABS_Y + TABS_H;
	const ItemPicture* plate = _skin ? _skin->bar(_skin->title) : nullptr;
	if (plate) {
		_canvas.pictureStretch(TITLE_X0, y0, TITLE_X1 - TITLE_X0, TABS_H, plate->rgb, plate->alpha, plate->w, plate->h);
	} else {
		_canvas.gradient(TITLE_X0, y0, TITLE_X1, y1, TAB_TOP, TAB_BOTTOM);
		_canvas.fill(TITLE_X0, y0, TITLE_X1, y0 + 1, TAB_LIGHT);
		_canvas.fill(TITLE_X0, y1 - 1, TITLE_X1, y1, TAB_DARK);
	}
	_canvas.text((TITLE_X0 + TITLE_X1) / 2, y0 + (TABS_H - Ui::lineHeight()) / 2, tr(tabTitle(v)), TITLE, ui::TEXT, ui::CENTER,
	             TITLE_X1 - TITLE_X0 - 8, true);
	for (int k = 0; k < 2; ++k) {
		// L and R at the ends, in the game's frame as the shoulder buttons change the kind.
		const int cx = k ? Canvas::W - 2 - PILL_W / 2 : 2 + PILL_W / 2;
		const bool pressed = _touching && !_moved && _start.region == (k ? R_NEXT_TAB : R_PREV_TAB);
		const ItemPicture* frame = nullptr;
		if (_skin) frame = _skin->bar(pressed ? _skin->slotChosen : _skin->slot);
		if (frame) {
			_canvas.pictureStretch(2 + k * (Canvas::W - 4 - PILL_W), y0, PILL_W, TABS_H, frame->rgb, frame->alpha, frame->w, frame->h);
		} else {
			_canvas.fill(cx - 8, y0 + 6, cx + 8, y1 - 6, PILL);
			_canvas.fill(cx - 9, y0 + 7, cx + 9, y1 - 7, PILL);
		}
		_canvas.text(cx, y0 + (TABS_H - Ui::lineHeight()) / 2, k ? "R" : "L", frame ? TITLE : PILL_TEXT, ui::TEXT, ui::CENTER);
	}
}


void InventoryPanel::drawGrid(const InventoryView& v) {
	const int x0 = GRID_X, y0 = GRID_Y, x1 = GRID_X + COLS * CELL_W - 1, y1 = GRID_Y + GRID_H;
	_canvas.clip(x0, y0, x1 + 1, y1 + 1);
	const int rows = max(int((_shownCount + COLS - 1) / COLS), ROWS_SHOWN);
	const int firstRow = _scroll / CELL_H;
	for (int r = firstRow; r < rows && r * CELL_H - _scroll < GRID_H; ++r)
		for (int c = 0; c < COLS; ++c) {
			const u32 n = u32(r * COLS + c);
			const int x = x0 + c * CELL_W, y = y0 + r * CELL_H - _scroll;
			const ItemEntry* e = n < _shownCount ? &items(v)[_shown[n]] : nullptr;
			const bool chosen = e && e->symbol == _selected;
			cell(x, y, CELL_W, CELL_H, chosen, e && _flash > 0.0f && e->symbol == _flashSymbol, e && (e->flags & ITEMF_EQUIPPED));
			if (!e) continue;
			const bool dim = (e->flags & ITEMF_BLOCKED) && !(e->flags & ITEMF_EQUIPPED);
			drawThing(x + 4, y + 2, CELL_W - 8, CELL_H - 4, e->picture, e->icon, e->tint, dim);
			if (e->flags & ITEMF_EQUIPPED) {
				// Worn: a gold corner; in the hands: a gold line along the bottom too.
				for (int k = 0; k < 7; ++k) _canvas.fill(x + 1, y + 1 + k, x + 8 - k, y + 2 + k, GOLD);
				if (e->flags & ITEMF_IN_HAND) _canvas.fill(x + 3, y + CELL_H - 3, x + CELL_W - 2, y + CELL_H - 1, GOLD);
			}
			for (int q = 0; q < QUICK_SLOTS; ++q)
				if (e->quick & (1u << q)) {
					_canvas.text(x + CELL_W - 4, y + 1, kKeys[q], 0xE6D8B4C0u, ui::TEXT, ui::RIGHT, 0, true);
					break;
				}
			if (_page == PAGE_CHEST && v.chest.trade) {
				// What it costs (the trader's wares) or fetches (the pack's): red where the purse is short.
				char pr[16];
				snprintf(pr, sizeof(pr), "%ld", static_cast<long>(e->price));
				_canvas.text(x + 4, y + CELL_H - 14, pr, _side == 0 && e->price > v.chest.gold ? WARN : GOLD, ui::TEXT, ui::LEFT, 0, true);
			}
			if (e->count > 1 || dim) {
				char n2[16];
				snprintf(n2, sizeof(n2), "%ld", static_cast<long>(e->count));
				_canvas.text(x + CELL_W - 4, y + CELL_H - 14, n2, dim ? WARN : TEXT, ui::TEXT, ui::RIGHT, 0, true);
			}
		}
	// The game's slot frames keep the cells apart; only the chosen one gets the
	// gold edge (drawn by cell()).
	if (maxScroll() > 0) {
		const int h = max(GRID_H * GRID_H / (GRID_H + maxScroll()), 12);
		const int y = y0 + (GRID_H - h) * _scroll / maxScroll();
		_canvas.fill(x1 - 3, y + 1, x1 - 1, y + h, 0xF2DC9AA0u);
	}
	if (_shownCount == 0)
		_canvas.text((x0 + x1) / 2, y0 + GRID_H / 2 - 7,
		             _page == PAGE_CHEST ? (_side == 0 ? (v.chest.trade ? tr("Товара нет") : tr("Сундук пуст")) : tr("В рюкзаке пусто"))
		                                 : v.present ? tr(tabTitle(v)) : tr("Инвентаря нет"),
		             TEXT_DIM, ui::TEXT, ui::CENTER, 0, true);
	_canvas.unclip();
	if (_page == PAGE_CHEST && v.chest.trade && !(v.messageTime > 0.0f && v.message[0])) {
		// The purse, where the last news would be.
		char purse[96];
		snprintf(purse, sizeof(purse), tr("%s: у вас %ld, у торговца %ld"), v.chest.currency[0] ? v.chest.currency : tr("Руда"), static_cast<long>(v.chest.gold),
		         static_cast<long>(v.chest.traderGold));
		const int w = Canvas::measure(purse) + 12;
		_canvas.fill(Canvas::W / 2 - w / 2, y1 - 17, Canvas::W / 2 + w / 2, y1 - 1, 0x000000C0u);
		_canvas.text(Canvas::W / 2, y1 - 16, purse, GOLD, ui::TEXT, ui::CENTER, Canvas::W - 8);
	}
	if (v.messageTime > 0.0f && v.message[0]) {
		// The last news over the bottom of the grid.
		const int w = Canvas::measure(v.message) + 12;
		_canvas.fill(Canvas::W / 2 - w / 2, y1 - 17, Canvas::W / 2 + w / 2, y1 - 1, 0x000000C0u);
		_canvas.text(Canvas::W / 2, y1 - 16, v.message, GOLD, ui::TEXT, ui::CENTER, Canvas::W - 8);
	}
}

// The chest page's strip: the chest's things, the pack's, everything out of the chest.
void InventoryPanel::drawStrip(const InventoryView& v) {
	const int x0 = 2, x1 = Canvas::W - 2, y0 = TABS_Y, y1 = TABS_Y + TABS_H;
	_canvas.gradient(x0, y0, x1, y1, TAB_TOP, TAB_BOTTOM);
	_canvas.fill(x0, y0, x1, y0 + 1, TAB_LIGHT);
	_canvas.fill(x0, y1 - 1, x1, y1, TAB_DARK);
	static const char* const kNames[3] = {"Сундук", "Рюкзак", "Взять всё"};
	const bool trade = v.chest.trade;
	for (int k = 0; k < 3; ++k) {
		int cx, cy;
		stripCentre(k, cx, cy);
		const bool on = k < 2 && k == _side;
		const bool pressed = _touching && !_moved && _start.region == R_STRIP && _start.index == k;
		const bool off = k == 2 && (trade ? entryOf(v, _selected) == nullptr : (_side != 0 || v.chest.count == 0));
		if (on || pressed) {
			_canvas.fill(cx - 51, y0 + 1, cx + 51, y1 - 1, pressed ? SEL_BOTTOM : TAB_ON);
			_canvas.fill(cx - 46, y1 - 3, cx + 46, y1 - 2, 0xF2DC9AFFu);
		}
		if (k > 0) _canvas.fill(cx - 53, y0 + 3, cx - 52, y1 - 3, TAB_LIGHT);
		char label[64];
		if (k == 0 && v.chest.name[0]) snprintf(label, sizeof(label), "%.30s %lu", v.chest.name, static_cast<unsigned long>(v.chest.count));
		else if (k == 0) snprintf(label, sizeof(label), trade ? tr("Товар %lu") : tr("Сундук %lu"), static_cast<unsigned long>(v.chest.count));
		else if (k == 2 && trade) snprintf(label, sizeof(label), "%s", tr("Всю стопку"));
		else snprintf(label, sizeof(label), "%s", tr(kNames[k]));
		_canvas.text(cx, y0 + 4, label, off ? TEXT_DIM : on ? TITLE : TEXT, ui::TEXT, ui::CENTER, 100, true);
	}
}

// The lock: the squares of the combination, and the pick, left or right.
void InventoryPanel::drawLock(const InventoryView& v) {
	const InventoryView::Chest& c = v.chest;
	char buf[64];
	snprintf(buf, sizeof(buf), tr("Отмычек: %d"), int(c.picks));
	_canvas.text(Canvas::W / 2, BARS_H + 12, buf, c.picks ? TEXT : WARN, ui::TEXT, ui::CENTER, 0, true);
	// The combination: a square for each turn.
	const int n = clamp(int(c.length), 1, 16), w = 16, gap = 4;
	const int total = n * w + (n - 1) * gap, x0 = (Canvas::W - total) / 2, y0 = 70;
	for (int k = 0; k < n; ++k) {
		const int x = x0 + k * (w + gap);
		const bool done = k < c.progress;
		_canvas.fill(x, y0, x + w, y0 + w, done ? GOLD : 0x0B0D10E0u);
		_canvas.frame(x, y0, x + w, y0 + w, done ? 0xFFFFFFFFu : CELL_LINE);
	}
	_canvas.text(Canvas::W / 2, y0 + 28, c.text[0] ? c.text : tr("Верно — дальше, неверно — отмычка сломается"), c.text[0] ? GOLD : TEXT_DIM,
	             ui::TEXT, ui::CENTER, Canvas::W - 10, true);
	for (int k = 0; k < 2; ++k) {
		int cx, cy;
		lockCentre(k, cx, cy);
		const int bx0 = cx - 68, by0 = cy - 40, bx1 = cx + 68, by1 = cy + 40;
		const bool pressed = (_touching && !_moved && _start.region == R_LOCK && _start.index == k) || (_flash > 0.0f && _flashSlot == 100 + k);
		_canvas.gradient(bx0, by0, bx1, by1, pressed ? SEL_TOP : TAB_TOP, pressed ? SEL_BOTTOM : TAB_BOTTOM);
		_canvas.frame(bx0, by0, bx1, by1, pressed ? SEL_EDGE : TAB_LIGHT);
		_canvas.fill(bx0 + 1, by1 - 2, bx1 - 1, by1 - 1, TAB_DARK);
		_canvas.text(cx, cy - 8, k ? tr("Вправо \xE2\x96\xB6") : tr("\xE2\x97\x80 Влево"), TITLE, ui::TITLE, ui::CENTER, 0, true);
	}
	const KeyHint hint[] = {{tr("Крестовина/L R"), tr("тоже")}, {"B", tr("бросить")}};
	keyHints(Canvas::W / 2, 214, hint, 2, TEXT_DIM);
}

void InventoryPanel::drawDoc(const InventoryView& v) {
	// The words are on the top screen; here the pages turn.
	const InventoryView::Doc& d = v.doc;
	if (d.map) {
		// fix192: the map is on the top screen; here it is made smaller or larger, or put away.
		_canvas.text(Canvas::W / 2, BARS_H + 12, tr("Карта"), TITLE, ui::TITLE, ui::CENTER, 0, true);
		static const char* const kLabels[3] = {"-", "+", "Закрыть"};
		for (int k = 0; k < 3; ++k) {
			const int bx0 = 6 + k * (Canvas::W / 3), bx1 = (k + 1) * (Canvas::W / 3) - 6, by0 = 70, by1 = 190;
			const bool pressed = _touching && !_moved && _start.region == R_DOC && _start.index == k;
			_canvas.gradient(bx0, by0, bx1, by1, pressed ? SEL_TOP : TAB_TOP, pressed ? SEL_BOTTOM : TAB_BOTTOM);
			_canvas.frame(bx0, by0, bx1, by1, pressed ? SEL_EDGE : TAB_LIGHT);
			_canvas.text((bx0 + bx1) / 2, (by0 + by1) / 2 - 8, k == 2 ? tr(kLabels[k]) : kLabels[k], TITLE, ui::TITLE, ui::CENTER, bx1 - bx0 - 8, true);
		}
		const KeyHint zoom[] = {{"A/L/R", tr("масштаб")}, {tr("Крестовина/стик"), tr("двигать")}};
		keyHints(Canvas::W / 2, 206, zoom, 2, TEXT_DIM);
		const KeyHint close[] = {{"B", tr("закрыть")}};
		keyHints(Canvas::W / 2, 222, close, 1, TEXT_DIM);
		return;
	}
	char buf[48];
	snprintf(buf, sizeof(buf), tr("Страница %u из %u"), unsigned(d.page + 1), unsigned(d.pages ? d.pages : 1));
	_canvas.text(Canvas::W / 2, BARS_H + 12, buf, TITLE, ui::TITLE, ui::CENTER, 0, true);
	for (int k = 0; k < 2; ++k) {
		const bool left = k == 0;
		const bool ok = left ? d.page > 0 : true;
		const int bx0 = left ? 6 : Canvas::W / 3 + 6, bx1 = left ? Canvas::W / 3 - 6 : Canvas::W - 6, by0 = 70, by1 = 190;
		const bool pressed = _touching && !_moved && _start.region == R_DOC && _start.index == k;
		_canvas.gradient(bx0, by0, bx1, by1, pressed ? SEL_TOP : TAB_TOP, pressed ? SEL_BOTTOM : TAB_BOTTOM);
		_canvas.frame(bx0, by0, bx1, by1, pressed ? SEL_EDGE : TAB_LIGHT);
		const char* label = left ? tr("\xE2\x97\x80 Назад") : d.page + 1 >= d.pages ? tr("Закрыть") : tr("Дальше \xE2\x96\xB6");
		_canvas.text((bx0 + bx1) / 2, (by0 + by1) / 2 - 8, label, ok ? TITLE : TEXT_DIM, ui::TITLE, ui::CENTER, bx1 - bx0 - 8, true);
	}
	const KeyHint hint[] = {{tr("A/R/Крестовина"), tr("дальше")}, {"L", tr("назад")}, {"B", tr("закрыть")}};
	keyHints(Canvas::W / 2, 214, hint, 3, TEXT_DIM);
}

void InventoryPanel::drawDialog(const InventoryView& v, bool selectedOnly) {
	// Only the ways to go on: the words (and who says them) are in the dialogue box
	// on the top screen.
	const TalkView& t = v.talk;
	const int x0 = 6, x1 = Canvas::W - 6;
	if (!selectedOnly && t.choosing && v.sheet.learn > 0) {
		// What a teacher is paid in.
		char lp[40];
		snprintf(lp, sizeof(lp), tr("Очки обучения: %ld"), static_cast<long>(v.sheet.learn));
		_canvas.text(Canvas::W - 6, Canvas::H - 16, lp, GOLD, ui::TEXT, ui::RIGHT, 0, true);
	}
	if (t.choosing && t.count) {
		for (u32 k = u32(_talkTop); k < t.count && k < u32(TALK_ITEMS) && k < u32(_talkTop + TALK_ROWS); ++k) {
			const int y = TALK_Y + int(k - u32(_talkTop)) * TALK_ROW;
			const bool chosen = int(k) == _talkCursor;
			if (selectedOnly && !chosen) continue;
			if (chosen) {
				_canvas.gradient(x0, y, x1, y + TALK_ROW - 2, SEL_TOP, SEL_BOTTOM);
				_canvas.frame(x0, y, x1, y + TALK_ROW - 2, SEL_EDGE);
			} else {
				_canvas.fill(x0, y, x1, y + TALK_ROW - 2, CELL_FILL);
				_canvas.frame(x0, y, x1, y + TALK_ROW - 2, CELL_LINE);
			}
			if (chosen && _talkShift > 0) {
				// (fix202: running along, inside its box)
				_canvas.clip(x0 + 3, y, x1 - 3, y + TALK_ROW - 2);
				_canvas.text(x0 + 6 - _talkShift, y + 1, t.items[k], TITLE, ui::TEXT, ui::LEFT, 0, true);
				_canvas.unclip();
			} else {
				_canvas.text(x0 + 6, y + 1, t.items[k], chosen ? TITLE : TEXT, ui::TEXT, ui::LEFT, x1 - x0 - 12, true);
			}
		}
		// (fix222: more ways above or below than the rows show)
		if (!selectedOnly && (_talkTop > 0 || t.count > u32(_talkTop + TALK_ROWS))) {
			char more[24];
			snprintf(more, sizeof(more), "%s%d/%d%s", _talkTop > 0 ? "^ " : "", _talkCursor + 1, int(t.count),
			         t.count > u32(_talkTop + TALK_ROWS) ? " v" : "");
			_canvas.text(Canvas::W - 6, TALK_Y - 14, more, TEXT_DIM, ui::TEXT, ui::RIGHT, 0, true);
		}
		return;
	}
	if (t.saying) {
		const KeyHint hint[] = {{"A", tr("дальше")}};
		keyHints(Canvas::W / 2, Canvas::H - 20, hint, 1, TEXT_DIM);
	}
}

void InventoryPanel::drawPicker(const InventoryView& v) {
	// Over the page, darkened: the ten slots to choose from, the thing to put there; under them (fix192) the buttons
	// that put it down on the ground - one, or the whole stack.
	_canvas.fill(0, BARS_H, Canvas::W, Canvas::H, 0x000000C0u);
	const ItemEntry* sel = entryOf(v, _selected);
	const bool quick = sel && (sel->flags & ITEMF_QUICK);
	for (int k = 0; k < QUICK_SLOTS; ++k) slotTile(k, v, quick);
	if (!quick) _canvas.fill(0, SLOT_Y - 2, Canvas::W, SLOT_Y + 2 * SLOT_H + 4, 0x000000A0u); // (no slot for this one)
	const int y0 = SLOT_Y + 2 * SLOT_H + 6;
	if (sel) {
		drawThing(8, y0, 34, 34, sel->picture, sel->icon, sel->tint, false);
		_canvas.text(48, y0 + 1, sel->name, TITLE, ui::TEXT, ui::LEFT, Canvas::W - 56, true);
	}
	_canvas.text(48, y0 + 19, quick ? tr("В какой слот? Та же вещь в своём слоте — убрать") : tr("Эту вещь в слот не положить"), TEXT_DIM, ui::TEXT,
	             ui::LEFT, Canvas::W - 56, true);
	const u32 count = sel ? u32(max(sel->count, i32(1))) : 1u;
	for (int k = 0; k < 2; ++k) {
		int x0, x1;
		if (!sel || !dropButton(k, count, x0, x1)) continue;
		const bool pressed = _touching && !_moved && _start.region == R_PICKER && _start.index == 100 + k;
		const int y1 = DROP_Y + DROP_H;
		_canvas.gradient(x0, DROP_Y, x1, y1, pressed ? SEL_TOP : TAB_TOP, pressed ? SEL_BOTTOM : TAB_BOTTOM);
		_canvas.frame(x0, DROP_Y, x1, y1, pressed ? SEL_EDGE : TAB_LIGHT);
		char label[48];
		if (k == 1) snprintf(label, sizeof(label), tr("Выбросить все (%lu)"), static_cast<unsigned long>(count));
		else snprintf(label, sizeof(label), "%s", tr("Выбросить"));
		_canvas.text((x0 + x1) / 2, DROP_Y + DROP_H / 2 - 7, label, TITLE, ui::TEXT, ui::CENTER, x1 - x0 - 6, true);
	}
}

void InventoryPanel::ensureDiarySelection(const InventoryView& v) {
	int rows[InventoryView::DIARY_TOPICS];
	const int n = diaryRows(v, _diaryTab, rows);
	for (int i = 0; i < n; ++i)
		if (rows[i] == _topic) return;
	_topic = n ? rows[0] : -1;
	_dirty = true;
}

void InventoryPanel::setDiaryTab(int tab, const InventoryView& v) {
	_diaryTab = u8(clamp(tab, 0, 3));
	_topic = -1;
	_listScroll = 0;
	ensureDiarySelection(v);
	_dirty = true;
}

void InventoryPanel::moveDiarySelection(int step, const InventoryView& v) {
	int rows[InventoryView::DIARY_TOPICS];
	const int n = diaryRows(v, _diaryTab, rows);
	if (!n) return;
	int at = 0;
	for (int i = 0; i < n; ++i)
		if (rows[i] == _topic) at = i;
	at = clamp(at + step, 0, n - 1);
	_topic = rows[at];
	const int listH = logY(kLogListY1) - logY(kLogListY0);
	const int top = at * kDiaryRowH;
	if (top < _listScroll) _listScroll = top;
	if (top + kDiaryRowH > _listScroll + listH) _listScroll = top + kDiaryRowH - listH;
	_listScroll = clamp(_listScroll, 0, max(0, n * kDiaryRowH - listH));
	_dirty = true;
}

void InventoryPanel::drawDiary(const InventoryView& v) {
	// The original's journal window: the four tabs on the left, the names on the
	// right, the day and the time under the tabs. The text of the chosen entry is
	// on the top screen (App::drawDiaryHud).
	const ItemPicture* back = _skin ? _skin->bar(_skin->logBack) : nullptr;
	if (back) {
		_canvas.pictureStretch(0, 0, Canvas::W, Canvas::H, back->rgb, back->alpha, back->w, back->h);
	} else {
		_canvas.fill(0, 0, Canvas::W, Canvas::H, 0x120D08FFu);
		_canvas.frame(0, 0, Canvas::W, Canvas::H, TAB_LIGHT);
	}
	static const char* const kTabs[4] = {"Текущие", "Выполнено", "Провалено", "Заметки"};
	for (int i = 0; i < 4; ++i) {
		const bool on = i == _diaryTab;
		const int tx = logX(44), ty = logRowTextY(kLogTabs[i], kLogTabs[i + 1]);
		const int tw = _canvas.text(tx, ty, tr(kTabs[i]), on ? TITLE : TEXT_DIM, ui::TEXT, ui::LEFT,
		                             logX(172) - logX(44) - 2, true);
		// The chosen tab is marked by a white underline, not by a filled box.
		if (on) _canvas.fill(tx, ty + 13, tx + tw, ty + 14, 0xFFFFFFFFu);
	}
	// The chapter's number, the day and the time in the two rows under the tabs.
	char when[64];
	const int minutes = int(max(v.timeOfDay, 0.0f) * 60.0f + 0.5f) % (24 * 60);
	const int infoX = logX(40), infoW = logX(172) - logX(40);
	const int rowA = logRowTextY(kLogInfo[0], kLogInfo[1]);
	const int rowB = logRowTextY(kLogInfo[1], kLogInfo[2]);
	if (v.chapterNumber > 0) {
		snprintf(when, sizeof(when), "%s %d", tr("Глава"), int(v.chapterNumber));
		_canvas.text(infoX, rowA, when, GOLD, ui::TEXT, ui::LEFT, infoW, true);
		snprintf(when, sizeof(when), "%s %d  %02d:%02d", tr("День"), int(v.day) + 1, minutes / 60, minutes % 60);
		_canvas.text(infoX, rowB, when, TEXT_DIM, ui::TEXT, ui::LEFT, infoW, true);
	} else {
		snprintf(when, sizeof(when), "%s %d", tr("День"), int(v.day) + 1);
		_canvas.text(infoX, rowA, when, TEXT_DIM, ui::TEXT, ui::LEFT, infoW, true);
		snprintf(when, sizeof(when), "%02d:%02d", minutes / 60, minutes % 60);
		_canvas.text(infoX, rowB, when, TEXT_DIM, ui::TEXT, ui::LEFT, infoW, true);
	}

	ensureDiarySelection(v);
	int rows[InventoryView::DIARY_TOPICS];
	const int n = diaryRows(v, _diaryTab, rows);
	const int x0 = logX(kLogListX0), x1 = logX(kLogListX1);
	const int listY0 = logY(kLogListY0), listY1 = logY(kLogListY1);
	const int listH = listY1 - listY0;
	_diaryListMax = max(0, n * kDiaryRowH - listH);
	_listScroll = clamp(_listScroll, 0, _diaryListMax);
	for (u32 t = 0; t < v.topicCount && t < InventoryView::DIARY_TOPICS; ++t) _topicY[t] = -10000;
	_canvas.clip(x0 - 2, listY0, x1 + 2, listY1);
	for (int i = 0; i < n; ++i) {
		const int t = rows[i];
		const InventoryView::Topic& topic = v.topics[t];
		const int ty = listY0 + i * kDiaryRowH - _listScroll;
		if (ty + kDiaryRowH <= listY0 || ty >= listY1) continue;
		_topicY[t] = ty;
		const bool on = t == _topic;
		const int tx = x0 + (topic.fresh ? 10 : 2);
		if (topic.fresh) _canvas.text(x0 + 2, ty + 1, "\xE2\x80\xA2", GOLD, ui::TEXT, ui::LEFT);
		const int tw = _canvas.text(tx, ty + 1, topic.name, on ? TITLE : TEXT, ui::TEXT, ui::LEFT, x1 - x0 - 10, true);
		// The chosen entry, like the chosen tab: a white underline only.
		if (on) _canvas.fill(tx, ty + 14, tx + tw, ty + 15, 0xFFFFFFFFu);
	}
	_canvas.unclip();
	if (!n) _canvas.text((x0 + x1) / 2, listY0 + 18, tr("Записей пока нет"), TEXT_DIM, ui::TEXT, ui::CENTER, 0, true);
	// The back arrow on the frame's top-left corner.
	_canvas.fill(4, 2, 20, 13, 0x2A2E34E0u);
	_canvas.frame(4, 2, 20, 13, CELL_LINE);
	_canvas.text(12, 1, "\xE2\x97\x80", TITLE, ui::TEXT, ui::CENTER, 0, true);
}

// L / R on the character page: the numbers, the scripts' talents (page after page when they do
// not fit), the learned crafts and hunting skills, and the numbers again. -1 goes the other way.
void InventoryPanel::turnCharacter(int step, u32 talentCount, u32 skillCount) {
	const u32 tper = u32(talentsPerPage()), sper = u32(skillsPerPage());
	const u32 tpages = talentCount ? (talentCount + tper - 1) / tper : 0;
	const u32 spages = skillCount ? (skillCount + sper - 1) / sper : 0;
	if (step > 0) {
		if (_charPage == CHAR_NUMBERS) {
			if (tpages) {
				_charPage = CHAR_TALENTS;
				_talentPage = 0;
			} else if (spages) {
				_charPage = CHAR_SKILLS;
				_skillPage = 0;
			}
		} else if (_charPage == CHAR_TALENTS) {
			if (u32(_talentPage) + 1 < tpages) {
				++_talentPage;
			} else if (spages) {
				_charPage = CHAR_SKILLS;
				_skillPage = 0;
			} else {
				_charPage = CHAR_NUMBERS;
				_talentPage = 0;
			}
		} else if (u32(_skillPage) + 1 < spages) {
			++_skillPage;
		} else {
			_charPage = CHAR_NUMBERS;
			_skillPage = 0;
		}
	} else if (step < 0) {
		if (_charPage == CHAR_NUMBERS) {
			if (spages) {
				_charPage = CHAR_SKILLS;
				_skillPage = u8(spages - 1);
			} else if (tpages) {
				_charPage = CHAR_TALENTS;
				_talentPage = u8(tpages - 1);
			}
		} else if (_charPage == CHAR_TALENTS) {
			if (_talentPage > 0) {
				--_talentPage;
			} else {
				_charPage = CHAR_NUMBERS;
			}
		} else if (_skillPage > 0) {
			--_skillPage;
		} else if (tpages) {
			_charPage = CHAR_TALENTS;
			_talentPage = u8(tpages - 1);
		} else {
			_charPage = CHAR_NUMBERS;
			_skillPage = 0;
		}
	}
	_dirty = true;
}

void InventoryPanel::drawCharacter(const InventoryView& v) {
	const InventoryView::Sheet& s = v.sheet;
	if (_charPage == CHAR_TALENTS) {
		// The talents the scripts name, with the level taught; L / R turn the pages.
		_canvas.text(Canvas::W / 2, BARS_H + 6, tr("Умения"), TITLE, ui::TITLE, ui::CENTER, 0, true);
		int ty = TALENT_TOP;
		bool any = false;
		const u32 per = u32(talentsPerPage());
		if (u32(_talentPage) * per >= s.talentCount) _talentPage = 0;
		const u32 first = u32(_talentPage) * per, last = min(first + per, s.talentCount);
		for (u32 k = first; k < last; ++k) {
			const InventoryView::Sheet::Talent& t = s.talents[k];
			char buf[48];
			using T = InventoryView::Sheet::Talent;
			if (t.meaning == T::CRITICAL && t.value > 0)
				snprintf(buf, sizeof(buf), tr("%s  крит. %ld%%"), t.level, static_cast<long>(t.value));
			else if (t.meaning == T::FAILURE)
				snprintf(buf, sizeof(buf), tr("%s  провал %ld%%"), t.level, static_cast<long>(t.value));
			else if (t.meaning == T::PERCENT && t.value > 0)
				snprintf(buf, sizeof(buf), "%s  %ld%%", t.level, static_cast<long>(t.value));
			else snprintf(buf, sizeof(buf), "%s", t.level);
			const bool learnt = t.skill != 0 || (t.meaning == T::PERCENT && t.value > 0);
			_canvas.text(12, ty, t.name, learnt ? TEXT : TEXT_DIM, ui::TEXT, ui::LEFT, 150, true);
			_canvas.text(Canvas::W - 12, ty, buf, learnt ? GOLD : TEXT_DIM, ui::TEXT, ui::RIGHT, 150, true);
			_canvas.fill(12, ty + 12, Canvas::W - 12, ty + 13, 0xFFFFFF14u);
			ty += TALENT_ROW;
			any = true;
		}
		if (!any) _canvas.text(Canvas::W / 2, ty + 10, tr("Умений пока нет"), TEXT_DIM, ui::TEXT, ui::CENTER, 0, true);
		if (s.talentCount > per) {
			char pg[16];
			snprintf(pg, sizeof(pg), "%u/%u", unsigned(_talentPage + 1), unsigned((s.talentCount + per - 1) / per));
			_canvas.text(Canvas::W - 8, BARS_H + 6, pg, TEXT_DIM, ui::TEXT, ui::RIGHT, 0, true);
		}
		drawCharacterPager();
		return;
	}
	if (_charPage == CHAR_SKILLS) {
		// The crafts and the hunting skills the hero has learnt; an untaken trophy skill is not here.
		_canvas.text(Canvas::W / 2, BARS_H + 6, tr("Навыки"), TITLE, ui::TITLE, ui::CENTER, 0, true);
		int ty = TALENT_TOP;
		const u32 per = u32(skillsPerPage());
		if (u32(_skillPage) * per >= s.skillCount) _skillPage = 0;
		const u32 first = u32(_skillPage) * per, last = min(first + per, s.skillCount);
		u8 group = 255;
		for (u32 k = first; k < last; ++k) {
			const InventoryView::Sheet::Skill& sk = s.skills[k];
			if (sk.group != group) {
				group = sk.group;
				_canvas.text(12, ty, group ? tr("Охота") : tr("Ремесло"), GOLD, ui::TEXT, ui::LEFT, Canvas::W - 24, true);
				_canvas.fill(12, ty + 12, Canvas::W - 12, ty + 13, 0xFFFFFF14u);
				ty += TALENT_ROW;
			}
			_canvas.text(18, ty, tr(sk.name), TEXT, ui::TEXT, ui::LEFT, Canvas::W - 30, true);
			ty += TALENT_ROW;
		}
		if (s.skillCount == 0) _canvas.text(Canvas::W / 2, ty + 10, tr("Навыков пока нет"), TEXT_DIM, ui::TEXT, ui::CENTER, 0, true);
		if (s.skillCount > per) {
			char pg[16];
			snprintf(pg, sizeof(pg), "%u/%u", unsigned(_skillPage + 1), unsigned((s.skillCount + per - 1) / per));
			_canvas.text(Canvas::W - 8, BARS_H + 6, pg, TEXT_DIM, ui::TEXT, ui::RIGHT, 0, true);
		}
		drawCharacterPager();
		return;
	}
	int y = BARS_H + 6;
	_canvas.text(Canvas::W / 2, y, s.name[0] ? s.name : "—", TITLE, ui::TITLE, ui::CENTER, 0, true);
	y += 20;
	if (s.guild[0]) _canvas.text(Canvas::W / 2, y, s.guild, TEXT_DIM, ui::TEXT, ui::CENTER, 0, true);
	y += 18;
	const auto row = [&](int x, int w, int& yy, const char* label, const char* value, u32 colour) {
		_canvas.text(x, yy, label, TEXT_DIM, ui::TEXT, ui::LEFT, w - 40, true);
		_canvas.text(x + w, yy, value, colour, ui::TEXT, ui::RIGHT, 0, true);
		_canvas.fill(x, yy + 13, x + w, yy + 14, 0xFFFFFF14u);
		yy += 15;
	};
	char buf[48];
	int yl = y, yr = y;
	const int lx = 8, lw = 146, rx = 166, rw = 146;
	snprintf(buf, sizeof(buf), "%ld", static_cast<long>(s.level));
	row(lx, lw, yl, tr("Уровень"), buf, TITLE);
	snprintf(buf, sizeof(buf), "%ld / %ld", static_cast<long>(s.exp), static_cast<long>(s.expNext));
	row(lx, lw, yl, tr("Опыт"), buf, TEXT);
	snprintf(buf, sizeof(buf), "%ld", static_cast<long>(s.learn));
	row(lx, lw, yl, tr("Очки обучения"), buf, s.learn > 0 ? GOLD : TEXT);
	snprintf(buf, sizeof(buf), "%ld", static_cast<long>(s.strength));
	row(lx, lw, yl, tr("Сила"), buf, TEXT);
	snprintf(buf, sizeof(buf), "%ld", static_cast<long>(s.dexterity));
	row(lx, lw, yl, tr("Ловкость"), buf, TEXT);
	snprintf(buf, sizeof(buf), "%ld / %ld", static_cast<long>(v.hp), static_cast<long>(v.hpMax));
	row(lx, lw, yl, tr("Здоровье"), buf, TEXT);
	snprintf(buf, sizeof(buf), "%ld / %ld", static_cast<long>(v.mana), static_cast<long>(v.manaMax));
	row(lx, lw, yl, tr("Мана"), buf, TEXT);
	_canvas.text(rx, yr, tr("Защита"), TITLE, ui::TEXT, ui::LEFT, 0, true);
	yr += 15;
	static const char* const kProt[4] = {"от оружия", "от стрел", "от огня", "от магии"};
	for (int k = 0; k < 4; ++k) {
		snprintf(buf, sizeof(buf), "%ld", static_cast<long>(s.protection[k]));
		row(rx, rw, yr, tr(kProt[k]), buf, TEXT);
	}
	yr += 4;
	_canvas.text(rx, yr, tr("Снаряжение"), TITLE, ui::TEXT, ui::LEFT, 0, true);
	yr += 15;
	const char* worn[3] = {s.melee, s.ranged, s.armor};
	static const char* const kWorn[3] = {"Оружие:", "Дальнее:", "Броня:"};
	for (int k = 0; k < 3; ++k) {
		_canvas.text(rx, yr, tr(kWorn[k]), TEXT_DIM, ui::TEXT, ui::LEFT, 0, true);
		_canvas.text(rx + 56, yr, worn[k][0] ? worn[k] : "—", TEXT, ui::TEXT, ui::LEFT, rw - 56, true);
		yr += 15;
	}
	if (s.talentCount || s.skillCount) drawCharacterPager();
}

} // namespace g3
