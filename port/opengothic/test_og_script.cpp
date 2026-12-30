// Smoke test for the OpenGothic script layer.
//
// Usage: test_og_script [GOTHIC.DAT]
// Without an argument it looks for the default Steam GOG paths and exits 0
// ("skip") when the game data is not available (CI machines have no game).
#include "og_script.h"
#include "og_archolos.h"

#include "game/definitions/spelldefinitions.h"

#include <zenkit/DaedalusVm.hh>
#include <zenkit/addon/daedalus.hh>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

static int gFailures = 0, gChecks = 0;

#define CHECK(cond)                                                     \
	do {                                                                \
		++gChecks;                                                      \
		if (!(cond)) {                                                  \
			++gFailures;                                                \
			std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
		}                                                               \
	} while (0)

static std::string findScript(int argc, char** argv) {
	if (argc > 1) return argv[1];
	if (const char* env = std::getenv("GOTHIC_DAT")) return env;
	const char* candidates[] = {
	    "C:/Program Files (x86)/Steam/steamapps/common/Gothic/_work/Data/Scripts/_compiled/GOTHIC.DAT",
	    "C:/GOG Games/Gothic/_work/Data/Scripts/_compiled/GOTHIC.DAT",
	    "/mnt/c/Program Files (x86)/Steam/steamapps/common/Gothic/_work/Data/Scripts/_compiled/GOTHIC.DAT",
	};
	for (const char* p : candidates)
		if (std::filesystem::exists(p)) return p;
	return {};
}

static std::string siblingFile(const std::string& path, const char* name) {
	if (path.empty()) return {};
	std::filesystem::path p(path);
	std::filesystem::path sib = p.parent_path() / name;
	std::error_code ec;
	if (std::filesystem::exists(sib, ec)) return sib.string();
	return {};
}

static bool loadScriptFile(g3::og::Script& script, const std::string& path) {
	std::ifstream in(path, std::ios::binary);
	if (!in) return false;
	std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	if (bytes.empty()) return false;
	return script.loadMemory(bytes.data(), bytes.size(), false);
}

static void testArcholosCompatHelpers() {
	using namespace g3::og;

	// --- KmLib WinAPI sentinels: always non-zero, known exports distinct ---
	CHECK(kKmLibLoadLibraryResult != 0);
	CHECK(kKmLibUnknownProcAddress != 0);
	const char* exports[] = {
	    "InitializeMenu",
	    "InitializeGamestart",
	    "InitializeAlways",
	    "MusicSystem_OverrideTrack",
	    "MusicSystem_DisableTrackOverride",
	    "GameServices_GetStat",
	    "GameServices_SetStat",
	    "GameServices_IncrementStat",
	    "GameServices_UnlockAchievement",
	};
	std::set<uint32_t> seenAddrs;
	for (const char* name : exports) {
		const uint32_t addr = kmlibProcAddress(name);
		CHECK(addr != 0);
		CHECK(addr != kKmLibUnknownProcAddress);
		CHECK(seenAddrs.insert(addr).second);
		const KmLibExport e = kmlibExportForAddress(addr);
		CHECK(e != KmLibExport::Count);
		CHECK(kmlibExportName(e) == std::string_view(name));
	}
	CHECK(kmlibProcAddress("SomeOtherExport") == kKmLibUnknownProcAddress);
	CHECK(kmlibProcAddress("") == kKmLibUnknownProcAddress);
	CHECK(kmlibExportForAddress(0) == KmLibExport::Count);
	CHECK(kmlibExportForAddress(kKmLibUnknownProcAddress) == KmLibExport::Count);
	CHECK(kmlibExportName(KmLibExport::Count).empty());

	// --- MEM_* options without backend (in-memory store) ---
	ArcholosGothOptions opts;
	CHECK(!opts.sectionExists("HARDCORE"));
	CHECK(!opts.optionExists("HARDCORE", "Hardcore_Difficulty"));
	CHECK(opts.get("HARDCORE", "Hardcore_Difficulty").empty());
	CHECK(!opts.needsFlush());
	opts.set("GAME", "playVideos", "1");
	opts.set("GAME", "subTitles", "1");
	opts.set("SOUND", "musicVolume", "0.25");
	opts.set("SOUND", "musicEnabled", "0");
	opts.set("KEYS", "keyTorch", "2a00");
	CHECK(opts.get("GAME", "playVideos") == "1");
	CHECK(opts.get("game", "PLAYVIDEOS") == "1");
	CHECK(opts.get("GAME", "subTitles") == "1");
	CHECK(opts.sectionExists("GAME"));
	CHECK(opts.optionExists("SOUND", "musicVolume"));
	CHECK(opts.get("SOUND", "musicEnabled") == "0");
	CHECK(opts.get("KEYS", "keyTorch") == "2a00");
	CHECK(!opts.sectionExists("HARDCORE"));
	opts.set("HARDCORE", "Hardcore_Difficulty", "0");
	CHECK(opts.sectionExists("HARDCORE"));
	CHECK(opts.optionExists("HARDCORE", "Hardcore_Difficulty"));
	CHECK(opts.get("HARDCORE", "Hardcore_Difficulty") == "0");
	CHECK(opts.writeCount() == 6);
	opts.clearMemory();
	CHECK(!opts.sectionExists("HARDCORE"));
	CHECK(opts.get("GAME", "playVideos").empty());

	// --- MEM_* options with a real-like INI backend + deferred flush ---
	std::map<std::string, std::map<std::string, std::string>> ini;
	ini["GAME"]["playVideos"] = "1";
	int flushes = 0;
	GothOptionsBackend backend;
	backend.get = [&](std::string_view sec, std::string_view opt) -> std::string {
		auto s = ini.find(std::string(sec));
		if (s == ini.end()) return {};
		auto o = s->second.find(std::string(opt));
		if (o == s->second.end()) return {};
		return o->second;
	};
	backend.set = [&](std::string_view sec, std::string_view opt, std::string_view val) {
		ini[std::string(sec)][std::string(opt)] = std::string(val);
	};
	backend.hasSection = [&](std::string_view sec) {
		return ini.find(std::string(sec)) != ini.end();
	};
	backend.hasOption = [&](std::string_view sec, std::string_view opt) {
		auto s = ini.find(std::string(sec));
		return s != ini.end() && s->second.find(std::string(opt)) != s->second.end();
	};
	backend.flush = [&]() { ++flushes; };
	ArcholosGothOptions ext(backend);
	CHECK(ext.get("GAME", "playVideos") == "1");
	CHECK(ext.sectionExists("GAME"));
	CHECK(!ext.sectionExists("HARDCORE"));
	CHECK(!ext.needsFlush());
	ext.set("HARDCORE", "HardCore_Enemy_HP_Low", "1");
	ext.set("HARDCORE", "HardCore_Enemy_DMG_Low", "1");
	CHECK(ext.needsFlush());
	CHECK(flushes == 0);
	CHECK(ext.sectionExists("HARDCORE"));
	ext.flush();
	CHECK(flushes == 1);
	CHECK(!ext.needsFlush());
	CHECK(ini["HARDCORE"]["HardCore_Enemy_HP_Low"] == "1");
	CHECK(ext.get("HARDCORE", "HardCore_Enemy_HP_Low") == "1");
	ext.flush();
	CHECK(flushes == 1);

	// --- GameServices_*: no service => -1/no-op; local counters work ---
	GameServicesState gs;
	CHECK(gs.getStat("KILLS") == -1);
	gs.setStat("KILLS", 5);
	gs.incrementStat("KILLS", 2);
	gs.unlockAchievement("ACH_ONE");
	CHECK(gs.getStat("KILLS") == -1);
	CHECK(gs.getCalls() == 2);
	CHECK(gs.setCalls() == 1);
	CHECK(gs.incrementCalls() == 1);
	CHECK(gs.unlockCalls() == 1);
	CHECK(!gs.hasUnlocked("ACH_ONE"));
	gs.setLocalMode(true);
	CHECK(gs.getStat("KILLS") == 0);
	gs.setStat("KILLS", 5);
	gs.incrementStat("KILLS", 2);
	CHECK(gs.getStat("KILLS") == 7);
	gs.incrementStatAndCheckAchievement("KILLS", 2, "ACH_ONE", 9);
	CHECK(gs.getStat("KILLS") == 9);
	CHECK(gs.hasUnlocked("ACH_ONE"));
	const size_t unlocks = gs.unlockCalls();
	gs.incrementStatAndCheckAchievement("KILLS", 1, "", 1);
	CHECK(gs.getStat("KILLS") == 9);
	CHECK(gs.unlockCalls() == unlocks);
	gs.clear();
	CHECK(gs.getCalls() == 0);
	CHECK(!gs.hasUnlocked("ACH_ONE"));
}

