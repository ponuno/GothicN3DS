#include "og_ui.h"
#include "og_archolos.h"
#include "og_diag.h"

#include "camera.h"
#include "g3ds/item_view.h"
#include "g3ds/pak.h"
#include "g3ds/pic.h"
#include "g3ds/script.h"
#include "g3ds/tex.h"
#include "inventory.h"
#include "lang.h"
#include "panel.h"
#include "start_menu.h"
#include "talk.h"
#include "ui.h"

#include "game/aiouputpipe.h"
#include "game/constants.h"
#include "game/gamescript.h"
#ifdef G3DS_RG52
#include "game/compatibility/directmemory.h"
#endif
#include "game/gamesession.h"
#include "game/gametime.h"
#include "game/inventory.h"
#include "game/playercontrol.h"
#include "game/questlog.h"
#include "gothic.h"
#include "ui/chapterscreen.h"
#include "ui/documentmenu.h"
#include "utils/gthfont.h"
#include "utils/versioninfo.h"
#include "world/focus.h"
#include "world/objects/interactive.h"
#include "world/objects/item.h"
#include "world/objects/npc.h"
#include "world/objects/sound.h"
#include <Tempest/Sound>
#include "world/triggers/cscamera.h"
#include "zenkit/vobs/Camera.hh"
#ifdef G3DS_RG52
#include "resources.h"
#include <zenkit/Texture.hh>
#include <zenkit/Stream.hh>
#endif
#include "world/world.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace PortEngine {

using g3::i16;
using g3::i32;
using g3::u16;
using g3::u32;
using g3::u64;
using g3::u8;

namespace {

constexpr uint32_t kNone = 0xFFFFFFFFu;
constexpr int kQuickSlots = 10;

void copyText(std::string_view raw, char* out, size_t outSize) {
	if (!out || outSize == 0) return;
	std::string tmp(raw);
	g3::scriptText(tmp.c_str(), out, g3::u32(outSize));
}

std::string textOf(std::string_view raw) {
	std::string tmp(raw);
	char buf[1024];
	g3::scriptText(tmp.c_str(), buf, sizeof(buf));
	return std::string(buf);
}

bool hasWord(std::string_view hay, const char* needle) {
	if (needle == nullptr || !*needle) return false;
	const size_t n = std::strlen(needle);
	if (hay.size() < n) return false;
	for (size_t i = 0; i + n <= hay.size(); ++i) {
		size_t k = 0;
		for (; k < n; ++k) {
			char c = hay[i + k];
			if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
			if (c != needle[k]) break;
		}
		if (k == n) return true;
	}
	return false;
}

std::string normalizeVisual(std::string_view raw) {
	std::string s(raw);
	size_t slash = s.find_last_of("/\\");
	if (slash != std::string::npos) s = s.substr(slash + 1);
	size_t dot = s.rfind('.');
	if (dot != std::string::npos) s.resize(dot);
	for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

u32 mix(u32 h, u32 v) { return (h ^ v) * 16777619u; }

u8 kindOfItem(const Item& it) {
	const u32 mf = static_cast<u32>(it.mainFlag());
	const u32 fl = static_cast<u32>(it.itemFlag());
	const std::string_view vis = it.handle().visual;
	if (mf & ITM_CAT_NF) return g3::IK_MELEE;
	if (mf & ITM_CAT_FF) return g3::IK_RANGED;
	if (mf & ITM_CAT_MUN) return g3::IK_AMMO;
	if (mf & ITM_CAT_ARMOR) return g3::IK_ARMOR;
	if (mf & ITM_CAT_FOOD) return g3::IK_FOOD;
	if (mf & ITM_CAT_DOCS) return g3::IK_DOC;
	if (mf & ITM_CAT_POTION) return g3::IK_POTION;
	if (mf & ITM_CAT_LIGHT) return g3::IK_LIGHT;
	if (mf & ITM_CAT_RUNE) return (fl & ITM_MULTI) ? g3::IK_SCROLL : g3::IK_RUNE;
	if (mf & ITM_CAT_MAGIC) return (fl & ITM_AMULET) ? g3::IK_AMULET : g3::IK_RING;
	if (hasWord(vis, "torch")) return g3::IK_LIGHT;
	return g3::IK_MISC;
}

u32 elementTint(std::string_view v) {
	if (hasWord(v, "fire") || hasWord(v, "feuer") || hasWord(v, "flame")) return 0xD8502CFFu;
	if (hasWord(v, "ice") || hasWord(v, "eis") || hasWord(v, "water") || hasWord(v, "frost")) return 0x5AA8E8FFu;
	if (hasWord(v, "light") || hasWord(v, "licht") || hasWord(v, "sun")) return 0xE8D050FFu;
	if (hasWord(v, "heal") || hasWord(v, "heil")) return 0x58C060FFu;
	return 0x9A6AD8FFu;
}

void pictureOf(const Item& it, u8 kind, u8& icon, u32& tint) {
	const std::string_view v = it.handle().visual;
	tint = 0xB4B4B4FFu;
	switch (kind) {
	case g3::IK_MELEE: {
		const u32 fl = static_cast<u32>(it.itemFlag());
		const u32 two = ITM_2HD_SWD | ITM_2HD_AXE;
		if ((fl & ITM_AXE) || (fl & ITM_2HD_AXE) || hasWord(v, "axe")) icon = g3::ICON_AXE;
		else if (hasWord(v, "club") || hasWord(v, "mace") || hasWord(v, "hammer") || hasWord(v, "keule") || hasWord(v, "stab") || hasWord(v, "staff"))
			icon = g3::ICON_CLUB;
		else if (fl & two) icon = g3::ICON_GREATSWORD;
		else icon = g3::ICON_SWORD;
		break;
	}
	case g3::IK_RANGED:
		icon = (static_cast<u32>(it.itemFlag()) & ITM_CROSSBOW) || hasWord(v, "crossbow") ? g3::ICON_CROSSBOW : g3::ICON_BOW;
		break;
	case g3::IK_AMMO: icon = g3::ICON_ARROW; tint = 0x8A5A30FFu; break;
	case g3::IK_ARMOR:
		icon = g3::ICON_ARMOR;
		tint = hasWord(v, "grd") ? 0x8A3A30FFu
		     : hasWord(v, "ore") || hasWord(v, "kdw") ? 0x4A6A98FFu
		     : hasWord(v, "kdf") ? 0xA02A20FFu
		     : hasWord(v, "nov") || hasWord(v, "tpl") ? 0x7A7A58FFu
		     : hasWord(v, "dmb") ? 0x50405AFFu : 0x8A5A34FFu;
		break;
	case g3::IK_AMULET: icon = g3::ICON_AMULET; tint = elementTint(v); break;
	case g3::IK_RING: icon = g3::ICON_RING; tint = elementTint(v); break;
	case g3::IK_RUNE: icon = g3::ICON_RUNE; tint = elementTint(v); break;
	case g3::IK_SCROLL: icon = g3::ICON_SCROLL; tint = elementTint(v); break;
	case g3::IK_POTION:
		icon = g3::ICON_POTION;
		tint = hasWord(v, "health") || hasWord(v, "heal") ? 0xC83C34FFu
		     : hasWord(v, "mana") ? 0x3C6CD8FFu
		     : hasWord(v, "strength") || hasWord(v, "str") ? 0xE08A2CFFu
		     : hasWord(v, "dex") ? 0x58B048FFu
		     : hasWord(v, "haste") || hasWord(v, "speed") ? 0xE8D040FFu : 0x9A5AD0FFu;
		break;
	case g3::IK_FOOD:
		if (hasWord(v, "plant") || hasWord(v, "herb") || hasWord(v, "kraut") || hasWord(v, "moos") || hasWord(v, "berry") || hasWord(v, "beere")) {
			icon = g3::ICON_PLANT;
			tint = hasWord(v, "mana") || hasWord(v, "blue") ? 0x5A7AE0FFu : 0xD84A6AFFu;
		} else if (hasWord(v, "beer") || hasWord(v, "bier") || hasWord(v, "wine") || hasWord(v, "wein") || hasWord(v, "booze") ||
		           hasWord(v, "water") || hasWord(v, "wasser") || hasWord(v, "schnaps") || hasWord(v, "bottle") || hasWord(v, "flasche")) {
			icon = g3::ICON_BOTTLE;
			tint = hasWord(v, "wine") || hasWord(v, "wein") ? 0x6A2040FFu : hasWord(v, "water") || hasWord(v, "wasser") ? 0x3A6AA8FFu : 0x7A5020FFu;
		} else if (hasWord(v, "rice") || hasWord(v, "reis") || hasWord(v, "soup") || hasWord(v, "suppe") || hasWord(v, "stew") || hasWord(v, "ragout")) {
			icon = g3::ICON_BOWL;
			tint = hasWord(v, "rice") || hasWord(v, "reis") ? 0xE8DCB8FFu : 0xA0602CFFu;
		} else if (hasWord(v, "meat") || hasWord(v, "mutton") || hasWord(v, "ham") || hasWord(v, "fleisch") || hasWord(v, "schinken") ||
		           hasWord(v, "bug") || hasWord(v, "leg")) {
			icon = g3::ICON_MEAT;
			tint = 0xB85A48FFu;
		} else if (hasWord(v, "bread") || hasWord(v, "brot") || hasWord(v, "loaf") || hasWord(v, "cheese") || hasWord(v, "kaese")) {
			icon = g3::ICON_BREAD;
		} else {
			icon = g3::ICON_APPLE;
			tint = hasWord(v, "grape") || hasWord(v, "traube") ? 0x6A3A9AFFu : 0xC8342CFFu;
		}
		break;
	case g3::IK_DOC:
		icon = hasWord(v, "map") || hasWord(v, "karte") ? g3::ICON_MAP : hasWord(v, "book") || hasWord(v, "buch") ? g3::ICON_BOOK : g3::ICON_LETTER;
		tint = 0x8A2A24FFu;
		break;
	case g3::IK_LIGHT: icon = g3::ICON_TORCH; break;
	default:
		if (hasWord(v, "key") || hasWord(v, "schl")) icon = g3::ICON_KEY;
		else if (hasWord(v, "nugget") || hasWord(v, "ore") || hasWord(v, "erz")) {
			icon = g3::ICON_ORE;
			tint = 0x6A8EC0FFu;
		} else if (hasWord(v, "itat") || hasWord(v, "teeth") || hasWord(v, "claw") || hasWord(v, "horn") || hasWord(v, "fur") || hasWord(v, "fell")) {
			icon = g3::ICON_TROPHY;
		} else {
			icon = g3::ICON_BAG;
		}
		break;
	}
}

const char* attributeWord(int a) {
	switch (a) {
	case 0: return g3::tr("Здоровье");
	case 1: return g3::tr("Макс. здоровье");
	case 2: return g3::tr("Мана");
	case 3: return g3::tr("Макс. мана");
	case 4: return g3::tr("Сила");
	case 5: return g3::tr("Ловкость");
	default: return g3::tr("Свойство");
	}
}

void hudBar(g3::Ui& ui, const g3::UiPicture& back, const g3::UiPicture& fill, int x0, int y0, int w, float share,
            u32 colour, u32 tint = 0xFFFFFFFFu) {
	share = g3::clamp(share, 0.0f, 1.0f);
	if (!back.loaded()) {
		ui.bar(x0, y0, x0 + w, y0 + 6, share, colour);
		ui.frame(x0 - 1, y0 - 1, x0 + w + 1, y0 + 7, 0x86683BE0u);
		return;
	}
	const int h = g3::max(6, w * int(back.origH) / g3::max(int(back.origW), 1));
	g3::drawUiPicture(ui, back, x0, y0, x0 + w, y0 + h);
	const int pad = 9 * w / 256, innerH = h * 24 / 32, innerY = y0 + (h - innerH) / 2;
	const int innerW = int((w - 2 * pad) * share);
	if (innerW <= 0) return;
	if (fill.loaded()) g3::drawUiPicture(ui, fill, x0 + pad, innerY, x0 + pad + innerW, innerY + innerH, tint);
	else ui.bar(x0 + pad, innerY, x0 + pad + innerW, innerY + innerH, 1.0f, colour);
}

void addRow(g3::ItemEntry& e, const char* label, int value, bool hasValue = true, bool warn = false) {
	if (e.rowCount >= g3::ITEM_ROWS) return;
	g3::ItemRow& r = e.rows[e.rowCount++];
	std::snprintf(r.label, sizeof(r.label), "%.39s", label ? label : "");
	if (hasValue) std::snprintf(r.value, sizeof(r.value), "%d", int(value));
	else r.value[0] = 0;
	r.warn = warn ? 1 : 0;
}

bool isTurnChar(char c) { return c == 'l' || c == 'L' || c == 'r' || c == 'R'; }

char lockTurnAt(const char* combo, u32 index) {
	if (!combo) return 0;
	for (; *combo; ++combo) {
		if (!isTurnChar(*combo)) continue;
		if (index-- == 0) return (*combo == 'r' || *combo == 'R') ? 'R' : 'L';
	}
	return 0;
}

int lockTurnCount(const char* combo) {
	int n = 0;
	if (!combo) return 0;
	for (; *combo; ++combo) if (isTurnChar(*combo)) ++n;
	return n;
}

// Wraps UTF-8 text by spaces/newlines for the top screen Ui.
int drawWrapped(g3::Ui& ui, int x, int y, int width, const char* text, u32 colour, int size, int maxLines) {
	if (!text || !*text) return 0;
	const int lh = g3::Ui::lineHeight(size);
	const char* p = text;
	int lines = 0;
	char line[512] = {};
	while (*p && (maxLines <= 0 || lines < maxLines)) {
		if (*p == '\n') {
			ui.text(x, y, line, colour, size);
			y += lh;
			++lines;
			line[0] = 0;
			++p;
			continue;
		}
		while (*p == ' ') ++p;
		if (!*p) break;
		const char* w = p;
		while (*p && *p != ' ' && *p != '\n') ++p;
		char word[256];
		size_t wn = size_t(p - w);
		if (wn >= sizeof(word)) wn = sizeof(word) - 1;
		std::memcpy(word, w, wn);
		word[wn] = 0;
		char trial[1024];
		if (line[0]) std::snprintf(trial, sizeof(trial), "%s %s", line, word);
		else std::snprintf(trial, sizeof(trial), "%s", word);
		if (line[0] && ui.measure(trial, size) > width) {
			ui.text(x, y, line, colour, size);
			y += lh;
			++lines;
			if (maxLines > 0 && lines >= maxLines) break;
			std::snprintf(line, sizeof(line), "%s", word);
		} else {
			std::snprintf(line, sizeof(line), "%.511s", trial);
		}
		if (*p == ' ') ++p;
	}
	if (line[0] && (maxLines <= 0 || lines < maxLines)) {
		ui.text(x, y, line, colour, size);
		y += lh;
		++lines;
	}
	return lines * lh;
}

// ---- credits layout (STXT) ------------------------------------------------

struct CreditsSegment {
	uint32_t off = 0;
	uint32_t len = 0;
	uint32_t color = 0xFFFFFFFFu;
	int16_t  x = 0;
	uint8_t  size = 0;  // g3::ui::TEXT / TITLE
	uint8_t  align = 0; // g3::ui::LEFT / CENTER
};

struct CreditsRow {
	enum Kind : uint8_t { Text = 0, Image, Background, Space };
	Kind     kind = Space;
	int32_t  y = 0;
	int32_t  h = 0;
	uint32_t firstSeg = 0;
	uint32_t segCount = 0;
	uint32_t off = 0; // image / background name in layout.storage
};

struct CreditsLayout {
	std::string storage;
	std::vector<CreditsSegment> segments;
	std::vector<CreditsRow> rows;
	int totalHeight = 0;
};

void addLayoutString(CreditsLayout& layout, std::string_view s, uint32_t& off) {
	off = uint32_t(layout.storage.size());
	layout.storage.append(s.data(), s.size());
	layout.storage.push_back('\0');
}

std::string_view layoutString(const CreditsLayout& layout, uint32_t off, uint32_t len) {
	if (off >= layout.storage.size()) return {};
	if (len == 0) return std::string_view(layout.storage.c_str() + off);
	const size_t n = std::min<size_t>(len, layout.storage.size() - 1 - off);
	return std::string_view(layout.storage).substr(off, n);
}

bool asciiEqualCI(std::string_view a, std::string_view b) {
	if (a.size() != b.size()) return false;
	for (size_t i = 0; i < a.size(); ++i) {
		unsigned char ca = static_cast<unsigned char>(a[i]);
		unsigned char cb = static_cast<unsigned char>(b[i]);
		if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
		if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
		if (ca != cb) return false;
	}
	return true;
}

void wrapCreditsText(g3::Ui& ui, std::string_view text, int width, int size, std::vector<std::string>& out) {
	out.clear();
	if (text.empty()) return;
	std::string line;
	auto lineWidth = [&](const std::string& s) { return ui.measure(s.c_str(), size); };
	auto flushLine = [&]() {
		if (!line.empty()) {
			out.push_back(line);
			line.clear();
		}
	};
	std::function<void(std::string_view)> addWord;
	addWord = [&](std::string_view word) {
		if (word.empty()) return;
		std::string w(word);
		if (line.empty()) {
			while (!w.empty() && lineWidth(w) > width) {
				size_t bestBytes = 0;
				std::string best;
				const char* p = w.c_str();
				while (*p) {
					const char* q = p;
					g3::utf8Next(q);
					std::string trial = best;
					trial.append(p, size_t(q - p));
					if (lineWidth(trial) > width && !best.empty()) break;
					best = std::move(trial);
					bestBytes = size_t(q - w.c_str());
					p = q;
				}
				if (bestBytes == 0) {
					const char* q = w.c_str();
					g3::utf8Next(q);
					best.assign(w.c_str(), size_t(q - w.c_str()));
					bestBytes = size_t(q - w.c_str());
				}
				out.push_back(best);
				w.erase(0, bestBytes);
			}
			line = std::move(w);
		} else {
			std::string trial = line + " " + w;
			if (lineWidth(trial) <= width) {
				line = std::move(trial);
				return;
			}
			flushLine();
			addWord(word);
		}
	};
	size_t start = 0;
	while (start <= text.size()) {
		const size_t nl = text.find('\n', start);
		const std::string_view para = text.substr(start, nl == std::string_view::npos ? text.size() - start : nl - start);
		size_t i = 0;
		while (i < para.size()) {
			while (i < para.size() && para[i] == ' ') ++i;
			if (i >= para.size()) break;
			size_t j = i;
			while (j < para.size() && para[j] != ' ') ++j;
			addWord(para.substr(i, j - i));
			i = j;
		}
		flushLine();
		if (nl == std::string_view::npos) break;
		start = nl + 1;
	}
}

bool pakHasTexture(g3::Pak* pak, std::string_view asset) {
	if (pak == nullptr || !pak->isOpen()) return false;
	const std::string stem = g3::og::stxtAssetStem(asset);
	if (stem.empty()) return false;
	char entry[96];
	std::snprintf(entry, sizeof(entry), "tex/%.80s", stem.c_str());
	return pak->find(entry) != nullptr;
}

// Loads tex/<stem> from data.pak (G3TX) as a UI picture. Large textures are
// decoded from a mip level capped at 256 px to keep 3DS VRAM/heap use low.
bool loadPakTexPicture(g3::Pak* pak, std::string_view asset, g3::UiPicture& out) {
	g3::freeUiPicture(out);
	if (pak == nullptr || !pak->isOpen()) return false;
	const std::string stem = g3::og::stxtAssetStem(asset);
	if (stem.empty()) return false;
	char entry[96];
	std::snprintf(entry, sizeof(entry), "tex/%.80s", stem.c_str());
	const g3::PakEntry* e = pak->find(entry);
	if (e == nullptr || e->size < sizeof(g3::TexHeader)) return false;
	void* blob = pak->readAlloc(*e);
	if (blob == nullptr) return false;
	g3::TexHeader h {};
	std::memcpy(&h, blob, sizeof(h));
	if (h.magic != g3::TEX_MAGIC || !g3::texValidate(h, uint32_t(e->size - sizeof(g3::TexHeader)))) {
		std::free(blob);
		return false;
	}
	uint32_t level = 0;
	while ((h.width >> level) > 256 || (h.height >> level) > 256) {
		if (level + 1 >= h.mipCount) break;
		++level;
	}
	g3::TexHeader sh = h;
	sh.width = uint16_t(h.width >> level);
	sh.height = uint16_t(h.height >> level);
	if (sh.width < g3::TEX_MIN_SIZE || sh.height < g3::TEX_MIN_SIZE) {
		std::free(blob);
		return false;
	}
	const uint32_t w = sh.width, ht = sh.height;
	std::vector<u8> rgba(size_t(w) * ht * 4);
	g3::texDecodeLevel(h, static_cast<const u8*>(blob) + sizeof(g3::TexHeader), level, rgba.data());
	std::free(blob);

	g3::gfx::Texture* tex = nullptr;
	const bool alpha = (sh.format == g3::TEX_ETC1A4) || ((sh.flags & g3::TEXF_ALPHA_TEST) != 0);
	if (alpha) {
		std::vector<u16> px(size_t(w) * ht);
		for (size_t i = 0; i < px.size(); ++i) {
			const u8* p = rgba.data() + i * 4;
			px[i] = u16(((p[0] >> 4) << 12) | ((p[1] >> 4) << 8) | ((p[2] >> 4) << 4) | (p[3] >> 4));
		}
		tex = g3::gfx::uiTextureCreateRGBA4(u16(w), u16(ht), px.data());
	} else {
		std::vector<u16> px(size_t(w) * ht);
		for (size_t i = 0; i < px.size(); ++i) {
			const u8* p = rgba.data() + i * 4;
			px[i] = u16(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3));
		}
		tex = g3::gfx::uiTextureCreateColor(u16(w), u16(ht), px.data());
	}
	if (tex == nullptr) return false;
	out.tex = tex;
	out.width = u16(w);
	out.height = u16(ht);
	out.origW = h.width;
	out.origH = h.height;
	return true;
}

void buildCreditsLayout(const g3::og::StxtDocument& doc, g3::Ui& ui, g3::Pak* pak, CreditsLayout& out) {
	out = CreditsLayout();
	const int W = 400, H = 240;
	const int margin = 12;
	const int contentW = W - margin * 2;
	int y = 0;

	auto addSegRow = [&](const std::string& text, int size, int align, int x, u32 color) -> int {
		const int lh = g3::Ui::lineHeight(size);
		CreditsRow row;
		row.kind = CreditsRow::Text;
		row.y = y;
		row.h = lh;
		row.firstSeg = uint32_t(out.segments.size());
		CreditsSegment seg;
		seg.color = color;
		seg.x = int16_t(x);
		seg.size = uint8_t(size);
		seg.align = uint8_t(align);
		addLayoutString(out, text, seg.off);
		seg.len = uint32_t(text.size());
		out.segments.push_back(seg);
		row.segCount = 1;
		out.rows.push_back(row);
		y += lh;
		return lh;
	};

	auto addSpacer = [&](int h) {
		if (h <= 0) h = 1;
		CreditsRow row;
		row.kind = CreditsRow::Space;
		row.y = y;
		row.h = h;
		out.rows.push_back(row);
		y += h;
	};

	auto fontSize = [](g3::og::StxtFont f) -> int {
		return (f == g3::og::StxtFont::Heading || f == g3::og::StxtFont::Heading2)
		           ? g3::ui::TITLE : g3::ui::TEXT;
	};

	std::vector<std::string> wrapped;
	const auto& lines = doc.lines;
	for (size_t li = 0; li < lines.size();) {
		const g3::og::StxtLine& line = lines[li];
		switch (line.kind) {
		case g3::og::StxtLine::Empty:
			addSpacer(5);
			++li;
			break;
		case g3::og::StxtLine::Text: {
			const std::string_view raw = doc.text(line);
			const int size = fontSize(line.font);
			const int align = line.align == g3::og::StxtAlign::Center ? g3::ui::CENTER : g3::ui::LEFT;
			wrapCreditsText(ui, raw, contentW, size, wrapped);
			for (const std::string& w : wrapped) {
				const int x = align == g3::ui::CENTER ? W / 2 : margin;
				addSegRow(w, size, align, x, line.color);
			}
			++li;
			break;
		}
		case g3::og::StxtLine::Image: {
			const std::string_view name = doc.text(line);
			if (!pakHasTexture(pak, name)) {
				++li;
				break;
			}
			int imgH = 52;
			CreditsRow row;
			row.kind = CreditsRow::Image;
			row.y = y;
			row.h = imgH;
			addLayoutString(out, name, row.off);
			out.rows.push_back(row);
			y += imgH;
			++li;
			break;
		}
		case g3::og::StxtLine::Background: {
			const std::string_view name = doc.text(line);
			CreditsRow row;
			row.kind = CreditsRow::Background;
			row.y = y;
			row.h = 0;
			addLayoutString(out, name, row.off);
			out.rows.push_back(row);
			++li;
			break;
		}
		case g3::og::StxtLine::Space: {
			if (line.page) {
				addSpacer(H);
			} else {
				int h = int(line.value) * H / 8192;
				if (h < 0) h = 0;
				addSpacer(h > 0 ? h : 3);
			}
			++li;
			break;
		}
		case g3::og::StxtLine::CardStart: {
			int h = int(line.value) * H / 8192;
			if (h < 0) h = 0;
			addSpacer(h > 0 ? h : 4);
			++li;
			break;
		}
		case g3::og::StxtLine::CardEnd:
			addSpacer(6);
			++li;
			break;
		case g3::og::StxtLine::ColumnsStart: {
			const int n = std::clamp<int>(line.columns, 1, 8);
			std::vector<const g3::og::StxtLine*> texts;
			++li;
			while (li < lines.size() && lines[li].kind != g3::og::StxtLine::ColumnsEnd) {
				if (lines[li].kind == g3::og::StxtLine::Text && !doc.text(lines[li]).empty())
					texts.push_back(&lines[li]);
				++li;
			}
			if (li < lines.size()) ++li; // ColumnsEnd
			if (texts.empty()) break;
			const int gap = 6;
			const int colW = std::max(32, (contentW - gap * (n - 1)) / n);
			struct Piece {
				std::string text;
				u8 size = g3::ui::TEXT;
				u32 color = 0xFFFFFFFFu;
			};
			std::vector<std::vector<Piece>> cols;
			cols.resize(size_t(n));
			const int total = int(texts.size());
			const int per = std::max(1, (total + n - 1) / n);
			for (int c = 0; c < n; ++c) {
				const int b = c * per;
				if (b >= total) continue;
				const int e = std::min(total, b + per);
				for (int k = b; k < e; ++k) {
					const g3::og::StxtLine* tl = texts[size_t(k)];
					const int size = fontSize(tl->font);
					wrapCreditsText(ui, doc.text(*tl), colW, size, wrapped);
					for (const std::string& w : wrapped) {
						Piece p;
						p.text = w;
						p.size = u8(size);
						p.color = tl->color;
						cols[size_t(c)].push_back(std::move(p));
					}
				}
			}
			size_t maxRows = 0;
			for (const auto& col : cols) maxRows = std::max(maxRows, col.size());
			for (size_t r = 0; r < maxRows; ++r) {
				CreditsRow row;
				row.kind = CreditsRow::Text;
				row.y = y;
				row.firstSeg = uint32_t(out.segments.size());
				int rowH = 0;
				for (int c = 0; c < n; ++c) {
					const auto& col = cols[size_t(c)];
					if (r >= col.size()) continue;
					const Piece& p = col[r];
					CreditsSegment seg;
					seg.color = p.color;
					seg.x = int16_t(margin + c * (colW + gap));
					seg.size = p.size;
					seg.align = g3::ui::LEFT;
					addLayoutString(out, p.text, seg.off);
					seg.len = uint32_t(p.text.size());
					out.segments.push_back(seg);
					rowH = std::max(rowH, g3::Ui::lineHeight(p.size));
				}
				row.segCount = uint32_t(out.segments.size() - row.firstSeg);
				row.h = std::max(1, rowH);
				out.rows.push_back(row);
				y += row.h;
			}
			break;
		}
		case g3::og::StxtLine::ColumnsEnd:
		case g3::og::StxtLine::Music:
		case g3::og::StxtLine::Track:
			++li;
			break;
		}
	}
	out.totalHeight = std::max(1, y);
}

const char* const kSkillVars[] = {
    "PLAYER_TALENT_SMITH", "PLAYER_TALENT_ALCHEMY", "PLAYER_TALENT_RUNES", "PLAYER_TALENT_FOREST",
    "PLAYER_TALENT_TAKEANIMALTROPHY", "PLAYER_TALENT_WISPDETECTOR", "PLAYER_TALENT_FOOD",
    "KNOWS_GETFUR", "KNOWS_GETHIDE", "KNOWS_GETTEETH", "KNOWS_GETCLAWS", "KNOWS_GETMANDIBLES",
    "KNOWS_GETSTING", "KNOWS_GETWING", "KNOWS_GETHEART", "KNOWS_GETSHADOWHORN", "KNOWS_GETBFSTING",
    "KNOWS_GETBFWING", "KNOWS_GETDRGSNAPPERHORN", "KNOWS_GETFIRETONGUE", "KNOWS_GETREPTILESKIN",
    "KNOWS_GETWARANFIRETONGUE", "KNOWS_GETSTONEGOLEMHEART", "KNOWS_GETFIREGOLEMHEART", "KNOWS_GETICEGOLEMHEART",
    "KNOWS_GETSWAMPGOLEMHEART", "KNOWS_GETDEMONHEART", "KNOWS_GETTROPHYFUR", "KNOWS_GETBLOODFLY"};
constexpr int kSkillVarCount = int(sizeof(kSkillVars) / sizeof(kSkillVars[0]));

} // namespace

