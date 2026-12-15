// Platform-independent application layer: owns the pak, the world, the
// player and the sky. Platforms feed it input and call update()/render().
#pragma once
#include "g3ds/pak.h"
#include "g3ds/fog.h"
#include "chests.h"
#include "hero.h"
#include "inventory.h"
#include "loot.h"
#include "triggers.h"
#include "particles.h"
#include "blade_trail.h"
#include "blood_stains.h"
#include "shadows.h"
#include "puddles.h"
#include "rain.h"
#include "ripples.h"
#include "godrays.h"
#include "grass.h"
#include "lamps.h"
#include "menu.h"
#include "start_menu.h"
#include "npcs.h"
#include "panel.h"
#include "player.h"
#include "readahead.h"
#include "recorder.h"
#include "settings.h"
#include "sky.h"
#include "barrier.h"
#include "clouds.h"
#include "weather.h"
#include "sound.h"
#include "music.h"
#include "video.h"
#include "speech.h"
#include "ui.h"
#include "world.h"

namespace g3 {

struct Camera {
	Vec3 pos {0, 0, 0};
	float yaw = 0, pitch = 0;
	float fovY = 1.0472f; // 60 degrees
	float zNear = 20.0f;  // cm
	float zFar = 14000.0f;
	// Third person. The view is set up as the game's camera scripts say (the
	// archive carries them, see CameraSet): a range behind the character at
	// an elevation, looking at its hips and then tilted up, so that the
	// character stands in the lower half of the picture. It follows with a
	// lag: the point it looks after trails the character (which is why the
	// view widens when the character runs), and the camera trails the place
	// it should be at (which is why it swings round after a turn).
	float boomRadius = 24.0f;  // how much room the camera keeps from walls (the near plane reaches 30 cm sideways)
	float targetPace = 3.0f;   // 1/s: how eagerly the looked-after point follows the character
	float topDownBelow = 80.0f; // cm: with less room behind than this the camera looks down from above instead
	float topDownRange = 150.0f, topDownElevation = 80.0f;
};

struct Environment {
	float fogStart = 2500.0f; // cm
	float fogEnd = 12000.0f;  // cm; keep it at or below the draw distance
	float timeOfDay = 13.0f;  // hours, 0..24
	float dayLength = 0.0f;   // real seconds per game day; 0 freezes the clock
};

// Where the last update() spent its time, milliseconds.
struct UpdateTimes {
	float stream = 0; // chunks coming and going
	float npcs = 0;   // the inhabitants: who is near, their states and actions ...
	float script = 0; // ... of which inside the scripts' functions
	float player = 0; // the character: steering, walls, ground
	float camera = 0; // finding the camera a place
	float loot = 0;   // the things lying about (inside `npcs`): their light, their models
	// Finer (fix86), for the report: of `npcs` - the inhabitants' own update, the triggers, the particles;
	// of `player` - steering (ledges, overlays, Hero::control), the move (Player::update), the bodies in the way,
	// the character's pose (Hero::follow), the rest (spells, arrows, the recorder, portals).
	float npcUpdate = 0, triggers = 0, particles = 0;
	float heroControl = 0, heroMove = 0, heroBodies = 0, heroFollow = 0, heroRest = 0;
};

// Where render() spent the CPU's time (issuing draw calls), ms (fix86): the world's opaque pass, the
// inhabitants, the things lying about with the movers, the player's character, the rest (sky, shadows,
// water, particles, the overlay).
struct RenderTimes {
	float world = 0, npcs = 0, things = 0, hero = 0, rest = 0;
};

class App {
public:
	// `worldName` may be null: the archive says which world the game starts in.
	bool init(const char* pakPath, const char* worldName);
	void shutdown();

	void update(const Input& in, float dt);
	void render();
	// For finding a fault (fix135, sdmc:/3ds/gothic3ds/debug.txt): parts of the picture left out (RenderSkip bits).
	enum RenderSkip : u32 {
		SKIP_SKY = 1u << 0, SKIP_WORLD = 1u << 1, SKIP_NPCS = 1u << 2, SKIP_THINGS = 1u << 3, SKIP_HERO_SHADOW = 1u << 4,
		SKIP_HERO = 1u << 5, SKIP_GROUND = 1u << 6, SKIP_BLENDED = 1u << 7, SKIP_GODRAYS = 1u << 8, SKIP_RAIN = 1u << 9,
		SKIP_PARTICLES = 1u << 10, SKIP_OVERLAY = 1u << 11, SKIP_GRASS = 1u << 12,
		SKIP_LAMPS = 1u << 13, // fix148: the lamps light nothing (debug.txt lamps / nolamps)
		SKIP_CLOUDS = 1u << 14, // fix186: no clouds' shadows, whatever the menu says (debug.txt noclouds)
		SKIP_REFL_CHARS = 1u << 15, // fix241: no hero or inhabitants in the water's mirror (debug.txt noreflchar)
	};
	void setRenderSkip(u32 skip) { _renderSkip = skip; }
	// fix186, for the tests: the clouds' coverage, 0..1, whatever the weather says (< 0: the weather's).
	void setCloudCoverage(float coverage) { _cloudCoverage = coverage; }
	const Clouds& clouds() const { return _clouds; }
	// debug.txt `noweathersfx`: the baker's own rain and thunder (meta/weathersfx L/N/F) are not taken.
	void setOwnWeatherSfx(bool on) { _ownWeatherSfx = on; }
	u32 renderSkip() const { return _renderSkip; }

	// ---- sound (sound.h) ----
	// The platform's output, given before init(); null: no sound. Must outlive the application.
	void setAudio(AudioOut* out) { _audio = out; }
	Music& music() { return _music; }
	const Music& music() const { return _music; }
	Speech& speech() { return _speech; }
	const Speech& speech() const { return _speech; }
	Speech& chatter() { return _chatter; }
	const Speech& chatter() const { return _chatter; }
	Sound& sound() { return _sound; }
	const Sound& sound() const { return _sound; }
	// While update() is not called (the pause menu): lets sounds that ran out go and keeps the volume current.
	void soundIdle(float dt);

	// Sets draw distance, streaming radii, fog and far plane consistently.
	void setDrawDistance(float cm);
	// The pacer's share of the draw distance (the world and its fog; ignored with the far layer).
	void setDistanceScale(float scale);
	// The far layer's distance as a share of the one set (the pacer shortens it at 30 fps; never under 250 m or the full-detail reach).
	void setFarScale(float scale);
	// Shut in a room (a roof above and walls around): the far layer is then drawn at the shortest reach - behind the walls it is
	// a quarter of the frame's triangles for nothing (a hut in the camp: 17 000 far triangles against 6 700 near ones).
	bool enclosed() const { return _enclosed; }
	// Moves the player's eyes to `eye` (keeps walking or flying as it was).
	void teleport(Vec3 eye);
	// Switches to another world of the archive. `eye` null uses its start
	// point. On failure the current world stays.
	bool enterWorld(u32 worldEntryHash, const Vec3* eye, float yaw);