static void testHardcoreAndLogHelpers() {
	using namespace g3::og;

	CHECK(std::string_view(hardcoreModeName(HardcoreMode::Normal)) == "Normal");
	CHECK(std::string_view(hardcoreModeName(HardcoreMode::Expert)) == "Expert");
	CHECK(std::string_view(hardcoreModeName(HardcoreMode::Master)) == "Master");
	CHECK(std::string_view(hardcoreModeName(HardcoreMode::Madness)) == "Madness");
	CHECK(std::string_view(hardcoreModeName(HardcoreMode::Custom)) == "Custom");

	CHECK(!hardcoreModeEnabled(HardcoreMode::Normal));
	CHECK(hardcoreModeEnabled(HardcoreMode::Expert));
	CHECK(hardcoreModeEnabled(HardcoreMode::Master));
	CHECK(hardcoreModeEnabled(HardcoreMode::Madness));
	CHECK(hardcoreModeEnabled(HardcoreMode::Custom));

	CHECK(hardcoreModeDifficulty(HardcoreMode::Normal) == 0);
	CHECK(hardcoreModeDifficulty(HardcoreMode::Expert) == 0);
	CHECK(hardcoreModeDifficulty(HardcoreMode::Master) == 1);
	CHECK(hardcoreModeDifficulty(HardcoreMode::Madness) == 2);
	CHECK(hardcoreModeDifficulty(HardcoreMode::Custom) == 3);

	// Missing/disabled [HARDCORE] settings mean Normal (default 0).
	CHECK(parseHardcoreMode("", "") == HardcoreMode::Normal);
	CHECK(parseHardcoreMode("0", "0") == HardcoreMode::Normal);
	CHECK(parseHardcoreMode("false", "3") == HardcoreMode::Normal);
	CHECK(parseHardcoreMode("off", "2") == HardcoreMode::Normal);
	CHECK(parseHardcoreMode("no", "1") == HardcoreMode::Normal);
	CHECK(parseHardcoreMode("1", "0") == HardcoreMode::Expert);
	CHECK(parseHardcoreMode("1", "1") == HardcoreMode::Master);
	CHECK(parseHardcoreMode("1", "2") == HardcoreMode::Madness);
	CHECK(parseHardcoreMode("1", "3") == HardcoreMode::Custom);
	CHECK(parseHardcoreMode("true", "2") == HardcoreMode::Madness);
	CHECK(parseHardcoreMode("1", "9") == HardcoreMode::Custom);
	CHECK(parseHardcoreMode("1", "bad") == HardcoreMode::Expert);
	CHECK(parseHardcoreMode(" 1 ", " 1 ") == HardcoreMode::Master);

	CHECK(nextHardcoreMode(HardcoreMode::Normal) == HardcoreMode::Expert);
	CHECK(nextHardcoreMode(HardcoreMode::Expert) == HardcoreMode::Master);
	CHECK(nextHardcoreMode(HardcoreMode::Master) == HardcoreMode::Madness);
	CHECK(nextHardcoreMode(HardcoreMode::Madness) == HardcoreMode::Custom);
	CHECK(nextHardcoreMode(HardcoreMode::Custom) == HardcoreMode::Normal);

	// INIT_MOD's 27 [HARDCORE] defaults used for the Custom preset.
	const auto& defaults = hardcoreIniDefaults();
	CHECK(defaults.size() == 27);
	std::set<std::string> keys;
	bool sawDifficulty = false, sawHp = false, sawWeak = false, sawFell = false;
	for (const HardcoreIniDefault& d : defaults) {
		CHECK(d.key != nullptr && *d.key);
		CHECK(d.value != nullptr);
		CHECK(keys.insert(d.key).second);
		if (std::string_view(d.key) == "Hardcore_Difficulty") {
			sawDifficulty = true;
			CHECK(std::string_view(d.value) == "0");
		}
		if (std::string_view(d.key) == "Hardcore_HPPerLevel") {
			sawHp = true;
			CHECK(std::string_view(d.value) == "5");
		}
		if (std::string_view(d.key) == "HardCore_WeakPartyMember") {
			sawWeak = true;
			CHECK(std::string_view(d.value) == "1");
		}
		if (std::string_view(d.key) == "HardCore_Enemy_FellDown_Buff") {
			sawFell = true;
			CHECK(std::string_view(d.value) == "0");
		}
	}
	CHECK(sawDifficulty && sawHp && sawWeak && sawFell);
}

static void testContentProfileAndSaveCompat() {
	using namespace g3::og;

	// Profile names / enum sanity.
	CHECK(std::string_view(contentProfileName(ContentProfile::Gothic1)) == "Gothic1");
	CHECK(std::string_view(contentProfileName(ContentProfile::Gothic2)) == "Gothic2");
	CHECK(std::string_view(contentProfileName(ContentProfile::Archolos1)) == "Archolos1.2.11");
	CHECK(std::string_view(contentProfileName(ContentProfile::Archolos2)) == "Archolos2.0");
	CHECK(std::string_view(contentProfileName(ContentProfile::Unknown)) == "Unknown");

	// GAME:StepBackTurnToEnemy: absent/empty = original default 1.
	CHECK(parseStepBackTurnToEnemy(""));
	CHECK(parseStepBackTurnToEnemy("   "));
	CHECK(parseStepBackTurnToEnemy("1"));
	CHECK(parseStepBackTurnToEnemy("true"));
	CHECK(!parseStepBackTurnToEnemy("0"));
	CHECK(!parseStepBackTurnToEnemy(" 0 "));
	CHECK(!parseStepBackTurnToEnemy("false"));
	CHECK(!parseStepBackTurnToEnemy("FALSE"));
	CHECK(!parseStepBackTurnToEnemy("off"));
	CHECK(parseStepBackTurnToEnemy("2"));

	SaveContentMeta meta;
	CHECK(meta.magic == kSaveContentMetaMagic);
	CHECK(meta.version == kSaveContentMetaVersion);
	CHECK(meta.profile == 0 && meta.hardcore == 0 && meta.initialHardcore == 0);
	CHECK(meta.displayWorld[0] == '\0');

	// Legacy slots without meta/content: G1/G2/1.2.11 allowed with matching
	// header game, Archolos 2.0 rejects (must not silently load as 1.2.11).
	SaveCompatResult r = checkSaveCompatibility(false, meta, 2, 55, ContentProfile::Archolos2, 101, false);
	CHECK(!r.compatible);
	CHECK(r.reason.find("incompatible") != std::string::npos);
	CHECK(r.reason.find("old save") != std::string::npos);
	CHECK(checkSaveCompatibility(false, meta, 1, 55, ContentProfile::Gothic1, 0, false).compatible);
	CHECK(!checkSaveCompatibility(false, meta, 2, 55, ContentProfile::Gothic1, 0, false).compatible);
	CHECK(checkSaveCompatibility(false, meta, 2, 55, ContentProfile::Gothic2, 0, false).compatible);
	CHECK(!checkSaveCompatibility(false, meta, 1, 55, ContentProfile::Gothic2, 0, false).compatible);
	CHECK(checkSaveCompatibility(false, meta, 2, 55, ContentProfile::Archolos1, 23, false).compatible);

	SaveContentMeta a2;
	a2.profile = uint8_t(ContentProfile::Archolos2);
	a2.gameVersion = 101;
	CHECK(checkSaveCompatibility(true, a2, 2, 55, ContentProfile::Archolos2, 101, false).compatible);
	r = checkSaveCompatibility(true, a2, 2, 55, ContentProfile::Archolos2, 101, true);
	CHECK(!r.compatible && r.reason.find("Hardcore") != std::string::npos);

	SaveContentMeta hc = a2;
	hc.hardcore = 1;
	hc.initialHardcore = 1;
	CHECK(checkSaveCompatibility(true, hc, 2, 55, ContentProfile::Archolos2, 101, true).compatible);
	CHECK(!checkSaveCompatibility(true, hc, 2, 55, ContentProfile::Archolos2, 101, false).compatible);
	CHECK(!checkSaveCompatibility(true, a2, 2, 55, ContentProfile::Archolos2, 101, true).compatible);

	CHECK(!checkSaveCompatibility(true, a2, 2, 55, ContentProfile::Archolos1, 23, false).compatible);
	SaveContentMeta a1;
	a1.profile = uint8_t(ContentProfile::Archolos1);
	a1.gameVersion = 23;
	CHECK(checkSaveCompatibility(true, a1, 2, 55, ContentProfile::Archolos1, 23, false).compatible);
	r = checkSaveCompatibility(true, a1, 2, 55, ContentProfile::Archolos2, 101, false);
	CHECK(!r.compatible && r.reason.find("content profile") != std::string::npos);

	SaveContentMeta a2v = a2;
	a2v.gameVersion = 100;
	r = checkSaveCompatibility(true, a2v, 2, 55, ContentProfile::Archolos2, 101, false);
	CHECK(!r.compatible && r.reason.find("content version") != std::string::npos);

	SaveContentMeta g2;
	g2.profile = uint8_t(ContentProfile::Gothic2);
	CHECK(checkSaveCompatibility(true, g2, 2, 55, ContentProfile::Gothic2, 0, false).compatible);
	CHECK(!checkSaveCompatibility(true, g2, 1, 55, ContentProfile::Gothic2, 0, false).compatible);
	CHECK(!checkSaveCompatibility(true, g2, 2, 55, ContentProfile::Gothic1, 0, false).compatible);
	CHECK(!checkSaveCompatibility(true, a2, 2, 55, ContentProfile::Unknown, 101, false).compatible);
	CHECK(!checkSaveCompatibility(true, g2, 1, 55, ContentProfile::Unknown, 0, false).compatible);

	// Atomic save replacement: failed rename keeps old slot and removes tmp;
	// successful rename replaces old and removes backup.
	std::error_code ec;
	const std::filesystem::path dir =
	    std::filesystem::temp_directory_path(ec) / "g3ds_atomic_save_test";
	std::filesystem::remove_all(dir, ec);
	std::filesystem::create_directories(dir, ec);
	const std::string finalPath = (dir / "slot.sav").string();
	const std::string tmpPath = finalPath + ".tmp";
	const std::string bakPath = finalPath + ".bak";
	auto writeFile = [](const std::string& path, const char* text) {
		std::ofstream o(path, std::ios::binary | std::ios::trunc);
		o << text;
	};
	auto readFile = [](const std::string& path) {
		std::ifstream i(path, std::ios::binary);
		return std::string((std::istreambuf_iterator<char>(i)), std::istreambuf_iterator<char>());
	};

	writeFile(finalPath, "old");
	CHECK(!replaceSaveFileAtomically(tmpPath, finalPath));
	CHECK(readFile(finalPath) == "old");
	CHECK(!std::filesystem::exists(tmpPath));
	CHECK(!std::filesystem::exists(bakPath));

	writeFile(tmpPath, "new");
	CHECK(replaceSaveFileAtomically(tmpPath, finalPath));
	CHECK(!std::filesystem::exists(tmpPath));
	CHECK(!std::filesystem::exists(bakPath));
	CHECK(readFile(finalPath) == "new");

	std::filesystem::remove_all(dir, ec);
}