struct PortUi::Impl {
	struct DialogPipe final : AiOuputPipe {
		Impl* owner = nullptr;
		bool output(Npc& npc, std::string_view text) override { return owner->dlgOutput(npc, text); }
		bool outputSvm(Npc& npc, std::string_view text) override { return owner->dlgOutput(npc, text); }
		bool outputOv(Npc& npc, std::string_view text) override { return owner->dlgOutput(npc, text); }
		bool printScr(Npc& npc, int time, std::string_view msg, int x, int y, std::string_view font) override {
			return owner->dlgPrintScr(npc, time, msg, x, y);
		}
		bool close() override { return owner->dlgClosePipe(); }
		bool isFinished() override { return !owner->isDialogActive(); }
	};

	Gothic* gothic = nullptr;
	g3::Pak pak;
	bool pakOpen = false;
	g3::ItemPictures pictures;
	g3::PanelSkin skin;
	bool skinLoaded = false;
	g3::UiPicture barBack, barHealth, barMana, barMisc, logPaper;
	g3::UiPicture docPic, chapterPic;
	Focus hudFocus;
	const Npc* hudTarget = nullptr;
	bool hudLocked = false;
	std::vector<std::pair<std::string, g3::UiPicture>> overlayPics;
	const Item* lastInfoItem = nullptr;
	std::vector<std::pair<std::string, std::string>> menuTexts;
	GameScript::LogSection dmaLogCache[2];
	bool dmaLogAvailable[2] = {false, false};
	int dmaDiarySection = 0;
	int dmaDiaryCard = 0;
	int dmaDiaryPage = 0;
	g3::InventoryPanel panel;
	g3::InventoryView view;
	bool panelReady = false;
	bool panelShown = false;

	u32 quick[kQuickSlots] = {};
	u32 lastStamp = 0xFFFFFFFFu;
	u32 lastUiPage = 0xFFFFFFFFu;
	u32 catSyncedTab = 0;
	u32 viewSerial = 0;
	u16 missingThumbs[128] = {};
	u32 missingThumbCount = 0;
	GameScript* cachedSkillScript = nullptr;
	zenkit::DaedalusSymbol* skillSyms[kSkillVarCount] = {};

	// Message shown on the panel (and as a top toast).
	char message[96] = {};
	float messageTime = 0.0f;
	u32 msgSerial = 0;
	float toastTime = 0.0f;
	char toast[192] = {};
#ifdef G3DS_RG52
	struct ScreenLine { int x,y; float seconds; std::string text; };
	std::vector<ScreenLine> screenLines;
	void printScreen(std::string_view msg,int x,int y,int seconds) {
		ScreenLine next{x,y,float(seconds),textOf(msg)};
		if (x>=0 && y>=0) {
			for (auto& line:screenLines) if (line.x==x && line.y==y) {
				line=std::move(next);
				return;
			}
		}
		if (!next.text.empty()) screenLines.push_back(std::move(next));
	}
#endif

	// Containers / chests.
	enum ChestKind : u8 { CK_None, CK_Container, CK_Corpse, CK_Trade };
	ChestKind chestKind = CK_None;
	Interactive* chestInter = nullptr;
	Npc* chestNpc = nullptr;
	u32 chestSerial = 0;

	// Lockpicking.
	Interactive* lockInter = nullptr;
	std::string lockCombo;
	u32 lockProgress = 0;
	i32 lockPicks = 0;
	char lockNews[64] = {};
	u32 lockSerial = 0;

	// Trade.
	Npc* trader = nullptr;

	// Dialogue pipe state (logic mirrors upstream DialogMenu).
	DialogPipe pipe;
	Npc* dlgPl = nullptr;
	Npc* dlgOther = nullptr;
	enum class DlgState : u8 { Idle, PreStart, Active };
	DlgState dlgState = DlgState::Idle;
	std::vector<GameScript::DlgChoice> dlgChoices;
	GameScript::DlgChoice dlgSelected;
	u32 dlgDepth = 0;
	std::vector<uint32_t> dlgExcept;
	u64 dlgCurTime = 0; // ms
	Sound dlgVoice;

	void stopDlgVoice() {
		dlgVoice.stop();
		dlgVoice = Sound();
	}
	std::string dlgText;
	bool dlgCurIsPl = false;
	std::string subtitleName;
	u32 subtitleColor = 0xFFFFFFFFu;
	bool subtitleBottom = false;
	Npc* dlgSpeaker = nullptr;
	std::vector<Npc*> dlgGuests;
	bool dlgTrade = false;
	bool trading = false;
	u32 talkSerial = 1;
	u32 lastTalkSerial = 0;
	bool lastWaitOutput = false;

	// Documents.
	bool docActive = false;
	bool docMap = false;
	bool docShowPlayer = false;
	float docWx = 0.0f, docWy = 0.0f, docWw = 0.0f, docWh = 0.0f;
	u32 docPage = 0;
	std::vector<std::string> docPages;
	u32 docSerial = 0;
	std::string docImage;

	// Chapter card.
	bool chapterActive = false;
	std::string chapterTitle;
	std::string chapterSub;
	float chapterTime = 0.0f;

	// Archolos 2.0 credits screen (STXT in data.pak).
	bool creditsActive = false;
	g3::og::CreditsScreen creditsScreen = g3::og::CreditsScreen::Motd;
	g3::og::StxtDocument creditsDoc;
	CreditsLayout creditsLayout;
	bool creditsLayoutReady = false;
	double creditsScroll = 0.0;
	bool creditsPaused = false;
	double creditsEndTimer = 0.0;
	std::vector<g3::og::CreditsScreen> creditsQueue;
	struct CreditsTex {
		std::string name;
		g3::UiPicture pic;
		bool tried = false;
	};
	std::vector<CreditsTex> creditsTex;
	std::string creditsBgName;
	g3::UiPicture creditsBg;
	bool creditsBgTried = false;

	// Video subtitle overlay (Archolos 2.0 ZVIDEOSUBTITLES).
	bool videoOverlayActive = false;
	std::string videoOverlayName;
	std::vector<g3::og::SubtitleCue> videoCues;
	double videoTimeMs = 0.0;
	int videoCueIndex = -1;
	std::string videoSubtitleText;

	Impl() {
		for (int i = 0; i < kQuickSlots; ++i) quick[i] = kNone;
		pipe.owner = this;
		creditsTex.reserve(4);
	}

	// ---- message helpers ----
	void setMessage(const char* text, bool refusal = true) {
		(void)refusal;
		std::snprintf(message, sizeof(message), "%.95s", text ? text : "");
		messageTime = 3.0f;
		view.messageTime = messageTime;
		std::snprintf(toast, sizeof(toast), "%s", text ? text : "");
		toastTime = 2.2f;
		++msgSerial;
		panel.invalidate();
	}

	void setMessageFmt(const char* fmt, ...) {
		char buf[160];
		va_list ap;
		va_start(ap, fmt);
		std::vsnprintf(buf, sizeof(buf), fmt, ap);
		va_end(ap);
		setMessage(buf, false);
	}

	void bumpTalk() {
		++talkSerial;
		view.talk.version = talkSerial;
	}
	void bumpChest() { ++chestSerial; }
	void bumpDoc() { ++docSerial; }

	g3::UiPicture* overlayPicture(const std::string& name) {
		for (auto& kv : overlayPics)
			if (kv.first == name) return &kv.second;
		overlayPics.emplace_back(name, g3::UiPicture {});
		g3::UiPicture& pic = overlayPics.back().second;
#ifdef G3DS_RG52
		loadGamepadPicture(name, pic);
#endif
		if (!pic.loaded() && pakOpen) loadPakTexPicture(&pak, name, pic);
		ogDiag("ui: texture %s %ux%u", name.c_str(), unsigned(pic.width), unsigned(pic.height));
		return &pic;
	}

	void clearOverlayPics() {
		for (auto& kv : overlayPics) g3::freeUiPicture(kv.second);
		overlayPics.clear();
		lastInfoItem = nullptr;
	}

	void drawDmaOverlay(g3::Ui& ui, int W, int H) {
		GameScript* script = (gothic && gothic->world()) ? &gothic->world()->script() : nullptr;
		if (script == nullptr || !script->hasDma()) return;
		std::vector<GameScript::DmaOverlayItem> items;
		script->dmaOverlay(items, W, H);
		if (items.empty()) return;
		const float sx = float(W) / 8192.0f, sy = float(H) / 8192.0f;
		for (auto& it : items) {
			const u32 a = (it.color >> 24) & 0xFFu;
			if (a == 0) continue;
			// Gothic uses ARGB, the port's UI uses RGBA.
			it.color = (it.color << 8) | a;
			if (it.kind == GameScript::DmaOverlayItem::Text) {
				const int x = int(it.x * sx), y = int(it.y * sy);
				ui.text(x, y, it.name.c_str(), it.color, g3::ui::TEXT, g3::ui::LEFT, false);
				continue;
			}
			if (it.kind == GameScript::DmaOverlayItem::Image) {
				const int x = int(it.x * sx), y = int(it.y * sy);
				const int w = int(it.w * sx), h = int(it.h * sy);
				if (w <= 0 || h <= 0) continue;
				if (it.name.empty() || it.name == "DEFAULT.TGA" || it.name == "DEFAULT") {
					ui.rect(x, y, x + w, y + h, it.color);
					continue;
				}
				g3::UiPicture* pic = overlayPicture(it.name);
				if (pic != nullptr && pic->loaded())
					g3::drawUiPicture(ui, *pic, x, y, x + w, y + h, it.color);
				continue;
			}
			if (it.kind == GameScript::DmaOverlayItem::Model) {
				if (it.model == nullptr || it.model->user_ptr == nullptr) continue;
				const Item& item = *reinterpret_cast<const Item*>(it.model->user_ptr);
				const int x = int(it.x * sx), y = int(it.y * sy);
				const int w = int(it.w * sx), h = int(it.h * sy);
				if (w <= 0 || h <= 0) continue;
				const u8 kind = kindOfItem(item);
				u8 icon = 0; u32 tint = 0;
				pictureOf(item, kind, icon, tint);
				const int scale = g3::max(1, g3::min(w, h) / 16);
				ui.icon(x + (w - 16 * scale) / 2, y + (h - 16 * scale) / 2, icon, tint, scale);
				continue;
			}
			if (it.kind == GameScript::DmaOverlayItem::Triangle) {
#ifdef G3DS_RG52
				g3::gfx::Texture* texture = nullptr;
				if (!it.name.empty() && it.name != "DEFAULT.TGA" && it.name != "DEFAULT") {
					auto* pic = overlayPicture(it.name);
					if (!pic || !pic->loaded()) continue;
					texture = pic->tex;
				}
				g3::gfx::UiTriangle tri{};
				tri.rgba = it.color;
				tri.blend = it.blend;
				for (int k=0;k<3;++k) {
					const auto& v = it.vertices[k];
					tri.vertices[k] = {v.x*sx, v.y*sy, v.u, v.v};
				}
				ui.triangle(texture, tri);
#else
				float x0 = it.vertices[0].x, x1 = it.vertices[0].x;
				float y0 = it.vertices[0].y, y1 = it.vertices[0].y;
				for (int k = 1; k < 3; ++k) {
					x0 = g3::min(x0, it.vertices[k].x); x1 = g3::max(x1, it.vertices[k].x);
					y0 = g3::min(y0, it.vertices[k].y); y1 = g3::max(y1, it.vertices[k].y);
				}
				const int ix0 = int(x0 * sx), iy0 = int(y0 * sy);
				const int ix1 = int(x1 * sx), iy1 = int(y1 * sy);
				if (ix1 > ix0 && iy1 > iy0) {
					if (it.name.empty() || it.name == "DEFAULT.TGA" || it.name == "DEFAULT")
						ui.rect(ix0, iy0, ix1, iy1, it.color);
					else if (g3::UiPicture* pic = overlayPicture(it.name); pic != nullptr && pic->loaded())
						g3::drawUiPicture(ui, *pic, ix0, iy0, ix1, iy1, it.color);
				}
#endif
				continue;
			}
		}
	}

	void syncItemInfoHooks() {
		if (gothic == nullptr) return;
		Npc* hero = gothic->player();
		GameScript* script = (gothic->world() != nullptr) ? &gothic->world()->script() : nullptr;
		if (hero == nullptr || script == nullptr || !script->hasDma()) return;
		const u32 page = panel.page();
		Item* sel = (page == g3::InventoryPanel::PAGE_INVENTORY || page == g3::InventoryPanel::PAGE_CHEST)
		                ? selectedItem() : nullptr;
		if (sel == lastInfoItem) return;
		lastInfoItem = sel;
		if (sel != nullptr) {
			script->dmaItemDescription(*sel);
			script->dmaItemInfo(*sel);
		}
	}

	void storeMenuTexts(GameScript& script) {
		auto texts = script.dmaTakeMenuTexts();
		for (auto& kv : texts) {
			ogDiag("ui: script menu text [%s]=[%s]", kv.first.c_str(), kv.second.c_str());
			bool found = false;
			for (auto& e : menuTexts) {
				if (e.first == kv.first) {
					e.second = std::move(kv.second);
					found = true;
					break;
				}
			}
			if (!found) menuTexts.push_back(std::move(kv));
		}
	}

	const char* menuTextOr(const char* key, const char* fallback) const {
		if (key != nullptr) {
			for (const auto& e : menuTexts)
				if (e.first == key && !e.second.empty()) return e.second.c_str();
		}
		return fallback;
	}

