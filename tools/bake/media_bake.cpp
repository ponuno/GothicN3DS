#include "media_bake.h"

#include "bake.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace g3 {

namespace {

std::string lower(std::string s) {
	for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

std::string trimmed(const std::string& s) {
	size_t a = 0, b = s.size();
	while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
	while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
	return s.substr(a, b - a);
}

bool isUtf8(const std::vector<u8>& bytes) {
	size_t i = 0;
	if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) i = 3;
	while (i < bytes.size()) {
		const unsigned char c = bytes[i];
		if (c < 0x80) {
			++i;
			continue;
		}
		int need = 0;
		unsigned int cp = 0;
		if (c >= 0xC2 && c <= 0xDF) {
			need = 1;
			cp = c & 0x1F;
		} else if (c >= 0xE0 && c <= 0xEF) {
			need = 2;
			cp = c & 0x0F;
		} else if (c >= 0xF0 && c <= 0xF4) {
			need = 3;
			cp = c & 0x07;
		} else {
			return false;
		}
		if (i + size_t(need) >= bytes.size()) return false;
		for (int k = 1; k <= need; ++k) {
			const unsigned char cc = bytes[i + size_t(k)];
			if ((cc & 0xC0) != 0x80) return false;
			cp = (cp << 6) | (cc & 0x3F);
		}
		if ((need == 2 && cp < 0x800) || (need == 3 && (cp < 0x10000 || cp > 0x10FFFF)) ||
		    (cp >= 0xD800 && cp <= 0xDFFF))
			return false;
		i += size_t(need) + 1;
	}
	return true;
}

void addTextureName(std::vector<std::string>& out, const std::string& raw) {
	const std::string name = trimmed(raw);
	if (name.empty() || lower(name) == "clear") return;
	const std::string key = lower(name);
	for (const std::string& have : out)
		if (lower(have) == key) return;
	out.push_back(name);
}

} // namespace

MediaTextInfo inspectMediaText(const std::vector<u8>& bytes) {
	MediaTextInfo info;
	info.size = bytes.size();
	info.bom = bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF;
	info.utf8 = isUtf8(bytes);
	for (size_t i = 0; i < bytes.size(); ++i) {
		const u8 b = bytes[i];
		if (b >= 0x80) ++info.nonAscii;
		if (b == '\n') {
			if (i > 0 && bytes[i - 1] == '\r')
				info.crlf = true;
			else
				info.lf = true;
			++info.lines;
		}
	}
	// A last line without a newline.
	if (!bytes.empty() && bytes.back() != '\n') ++info.lines;
	return info;
}

void collectStxtTextures(const std::vector<u8>& stxt, std::vector<std::string>& out) {
	size_t i = 0;
	const size_t n = stxt.size();
	while (i < n) {
		size_t e = i;
		while (e < n && stxt[e] != '\n') ++e;
		size_t le = e;
		if (le > i && stxt[le - 1] == '\r') --le;
		size_t p = i;
		i = e < n ? e + 1 : n;
		while (p < le && (stxt[p] == ' ' || stxt[p] == '\t')) ++p;
		if (p + 1 < le && stxt[p] == '/' && stxt[p + 1] == '*') continue; // comment line
		while (p < le) {
			if (stxt[p] != '[') {
				++p;
				continue;
			}
			size_t q = p + 1;
			while (q < le && stxt[q] != ']') ++q;
			if (q >= le) break;
			size_t eq = p + 1;
			while (eq < q && stxt[eq] != '=') ++eq;
			if (eq < q) {
				std::string key;
				for (size_t k = p + 1; k < eq; ++k)
					if (stxt[k] != ' ' && stxt[k] != '\t') key.push_back(char(std::tolower(stxt[k])));
				if (key == "font" || key == "image" || key == "background") {
					std::string value;
					for (size_t k = eq + 1; k < q; ++k) value.push_back(char(stxt[k]));
					addTextureName(out, value);
				}
			}
			p = q + 1;
		}
	}
}