static void testCreditsVideoMusicHelpers() {
	using namespace g3::og;

	// --- GAME:subTitles / GAME:playVideos flags (default enabled) ---
	CHECK(parseSubTitlesSetting(""));
	CHECK(parseSubTitlesSetting("   "));
	CHECK(parseSubTitlesSetting("1"));
	CHECK(!parseSubTitlesSetting("0"));
	CHECK(!parseSubTitlesSetting(" 0 "));
	CHECK(!parseSubTitlesSetting("false"));
	CHECK(!parseSubTitlesSetting("FALSE"));
	CHECK(!parseSubTitlesSetting("off"));
	CHECK(!parseSubTitlesSetting("no"));
	CHECK(parseSubTitlesSetting("2"));
	CHECK(parsePlayVideosSetting(""));
	CHECK(parsePlayVideosSetting("1"));
	CHECK(!parsePlayVideosSetting("0"));
	CHECK(!parsePlayVideosSetting("false"));

	// --- pending credits/video queues ---
	clearCreditsRequests();
	CHECK(pendingCreditsCount() == 0);
	CreditsScreen sc = CreditsScreen::Base;
	CHECK(!takeCreditsRequest(sc));
	CHECK(mapCreditsScreen("MENU_CREDITS_MOTD", sc) && sc == CreditsScreen::Motd);
	CHECK(mapCreditsScreen("MENU_CREDITS_BASE", sc) && sc == CreditsScreen::Base);
	CHECK(mapCreditsScreen("credits/stxt/motd", sc) && sc == CreditsScreen::Motd);
	CHECK(mapCreditsScreen("credits/stxt/base", sc) && sc == CreditsScreen::Base);
	CHECK(mapCreditsScreen("CREDITSMODOFTHEDECADE.STXT", sc) && sc == CreditsScreen::Motd);
	CHECK(mapCreditsScreen("CREDITS.STXT", sc) && sc == CreditsScreen::Base);
	CHECK(!mapCreditsScreen("MENU_MAIN", sc));
	CHECK(!requestCredits("MENU_UNKNOWN"));
	CHECK(requestCredits("MENU_CREDITS_MOTD"));
	CHECK(requestCredits("MENU_CREDITS_BASE"));
	CHECK(pendingCreditsCount() == 2);
	CHECK(takeCreditsRequest(sc) && sc == CreditsScreen::Motd);
	CHECK(takeCreditsRequest(sc) && sc == CreditsScreen::Base);
	CHECK(!takeCreditsRequest(sc));
	requestStartCredits();
	CHECK(pendingCreditsCount() == 2);
	CHECK(takeCreditsRequest(sc) && sc == CreditsScreen::Motd);
	CHECK(takeCreditsRequest(sc) && sc == CreditsScreen::Base);
	CHECK(pendingCreditsCount() == 0);
	clearCreditsRequests();
	CHECK(std::string_view(creditsScreenAsset(CreditsScreen::Motd)) == "credits/stxt/motd");
	CHECK(std::string_view(creditsScreenAsset(CreditsScreen::Base)) == "credits/stxt/base");

	clearVideoRequests();
	requestVideoPlayback("OutroKm.bik");
	requestVideoPlayback("   ");
	requestVideoPlayback("IntroKm.bik");
	CHECK(pendingVideoRequests() == 2);
	std::string vname;
	CHECK(takeVideoRequest(vname) && vname == "OutroKm.bik");
	CHECK(takeVideoRequest(vname) && vname == "IntroKm.bik");
	CHECK(!takeVideoRequest(vname));
	clearVideoRequests();

	// --- music track stem / override bridge ---
	CHECK(musicTrackStem("43", "") == "43");
	CHECK(musicTrackStem("34A.OGA", "") == "34a");
	CHECK(musicTrackStem("02.oga", "MENU_02") == "02");
	CHECK(musicTrackStem("", "CREDITS") == "43");
	CHECK(musicTrackStem("", "CREDITS_MYRTANYBRZAK") == "34a");
	CHECK(musicTrackStem("", "CREDITS_GOTHICPIANO") == "42");
	CHECK(musicTrackStem("", "CR1_DAY_STD") == "43");
	CHECK(musicTrackStem("", "CR2_DAY_STD") == "34a");
	CHECK(musicTrackStem("", "CR3_DAY_STD") == "42");
	CHECK(musicTrackStem("", "UNKNOWN_TRACK").empty());
	resetMusicOverrideState();
	MusicOverrideCommand m0 = musicOverrideSnapshot();
	CHECK(!m0.active);
	publishMusicOverride(true, "TAVERN_MYRTANADREAM_48", "48");
	MusicOverrideCommand m1 = musicOverrideSnapshot();
	CHECK(m1.serial != m0.serial);
	CHECK(m1.active && m1.trackName == "TAVERN_MYRTANADREAM_48" && m1.trackFile == "48");
	publishMusicOverride(false, {}, {});
	MusicOverrideCommand m2 = musicOverrideSnapshot();
	CHECK(m2.serial != m1.serial);
	CHECK(!m2.active && m2.trackName.empty() && m2.trackFile.empty());
	resetMusicOverrideState();

	// --- SubRip parser (BOM, CRLF/LF, multiline, malformed) ---
	int64_t ts = 0;
	CHECK(parseSrtTimestamp("00:00:01,250", ts) && ts == 1250);
	CHECK(parseSrtTimestamp("01:02:03,004", ts) && ts == 3723004);
	CHECK(parseSrtTimestamp("00:00:04.500", ts) && ts == 4500);
	CHECK(parseSrtTimestamp("2:03:04,5", ts) && ts == 7384500);
	CHECK(!parseSrtTimestamp("bad", ts));
	CHECK(!parseSrtTimestamp("00:60:00,000", ts));
	CHECK(!parseSrtTimestamp("00:00:99,000", ts));

	const char srtBytes[] =
	    "\xEF\xBB\xBF"
	    "1\r\n"
	    "00:00:01,250 --> 00:00:03,500\r\n"
	    "Line one\r\n"
	    "Line two\r\n"
	    "\r\n"
	    "2\n"
	    "00:00:04.000 --> 00:00:05.125\n"
	    "$INTRO_SUBTITLE_1\n"
	    "\n";
	const auto cues = parseSrt(srtBytes);
	CHECK(cues.size() == 2);
	if (cues.size() == 2) {
		CHECK(cues[0].startMs == 1250 && cues[0].endMs == 3500);
		CHECK(cues[0].text == "Line one\nLine two");
		CHECK(cues[1].startMs == 4000 && cues[1].endMs == 5125);
		CHECK(cues[1].text == "$INTRO_SUBTITLE_1");
		CHECK(findSubtitleCue(cues, 1249) == nullptr);
		CHECK(findSubtitleCue(cues, 1250) == &cues[0]);
		CHECK(findSubtitleCue(cues, 3500) == &cues[0]);
		CHECK(findSubtitleCue(cues, 3501) == nullptr);
		CHECK(findSubtitleCue(cues, 4500) == &cues[1]);
		CHECK(findSubtitleCue(cues, 9000) == nullptr);
	}
	const auto badSrt = parseSrt(
	    "1\nnot a timestamp\nx\n\n"
	    "2\n00:00:01,000 --> 00:00:02,000\ntext\n\n"
	    "3\n00:00:05,000 --> 00:00:04,000\nreversed\n");
	CHECK(badSrt.size() == 1);
	if (!badSrt.empty()) CHECK(badSrt[0].text == "text");
	CHECK(parseSrt("").empty());
	CHECK(parseSrt("garbage\r\n\r\n").empty());

	// --- $TOKEN substitution with raw fallback ---
	SubtitleSymbolLookup lookup = [](std::string_view name, std::string& out) -> bool {
		if (name == "INTRO_SUBTITLE_1") { out = "The Kingdom"; return true; }
		if (name == "EMPTY_TEXT") { out.clear(); return true; }
		return false;
	};
	CHECK(resolveSubtitleTokens("$INTRO_SUBTITLE_1", lookup) == "The Kingdom");
	CHECK(resolveSubtitleTokens("$MISSING_SYMBOL", lookup) == "$MISSING_SYMBOL");
	CHECK(resolveSubtitleTokens("$EMPTY_TEXT", lookup) == "$EMPTY_TEXT");
	CHECK(resolveSubtitleTokens("A $INTRO_SUBTITLE_1 B", lookup) == "A The Kingdom B");
	CHECK(resolveSubtitleTokens("$", lookup) == "$");
	CHECK(resolveSubtitleTokens("$$INTRO_SUBTITLE_1", lookup) == "$The Kingdom");
	CHECK(resolveSubtitleTokens("plain text", lookup) == "plain text");
	CHECK(resolveVmSubtitleTokens(nullptr, "$INTRO_SUBTITLE_1") == "$INTRO_SUBTITLE_1");

	CHECK(subtitleAssetForVideo("IntroKm.bik") == "video/srt/introkm");
	CHECK(subtitleAssetForVideo("C:\\Videos\\OUTROKM.BIK") == "video/srt/outrokm");
	CHECK(subtitleAssetForVideo("introkm") == "video/srt/introkm");
	CHECK(subtitleAssetForVideo("").empty());

	// --- STXT parser ---
	CHECK(stxtParseColor("FFFFFFFF") == 0xFFFFFFFFu);
	CHECK(stxtParseColor("80FF8000") == 0xFF800080u);
	CHECK(stxtParseColor("FF0000") == 0xFF0000FFu);
	CHECK(stxtParseColor("xyz") == 0);
	CHECK(stxtParseColor("123") == 0);
	CHECK(stxtAssetStem("FONT_CREDITS_HEADING.TGA") == "font_credits_heading");
	CHECK(stxtAssetStem("Textures/Foo.TGA") == "foo");
	CHECK(stxtAssetStem("FinalBoard_City_Think.tga") == "finalboard_city_think");

	const std::string stxt =
	    "/* available tags [font=blubb.tga] [image=img_blubb.tga] */\r\n"
	    "[font=FONT_CREDITS_HEADING2.TGA]TITLE[font\\]\r\n"
	    "[format=left]\r\n"
	    "[color=80FF8000]Color text[color\\]\r\n"
	    "[font\\]\r\n"
	    "[format\\]\r\n"
	    "[image=credits_logo_01.tga]\r\n"
	    "[background=Loa_03.tga]\r\n"
	    "[background=clear]\r\n"
	    "[space=page]\r\n"
	    "[space=4096]\r\n"
	    "[card=2560]Card body[card\\]\r\n"
	    "[columns=3]A\r\nB\r\nC\r\n[columns\\]\r\n"
	    "[music=CR1_DAY_STD]M[music\\]\r\n"
	    "[track=dialog.wav]\r\n"
	    "Text \xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82\r\n"
	    "\r\n"
	    "unbalanced [font\r\n"
	    "[bogus=1]\r\n";
	const StxtDocument doc = parseStxt(stxt);
	CHECK(doc.errors >= 2);
	bool sawTitle = false, sawColor = false, sawImage = false, sawBgLoa = false, sawBgClear = false;
	bool sawPage = false, sawSpace4096 = false, sawCardStart = false, sawCardEnd = false;
	bool sawCardBody = false, sawColumns3 = false, sawColumnsEnd = false, sawCyrillic = false;
	bool sawMusicOpen = false, sawMusicClose = false, sawTrack = false;
	for (const StxtLine& l : doc.lines) {
		const std::string_view t = doc.text(l);
		if (l.kind == StxtLine::Text && t == "TITLE") {
			sawTitle = true;
			CHECK(l.font == StxtFont::Heading2);
			CHECK(l.align == StxtAlign::Center);
			CHECK(l.color == 0xFFFFFFFFu);
		}
		if (l.kind == StxtLine::Text && t == "Color text") {
			sawColor = true;
			CHECK(l.align == StxtAlign::Left);
			CHECK(l.color == 0xFF800080u);
		}
		if (l.kind == StxtLine::Image && t == "credits_logo_01.tga") sawImage = true;
		if (l.kind == StxtLine::Background && t == "Loa_03.tga") sawBgLoa = true;
		if (l.kind == StxtLine::Background && t == "clear") sawBgClear = true;
		if (l.kind == StxtLine::Space && l.page) sawPage = true;
		if (l.kind == StxtLine::Space && !l.page && l.value == 4096) sawSpace4096 = true;
		if (l.kind == StxtLine::CardStart && l.value == 2560) sawCardStart = true;
		if (l.kind == StxtLine::CardEnd) sawCardEnd = true;
		if (l.kind == StxtLine::Text && t == "Card body") sawCardBody = true;
		if (l.kind == StxtLine::ColumnsStart && l.columns == 3) sawColumns3 = true;
		if (l.kind == StxtLine::ColumnsEnd) sawColumnsEnd = true;
		if (l.kind == StxtLine::Text && t == "Text \xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82")
			sawCyrillic = true;
		if (l.kind == StxtLine::Music && !l.closeTag && t == "CR1_DAY_STD") sawMusicOpen = true;
		if (l.kind == StxtLine::Music && l.closeTag) sawMusicClose = true;
		if (l.kind == StxtLine::Track && t == "dialog.wav") sawTrack = true;
	}
	CHECK(sawTitle && sawColor && sawImage && sawBgLoa && sawBgClear);
	CHECK(sawPage && sawSpace4096 && sawCardStart && sawCardEnd && sawCardBody);
	CHECK(sawColumns3 && sawColumnsEnd && sawCyrillic);
	CHECK(sawMusicOpen && sawMusicClose && sawTrack);
	for (const StxtLine& l : doc.lines) {
		if (l.kind == StxtLine::Text) {
			CHECK(doc.text(l).find("blubb") == std::string_view::npos);
			CHECK(doc.text(l).find("available tags") == std::string_view::npos);
		}
	}

	// Optional real Archolos media files (set KM_MEDIA_DIR to km_mods_extracted).
	if (const char* dir = std::getenv("KM_MEDIA_DIR")) {
		auto readAll = [](const std::string& path) -> std::string {
			std::ifstream in(path, std::ios::binary);
			return std::string((std::istreambuf_iterator<char>(in)),
			                   std::istreambuf_iterator<char>());
		};
		const std::string d(dir);
		const std::string base = readAll(d + "/KM_Credits___WORK_DATA_CREDITS.STXT");
		const std::string motd = readAll(d + "/KM_Credits___WORK_DATA_CREDITSMODOFTHEDECADE.STXT");
		if (!base.empty()) {
			const StxtDocument bd = parseStxt(base);
			CHECK(bd.lines.size() > 1200);
			CHECK(bd.errors == 0);
			bool cols = false, page = false, img = false;
			for (const StxtLine& l : bd.lines) {
				if (l.kind == StxtLine::ColumnsStart && l.columns == 3) cols = true;
				if (l.kind == StxtLine::Space && l.page) page = true;
				if (l.kind == StxtLine::Image) img = true;
			}
			CHECK(cols && page && img);
		}
		if (!motd.empty()) {
			const StxtDocument md = parseStxt(motd);
			CHECK(md.lines.size() > 1800);
			CHECK(md.errors == 0);
		}
		const std::string intro = readAll(d + "/KM_Videos___WORK_DATA_VIDEO_INTROKM.SRT");
		const std::string outro = readAll(d + "/KM_Videos___WORK_DATA_VIDEO_OUTROKM.SRT");
		if (!intro.empty()) {
			const auto ic = parseSrt(intro);
			CHECK(ic.size() == 18);
			if (!ic.empty()) {
				CHECK(ic[0].startMs == 11557 && ic[0].text == "$INTRO_SUBTITLE_1");
				CHECK(ic.back().endMs == 148638 && ic.back().text == "$INTRO_SUBTITLE_18");
			}
		}
		if (!outro.empty()) {
			const auto oc = parseSrt(outro);
			CHECK(oc.size() == 4);
			if (!oc.empty()) {
				CHECK(oc[0].startMs == 1295 && oc[0].text == "$OUTRO_SUBTITLE_1");
				CHECK(oc.back().endMs == 16501 && oc.back().text == "$OUTRO_SUBTITLE_4");
			}
		}
	}
}

