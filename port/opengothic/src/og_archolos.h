// Archolos 2.0 engine callback compatibility layer.
//
// The Archolos 2.0 Daedalus package expects the (Windows-only) ZARCHOLOS.PATCH
// to call a small set of script functions from the engine (and to write the
// ARCHOLOSPATCHESAPPLIED marker before INIT_MOD runs).  This helper owns the
// per-session VM symbol lookups and implements safe fallbacks for Gothic 1,
// Gothic 2 and Archolos 1.2.11, where these symbols do not exist.
#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace zenkit {
class DaedalusVm;
class DaedalusSymbol;
struct DaedalusInstance;
struct INpc;
struct IItem;
}

class GameScript;
class Npc;
class Item;
class Interactive;
class DirectMemory;
class Serialize;
class QuestLog;

namespace g3::og {

// --- WinAPI / KmLib script stubs -----------------------------------------
//
// Archolos 2.0 gets KmLib.dll exports through Ikarus' LOADLIBRARY /
// GETPROCADDRESS / CALL__CDECL wrappers.  The port has no Windows DLLs; known
// KmLib exports get synthetic non-zero addresses outside the Mem32 user range
// so the Ikarus call dispatcher can route them to native no-op/stub callbacks
// instead of ever calling address 0 or 0x1.
enum class KmLibExport : uint8_t {
	InitializeMenu = 0,
	InitializeGamestart,
	InitializeAlways,
	MusicSystemOverrideTrack,
	MusicSystemDisableTrackOverride,
	GameServicesGetStat,
	GameServicesSetStat,
	GameServicesIncrementStat,
	GameServicesUnlockAchievement,
	Count
};

// Kept inside the positive signed-int32 range and far above the Emulator's
// low fixed allocations, so Daedalus signed arithmetic in CALLINT_MAKECALL
// never overflows.
constexpr uint32_t kKmLibProcBase           = 0x70000000u;
constexpr uint32_t kKmLibLoadLibraryResult  = 0x1u;
constexpr uint32_t kKmLibUnknownProcAddress = 0x1u;

constexpr uint32_t kmlibExportAddress(KmLibExport e) {
	return kKmLibProcBase + uint32_t(e) * 0x10u;
}

// Returns a non-zero address for every export name; known KmLib exports get a
// distinct synthetic address, unknown names fall back to 0x1 (a safe no-op in
// the Ikarus call dispatcher, never zero so KMLIB_GETPROCADDRESS does not
// take its MEM_FATAL branch).
uint32_t kmlibProcAddress(std::string_view name);
KmLibExport kmlibExportForAddress(uint32_t address);
std::string_view kmlibExportName(KmLibExport e);

// --- MEM_GetGothOpt / MEM_SetGothOpt / MEM_GothOptSectionExists -----------
//
// The real runtime wires this to Gothic's INI settings (system/Gothic.ini +
// Gothic.ini + defaults).  Without a backend the in-memory store is used,
// which also makes the logic testable without the game data.
struct GothOptionsBackend {
	std::function<std::string(std::string_view, std::string_view)> get;
	std::function<void(std::string_view, std::string_view, std::string_view)> set;
	std::function<bool(std::string_view)> hasSection;
	std::function<bool(std::string_view, std::string_view)> hasOption;
	std::function<void()> flush;
};

class ArcholosGothOptions final {
public:
	ArcholosGothOptions() = default;
	explicit ArcholosGothOptions(GothOptionsBackend backend);

	void setBackend(GothOptionsBackend backend);

	std::string get(std::string_view sec, std::string_view opt) const;
	void set(std::string_view sec, std::string_view opt, std::string_view value);
	bool sectionExists(std::string_view sec) const;
	bool optionExists(std::string_view sec, std::string_view opt) const;

	bool needsFlush() const { return flushPending; }
	void flush();