namespace {

std::vector<std::string> mediaTextureList(const SrcMedia& media) {
	std::vector<std::string> out;
	if (media.hasCreditsBase) collectStxtTextures(media.creditsBase, out);
	if (media.hasCreditsMotd) collectStxtTextures(media.creditsMotd, out);
	const bool credits = media.hasCreditsBase || media.hasCreditsMotd;
	if (credits) {
		for (const SrcMediaFont& f : media.fonts)
			if (!f.name.empty()) addTextureName(out, f.name + ".TGA");
		for (const char* fixed : {"FONT_CREDITS_DEFAULT.TGA", "FONT_CREDITS_HEADING.TGA", "FONT_CREDITS_HEADING2.TGA",
		                          "FONT_CREDITS_SMALL.TGA"})
			addTextureName(out, fixed);
	}
	if (media.hasSrtIntro || media.hasSrtOutro) addTextureName(out, "DLG_CONVERSATION.TGA");
	for (const std::string& name : media.textures) addTextureName(out, name);
	return out;
}

void reportText(MediaBakeResult& result, const char* entry, const std::vector<u8>& bytes) {
	const MediaTextInfo info = inspectMediaText(bytes);
	const char* encoding = info.nonAscii == 0 ? "ASCII" : info.utf8 ? "UTF-8" : "raw bytes";
	const char* eol = info.crlf && info.lf ? "CRLF+LF" : info.crlf ? "CRLF" : info.lf ? "LF" : "no newline";
	char buf[256];
	std::snprintf(buf, sizeof(buf), "media: %s %zu B (%s%s, %s, %zu lines)", entry, bytes.size(), encoding,
	              info.bom ? ", BOM" : "", eol, info.lines);
	result.report.push_back(buf);
}

} // namespace

void prepareMediaTextures(SrcMedia& media) { media.textures = mediaTextureList(media); }

MediaBakeResult bakeMedia(const SrcMedia& media, const TexBakeOptions& texOpt,
                          const std::function<bool(const std::string&, SrcImage&)>& loadTexture,
                          PakWriter& pak) {
	MediaBakeResult result;
	auto addRaw = [&](bool present, const char* entry, const std::vector<u8>& bytes) {
		if (!present) return;
		reportText(result, entry, bytes);
		if (pak.has(entry)) return;
		pak.add(entry, ASSET_BLOB, bytes);
		++result.rawEntries;
		result.rawBytes += bytes.size();
	};
	addRaw(media.hasCreditsBase, "credits/stxt/base", media.creditsBase);
	addRaw(media.hasCreditsMotd, "credits/stxt/motd", media.creditsMotd);
	addRaw(media.hasSrtIntro, "video/srt/introkm", media.srtIntro);
	addRaw(media.hasSrtOutro, "video/srt/outrokm", media.srtOutro);

	const bool credits = media.hasCreditsBase || media.hasCreditsMotd;
	if (credits) {
		std::string fontList;
		for (const SrcMediaFont& f : media.fonts) {
			if (f.name.empty() || f.bytes.empty()) continue;
			const std::string entry = "font/" + lower(f.name);
			if (!fontList.empty()) fontList += ", ";
			fontList += f.name;
			if (pak.has(entry)) continue;
			pak.add(entry, ASSET_BLOB, f.bytes);
			++result.fontEntries;
			result.rawBytes += f.bytes.size();
		}
		if (result.fontEntries || !fontList.empty()) {
			char buf[512];
			std::snprintf(buf, sizeof(buf), "media: credits fonts %zu (%s)", media.fonts.size(),
			              fontList.empty() ? "none" : fontList.c_str());
			result.report.push_back(buf);
		}
	}

	const std::vector<std::string> textures = mediaTextureList(media);
	for (const std::string& name : textures) {
		const std::string pakName = texturePakName(name);
		if (pak.has(pakName)) {
			++result.texturesExisting;
			continue;
		}
		SrcImage img;
		bool ok = false;
		if (loadTexture) {
			try {
				ok = loadTexture(name, img);
			} catch (const std::exception&) {
				ok = false;
			}
		}
		if (!ok || img.width <= 0 || img.height <= 0 || img.rgba.size() != size_t(img.width) * img.height * 4) {
			result.missingTextures.push_back(name);
			continue;
		}
		try {
			std::vector<u8> blob = bakeTexture(img, texOpt);
			pak.add(pakName, ASSET_TEXTURE, blob);
			++result.texturesBaked;
			result.textureBytes += blob.size();
		} catch (const std::exception& ex) {
			result.missingTextures.push_back(name + " (" + ex.what() + ")");
		}
	}
	if (!textures.empty()) {
		char buf[512];
		std::snprintf(buf, sizeof(buf),
		              "media: textures %zu (%zu baked, %zu already in pak, %zu missing), %.0f KB baked, max edge %d",
		              textures.size(), result.texturesBaked, result.texturesExisting, result.missingTextures.size(),
		              double(result.textureBytes) / 1024.0, texOpt.maxSize);
		result.report.push_back(buf);
	}
	if (!result.missingTextures.empty()) {
		std::string list;
		for (size_t i = 0; i < result.missingTextures.size() && i < 12; ++i)
			list += (i ? ", " : "") + result.missingTextures[i];
		if (result.missingTextures.size() > 12) list += ", ...";
		result.report.push_back("media: WARNING: " + std::to_string(result.missingTextures.size()) +
		                        " referenced textures not baked: " + list);
	}
	return result;
}

} // namespace g3