static void testArcholos2Startup(const std::vector<char>& bytes) {
	using namespace g3::og;
	Script script;
	if (!script.loadMemory(bytes.data(), bytes.size(), false, true)) {
		CHECK(false);
		return;
	}
	auto& vm = script.vm();

	// Mock the Windows-only / engine side while running the real 2.0 DAT wrappers.
	std::vector<std::string> fatals;
	ArcholosGothOptions opts;
	int loadCalls = 0;
	std::string loadedName;
	std::vector<std::string> procNames;
	int lastErrorCalls = 0;
	std::vector<uint32_t> cdeclAddrs;
	std::vector<int> intParams;
	int initFeaturesGamestart = 0;
	int initFeaturesAlways = 0;
	int memInfoCalls = 0;

	vm.override_function("MEM_FATAL", std::function<void(std::string_view)>([&](std::string_view msg) {
		fatals.emplace_back(msg);
	}));
	vm.override_function("ISGOTHIC", std::function<int()>([]() { return 1; })); // G2/Archolos
	vm.override_function("MEM_INITALL", std::function<void()>([]() {}));
	vm.override_function("LOADLIBRARY", std::function<int(std::string_view)>([&](std::string_view name) {
		++loadCalls;
		loadedName = std::string(name);
		return int(kKmLibLoadLibraryResult);
	}));
	vm.override_function("GETPROCADDRESS",
	                     std::function<int(int, std::string_view)>([&](int module, std::string_view name) {
		                     procNames.emplace_back(name);
		                     CHECK(module == int(kKmLibLoadLibraryResult));
		                     return int(kmlibProcAddress(name));
	                     }));
	vm.override_function("WIN_GETLASTERROR", std::function<int()>([&]() {
		++lastErrorCalls;
		return 0;
	}));
	vm.override_function("CALL__CDECL", std::function<void(int)>([&](int addr) {
		cdeclAddrs.push_back(uint32_t(addr));
		CHECK(addr != 0);
	}));
	vm.override_function("CALL_INTPARAM", std::function<void(int)>([&](int v) { intParams.push_back(v); }));
	vm.override_function("PRINTD", std::function<void(std::string_view)>([](std::string_view) {}));
	vm.override_function("_PM_INSTNAME", std::function<std::string(int)>([](int) { return std::string("TRACK"); }));
	vm.override_function("MEM_GetGothOpt",
	                     std::function<std::string(std::string_view, std::string_view)>(
	                         [&](std::string_view s, std::string_view o) { return opts.get(s, o); }));
	vm.override_function("MEM_GothOptSectionExists", std::function<int(std::string_view)>(
	                                                     [&](std::string_view s) {
		                                                     return opts.sectionExists(s) ? 1 : 0;
	                                                     }));
	vm.override_function("MEM_GothOptExists",
	                     std::function<int(std::string_view, std::string_view)>(
	                         [&](std::string_view s, std::string_view o) {
		                         return opts.optionExists(s, o) ? 1 : 0;
	                         }));
	vm.override_function("MEM_SetGothOpt",
	                     std::function<void(std::string_view, std::string_view, std::string_view)>(
	                         [&](std::string_view s, std::string_view o, std::string_view v) {
		                         opts.set(s, o, v);
	                         }));
	vm.override_function("MEM_INFO", std::function<void(std::string_view)>([&](std::string_view) {
		++memInfoCalls;
	}));
	vm.override_function("STR_TOINT", std::function<int(std::string_view)>([&](std::string_view s) {
		return std::atoi(std::string(s).c_str());
	}));
	vm.override_function("I2S", std::function<std::string(int)>([&](int v) { return std::to_string(v); }));
	vm.override_function("CS2",
	                     std::function<std::string(std::string_view, std::string_view)>(
	                         [&](std::string_view a, std::string_view b) {
		                         return std::string(a) + std::string(b);
	                         }));
	vm.override_function("MEMORYPROTECTIONOVERRIDE", std::function<void(int, int)>([](int, int) {}));
	vm.override_function("MEM_WRITEINT", std::function<void(int, int)>([](int, int) {}));
	vm.override_function("INIT_FEATURES_GAMESTART", std::function<void()>([&]() { ++initFeaturesGamestart; }));
	vm.override_function("INIT_FEATURES_ALWAYS", std::function<void()>([&]() { ++initFeaturesAlways; }));
	vm.override_function("B_INITMONSTERATTITUDES", std::function<void()>([]() {}));
	vm.override_function("B_INITGUILDATTITUDES", std::function<void()>([]() {}));
	vm.override_function("B_INITNPCGLOBALS", std::function<void()>([]() {}));
	vm.override_function("APPLYRETROFIXES", std::function<void(int, int)>([](int, int) {}));

	auto setInt = [&](const char* name, int v) {
		auto* s = vm.find_symbol_by_name(name);
		CHECK(s != nullptr);
		if (s) s->set_int(v);
	};
	auto getInt = [&](const char* name) -> int {
		auto* s = vm.find_symbol_by_name(name);
		CHECK(s != nullptr);
		return s ? s->get_int() : 0;
	};

	// 1. Without ARCHOLOSPATCHESAPPLIED, INIT_MOD takes MEM_FATAL(ERROR_UNION).
	fatals.clear();
	loadCalls = 0;
	cdeclAddrs.clear();
	setInt("ARCHOLOSPATCHESAPPLIED", 0);
	setInt("HARDCORE", 0);
	setInt("INIT_MOD.ONCE", 0);
	vm.call_function<void>("INIT_MOD");
	CHECK(fatals.size() == 1);
	if (!fatals.empty()) CHECK(fatals[0].find("Union patches") != std::string::npos);
	CHECK(loadCalls == 0);
	CHECK(cdeclAddrs.empty());

	// 2. With the marker, INIT_MOD runs INIT_KMLIB/KMLIB_INITIALIZEMENU without fatal.
	fatals.clear();
	loadCalls = 0;
	procNames.clear();
	cdeclAddrs.clear();
	opts.clearMemory();
	setInt("ARCHOLOSPATCHESAPPLIED", 1);
	setInt("HARDCORE", 0);
	setInt("INIT_MOD.ONCE", 0);
	vm.call_function<void>("INIT_MOD");
	CHECK(fatals.empty());
	CHECK(loadCalls == 1);
	CHECK(loadedName == "KmLib.dll");
	CHECK(!procNames.empty() && procNames[0] == "InitializeMenu");
	CHECK(cdeclAddrs.size() == 1);
	CHECK(cdeclAddrs[0] == kmlibExportAddress(KmLibExport::InitializeMenu));
	CHECK(lastErrorCalls == 0);
	CHECK(getInt("_KMLIBHNDL") != 0);
	CHECK(opts.writeCount() == 0);

	// 3. HARDCORE=1: the DAT writes the 27 OPT defaults only when the
	// [HARDCORE] section is absent; an existing section keeps user values.
	setInt("INIT_MOD.ONCE", 0);
	setInt("HARDCORE", 1);
	opts.clearMemory();
	const size_t beforeWrites = opts.writeCount();
	fatals.clear();
	loadCalls = 0;
	procNames.clear();
	cdeclAddrs.clear();
	vm.call_function<void>("INIT_MOD");
	CHECK(fatals.empty());
	CHECK(opts.writeCount() - beforeWrites == 27);
	CHECK(opts.get("HARDCORE", "Hardcore_HPPerLevel") == "5");
	CHECK(opts.get("HARDCORE", "Hardcore_MPPerLevel") == "1");
	CHECK(opts.get("HARDCORE", "HardCore_Enemy_HP_Low") == "1");
	CHECK(opts.get("HARDCORE", "HardCore_Enemy_DMG_Low") == "1");
	CHECK(opts.get("HARDCORE", "HardCore_BiggerPMDebts") == "1");
	CHECK(opts.get("HARDCORE", "HardCore_WeakPartyMember") == "1");
	CHECK(opts.sectionExists("HARDCORE"));
	// Existing section: no overwrite, no extra writes.
	const size_t writesAfterDefaults = opts.writeCount();
	opts.set("HARDCORE", "HardCore_Enemy_HP_Low", "0");
	const size_t writesBeforeSecond = opts.writeCount();
	setInt("INIT_MOD.ONCE", 0);
	vm.call_function<void>("INIT_MOD");
	CHECK(fatals.empty());
	CHECK(opts.writeCount() == writesBeforeSecond);
	CHECK(opts.get("HARDCORE", "HardCore_Enemy_HP_Low") == "0");
	(void)writesAfterDefaults;

	// 4. KmLib gamestart/always wrappers + STARTMENUS/credits wrappers.
	fatals.clear();
	procNames.clear();
	cdeclAddrs.clear();
	vm.call_function<void>("KMLIB_INITIALIZEGAMESTART");
	CHECK(fatals.empty());
	CHECK(!procNames.empty() && procNames.back() == "InitializeGamestart");
	CHECK(!cdeclAddrs.empty() && cdeclAddrs.back() == kmlibExportAddress(KmLibExport::InitializeGamestart));
	procNames.clear();
	cdeclAddrs.clear();
	vm.call_function<void>("KMLIB_INITIALIZEALWAYS");
	CHECK(fatals.empty());
	CHECK(!procNames.empty() && procNames.back() == "InitializeAlways");
	CHECK(!cdeclAddrs.empty() && cdeclAddrs.back() == kmlibExportAddress(KmLibExport::InitializeAlways));
	fatals.clear();
	cdeclAddrs.clear();
	vm.call_function<void>("STARTMENUS", std::string_view("MENU_CREDITS_MOTD"));
	vm.call_function<void>("STARTCREDITS");
	vm.call_function<void>("STARTFINALBOARDSCREDITS");
	CHECK(fatals.empty());

	// 5. INIT_GAMESTART (feature body mocked) -> KMLIB_INITIALIZEGAMESTART ran.
	fatals.clear();
	procNames.clear();
	cdeclAddrs.clear();
	vm.call_function<void>("INIT_GAMESTART");
	CHECK(fatals.empty());
	CHECK(initFeaturesGamestart == 1);
	CHECK(!procNames.empty() && procNames.back() == "InitializeGamestart");
	CHECK(!cdeclAddrs.empty() && cdeclAddrs.back() == kmlibExportAddress(KmLibExport::InitializeGamestart));

	// 5b. INIT_ALWAYS (heavy world-side callees mocked) runs through the
	// KmLib wrapper and must not hit MEM_FATAL on a fresh game.
	fatals.clear();
	initFeaturesAlways = 0;
	setInt("_MOD_LOADED", 0);
	setInt("CURRENTGAMEVERSION", 101);
	setInt("HARDCORE", 0);
	setInt("HARDCORE_REBOUNDDAMAGE", 0);
	bool alwaysThrew = false;
	std::string alwaysError;
	try {
		vm.call_function<void>("INIT_ALWAYS");
	} catch (const std::exception& ex) {
		alwaysThrew = true;
		alwaysError = ex.what();
	} catch (...) {
		alwaysThrew = true;
		alwaysError = "unknown";
	}
	if (alwaysThrew) std::fprintf(stderr, "[test] INIT_ALWAYS threw: %s\n", alwaysError.c_str());
	CHECK(!alwaysThrew);
	CHECK(fatals.empty());
	CHECK(initFeaturesAlways == 1);

	// 6. STARTUP_GLOBAL: HARDCORE=0 is a no-op; Expert/Master/Madness/Custom
	// profiles work through [HARDCORE] Hardcore_Difficulty.
	fatals.clear();
	setInt("HARDCORE", 0);
	vm.call_function<void>("STARTUP_GLOBAL");
	CHECK(fatals.empty());
	setInt("HARDCORE", 1);
	setInt("STARTUP_GLOBAL.HARDCOREOPTIONSINITIALIZED", 0);
	opts.clearMemory();
	opts.set("HARDCORE", "Hardcore_Difficulty", "0");
	vm.call_function<void>("STARTUP_GLOBAL");
	CHECK(fatals.empty());
	CHECK(getInt("HARDCORE_DIFFICULTY") == 0);
	CHECK(getInt("HARDCORE_ENEMY_HP_LOW") == 1);
	CHECK(getInt("HARDCORE_HPPERLEVEL") == 10);
	setInt("STARTUP_GLOBAL.HARDCOREOPTIONSINITIALIZED", 0);
	opts.set("HARDCORE", "Hardcore_Difficulty", "1");
	vm.call_function<void>("STARTUP_GLOBAL");
	CHECK(fatals.empty());
	CHECK(getInt("HARDCORE_DIFFICULTY") == 1);
	CHECK(getInt("HARDCORE_ENEMY_HP_LOW") == 2);
	CHECK(getInt("HARDCORE_HPPERLEVEL") == 5);
	setInt("STARTUP_GLOBAL.HARDCOREOPTIONSINITIALIZED", 0);
	opts.set("HARDCORE", "Hardcore_Difficulty", "2");
	vm.call_function<void>("STARTUP_GLOBAL");
	CHECK(fatals.empty());
	CHECK(getInt("HARDCORE_DIFFICULTY") == 2);
	CHECK(getInt("HARDCORE_ENEMY_HP_LOW") == 3);
	setInt("STARTUP_GLOBAL.HARDCOREOPTIONSINITIALIZED", 0);
	opts.set("HARDCORE", "Hardcore_Difficulty", "3");
	opts.set("HARDCORE", "Hardcore_HPPerLevel", "7");
	opts.set("HARDCORE", "HardCore_Enemy_HP_Low", "2");
	vm.call_function<void>("STARTUP_GLOBAL");
	CHECK(fatals.empty());
	CHECK(getInt("HARDCORE_DIFFICULTY") == 3);
	CHECK(getInt("HARDCORE_HPPERLEVEL") == 7);
	CHECK(getInt("HARDCORE_ENEMY_HP_LOW") == 2);
	CHECK(memInfoCalls > 0);

	// 7. MUSIC_OVERRIDETRACK wrapper calls KMLib with non-zero sentinel.
	setInt("MUSIC_CURRENTOVERRIDE", 0);
	intParams.clear();
	cdeclAddrs.clear();
	fatals.clear();
	vm.call_function<void>("MUSIC_OVERRIDETRACK", 47239);
	CHECK(fatals.empty());
	CHECK(intParams.size() == 1 && intParams[0] == 47239);
	CHECK(cdeclAddrs.size() == 1 &&
	      cdeclAddrs[0] == kmlibExportAddress(KmLibExport::MusicSystemOverrideTrack));
	CHECK(getInt("MUSIC_CURRENTOVERRIDE") == 47239);
	cdeclAddrs.clear();
	fatals.clear();
	vm.call_function<void>("MUSIC_DISABLEOVERRIDE");
	CHECK(fatals.empty());
	CHECK(cdeclAddrs.size() == 1 &&
	      cdeclAddrs[0] == kmlibExportAddress(KmLibExport::MusicSystemDisableTrackOverride));
	CHECK(getInt("MUSIC_CURRENTOVERRIDE") == 0);

	// 8. Safe default external: missing PRINT/INFO_CLEARCHOICES returns void and
	// calls the callback once per distinct name.
	int missingCalls = 0;
	std::string missingName;
	installSafeDefaultExternal(vm, [&](std::string_view name) {
		++missingCalls;
		missingName = std::string(name);
	});
	CHECK(vm.find_symbol_by_name("PC_SQ505_BARREL_HIDE_BACK") != nullptr);
	vm.call_function<void>("PC_SQ505_BARREL_HIDE_BACK");
	vm.call_function<void>("PC_SQ505_BARREL_HIDE_BACK");
	CHECK(missingCalls == 1);
	CHECK(missingName == "INFO_CLEARCHOICES");
}