	// Where the player is (world, position, view, time of day, draw distance),
	// so the next start continues from there. loadState returns false and
	// changes nothing if the file is missing, damaged or names a world that is
	// not in this archive.
	// The file begins with the header of a saved game (saves.h: the name, the
	// world, the picture...), the position after it; a file of before the
	// header loads as it always did.
	bool saveState(const char* path) const;
	bool loadState(const char* path);
	bool loadGameSection(FILE* f);

	// ---- the saved games: ten slots and the quick one (saves.h) ----
	// Where the slots are kept (a folder, made when the first is saved). Unset: "saves" beside the quick save.
	void setSaveDir(const char* dir);
	// The file of a slot: 0 the quick save (the state path), 1..SAVE_SLOTS the player's.
	void slotPath(int slot, char* out, u32 size) const;
	// Into a slot, with the name given (null or empty: one made up, "Колония, день 3"); a screen with a progress bar
	// meanwhile. The menu closes on success; otherwise its line says why not.
	bool saveSlot(int slot, const char* title);
	// From a slot (0: the quick save), with a progress bar over its picture.
	bool loadSlot(int slot);
	// The game may be saved now: not dead, not in a talk.
	bool canSave() const;
	// What the menu shows of a slot (read anew each time a save or load page is opened, or by this).
	// fix208: the save made on leaving the game (its own slot, SAVE_AUTO: the quick save is the player's key's only).
	bool autoSave();
	int latestQuickSlot() const;
	const SaveInfo& slotInfo(int slot) const { return _slots[slot >= 0 && slot < SAVE_ALL ? slot : 0]; }
	void refreshSlots();
	// The game as it is, as a save describes it (the name left empty).
	SaveInfo currentSaveInfo() const;
	// Seconds played: update() counts them (the pause menu does not), the saves keep them.
	double playSeconds() const { return _playSeconds; }
	void setPlaySeconds(double seconds) { _playSeconds = seconds; }
	// The picture of the moment (the frame on show when the menu was opened; for a quick save, the one on show then),
	// THUMB_W x THUMB_H RGB565; null if the backend gave none.
	const u16* savePicture() const { return _savePicOk ? _savePic : nullptr; }
	// The frames the progress screen has drawn (each step of a load or save is one), for tests.
	u32 progressFrames() const { return _progressFrames; }

	// ---- the start menu (start_menu.h): the original's main menu over its start screen ----
	// Opens it (reads the archive's menu script and pictures the first time). While it is open render() draws it
	// instead of the world, and the platform gives startMenuInput() the buttons instead of update().
	void openStartMenu();
	bool startMenuActive() const { return _startActive; }
	// fix201: a video the scripts asked for is playing (the game stands still, A/B/START skip it).
	bool videoActive() const { return _video.active(); }
	const VideoPlayer& video() const { return _video; }
	// Plays a video of video.pak now (the debug menu, the tests); false if there is none such.
	bool playVideo(const char* name);
	// fix202: the player's character is drawn in the armour he wears (its baked look was found).
	bool heroArmorDrawn() const { return _armorReady; }
	const StartMenu& startMenu() const { return _start; }
	struct StartResult {
		bool exit = false;            // "Выход": the platform leaves
		bool settingsChanged = false; // the options changed a setting: apply and keep them (as MENU_CHANGED)
	};
	// New game (the world as init() made it), continue (the quick save), the load page, the options.
	StartResult startMenuInput(const MenuInput& in);
	// The version in the corner of the start menu.
	static const char* versionText();
	float drawDistance() const { return _world.config().drawDistance; }

	Camera& camera() { return _cam; }
	Environment& environment() { return _env; }
	Weather& weather() { return _weather; }
	const Puddles& puddles() const { return _puddles; }
	const Rain& rain() const { return _rain; }
	const Ripples& ripples() const { return _ripples; }
	const GodRays& godRays() const { return _godRays; }
	// Graphics+: the new grass (grass.h; a world baked with --grass) and how far it is drawn now (cm; the menu, the load).
	const Grass& grass() const { return _grass; }
	float grassRadius() const;
	// fix148: the light of torches and fires (lamps.h): the menu's "Свет огней" 0 off, 1 the people and things, 2 the world too.
	const Lamps& lamps() const { return _lamps; }
	// fix150: the Barrier (the menu's "Купол Барьера": 0 off, 1 as in the game, 2 always).
	const Barrier& barrier() const { return _barrier; }
	Player& player() { return _player; }
	const Hero& hero() const { return _hero; }
	// The characters the game's scripts put into the world; not loaded with
	// an archive that has no scripts.
	FrameBudget& frameBudget() { return _budget; } // what the last frame left for loads (set by the platform)
	Npcs& npcs() { return _npcs; }
	const Npcs& npcs() const { return _npcs; }
	// True if the player steers a character (see Input); false with an
	// archive that has none, and while flying.
	bool steersHero() const { return _hero.loaded() && !_player.flying; }
	// Where the player (the character, or the free camera) faces.
	float heading() const { return _hero.loaded() ? _hero.yaw() : _cam.yaw; }
	const CameraSet& cameraSet() const { return _cams; }
	// Third person needs a character; without one the view is first-person.
	bool thirdPerson() const { return _thirdPerson && _hero.loaded(); }
	void setThirdPerson(bool on) { _thirdPerson = on; }
	// True if the character is drawn this frame (not while flying, and not
	// when a wall has pushed the camera into its head).
	bool heroVisible() const { return _heroVisible; }
	// Graphics+ under load (the platform's frame pacer): the plants stand
	// still and only the player's character keeps a shadow, until there is
	// room again. The occlusion costs nothing in the frame and stays.
	void setGfxRelief(bool heavy);
	void setWindRelief(bool halved);
	bool windRelief() const { return _windRelief; }
	bool gfxRelief() const { return _gfxRelief; }
	const Shadows& shadows() const { return _shadows; }
	// How dark the baked sun's shadow is drawn now (0: not at all): the time of day, the weather, the menu.
	float sunShadowDarkness() const;
	World& world() { return _world; }
	const World& world() const { return _world; }
	Pak& pak() { return _pak; }
	// Reading ahead (readahead.h): bytes of cache, 0 for none. Before init(). The menu's switch turns it on and off.
	void setReadAheadBudget(u32 bytes) { _aheadBudget = bytes; }
	// Stereo 3D: the console's 3D slider, 0..1 (0 or a backend without a second eye: drawn once, as usual).
	void setStereo(float strength) { _stereo = strength; }
	ReadAhead& readAhead() { return _ahead; }
	SkyColors skyColors() const {
		SkyColors c = skyColorsAt(_env.timeOfDay);
		if (!_world.indoor()) _weather.apply(c);
		return c;
	}
	const char* error() const { return _error; }
	// Name of the current world asset ("world/oldmine"), for display.
	const char* worldName() const;
	// How many times the world was switched (portals and the debug key).
	u32 worldSwitches() const { return _switches; }
	// Seconds since init; drives texture animation. Settable for reproducible pictures.
	double clock() const { return _clock; }
	float fps() const { return _fps; }
	void setClock(double seconds) { _clock = seconds; }
	// True while the camera is below a water surface.
	bool underwater() const { return _underwater; }
	const UpdateTimes& times() const { return _times; }
	const RenderTimes& renderTimes() const { return _renderTimes; }
	// The last five seconds of the character controller, frame by frame.
	const MoveRecorder& moves() const { return _moves; }