	size_t writeCount() const { return writes; }
	void clearMemory();

private:
	static std::string key(std::string_view s);
	GothOptionsBackend backend;
	std::map<std::string, std::map<std::string, std::string>> mem;
	bool   flushPending = false;
	size_t writes = 0;
};

// --- GameServices_* -------------------------------------------------------
//
// Mirrors KmLib's behaviour when no Steam/GOG/Discord service is attached:
// GetStat returns -1 and Set/Increment/Unlock are no-ops.  Optional local
// counters can be enabled for diagnostics/tests.
class GameServicesState final {
public:
	void setLocalMode(bool enabled) { local = enabled; }
	bool localMode() const { return local; }

	int  getStat(std::string_view name) const;
	void setStat(std::string_view name, int value);
	void incrementStat(std::string_view name, int delta);
	void unlockAchievement(std::string_view name);
	void incrementStatAndCheckAchievement(std::string_view stat, int delta,
	                                     std::string_view achievement, int required);

	size_t getCalls() const { return getCount; }
	size_t setCalls() const { return setCount; }
	size_t incrementCalls() const { return incrementCount; }
	size_t unlockCalls() const { return unlockCount; }
	bool hasUnlocked(std::string_view name) const;
	const std::vector<std::string>& unlocked() const { return unlockedList; }
	void clear();

private:
	static std::string key(std::string_view s);
	bool local = false;
	mutable std::unordered_map<std::string, int> stats;
	std::vector<std::string> unlockedList;
	mutable size_t getCount = 0;
	size_t setCount = 0, incrementCount = 0, unlockCount = 0;
};

// --- MusicSystem_OverrideTrack / DisableTrackOverride ---------------------
//
// Resolves MUSICTRACK instances from the Daedalus VM (symbol index passed by
// the 2.0 scripts) and tracks the current override. RG52 passes the .OGA
// stem to its Vorbis worker and resumes the zone track on release.
class MusicOverrideState final {
public:
	struct TrackInfo {
		bool        found      = false;
		bool        musicTrack = false;
		std::string name;
		std::string fileName;
	};

	static TrackInfo resolveTrack(zenkit::DaedalusVm& vm, int trackId);

	bool overrideTrack(zenkit::DaedalusVm& vm, int trackId);
	void disable(zenkit::DaedalusVm& vm);

	int  currentTrackId() const { return trackId; }
	bool active() const { return trackId != 0; }
	const std::string& currentName() const { return trackName; }
	const std::string& currentFile() const { return fileName; }
	size_t overrideCalls() const { return overrides; }
	size_t disableCalls() const { return disables; }

private:
	int         trackId = 0;
	std::string trackName;
	std::string fileName;
	size_t      overrides = 0;
	size_t      disables  = 0;
};

// Installs the safe default-external handler: unregistered externals pop all
// parameters and return the type-appropriate zero value (ZenKit does the
// stack/return marshalling); onMissing is called once per distinct extra name.
void installSafeDefaultExternal(zenkit::DaedalusVm& vm,
                                std::function<void(std::string_view)> onMissing = {});

// Arguments for a script hook registered through Ikarus/Union HookEngineI.
// Daedalus hook bodies are parameterless and read SELF/OTHER/ITEM/VICTIM plus
// the synthetic EAX..EDI register globals.  Optional registers are written
// before the call and read back afterwards (REPLACEHOOK-style hooks return
// their result through one of them, e.g. ECX).
struct EngineHookCall {
	std::shared_ptr<zenkit::INpc> self;
	std::shared_ptr<zenkit::INpc> other;
	std::shared_ptr<zenkit::INpc> victim;
	std::shared_ptr<zenkit::IItem> item;
	std::optional<int32_t> eax;
	std::optional<int32_t> ecx;
	std::optional<int32_t> edx;
	std::optional<int32_t> ebx;
	std::optional<int32_t> esi;
	std::optional<int32_t> edi;
	std::optional<int32_t> ebp;
	std::optional<int32_t> esp;
	// Optional native-style stack arguments at [ESP+4], [ESP+8], ...
	// Allocated in Mem32 for the duration of the call; updated in place so
	// hooks that rewrite an argument (e.g. CHANGEATTRIBUTE_HOOK) work.
	std::vector<int32_t> stackArgs;
};

class ArcholosCompat final {
public:
	explicit ArcholosCompat(zenkit::DaedalusVm& vm);
	~ArcholosCompat();
	ArcholosCompat(const ArcholosCompat&) = delete;
	ArcholosCompat& operator=(const ArcholosCompat&) = delete;