	void refreshDmaLog(GameScript& script) {
		for (int k = 0; k < 2; ++k) {
			dmaLogCache[k] = script.dmaLogSection(k == 1);
			dmaLogAvailable[k] = dmaLogCache[k].exists;
		}
		ogDiag("ui: dma log bestiary exists=%d unlocked=%d cards=%zu; bounty exists=%d unlocked=%d cards=%zu",
		       int(dmaLogAvailable[0]), int(dmaLogCache[0].unlocked), dmaLogCache[0].cards.size(),
		       int(dmaLogAvailable[1]), int(dmaLogCache[1].unlocked), dmaLogCache[1].cards.size());
		dmaDiarySection = 0;
		dmaDiaryCard = 0;
		dmaDiaryPage = 0;
	}

	Item* selectedItem() {
		if (!gothic) return nullptr;
		Npc* hero = gothic->player();
		if (!hero) return nullptr;
		const u32 sym = panel.selected();
		if (panel.page() == g3::InventoryPanel::PAGE_CHEST && panel.side() == 0) {
			if (trading && trader) return trader->getItem(sym);
			if (chestKind == CK_Container && chestInter) return chestInter->inventory().getItem(sym);
			if (chestKind == CK_Corpse && chestNpc) return chestNpc->getItem(sym);
			return nullptr;
		}
		return hero->getItem(sym);
	}

	// ---- item pictures ----
	i16 thumbOf(const Item& it) {
		const std::string vis = normalizeVisual(it.handle().visual);
		if (vis.empty()) return -1;
		const u32 h = g3::hashName(vis.c_str());
		const u16 key = u16((h ^ (h >> 16)) & 0xFFFFu);
		const int have = pictures.find(key);
		if (have >= 0) return i16(have);
		for (u32 i = 0; i < missingThumbCount; ++i)
			if (missingThumbs[i] == key) return -1;
		const auto miss = [&]() {
			if (missingThumbCount < sizeof(missingThumbs) / sizeof(missingThumbs[0])) missingThumbs[missingThumbCount++] = key;
			return i16(-1);
		};
		if (!pakOpen) return -1;
		char name[128];
		std::snprintf(name, sizeof(name), "icon/%s", vis.c_str());
		const g3::PakEntry* e = pak.find(name);
		if (!e || e->size < sizeof(g3::IconHeader)) return miss();
		g3::IconHeader ih {};
		u8* blob = static_cast<u8*>(pak.readAlloc(*e));
		if (!blob) return miss();
		int at = -1;
		std::memcpy(&ih, blob, sizeof(ih));
		if (ih.magic == g3::ITEMICON_MAGIC && ih.version == g3::ITEMICON_VERSION && ih.width > 0 && ih.height > 0 &&
		    e->size == sizeof(ih) + size_t(ih.width) * ih.height * 4) {
			at = pictures.add(key, ih.width, ih.height, blob + sizeof(ih));
		}
		std::free(blob);
		return at >= 0 ? i16(at) : miss();
	}

	void ensureSkillCache(GameScript& script) {
		if (cachedSkillScript == &script) return;
		cachedSkillScript = &script;
		auto& vm = script.getVm();
		for (int i = 0; i < kSkillVarCount; ++i) skillSyms[i] = vm.find_symbol_by_name(kSkillVars[i]);
	}

	// ---- view filling ----
	void itemName(const Item& it, char* out, size_t size) const {
		if (!out || !size) return;
		if (!it.description().empty()) copyText(it.description(), out, size);
		else if (!it.displayName().empty()) copyText(it.displayName(), out, size);
		else out[0] = 0;
	}

	void fillEntry(g3::ItemEntry& e, Npc& hero, size_t symbol, i32 count, const Item& item, bool carried, bool packTrade) {
		std::memset(&e, 0, sizeof(e));
		e.symbol = u32(symbol);
		e.count = count;
		e.value = item.cost();
		e.kind = kindOfItem(item);
		e.mainFlags = u32(item.mainFlag());
		e.itemFlags = u32(item.itemFlag());
		pictureOf(item, e.kind, e.icon, e.tint);
		itemName(item, e.name, sizeof(e.name));
		e.picture = thumbOf(item);

		const bool equipped = carried && item.isEquipped();
		const bool inHand = carried && hero.inventory().activeWeapon() == &item;
		if (equipped) e.flags |= g3::ITEMF_EQUIPPED;
		if (inHand) e.flags |= g3::ITEMF_IN_HAND;

		int32_t ca = 0, cv = 0, cm = 0, ci = 0;
		const bool canUse = item.checkCondUse(hero, ca, cv) && item.checkCondRune(hero, cm, ci);
		if (carried && !equipped && !canUse) e.flags |= g3::ITEMF_BLOCKED;

		for (int q = 0; q < kQuickSlots && carried; ++q)
			if (quick[q] == symbol) e.quick |= u16(1u << q);

		const auto* ih = &item.handle();
		const bool hasOnUse = ih->on_state[0] != 0;
		const char* action = "";
		switch (e.kind) {
		case g3::IK_POTION: action = hasOnUse ? g3::tr("Выпить") : ""; break;
		case g3::IK_FOOD:
			action = !hasOnUse ? "" : e.icon == g3::ICON_BOTTLE ? g3::tr("Выпить") : g3::tr("Съесть");
			break;
		case g3::IK_MELEE: action = inHand ? g3::tr("Убрать") : equipped ? g3::tr("Взять") : g3::tr("Взять"); break;
		case g3::IK_RANGED: action = inHand ? g3::tr("Убрать") : equipped ? g3::tr("В руки") : g3::tr("Взять"); break;
		case g3::IK_RUNE:
		case g3::IK_SCROLL:
			action = inHand ? g3::tr("Убрать") : g3::tr("Выбрать");
			break;
		case g3::IK_ARMOR:
		case g3::IK_AMULET:
		case g3::IK_RING: action = equipped ? g3::tr("Снять") : g3::tr("Надеть"); break;
		case g3::IK_DOC:
			action = !hasOnUse ? "" : e.icon == g3::ICON_MAP ? g3::tr("Открыть") : g3::tr("Читать");
			break;
		case g3::IK_LIGHT: action = hero.isUsingTorch() ? g3::tr("Потушить") : g3::tr("Зажечь"); break;
		case g3::IK_AMMO: break;
		default:
			if (carried && hasOnUse) action = g3::tr("Использовать");
			else if (!carried && hasOnUse) action = "";
			break;
		}
		std::snprintf(e.action, sizeof(e.action), "%s", action);
		if (action[0]) e.flags |= g3::ITEMF_ACTION;
		if ((e.flags & g3::ITEMF_ACTION) && carried) e.flags |= g3::ITEMF_QUICK;
		if (!carried) e.flags &= u8(~g3::ITEMF_QUICK);

		// Script-provided info lines.
		for (int k = 0; k < 6; ++k) {
			if (ih->text[k].empty()) continue;
			char label[40];
			copyText(ih->text[k], label, sizeof(label));
			if (!label[0]) continue;
			addRow(e, label, ih->count[k], ih->count[k] != 0);
		}
		if (e.rowCount == 0) {
			if (e.kind == g3::IK_MELEE || e.kind == g3::IK_RANGED) {
				i32 dmg = ih->damage_total;
				for (int d : ih->damage) dmg += d;
				addRow(e, g3::tr("Урон"), dmg);
			} else if (e.kind == g3::IK_ARMOR) {
				addRow(e, g3::tr("Защита от оружия"), ih->protection[PROT_EDGE]);
				addRow(e, g3::tr("Защита от стрел"), ih->protection[PROT_POINT]);
				addRow(e, g3::tr("Защита от огня"), ih->protection[PROT_FIRE]);
				addRow(e, g3::tr("Защита от магии"), ih->protection[PROT_MAGIC]);
			}
			for (int k = 0; k < 3; ++k) {
				if (ih->cond_value[k] <= 0) continue;
				char label[48];
				std::snprintf(label, sizeof(label), g3::tr("Нужно: %s"), attributeWord(ih->cond_atr[k]));
				bool warn = hero.attribute(static_cast<Attribute>(ih->cond_atr[k])) < ih->cond_value[k];
				addRow(e, label, ih->cond_value[k], true, warn);
			}
			if (e.kind == g3::IK_MELEE) {
				const u32 two = ITM_2HD_SWD | ITM_2HD_AXE;
				addRow(e, (static_cast<u32>(ih->flags) & two) ? g3::tr("Двуручное оружие") : g3::tr("Одноручное оружие"), 0, false);
			}
			if (ih->value > 0) addRow(e, g3::tr("Цена"), ih->value);
		} else {
			for (int k = 0; k < 3; ++k) {
				if (ih->cond_value[k] <= 0) continue;
				if (hero.attribute(static_cast<Attribute>(ih->cond_atr[k])) >= ih->cond_value[k]) continue;
				for (int r = 0; r < e.rowCount; ++r)
					if (e.rows[r].value[0] && std::atoi(e.rows[r].value) == ih->cond_value[k]) e.rows[r].warn = 1;
			}
		}
		if (packTrade) {
			e.price = item.sellCost();
		}
	}

	static bool entryBefore(const g3::ItemEntry& a, const g3::ItemEntry& b) {
		static const u8 order[g3::ITEM_KINDS] = {0, 1, 2, 3, 4, 5, 7, 8, 6, 9, 10, 12, 11, 13};
		const int ka = a.kind < g3::ITEM_KINDS ? order[a.kind] : 99;
		const int kb = b.kind < g3::ITEM_KINDS ? order[b.kind] : 99;
		if (ka != kb) return ka < kb;
		const bool wa = (a.flags & g3::ITEMF_EQUIPPED) != 0;
		const bool wb = (b.flags & g3::ITEMF_EQUIPPED) != 0;
		if (wa != wb) return wa;
		if (a.value != b.value) return a.value > b.value;
		return a.symbol < b.symbol;
	}

	void sortEntries(g3::ItemEntry* items, u32 count) {
		for (u32 i = 1; i < count; ++i) {
			u32 k = i;
			while (k > 0 && entryBefore(items[i], items[k - 1])) --k;
			if (k == i) continue;
			g3::ItemEntry tmp;
			std::memcpy(&tmp, &items[i], sizeof(tmp));
			std::memmove(&items[k + 1], &items[k], sizeof(g3::ItemEntry) * (i - k));
			std::memcpy(&items[k], &tmp, sizeof(tmp));
		}
	}

	void fillInventoryFrom(Npc& owner, bool carried, g3::ItemEntry* out, u32& count, u32 maxCount, bool tradePack) {
		count = 0;
		const Inventory& inv = owner.inventory();
		auto it = inv.iterator(carried ? Inventory::T_Inventory : Inventory::T_Inventory);
		for (; it.isValid() && count < maxCount; ++it) {
			const size_t sym = it->clsId();
			bool seen = false;
			for (u32 k = 0; k < count; ++k)
				if (out[k].symbol == u32(sym)) { seen = true; break; }
			if (seen) continue;
			const i32 cnt = i32(inv.itemCount(sym));
			if (cnt <= 0) continue;
			g3::ItemEntry& e = out[count];
			fillEntry(e, owner, sym, cnt, *it.operator->(), carried, tradePack);
			if (e.symbol == u32(sym)) ++count;
		}
	}

	void fillEntriesFiltered(const Inventory& inv, Inventory::IteratorType type, Npc& viewer, g3::ItemEntry* out, u32& count, u32 maxCount) {
		count = 0;
		auto it = inv.iterator(type);
		for (; it.isValid() && count < maxCount; ++it) {
			const size_t sym = it->clsId();
			bool seen = false;
			for (u32 k = 0; k < count; ++k)
				if (out[k].symbol == u32(sym)) { seen = true; break; }
			if (seen) continue;
			// Aggregate all stacks of this class that are visible in this iterator.
			i32 total = 0;
			auto jt = inv.iterator(type);
			for (; jt.isValid(); ++jt)
				if (jt->clsId() == sym) total += i32(jt.count());
			if (total <= 0) continue;
			g3::ItemEntry& e = out[count];
			fillEntry(e, viewer, sym, total, *it.operator->(), false, false);
			if (e.symbol == u32(sym)) ++count;
		}
	}

	void fillSheet(Npc& hero, GameScript& script) {
		g3::InventoryView::Sheet& sh = view.sheet;
		sh = g3::InventoryView::Sheet();
		copyText(hero.displayName(), sh.name, sizeof(sh.name));
		sh.level = hero.level();
		sh.exp = hero.experience();
		sh.expNext = hero.experienceNext();
		sh.learn = hero.learningPoints();
		sh.strength = hero.attribute(ATR_STRENGTH);
		sh.dexterity = hero.attribute(ATR_DEXTERITY);
		sh.protection[0] = hero.protection(PROT_EDGE);
		sh.protection[1] = hero.protection(PROT_POINT);
		sh.protection[2] = hero.protection(PROT_FIRE);
		sh.protection[3] = hero.protection(PROT_MAGIC);

		auto& vm = script.getVm();
		const auto* guilds = vm.find_symbol_by_name("TXT_GUILDS");
		if (guilds && guilds->type() == zenkit::DaedalusDataType::STRING) {
			const u32 g = hero.guild();
			if (g < guilds->count()) copyText(guilds->get_string(uint16_t(g)), sh.guild, sizeof(sh.guild));
		}

		const auto* tNames = vm.find_symbol_by_name("TXT_TALENTS");
		const auto* tLevels = vm.find_symbol_by_name("TXT_TALENTS_SKILLS");
		const bool g1 = gothic && gothic->version().game == 1;
		if (tNames && tNames->type() == zenkit::DaedalusDataType::STRING) {
			const u32 total = std::min<u32>(tNames->count(), g3::InventoryView::Sheet::TALENTS);
			for (u32 t = 0; t < total; ++t) {
				const std::string& title = tNames->get_string(uint16_t(t));
				if (title.empty()) continue;
				g3::InventoryView::Sheet::Talent& tl = sh.talents[sh.talentCount++];
				tl.name[0] = tl.level[0] = 0;
				tl.meaning = g3::InventoryView::Sheet::Talent::PERCENT;
				tl.skill = hero.talentSkill(static_cast<Talent>(t));
				tl.value = hero.talentValue(static_cast<Talent>(t));
				if (g1) {
					const int ti = int(t);
					if (ti == TALENT_1H || ti == TALENT_2H || ti == TALENT_BOW || ti == TALENT_CROSSBOW)
						tl.meaning = g3::InventoryView::Sheet::Talent::CRITICAL;
					else if (ti == TALENT_PICKLOCK || ti == 6)
						tl.meaning = tl.skill ? g3::InventoryView::Sheet::Talent::FAILURE : g3::InventoryView::Sheet::Talent::NONE_SHOWN;
					else
						tl.meaning = g3::InventoryView::Sheet::Talent::NONE_SHOWN;
				}
				copyText(title, tl.name, sizeof(tl.name));
				if (tLevels && tLevels->type() == zenkit::DaedalusDataType::STRING && t < tLevels->count()) {
					const std::string& entry = tLevels->get_string(uint16_t(t));
					const char* p = entry.c_str();
					const char* hash = std::strchr(p, '#');
					if (hash) p = hash + 1;
					for (int k = 0; k < tl.skill && p; ++k) {
						p = std::strchr(p, '|');
						if (p) ++p;
					}
					if (p) {
						const char* e = std::strchr(p, '|');
						char word[32];
						size_t n = e ? size_t(e - p) : std::strlen(p);
						if (n >= sizeof(word)) n = sizeof(word) - 1;
						std::memcpy(word, p, n);
						word[n] = 0;
						copyText(word, tl.level, sizeof(tl.level));
					}
				}
				if (!tl.level[0]) std::snprintf(tl.level, sizeof(tl.level), "%d", int(tl.skill));
			}
		}

		struct SkillDef {
			const char* var;
			const char* name;
			u8 group;
		};
		static const SkillDef kSkills[] = {
		    {"PLAYER_TALENT_SMITH", "Кузнечное дело", 0},
		    {"PLAYER_TALENT_ALCHEMY", "Алхимия", 0},
		    {"PLAYER_TALENT_RUNES", "Руны", 0},
		    {"PLAYER_TALENT_FOREST", "Лесничество", 0},
		    {"PLAYER_TALENT_TAKEANIMALTROPHY", "Снятие трофеев", 0},
		    {"PLAYER_TALENT_WISPDETECTOR", "Чутьё на магию", 0},
		    {"PLAYER_TALENT_FOOD", "Готовка", 0},
		    {"KNOWS_GETFUR", "Снимать шкуру", 1},
		    {"KNOWS_GETHIDE", "Снимать кожу", 1},
		    {"KNOWS_GETTEETH", "Вырывать зубы", 1},
		    {"KNOWS_GETCLAWS", "Срезать когти", 1},
		    {"KNOWS_GETMANDIBLES", "Срезать жвала", 1},
		    {"KNOWS_GETSTING", "Вырезать жало", 1},
		    {"KNOWS_GETWING", "Срезать крылья", 1},
		    {"KNOWS_GETHEART", "Вырезать сердце", 1},
		    {"KNOWS_GETSHADOWHORN", "Срезать рог", 1},
		    {"KNOWS_GETBFSTING", "Жало кровяной мухи", 1},
		    {"KNOWS_GETBFWING", "Крылья кровяной мухи", 1},
		    {"KNOWS_GETDRGSNAPPERHORN", "Рог драконьего снеппера", 1},
		    {"KNOWS_GETFIRETONGUE", "Огненный язык", 1},
		    {"KNOWS_GETREPTILESKIN", "Кожа рептилии", 1},
		    {"KNOWS_GETWARANFIRETONGUE", "Огненный язык варана", 1},
		    {"KNOWS_GETSTONEGOLEMHEART", "Сердце каменного голема", 1},
		    {"KNOWS_GETFIREGOLEMHEART", "Сердце огненного голема", 1},
		    {"KNOWS_GETICEGOLEMHEART", "Сердце ледяного голема", 1},
		    {"KNOWS_GETSWAMPGOLEMHEART", "Сердце болотного голема", 1},
		    {"KNOWS_GETDEMONHEART", "Сердце демона", 1},
		    {"KNOWS_GETTROPHYFUR", "Трофейная шкура", 1},
		    {"KNOWS_GETBLOODFLY", "Кровяная муха", 1},
		};
		sh.skillCount = 0;
		for (const SkillDef& d : kSkills) {
			const auto* sym = vm.find_symbol_by_name(d.var);
			if (!sym || sym->type() != zenkit::DaedalusDataType::INT) continue;
			if (sym->get_int() == 0) continue;
			if (sh.skillCount >= g3::InventoryView::Sheet::SKILLS) break;
			g3::InventoryView::Sheet::Skill& sk = sh.skills[sh.skillCount++];
			std::snprintf(sk.name, sizeof(sk.name), "%s", d.name);
			sk.group = d.group;
		}

		const auto nameOfItem = [&](size_t sym, char* out, size_t size) {
			out[0] = 0;
			Item* it = hero.getItem(sym);
			if (it) itemName(*it, out, size);
		};
		nameOfItem(hero.currentMeleeWeapon() ? hero.currentMeleeWeapon()->clsId() : size_t(-1), sh.melee, sizeof(sh.melee));
		nameOfItem(hero.currentRangedWeapon() ? hero.currentRangedWeapon()->clsId() : size_t(-1), sh.ranged, sizeof(sh.ranged));
		nameOfItem(hero.currentArmor() ? hero.currentArmor()->clsId() : size_t(-1), sh.armor, sizeof(sh.armor));
	}

	// Archolos 2.0 / CoM inventory categories (TXT_INV_CAT, INV_CAT_GROUPS).
	// The scripts keep the active one in CATINV_ACTIVECATEGORY.
	void fillCategories(GameScript& script) {
		const auto& names = script.inventoryCategoryNames();
		const int n = g3::InventoryView::MAX_CATEGORIES;
		const bool has = int(names.size()) >= n;
		bool changed = view.hasCategories != has;
		view.hasCategories = has;
		if (has) {
			if (view.categoryCount != u8(n)) { view.categoryCount = u8(n); changed = true; }
			for (int i = 0; i < n; ++i) {
				char name[sizeof(view.categoryNames[0])];
				name[0] = 0;
				copyText(names[size_t(i)], name, sizeof(name));
				if (std::strcmp(name, view.categoryNames[i]) != 0) {
					std::memcpy(view.categoryNames[i], name, sizeof(name));
					changed = true;
				}
				const u32 mask = script.inventoryCategoryMask(i);
				if (view.categoryMask[i] != mask) { view.categoryMask[i] = mask; changed = true; }
			}
		} else if (view.categoryCount != 0) {
			view.categoryCount = 0;
			changed = true;
			for (int i = 0; i < n; ++i) {
				view.categoryNames[i][0] = 0;
				view.categoryMask[i] = 0;
			}
		}
		if (changed) {
			++view.version;
			if (has)
				ogDiag("ui: inventory categories=%d masks=%u,%u,%u,%u,%u,%u,%u,%u,%u names=[%s|%s|%s|%s|%s|%s|%s|%s|%s]",
				       n, view.categoryMask[0], view.categoryMask[1], view.categoryMask[2], view.categoryMask[3],
				       view.categoryMask[4], view.categoryMask[5], view.categoryMask[6], view.categoryMask[7],
				       view.categoryMask[8], view.categoryNames[0], view.categoryNames[1], view.categoryNames[2],
				       view.categoryNames[3], view.categoryNames[4], view.categoryNames[5], view.categoryNames[6],
				       view.categoryNames[7], view.categoryNames[8]);
		}
	}

