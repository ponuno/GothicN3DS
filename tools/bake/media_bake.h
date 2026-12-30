// Credits (STXT) and video subtitle (SRT) data of a modification, plus the
// textures and raw FNT files they need, into data.pak.
//
// Stable names in data.pak:
//   credits/stxt/base        raw CREDITS.STXT bytes (UTF-8, CRLF, no BOM)
//   credits/stxt/motd        raw CREDITSMODOFTHEDECADE.STXT bytes
//   video/srt/introkm        raw INTROKM.SRT bytes (ASCII, CRLF)
//   video/srt/outrokm        raw OUTROKM.SRT bytes
//   font/font_credits_*      raw .FNT of the credits fonts (ASSET_BLOB)
//   tex/<lower stem>         ASSET_TEXTURE (g3ds/tex.h): DLG_CONVERSATION,
//                            FONT_CREDITS_*, and every [font]/[image]/
//                            [background] texture named by either STXT.
#pragma once
#include "pak_writer.h"
#include "scene.h"
#include "texture_bake.h"

#include <functional>
#include <string>
#include <vector>

namespace g3 {

struct SrcMediaFont {
	std::string name;      // upper-case base name ("FONT_CREDITS_HEADING")
	std::vector<u8> bytes; // raw .FNT file
};

struct SrcMedia {
	bool hasCreditsBase = false;
	bool hasCreditsMotd = false;
	bool hasSrtIntro = false;
	bool hasSrtOutro = false;
	std::vector<u8> creditsBase;
	std::vector<u8> creditsMotd;
	std::vector<u8> srtIntro;
	std::vector<u8> srtOutro;
	std::vector<SrcMediaFont> fonts;
	// Logical TGA names ("FinalBoard_City_Think.tga", "DLG_CONVERSATION.TGA", ...)
	// prepared by prepareMediaTextures() / importZenMedia().
	std::vector<std::string> textures;
};

struct MediaTextInfo {
	size_t size = 0;
	size_t lines = 0;
	size_t nonAscii = 0;
	bool utf8 = true;
	bool bom = false;
	bool crlf = false;
	bool lf = false;
};

MediaTextInfo inspectMediaText(const std::vector<u8>& bytes);

// Appends every non-comment [font=...], [image=...], [background=...] value of
// an STXT file to `out`, de-duplicated case-insensitively. "clear" is skipped.
void collectStxtTextures(const std::vector<u8>& stxt, std::vector<std::string>& out);

// All textures the credits/subtitles UI may ask for: STXT tags, the four
// FONT_CREDITS_* sheets when credits exist, and DLG_CONVERSATION.TGA when any
// SRT exists. `media.textures` is replaced with the result.
void prepareMediaTextures(SrcMedia& media);

struct MediaBakeResult {
	size_t rawEntries = 0;
	size_t fontEntries = 0;
	size_t texturesBaked = 0;
	size_t texturesExisting = 0;
	u64 rawBytes = 0;
	u64 textureBytes = 0;
	std::vector<std::string> missingTextures;
	std::vector<std::string> report;
};

// Adds the media entries present in `media` to `pak`. Existing entry names are
// left alone (world textures come first). `loadTexture` resolves a logical TGA
// name to RGBA; textures are encoded with `texOpt`.
MediaBakeResult bakeMedia(const SrcMedia& media, const TexBakeOptions& texOpt,
                          const std::function<bool(const std::string&, SrcImage&)>& loadTexture,
                          PakWriter& pak);

} // namespace g3