static void testArcholos2(g3::og::Script& script) {
	using namespace g3::og;
	auto& vm = script.vm();

	auto hero  = vm.allocate_instance<zenkit::INpc>("PC_HERO");
	auto self  = vm.allocate_instance<zenkit::INpc>("PC_HERO");
	auto other = vm.allocate_instance<zenkit::INpc>("PC_HERO");
	CHECK(hero != nullptr && self != nullptr && other != nullptr);
	if (!hero || !self || !other) return;

	auto* heroSym  = vm.find_symbol_by_name("HERO");
	auto* selfSym  = vm.find_symbol_by_name("SELF");
	auto* otherSym = vm.find_symbol_by_name("OTHER");
	CHECK(heroSym != nullptr && selfSym != nullptr && otherSym != nullptr);
	if (!heroSym || !selfSym || !otherSym) return;

	auto setInst = [](zenkit::DaedalusSymbol* sym, const std::shared_ptr<zenkit::INpc>& n) {
		if (sym) sym->set_instance(std::static_pointer_cast<zenkit::DaedalusInstance>(n));
	};
	setInst(heroSym, hero);

	struct State {
		int heroMode = 0;
		int selfMode = 0;
		int otherMode = 0;
		bool selfPlayer = false;
		bool otherPlayer = false;
	} st;

	vm.register_external("NPC_ISINFIGHTMODE",
	    std::function<int(std::shared_ptr<zenkit::INpc>, int)>(
	        [&](std::shared_ptr<zenkit::INpc> n, int mode) -> int {
		        if (!n) return 0;
		        int cur = 0;
		        if (n.get() == hero.get()) cur = st.heroMode;
		        else if (n.get() == self.get()) cur = st.selfMode;
		        else if (n.get() == other.get()) cur = st.otherMode;
		        return cur == mode ? 1 : 0;
	        }));
	vm.register_external("NPC_ISPLAYER",
	    std::function<int(std::shared_ptr<zenkit::INpc>)>(
	        [&](std::shared_ptr<zenkit::INpc> n) -> int {
		        if (!n) return 0;
		        if (n.get() == self.get()) return st.selfPlayer ? 1 : 0;
		        if (n.get() == other.get()) return st.otherPlayer ? 1 : 0;
		        return 0;
	        }));

	auto setInt = [&](const char* name, int v) {
		auto* s = vm.find_symbol_by_name(name);
		CHECK(s != nullptr);
		if (!s) return;
		s->set_int(v);
	};
	auto getInt = [&](const char* name) -> int {
		auto* s = vm.find_symbol_by_name(name);
		CHECK(s != nullptr);
		return s ? s->get_int() : 0;
	};
	auto setStr = [&](const char* name, std::string_view v) {
		auto* s = vm.find_symbol_by_name(name);
		CHECK(s != nullptr);
		if (s && s->type() == zenkit::DaedalusDataType::STRING) s->set_string(v);
	};

	// --- ARCHOLOSPATCHESAPPLIED (const INT = 0) ---
	auto* markerSym = vm.find_symbol_by_name("ARCHOLOSPATCHESAPPLIED");
	CHECK(markerSym != nullptr);
	ArcholosCompat compat(vm);
	CHECK(compat.hasSymbol("ARCHOLOSPATCHESAPPLIED"));
	CHECK(compat.hasSymbol("C_CANOPENINVENTORY"));
	CHECK(compat.applyPatchesMarker());
	CHECK(markerSym != nullptr && markerSym->get_int() == 1);

	// --- Archolos 2.0 Hardcore: HARDCORE is a bool flag, difficulty in
	// HARDCORE_DIFFICULTY; INITIALISHARDCORE is only set for a new game. ---
	CHECK(applyHardcoreModeToVm(vm, HardcoreMode::Normal, true));
	CHECK(getInt("HARDCORE") == 0);
	CHECK(getInt("HARDCORE_DIFFICULTY") == 0);
	CHECK(getInt("INITIALISHARDCORE") == 0);
	CHECK(applyHardcoreModeToVm(vm, HardcoreMode::Expert, true));
	CHECK(getInt("HARDCORE") == 1);
	CHECK(getInt("HARDCORE_DIFFICULTY") == 0);
	CHECK(getInt("INITIALISHARDCORE") == 1);
	CHECK(applyHardcoreModeToVm(vm, HardcoreMode::Custom, true));
	CHECK(getInt("HARDCORE") == 1);
	CHECK(getInt("HARDCORE_DIFFICULTY") == 3);
	CHECK(getInt("INITIALISHARDCORE") == 1);
	// Load path must not overwrite the saved INITIALISHARDCORE value.
	CHECK(applyHardcoreModeToVm(vm, HardcoreMode::Normal, false));
	CHECK(getInt("HARDCORE") == 0);
	CHECK(getInt("INITIALISHARDCORE") == 1);
	CHECK(applyHardcoreModeToVm(vm, HardcoreMode::Normal, true));
	CHECK(getInt("HARDCORE") == 0);
	CHECK(getInt("INITIALISHARDCORE") == 0);

	// --- DOCUMENTSREADSTATES is a mutable global INT[800], not an external;
	// GameScript::saveVar/loadVar persist it via the shared filter. ---
	auto* docStates = vm.find_symbol_by_name("DOCUMENTSREADSTATES");
	CHECK(docStates != nullptr);
	if (docStates != nullptr) {
		CHECK(docStates->type() == zenkit::DaedalusDataType::INT);
		CHECK(docStates->count() == 800);
		CHECK(!docStates->is_const());
		CHECK(!docStates->is_member());
		CHECK(!docStates->is_generated());
		CHECK(isVmVarSerializedBySaveVar(*docStates));
	}
	auto* maxDocs = vm.find_symbol_by_name("MAX_DOCUMENTSREADSTATES");
	CHECK(maxDocs != nullptr && maxDocs->get_int() == 800);

	// --- zLocalizedLogEntries: description text -> DAT symbol name -> text. ---
	CHECK(findVmStringSymbolByText(vm, "Blacksmithing") == "TOPIC_TALENTSMITH");
	CHECK(findVmStringSymbolByText(vm, "blacksmithing") == "TOPIC_TALENTSMITH");
	CHECK(findVmStringSymbolByText(vm, "").empty());
	CHECK(findVmStringSymbolByText(vm, "NO_SUCH_LOG_DESCRIPTION").empty());
	CHECK(resolveVmStringSymbol(vm, "TOPIC_TALENTSMITH", "fallback") == "Blacksmithing");
	CHECK(resolveVmStringSymbol(vm, "NO_SUCH_LOG_SYMBOL", "fallback") == "fallback");
	CHECK(resolveVmStringSymbol(vm, "", "fallback") == "fallback");
	CHECK(resolveVmStringSymbol(vm, "HARDCORE", "fallback") == "fallback");

	// --- C_CANOPENINVENTORY ---
	setInt("PLAYERFISTFIGHT", 0);
	setInt("PLAYERLOCKINVENTORY", 0);
	CHECK(compat.canOpenInventory());
	setInt("PLAYERFISTFIGHT", 1);
	CHECK(!compat.canOpenInventory());
	setInt("PLAYERFISTFIGHT", 0);
	setInt("PLAYERLOCKINVENTORY", 1);
	CHECK(!compat.canOpenInventory());
	setInt("PLAYERLOCKINVENTORY", 0);
	CHECK(compat.canOpenInventory());

	// --- C_CANSHOWMANABAR ---
	setInt("ALWAYSSHOWMANABAR", 0);
	st.heroMode = 0;
	CHECK(!compat.canShowManaBar(true));
	st.heroMode = 7; // FMODE_MAGIC
	CHECK(compat.canShowManaBar(false));
	st.heroMode = 0;
	setInt("ALWAYSSHOWMANABAR", 1);
	CHECK(compat.canShowManaBar(false));
	setInt("ALWAYSSHOWMANABAR", 0);

	// --- C_CANPROGRESSTIME + ISINCAMERA sync ---
	compat.setInCamera(false);
	CHECK(getInt("ISINCAMERA") == 0);
	CHECK(compat.canProgressTime(false));
	compat.setInCamera(true);
	CHECK(getInt("ISINCAMERA") == 1);
	CHECK(!compat.canProgressTime(true));
	compat.setInCamera(false);
	CHECK(compat.canProgressTime(true));

	// --- C_CANFOCUSNPC and SELF/OTHER scope restoration ---
	auto* selfSym2  = vm.find_symbol_by_name("SELF");
	auto* otherSym2 = vm.find_symbol_by_name("OTHER");
	setInst(selfSym2, other);
	setInst(otherSym2, hero);
	self->aivar[15] = 0;
	self->aivar[72] = 0;
	st.heroMode = 0;
	CHECK(compat.canFocusNpc(self, false));
	CHECK(selfSym2->get_instance().get() == other.get());
	CHECK(otherSym2->get_instance().get() == hero.get());

	self->aivar[15] = 1;
	CHECK(compat.canFocusNpc(self, false)); // unarmed: allowed
	st.heroMode = 2; // melee
	CHECK(!compat.canFocusNpc(self, false));
	st.heroMode = 7; // magic also blocked by AIVAR[15]
	CHECK(!compat.canFocusNpc(self, false));
	st.heroMode = 0;
	self->aivar[15] = 0;

	self->aivar[72] = 5;
	CHECK(!compat.canFocusNpc(self, false));
	for (int v = 6; v <= 10; ++v) {
		self->aivar[72] = v;
		st.heroMode = 0;
		CHECK(!compat.canFocusNpc(self, false));
		st.heroMode = 7;
		CHECK(compat.canFocusNpc(self, false));
	}
	self->aivar[72] = 1;
	st.heroMode = 0;
	CHECK(compat.canFocusNpc(self, false));

	// --- C_SHOWFOCUSBAR ---
	self->aivar[72] = 0;
	CHECK(compat.showFocusBar(self, false));
	self->aivar[72] = 1;
	CHECK(compat.showFocusBar(self, false));
	self->aivar[72] = 2;
	CHECK(!compat.showFocusBar(self, false));
	self->aivar[72] = 10;
	CHECK(!compat.showFocusBar(self, false));
	CHECK(selfSym2->get_instance().get() == other.get());
	CHECK(otherSym2->get_instance().get() == hero.get());

	// --- C_FORCEUNTRANSFORM (one-shot) / C_CANUNTRANSFORM ---
	setInt("SHOULDUNTRANSFORMFROMMONSTERBACKTOHERO", 0);
	setInt("BLOCKUNTRANSFORMFROMMONSTERBACKTOHERO", 0);
	CHECK(!compat.forceUntransform(true));
	CHECK(getInt("SHOULDUNTRANSFORMFROMMONSTERBACKTOHERO") == 0);
	CHECK(compat.canUntransform(false));
	setInt("BLOCKUNTRANSFORMFROMMONSTERBACKTOHERO", 1);
	CHECK(!compat.canUntransform(true));
	setInt("BLOCKUNTRANSFORMFROMMONSTERBACKTOHERO", 0);
	setInt("SHOULDUNTRANSFORMFROMMONSTERBACKTOHERO", 1);
	CHECK(compat.forceUntransform(false));
	CHECK(getInt("SHOULDUNTRANSFORMFROMMONSTERBACKTOHERO") == 0);
	CHECK(!compat.forceUntransform(true));

	// --- C_CANPARADEBLOCK ---
	setInst(selfSym2, hero);
	setInst(otherSym2, self);
	setInt("BOXINGBELTEQUIPPED", 1);
	setInt("MG102_PENTAGRAMTIME", 0);
	st.selfPlayer = true;
	st.selfMode = 1; // FMODE_FIST
	st.otherMode = 0;
	self->guild = 1;
	other->guild = 0;
	CHECK(compat.canParadeBlock(self, other, false));
	CHECK(selfSym2->get_instance().get() == hero.get());
	CHECK(otherSym2->get_instance().get() == self.get());

	setInt("BOXINGBELTEQUIPPED", 0);
	CHECK(compat.canParadeBlock(self, other, false));
	st.otherMode = 1;
	other->guild = 17;
	self->guild = 1;
	CHECK(!compat.canParadeBlock(self, other, false));
	self->guild = 20;
	CHECK(compat.canParadeBlock(self, other, false));
	self->guild = 1;
	setInt("MG102_PENTAGRAMTIME", 1);
	CHECK(!compat.canParadeBlock(self, other, false));
	setInt("MG102_PENTAGRAMTIME", 0);
	st.selfPlayer = false;
	st.selfMode = 2;
	st.otherMode = 0;
	CHECK(compat.canParadeBlock(self, other, false));

	// --- C_CANPARADEJUMP ---
	setInt("BOXINGBELTEQUIPPED", 0);
	setInt("MG102_PENTAGRAMTIME", 0);
	setInt("HARDCORE_IFRAMES", 0);
	setInt("HARDCORE", 0);
	st.selfPlayer = true;
	st.selfMode = 2; // FMODE_MELEE
	CHECK(compat.canParadeJump(self, other, false));
	st.selfMode = 1; // fist, no boxing belt
	CHECK(!compat.canParadeJump(self, other, false));
	setInt("BOXINGBELTEQUIPPED", 1);
	CHECK(compat.canParadeJump(self, other, false));
	setInt("BOXINGBELTEQUIPPED", 0);
	st.selfMode = 2;
	setInt("HARDCORE_IFRAMES", 1);
	setInt("HARDCORE", 1);
	CHECK(!compat.canParadeJump(self, other, false));
	setInt("HARDCORE_IFRAMES", 0);
	setInt("HARDCORE", 0);
	st.selfPlayer = false;
	CHECK(compat.canParadeJump(self, other, false));
	st.selfMode = 0;
	CHECK(!compat.canParadeJump(self, other, false));

	// OTHER == nullptr must not crash; fallback stays true.
	std::shared_ptr<zenkit::INpc> empty;
	setInt("BOXINGBELTEQUIPPED", 0);
	setInt("MG102_PENTAGRAMTIME", 0);
	setInt("HARDCORE_IFRAMES", 0);
	setInt("HARDCORE", 0);
	st.selfPlayer = true;
	st.selfMode = 2;
	setInst(selfSym2, hero);
	setInst(otherSym2, self);
	CHECK(compat.canParadeBlock(self, empty, true));
	CHECK(compat.canParadeJump(self, empty, true));
	CHECK(selfSym2->get_instance().get() == hero.get());
	CHECK(otherSym2->get_instance().get() == self.get());

	// --- GAME_KEYEVENT ---
	const char* handlers[] = {
	    "TORCH_KEYEVENT",
	    "SUMMONKILL_KEYEVENT",
	    "SUMMONPASSIVE_KEYEVENT",
	    "SUMMONATTACK_KEYEVENT",
	    "AMBIENTVOBS_KEYEVENT",
	    "ACROBATICONOFF_KEYEVENT",
	    "CRAFTINGVIEW_TABSWITCHER",
	};
	std::vector<int> got[7];
	for (int i = 0; i < 7; ++i) {
		vm.override_function(handlers[i], std::function<void(int)>([&, i](int key) { got[i].push_back(key); }));
	}
	int printed = 0;
	vm.override_function("PRINTD", std::function<void(std::string_view)>([&](std::string_view) { ++printed; }));

	setInt("GAME_KEYEVENT_BLOCK", 0);
	compat.gameKeyEvent(0x1234);
	for (int i = 0; i < 7; ++i) {
		CHECK(got[i].size() == 1);
		if (!got[i].empty()) CHECK(got[i].back() == 0x1234);
	}
	CHECK(printed == 0);

	for (auto& g : got) g.clear();
	setInt("GAME_KEYEVENT_BLOCK", 1);
	compat.gameKeyEvent(0x5678);
	for (int i = 0; i < 7; ++i) CHECK(got[i].empty());
	CHECK(printed == 1);
	setInt("GAME_KEYEVENT_BLOCK", 0);
	compat.gameKeyEvent(0);
	for (int i = 0; i < 7; ++i) CHECK(got[i].empty());

	// --- GETWORLDNAME prefixes/levels (override the string helper to avoid
	// requiring Ikarus' zString memory hooks in this host test). ---
	vm.override_function("STR_STARTSWITH",
	    std::function<int(std::string_view, std::string_view)>(
	        [](std::string_view s, std::string_view prefix) -> int {
		        return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix ? 1 : 0;
	        }));
	struct NameCase {
		const char* zone;
		int level;
		const char* expected;
	};
	const NameCase nameCases[] = {
	    {"CRH_Test", 0, "City"},
	    {"HAR_Test", 0, "City"},
	    {"CIT_Test", 0, "City"},
	    {"CMD_Test", 0, "City"},
	    {"VIL_Test", 0, "Silbach"},
	    {"MIN_Test", 0, "Wolf's Den"},
	    {"WLF_Test", 0, "Wolf's Den"},
	    {"MON_Test", 0, "Monastery"},
	    {"HAV_Test", 0, "Haven"},
	    {"VIN_Test", 0, "Valerio's Vineyard"},
	    {"SWP_Test", 0, "Swamps"},
	    {"", 5, "Archolos"},
	    {"", 9, "Archolos"},
	    {"", 10, "Mine"},
	    {"", 11, "Tomb"},
	    {"", 12, "Sewers"},
	};
	for (const auto& c : nameCases) {
		setStr("CURRENTMUSICZONE", c.zone);
		setInt("CURRENTLEVEL", c.level);
		const std::string gotName = compat.getWorldName("Fallback");
		if (gotName != c.expected)
			std::printf("GETWORLDNAME zone=%s level=%d got='%s' expected='%s'\n",
			            c.zone, c.level, gotName.c_str(), c.expected);
		CHECK(gotName == c.expected);
	}
	setStr("CURRENTMUSICZONE", "UNKNOWN_ZONE");
	setInt("CURRENTLEVEL", 0);
	CHECK(compat.getWorldName("Fallback") == "Fallback");

	// --- KM_PERFRAME: real script gate + manager calls ---
	int qEvents = 0, rEvents = 0;
	vm.override_function("QUESTSEVENTSMANAGER", std::function<void()>([&]() { ++qEvents; }));
	vm.override_function("RANDOMEVENTSMANAGER", std::function<void()>([&]() { ++rEvents; }));
	vm.register_external("HLP_ISVALIDNPC",
	    std::function<int(std::shared_ptr<zenkit::INpc>)>(
	        [](std::shared_ptr<zenkit::INpc> n) -> int { return n ? 1 : 0; }));
	compat.kmPerFrame();
	CHECK(qEvents == 1);
	CHECK(rEvents == 1);

	// --- SELF/OTHER restored even if the callback throws. ---
	setInst(selfSym2, other);
	setInst(otherSym2, hero);
	vm.register_external("NPC_ISINFIGHTMODE",
	    std::function<int(std::shared_ptr<zenkit::INpc>, int)>(
	        [](std::shared_ptr<zenkit::INpc>, int) -> int {
		        throw std::runtime_error("test exception");
	        }));
	CHECK(compat.canFocusNpc(self, true)); // disabled after the exception -> fallback
	CHECK(selfSym2->get_instance().get() == other.get());
	CHECK(otherSym2->get_instance().get() == hero.get());

	// --- MusicSystem override on real MUSICTRACK instances ---
	auto* trackSym = vm.find_symbol_by_name("TAVERN_MYRTANADREAM_48");
	CHECK(trackSym != nullptr);
	if (trackSym != nullptr) {
		g3::og::MusicOverrideState mo;
		CHECK(mo.overrideTrack(vm, int(trackSym->index())));
		CHECK(mo.active());
		CHECK(mo.currentTrackId() == int(trackSym->index()));
		CHECK(mo.currentName() == "TAVERN_MYRTANADREAM_48");
		CHECK(mo.currentFile() == "48");
		CHECK(!mo.overrideTrack(vm, -1));
		CHECK(mo.active());
		CHECK(mo.currentTrackId() == int(trackSym->index()));
		CHECK(mo.currentFile() == "48");
		mo.disable(vm);
		CHECK(!mo.active());
		CHECK(mo.currentFile().empty());
		CHECK(mo.overrideCalls() == 2);
		CHECK(mo.disableCalls() == 1);
		CHECK(vm.find_symbol_by_name("MUSIC_CURRENTOVERRIDE") != nullptr);
	}

	// --- HookEngineI registry: register + invoke + register writeback ---
	auto* breakHook = vm.find_symbol_by_name("BREAKLOCKPICKCHANCE_HOOK");
	CHECK(breakHook != nullptr);
	if (breakHook != nullptr) {
		compat.registerEngineHook(0x724d41u, 0, breakHook);
		CHECK(compat.hasEngineHook("BREAKLOCKPICKCHANCE_HOOK"));
		setInt("ITRI_THIEF_02_CHECK", 1);
		setInt("SETBONUS_THIEF_COUNT", 0);
		g3::og::EngineHookCall call;
		call.ecx = 0;
		CHECK(compat.invokeEngineHook("BREAKLOCKPICKCHANCE_HOOK", call));
		CHECK(call.ecx.has_value() && *call.ecx == 100);
		CHECK(compat.engineHookInvokedCount() == 1);
		CHECK(compat.engineHookFailedCount() == 0);
	}
}