	// What the player has set (menu.h). Change them, then applySettings().
	Settings& settings() { return _settings; }
	const Settings& settings() const { return _settings; }
	// Draw distance, objects, the inhabitants' switches, the view: what of
	// the settings concerns the application. (Frame pacing and the bottom
	// screen are the platform's.)
	void applySettings();
	// The pause menu: while it is open the game stands still (update() is
	// not called) and render() draws it over the picture.
	Menu& menu() { return _menu; }
	Ui& ui() { return _ui; }
	// A line of text in the middle of the picture for a few seconds.
	void toast(const char* text, float seconds = 2.5f);
	// The chapter card: seconds it is still up, and the last one seen.
	float chapterTime() const { return _chapterTime; }
	u32 chapterSeen() const { return _chapterSeen; }
	// Takes the chapter card down, and the ones put up so far with it (for tests that look at the world alone).
	void skipChapters() {
		if (_npcs.loaded()) _chapterSeen = _npcs.game().chapter().serial;
		_chapterTime = 0.0f;
	}
	const char* toastText() const { return _toastTime > 0.0f ? _toast : ""; }
	// Where the position is saved (the menu and getting up after death load from there).
	void setStatePath(const char* path) { _statePath = path; }
	// Runs what the menu asked for (save, load, faults); returns false for
	// MENU_EXIT, which is the platform's to carry out.
	bool menuAction(MenuAction action, const char* statePath);

	// ---- controls and fighting ----
	// How the sticks steer (Settings::scheme): classic until applySettings().
	ControlScheme scheme() const { return _scheme; }
	void setScheme(ControlScheme s) { _scheme = s; }
	// The character the player has locked on to (or fights with), -1 for none.
	int target() const { return _target; }
	bool targetLocked() const { return _locked; }
	// The player's character in the scripts (its hit points and the like).
	const GameNpc* heroNpc() const;
	i32 heroHitPoints() const;
	i32 heroHitPointsMax() const;
	// The player's character was killed: the overlay says so, A loads the position.
	bool heroDead() const { return _hero.down() && _deadTime > 0.0f; }
	// What fighting has come to so far, for the reports.
	struct FightStats {
		u32 blowsLanded = 0, blowsTaken = 0, parried = 0, dodged = 0, finished = 0;
		i32 lastDamage = -1;
	};
	const FightStats& fightStats() const { return _fight; }
	// fix208: one lying knocked out in reach in front, whom the attack finishes off (-1: none).
	int finishTarget() const;