	void fillDiary(GameScript& script) {
		const QuestLog& ql = script.questLog();
		u32 order[g3::InventoryView::DIARY_TOPICS];
		u32 n = 0;
		for (u32 pass = 0; pass < 2; ++pass) {
			for (u32 idx = ql.questCount(); idx-- > 0 && n < g3::InventoryView::DIARY_TOPICS;) {
				const QuestLog::Quest& q = ql.quest(idx);
				const bool note = q.section == QuestLog::Section::Note;
				if ((pass == 1) != note) continue;
				order[n++] = idx;
			}
		}
		view.topicCount = 0;
		view.entryCount = 0;
		for (u32 i = 0; i < n; ++i) {
			const QuestLog::Quest& q = ql.quest(order[i]);
			g3::InventoryView::Topic& t = view.topics[view.topicCount++];
			copyText(q.name, t.name, sizeof(t.name));
			t.status = u8(q.status);
			t.section = u8(q.section);
			t.fresh = false;
			t.first = u16(view.entryCount);
			t.count = 0;
			for (size_t e = q.entry.size(); e-- > 0 && view.entryCount < g3::InventoryView::DIARY_ENTRIES;) {
				copyText(q.entry[e], view.entries[view.entryCount], sizeof(view.entries[0]));
				++view.entryCount;
				++t.count;
			}
		}
		auto& vm = script.getVm();
		const auto* kap = vm.find_symbol_by_name("Kapitel");
		view.chapterNumber = (kap && kap->type() == zenkit::DaedalusDataType::INT) ? kap->get_int() : 0;
	}

	void fillChestView(Gothic& g, Npc& hero) {
		g3::InventoryView::Chest& c = view.chest;
		c = g3::InventoryView::Chest();
		GameScript& script = g.world()->script();
		if (trading && trader) {
			c.open = true;
			c.trade = true;
			const auto* gsym = script.goldId();
			const size_t moneyId = gsym ? gsym->index() : size_t(-1);
			c.gold = i32(hero.inventory().goldCount());
			c.traderGold = i32(trader->inventory().goldCount());
			std::string cur = textOf(script.currencyName());
			if (cur.empty() && moneyId != size_t(-1)) {
				if (Item* money = trader->getItem(moneyId)) itemName(*money, c.currency, sizeof(c.currency));
			} else {
				copyText(cur, c.currency, sizeof(c.currency));
			}
			copyText(trader->displayName(), c.name, sizeof(c.name));
			auto it = trader->inventory().iterator(Inventory::T_Trade);
			for (; it.isValid() && c.count < g3::InventoryView::CHEST_MAX; ++it) {
				const size_t sym = it->clsId();
				bool seen = false;
				for (u32 k = 0; k < c.count; ++k) if (c.items[k].symbol == u32(sym)) { seen = true; break; }
				if (seen) continue;
				g3::ItemEntry& e = c.items[c.count];
				fillEntry(e, hero, sym, i32(it.count()), *it.operator->(), false, false);
				if (e.symbol == u32(sym)) {
					e.price = it->cost();
					++c.count;
				}
			}
			sortEntries(c.items, c.count);
			// Prices for the pack are decorated below.
			return;
		}
		if (lockInter) {
			c.lock = true;
			c.open = true;
			c.length = u8(std::min(lockTurnCount(lockCombo.empty() ? lockInter->pickLockCode().data() : lockCombo.c_str()), 16));
			c.progress = u8(lockProgress & 0xFF);
			i32 picks = lockPicks;
			if (GameScript* sc = &script) {
				const u32 pid = sc->lockPickId();
				if (pid != kNone) picks = i32(hero.inventory().itemCount(pid));
			}
			c.picks = u8(std::min(picks, i32(99)));
			std::snprintf(c.text, sizeof(c.text), "%s", lockNews);
			std::string nm = textOf(lockInter->displayName());
			std::snprintf(c.name, sizeof(c.name), "%s", nm.c_str());
			return;
		}
		if (chestKind == CK_Container && chestInter) {
			c.open = true;
			const std::string nm0 = textOf(chestInter->displayName());
			std::string nm = nm0.empty() ? textOf(chestInter->focusName()) : nm0;
			std::snprintf(c.name, sizeof(c.name), "%s", nm.c_str());
			Inventory& inv = chestInter->inventory();
			auto it = inv.iterator(Inventory::T_Inventory);
			for (; it.isValid() && c.count < g3::InventoryView::CHEST_MAX; ++it) {
				const size_t sym = it->clsId();
				bool seen = false;
				for (u32 k = 0; k < c.count; ++k) if (c.items[k].symbol == u32(sym)) { seen = true; break; }
				if (seen) continue;
				const i32 cnt = i32(inv.itemCount(sym));
				if (cnt <= 0) continue;
				g3::ItemEntry& e = c.items[c.count];
				fillEntry(e, hero, sym, cnt, *it.operator->(), false, false);
				if (e.symbol == u32(sym)) ++c.count;
			}
			sortEntries(c.items, c.count);
			return;
		}
		if (chestKind == CK_Corpse && chestNpc) {
			c.open = true;
			copyText(chestNpc->displayName(), c.name, sizeof(c.name));
			fillEntriesFiltered(chestNpc->inventory(), Inventory::T_Ransack, hero, c.items, c.count, g3::InventoryView::CHEST_MAX);
			sortEntries(c.items, c.count);
		}
	}

	u32 computeStamp(Gothic& g, Npc* hero, GameScript* script) {
		u32 h = 0x9E3779B9u;
		if (!hero || !script) return h;
		h = mix(h, u32(hero->attribute(ATR_HITPOINTS)));
		h = mix(h, u32(hero->attribute(ATR_HITPOINTSMAX)));
		h = mix(h, u32(hero->attribute(ATR_MANA)));
		h = mix(h, u32(hero->attribute(ATR_MANAMAX)));
		h = mix(h, u32(hero->attribute(ATR_STRENGTH)));
		h = mix(h, u32(hero->attribute(ATR_DEXTERITY)));
		h = mix(h, u32(hero->weaponState()));
		h = mix(h, u32(hero->level()) ^ (u32(hero->experience()) << 7) ^ (u32(hero->learningPoints()) << 13));
		for (int i = 0; i < 4; ++i) h = mix(h, u32(hero->protection(static_cast<Protection>(i == 0 ? PROT_EDGE : i == 1 ? PROT_POINT : i == 2 ? PROT_FIRE : PROT_MAGIC))));
		for (int t = 0; t < 16; ++t) {
			h = mix(h, u32(hero->talentSkill(static_cast<Talent>(t))));
			h = mix(h, u32(hero->talentValue(static_cast<Talent>(t))));
		}
		h = mix(h, u32(hero->isUsingTorch() ? 1 : 0));
		const Inventory& inv = hero->inventory();
		for (auto it = inv.iterator(Inventory::T_Inventory); it.isValid(); ++it) {
			h = mix(h, u32(it->clsId()));
			h = mix(h, u32(it.count()));
			h = mix(h, u32(it.isEquipped() ? 1 : 0));
		}
		if (const Item* aw = hero->inventory().activeWeapon()) h = mix(h, u32(aw->clsId()));
		for (int q = 0; q < kQuickSlots; ++q) h = mix(h, quick[q]);
		h = mix(h, talkSerial);
		h = mix(h, msgSerial);
		h = mix(h, u32(messageTime > 0.0f ? 1 : 0));
		h = mix(h, chestSerial);
		h = mix(h, u32(chestKind));
		h = mix(h, u32(lockInter ? 1 : 0) ^ (lockProgress << 1) ^ (u32(lockPicks) << 9));
		h = mix(h, lockSerial);
		h = mix(h, docSerial);
		h = mix(h, u32(docActive ? 1 : 0) ^ (docPage << 1) ^ (u32(docPages.size()) << 8) ^ (docMap ? 1u << 20 : 0u));
		h = mix(h, u32(trading ? 1 : 0));
		const QuestLog& ql = script->questLog();
		h = mix(h, u32(ql.questCount()));
		for (size_t i = 0; i < ql.questCount(); ++i) {
			const QuestLog::Quest& q = ql.quest(i);
			h = mix(h, u32(q.status));
			h = mix(h, u32(q.section));
			h = mix(h, u32(q.entry.size()));
		}
		// skill globals (crafts/hunting)
		ensureSkillCache(*script);
		for (int i = 0; i < kSkillVarCount; ++i) {
			const auto* sym = skillSyms[i];
			if (sym && sym->type() == zenkit::DaedalusDataType::INT) h = mix(h, u32(sym->get_int() != 0 ? 1 : 0));
		}
		return h;
	}

	void rebuildTalkView() {
		g3::TalkView& t = view.talk;
		const bool active = (dlgState != DlgState::Idle) || trading;
		const bool wait = isDialogActive() && dlgHaveToWaitOutput();
		const bool choosing = dlgState == DlgState::Active && !trading && dlgCurTime == 0 && !wait && !dlgChoices.empty();
		const bool saying = dlgCurTime > 0 && !dlgText.empty();
		t.active = active;
		t.choosing = choosing;
		t.saying = saying;
		t.trading = trading;
		t.heroSays = saying && dlgCurIsPl;
		t.partner[0] = 0;
		t.speaker[0] = 0;
		t.line[0] = 0;
		t.count = 0;
		if (dlgOther) copyText(dlgOther->displayName(), t.partner, sizeof(t.partner));
		if (dlgCurIsPl && dlgPl) copyText(dlgPl->displayName(), t.speaker, sizeof(t.speaker));
		else if (dlgSpeaker != nullptr) copyText(dlgSpeaker->displayName(), t.speaker, sizeof(t.speaker));
		else if (dlgOther) copyText(dlgOther->displayName(), t.speaker, sizeof(t.speaker));
		if (saying) std::snprintf(t.line, sizeof(t.line), "%s", dlgText.c_str());
		if (choosing) {
			const u32 n = std::min<u32>(u32(dlgChoices.size()), g3::TALK_ITEMS);
			t.count = n;
			for (u32 i = 0; i < n; ++i) copyText(dlgChoices[i].title, t.items[i], sizeof(t.items[i]));
		}
		t.version = talkSerial;
		lastTalkSerial = talkSerial;
	}