	// Writes ARCHOLOSPATCHESAPPLIED = 1 if the symbol exists (Archolos 2.0).
	// Returns true when the marker was written.  Does nothing on old/G1/G2.
	bool applyPatchesMarker();

	// Set true/false on the ISINCAMERA global if present.  The port uses it to
	// keep C_CANPROGRESSTIME in sync with cutscenes/free camera.
	void setInCamera(bool inCamera);

	// The 12 engine callbacks.  Every method returns the documented fallback
	// when the symbol is missing, has an incompatible signature or throws.
	void kmPerFrame();
	std::string getWorldName(std::string_view fallback);
	void gameKeyEvent(int key);
	bool canOpenInventory(bool fallback = true);
	bool canShowManaBar(bool fallbackWeaponMage);
	bool canProgressTime(bool fallback = true);
	bool canFocusNpc(const std::shared_ptr<zenkit::INpc>& self, bool fallback = true);
	bool showFocusBar(const std::shared_ptr<zenkit::INpc>& self, bool fallback = true);
	bool forceUntransform(bool fallback = false);
	bool canUntransform(bool fallback = true);
	bool canParadeBlock(const std::shared_ptr<zenkit::INpc>& self,
	                    const std::shared_ptr<zenkit::INpc>& other,
	                    bool fallback = true);
	bool canParadeJump(const std::shared_ptr<zenkit::INpc>& self,
	                   const std::shared_ptr<zenkit::INpc>& other,
	                   bool fallback = true);

	// Diagnostics for host tests / startup logging.
	bool hasSymbol(std::string_view name) const;
	bool hasPriorityCallbacks() const { return priorityCallbacks; }
	// Cached Archolos 2.0 marker check (ARCHOLOSPATCHESAPPLIED +
	// SPL_TRFVOLKERDOG + SPELL_LOGIC_TRFDOGGO), used by 2.0-only gameplay gates.
	bool isArcholos2() const { return archolos2; }

	// --- HookEngineI registry (Union/LeGo engine hooks) -------------------
	// Scripts register their hook functions once during INIT_MOD.  The port
	// calls the matching Daedalus function from the equivalent game event.
	bool registerEngineHook(uint32_t address, int oldInstr, zenkit::DaedalusSymbol* fn);
	bool invokeEngineHook(std::string_view name, EngineHookCall& call);
	void setDirectMemory(DirectMemory* dma) { directMemory = dma; }
	bool hasEngineHook(std::string_view name) const;
	size_t engineHookCount() const { return hookRegistered; }
	size_t engineHookHandledCount() const;
	size_t engineHookInvokedCount() const { return hookInvoked; }
	size_t engineHookFailedCount() const { return hookFailed; }
	void logEngineHookSummary() const;

private:
	enum class Fn : uint8_t {
		KmPerFrame,
		GetWorldName,
		GameKeyEvent,
		CanOpenInventory,
		CanShowManaBar,
		CanProgressTime,
		CanFocusNpc,
		ShowFocusBar,
		ForceUntransform,
		CanUntransform,
		CanParadeBlock,
		CanParadeJump,
		Count
	};

	enum class Var : uint8_t {
		PatchesMarker,
		InCamera,
		Count
	};

	struct FnSlot {
		zenkit::DaedalusSymbol* sym = nullptr;
		bool resolved = false;
		bool disabled = false;
	};

	struct VarSlot {
		zenkit::DaedalusSymbol* sym = nullptr;
		bool resolved = false;
		bool disabled = false;
	};

	zenkit::DaedalusSymbol* resolveFn(Fn id, const char* name, uint8_t expectedReturn);
	zenkit::DaedalusSymbol* resolveVar(Var id, const char* name, uint8_t expectedType);
	int  callInt(Fn id, const char* name, int fallback);
	bool callVoid(Fn id, const char* name);
	bool callString(Fn id, const char* name, std::string& out);

	struct EngineHookEntry {
		uint32_t address = 0;
		int oldInstr = 0;
		zenkit::DaedalusSymbol* fn = nullptr;
		bool failed = false;
		bool logged = false;
	};