static void testArcholosOldFallback(const std::string& path) {
	g3::og::Script script;
	if (!loadScriptFile(script, path)) {
		CHECK(false);
		return;
	}
	CHECK(script.loaded());
	auto& vm = script.vm();
	CHECK(g3::og::detectContentProfile(vm, 2) == g3::og::ContentProfile::Archolos1);
	CHECK(g3::og::detectContentProfile(vm, 1) == g3::og::ContentProfile::Archolos1);
	CHECK(g3::og::vmSymbolInt(vm, "GAME_VERSION", 0) == 23);
	CHECK(g3::og::vmSymbolInt(vm, "GAME_VERSION") == 23);
	CHECK(g3::og::vmSymbolString(vm, "GAME_VERSION_NAME") == "v1.2.11");
	CHECK(g3::og::vmSymbolInt(vm, "SAVE_VERSION", 0) == 1);
	CHECK(!script.hasSymbol("ARCHOLOSPATCHESAPPLIED"));
	CHECK(!script.hasSymbol("C_CANOPENINVENTORY"));
	CHECK(!script.hasSymbol("C_CANSHOWMANABAR"));
	CHECK(!script.hasSymbol("C_CANPROGRESSTIME"));
	CHECK(!script.hasSymbol("C_CANFOCUSNPC"));
	CHECK(!script.hasSymbol("C_SHOWFOCUSBAR"));
	CHECK(!script.hasSymbol("C_FORCEUNTRANSFORM"));
	CHECK(!script.hasSymbol("C_CANUNTRANSFORM"));
	CHECK(!script.hasSymbol("C_CANPARADEBLOCK"));
	CHECK(!script.hasSymbol("C_CANPARADEJUMP"));
	CHECK(!script.hasSymbol("KM_PERFRAME"));
	// Archolos 1.2.11 predates the 12 callbacks, but still contains
	// GAME_KEYEVENT/GETWORLDNAME from its older hook mechanism.
	CHECK(script.hasSymbol("GAME_KEYEVENT"));
	CHECK(script.hasSymbol("GETWORLDNAME"));
	// Archolos 1.2.11 has no INTRO_SUBTITLE_* symbols: raw SRT text is kept.
	CHECK(g3::og::resolveVmSubtitleTokens(&vm, "$INTRO_SUBTITLE_1") == "$INTRO_SUBTITLE_1");

	vm.override_function("STR_STARTSWITH",
	    std::function<int(std::string_view, std::string_view)>(
	        [](std::string_view, std::string_view) -> int { return 0; }));
	if (auto* s = vm.find_symbol_by_name("CURRENTMUSICZONE"))
		if (s->type() == zenkit::DaedalusDataType::STRING) s->set_string("");
	if (auto* s = vm.find_symbol_by_name("CURRENTLEVEL")) s->set_int(0);

	g3::og::ArcholosCompat compat(vm);
	CHECK(!compat.applyPatchesMarker());
	CHECK(compat.canOpenInventory(true));
	CHECK(compat.canShowManaBar(true));
	CHECK(!compat.canShowManaBar(false));
	CHECK(compat.canProgressTime(true));
	CHECK(compat.canUntransform(true));
	CHECK(!compat.forceUntransform(false));
	CHECK(compat.getWorldName("OldWorld") == "OldWorld");
	std::shared_ptr<zenkit::INpc> empty;
	CHECK(compat.canFocusNpc(empty, true));
	CHECK(compat.showFocusBar(empty, true));
	CHECK(compat.canParadeBlock(empty, empty, true));
	CHECK(compat.canParadeJump(empty, empty, true));
	compat.setInCamera(true);
	compat.kmPerFrame();
	compat.gameKeyEvent(0x1234);
}

