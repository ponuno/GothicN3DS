// Credits (STXT) / video subtitle (SRT) media baker tests: raw archive entries,
// raw credit FNT files, STXT tag collection and baked ASSET_TEXTURE entries.
// Everything here is synthetic; no installed game is required.
#include "g3ds/pak.h"
#include "g3ds/tex.h"
#include "media_bake.h"
#include "pak_writer.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace g3;

static int gChecks = 0, gFailures = 0;

#define CHECK(cond)                                                                          \
	do {                                                                                     \
		++gChecks;                                                                           \
		if (!(cond)) {                                                                       \
			++gFailures;                                                                     \
			std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                      \
		}                                                                                    \
	} while (0)

static std::vector<u8> bytesOf(const std::string& s) { return std::vector<u8>(s.begin(), s.end()); }

static bool readEntry(Pak& pak, const char* name, std::vector<u8>& out) {
	const PakEntry* e = pak.find(name);
	if (!e) return false;
	out.resize(e->size);
	return e->size == 0 || pak.read(*e, out.data());
}

static SrcImage testImage(int w, int h) {
	SrcImage img;
	img.width = w;
	img.height = h;
	img.rgba.assign(size_t(w) * h * 4, 0);
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x) {
			u8* p = &img.rgba[(size_t(y) * w + x) * 4];
			p[0] = u8(x * 255 / (w > 1 ? w - 1 : 1));
			p[1] = u8(y * 255 / (h > 1 ? h - 1 : 1));
			p[2] = 128;
			p[3] = ((x + y) & 1) ? 255 : 0; // cut-out: alpha test picks ETC1A4
		}
	return img;
}