	zenkit::DaedalusVm& vm;
	FnSlot  fns[static_cast<size_t>(Fn::Count)] {};
	VarSlot vars[static_cast<size_t>(Var::Count)] {};
	bool    reentrant = false;
	bool    hookReentrant = false;
	bool    priorityCallbacks = false;
	bool    archolos2 = false;
	DirectMemory* directMemory = nullptr;

	std::unordered_map<std::string, std::vector<EngineHookEntry>> engineHooks;
	size_t  hookRegistered = 0;
	size_t  hookInvoked = 0;
	size_t  hookFailed = 0;
};

// Per-session registry keyed by GameScript.  GameScript calls bind/unbind from
// its constructor/destructor (overlay only).  No symbol pointer outlives the
// DaedalusVm that owns it.
void archolosBindSession(GameScript& script, DirectMemory* dma);
void archolosUnbindSession(GameScript& script);

// --- HookEngineI bridge ---------------------------------------------------
bool archolosRegisterEngineHook(GameScript* script, uint32_t address, int oldInstr,
                                zenkit::DaedalusSymbol* fn);
bool archolosInvokeEngineHook(GameScript* script, std::string_view name, EngineHookCall& call);
bool archolosHasEngineHook(GameScript* script, std::string_view name);
bool archolosEngineHookHandled(std::string_view name);
int32_t archolosInstancePtr(GameScript* script,
                            const std::shared_ptr<zenkit::DaedalusInstance>& inst);
int32_t archolosHookMemAlloc(uint32_t bytes);
void archolosHookMemWriteInt(int32_t ptr, uint32_t off, int32_t value);
int32_t archolosHookMemReadInt(int32_t ptr, uint32_t off);
void archolosHookMemWriteFloat(int32_t ptr, uint32_t off, float value);
float archolosHookMemReadFloat(int32_t ptr, uint32_t off);
void archolosHookMemWriteString(int32_t ptr, std::string_view value);
void archolosHookMemFree(int32_t ptr);
void archolosLogHookSummary(GameScript* script);

// SPL_PICKLOCK (Archolos 2.0): bridge the focused interactive mob to the
// script-visible OCNPC.FOCUS_VOB / OCMOBLOCKABLE view.
void archolosSetFocusInteractive(const Npc* npc, Interactive* mob);
Interactive* archolosFocusInteractive(const Npc* npc);
void archolosSyncPicklockSpell(Npc& npc, int32_t spellId);

// Null-safe wrappers used by the port.  `nullptr` script or a session without
// the Archolos symbols yields the same safe fallbacks as the helper methods.
void archolosKmPerFrame(GameScript* script);
std::string archolosGetWorldName(GameScript* script, std::string_view fallback);
void archolosGameKeyEvent(GameScript* script, int key);
bool archolosCanOpenInventory(GameScript* script);
bool archolosCanShowManaBar(GameScript* script, bool fallbackWeaponMage);
bool archolosCanProgressTime(GameScript* script);
bool archolosCanFocusNpc(GameScript* script, const Npc& npc);
bool archolosShowFocusBar(GameScript* script, const Npc& npc);
bool archolosForceUntransform(GameScript* script);
bool archolosCanUntransform(GameScript* script);
bool archolosCanParadeBlock(GameScript* script, const Npc& self, const Npc* other);
bool archolosCanParadeJump(GameScript* script, const Npc& self, const Npc* other);
void archolosSyncInCamera(GameScript* script, bool inCamera);
void archolosSyncGameState(GameScript* script, bool pause, bool loading, bool saving, bool singleStep);
bool archolosIsArcholos2(GameScript* script, bool* bound = nullptr);
using OcnpcItemFlagHook = void (*)(const std::shared_ptr<zenkit::INpc>&, bool);
void setOcnpcItemFlagHook(OcnpcItemFlagHook hook);

// --- Content profile / save metadata ------------------------------------
enum class ContentProfile : uint8_t {
	Unknown   = 0,
	Gothic1   = 1,
	Gothic2   = 2,
	Archolos1 = 3,
	Archolos2 = 4,
};

// Detects the content profile from the loaded Daedalus VM symbols.  `game` is
// Gothic::version().game (1 or 2), used only to distinguish G1/G2 fallbacks.
ContentProfile detectContentProfile(zenkit::DaedalusVm& vm, int game);
const char*    contentProfileName(ContentProfile profile);
int            vmSymbolInt(zenkit::DaedalusVm& vm, std::string_view name, int fallback = 0);
std::string    vmSymbolString(zenkit::DaedalusVm& vm, std::string_view name);

constexpr uint32_t kSaveContentMetaMagic   = 0x4D434733u; // 'G3CM'
constexpr uint16_t kSaveContentMetaVersion = 1;

struct SaveContentMeta {
	uint32_t magic           = kSaveContentMetaMagic;
	uint16_t version         = kSaveContentMetaVersion;
	uint8_t  profile         = 0;
	uint8_t  hardcore        = 0;
	uint8_t  initialHardcore = 0;
	uint8_t  reserved        = 0;
	uint16_t gameVersion     = 0;
	uint16_t reserved2       = 0;
	uint32_t symbolCount     = 0;
	uint32_t scriptFingerprint = 0;
	char     displayWorld[48]  = {};
};

// Writes/reads a separate ZIP entry "meta/content".  Does not touch
// SaveGameHeader or Serialize::Version, so old saves and old readers stay
// compatible.
void writeSaveContentMeta(Serialize& fout, const SaveContentMeta& meta);
bool readSaveContentMeta(Serialize& fin, SaveContentMeta& meta);

struct SaveCompatResult {
	bool        compatible = true;
	bool        hasMeta    = false;
	std::string reason;
};

// `headerGame` is SaveGameHeader::isGothic2 (the port stores 1 or 2 there).
SaveCompatResult checkSaveCompatibility(bool hasMeta, const SaveContentMeta& meta,
                                        int headerGame, uint16_t headerVersion,
                                        ContentProfile currentProfile,
                                        int currentGameVersion,
                                        bool currentHardcore);

// --- Archolos 2.0 GAME:StepBackTurnToEnemy (default = 1) ----------------
// Missing/empty value keeps the original default (enabled).  "0"/"false"
// disables the turn-to-enemy while stepping/jumping back.
bool parseStepBackTurnToEnemy(std::string_view raw);
bool stepBackTurnToEnemyEnabled();

// --- MagicFocusSwitchFix (Archolos 2.0) --------------------------------
// Outside WeaponState::Mage these always return true.  For 2.0 they also
// apply C_CanNpcCollideWithSpell (collide mask != COLL_DONOTHING).
bool isValidSpellTargetForPlayer(const Npc& player, const Npc& candidate);
bool isValidSpellTargetForPlayer(const Npc& player, const Item& candidate);
bool isValidSpellTargetForPlayer(const Npc& player, const Interactive& candidate);

// Atomic tmp -> final save slot replacement with backup/restore.  Used by
// OpenGothicRuntime::saveSlot and covered by host tests.
bool replaceSaveFileAtomically(const std::string& tmpPath, const std::string& finalPath,
                               std::string* error = nullptr);

// --- Credits / video / music requests (Archolos 2.0 KmLib wrappers) --------
// DirectMemory (3DS overlay) forwards STARTMENUS/STARTCREDITS/
// STARTFINALBOARDSCREDITS and MUSIC_OVERRIDETRACK here; the runtime/PortUi
// consumes them on the game thread.  Keeping the state in this shared module
// makes the 3DS overlay and the host test target use the same implementation.
enum class CreditsScreen : uint8_t {
	Motd = 0, // CREDITSMODOFTHEDECADE.STXT -> credits/stxt/motd
	Base = 1, // CREDITS.STXT -> credits/stxt/base
};

bool mapCreditsScreen(std::string_view name, CreditsScreen& out);
bool requestCredits(std::string_view name);
void requestCreditsScreen(CreditsScreen screen);
void requestStartCredits(); // MOTD, then BASE
bool takeCreditsRequest(CreditsScreen& out);
size_t pendingCreditsCount();
void clearCreditsRequests();
const char* creditsScreenAsset(CreditsScreen screen);

// Video playback requests (e.g. STARTFINALBOARDSCREDITS -> OutroKm.bik).
void requestVideoPlayback(std::string_view name);
bool takeVideoRequest(std::string& out);
size_t pendingVideoRequests();
void clearVideoRequests();

// --- GAME:subTitles / GAME:playVideos parsing ------------------------------
// Missing/empty value keeps the original default (enabled = true).
bool parseSettingFlagDefaultTrue(std::string_view raw);
bool parseSubTitlesSetting(std::string_view raw);
bool parsePlayVideosSetting(std::string_view raw);

// --- SubRip (.SRT) subtitles ------------------------------------------------
struct SubtitleCue {
	int64_t     startMs = 0;
	int64_t     endMs   = 0;
	std::string text;
};

bool parseSrtTimestamp(std::string_view s, int64_t& outMs);
std::vector<SubtitleCue> parseSrt(std::string_view raw);
const SubtitleCue* findSubtitleCue(const std::vector<SubtitleCue>& cues, int64_t timeMs);

// Expands "$NAME" tokens in `raw` through `lookup` (returns true when the
// symbol exists and is a string).  Unknown/empty symbols keep the original
// "$NAME" text, matching ZVIDEOSUBTITLES' fallback to the raw SRT line.
using SubtitleSymbolLookup = std::function<bool(std::string_view, std::string&)>;
std::string resolveSubtitleTokens(std::string_view raw, const SubtitleSymbolLookup& lookup);
std::string resolveVmSubtitleTokens(zenkit::DaedalusVm* vm, std::string_view raw);

// "video/introkm.bik" -> "video/srt/introkm" (empty if no basename).
std::string subtitleAssetForVideo(std::string_view videoName);

// --- STXT credits format ----------------------------------------------------
enum class StxtFont : uint8_t {
	Default = 0,
	Heading = 1,
	Heading2 = 2,
	Small = 3,
};

enum class StxtAlign : uint8_t {
	Left = 0,
	Center = 1,
};

struct StxtLine {
	enum Kind : uint8_t {
		Empty = 0,
		Text,
		Image,
		Background,
		Space,
		Music,
		Track,
		CardStart,
		CardEnd,
		ColumnsStart,
		ColumnsEnd,
	};
	Kind        kind    = Empty;
	StxtFont    font    = StxtFont::Default;
	StxtAlign   align   = StxtAlign::Center;
	uint32_t    color   = 0xFFFFFFFFu; // RGBA (Ui::text colour layout)
	uint8_t     columns = 0;
	bool        page    = false;
	int32_t     value   = 0;
	bool        closeTag = false;
	uint32_t    offset  = 0;
	uint32_t    length  = 0;
};

struct StxtDocument {
	std::string            storage;
	std::vector<StxtLine>  lines;
	size_t                 errors = 0;