	void rebuildView(Gothic& g) {
		g3::InventoryView& v = view;
		Npc* hero = g.player();
		World* w = g.world();
		GameScript* script = w ? &w->script() : nullptr;
		const u32 stamp = computeStamp(g, hero, script);
		const bool talkChanged = lastTalkSerial != talkSerial;
		// Only the diary displays the clock. A minute tick must not rebuild
		// the inventory or repaint the bottom screen during normal play.
		if (panel.page() == g3::InventoryPanel::PAGE_DIARY && g.gameSession()) {
			const gtime t = g.gameSession()->time();
			const float hour = float(t.hour()) + float(t.minute()) / 60.0f;
			if (v.day != i32(t.day()) || v.timeOfDay != hour) {
				v.day = i32(t.day());
				v.timeOfDay = hour;
				++v.version;
			}
		}
		if (stamp == lastStamp && talkChanged == false && v.present == (hero != nullptr)) return;
		lastStamp = stamp;
		if (!hero || !w || !script) {
			v.present = false;
			v.count = 0;
			v.topicCount = 0;
			v.entryCount = 0;
			v.chest.count = 0;
			v.talk = g3::TalkView();
			++v.version;
			return;
		}
		v.present = true;
		v.hp = hero->attribute(ATR_HITPOINTS);
		v.hpMax = hero->attribute(ATR_HITPOINTSMAX);
		v.mana = hero->attribute(ATR_MANA);
		v.manaMax = hero->attribute(ATR_MANAMAX);
		v.combat = false;
		v.busy = false;
		v.busyShare = 0.0f;
		v.busyText[0] = 0;
		v.ore = 0;
		v.message[0] = 0;
		fillCategories(*script);
		// carried items
		fillInventoryFrom(*hero, true, v.items, v.count, g3::INVENTORY_MAX, false);
		sortEntries(v.items, v.count);
		// gold/special items
		const size_t moneyId = script->goldId() ? script->goldId()->index() : size_t(-1);
		for (u32 i = 0; i < v.count; ++i) {
			g3::ItemEntry& e = v.items[i];
			if (e.symbol == moneyId) {
				e.flags |= g3::ITEMF_NOSELL;
				v.ore += e.count;
			}
		}
		// quick slots
		for (int q = 0; q < kQuickSlots; ++q) {
			const u32 sym = quick[q];
			v.quick[q] = sym;
			v.quickIcon[q] = g3::ICON_BAG;
			v.quickTint[q] = 0xB4B4B4FFu;
			v.quickName[q][0] = 0;
			v.quickPicture[q] = -1;
			v.quickCount[q] = 0;
			if (sym == kNone) continue;
			for (u32 i = 0; i < v.count; ++i) {
				if (v.items[i].symbol == sym) {
					const g3::ItemEntry& e = v.items[i];
					v.quickCount[q] = e.count;
					v.quickIcon[q] = e.icon;
					v.quickTint[q] = e.tint;
					v.quickPicture[q] = e.picture;
					std::snprintf(v.quickName[q], sizeof(v.quickName[q]), "%s", e.name);
					break;
				}
			}
		}
		// equipment slots
		const Item* eq[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
		eq[g3::EQUIP_ARMOR] = hero->currentArmor();
		eq[g3::EQUIP_MELEE] = hero->currentMeleeWeapon();
		eq[g3::EQUIP_RANGED] = hero->currentRangedWeapon();
		for (auto it = hero->inventory().iterator(Inventory::T_Inventory); it.isValid(); ++it) {
			if (!it.isEquipped()) continue;
			const size_t sym = it->clsId();
			const u8 k = kindOfItem(*it.operator->());
			if (k == g3::IK_AMULET && !eq[g3::EQUIP_AMULET]) eq[g3::EQUIP_AMULET] = it.operator->();
			else if (k == g3::IK_RING) {
				if (!eq[g3::EQUIP_RING1]) eq[g3::EQUIP_RING1] = it.operator->();
				else if (!eq[g3::EQUIP_RING2]) eq[g3::EQUIP_RING2] = it.operator->();
			}
			(void)sym;
		}
		for (int k = 0; k < g3::EQUIP_SLOTS; ++k) {
			v.equip[k] = kNone;
			v.equipIcon[k] = g3::ICON_BAG;
			v.equipTint[k] = 0xB4B4B4FFu;
			if (!eq[k]) continue;
			const u32 sym = u32(eq[k]->clsId());
			v.equip[k] = sym;
			for (u32 i = 0; i < v.count; ++i)
				if (v.items[i].symbol == sym) {
					v.equipIcon[k] = v.items[i].icon;
					v.equipTint[k] = v.items[i].tint;
					break;
				}
		}
		// trade pack prices
		if (trading && trader) {
			for (u32 i = 0; i < v.count; ++i) {
				g3::ItemEntry& e = v.items[i];
				if (Item* it = hero->getItem(e.symbol)) e.price = it->sellCost();
				if (e.symbol == moneyId) e.flags |= g3::ITEMF_NOSELL;
			}
		} else {
			for (u32 i = 0; i < v.count; ++i) { v.items[i].price = 0; v.items[i].flags &= u8(~g3::ITEMF_NOSELL); if (v.items[i].symbol == moneyId) v.items[i].flags |= g3::ITEMF_NOSELL; }
		}
		fillChestView(g, *hero);
		fillSheet(*hero, *script);
		fillDiary(*script);
		// document state
		v.doc.open = docActive;
		v.doc.map = docMap;
		v.doc.page = docPage;
		v.doc.pages = u32(docPages.size());
		// messages
		std::snprintf(v.message, sizeof(v.message), "%s", messageTime > 0.0f ? message : "");
		v.messageTime = messageTime;
		// talk
		rebuildTalkView();
		++v.version;
	}

	// ---- dialogue pipe logic ----
	bool isDialogActive() const { return (dlgState != DlgState::Idle) || dlgCurTime > 0; }
	bool isTradingActive() const { return trading; }

	bool dlgHaveToWaitOutput() const {
		if (dlgPl && dlgPl->haveOutput()) return true;
		if (dlgOther && dlgOther->haveOutput()) return true;
		for (Npc* g : dlgGuests)
			if (g != nullptr && g->haveOutput()) return true;
		return false;
	}

	bool dlgWaitTrialogFinish() const {
		if (!gothic || gothic->world() == nullptr) return false;
		return gothic->world()->script().dmaTrialogFinishPending();
	}

	void dlgOnStart(Npc& pl, Npc& ot) {
		const bool includeImp = dlgState == DlgState::PreStart;
		dlgChoices = ot.dialogChoices(pl, dlgExcept, includeImp);
		dlgState = DlgState::Active;
		dlgDepth = 0;
		dlgCurIsPl = true;
		bumpTalk();
		if (!dlgChoices.empty() && dlgChoices[0].title.empty()) {
			GameScript::DlgChoice e = dlgChoices[0];
			dlgOnEntry(e);
		}
	}

	void dlgOnDoneText() {
		if (!gothic || !dlgPl || !dlgOther) return;
		dlgChoices = gothic->updateDialog(dlgSelected, *dlgPl, *dlgOther);
		bumpTalk();
		if (dlgChoices.empty()) {
			if (dlgDepth > 0) dlgOnStart(*dlgPl, *dlgOther);
			else if (!dlgWaitTrialogFinish()) dlgCloseAll();
		}
	}

	void dlgOnEntry(const GameScript::DlgChoice& e) {
		if (!dlgPl || !dlgOther || !gothic) return;
		if (gothic->world())
			gothic->world()->script().dmaDialogChoice(nullptr, false, -1);
		dlgSelected = e;
		dlgDepth = 1;
		dlgTrade = e.isTrade;
		dlgExcept.push_back(u32(e.scriptFn));
		gothic->dialogExec(e, *dlgPl, *dlgOther);
		dlgOnDoneText();
		bumpTalk();
	}

	void dlgCloseAll() {
		Npc* prevPl = dlgPl;
		Npc* prevNpc = dlgOther;
		if (prevPl && gothic && gothic->world()) {
			GameScript& script = gothic->world()->script();
			script.dmaDialogChoice(nullptr, false, -1);
			script.dmaDialogUpdate(nullptr, nullptr, {}, false, -1);
		}
		for (Npc* guest : dlgGuests) {
			if (guest != nullptr) {
				if (gothic && gothic->world() != nullptr && guest->haveOutputPipe(&pipe))
					guest->setOutputPipe(gothic->world()->script().openAiOuput());
				guest->stopDlgAnim();
			}
		}
		dlgGuests.clear();
		dlgSpeaker = nullptr;
		dlgCurIsPl = false;
		dlgPl = nullptr;
		dlgOther = nullptr;
		dlgDepth = 0;
		dlgTrade = false;
		stopDlgVoice();
		dlgCurTime = 0;
		dlgText.clear();
		dlgChoices.clear();
		dlgState = DlgState::Idle;
		if (trading) {
			trading = false;
			trader = nullptr;
			chestKind = CK_None;
			if (panel.page() == g3::InventoryPanel::PAGE_CHEST) panel.openPage(g3::InventoryPanel::PAGE_PLAY);
		}
		if (prevPl != nullptr && prevPl == prevNpc) {
			if (prevPl->interactive() != nullptr) prevPl->setInteraction(nullptr);
		}
		if (prevPl) prevPl->stopDlgAnim();
		if (prevNpc && prevNpc != prevPl) prevNpc->stopDlgAnim();
		if (panel.page() == g3::InventoryPanel::PAGE_DIALOG) panel.openPage(g3::InventoryPanel::PAGE_PLAY);
		bumpTalk();
	}

	void dlgTick(Gothic& g, uint32_t dt) {
		(void)g;
		if (dlgPl && gothic && gothic->world()) {
			GameScript& script = gothic->world()->script();
			const bool active = dlgState == DlgState::Active && !trading && dlgCurTime == 0 &&
			                    !dlgHaveToWaitOutput() && !dlgChoices.empty();
			int sel = -1;
			if (active)
				sel = std::clamp(panel.talkCursor(), 0, int(dlgChoices.size()) - 1);
			const GameScript::DlgChoice* entry = (active && sel >= 0 && size_t(sel) < dlgChoices.size())
			                                     ? &dlgChoices[size_t(sel)] : nullptr;
			script.dmaDialogChoice(entry, entry != nullptr && entry->isSubChoice, sel);
			script.dmaDialogUpdate(dlgOther, dlgPl, dlgChoices, entry != nullptr, sel);
		}
		if (dlgState == DlgState::PreStart && dlgPl && dlgOther) {
			dlgExcept.clear();
			dlgTrade = false;
			dlgOnStart(*dlgPl, *dlgOther);
			return;
		}
		if (dlgCurTime > 0) {
			if (dt >= dlgCurTime) {
				dlgCurTime = 0;
				bumpTalk();
			} else {
				dlgCurTime -= dt;
			}
		}
		if (dlgCurTime == 0) {
			if (dlgTrade && !dlgHaveToWaitOutput()) {
				dlgStartTrade();
			} else if (dlgChoices.empty() && dlgState != DlgState::Idle && !dlgHaveToWaitOutput() &&
			           !dlgWaitTrialogFinish()) {
				dlgCloseAll();
			}
		}
		const bool wait = isDialogActive() && dlgHaveToWaitOutput();
		if (wait != lastWaitOutput) {
			lastWaitOutput = wait;
			bumpTalk();
		}
	}

	void dlgStartTrade() {
		dlgTrade = false;
		if (!dlgPl || !dlgOther) return;
		trading = true;
		trader = dlgOther;
		chestKind = CK_Trade;
		chestInter = nullptr;
		chestNpc = nullptr;
		panel.openPage(g3::InventoryPanel::PAGE_CHEST);
		panel.setSide(0);
		if (gothic && gothic->world())
			gothic->world()->script().dmaTradeBegin();
		bumpChest();
		bumpTalk();
	}

	bool dlgOutput(Npc& npc, std::string_view msg) {
		const bool guest = std::find(dlgGuests.begin(), dlgGuests.end(), &npc) != dlgGuests.end();
		if (&npc != dlgPl && &npc != dlgOther && !guest) return true;
		if (dlgCurTime > 0) return false;
		GameSession* game = gothic ? gothic->gameSession() : nullptr;
		if (!game) return false;
		dlgSpeaker = &npc;
		dlgCurIsPl = (&npc == dlgPl);
		if (dlgPl && dlgPl != &npc) dlgPl->stopDlgAnim();
		if (dlgOther && dlgOther != &npc) dlgOther->stopDlgAnim();
		for (Npc* g : dlgGuests)
			if (g != nullptr && g != &npc) g->stopDlgAnim();
		const std::string_view raw = game->messageByName(msg);
		dlgText = textOf(raw);
		u32 chars = 0;
		for (const char* p = dlgText.c_str(); *p;) {
			u32 c = g3::utf8Next(p);
			(void)c;
			++chars;
		}
		u64 dur = u64(chars) * 55u;
		if (dur < 1200) dur = 1200;
		if (dur > 9000) dur = 9000;
		stopDlgVoice();
		if (World* w = gothic ? gothic->world() : nullptr) {
			auto sound = game->messageSound(msg, true);
			if (sound && !sound->isEmpty()) {
				const u64 voiceMs = sound->timeLength();
				if (voiceMs > 0) dur = voiceMs;
				ogDiag("runtime.dialog voice key=%.*s ms=%u", int(msg.size()), msg.data(), unsigned(voiceMs));
				dlgVoice = w->addDlgSound(*sound, npc.mapHeadBone(), WorldSound::talkRange);
			} else {
				ogDiag("runtime.dialog voice missing key=%.*s", int(msg.size()), msg.data());
			}
		}
		dlgCurTime = dur;
		if (gothic && gothic->world()) {
			subtitleName = dlgCurIsPl ? std::string{} : std::string(npc.displayName());
			subtitleColor = dlgCurIsPl ? 0xFFFFFFFFu : 0xFFFFFF1Au;
			subtitleBottom = false;
			gothic->world()->script().dmaDialogMessage(subtitleName, subtitleColor, subtitleBottom, dlgCurIsPl);
		}
		ogDiag("dialog: output npc=%d key=%.*s duration=%u", int(npc.handle().id),
		       int(msg.size()), msg.data(), unsigned(dur));
		npc.setAiOutputBarrier(dur, false);
		npc.startFaceAnim("VISEME", 1, dur);
		bumpTalk();
		return true;
	}

	bool dlgPrintScr(Npc& npc, int time, std::string_view msg, int x, int y) {
		(void)npc; (void)time;
		if (dlgCurTime > 0) return false;
#ifdef G3DS_RG52
		printScreen(msg,x,y,time);
#else
		(void)x; (void)y;
		std::string t = textOf(msg);
		std::snprintf(toast, sizeof(toast), "%s", t.c_str());
		toastTime = 3.0f;
#endif
		return true;
	}

	bool dlgClosePipe() {
		if (dlgCurTime > 0) return false;
		if (dlgPl && gothic && gothic->world() &&
		    gothic->world()->script().dmaTrialogFinishPending())
			return false;
		dlgChoices.clear();
		dlgCloseAll();
		dlgState = DlgState::Idle;
		return true;
	}

	void dlgSkip() {
		if (dlgCurTime > 0) {
			ogDiag("runtime.dialog skip player=%d remaining=%u", int(dlgCurIsPl), unsigned(dlgCurTime));
			if (dlgPl) dlgPl->setAiOutputBarrier(0, false);
			if (dlgOther) dlgOther->setAiOutputBarrier(0, false);
			for (Npc* guest : dlgGuests)
				if (guest != nullptr) guest->setAiOutputBarrier(0, false);
			if (dlgSpeaker != nullptr && dlgSpeaker != dlgPl && dlgSpeaker != dlgOther)
				dlgSpeaker->setAiOutputBarrier(0, false);
			// All hands stop gesturing when a phrase is skipped, as in the original.
			if (dlgPl) dlgPl->stopDlgAnim();
			if (dlgOther) dlgOther->stopDlgAnim();
			for (Npc* guest : dlgGuests)
				if (guest != nullptr) guest->stopDlgAnim();
			stopDlgVoice();
			dlgCurTime = 1;
		}
	}

	bool sameTextCI(const char* a, const char* b) {
		if (!a || !b || !*a || !*b) return false;
		for (; *a && *b; ++a, ++b) {
			unsigned char x = static_cast<unsigned char>(*a), y = static_cast<unsigned char>(*b);
			if (x >= 'a' && x <= 'z') x = static_cast<unsigned char>(x - 'a' + 'A');
			if (y >= 'a' && y <= 'z') y = static_cast<unsigned char>(y - 'a' + 'A');
			if (x != y) return false;
		}
		return *a == *b;
	}

	void dlgBack() {
		if (trading) {
			closeTrade();
			return;
		}
		if (dlgState == DlgState::Active && dlgCurTime == 0 && !dlgHaveToWaitOutput() && !dlgChoices.empty()) {
			auto words = [&](const char* name, char* out, size_t sz) {
				out[0] = 0;
				if (!gothic || !gothic->world()) return;
				auto& vm = gothic->world()->script().getVm();
				const auto* sym = vm.find_symbol_by_name(name);
				if (sym && sym->type() == zenkit::DaedalusDataType::STRING && sym->count() > 0)
					copyText(sym->get_string(0), out, sz);
			};
			char back[64], endw[64];
			words("DIALOG_BACK", back, sizeof(back));
			words("DIALOG_ENDE", endw, sizeof(endw));
			int pick = -1;
			for (int pass = 0; pass < 2 && pick < 0; ++pass) {
				const char* want = pass == 0 ? back : endw;
				if (!want[0]) continue;
				for (size_t i = 0; i < dlgChoices.size(); ++i) {
					char item[96];
					copyText(dlgChoices[i].title, item, sizeof(item));
					if (sameTextCI(item, want)) { pick = int(i); break; }
				}
			}
			if (pick < 0) pick = int(dlgChoices.size()) - 1;
			if (pick >= 0) dlgSelect(size_t(pick));
			return;
		}
		dlgSkip();
	}

	void dlgSelect(size_t idx) {
		if (dlgState != DlgState::Active || trading || dlgCurTime > 0 || dlgHaveToWaitOutput()) return;
		if (idx >= dlgChoices.size()) return;
		GameScript::DlgChoice e = dlgChoices[idx];
		dlgOnEntry(e);
	}

	// ---- containers / trade ----
	void resetChestState() {
		chestKind = CK_None;
		chestInter = nullptr;
		chestNpc = nullptr;
		lockInter = nullptr;
		lockCombo.clear();
		lockProgress = 0;
		lockPicks = 0;
		lockNews[0] = 0;
		trader = nullptr;
		bumpChest();
	}

	void startContainer(Interactive* it) {
		Npc* pl = gothic ? gothic->player() : nullptr;
		if (!pl || !it) return;
		const bool need = it->needToLockpick(*pl);
		if (!pl->setInteraction(it)) return;
		if (need && !it->isCracked()) {
			lockInter = it;
			lockProgress = 0;
			lockNews[0] = 0;
			GameScript& script = gothic->world()->script();
			{
				const std::string_view raw = it->pickLockCode();
				int len = int(script.dmaPickLockLength(*it, raw.size()));
				if (len < 0) len = 0;
				if (len > int(raw.size())) len = int(raw.size());
				lockCombo.assign(raw.data(), size_t(len));
			}
			const u32 pid = script.lockPickId();
			lockPicks = pid != kNone ? i32(pl->inventory().itemCount(pid)) : 0;
			trading = false;
			chestKind = CK_None;
			chestInter = nullptr;
			chestNpc = nullptr;
			panel.openPage(g3::InventoryPanel::PAGE_LOCK);
			++lockSerial;
			bumpChest();
			return;
		}
		lockInter = nullptr;
		lockNews[0] = 0;
		trading = false;
		chestKind = CK_Container;
		chestInter = it;
		chestNpc = nullptr;
		panel.openPage(g3::InventoryPanel::PAGE_CHEST);
		panel.setSide(0);
		bumpChest();
	}

	void startCorpse(Npc* other) {
		if (!other) return;
		GameScript* script = (gothic && gothic->world()) ? &gothic->world()->script() : nullptr;
		if (script != nullptr && !script->dmaCanOpenDead(*other))
			return;
		bool any = false;
		for (auto it = other->inventory().iterator(Inventory::T_Ransack); it.isValid(); ++it) { any = true; break; }
		if (!any) {
			if (gothic && gothic->world()) gothic->world()->script().printNothingToGet();
			return;
		}
		lockInter = nullptr;
		trading = false;
		chestKind = CK_Corpse;
		chestNpc = other;
		chestInter = nullptr;
		panel.openPage(g3::InventoryPanel::PAGE_CHEST);
		panel.setSide(0);
		bumpChest();
	}

	void closeChest() {
		Npc* pl = gothic ? gothic->player() : nullptr;
		if (chestInter && pl && pl->interactive() == chestInter) pl->setInteraction(nullptr);
		resetChestState();
		trading = false;
		if (panel.page() == g3::InventoryPanel::PAGE_CHEST || panel.page() == g3::InventoryPanel::PAGE_LOCK)
			panel.openPage(g3::InventoryPanel::PAGE_PLAY);
	}

	void cancelLock(bool detach) {
		Npc* pl = gothic ? gothic->player() : nullptr;
		if (detach && lockInter && pl && pl->interactive() == lockInter) pl->setInteraction(nullptr);
		lockInter = nullptr;
		lockProgress = 0;
		lockNews[0] = 0;
		++lockSerial;
		bumpChest();
		if (panel.page() == g3::InventoryPanel::PAGE_LOCK) panel.openPage(g3::InventoryPanel::PAGE_PLAY);
	}

	void lockPick(int slot) {
		Npc* pl = gothic ? gothic->player() : nullptr;
		if (!pl || !lockInter || !gothic || !gothic->world()) return;
		GameScript& script = gothic->world()->script();
		const char* combo = lockCombo.empty() ? lockInter->pickLockCode().data() : lockCombo.c_str();
		const char want = lockTurnAt(combo, lockProgress);
		const bool right = slot != 0;
		const u32 pid = script.lockPickId();
		if (want && ((want == 'R') == right)) {
			++lockProgress;
			if (lockTurnAt(combo, lockProgress) == 0) {
				script.invokePickLock(*pl, 1, 1);
				lockInter->setAsCracked(true);
				Interactive* inter = lockInter;
				lockInter = nullptr;
				lockProgress = 0;
				lockNews[0] = 0;
				setMessage(g3::tr("Замок открыт"), false);
				if (inter->isContainer()) {
					trading = false;
					chestKind = CK_Container;
					chestInter = inter;
					chestNpc = nullptr;
					panel.openPage(g3::InventoryPanel::PAGE_CHEST);
					panel.setSide(0);
				} else {
					if (pl->interactive() == inter) pl->setInteraction(nullptr);
					panel.openPage(g3::InventoryPanel::PAGE_PLAY);
				}
			} else {
				script.invokePickLock(*pl, 1, 0);
				lockNews[0] = 0;
			}
		} else {
			lockProgress = 0;
			const bool g2 = gothic->version().game == 2;
			const int  dex = g2 ? pl->attribute(ATR_DEXTERITY) : (100 - pl->talentValue(TALENT_PICKLOCK));
			const uint32_t limit = g2 ? uint32_t(script.dmaLockPickBreakLimit(100)) : 100u;
			const int  roll = int(script.rand(limit));
			const bool broke = dex <= roll;
			if (broke) {
				script.invokePickLock(*pl, 0, 1);
				pl->delItem(pid, 1);
				lockPicks = pid != kNone ? i32(pl->inventory().itemCount(pid)) : 0;
				if (lockPicks <= 0) {
					setMessage(g3::tr("Отмычка сломалась. Отмычек больше нет"), true);
					cancelLock(true);
					return;
				}
				std::snprintf(lockNews, sizeof(lockNews), "%s", g3::tr("Отмычка сломалась"));
			} else {
				script.invokePickLock(*pl, 0, 0);
				std::snprintf(lockNews, sizeof(lockNews), "%s", g3::tr("Щелчок - отмычка цела, но замок не поддался"));
			}
		}
		++lockSerial;
		bumpChest();
	}

	void chestMove(size_t symbol, i32 amount, bool toChest) {
		Npc* pl = gothic ? gothic->player() : nullptr;
		if (!pl || amount <= 0) return;
		Item* item = nullptr;
		if (toChest) item = pl->getItem(symbol);
		else if (chestKind == CK_Container && chestInter) item = chestInter->inventory().getItem(symbol);
		else if (chestKind == CK_Corpse && chestNpc) item = chestNpc->getItem(symbol);
		if (!item) return;
		char name[48];
		itemName(*item, name, sizeof(name));
		if (chestKind == CK_Corpse) {
			if (toChest) {
				setMessage(g3::tr("Тело ничего не примет"), true);
				return;
			}
			i32 avail = 0;
			for (auto it = chestNpc->inventory().iterator(Inventory::T_Ransack); it.isValid(); ++it)
				if (it->clsId() == symbol) avail += i32(it.count());
			i32 n = std::min(amount, avail);
			if (n <= 0) return;
			pl->addItem(symbol, *chestNpc, size_t(n));
			setMessageFmt(n > 1 ? g3::tr("Взято: %s ×%d") : g3::tr("Взято: %s"), name, int(n));
			bumpChest();
			return;
		}
		if (chestKind != CK_Container || !chestInter) return;
		if (!toChest) {
			const i32 avail = i32(chestInter->inventory().itemCount(symbol));
			const i32 n = std::min(amount, avail);
			if (n <= 0) return;
			pl->addItem(symbol, *chestInter, size_t(n));
			if (n > 1) setMessageFmt(g3::tr("Взято: %s ×%d"), name, int(n));
			else setMessageFmt(g3::tr("Взято: %s"), name);
		} else {
			const i32 have = i32(pl->inventory().itemCount(symbol));
			const i32 n = std::min(amount, have);
			if (n <= 0) return;
			pl->moveItem(symbol, *chestInter, size_t(n));
			if (n > 1) setMessageFmt(g3::tr("Положено: %s ×%d"), name, int(n));
			else setMessageFmt(g3::tr("Положено: %s"), name);
		}
		bumpChest();
	}

	void chestTakeAll() {
		Npc* pl = gothic ? gothic->player() : nullptr;
		if (!pl) return;
		if (chestKind == CK_Container && chestInter) {
			for (int guard = 0; guard < 64; ++guard) {
				auto it = chestInter->inventory().iterator(Inventory::T_Inventory);
				if (!it.isValid()) break;
				const size_t sym = it->clsId();
				const i32 cnt = i32(chestInter->inventory().itemCount(sym));
				if (cnt <= 0) break;
				chestMove(sym, cnt, false);
			}
		} else if (chestKind == CK_Corpse && chestNpc) {
			for (int guard = 0; guard < 64; ++guard) {
				auto it = chestNpc->inventory().iterator(Inventory::T_Ransack);
				if (!it.isValid()) break;
				const size_t sym = it->clsId();
				i32 cnt = 0;
				for (auto jt = chestNpc->inventory().iterator(Inventory::T_Ransack); jt.isValid(); ++jt)
					if (jt->clsId() == sym) cnt += i32(jt.count());
				if (cnt <= 0) break;
				chestMove(sym, cnt, false);
			}
		}
		bumpChest();
	}

	void closeTrade() {
		if (!trading) return;
		if (gothic && gothic->world())
			gothic->world()->script().dmaTradeEnd();
		trading = false;
		trader = nullptr;
		chestKind = CK_None;
		bumpChest();
		bumpTalk();
		if (isDialogActive()) panel.openPage(g3::InventoryPanel::PAGE_DIALOG);
		else panel.openPage(g3::InventoryPanel::PAGE_PLAY);
	}

	void tradeMove(size_t symbol, i32 amount, bool sell) {
		Npc* pl = gothic ? gothic->player() : nullptr;
		if (!pl || !trader || !gothic || !gothic->world() || amount <= 0) return;
		GameScript& script = gothic->world()->script();
		const auto* gsym = script.goldId();
		const size_t money = gsym ? gsym->index() : size_t(-1);
		if (money == size_t(-1) || symbol == money) {
			setMessage(g3::tr("Нельзя торговать деньгами"), true);
			return;
		}
		Item* it = sell ? pl->getItem(symbol) : trader->getItem(symbol);
		if (!it) return;
		char name[48];
		itemName(*it, name, sizeof(name));
		if (!sell) {
			if (it->isEquipped()) return;
			const i32 avail = i32(it->count());
			const i32 price = it->cost();
			const i32 purse = i32(pl->inventory().itemCount(money));
			i32 n = std::min(amount, avail);
			if (price > 0) n = std::min(n, purse / price);
			if (n <= 0) {
				setMessage(g3::tr("Не хватает денег"), true);
				return;
			}
			pl->addItem(symbol, *trader, size_t(n));
			if (price > 0) {
				pl->delItem(money, uint32_t(price * n));
				trader->addItem(money, size_t(price * n));
			}
			if (n > 1) setMessageFmt(g3::tr("Куплено: %s ×%d (-%d)"), name, int(n), int(price * n));
			else setMessageFmt(g3::tr("Куплено: %s (-%d)"), name, int(price));
		} else {
			if (script.dmaSellItem(*pl, *it)) {
				std::string msg(script.messageByName("T_CANNOTTAKE"));
				if (msg.empty()) msg = "Нельзя взять этот предмет";
				setMessage(msg.c_str(), true);
				return;
			}
			const i32 have = i32(pl->inventory().itemCount(symbol));
			const i32 eq = i32(it->equipCount());
			const i32 sellable = have - eq;
			i32 n = std::min(amount, sellable);
			if (n <= 0) {
				setMessageFmt(g3::tr("Нельзя снять надетое: %s"), name);
				return;
			}
			const i32 price = it->sellCost();
			const i32 purse = i32(trader->inventory().itemCount(money));
			if (price > 0) n = std::min(n, purse / price);
			if (n <= 0) {
				setMessage(g3::tr("У торговца нет денег"), true);
				return;
			}
			trader->addItem(symbol, *pl, size_t(n));
			if (price > 0) {
				trader->delItem(money, uint32_t(price * n));
				pl->addItem(money, size_t(price * n));
			}
			if (n > 1) setMessageFmt(g3::tr("Продано: %s ×%d (+%d)"), name, int(n), int(price * n));
			else setMessageFmt(g3::tr("Продано: %s (+%d)"), name, int(price));
		}
		bumpChest();
	}

	// ---- item actions ----
	void useItemAction(u32 symbol) {
		Npc* pl = gothic ? gothic->player() : nullptr;
		if (!pl) return;
		Item* item = pl->getItem(symbol);
		if (!item) {
			setMessage(g3::tr("Этого нет"), true);
			return;
		}
		const u8 kind = kindOfItem(*item);
		const bool equipped = item->isEquipped();
		const bool inHand = pl->inventory().activeWeapon() == item;
		char name[48];
		itemName(*item, name, sizeof(name));
		switch (kind) {
		case g3::IK_MELEE:
		case g3::IK_RANGED:
		case g3::IK_RUNE:
		case g3::IK_SCROLL:
			if (equipped && inHand) {
				if (kind == g3::IK_MELEE || kind == g3::IK_RANGED) pl->closeWeapon(false);
				else pl->endCastSpell(true);
				bumpChest();
				return;
			}
			if (!equipped) pl->useItem(symbol, Item::NSLOT, false);
			if (pl->weaponState() != WeaponState::NoWeapon && pl->weaponState() != WeaponState::Fist) {
				pl->closeWeapon(false);
			} else if (kind == g3::IK_MELEE) {
				pl->drawWeaponMelee();
			} else if (kind == g3::IK_RANGED) {
				pl->drawWeaponBow();
			} else {
				pl->drawSpell(item->spellId());
			}
			break;
		case g3::IK_ARMOR:
		case g3::IK_AMULET:
		case g3::IK_RING:
			if (equipped) {
				pl->unequipItem(symbol);
				setMessageFmt(g3::tr("Снято: %s"), name);
			} else {
				pl->useItem(symbol, Item::NSLOT, false);
				setMessageFmt(g3::tr("Надето: %s"), name);
			}
			break;
		case g3::IK_AMMO:
			setMessage(g3::tr("Стрелы берутся с луком"), true);
			return;
		default:
			pl->useItem(symbol, Item::NSLOT, false);
			break;
		}
		bumpChest();
	}

	void quickUse(int slot) {
		if (slot < 0 || slot >= kQuickSlots) return;
		const u32 sym = quick[slot];
		if (sym == kNone) {
			setMessage(g3::tr("Слот пуст"), true);
			return;
		}
		useItemAction(sym);
	}

	void dropItemAction(u32 symbol, i32 amount) {
		Npc* pl = gothic ? gothic->player() : nullptr;
		if (!pl || !gothic || !gothic->world()) return;
		Item* item = pl->getItem(symbol);
		if (!item) return;
		if (amount <= 0) amount = 1;
		const i32 before = i32(pl->inventory().itemCount(symbol));
		if (before <= 0) return;
		const i32 n = std::min(amount, before);
		char name[48];
		itemName(*item, name, sizeof(name));
		pl->dropItem(symbol, size_t(n));
		const i32 after = i32(pl->inventory().itemCount(symbol));
		if (after < before) {
			ogDiag("archolos hook: EV_DROPVOB dropped symbol=%u count=%d", unsigned(symbol), int(before - after));
			if (n > 1) setMessageFmt(g3::tr("Выброшено: %s ×%d"), name, int(n));
			else setMessageFmt(g3::tr("Выброшено: %s"), name);
		} else {
			setMessage(g3::tr("Сейчас нельзя"), true);
		}
		bumpChest();
	}

	// ---- documents ----
	void docClose() {
		if (!docActive) return;
		docActive = false;
		DocumentMenu::setDocumentShown(false);
		docPage = 0;
		docPages.clear();
		docMap = false;
		docShowPlayer = false;
		docWx = docWy = docWw = docWh = 0.0f;
		docImage.clear();
		g3::freeUiPicture(docPic);
		++docSerial;
		if (panel.page() == g3::InventoryPanel::PAGE_DOC) panel.openPage(g3::InventoryPanel::PAGE_PLAY);
	}

	void docCommand(const g3::PanelCommand& c) {
		if (c.type == g3::PANEL_DOC_CLOSE) {
			docClose();
			return;
		}
		if (c.type == g3::PANEL_DOC_PAGE && docActive) {
			if (c.slot == 0) {
				if (docPage > 0) --docPage;
			} else {
				if (docPage + 1 < docPages.size()) ++docPage;
				else { docClose(); return; }
			}
			++docSerial;
		}
	}

	// ---- panel commands ----
	void handleCommand(Gothic& g, const g3::PanelCommand& c) {
		if (c.type == g3::PANEL_NONE) return;
		switch (c.type) {
		case g3::PANEL_USE: useItemAction(c.symbol); break;
		case g3::PANEL_DROP: dropItemAction(c.symbol, c.amount); break;
		case g3::PANEL_USE_SLOT: quickUse(c.slot); break;
		case g3::PANEL_ASSIGN:
			if (c.slot < kQuickSlots) {
				for (int q = 0; q < kQuickSlots; ++q) if (quick[q] == c.symbol) quick[q] = kNone;
				quick[c.slot] = c.symbol;
				Item* it = g.player() ? g.player()->getItem(c.symbol) : nullptr;
				if (it) {
					char name[48];
					itemName(*it, name, sizeof(name));
					setMessageFmt(g3::tr("Слот %d: %s"), (int(c.slot) + 1) % 10, name);
				}
			}
			break;
		case g3::PANEL_CLEAR_SLOT:
			if (c.slot < kQuickSlots) quick[c.slot] = kNone;
			break;
		case g3::PANEL_CHEST_MOVE:
			if (trading) tradeMove(c.symbol, c.amount, c.slot != 0);
			else chestMove(c.symbol, c.amount, c.slot != 0);
			break;
		case g3::PANEL_CHEST_ALL: chestTakeAll(); break;
		case g3::PANEL_CHEST_CLOSE:
			if (trading) closeTrade();
			else closeChest();
			break;
		case g3::PANEL_LOCK_PICK: lockPick(c.slot); break;
		case g3::PANEL_LOCK_CANCEL: cancelLock(true); break;
		case g3::PANEL_TALK_CHOOSE: dlgSelect(c.slot); break;
		case g3::PANEL_TALK_SKIP: dlgSkip(); break;
		case g3::PANEL_TALK_LEAVE: dlgBack(); break;
		case g3::PANEL_DOC_PAGE:
		case g3::PANEL_DOC_CLOSE: docCommand(c); break;
		default: break;
		}
	}

	void syncPages(Gothic& g) {
		if (panel.page() == g3::InventoryPanel::PAGE_INVENTORY && g.world() != nullptr &&
		    g.world()->script().dmaTakeInventoryClose())
			panel.openPage(g3::InventoryPanel::PAGE_PLAY);
		if (Npc* player = g.player()) {
			if (player->isDown()) {
				if (lockInter) cancelLock(true);
				if (chestKind == CK_Container || chestKind == CK_Corpse) closeChest();
			}
		}
		if (docActive) {
			if (panel.page() != g3::InventoryPanel::PAGE_DOC) panel.openPage(g3::InventoryPanel::PAGE_DOC);
			return;
		}
		if (panel.page() == g3::InventoryPanel::PAGE_DOC) {
			panel.openPage(g3::InventoryPanel::PAGE_PLAY);
		}
		if (isDialogActive() || trading) {
			if (trading) {
				if (panel.page() != g3::InventoryPanel::PAGE_CHEST) {
					panel.openPage(g3::InventoryPanel::PAGE_CHEST);
					panel.setSide(0);
				}
			} else if (panel.page() == g3::InventoryPanel::PAGE_PLAY || panel.page() == g3::InventoryPanel::PAGE_CHEST) {
				panel.openPage(g3::InventoryPanel::PAGE_DIALOG);
			}
			return;
		}
		if (panel.page() == g3::InventoryPanel::PAGE_DIALOG) panel.openPage(g3::InventoryPanel::PAGE_PLAY);
		if (chestKind == CK_None && !trading && !lockInter &&
		    (panel.page() == g3::InventoryPanel::PAGE_CHEST || panel.page() == g3::InventoryPanel::PAGE_LOCK)) {
			panel.openPage(g3::InventoryPanel::PAGE_PLAY);
		}
	}

	// DirectMemory::logSection owns the script topic list for each unlocked
	// journal section. The status hooks belong to the character page only.
	void handleDiaryTransition(Gothic& g, u32 oldPage, u32 newPage) {
		if (oldPage == newPage) return;
		GameScript* script = g.world() != nullptr ? &g.world()->script() : nullptr;
		if (script == nullptr) return;
		if (oldPage == g3::InventoryPanel::PAGE_DIARY && newPage != g3::InventoryPanel::PAGE_DIARY) {
			dmaDiarySection = 0;
			dmaDiaryCard = 0;
			dmaDiaryPage = 0;
			for (auto& section:dmaLogCache) section={};
		}
		if (newPage == g3::InventoryPanel::PAGE_DIARY && oldPage != g3::InventoryPanel::PAGE_DIARY) {
			refreshDmaLog(*script);
		}
		if (oldPage == g3::InventoryPanel::PAGE_CHARACTER && newPage != g3::InventoryPanel::PAGE_CHARACTER)
			script->dmaStatusScreen(false);
		if (newPage == g3::InventoryPanel::PAGE_CHARACTER && oldPage != g3::InventoryPanel::PAGE_CHARACTER) {
			menuTexts.clear();
			script->dmaStatusScreen(true);
			storeMenuTexts(*script);
		}
		if (newPage == g3::InventoryPanel::PAGE_INVENTORY && oldPage != g3::InventoryPanel::PAGE_INVENTORY) {
			if (auto* pl = g.player()) script->dmaInventoryOpen(*pl);
		}
		if (newPage == g3::InventoryPanel::PAGE_INVENTORY || newPage == g3::InventoryPanel::PAGE_CHEST) {
			if (oldPage != newPage) {
				fillCategories(*script);
				if (view.hasCategories) {
					// Android syncScriptCategory: opening the pack keeps the
					// script's current category, containers/trade start at all.
					if (newPage == g3::InventoryPanel::PAGE_CHEST) script->setInventoryScriptCategory(0);
					const int sc = script->inventoryScriptCategory();
					const int cat = std::clamp(sc < 0 ? 0 : sc, 0, int(view.categoryCount) - 1);
					panel.setCategory(u32(cat), view);
					catSyncedTab = panel.tabIndex();
					ogDiag("ui: inventory category=%u script=%d count=%u", panel.tabIndex(), sc, unsigned(view.categoryCount));
				}
			}
		}
	}

	void trackPage(Gothic& g) {
		const u32 page = panel.page();
		if (page != lastUiPage) {
			handleDiaryTransition(g, lastUiPage, page);
			lastUiPage = page;
		}
	}

	// ---- Archolos 2.0 credits / subtitles ----
	bool creditsAssetExists(g3::og::CreditsScreen sc) const {
		if (!pakOpen) return false;
		return pak.find(g3::og::creditsScreenAsset(sc)) != nullptr;
	}

	void freeCreditsMedia() {
		g3::freeUiPicture(creditsBg);
		creditsBgName.clear();
		creditsBgTried = false;
		for (CreditsTex& t : creditsTex) g3::freeUiPicture(t.pic);
		creditsTex.clear();
	}

	void clearCreditsState() {
		freeCreditsMedia();
		creditsDoc = g3::og::StxtDocument();
		creditsLayout = CreditsLayout();
		creditsLayoutReady = false;
		creditsScroll = 0.0;
		creditsPaused = false;
		creditsEndTimer = 0.0;
	}

	void closeCreditsAll(bool userExit) {
		creditsActive = false;
		creditsQueue.clear();
		if (userExit) g3::og::clearCreditsRequests();
		clearCreditsState();
	}

	bool beginCreditsScreen(g3::og::CreditsScreen sc) {
		if (!creditsAssetExists(sc)) return false;
		const char* asset = g3::og::creditsScreenAsset(sc);
		const g3::PakEntry* e = pak.find(asset);
		if (e == nullptr) return false;
		void* blob = pak.readAlloc(*e);
		if (blob == nullptr) return false;
		std::string raw(static_cast<const char*>(blob), size_t(e->size));
		std::free(blob);
		clearCreditsState();
		creditsDoc = g3::og::parseStxt(raw);
		creditsScreen = sc;
		creditsActive = true;
		return true;
	}

	void finishCredits(bool userExit) {
		if (userExit) {
			closeCreditsAll(true);
			return;
		}
		while (!creditsQueue.empty()) {
			const g3::og::CreditsScreen next = creditsQueue.front();
			creditsQueue.erase(creditsQueue.begin());
			if (beginCreditsScreen(next)) return;
		}
		creditsActive = false;
		clearCreditsState();
	}

	void drainCreditRequests() {
		g3::og::CreditsScreen sc;
		while (g3::og::takeCreditsRequest(sc)) {
			if (!creditsAssetExists(sc)) continue;
			if (!creditsActive) {
				if (!beginCreditsScreen(sc)) continue;
			} else {
				creditsQueue.push_back(sc);
			}
		}
	}

	bool openCreditsInternal(std::string_view screen) {
		g3::og::CreditsScreen sc;
		if (!g3::og::mapCreditsScreen(screen, sc)) return false;
		if (!creditsAssetExists(sc)) return false;
		creditsQueue.clear();
		return beginCreditsScreen(sc);
	}

	bool openStartCreditsInternal() {
		std::vector<g3::og::CreditsScreen> seq;
		if (creditsAssetExists(g3::og::CreditsScreen::Motd)) seq.push_back(g3::og::CreditsScreen::Motd);
		if (creditsAssetExists(g3::og::CreditsScreen::Base)) seq.push_back(g3::og::CreditsScreen::Base);
		if (seq.empty()) return false;
		creditsQueue.clear();
		for (size_t i = 1; i < seq.size(); ++i) creditsQueue.push_back(seq[i]);
		return beginCreditsScreen(seq.front());
	}

	bool subtitleSettingsEnabled() const {
		return g3::og::parseSubTitlesSetting(Gothic::settingsGetS("GAME", "subTitles"));
	}

	void startVideoOverlayInternal(std::string_view name) {
		stopVideoOverlayInternal();
		videoOverlayActive = true;
		videoOverlayName = std::string(name);
		videoTimeMs = 0.0;
		videoCueIndex = -1;
		videoSubtitleText.clear();
		if (pakOpen) {
			const std::string asset = g3::og::subtitleAssetForVideo(name);
			if (!asset.empty()) {
				const g3::PakEntry* e = pak.find(asset.c_str());
				if (e != nullptr) {
					if (void* blob = pak.readAlloc(*e)) {
						videoCues = g3::og::parseSrt(
						    std::string_view(static_cast<const char*>(blob), size_t(e->size)));
						std::free(blob);
					}
				}
			}
		}
		updateVideoOverlayInternal(0, 0.0, false);
	}

	void stopVideoOverlayInternal() {
		videoOverlayActive = false;
		videoOverlayName.clear();
		videoCues.clear();
		videoTimeMs = 0.0;
		videoCueIndex = -1;
		videoSubtitleText.clear();
	}

	void updateVideoOverlayInternal(uint32_t dtMs, double timeMs, bool externalTime) {
		if (!videoOverlayActive) return;
		if (externalTime) videoTimeMs = timeMs;
		else videoTimeMs += double(dtMs);
		if (!subtitleSettingsEnabled()) {
			videoSubtitleText.clear();
			videoCueIndex = -1;
			return;
		}
		if (videoCues.empty()) {
			videoSubtitleText.clear();
			videoCueIndex = -1;
			return;
		}
		const g3::og::SubtitleCue* cue =
		    g3::og::findSubtitleCue(videoCues, int64_t(videoTimeMs));
		if (cue == nullptr) {
			videoSubtitleText.clear();
			videoCueIndex = -1;
			return;
		}
		const int idx = int(cue - videoCues.data());
		if (idx == videoCueIndex && !videoSubtitleText.empty()) return;
		videoCueIndex = idx;
		zenkit::DaedalusVm* vm = nullptr;
		if (gothic) {
			GameSession* sess = gothic->gameSession();
			GameScript* script = sess != nullptr ? sess->script() : nullptr;
			if (script) vm = &script->getVm();
		}
		const std::string resolved = g3::og::resolveVmSubtitleTokens(vm, cue->text);
		videoSubtitleText = textOf(resolved);
	}

	uint32_t videoSubtitleDurationMsInternal() const {
		int64_t end = 0;
		for (const g3::og::SubtitleCue& cue : videoCues)
			if (cue.endMs > end) end = cue.endMs;
		return end > 0 ? uint32_t(end) : 0u;
	}

	void ensureCreditsLayout(g3::Ui& ui) {
		if (creditsLayoutReady) return;
		buildCreditsLayout(creditsDoc, ui, pakOpen ? &pak : nullptr, creditsLayout);
		creditsLayoutReady = true;
	}

	g3::UiPicture* getCreditsTexture(std::string_view name) {
		const std::string key(name);
		for (CreditsTex& t : creditsTex) {
			if (t.name == key) return &t.pic;
		}
		if (creditsTex.size() >= 4) {
			g3::freeUiPicture(creditsTex.front().pic);
			creditsTex.erase(creditsTex.begin());
		}
		CreditsTex entry;
		entry.name = key;
		entry.tried = true;
		if (pakOpen && !key.empty())
			loadPakTexPicture(&pak, key, entry.pic);
		creditsTex.push_back(std::move(entry));
		return &creditsTex.back().pic;
	}

	void updateCreditsBackground(std::string_view name) {
		const std::string key(name);
		if (creditsBgTried && creditsBgName == key) return;
		g3::freeUiPicture(creditsBg);
		creditsBgName = key;
		creditsBgTried = true;
		if (pakOpen && !key.empty() && !asciiEqualCI(key, "clear"))
			loadPakTexPicture(&pak, key, creditsBg);
	}

	void drawSubtitlesOverlay(g3::Ui& ui) {
		const int W = 400, H = 240;
		if (!videoOverlayActive || videoSubtitleText.empty()) return;
		if (!subtitleSettingsEnabled()) return;
		std::vector<std::string> lines;
		wrapCreditsText(ui, videoSubtitleText, W - 28, g3::ui::TEXT, lines);
		if (lines.empty()) return;
		if (lines.size() > 4) lines.resize(4);
		const int lh = g3::Ui::lineHeight(g3::ui::TEXT);
		const int total = int(lines.size()) * lh;
		const int y0 = H - 8 - total;
		ui.rect(6, y0 - 4, W - 6, H - 3, 0x000000C8u);
		ui.frame(6, y0 - 4, W - 6, H - 3, 0x000000FFu);
		for (size_t i = 0; i < lines.size(); ++i)
			ui.text(W / 2, y0 + int(i) * lh, lines[i].c_str(), g3::ui::WHITE,
			        g3::ui::TEXT, g3::ui::CENTER);
	}

	void drawCredits(g3::Ui& ui, Gothic& g) {
		(void)g;
		const int W = 400, H = 240;
		ensureCreditsLayout(ui);
		ui.rect(0, 0, W, H, 0x050608FFu);

		std::string bgWant;
		const int scroll = int(creditsScroll);
		for (const CreditsRow& row : creditsLayout.rows) {
			if (row.kind != CreditsRow::Background) continue;
			if (row.y > scroll + H / 2) break;
			const std::string_view name = layoutString(creditsLayout, row.off, 0);
			if (asciiEqualCI(name, "clear"))
				bgWant.clear();
			else
				bgWant = std::string(name);
		}
		updateCreditsBackground(bgWant);
		if (creditsBg.loaded()) {
			g3::drawUiPicture(ui, creditsBg, 0, 0, W, H);
			ui.rect(0, 0, W, H, 0x00000060u);
		}

		for (const CreditsRow& row : creditsLayout.rows) {
			if (row.y + row.h < scroll || row.y > scroll + H) continue;
			const int sy = row.y - scroll;
			switch (row.kind) {
			case CreditsRow::Text: {
				for (uint32_t k = 0; k < row.segCount; ++k) {
					const CreditsSegment& seg = creditsLayout.segments[row.firstSeg + k];
					if (seg.off >= creditsLayout.storage.size()) continue;
					const char* txt = creditsLayout.storage.c_str() + seg.off;
					ui.text(seg.x, sy, txt, seg.color, seg.size, seg.align);
				}
				break;
			}
			case CreditsRow::Image: {
				const std::string_view name = layoutString(creditsLayout, row.off, 0);
				g3::UiPicture* pic = getCreditsTexture(name);
				if (pic != nullptr && pic->loaded()) {
					const int maxH = std::min<int>(row.h, 48);
					const int maxW = 280;
					float sc = std::min(float(maxW) / float(pic->width), float(maxH) / float(pic->height));
					if (sc <= 0.0f) sc = 1.0f;
					const int dw = std::max(1, int(float(pic->width) * sc));
					const int dh = std::max(1, int(float(pic->height) * sc));
					const int x0 = (W - dw) / 2;
					const int y0 = sy + (row.h - dh) / 2;
					g3::drawUiPicture(ui, *pic, x0, y0, x0 + dw, y0 + dh);
				}
				break;
			}
			default:
				break;
			}
		}

		if (creditsLayout.rows.empty()) {
			ui.text(W / 2, H / 2 - 8, "CREDITS", g3::ui::GREY, g3::ui::TITLE, g3::ui::CENTER);
		}

		// Scroll bar and control hints.
		if (creditsLayout.totalHeight > 0) {
			const int sh = std::max(12, H * H / std::max(H, creditsLayout.totalHeight));
			const int sy = int((double(std::max(0, creditsLayout.totalHeight - H)) > 0.0)
			                       ? double(scroll) * double(H - sh) /
			                             double(std::max(1, creditsLayout.totalHeight - H))
			                       : 0.0);
			ui.rect(W - 4, 0, W - 1, H, 0x00000080u);
			ui.rect(W - 4, sy, W - 1, sy + sh, 0xE8C77AC0u);
		}
		ui.rect(0, H - 15, W, H, 0x000000B8u);
#ifdef G3DS_RG52
		const char* hint = "Y: ускорение    A: пауза    B: выход";
#else
		const char* hint = g3::tr("R: ускорение  A/вниз: далее  X: пауза  B: выход");
#endif
		ui.text(W / 2, H - 15, hint, 0xD2C5A2FFu, g3::ui::TEXT, g3::ui::CENTER, false);
		if (creditsPaused)
			ui.text(8, 6, g3::tr("Пауза"), g3::ui::GOLD, g3::ui::TEXT, g3::ui::LEFT);
	}

#ifdef G3DS_RG52
#include "../../../platform/rg52/gamepad_ui.inc"
#endif
	void preTick(Gothic& g, uint32_t dtMs, float dtSec, const OpenGothicPanelInput& in, bool& capture,
	             uint32_t heldButtons) {
		drainCreditRequests();
		if (creditsActive) {
			capture = true;
			if (in.back) {
				finishCredits(true);
				capture = true;
				return;
			}
			if (in.select || in.assign) creditsPaused = !creditsPaused;
			const double dt = double(dtMs) / 1000.0;
			if (in.confirm) creditsScroll += 170.0;
			if (in.down) creditsScroll += 24.0;
			if (in.up) creditsScroll = std::max(0.0, creditsScroll - 24.0);
			const bool fast = (heldButtons & OGButton_Right) != 0 || in.nextTab;
			if (!creditsPaused) creditsScroll += dt * (fast ? 6.0 : 1.0) * 48.0;
			if (creditsLayoutReady && creditsLayout.totalHeight > 0) {
				const double maxScroll = double(creditsLayout.totalHeight);
				if (creditsScroll >= maxScroll) {
					creditsScroll = maxScroll;
					if (!creditsPaused && !in.confirm && !in.down) {
						creditsEndTimer += dt;
						if (creditsEndTimer >= 1.2) {
							finishCredits(false);
							capture = creditsActive;
						}
					} else {
						creditsEndTimer = 0.0;
					}
				} else {
					creditsEndTimer = 0.0;
				}
			}
			return;
		}

		const bool wasOpen = panel.open() || isDialogActive() || docActive || trading || lockInter != nullptr || chestKind != CK_None;
		dlgTick(g, dtMs);
		syncPages(g);
		if (lastStamp == 0xFFFFFFFFu || !view.present || lastTalkSerial != talkSerial) rebuildView(g);

		g3::PanelInput pin;
		pin.touching = in.touching;
		pin.x = in.touchX;
		pin.y = in.touchY;
		pin.up = in.up;
		pin.down = in.down;
		pin.left = in.left;
		pin.right = in.right;
		pin.confirm = in.confirm;
		pin.back = in.back || (in.select && panel.page() != g3::InventoryPanel::PAGE_PLAY);
		pin.assign = in.assign;
		pin.prevTab = in.prevTab;
		pin.nextTab = in.nextTab;
		pin.drop = in.drop;
		pin.dropAll = in.dropAll;

#ifdef G3DS_RG52
		if (padInput(g, in, pin)) {
			capture = true;
			trackPage(g);
			return;
		}
#endif
		if (in.select && panel.page() == g3::InventoryPanel::PAGE_PLAY && !isDialogActive() && !docActive) {
			GameSession* sess = g.gameSession();
			GameScript* script = sess != nullptr ? sess->script() : nullptr;
			if (script == nullptr || script->dmaCanOpenInventory())
				panel.openPage(g3::InventoryPanel::PAGE_INVENTORY);
		}

		const g3::PanelCommand cmd = panel.update(pin, view, dtSec);
		if (cmd.type != g3::PANEL_NONE) {
			handleCommand(g, cmd);
		}
		if (view.hasCategories && g.world() != nullptr &&
		    (panel.page() == g3::InventoryPanel::PAGE_INVENTORY || panel.page() == g3::InventoryPanel::PAGE_CHEST) &&
		    !trading) {
			GameScript& sc = g.world()->script();
			const u32 tab = panel.tabIndex();
			if (tab != catSyncedTab) {
				sc.setInventoryScriptCategory(int(tab));
				const int actual = sc.inventoryScriptCategory();
				const u32 actualTab = actual < 0 ? 0 : std::min<u32>(u32(actual), u32(view.categoryCount - 1));
				if (actualTab != panel.tabIndex()) panel.setCategory(actualTab, view);
				catSyncedTab = panel.tabIndex();
				ogDiag("ui: inventory category=%u script=%d", panel.tabIndex(), sc.inventoryScriptCategory());
			} else {
				const int actual = sc.inventoryScriptCategory();
				if (actual >= 0 && u32(actual) < view.categoryCount && u32(actual) != tab) {
					panel.setCategory(u32(actual), view);
					catSyncedTab = panel.tabIndex();
					ogDiag("ui: inventory category synced=%u script=%d", panel.tabIndex(), actual);
				}
			}
		}
		syncPages(g);
		trackPage(g);
		capture = wasOpen || panel.open() || isDialogActive() || docActive || trading || lockInter != nullptr || chestKind != CK_None;
	}

	void postTick(Gothic& g, uint32_t dtMs, float dtSec) {
		(void)dtMs;
		if (creditsActive || videoOverlayActive) return;
		if (messageTime > 0.0f) {
			messageTime -= dtSec;
			if (messageTime <= 0.0f) {
				messageTime = 0.0f;
				view.messageTime = 0.0f;
				++view.version;
			} else {
				view.messageTime = messageTime;
			}
		}
#ifdef G3DS_RG52
		for (auto& line:screenLines) line.seconds-=dtSec;
		std::erase_if(screenLines,[](const ScreenLine& line){ return line.seconds<=0; });
#endif
		if (toastTime > 0.0f) {
			toastTime -= dtSec;
			if (toastTime < 0.0f) toastTime = 0.0f;
		}
		if (chapterActive) {
			chapterTime -= dtSec;
			if (chapterTime <= 0.0f) {
				chapterActive = false;
				g3::freeUiPicture(chapterPic);
			}
		}
		const bool wait = isDialogActive() && dlgHaveToWaitOutput();
		if (wait != lastWaitOutput) {
			lastWaitOutput = wait;
			bumpTalk();
		}
		syncPages(g);
		trackPage(g);
		rebuildView(g);
	}

	bool applyDialogCamera(Camera& camera) const {
		if (!isDialogActive() || !dlgPl || !dlgOther) return false;
		if (gothic != nullptr && gothic->world() != nullptr &&
		    gothic->world()->script().dmaDialogCameraOff()) return false;
		Npc* partner = dlgOther;
		if (dlgSpeaker != nullptr && dlgSpeaker != dlgPl && dlgSpeaker != dlgOther &&
		    std::find(dlgGuests.begin(), dlgGuests.end(), dlgSpeaker) != dlgGuests.end())
			partner = dlgSpeaker;
		Tempest::Vec3 p0 = dlgPl->cameraBone();
		Tempest::Vec3 p1 = partner->cameraBone();
		camera.setTarget((p0 + p1) * 0.5f + Tempest::Vec3(0, 50, 0));
		if (dlgPl == partner) return true;
		p0 -= p1;
		const float l = p0.length();
		const float a = dlgCurIsPl ? partner->rotation() - 45.0f : dlgPl->rotation() + 45.0f;
		camera.setDialogDistance(l);
		camera.setSpin(Tempest::PointF(0.0f, a));
		return true;
	}

	// ---- top overlay ----
	void drawTop(g3::Ui& ui, Gothic& g) {
		const int W = 400, H = 240;
		if (creditsActive) {
			drawCredits(ui, g);
			return;
		}
		if (videoOverlayActive) {
			drawSubtitlesOverlay(ui);
			return;
		}
		Camera* cam = g.camera();
		const auto projectToTop = [&](const Tempest::Vec3& pos, int& x, int& y) -> bool {
			if (cam == nullptr) return false;
			Tempest::Matrix4x4 vp = cam->viewProj();
			Tempest::Vec4 p {pos.x, pos.y, pos.z, 1.0f};
			vp.project(p);
			if (p.w <= 0.001f) return false;
			const float nx = p.x / p.w, ny = p.y / p.w;
			x = int((nx * 0.5f + 0.5f) * float(W));
			y = int((ny * 0.5f + 0.5f) * float(H));
			return x > -50 && x < W + 50 && y > -50 && y < H + 50;
		};
		Npc* hero = g.player();
		GameSession* sess = g.gameSession();
		GameScript* script = sess != nullptr ? sess->script() : nullptr;
		syncItemInfoHooks();
		const bool items = view.present && (panel.inspecting() > 0.0f || panel.assigning());
		const bool character = view.present && hero != nullptr;
		const int lhTop = g3::Ui::lineHeight(g3::ui::TEXT);
		// ---- the top-screen HUD (as in the Legacy renderer) ----
#ifdef G3DS_RG52
		const bool dmaStatusHidden = script != nullptr &&
		    (script->dmaCutsceneStatusHidden() || !script->dmaPlayerStatusShown());
		if (character && !panel.open() && !isDialogActive() && !quickOpen && view.hpMax > 0 &&
		    (!dmaStatusHidden || script->dmaAlwaysShowHpBar())) {
			hudBar(ui, barBack, barHealth, 10, H - 22, 110, float(view.hp) / view.hpMax, 0xC8463CFFu);
			if (script != nullptr) {
				const int over = script->dmaOverheal();
				if (over > 0) {
					const float maxHp = float(g3::max(1, view.hpMax));
					const float from = g3::max(0.0f, 1.0f - float(over) / maxHp);
					const float to = g3::min(1.0f, float(view.hp) / maxHp);
					if (to > from) {
						const int x0 = 10 + 6 + int(98.0f * from);
						const int x1 = 10 + 6 + int(98.0f * to);
						ui.rect(x0, H - 19, x1, H - 10, 0xE87D32BFu);
					}
				}
			}
		}
		if (character && !panel.open() && !isDialogActive() && !quickOpen && !dmaStatusHidden) {
#else
		if (character) {
#endif
			const bool showManaBar = script == nullptr || !script->hasDma()
			                         ? hero->weaponState() == WeaponState::Mage
			                         : script->dmaCanShowManaBar();
			if (!items && view.manaMax > 0 && showManaBar) {
				hudBar(ui, barBack, barMana, W - 120, H - 22, 110, float(view.mana) / float(view.manaMax), 0x4678E0FFu);
			}
			const Npc* target = hudTarget;
			if (target != nullptr && target != hero && !target->isDown() && !view.talk.active && !isDialogActive() &&
			    (script == nullptr || script->dmaShowFocusBar(const_cast<Npc&>(*target)))) {
				char name[64];
				copyText(target->displayName(), name, sizeof(name));
				const bool hostile = hero->isEnemy(*target);
				if (name[0]) {
					u32 nameColor = hudLocked ? g3::ui::GOLD : g3::ui::WHITE;
					if (script != nullptr) script->dmaFocusNameColor(nameColor);
					ui.text(W / 2, 4, name, nameColor, g3::ui::TEXT, g3::ui::CENTER);
				}
				const g3::i32 thp = target->attribute(ATR_HITPOINTS);
				const g3::i32 tmax = target->attribute(ATR_HITPOINTSMAX);
				const bool armed = hero->weaponState() != WeaponState::NoWeapon;
				if (tmax > 0 && (armed || thp < tmax))
					hudBar(ui, barBack, barHealth, W / 2 - 60, 4 + lhTop, 120, float(thp) / float(tmax),
					       hostile ? g3::ui::RED : 0xA0A0A0FFu, hostile ? 0xFFFFFFFFu : 0xA8A8A8FFu);
				if (hudLocked) {
					int x = 0, y = 0;
					const Tempest::Vec3 p = target->position() + Tempest::Vec3(0.0f, target->isMonster() ? 130.0f : 205.0f, 0.0f);
					if (projectToTop(p, x, y)) ui.text(x, y - lhTop, "\xE2\x96\xBC", g3::ui::GOLD, g3::ui::TEXT, g3::ui::CENTER);
				}
			}
			// The thing or person in focus, with the button that acts on it.
			if (hudFocus && !items && !panel.open() && !isDialogActive() &&
			    (!hudFocus.npc || script == nullptr || script->dmaShowFocusBar(*hudFocus.npc))) {
				char line[128] = "";
				if (hudFocus.npc) {
					char nm[64];
					copyText(hudFocus.npc->displayName(), nm, sizeof(nm));
					if (hudFocus.npc->isDown())
						std::snprintf(line, sizeof(line), g3::tr("Обыскать: %s"), nm);
					else if (hudFocus.npc->isHuman())
						std::snprintf(line, sizeof(line), g3::tr("Поговорить: %s"), nm);
					// Animals and other creatures are not talkable: no "Talk" hint.
				} else if (hudFocus.item) {
					copyText(hudFocus.item->displayName(), line, sizeof(line));
				} else if (hudFocus.interactive) {
					char nm[64];
					copyText(hudFocus.interactive->displayName(), nm, sizeof(nm));
					if (hudFocus.interactive->isDoor()) {
						if (hudFocus.interactive->needToLockpick(*hero))
							std::snprintf(line, sizeof(line), "%s", g3::tr("Заперто: нужен ключ или отмычка"));
						else
							std::snprintf(line, sizeof(line), "%s", nm[0] ? nm : g3::tr("Открыть дверь"));
					} else if (hudFocus.interactive->isLadder()) {
						std::snprintf(line, sizeof(line), "%s", g3::tr("Подняться по лестнице"));
					} else {
						std::snprintf(line, sizeof(line), "%s", nm[0] ? nm : g3::tr("Использовать"));
					}
				}
				if (line[0]) {
					int x = 0, y = 0;
					if (projectToTop(hudFocus.displayPosition(), x, y)) {
						const int kw = g3::max(ui.measure("A") + 8, lhTop);
						const int w = kw + 5 + ui.measure(line) + 10;
						y = g3::clamp(y - 30, 20, H - 60);
						ui.rect(x - w / 2, y - 2, x + w / 2, y + lhTop + 1, 0x0A0C10A0u);
						ui.keyHint(x - w / 2 + 5, y, "A", line, g3::ui::WHITE, true);
					}
				}
			}
		}
		// Document sheet.
		if (docActive) {
			ui.rect(0, 0, 400, H, 0x000000A0u);
			const int x0 = 26, y0 = 20, x1 = W - 26, y1 = H - 18;
			ui.rect(x0, y0, x1, y1, 0xD9C9A0F2u);
			ui.frame(x0, y0, x1, y1, 0x5A4630FFu);
			ui.frame(x0 + 2, y0 + 2, x1 - 2, y1 - 2, 0x8A7050A0u);
			int ty = y0 + 10;
			const int tx = x0 + 14;
			const int tw = x1 - x0 - 28;
			if (docMap) {
				ui.text(W / 2, y0 + 5, g3::tr("Карта"), 0x2A2014FFu, g3::ui::TITLE, g3::ui::CENTER, false);
				const int mx0 = x0 + 14, my0 = y0 + 26, mx1 = x1 - 14, my1 = y1 - 24;
				ui.frame(mx0, my0, mx1, my1, 0x5A4630FFu);
				int px0 = mx0, py0 = my0, px1 = mx1, py1 = my1;
				if (docPic.loaded()) {
					const float sc = std::min(float(mx1 - mx0) / float(docPic.width), float(my1 - my0) / float(docPic.height));
					const int dw = std::max(1, int(float(docPic.width) * sc));
					const int dh = std::max(1, int(float(docPic.height) * sc));
					px0 = mx0 + (mx1 - mx0 - dw) / 2;
					py0 = my0 + (my1 - my0 - dh) / 2;
					px1 = px0 + dw;
					py1 = py0 + dh;
					g3::drawUiPicture(ui, docPic, px0, py0, px1, py1);
				}
				if (docShowPlayer && g.player() && docWw > 0.0f && docWh > 0.0f) {
					const Tempest::Vec3 pos = g.player()->position();
					const float wx = (pos.x - docWx) / docWw;
					const float wz = (pos.z - docWy) / docWh;
					if (wx >= 0.0f && wx <= 1.0f && wz >= 0.0f && wz <= 1.0f) {
						const int px = px0 + int(wx * float(px1 - px0));
						const int py = py0 + int(wz * float(py1 - py0));
						ui.rect(px - 4, py - 4, px + 4, py + 4, 0x000000C0u);
						ui.rect(px - 2, py - 2, px + 2, py + 2, 0xE04838FFu);
					}
				} else if (!docPages.empty() && !docPages[docPage].empty()) {
					drawWrapped(ui, tx, y0 + 26, tw, docPages[docPage].c_str(), 0x2A2014FFu, g3::ui::TEXT, 10);
				}
				char num[32];
				std::snprintf(num, sizeof(num), "%u / %u", unsigned(docPage + 1), unsigned(std::max<size_t>(docPages.size(), 1)));
				ui.text(x1 - 10, y1 - 18, num, 0x5A4630FFu, g3::ui::TEXT, g3::ui::RIGHT);
				return;
			}
			if (!docPages.empty()) {
				const u32 page = std::min<u32>(docPage, u32(docPages.size() - 1));
				drawWrapped(ui, tx, ty, tw, docPages[page].c_str(), 0x2A2014FFu, g3::ui::TEXT, 10);
			}
			char num[32];
			std::snprintf(num, sizeof(num), "%u / %u", unsigned(docPage + 1), unsigned(std::max<size_t>(docPages.size(), 1)));
			ui.text(x1 - 10, y1 - 18, num, 0x5A4630FFu, g3::ui::TEXT, g3::ui::RIGHT);
			return;
		}
#ifdef G3DS_RG52
		drawGamepad(ui);
		if (script != nullptr && script->hasDma()) drawDmaOverlay(ui, W, H);
		const int lh = g3::Ui::lineHeight(g3::ui::TEXT);
		for (const auto& line:screenLines) {
			const int x=line.x<0 ? (W-ui.measure(line.text.c_str()))/2 : W*std::min(100,line.x)/100;
			const int y=line.y<0 ? (H-lh)/2 : (H-lh)*std::min(100,line.y)/100;
			ui.text(x,y,line.text.c_str(),g3::ui::WHITE);
		}
#else
		// Diary page.
		if (panel.page() == g3::InventoryPanel::PAGE_DIARY) {
			ui.rect(0, 0, W, H, 0x0B0806FFu); // (the page keeps its 4:3 shape: dark bars at the sides)
			const int px = (W - 320) / 2;
			if (logPaper.loaded()) {
				g3::drawUiPicture(ui, logPaper, px, 0, px + 320, H);
			} else {
				ui.rect(px, 0, px + 320, H, 0x120D08FFu);
				ui.frame(px, 0, px + 320, H, 0x86683BE0u);
			}
			const int x0 = px + 25, x1 = px + 295;
			const int textTop = 19, textBottom = 206;
			int y = textTop + 4;
			char buf[96];
			if (view.chapterNumber > 0) {
				std::snprintf(buf, sizeof(buf), "%s %d", g3::tr("Глава"), int(view.chapterNumber));
				ui.text(x0, y, buf, g3::ui::GOLD);
				y += 14;
			}
			const int topic = panel.topic();
			if (topic < 0 || u32(topic) >= view.topicCount) {
				ui.text(x0, y, g3::tr("Выберите запись"), g3::ui::GREY);
			} else {
				const g3::InventoryView::Topic& t = view.topics[topic];
				ui.text(x0, y, t.name, 0xF4E8CAFFu, g3::ui::TITLE);
				y += 20;
				for (u32 k = 0; k < t.count && y < textBottom; ++k) {
					const u32 idx = u32(t.first) + k;
					if (idx >= view.entryCount) break;
					y += 4;
					const int used = drawWrapped(ui, x0, y, x1 - x0, view.entries[idx], 0xE2D8BEFFu, g3::ui::TEXT, 0);
					y += used;
				}
			}
			return;
		}
		// Dialogue subtitles.
		if (view.talk.active && view.talk.saying) {
			const int lh = g3::Ui::lineHeight(g3::ui::TEXT);
			ui.rect(10, 6, W - 10, 6 + lh * 5, 0x0E0A06C0u);
			ui.text(W / 2, 8, view.talk.speaker, view.talk.heroSays ? g3::ui::WHITE : g3::ui::GOLD, g3::ui::TEXT, g3::ui::CENTER, false);
			drawWrapped(ui, 22, 8 + lh, W - 44, view.talk.line, g3::ui::WHITE, g3::ui::TEXT, 4);
		}
		// Selected item info box and the control hints (as in the Legacy HUD).
		const bool lockPage = panel.page() == g3::InventoryPanel::PAGE_LOCK;
		const bool chestPage = panel.page() == g3::InventoryPanel::PAGE_CHEST;
		const bool chestSide = chestPage && panel.side() == 0;
		const bool itemOverlay = view.present && (panel.inspecting() > 0.0f || panel.assigning());
		const g3::ItemEntry* list = chestSide ? view.chest.items : view.items;
		const u32 listCount = chestSide ? view.chest.count : view.count;
		const u32 shown = panel.selected();
		const g3::ItemEntry* e = nullptr;
		if (!lockPage)
			for (u32 i = 0; i < listCount; ++i)
				if (list[i].symbol == shown) { e = &list[i]; break; }
		const int lh = g3::Ui::lineHeight(g3::ui::TEXT);
		const int x0 = 112, x1 = 392, y0 = 148, y1 = 222, xm = 300;
		if (itemOverlay && e && (panel.page() == g3::InventoryPanel::PAGE_INVENTORY || chestPage)) {
			ui.rect(x0, y0, xm, y1, 0x120D08C4u);
			ui.rect(xm, y0, x1, y1, 0x120D0848u);
			ui.frame(x0, y0, x1, y1, 0x86683BC0u);
			int y = y0 + 3;
			ui.text((x0 + xm) / 2, y, e->name, 0xF4E8CAFFu, g3::ui::TEXT, g3::ui::CENTER);
			y += lh + 6;
			for (int r = 0; r < e->rowCount && y + lh <= y1 - 2; ++r) {
				const g3::ItemRow& row = e->rows[r];
				const u32 col = row.warn ? g3::ui::RED : 0xE2D8BEFFu;
				ui.text(x0 + 10, y, row.label, col);
				if (row.value[0]) ui.text(xm - 8, y, row.value, col, g3::ui::TEXT, g3::ui::RIGHT);
				y += lh;
			}
			Item* selItem = selectedItem();
			const bool hasVisual = selItem != nullptr && !selItem->handle().visual.empty();
			if (!hasVisual && e->icon < g3::ICON_COUNT)
				ui.icon(xm + (x1 - xm - 64) / 2, y0 + 5, e->icon, e->tint, 4, 200);
		}
		if (itemOverlay || lockPage) {
			int x = x0 + 4;
			const int y = H - 15;
			const auto hint = [&](const char* key, const char* what, bool on) {
				x += ui.keyHint(x, y, key, what, on ? 0xE2D8BEFFu : g3::ui::DARK, on) + 10;
			};
			if (lockPage) {
				hint("L", g3::tr("Влево"), true);
				hint("R", g3::tr("Вправо"), true);
				hint("B", g3::tr("Отмена"), true);
			} else if (chestPage && view.chest.trade) {
				hint("A", chestSide ? g3::tr("Купить") : g3::tr("Продать"), e != nullptr);
				hint("X", g3::tr("Всю стопку"), e != nullptr);
				hint("L R", chestSide ? g3::tr("Рюкзак") : g3::tr("Товар"), true);
				hint("B", g3::tr("Закрыть"), true);
				char purse[96];
				std::snprintf(purse, sizeof(purse), g3::tr("%s: у вас %ld, у торговца %ld"),
				              view.chest.currency[0] ? view.chest.currency : g3::tr("Руда"),
				              static_cast<long>(view.chest.gold), static_cast<long>(view.chest.traderGold));
				if (e && e->price > 0) {
					char price[24];
					std::snprintf(price, sizeof(price), g3::tr("Цена: %ld"), static_cast<long>(e->price));
					ui.text((xm + x1) / 2, y1 - lh - 3, price,
					        chestSide && e->price > view.chest.gold ? g3::ui::RED : 0xE8D890FFu, g3::ui::TEXT, g3::ui::CENTER);
				}
				const int w = ui.measure(purse);
				if (x + w + 12 < x1 - 4) ui.text(x1 - 4, y, purse, 0xE8D890FFu, g3::ui::TEXT, g3::ui::RIGHT);
			} else if (chestPage) {
				hint("A", g3::tr("Переложить"), e != nullptr);
				hint("L R", panel.side() == 0 ? g3::tr("Рюкзак") : g3::tr("Сундук"), true);
				if (view.chest.count > 0) hint("X", g3::tr("Взять всё"), true);
				hint("B", g3::tr("Закрыть"), true);
			} else {
				const bool can = e && (e->flags & g3::ITEMF_ACTION) &&
				                 !((e->flags & g3::ITEMF_BLOCKED) && !(e->flags & g3::ITEMF_EQUIPPED));
				const char* action = !e ? "—" : e->action[0] ? e->action : "—";
				if (panel.assigning()) {
					hint("A", g3::tr("В слот"), e && (e->flags & g3::ITEMF_QUICK));
					hint("Y", g3::tr("Выбросить"), e != nullptr);
					hint("B", g3::tr("Отмена"), true);
				} else {
					hint("A", action, can);
					if (e && (e->flags & g3::ITEMF_QUICK)) hint("X", g3::tr("В слот"), true);
					hint("Y", g3::tr("Выбросить"), e != nullptr);
					hint("B", g3::tr("Закрыть"), true);
				}
			}
		}
#endif
		// Chapter card.
		if (chapterActive) {
			const float a = std::min(1.0f, chapterTime / 0.7f);
			const u32 alpha = u32(g3::clamp(a, 0.0f, 1.0f) * 255.0f);
			ui.rect(0, 0, W, H, 0x000000D0u);
			if (chapterPic.loaded()) {
				ui.picture(chapterPic.tex, chapterPic.width, chapterPic.height, u8(alpha));
				ui.text(W / 2, 22, chapterTitle.c_str(), (g3::ui::WHITE & 0xFFFFFF00u) | alpha, g3::ui::TITLE, g3::ui::CENTER);
				ui.text(W / 2, H - 22 - lh, chapterSub.c_str(), (g3::ui::WHITE & 0xFFFFFF00u) | alpha, g3::ui::TEXT, g3::ui::CENTER);
			} else {
				ui.text(W / 2, H / 2 - 24, chapterTitle.c_str(), g3::ui::GOLD, g3::ui::TITLE, g3::ui::CENTER);
				ui.text(W / 2, H / 2 + 4, chapterSub.c_str(), g3::ui::WHITE, g3::ui::TEXT, g3::ui::CENTER);
			}
		}
		// Toast.
		if (toastTime > 0.0f && toast[0]) {
			const int lh = g3::Ui::lineHeight(g3::ui::TEXT);
			const int w = ui.measure(toast) + 16;
			const int y = 108;
			ui.rect(W / 2 - w / 2, y - 2, W / 2 + w / 2, y + lh + 2, 0x000000A0u);
			ui.text(W / 2, y, toast, g3::ui::WHITE, g3::ui::TEXT, g3::ui::CENTER);
		}
	}
};

PortUi::PortUi() : impl_(new Impl()) {}
PortUi::~PortUi() { shutdown(); }

const g3::Pak* PortUi::pak() const {
	return impl_ && impl_->pakOpen ? &impl_->pak : nullptr;
}

g3::Pak* PortUi::pak() {
	return impl_ && impl_->pakOpen ? &impl_->pak : nullptr;
}

bool PortUi::init(const char* uiPakPath) {
	shutdown();
	impl_->pakOpen = false;
	impl_->skinLoaded = false;
	if (uiPakPath && *uiPakPath) {
		impl_->pakOpen = impl_->pak.open(uiPakPath);
		if (impl_->pakOpen) {
			// Optional interface font (font/ui), loaded before Ui::init().
			if (const g3::PakEntry* fe = impl_->pak.find("font/ui")) {
				if (void* data = impl_->pak.readAlloc(*fe)) {
					g3::ui::setGameFont(data, fe->size);
					std::free(data);
				}
			}
			impl_->skinLoaded = impl_->skin.load(impl_->pak);
			g3::loadUiPicture(impl_->pak, "bar_back", impl_->barBack);
			g3::loadUiPicture(impl_->pak, "bar_health", impl_->barHealth);
			g3::loadUiPicture(impl_->pak, "bar_mana", impl_->barMana);
			g3::loadUiPicture(impl_->pak, "bar_misc", impl_->barMisc);
			g3::loadUiPicture(impl_->pak, "log_paper", impl_->logPaper);
		}
	}
	ogDiag("ui: pak=%s open=%d skin=%d bars=%d/%d/%d/%d diary=%d", uiPakPath ? uiPakPath : "(null)",
	       int(impl_->pakOpen), int(impl_->skinLoaded), int(impl_->barBack.loaded()), int(impl_->barHealth.loaded()),
	       int(impl_->barMana.loaded()), int(impl_->barMisc.loaded()), int(impl_->logPaper.loaded()));
#ifdef G3DS_RG52
	impl_->panelReady = true; // input and selection only; no RGB565 canvas
#else
	impl_->panelReady = impl_->panel.init();
#endif
	impl_->panel.setPictures(&impl_->pictures);
	impl_->panel.setSkin(impl_->skinLoaded ? &impl_->skin : nullptr);
	impl_->panel.openPage(g3::InventoryPanel::PAGE_PLAY);
	impl_->lastUiPage = g3::InventoryPanel::PAGE_PLAY;
	impl_->panelShown = false;
	return impl_->panelReady;
}

void PortUi::shutdown() {
	if (!impl_) return;
	if (impl_->gothic) unbindGothic(*impl_->gothic);
	impl_->creditsActive = false;
	impl_->creditsQueue.clear();
	impl_->clearCreditsState();
	impl_->stopVideoOverlayInternal();
	impl_->panel.release();
	impl_->panelReady = false;
	impl_->panelShown = false;
	impl_->skin.release();
	impl_->skinLoaded = false;
	impl_->pictures.release();
	g3::freeUiPicture(impl_->barBack);
	g3::freeUiPicture(impl_->barHealth);
	g3::freeUiPicture(impl_->barMana);
	g3::freeUiPicture(impl_->barMisc);
	g3::freeUiPicture(impl_->logPaper);
	g3::freeUiPicture(impl_->docPic);
	g3::freeUiPicture(impl_->chapterPic);
	impl_->hudFocus = Focus();
	impl_->hudTarget = nullptr;
	impl_->hudLocked = false;
	impl_->menuTexts.clear();
	impl_->dmaLogAvailable[0] = impl_->dmaLogAvailable[1] = false;
	impl_->dmaDiarySection = 0;
	impl_->clearOverlayPics();
	if (impl_->pakOpen) {
		impl_->pak.close();
		impl_->pakOpen = false;
	}
	g3::ui::clearGameFont();
	impl_->docPages.clear();
	impl_->docMap = false;
	impl_->docShowPlayer = false;
	impl_->docWx = impl_->docWy = impl_->docWw = impl_->docWh = 0.0f;
	impl_->docImage.clear();
	impl_->docActive = false;
	impl_->dlgChoices.clear();
	impl_->dlgState = Impl::DlgState::Idle;
	impl_->lastStamp = 0xFFFFFFFFu;
	impl_->lastUiPage = 0xFFFFFFFFu;
	impl_->missingThumbCount = 0;
	impl_->cachedSkillScript = nullptr;
	impl_->view = g3::InventoryView();
	std::fill(impl_->quick, impl_->quick + kQuickSlots, kNone);
}

void PortUi::reset() {
	if (!impl_) return;
	impl_->creditsActive = false;
	impl_->creditsQueue.clear();
	impl_->clearCreditsState();
	impl_->stopVideoOverlayInternal();
	impl_->resetChestState();
	impl_->docActive = false;
	impl_->docPage = 0;
	impl_->docPages.clear();
	impl_->docMap = false;
	impl_->docShowPlayer = false;
	impl_->docWx = impl_->docWy = impl_->docWw = impl_->docWh = 0.0f;
	impl_->docImage.clear();
	g3::freeUiPicture(impl_->docPic);
	g3::freeUiPicture(impl_->chapterPic);
	impl_->trading = false;
	impl_->trader = nullptr;
	if (impl_->gothic && impl_->gothic->world() != nullptr) {
		for (Npc* guest : impl_->dlgGuests)
			if (guest != nullptr) guest->setOutputPipe(impl_->gothic->world()->script().openAiOuput());
	}
	impl_->dlgGuests.clear();
	impl_->dlgSpeaker = nullptr;
	impl_->dlgCurIsPl = false;
	impl_->dlgPl = nullptr;
	impl_->dlgOther = nullptr;
	impl_->dlgState = Impl::DlgState::Idle;
	impl_->stopDlgVoice();
	impl_->dlgCurTime = 0;
	impl_->dlgChoices.clear();
	impl_->dlgExcept.clear();
	impl_->dlgText.clear();
	impl_->hudFocus = Focus();
	impl_->hudTarget = nullptr;
	impl_->hudLocked = false;
	impl_->lastInfoItem = nullptr;
	impl_->menuTexts.clear();
	impl_->dmaLogAvailable[0] = impl_->dmaLogAvailable[1] = false;
	impl_->dmaDiarySection = 0;
	impl_->dmaDiaryCard = 0;
	impl_->dmaDiaryPage = 0;
	impl_->lastUiPage = 0xFFFFFFFFu;
	impl_->message[0] = 0;
	impl_->messageTime = 0.0f;
	impl_->toast[0] = 0;
	impl_->toastTime = 0.0f;
	impl_->chapterActive = false;
	impl_->lastStamp = 0xFFFFFFFFu;
	impl_->missingThumbCount = 0;
	impl_->cachedSkillScript = nullptr;
	impl_->view = g3::InventoryView();
#ifdef G3DS_RG52
	impl_->quickOpen = false;
	impl_->screenLines.clear();
#endif
	if (impl_->panelReady) impl_->panel.openPage(g3::InventoryPanel::PAGE_PLAY);
	impl_->panelShown = false;
}

void PortUi::bindGothic(Gothic& g) {
	impl_->gothic = &g;
	g.onDialogPipe.bind(this, &PortUi::onDialogPipe);
	g.onDialogGuest.bind(this, &PortUi::onDialogGuest);
	g.isNpcInDialogFn = [this](const Npc* npc) { return isNpcInDialog(npc); };
	g.onPrint.bind(this, &PortUi::onPrint);
	g.onPrintScreen.bind(this, &PortUi::onPrintScreen);
	g.onShowDocument.bind(this, &PortUi::onShowDocument);
	g.onIntroChapter.bind(this, &PortUi::onIntroChapter);
}

void PortUi::unbindGothic(Gothic& g) {
	g.onDialogPipe.ubind(this, &PortUi::onDialogPipe);
	g.onDialogGuest.ubind(this, &PortUi::onDialogGuest);
	if (g.isNpcInDialogFn) g.isNpcInDialogFn = nullptr;
	g.onPrint.ubind(this, &PortUi::onPrint);
	g.onPrintScreen.ubind(this, &PortUi::onPrintScreen);
	g.onShowDocument.ubind(this, &PortUi::onShowDocument);
	g.onIntroChapter.ubind(this, &PortUi::onIntroChapter);
	if (impl_->gothic == &g) impl_->gothic = nullptr;
}

void PortUi::preTick(Gothic& g, uint32_t dtMs, float dtSec, const OpenGothicPanelInput& in, bool& capture,
                     uint32_t heldButtons) {
	impl_->preTick(g, dtMs, dtSec, in, capture, heldButtons);
}

bool PortUi::openCredits(std::string_view screen) {
	return impl_ && impl_->openCreditsInternal(screen);
}

bool PortUi::openStartCredits() {
	return impl_ && impl_->openStartCreditsInternal();
}

bool PortUi::creditsActive() const {
	return impl_ && impl_->creditsActive;
}

void PortUi::closeCredits() {
	if (impl_) impl_->closeCreditsAll(true);
}

bool PortUi::hasCreditsAssets() const {
	return impl_ && (impl_->creditsAssetExists(g3::og::CreditsScreen::Motd) ||
	                 impl_->creditsAssetExists(g3::og::CreditsScreen::Base));
}

void PortUi::startVideoOverlay(std::string_view videoName) {
	if (impl_) impl_->startVideoOverlayInternal(videoName);
}

void PortUi::stopVideoOverlay() {
	if (impl_) impl_->stopVideoOverlayInternal();
}

void PortUi::updateVideoOverlay(uint32_t dtMs, double timeMs, bool externalTime) {
	if (impl_) impl_->updateVideoOverlayInternal(dtMs, timeMs, externalTime);
}

bool PortUi::videoOverlayActive() const {
	return impl_ && impl_->videoOverlayActive;
}

bool PortUi::videoSubtitlesVisible() const {
	return impl_ && impl_->videoOverlayActive && !impl_->videoSubtitleText.empty() &&
	       impl_->subtitleSettingsEnabled();
}

uint32_t PortUi::videoSubtitleDurationMs() const {
	return impl_ ? impl_->videoSubtitleDurationMsInternal() : 0u;
}

void PortUi::postTick(Gothic& g, uint32_t dtMs, float dtSec) {
	impl_->postTick(g, dtMs, dtSec);
}

void PortUi::drawTop(g3::Ui& ui, Gothic& gothic) {
	impl_->drawTop(ui, gothic);
}

void PortUi::setHudState(const Focus& focus, const Npc* target, bool locked) {
	if (!impl_) return;
	impl_->hudFocus = focus;
	impl_->hudTarget = target;
	impl_->hudLocked = locked;
}

bool PortUi::showcaseVisual(std::string_view& visual) const {
	if (!impl_ || !impl_->gothic) return false;
	if (!impl_->view.present || !(impl_->panel.inspecting() > 0.0f || impl_->panel.assigning())) return false;
	Item* it = impl_->selectedItem();
	if (!it) return false;
	const std::string& v = it->handle().visual;
	if (v.empty()) return false;
	visual = v;
	return true;
}

bool PortUi::drawBottom() {
	if (!impl_->panelReady) return false;
	const bool force = !impl_->panelShown;
	const bool drawn = impl_->panel.draw(impl_->view, force);
	if (drawn) impl_->panelShown = true;
	return drawn;
}

const g3::Canvas* PortUi::canvas() const {
	return impl_->panelReady ? &impl_->panel.canvas() : nullptr;
}

bool PortUi::wantsFocusAction(const Focus& focus, const Npc& player) const {
	if (focus.interactive) {
		if (focus.interactive->isContainer()) return true;
		if (focus.interactive->needToLockpick(player)) return true;
		return false;
	}
	if (focus.npc && focus.npc->isDown()) return true;
	if (focus.item && player.isDive()) {
		GameScript* script = (impl_->gothic && impl_->gothic->world()) ? &impl_->gothic->world()->script() : nullptr;
		if (script != nullptr && script->dmaUnderwaterPickup())
			return true;
	}
	return false;
}

void PortUi::handleFocusAction(Gothic& g, const Focus& focus) {
	if (!g.player()) return;
	if (focus.interactive) {
		Interactive* it = focus.interactive;
		if (it->isContainer() || it->needToLockpick(*g.player())) {
			impl_->startContainer(it);
			return;
		}
		return;
	}
	if (focus.item && g.player()->isDive() && g.world() != nullptr &&
	    g.world()->script().dmaUnderwaterPickup()) {
		ogDiag("archolos hook: PC_DIVING pickup");
		g.player()->takeItem(*focus.item);
		return;
	}
	if (focus.npc && focus.npc->isDown()) {
		impl_->startCorpse(focus.npc);
	}
}

void PortUi::onDialogPipe(Npc& player, Npc& npc, AiOuputPipe*& out) {
	if (!impl_->dlgGuests.empty() && impl_->gothic != nullptr && impl_->gothic->world() != nullptr) {
		const AiOuputPipe* prevPipe = &impl_->pipe;
		for (Npc* guest : impl_->dlgGuests)
			if (guest != nullptr && guest->haveOutputPipe(prevPipe))
				guest->setOutputPipe(impl_->gothic->world()->script().openAiOuput());
	}
	impl_->dlgPl = &player;
	impl_->dlgOther = &npc;
	impl_->dlgGuests.clear();
	impl_->dlgSpeaker = nullptr;
	impl_->dlgCurIsPl = false;
	impl_->dlgState = Impl::DlgState::PreStart;
	impl_->dlgTrade = false;
	impl_->stopDlgVoice();
	impl_->dlgCurTime = 0;
	impl_->dlgText.clear();
	impl_->dlgChoices.clear();
	impl_->dlgExcept.clear();
	out = &impl_->pipe;
	impl_->bumpTalk();
}

void PortUi::onDialogGuest(Npc& guest) {
	if (!impl_->gothic || impl_->dlgState == Impl::DlgState::Idle) return;
	if (&guest == impl_->dlgPl || &guest == impl_->dlgOther) return;
	if (std::find(impl_->dlgGuests.begin(), impl_->dlgGuests.end(), &guest) == impl_->dlgGuests.end())
		impl_->dlgGuests.push_back(&guest);
	guest.setOutputPipe(&impl_->pipe);
	std::string name(guest.displayName());
	ogDiag("ui: dialog guest npc=%d name=%s total=%zu", int(guest.handle().id), name.c_str(), impl_->dlgGuests.size());
}

bool PortUi::isNpcInDialog(const Npc* npc) const {
	if (impl_->dlgState == Impl::DlgState::Idle && impl_->dlgCurTime == 0) return false;
	if (npc == nullptr) return true;
	if (npc == impl_->dlgPl || npc == impl_->dlgOther) return true;
	return std::find(impl_->dlgGuests.begin(), impl_->dlgGuests.end(), npc) != impl_->dlgGuests.end();
}

void PortUi::onPrint(std::string_view msg) {
	std::string t = textOf(msg);
	if (t.empty()) return;
	std::snprintf(impl_->toast, sizeof(impl_->toast), "%s", t.c_str());
	impl_->toastTime = 3.0f;
}

void PortUi::onPrintScreen(std::string_view msg, int x, int y, int time, const GthFont& font) {
#ifdef G3DS_RG52
	(void)font;
	impl_->printScreen(msg,x,y,time);
#else
	(void)x; (void)y; (void)time; (void)font;
	onPrint(msg);
#endif
}

void PortUi::onShowDocument(const DocumentMenu::Show& doc) {
	impl_->docActive = true;
	DocumentMenu::setDocumentShown(true);
	impl_->docPages.clear();
	for (const DocumentMenu::Page& p : doc.pages) {
		impl_->docPages.push_back(textOf(p.text));
	}
	if (impl_->docPages.empty()) impl_->docPages.push_back(std::string());
	impl_->docPage = 0;
	impl_->docMap = doc.showPlayer || (doc.wbounds.w > 0 && doc.wbounds.h > 0);
	impl_->docShowPlayer = doc.showPlayer;
	impl_->docWx = float(doc.wbounds.x);
	impl_->docWy = float(doc.wbounds.y);
	impl_->docWw = float(doc.wbounds.w);
	impl_->docWh = float(doc.wbounds.h);
	impl_->docImage = doc.img;
	if (impl_->docImage.empty())
		for (const DocumentMenu::Page& p : doc.pages)
			if (!p.img.empty()) { impl_->docImage = p.img; break; }
	g3::freeUiPicture(impl_->docPic);
	if (impl_->docMap && !impl_->docImage.empty())
		g3::loadUiPicture(impl_->pak, impl_->docImage.c_str(), impl_->docPic);
	++impl_->docSerial;
	impl_->panel.openPage(g3::InventoryPanel::PAGE_DOC);
}

void PortUi::onIntroChapter(const ChapterScreen::Show& ch) {
	impl_->chapterTitle = textOf(ch.title);
	impl_->chapterSub = textOf(ch.subtitle);
	impl_->chapterTime = std::max(2.5f, std::min(float(ch.time) / 1000.0f, 10.0f));
	g3::freeUiPicture(impl_->chapterPic);
	if (!ch.img.empty()) g3::loadUiPicture(impl_->pak, ch.img.c_str(), impl_->chapterPic);
	impl_->chapterActive = true;
}

bool PortUi::pageOpen() const {
#ifdef G3DS_RG52
	if (impl_->quickOpen) return true;
#endif
	return impl_->panelReady && impl_->panel.open();
}
bool PortUi::dialogActive() const { return impl_->isDialogActive(); }
bool PortUi::applyDialogCamera(Camera& camera) const { return impl_->applyDialogCamera(camera); }
bool PortUi::trading() const { return impl_->trading; }
bool PortUi::documentActive() const { return impl_->docActive; }

bool PortUi::beginTrade(Npc& other) {
	if (!impl_ || impl_->gothic == nullptr || impl_->gothic->player() == nullptr) return false;
	Npc* pl = impl_->gothic->player();
	if (pl == &other) return false;
	if (impl_->gothic && impl_->gothic->world() != nullptr) {
		for (Npc* guest : impl_->dlgGuests)
			if (guest != nullptr) guest->setOutputPipe(impl_->gothic->world()->script().openAiOuput());
	}
	impl_->dlgGuests.clear();
	impl_->dlgSpeaker = nullptr;
	impl_->dlgCurIsPl = false;
	impl_->dlgPl = pl;
	impl_->dlgOther = &other;
	impl_->dlgState = Impl::DlgState::Idle;
	impl_->stopDlgVoice();
	impl_->dlgCurTime = 0;
	impl_->dlgTrade = false;
	impl_->dlgStartTrade();
	return impl_->trading && impl_->trader == &other;
}
uint32_t PortUi::page() const { return impl_->panelReady ? uint32_t(impl_->panel.page()) : 0; }
uint32_t PortUi::viewVersion() const { return impl_->view.version; }

} // namespace PortEngine