int main(int argc, char** argv) {
	const std::string scratch = argc > 1 ? argv[1] : ".";

	// ---- inspectMediaText ----
	{
		const MediaTextInfo crlf = inspectMediaText(bytesOf("a\r\nb"));
		CHECK(crlf.size == 4 && crlf.lines == 2 && crlf.crlf && !crlf.lf && crlf.utf8 && !crlf.bom && crlf.nonAscii == 0);
		const MediaTextInfo lf = inspectMediaText(bytesOf("a\n"));
		CHECK(lf.lines == 1 && !lf.crlf && lf.lf);
		// UTF-8 "Ł" (C5 81) is valid; a lone CP1250 byte 0x82 is not.
		const MediaTextInfo utf = inspectMediaText({0xC5, 0x81, '\n'});
		CHECK(utf.utf8 && utf.nonAscii == 2);
		CHECK(!inspectMediaText({0x82, '\n'}).utf8);
		const MediaTextInfo bom = inspectMediaText({0xEF, 0xBB, 0xBF, 'a', '\r', '\n'});
		CHECK(bom.bom && bom.utf8 && bom.crlf && bom.lines == 1);
	}

	// ---- collectStxtTextures: comments, duplicates, clear and music skipped ----
	const std::string stxtText =
	    "/* [font=FONT_CREDITS_DEFAULT.TGA] [image=img_blubb.tga] [background=loading.tga]\r\n"
	    "\r\n"
	    "[font=FONT_CREDITS_HEADING2.TGA]Title[font\\]\r\n"
	    "[image=credits_logo_01.tga][image=Credits_Logo_01.TGA]\r\n"
	    "[background=FinalBoard_City_Think.tga]x\r\n"
	    "[background=clear]\r\n"
	    "[music=CR1_DAY_STD]music text[music\\] [track=AMBIENTTONE_03_DARK.WAV]\r\n"
	    "[font=FONT_CREDITS_SMALL.TGA]small[font\\]\r\n";
	std::vector<std::string> names;
	collectStxtTextures(bytesOf(stxtText), names);
	CHECK(names.size() == 4);
	CHECK(names[0] == "FONT_CREDITS_HEADING2.TGA");
	CHECK(names[1] == "credits_logo_01.tga");
	CHECK(names[2] == "FinalBoard_City_Think.tga");
	CHECK(names[3] == "FONT_CREDITS_SMALL.TGA");

	// ---- empty media: nothing added, no report ----
	{
		PakWriter pak;
		const MediaBakeResult r =
		    bakeMedia(SrcMedia(), TexBakeOptions(), [](const std::string&, SrcImage&) { return false; }, pak);
		CHECK(r.rawEntries == 0 && r.fontEntries == 0 && r.texturesBaked == 0 && pak.items().empty());
		CHECK(r.report.empty() && r.missingTextures.empty());
	}

	// ---- full media bake ----
	SrcMedia media;
	media.hasCreditsBase = true;
	media.creditsBase = bytesOf(stxtText);
	const std::string motdText = "[background=loading.tga]\r\n[font=FONT_CREDITS_HEADING.TGA]hi[font\\]\r\n";
	media.hasCreditsMotd = true;
	media.creditsMotd = bytesOf(motdText);
	const std::string srtIntro = "1\r\n00:00:11,557 --> 00:00:15,904\r\n$INTRO_SUBTITLE_1\r\n\r\n";
	const std::string srtOutro = "1\r\n00:00:01,295 --> 00:00:03,898\r\n$OUTRO_SUBTITLE_1\r\n\r\n";
	media.hasSrtIntro = true;
	media.srtIntro = bytesOf(srtIntro);
	media.hasSrtOutro = true;
	media.srtOutro = bytesOf(srtOutro);
	SrcMediaFont font;
	font.name = "FONT_CREDITS_HEADING";
	const std::string fntBytes = "1\nFONT_CREDITS_HEADING.TGA\n74\n\x01\x00\x00\x00" + std::string(64, '\0');
	font.bytes = bytesOf(fntBytes);
	media.fonts.push_back(font);
	prepareMediaTextures(media);
	auto hasName = [&](const char* n) {
		for (const std::string& s : media.textures)
			if (s == n) return true;
		return false;
	};
	CHECK(hasName("FONT_CREDITS_HEADING2.TGA") && hasName("FinalBoard_City_Think.tga") && hasName("loading.tga"));
	CHECK(hasName("FONT_CREDITS_DEFAULT.TGA") && hasName("FONT_CREDITS_HEADING.TGA") && hasName("FONT_CREDITS_SMALL.TGA"));
	CHECK(hasName("DLG_CONVERSATION.TGA"));
	// 4 unique tags in base + 1 in motd + 2 extra fixed fonts + DLG = 8.
	CHECK(media.textures.size() == 8);

	const std::string pakPath = scratch + "/media_bake_test.pak";
	{
		PakWriter pak;
		TexBakeOptions opt;
		opt.maxSize = 8;
		opt.mipmaps = false;
		std::vector<std::string> requested;
		const MediaBakeResult r = bakeMedia(media, opt, [&](const std::string& name, SrcImage& img) {
			requested.push_back(name);
			img = testImage(8, 8);
			return true;
		}, pak);
		CHECK(r.rawEntries == 4 && r.fontEntries == 1 && r.texturesBaked == 8 && r.texturesExisting == 0);
		CHECK(r.missingTextures.empty() && requested.size() == 8);
		CHECK(r.rawBytes == media.creditsBase.size() + media.creditsMotd.size() + media.srtIntro.size() +
		                        media.srtOutro.size() + font.bytes.size());
		bool reportHasWarning = false;
		for (const std::string& line : r.report)
			if (line.find("WARNING") != std::string::npos) reportHasWarning = true;
		CHECK(!reportHasWarning);
		CHECK(pak.has("credits/stxt/base") && pak.has("credits/stxt/motd") && pak.has("video/srt/introkm") &&
		      pak.has("video/srt/outrokm") && pak.has("font/font_credits_heading"));
		CHECK(pak.has("tex/dlg_conversation") && pak.has("tex/font_credits_default") &&
		      pak.has("tex/font_credits_heading") && pak.has("tex/finalboard_city_think"));
		pak.write(pakPath);
	}
	{
		Pak pak;
		CHECK(pak.open(pakPath.c_str()));
		CHECK(pak.count() == 13);
		std::vector<u8> got;
		CHECK(readEntry(pak, "credits/stxt/base", got) && got == media.creditsBase);
		CHECK(readEntry(pak, "credits/stxt/motd", got) && got == media.creditsMotd);
		CHECK(readEntry(pak, "video/srt/introkm", got) && got == media.srtIntro);
		CHECK(readEntry(pak, "video/srt/outrokm", got) && got == media.srtOutro);
		CHECK(readEntry(pak, "font/font_credits_heading", got) && got == font.bytes);
		const PakEntry* te = pak.find("tex/dlg_conversation");
		CHECK(te && te->type == ASSET_TEXTURE && te->size >= sizeof(TexHeader));
		CHECK(readEntry(pak, "tex/dlg_conversation", got) && got.size() >= sizeof(TexHeader));
		TexHeader h {};
		if (got.size() >= sizeof(TexHeader)) std::memcpy(&h, got.data(), sizeof(h));
		CHECK(h.magic == TEX_MAGIC && h.width == 8 && h.height == 8 && h.format == TEX_ETC1A4);
		const PakEntry* fe = pak.find("font/font_credits_heading");
		CHECK(fe && fe->type == ASSET_BLOB);
		const PakEntry* se = pak.find("credits/stxt/base");
		CHECK(se && se->type == ASSET_BLOB);
	}
	std::remove(pakPath.c_str());

	// ---- a missing referenced texture is reported, the rest still bakes ----
	{
		PakWriter pak;
		TexBakeOptions opt;
		opt.maxSize = 8;
		opt.mipmaps = false;
		const MediaBakeResult r = bakeMedia(media, opt, [&](const std::string& name, SrcImage& img) {
			if (name == "loading.tga") return false;
			img = testImage(8, 8);
			return true;
		}, pak);
		CHECK(r.texturesBaked == 7 && r.missingTextures.size() == 1 && r.missingTextures[0] == "loading.tga");
		bool warning = false;
		for (const std::string& line : r.report)
			if (line.find("WARNING") != std::string::npos && line.find("loading.tga") != std::string::npos) warning = true;
		CHECK(warning);
		CHECK(pak.has("credits/stxt/base") && !pak.has("tex/loading"));
	}

	// ---- an existing texture entry is left alone ----
	{
		PakWriter pak;
		std::vector<u8> dummy(4, 7);
		pak.add("tex/dlg_conversation", ASSET_TEXTURE, dummy);
		TexBakeOptions opt;
		opt.maxSize = 8;
		opt.mipmaps = false;
		const MediaBakeResult r = bakeMedia(media, opt, [&](const std::string&, SrcImage& img) {
			img = testImage(8, 8);
			return true;
		}, pak);
		CHECK(r.texturesExisting == 1 && r.texturesBaked == 7 && r.missingTextures.empty());
	}

	std::printf("media_bake: %d checks, %d failed\n", gChecks, gFailures);
	return gFailures ? 1 : 0;
}