	std::string_view text(const StxtLine& line) const {
		if (line.offset > storage.size()) return {};
		const size_t n = std::min<size_t>(line.length, storage.size() - line.offset);
		return std::string_view(storage).substr(line.offset, n);
	}
};

uint32_t stxtParseColor(std::string_view text); // ARGB hex -> RGBA; 0 on error
std::string stxtAssetStem(std::string_view asset); // lower-case basename, no extension
StxtDocument parseStxt(std::string_view raw);

// --- MusicSystem override bridge -------------------------------------------
struct MusicOverrideCommand {
	uint64_t    serial = 0;
	bool        active = false;
	std::string trackName;
	std::string trackFile;
};

// Converts MUSICTRACK.FILENAME / instance name to the baked `music/<stem>`
// track name (lower-case, without extension).  Includes the known Archolos
// aliases (CREDITS -> 43, CR1_DAY_STD -> 43, ...); empty if nothing usable.
std::string musicTrackStem(std::string_view fileName, std::string_view name = {});
void publishMusicOverride(bool active, std::string_view trackName, std::string_view trackFile);
MusicOverrideCommand musicOverrideSnapshot();
void resetMusicOverrideState();

// --- Archolos 2.0 Hardcore profile ------------------------------------------
// In the 2.0 DAT `HARDCORE` is a const INT flag (0 = normal, 1 = hardcore)
// while the selected preset lives in INI `[HARDCORE] Hardcore_Difficulty`
// (0 Expert, 1 Master, 2 Madness, 3 Custom) and is copied into the script
// variable HARDCORE_DIFFICULTY by STARTUP_GLOBAL.  The port persists the
// enabled flag as the extra INI key `Hardcore_Enabled` so Normal and Expert
// (both with difficulty 0) remain distinguishable.  G1/G2/1.2.11 are never
// touched by these helpers.
enum class HardcoreMode : uint8_t {
	Normal  = 0,
	Expert  = 1,
	Master  = 2,
	Madness = 3,
	Custom  = 4,
};

const char* hardcoreModeName(HardcoreMode mode);
bool        hardcoreModeEnabled(HardcoreMode mode);
int         hardcoreModeDifficulty(HardcoreMode mode); // 0..3 for the INI key
HardcoreMode hardcoreModeFromDifficulty(int difficulty, bool enabled = true);
HardcoreMode parseHardcoreMode(std::string_view enabled, std::string_view difficulty);
HardcoreMode nextHardcoreMode(HardcoreMode mode);

struct HardcoreIniDefault {
	const char* key;
	const char* value;
};
// The 27 [HARDCORE] option keys/defaults from INIT_MOD (Custom preset).  The
// order and letter case match the DAT exactly (Hardcore_* vs HardCore_*).
const std::vector<HardcoreIniDefault>& hardcoreIniDefaults();

// Gothic.ini backed selection used by GameSession (before INIT_MOD /
// STARTUP_GLOBAL) and by the pause-menu toggle in OpenGothicRuntime.
HardcoreMode readHardcoreModeFromSettings();
bool         writeHardcoreModeToSettings(HardcoreMode mode);

// Writes HARDCORE (and for a new game INITIALISHARDCORE /
// HARDCORE_DIFFICULTY) into a 2.0 VM.  Returns false when HARDCORE is absent
// (G1/G2/1.2.11), leaving the VM untouched.
bool applyHardcoreModeToVm(zenkit::DaedalusVm& vm, HardcoreMode mode, bool newGame);

// --- Localized log entries (zLocalizedLogEntries) and DOCUMENTSREADSTATES ---
// Mirrors ZLOCALIZEDLOGENTRIES Archive: finds a global STRING symbol whose
// value equals `text` ignoring ASCII case and returns its symbol name (empty
// when none).  `resolveVmStringSymbol` is the Unarchive side: resolves the
// symbol in the current DAT and falls back to `fallback` when it is missing.
std::string findVmStringSymbolByText(zenkit::DaedalusVm& vm, std::string_view text);
std::string resolveVmStringSymbol(zenkit::DaedalusVm& vm, std::string_view symbolName,
                                  std::string_view fallback);

// Extra ZIP entry "game/quests_meta" (written only for Archolos 2.0): stores
// the DAT symbol name for each quest topic/entry so a save loaded with another
// language DAT can re-resolve the localized text.  The original "game/quests"
// entry is unchanged, so old saves/readers stay compatible; when the extra
// entry or a symbol is missing the raw saved text is kept.
constexpr uint32_t kQuestLogLocalizationMagic   = 0x4C513347u; // 'G3QL'
constexpr uint16_t kQuestLogLocalizationVersion = 1;

struct QuestLogLocalizationRefs {
	std::string              topicSymbol;
	std::vector<std::string> entrySymbols;
};

std::vector<QuestLogLocalizationRefs> buildQuestLogLocalization(zenkit::DaedalusVm& vm,
                                                                const QuestLog& log);
void applyQuestLogLocalizationRefs(zenkit::DaedalusVm& vm, QuestLog& log,
                                   const std::vector<QuestLogLocalizationRefs>& refs);

// Shared filter used by GameScript::saveVar: global mutable INT/FLOAT/STRING
// arrays (including DOCUMENTSREADSTATES[800]) and instances are persisted.
bool isVmVarSerializedBySaveVar(const zenkit::DaedalusSymbol& sym);

} // namespace g3::og