	// ---- the inventory (inventory.cpp; the rules are in inventory.h) ----
	// What the bottom screen shows, brought up to date.
	const InventoryView& inventory();
	// The bottom screen's panel; the platform feeds it and shows its canvas.
	InventoryPanel& panel() { return _panel; }
	// Reads the panel's input and carries out what it asks for (returned: the
	// report and the buttons are the platform's to deal with).
	PanelCommand panelInput(const PanelInput& in, float dt);
	void panelCommand(const PanelCommand& c);
	// What an item is for: drink, eat, put on, take off, take in hand. False
	// if refused (the view's message and a toast say why). The use itself
	// takes its time: see itemBusy().
	bool itemAction(u32 symbol);
	// Quick slots 0..3 (R + D-Pad up, right, down, left).
	bool quickUse(int slot);
	// (fix166) ZL held: the slot chosen on the bottom screen used - a weapon, a bow or a spell in hand (not toggled), the rest as a tap.
	bool quickArm(int slot);
	int quickSlotInHand() const; // the quick slot of what is in hand (or was last), -1 none
	void setQuickSlot(int slot, u32 symbol);
	u32 quickSlot(int slot) const { return slot >= 0 && slot < QUICK_SLOTS ? _quick[slot] : SCRIPT_NONE; }
	// Something is being used or waits for the character's hands.
	bool itemBusy() const { return _job.stage != 0; }
	// ---- fix192 (app_items.cpp): dropping things, the torch, things used in the hands ----
	// Puts `amount` of `symbol` down on the ground in front of the character (the animation of putting a thing down;
	// a worn thing is taken off first, a weapon in the hands refuses). It lies there - in this world, across the
	// worlds and in the saves - until somebody picks it up. False (with a toast) if it cannot now.
	bool dropItem(u32 symbol, i32 amount = 1);
	// The torch (ITEM_KAT_LIGHT): lit in the left hand, or put out (a torch put out is burnt: one less).
	bool toggleTorch(u32 symbol);
	bool torchLit() const { return _torch.lit; }
	u32 torchItem() const { return _torch.lit ? _torch.symbol : SCRIPT_NONE; }
	bool torchShown() const { return _torch.lit && _torch.shown; }
	float torchBurn() const { return _torch.burn; }
	void setTorchBurn(float seconds) { _torch.burn = seconds; } // (tests)
	Vec3 torchFlame() const { return _torch.tip; } // where its flame is (the last frame drawn)
	// A thing used in the hands by its scheme (C_ITEM.SCEMENAME: a broom, a lute ...): the character takes it and goes
	// on with it ("S_BROOM_S1") until he lets go - A, B, the stick, or the thing's action again.
	bool stateItemActive() const { return _job.stage != 0 && _job.state; }
	// Whether the character's model can use the thing by its scheme, and whether it keeps at it (a state "S1" to stay in).
	bool canUseScheme(u32 symbol, bool* keeps = nullptr);
	// In a fight: a weapon in hand, a blow less than 5 s ago, or an enemy
	// close by that is after the character.
	bool heroInCombat() const;
	MusicSituation musicSituation(float dt);
	// Rings and the amulet worn (SCRIPT_NONE for none).
	u32 ring(int i) const { return i >= 0 && i < 2 ? _rings[i] : SCRIPT_NONE; }
	u32 amulet() const { return _amulet; }
	// The faults menu's: a set of things of every kind the scripts define, to
	// try the inventory with. Returns how many kinds were given.
	u32 giveItemKit();
	u32 giveTestKit();
	void debugTeleport(int place); // issue #2: the debug menu's places (Menu::teleportWaypoint)
	u32 giveSpellKit(); // every rune and scroll, mana
	u32 giveCraftKit(); // what the things ask for, and ingredients
	// ---- magic (app_magic.cpp; the rules are the scripts', see game_magic.cpp) ----
	// The rune or scroll chosen (an item symbol, SCRIPT_NONE for none): A casts it in the magic stance.
	u32 spellItem() const { return _spellItem; }
	// Chooses a rune or scroll and takes the magic stance. False (with a toast) if it cannot now.
	bool selectSpell(u32 item);
	// A spell is being charged or released.
	bool spellCasting() const { return _cast.stage != CAST_NONE; }
	// How a spell is going: the charge so far (mana put in) and its level.
	i32 spellInvested() const { return _cast.invested; }
	u8 spellLevel() const { return _cast.level; }
	u32 boltCount() const;
	struct MagicStats {
		u32 casts = 0;     // spells let go
		u32 teleports = 0; // the scripts sent the player somewhere (AI_Teleport)
		u32 bolts = 0;     // projectiles shot
		u32 hits = 0;      // projectiles that struck somebody
		u32 noMana = 0;    // casts refused for want of mana
		i32 lastDamage = -1;
		i32 lastSpell = -1;
		u32 transforms = 0; // fix151: times the player's character became a creature
		u32 noForm = 0;     // ... and could not (no model of it in the archive)
	};
	const MagicStats& magicStats() const { return _magic; }
	// ---- transforming (fix151, app_magic.cpp; OpenGothic's Npc::commitSpell / transformBack) ----
	// The player's character is a transformation's creature now.
	bool heroTransformed() const;
	// Makes him the creature of instance `symbol` (Game::transform) with its whole model ("model/form.<instance>",
	// baked for every creature the scripts' Npc_SetActiveSpellInfo names). False (with a toast) if it cannot be.
	bool heroTransform(u32 symbol);
	// Back to himself (the magic key while transformed; also before a save, a load and on death).
	void heroTransformBack();
	// Bow and crossbow: the arrows shot, the ones that hit, and the last damage.
	struct RangedStats {
		u32 shot = 0, hits = 0, misses = 0, noAmmo = 0;
		i32 lastDamage = -1;
	};
	const RangedStats& rangedStats() const { return _ranged; }
	bool aiming() const { return _shot.stage == SHOT_AIM; }
	// The things lying about in this world, and the one the character could
	// pick up now (A, hands empty; -1 for none).
	const Loot& loot() const { return _loot; }
	Loot& loot() { return _loot; }
	const Particles& particles() const { return _particles; }
	Particles& particles() { return _particles; }
	int lootTarget() const { return _lootTarget; }
	// ---- talks (app_talk.cpp; the rules are npcs.h) ----
	// The character a press of A would talk to (-1 for none), and whether a
	// talk is on (the character stands and listens, the bottom screen has the menu).
	int talkTarget() const { return _talkTarget; }
	bool talking() const { return _npcs.talkView().active; }
	// ---- reading (app_doc.cpp) ----
	// A book, a letter or a map the scripts put up (Doc_Show) is read on the top screen, its pages turned
	// on the bottom one (A / R / D-Pad right: on, L / D-Pad left: back, B: close).
	bool reading() const { return _doc.active; }
	u32 readingPage() const { return _doc.page; }
	u32 readingPages() const { return _doc.pages; }
	// fix192: a map is up, with its picture (and how large: 1 the whole of it on the top screen).
	bool readingMap() const { return _doc.active && _doc.map; }
	bool mapPicture() const { return _doc.active && _doc.map && _doc.pic.loaded(); }
	float mapZoom() const { return _doc.zoom; }
	// Reads an item of the documents' kind (its use function builds the document); false if it gave none.
	bool readItem(u32 symbol);
	// ---- the chests (containers.cpp) ----
	// The containers of this world, the one the character could open now (A; -1
	// for none), and what the character is doing at one.
	const Chests& chests() const { return _chests; }
	Chests& chests() { return _chests; }
	int chestTarget() const { return _chestTarget; }
	// The thing of the world (benches, beds, the grindstone ...) the character could use now (A; a mob's
	// number, -1 for none), and whether he is at one.
	int mobTarget() const { return _mobTarget; }
	int ladderTarget() const { return _ladderTarget; }
	// The name a thing of the world shows (its prompt).
	void mobName(u32 mob, char* out, size_t size) const;
	bool mobInUse() const { return _mobJob.stage != MJ_NONE; }
	bool debugBed(char* out, size_t size) const; // issue #2: the report's line of the nearest bed (none within 4 m: false)
	// The dead the character could search now (A; a character's index, -1 for none), and the
	// one being searched (-1 for none: the open container is a chest).
	int corpseTarget() const { return _corpseTarget; }
	int corpseOpen() const { return _chest.stage != CH_NONE ? _chest.corpse : -1; }
	enum ChestStage : u8 { CH_NONE, CH_LOCK, CH_GLIDE, CH_OPEN, CH_CLOSING };
	// Whether the character has learnt to sneak (the scripts' NPC_TALENT_SNEAK skill).
	bool heroCanSneak() const;
	u8 chestStage() const { return _chest.stage; }
	int chestIndex() const { return _chest.stage != CH_NONE ? int(_chest.index) : -1; }
	// The platform says R is held: the quick slots are shown on the top screen.
	struct ItemStats {
		u32 used = 0;        // potions and food that did their work
		u32 refused = 0;     // requests turned down (in a fight, too weak ...)
		u32 interrupted = 0; // spoilt by a blow
		u32 changed = 0;     // weapons, armour and rings put on or taken off
		u32 pickedUp = 0;    // things picked up from the ground
		u32 dropped = 0;     // fix192: things put down on the ground
		u32 torches = 0;     // ... torches lit
		u32 stateUses = 0;   // ... things used in the hands by their scheme (a broom, a lute)
	};
	const ItemStats& itemStats() const { return _itemStats; }

private:
	float _ikarusMs = 0.0f; // fix195: Ikarus' frame functions this frame, ms
	// Reading.
	struct DocReader {
		enum { MAX_SCREENS = 32, LINES = 14, LINE = 100 };
		bool active = false;
		bool map = false;
		u32 page = 0, pages = 0;
		u32 serial = 0; // of the document last taken from the scripts
		char level[40] = "";
		i32 coords[4] = {};
		// fix192: a map's picture ("pic/<name>", baked from the texture its Doc_SetPage names), how large it is shown
		// (1: the whole on the top screen) and the texel in the middle of the screen; the item that is held while it is read.
		UiPicture pic;
		float zoom = 1.0f, cx = 0.0f, cy = 0.0f;
		u32 held = 0xFFFFFFFFu;
		u8 lineCount[MAX_SCREENS] = {};
		char lines[MAX_SCREENS][LINES][LINE] = {};
		// fix227: what Doc_SetMargins / Doc_SetFont said about the page a screen was cut from.
		bool centered[MAX_SCREENS] = {}; // the lines are centered
		bool bigFont[MAX_SCREENS] = {};  // the large font (the "20" of FONT_OLD_20_...)
		i16 indentLeft[MAX_SCREENS] = {};  // the text area inside the sheet, in screen pixels
		i16 indentRight[MAX_SCREENS] = {};
	};
	// Falling: the highest the feet were since they left the ground, to see how far they dropped when they land.
	void fallCheck();
	void drownCheck(float dt);
	float _drownTime = 0.0f;
	// fix224: the Barrier is solid: outside its dome the hero is pushed back in and hurt.
	void barrierCheck(float dt);
	float _barrierTime = 0.0f;
	void heroLanded(float drop);
	// The clock the scripts set (Wld_SetTime: the sleep until morning): the time jumps under a dip to black.
	float _timeFade = 0.0f;
	static constexpr float kTimeFadeLength = 1.6f;
	float _fallPeak = 0.0f;
	bool _fallAir = false;
	void docUpdate();
	void docLayout(const GameDocument& d);
	void docClose();
	void docCommand(const PanelCommand& c);
	void docMapPan(float dx, float dy); // fix192: the map moved by screen pixels (clamped to its edges)
	float docMapFit() const;           // ... screen pixels per texel of the whole map on the top screen
	void drawDocument();
	int docWidth(const char* text, int size = ui::TEXT) const;
	DocReader _doc;
	// Magic.
	enum CastStage : u8 { CAST_NONE, CAST_INVEST, CAST_SHOOT };
	struct Cast {
		u8 stage = CAST_NONE;
		i16 spell = -1;
		u8 level = 0;
		i32 invested = 0;
		float tick = 0;   // ms since the last mana was put in
		float timer = 0;  // s into the release
		float length = 0; // s the release animation plays
		int target = -1;
		u32 fx = 0;       // the particle effect that follows the hands
		u32 item = 0xFFFFFFFFu;
	};
	struct Bolt {
		bool alive = false;
		bool arrow = false;       // an arrow (gravity, a roll to hit), else a spell
		float pos[3] = {0, 0, 0}, dir[3] = {0, 0, 1};
		float vel[3] = {0, 0, 0}; // cm/s
		i32 dmg[8] = {};          // an arrow: per damage type
		u32 ammo = 0xFFFFFFFFu;   // an arrow: the item it is drawn as
		float hitChance = 1.0f, critChance = 0.0f;
		float stuck = 0;          // s since it came to rest (an arrow stays a moment)
		float travelled = 0, range = 0;
		i16 spell = -1;
		u8 level = 0;
		u32 fx = 0;
		u32 fxCollide = 0;
		int owner = -1;           // who shot it (Game's index); -1: the player's character
	};
	static constexpr u32 MAX_BOLTS = 8;
	// Bow and crossbow: A held aims, let go shoots (then reloads).
	enum ShotStage : u8 { SHOT_NONE, SHOT_AIM, SHOT_SHOOT, SHOT_RELOAD };
	struct Shot {
		u8 stage = SHOT_NONE;
		float time = 0, length = 0;
		bool fired = false;
		bool again = false; // not the first of a run of shots
	};
	Shot _shot;
	void rangedInput(const Input& in);
	void rangedUpdate(float dt);
	void arrowShoot();
	u8 rangedMode();
	void drawArrows(const float light[3]);
	void magicInput(const Input& in);
	void magicUpdate(float dt);
	void castBegin();
	void castRelease(bool letGo);
	void castCommit();
	void castCancel();
	void boltShoot(const GameSpell& sp, i32 spell, i32 level);
	void boltUpdate(float dt);
	void boltImpact(Bolt& b, int victim, Vec3 at);
	// An inhabitant shoots (Npcs::ShotHook): an arrow of its bow (`spell` < 0) or a spell, at `target`.
	static void bloodThunk(void* user, u32 victim, u32 attacker, i32 damage);
	void bloodAt(u32 victim, u32 attacker, i32 damage);
	void drawLowHealth();
	bool _enclosed = false;
	u8 _enclosedVotes = 0;
	float _enclosedClock = 0.0f, _farScaleSet = 1.0f;
	void updateEnclosed(float dt);
	float _bloodPain = 0.0f; // a red flash at the screen's edge after a blow taken (s)
	static bool npcShotThunk(void* user, u32 shooter, int target, i32 spell, i32 level);
	bool npcShot(u32 shooter, int target, i32 spell, i32 level);
	Bolt* freeBolt();
	Vec3 handPos() const;
	u32 nextSpell(int dir) const;
	Cast _cast;
	Bolt _bolts[MAX_BOLTS];
	u32 _spellItem = 0xFFFFFFFFu;
	bool _attackHeld = false;
	MagicStats _magic;
	RangedStats _ranged;
	void checkPortals();
	void soundEvent(const ClipSfxEvent& event, int npc);
	void itemEvent(const ClipSfxEvent& event); // fix154: an item tag of the thing's animation (a forge, a lab)
	void startSound();
	void startSpeech();
	float speechBegin(u32 lineHash, int speaker, bool hero);
	static float speechPlayThunk(void* user, u32 lineHash, int speaker, bool hero);
	static void speechStopThunk(void* user);
	static void speechPrefetchThunk(void* user, u32 lineHash, bool world);
	float chatterBegin(u32 lineHash, int speaker, bool overlay);
	static float chatterThunk(void* user, u32 lineHash, int speaker, bool overlay);
	static void soundEventThunk(void* user, const ClipSfxEvent& event, int npc);
	// The fight's sounds by name ("CS_IAM_ME_FL|CS_IAM"): the first the scripts know, at character `npc`.
	void namedSound(const char* names, int npc, float gain);
	static void namedSoundThunk(void* user, const char* names, int npc, float gain);
	// How fast the player's character goes over the ground (cm/s, smoothed): a pursuer sees it running.
	float _heroSpeed = 0;
	Vec3 _heroLastFeet {0, 0, 0};
	u8 _heroWeaponHeard = 0; // the hero's hands when that last made a sound
	static bool soundLocate(void* user, ScriptInstance* who, Vec3& pos);
	void placeCamera(float dt);
	bool talkCamera(Vec3& look, Vec3& pos);
	// The parts of a frame of the game with a character.
	Input steerInput(const Input& in, float dt);
	void fightInput(const Input& in, float dt);
	void updateTarget(const Input& in, float dt);
	void heroBlow();
	int _finishVictim = -1;
	u8 meleeMode();
	bool heroTake(u8 mode);
	// (fix166) ZL: the next weapon / bow / spell of the quick slots; X: the last one used.
	void heroCycleWeapon();
	bool heroTakeLast();
	bool heroArm(u32 symbol);   // that weapon / bow / spell in hand now (false: cannot)
	void heroSwitchTick();      // the one waiting for the hands to be empty
	u32 _switchTo = 0xFFFFFFFFu;
	float _switchWait = 0;
	static void heroHitThunk(void* user, u32 attacker);
	void heroHit(u32 attacker);
	void syncHeroNpc();
	void respawn(const char* statePath);
	int heroIndex() const;
	bool projectToScreen(Vec3 p, int& x, int& y) const;