int main(int argc, char** argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	// Script helpers work independently of the game data and run everywhere.
	CHECK(g3::og::hlpStrCmpEquals("Hello", "hELLo"));
	CHECK(g3::og::hlpStrCmpEquals("", ""));
	CHECK(!g3::og::hlpStrCmpEquals("Hello", "Hello!"));
	CHECK(!g3::og::hlpStrCmpEquals("abc", "abd"));
	CHECK(!g3::og::hlpStrCmpEquals("a", "A "));

	// Archolos helper fallbacks without a bound session.
	CHECK(g3::og::archolosGetWorldName(nullptr, "fallback") == "fallback");
	CHECK(g3::og::archolosCanOpenInventory(nullptr));
	CHECK(g3::og::archolosCanShowManaBar(nullptr, true));
	CHECK(!g3::og::archolosCanShowManaBar(nullptr, false));
	CHECK(g3::og::archolosCanProgressTime(nullptr));
	CHECK(!g3::og::archolosForceUntransform(nullptr));
	CHECK(g3::og::archolosCanUntransform(nullptr));
	g3::og::archolosKmPerFrame(nullptr);
	g3::og::archolosGameKeyEvent(nullptr, 0x1234);
	g3::og::archolosSyncInCamera(nullptr, true);

	testArcholosCompatHelpers();
	testHardcoreAndLogHelpers();
	testContentProfileAndSaveCompat();
	testCreditsVideoMusicHelpers();

	const std::string path = findScript(argc, argv);
	if (path.empty()) {
		std::puts("SKIP: GOTHIC.DAT not found (pass path as argument or set GOTHIC_DAT)");
		std::printf("OpenGothic script helpers: %d checks, %d failures\n", gChecks, gFailures);
		return gFailures ? 1 : 0;
	}

	std::ifstream in(path, std::ios::binary);
	if (!in) {
		std::puts("SKIP: cannot open GOTHIC.DAT");
		return 0;
	}
	std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	CHECK(!bytes.empty());

	g3::og::Script script;
	CHECK(script.loadMemory(bytes.data(), bytes.size(), true));
	if (!script.loaded()) return 1;
	// Symbols that GameScript relies on must exist in a Gothic script image.
	CHECK(script.hasSymbol("SELF"));
	CHECK(script.hasSymbol("OTHER"));
	CHECK(script.hasSymbol("ITEM"));
	CHECK(script.hasSymbol("VICTIM"));
	CHECK(script.hasSymbol("HERO"));
	CHECK(script.hasSymbol("C_NPC"));
	CHECK(script.hasSymbol("C_ITEM"));
	CHECK(script.hasSymbol("C_INFO"));
	CHECK(script.hasSymbol("CONCATSTRINGS"));
	CHECK(script.hasSymbol("INTTOFLOAT"));
	CHECK(script.hasSymbol("HLP_RANDOM"));

	const bool archolos2 = script.hasSymbol("C_CANOPENINVENTORY") &&
	                       script.hasSymbol("ARCHOLOSPATCHESAPPLIED");
	if (archolos2) {
		CHECK(g3::og::detectContentProfile(script.vm(), 2) == g3::og::ContentProfile::Archolos2);
		CHECK(g3::og::vmSymbolInt(script.vm(), "GAME_VERSION", 0) == 101);
		CHECK(g3::og::vmSymbolInt(script.vm(), "SAVE_VERSION", 0) == 2);
		CHECK(g3::og::vmSymbolString(script.vm(), "GAME_VERSION_NAME") == "v2.0");
		CHECK(g3::og::vmSymbolInt(script.vm(), "HARDCORE", -1) == 0);
		CHECK(g3::og::vmSymbolInt(script.vm(), "NO_SUCH_SYMBOL", 7) == 7);
		// $INTRO_SUBTITLE_N / $OUTRO_SUBTITLE_N resolve from the 2.0 DAT.
		const std::string subIn1 = g3::og::resolveVmSubtitleTokens(&script.vm(), "$INTRO_SUBTITLE_1");
		const std::string subOut4 = g3::og::resolveVmSubtitleTokens(&script.vm(), "$OUTRO_SUBTITLE_4");
		CHECK(!subIn1.empty() && subIn1[0] != '$');
		CHECK(!subOut4.empty() && subOut4[0] != '$');
		CHECK(g3::og::resolveVmSubtitleTokens(&script.vm(), "$NO_SUCH_SUBTITLE") == "$NO_SUCH_SUBTITLE");
		testArcholos2(script);
		testArcholos2Startup(bytes);
	}

	// The OpenGothic definition loaders run over the same VM. A spell that
	// exists in the game's C_Spell instances is found by name.
	const auto& sp = script.spells().find("Firebolt");
	CHECK(sp.damage_per_level > 0);

	// SvmDefinitions resolves "$NAME" speech ids through the C_SVM class.
	// Pick the first SVM_<id> instance the script declares and look up a field
	// known to exist in both Gothic 1 and Gothic 2.
	for (int id = 1; id < 256; ++id) {
		std::string symName = "SVM_" + std::to_string(id);
		if (!script.hasSymbol(symName.c_str())) continue;
		std::string_view text = script.svmText("$MIL_GREETINGS", id);
		// The field exists in the C_SVM class; a value may be empty in a
		// stripped script, so only the lookup being safe is checked here.
		CHECK(script.svmText("", id).empty());
		(void)text;
		break;
	}

	// Loading through the second entry point must give the same VM.
	g3::og::Script fromFile;
	CHECK(fromFile.loadFile(path.c_str(), true));
	CHECK(fromFile.hasSymbol("SELF"));
	CHECK(!fromFile.hasSymbol("NO_SUCH_SYMBOL_IN_GOTHIC"));

	if (archolos2) {
		std::string oldPath = siblingFile(path, "old_GOTHIC.DAT");
		if (const char* env = std::getenv("OLD_GOTHIC_DAT")) oldPath = env;
		if (!oldPath.empty() && oldPath != path) testArcholosOldFallback(oldPath);
	}

	std::printf("OpenGothic script smoke: %d checks, %d failures\n", gChecks, gFailures);
	return gFailures ? 1 : 0;
}