	ReadAhead _ahead; // (before the archive and the world, which ask it: it is the last to go)
	u32 _aheadBudget = 0;
	float _stereo = 0.0f;
	Pak _pak;
	AudioOut* _audio = nullptr;
	ScriptVm _sfxVm, _musicVm; // the sounds (SFX.DAT) and music themes (MUSIC.DAT) of the game: scripts of their own
	Sound _sound;
	Music _music;
	VideoPlayer _video; // fix201
	// fix202: the player's character in his armour: the body and head the baker made for that look, drawn on his skeleton.
	Model _armorBody, _armorHead;
	u32 _armorShown = 0xFFFFFFFFu; // the armour item they were made for (none: 0xFFFFFFFF)
	bool _armorReady = false;
	void updateHeroArmor();
	void dropHeroArmor(); // fix217: forget the armour models (their meshes are about to be freed); they are made again on the next draw
	void drawHero();
	void startVideo();
	bool videoUpdate(const Input& in, float dt); // true while a video is on
	void renderVideo();
	float _videoHold = 0; // seconds the skip button has to wait after the start (a press that began it does not end it)
	Speech _speech;
	float _musicScan = 0, _musicHold = 0; // (musicSituation)
	bool _musicAttack = false;
	Speech _chatter {Speech::WORLD_CHANNEL}; // what the world says, outside the player's talk
	World _world;
	static constexpr u32 kWantMobs = 8;
	Vec3 _wantMobs[kWantMobs];
	u32 _wantMobCount = 0, _wantMobFrame = 0;
	Player _player;
	Hero _hero;
	FrameBudget _budget;
	Npcs _npcs;
	Sky _sky;
	Weather _weather;
	Clouds _clouds; // fix186: the clouds' shadows of this frame (render())
	float _cloudCoverage = -1.0f; // >= 0: the share of the land under a cloud, whatever the weather says (setCloudCoverage)
	Camera _cam;
	Environment _env;
	const char* _error = "";
	double _clock = 0;       // seconds since init: drives texture animation
	Barrier _barrier;        // fix150: the colony's Barrier (barrier.h): its dome, lightning, hum and thunder
	void weatherSound(float dt);
	// How dark the sun's shadow is at its darkest (gfx::setSunShadow), by Settings::sunShadows (fix146: was 0.42 for all).
	static constexpr float kSunShadowDark[4] = {0.0f, 0.58f, 0.72f, 0.85f};
	u32 _rainLoop = 0;                  // the rain's sound playing
	const char* _rainName = nullptr;    // the scripts' name of it (null: none)
	const char* _thunderName = nullptr;
	bool _weatherSoundSearched = false;
	float _rainRetry = 0.0f;            // seconds before asking for the rain sound again
	float _thunderWait = -1.0f;         // seconds until the thunder is heard (<0: none)
	u8 _thunderMade = 0;                // how many thunders were made here (engine/weather_sfx.h; 0: the game's own)
	u32 _thunderTurn = 0;
	u32 _renderSkip = 0; // RenderSkip
	bool _ownWeatherSfx = true;
	// The baker's own thunders (meta/weathersfx "N name" near, "F name" far; tools/bake/weather_sfx_bake.h): a near one when the
	// flash is close (its sound follows soon), a far one otherwise, taking turns within each.
	const char* _thunderNear[4] = {};
	const char* _thunderFar[4] = {};
	u8 _thunderNearCount = 0, _thunderFarCount = 0;
	bool _thunderClose = false;         // the thunder waiting is a near one
	float _fps = 60.0f;      // frames per second, smoothed (the counter of Settings::showFps)
	u32 _switches = 0;
	bool _portalLock = false; // just arrived: ignore portals until the player has left their boxes
	bool _underwater = false;
	// fix239: the water plane the reflection was found at, and where it was
	// found. Kept while the player stands by it, so that turning the view
	// cannot pick another water level and mirror the world (and the hero)
	// about the wrong plane.
	float _reflPlane = 0.0f;
	bool _reflPlaneValid = false;
	Vec3 _reflPlaneAt {0.0f, 0.0f, 0.0f};
	u32 _frameNo = 0; // fix246: the frame's number, picks the mirror frames of Settings::reflRate
	bool _thirdPerson = true; // wanted; see thirdPerson()
	bool _heroVisible = false;
	bool _gfxRelief = false;
	bool _windRelief = false;
	float _wavesWanted = 0.0f; // the water's waves as set (cm; StreamConfig::waves is 0 while relieved)
	float _windWanted = 0.0f; // Graphics+ wind as set (StreamConfig::wind is 0 while relieved)
	CameraSet _cams = defaultCameraSet();
	Vec3 _camTarget {0, 0, 0}, _camOrigin {0, 0, 0}; // the looked-after point and the camera, both trailing
	bool _camPlaced = false;   // false: the next frame puts the camera where it belongs at once
	float _camElevation = 0;   // degrees the player has tilted the view away from the script's elevation
	float _eyePitch = 0;       // first person with a character: looking up and down
	UpdateTimes _times;
	RenderTimes _renderTimes;
	MoveRecorder _moves;
	Settings _settings;
	Menu _menu;
	Ui _ui;
	char _toast[96] = "";
	float _toastTime = 0;
	// The chapter card (IntroduceChapter): the last one seen, the one on
	// the screen and for how long it still is.
	u32 _chapterSeen = 0;
	// The diary: what was written before this was seen when it was last looked at; and whether it is looked at now.
	u32 _diarySeen = 0;
	bool _diaryOpen = false;
	int _diaryScroll = 0;  // the top page's text, in pixels
	int _diaryTopic = -2;  // (reset the scroll when the chosen entry changes)
	GameChapter _chapterCard;
	// Its picture (baked "card/<name>"), made while the card is up; null if the archive lacks it.
	gfx::Texture* _chapterPic = nullptr;
	void chapterPictureLoad(const char* texture);
	void chapterPictureFree();
	float _chapterTime = 0, _chapterLength = 0;
	char _menuMessage[48] = "";
	void drawOverlay();
	// Controls: the scheme; the console scheme's camera, which the second
	// stick turns about the character (`_orbitYaw`), and for how long it has
	// been left alone.
	ControlScheme _scheme = CONTROLS_CLASSIC;
	float _orbitYaw = 0;
	float _lookIdle = 10.0f;
	float _steerLag = 0; // how far the character still has to turn (it leans into it)
	// The jump key was held while the hands were busy (inventory, chest, talk,
	// drinking): it does not jump until it has been let go once (B closes the
	// inventory and must not also jump).
	bool _jumpLatch = false;
	// Fighting.
	int _target = -1;
	bool _locked = false;
	float _targetScan = 0, _threatWait = 0;
	u8 _lastWeapon = WEAPON_FIST;
	u8 _heldBefore = 0; // what was in the hands the frame before (WeaponMode)
	float _downTime = 0, _deadTime = 0;
	const char* _statePath = nullptr; // where respawning after death loads from
	// The saved games.
	bool writeSave(const char* path, const char* title);
	bool writeState(FILE* f);
	void captureSavePicture();
	void syncSaveMenu();
	void freeSlotPicture();
	gfx::Texture* thumbTexture(const u16* thumb) const;
	void progressBegin(const char* what, const char* title, gfx::Texture* picture, bool loading = false);
	void progress(float share);
	void progressEnd();
	void drawProgressFrame();
	double _playSeconds = 0;
	u16* _savePic = nullptr;  // THUMB_W x THUMB_H
	bool _savePicOk = false;  // _savePic holds the picture of the moment
	bool _menuShot = false; // taken for this opening of the menu
	SaveInfo _slots[SAVE_ALL];
	int _slotsPage = -1;   // the save or load page the slots were read for (-1: read them again)
	gfx::Texture* _slotPic = nullptr;
	int _slotPicFor = -100; // the slot _slotPic shows (-2: the game as it is)
	SaveMenuView _saveView;
	char _saveDir[160] = "";
	struct Progress {
		bool on = false;
		float share = 0;
		char what[48] = "", title[48] = "";
		gfx::Texture* picture = nullptr;
	} _progress;
	u32 _progressFrames = 0;
	// The start menu, and the original's loading screen (LOADING, PROGRESS, PROGRESS_BAR) while a save is loaded.
	void renderStartMenu();
	void closeStartMenu();
	void menuSound(const char* name);
	static gfx::FrameDesc blankFrame();
	StartMenu _start;
	bool _startActive = false;
	UiPicture _loadingPic, _progressBox, _progressBar;
	FightStats _fight;
	Mat4 _viewProj;
	// The inventory.
	void itemsUpdate(Input& in, float dt);
	void itemMessage(const char* text, bool refusal = true);
	bool startUse(u32 symbol);
	bool equipItem(u32 symbol, const GameItemInfo& it, u8 kind);
	void unequipAll();
	void equipRing(u32 symbol, bool on);
	bool meetsNeeds(const GameItemInfo& it, char* why, u32 size) const;
	void drawItemHud();
	void drawDiaryHud();
	// The inventory's part of the top screen is up (the info box, the hints).
	bool itemOverlay() const;
	void saveInventory(FILE* f) const;
	bool loadInventory(FILE* f);
	enum JobStage : u8 { JOB_NONE, JOB_PUTAWAY, JOB_START, JOB_USING, JOB_SWAP_AWAY, JOB_SWAP_DRAW, JOB_REDRAW };
	struct ItemJob {
		u8 stage = JOB_NONE;
		u8 redraw = 0;      // the weapon to take in hand again afterwards (WEAPON_NONE: none)
		u32 symbol = 0xFFFFFFFFu;
		float wait = 0;     // seconds in this stage
		bool applied = false;
		bool pickup = false; // picking a thing up from the ground (Loot index `loot`)
		u32 loot = 0;
		bool drop = false;   // fix192: putting `amount` of it down on the ground
		i32 amount = 0;
		bool state = false;  // fix192: used in the hands by its scheme until let go (openMob's way through its states)
		bool keep = false;   // fix192: not used up (nothing to do: a lute, a broom)
		bool leaving = false; // fix192: let go, on the way back to standing
		i32 before[6] = {}; // the attributes before the use (to say what it did)
	};
	ItemJob _job;
	// fix192: the torch.
	struct Torch {
		bool lit = false;
		bool shown = false; // in the hand this frame (not while a two-hander, a bow, a spell, a ladder has the hands)
		u32 symbol = 0xFFFFFFFFu;
		u32 look = 0xFFFFFFFFu; // the item whose model is in the hand (a burning torch's look is a world of its own: ItLsTorch's then)
		u32 flame = 0;      // the particles' handle
		u32 flameWorld = 0; // the world it was started in
		float burn = 360.0f; // fix213: seconds it still burns (then it is spent, as in the original)
		bool tipKnown = false;
		Vec3 tip {0, 0, 0}; // where the flame is (the far end of the torch), from the last frame drawn
	};
	Torch _torch;
	// fix225: the white trail of a blade in a blow (the hero's and the inhabitants'): the surface the blade sweeps.
	BladeTrail _bladeTrail;
	void npcSwing(u32 npc, Vec3 base, Vec3 tip, bool on);
	static void npcSwingThunk(void* user, u32 npc, Vec3 base, Vec3 tip, bool on);
	void torchUpdate(float dt);
	void torchOut(bool burnt, const char* why);
	void drawHeldItems(); // the torch in the left hand, the thing being used in the right
	bool startStateItem(u32 symbol);
	void stateItemFrame(Input& in, float dt); // a frame of a job with `state`
	bool dropFrame();                          // the moment of a drop: where it lands; false if nowhere
	void dropRelease(u32 symbol, i32 left);    // takes off what is dropped and worn
	u32 _queued = 0xFFFFFFFFu; // the next request, waiting for this one
	u32 _rings[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
	u32 _amulet = 0xFFFFFFFFu;
	u32 _quick[QUICK_SLOTS] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
	                           0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
	float _calm = 100.0f;      // seconds since the character was last in a fight
	u32 _lastBlows = 0;
	// The pictures of the things (baked "icon/<visual>") and the ones the archive lacks.
	ItemPictures _pictures;
	PanelSkin _skin; // the game's own interface pictures for the bottom screen
	UiPicture _barBack, _barHealth, _barMana, _barMisc; // ... and the top screen's (the target, the hero)
	UiPicture _logPaper; // the diary's page on the top screen
	u16 _noPicture[256] = {};
	u32 _noPictureCount = 0;
	i16 thumbOf(u16 visual);
	// One line of the inventory (or of a chest, `carried` false): name, picture, action, info box.
	void fillEntry(ItemEntry& e, u32 symbol, i32 count, const GameNpc& h, bool carried);
	// The thing turning in the top screen's info box: its model.
	Model _showModel;
	u16 _showVisual = 0;
	bool _showTried = false;
	u32 _showSymbol = 0xFFFFFFFFu;
	void drawShowcase();
	u32 _logStamp = 0;	float _hostileScan = 0;
	bool _respawnPending = false; // fix214: A on the death screen: loaded at the start of the next frame
	u8 _fontApplied = 255;     // fix214: the interface font the overlay was made with (Settings::interfaceFont)
	void loadInterfaceFont();
	u32 _invStamp = 0;         // what the view was made from (a hash)
	u32 _equipVersion = 0;     // counts changes of what is worn
	ItemStats _itemStats;
	InventoryView _inv;
	InventoryPanel _panel;
	Loot _loot;
	Triggers _triggers; // gates, lifts and the triggers that move them (triggers.h)
	static void triggerSoundThunk(void* user, const char* name, Vec3 at);
public:
	const Triggers& triggers() const { return _triggers; }
	Triggers& triggers() { return _triggers; }
private:
	Particles _particles;
	BloodStains _bloodStains;
	Shadows _shadows;
	Puddles _puddles;
	Rain _rain;
	Ripples _ripples; // rings round whoever is in the water (fix141)
	GodRays _godRays;
	Grass _grass;
	// The world's fog zones (swamp, orc city ...): the fog follows the region the camera is in (world/<name>/fog; none: as before).
	void loadFogZones();
	enum { FOG_ZONES_MAX = 256 };
	FogZone* _fogZones = nullptr;
	u32 _fogZoneCount = 0;
	Lamps _lamps;
	double _lampClock = -1.0; // the clock of the lamps' last update (their dt)
	void updateLamps();
	int _lootTarget = -1;
	// The chests.
	Chests _chests;
	void scriptChests(bool on); // fix199
	u32 _scriptChestMisses = 0;
	int _chestTarget = -1;
	int _corpseTarget = -1;
	struct ChestJob {
		u8 stage = CH_NONE;
		u32 index = 0;
		float time = 0;
		Vec3 from {0, 0, 0}, to {0, 0, 0};
		float floorY = 0;    // the floor at the place used: the body is held at it (a bench's collision must not lift him)
		float yawFrom = 0, yawTo = 0;
		u8 progress = 0, picks = 0;
		int corpse = -1;     // a dead character's index when it is a body that is searched (then `index` is unused)
		bool shown = false;  // the chest page has been put up (closing it ends the use)
		char news[64] = ""; // the lock page's line (a pick broke)
		int door = -1;      // a door's lock being picked (Triggers' index), not a chest's
	};
	ChestJob _chest;
	// The world's things the player uses (interact.cpp): benches, beds, the grindstone, fires, levers ...
	// Only those the world's maker gave a name (a thing without one is for the inhabitants).
	struct MobJob {
		u8 stage = 0; // MJ_*
		u32 mob = 0;
		float time = 0;
		Vec3 from {0, 0, 0}, to {0, 0, 0};
		float floorY = 0; // the floor at the place used: the body is held at it (a bench's own shape must not lift him)
		float yawFrom = 0, yawTo = 0;
		bool stay = false;   // held until the player lets go (a bed, a bench)
		bool ran = false;    // its state function has run
		u8 slotKind = 0;     // the place used (MobSlotKind): which "_FRONT" / "_BACK" animations
		bool bed = false;    // a bed: lying in it, the sleep talk (the scripts', else the engine's menu of hours)
		bool talked = false; // a talk came up while in it: he gets up when it is over
		bool offered = false; // the engine's sleep menu has been put up
		bool sleepScript = false; // fix208: the scripts' SLEEPABIT_S1 was run for a bed without a function: its talk is awaited
		u32 hand = 0xFFFFFFFFu; // fix154: the item in his hand at it (the thing's animations put it there), SCRIPT_NONE: none
		bool stickWas = false;  // issue #2: the stick was pushed (forward / back step the states once per push)
		bool stickFree = false; // issue #2: the stick has been let go since he got to it (only then does it get him up)
	};
	enum MobStage : u8 { MJ_NONE, MJ_GLIDE, MJ_IN, MJ_HELD, MJ_OUT };
	MobJob _mobJob;
	int _mobTarget = -1;
	int _doorTarget = -1; // the door in front (Triggers' index), -1: none
	int _ladderTarget = -1; // a ladder to take hold of with A (World's index), -1: none
	bool _ladderTop = false; // ... from its top
	void doorUse(u32 door);
	void mobUpdate(Input& in, float dt);
	int mobNearest(float* distance = nullptr) const; // (`distance`: to the thing or its place, cm)
	bool mobStart(u32 mob);
	void mobEnd(bool hurried);
	// (fix153) The thing's state function for `state` ("<onStateFunc>_S<state>", OpenGothic's invokeStateFunc);
	// with `whole`, the bare name stands in when there is none. True if one ran.
	bool mobStateFunc(u32 mob, int state, bool whole = false);
public:
	struct MobUseStats {
		u32 stateCalls = 0; // state functions run (S1.., S0)
		u32 talks = 0;      // times a thing's function put up a talk of his own (a workbench's, a bed's)
	};
	const MobUseStats& mobUseStats() const { return _mobUse; }
	// The thing the character is at now (-1: none) and how far he is with it (MobStage).
	int mobUsed() const { return _mobJob.stage != MJ_NONE ? int(_mobJob.mob) : -1; }
	u8 mobStage() const { return _mobJob.stage; }
	// Uses the thing as the player's A would (for the tests).
	bool useMob(u32 mob) { return mobStart(mob); }
private:
	MobUseStats _mobUse;
	void talkUpdate(Input& in, float dt);
	void drawSubtitle();
	int _talkTarget = -1;
	// fix224: the subtitle's lines are wrapped once per line, not every frame (the talk's text is the same for seconds).
	u32 _subHash = 0;
	int _subCount = 0;
	char _subLines[4][320] = {};
	void chestUpdate(Input& in, float dt);
	void chestCommand(const PanelCommand& c);
	void chestStart(u32 index);
	void corpseStart(u32 npc);
	// What a body has to give: its things (not the armour it wears), in the order it got them.
	u32 corpseStackCount(u32 npc) const;
	bool corpseStack(u32 npc, u32 k, u32& symbol, i32& count) const;
	i32 corpseTake(u32 npc, u32 symbol, i32 amount);
	int corpseNearest(bool any) const;
	const char* corpseName(u32 npc, char* out, size_t size) const;
	void chestBegin();         // walks to the chest and opens it
	void chestEnd(bool hurried);
	void chestLid(bool open); // the lid of the chest in use turns (a mover of the baker's)
	void chestMove(u32 symbol, i32 amount, bool toChest);
	void chestView(const GameNpc& hero);
	const char* chestName(u32 index) const; // "Большой сундук" ...
	// ---- trade (trade.cpp) ----
	// The wares of the trader the player talks to: his things, not the money and not what he wears, in the order
	// he got them. `k`-th stack, false past the last.
	bool traderStack(u32 npc, u32 k, u32& symbol, i32& count) const;
	void tradeMove(u32 symbol, i32 amount, bool sell);
	void tradeView(const GameNpc& hero);              // the trade page: the wares into _inv.chest
	void tradeDecoratePack(InventoryView& v);         // prices on the pack's things, the money left out
};

} // namespace g3
