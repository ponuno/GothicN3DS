// The bake pipeline: scenes in, pak entries out. Shared by the command-line
// tool and the tests.
#pragma once
#include "chunker.h"
#include "far_lod.h"
#include "model_src.h"
#include "pak_writer.h"
#include "scene.h"
#include "script_src.h"
#include "texture_bake.h"
#include "lod.h"
#include "impostor.h"
#include "model_simplify.h"
#include "visibility.h"
#include "vertex_fx.h"
#include "light_bake.h"

#include <functional>
#include <set>
#include <string>
#include <vector>

#include "sun_bake.h"
#include "grass_bake.h"

namespace g3 {

struct BakeOptions {
	ChunkerOptions chunker;
	TexBakeOptions tex;
	unsigned threads = 1;
	bool quiet = false; // do not print the report while baking
	std::string musicDir;  // folder of the WAV renders of the music themes (empty: no music)
	u32 musicRate = 44100; // highest rate of the music (Hz)
	u32 voiceRate = 48000; // highest rate of the spoken lines (Hz): the recordings' own, unless lowered; 0: no speech.pak
	bool voiceIma = false; // the voices as IMA ADPCM (a quarter the size) instead of 16-bit samples
	u32 soundRate = 22050; // highest sample rate of the sounds (Hz); 0: no sound is baked
	std::string debugFile; // where the detailed diagnostic report goes (empty: none; "?": bake_debug.txt beside the output)
	// "Graphics+": ambient occlusion in the vertices (--ao) and the plants'
	// sway (--wind; the importer marks them, without it the marks are dropped).
	AoOptions ao;
	bool wind = false;
	// --probe X Y Z [--probe-radius M]: lists the triangles around that place (metres) in the report, at two stages of the
	// bake (as imported; after the light and occlusion) - to find where a flat patch seen in the game comes from.
	bool probe = false;
	float probeAt[3] = {0, 0, 0};
	float probeRadius = 25.0f;
	// Water is lit the same everywhere (--water-light): the vertex light of its polygons is a fixed blue-green tone of this
	// brightness (0..255) instead of what the source mesh has (big polygons, lightmapped per corner: patches of very
	// different brightness). 0 keeps the source's light.
	u8 waterLight = 200;
	// Fog zones of the world (zCZoneZFog) into data.pak (--fog-zones; off by default: G1 has one) and the water tinted by the zone it lies in
	// (--water-biome S, 0..1, default 0: one colour all over).
	bool fogZones = true;
	float waterBiome = 0.0f;
	// --water-keep A,B: textures (names start with these, case does not matter) that keep the game's picture though a water material uses them.
	std::vector<std::string> waterKeep;
	// The water's texture made here (--water-texture, on; "original" keeps the game's) in this colour (--water-color).
	// Colour by depth and foam in the fine water (--water-shore S, 0..1; needs --water-grid), wet ground at the water's edge
	// (--wet-shore S) and the shade of plants on the ground (--canopy S, rays up to --canopy-reach M); 0 switches each off.
	float waterShore = 1.0f;
	float wetShore = 1.0f;
	float canopy = 0.3f;
	float canopyReach = 1800.0f;
	bool waterTexture = true;
	// The baker's own rain and thunder recordings (weather_sfx_bake.h) into data.pak, before the game's (--no-weather-sfx: not).
	bool weatherSfx = true;
	u8 waterColor[3] = {38, 66, 70}; // fix151: darker (was 92,140,156): the deep body; the ripples mirror the sky over it
	u8 swampColor[3] = {50, 60, 34}; // --swamp-water-color: the deep colour of the swamp's water (fix170)
	u8 swampAlpha = 190;             // --swamp-water-alpha: murkier (more opaque) than the open water
	u8 waterAlpha = 140; // --water-alpha: how opaque that texture is (0..255; lower = more see-through; fix151: was 110)
	// The water cut into a grid of this many cm along the shores (--water-grid; 0: not cut): fine enough for the runtime's
	// waves to lift it corner by corner (WORLDF_WATER_GRID; see water_grid.h). `waterReach`: how far from the shore line
	// (cm, in whole tiles of 16 cells, at least one) the fine water goes (--water-reach).
	float waterGrid = 0.0f;
	float waterReach = 3200.0f;
	// fix185: reflections baked into the fine water's vertex colours (--water-reflect S, 0..1; 0: off, the default; needs
	// --water-grid) and how far its rays look (--water-reflect-reach M). Outdoor worlds only. water_grid.h.
	float waterReflect = 0.0f;
	float waterReflectReach = 6000.0f;
	// cm: water narrower than this (rivers, ponds) gets no waves (--river-width; 0: waves everywhere).
	float riverWidth = 4000.0f;
	// fix140: shore foam (--water-foam S, 0..1: strips of lace along every shore line, 0: none) and the flow of rivers
	// (--river-flow CM_PER_S: water in narrow channels moves along them, downhill; 0: none). water_fx.h.
	float foamMinWidth = 2000.0f; // --foam-min-width M: no foam on water narrower than this across (puddles, ponds, rivers); 0: all
	float waterFoam = 0.8f;
	float riverFlow = 70.0f;
	float waterGlint = 0.0f; // --water-glint S: sun glints, an additive layer of sparkles over the water (0: none; doubles the water)
	// The light of the world's lamps (torches, fire places) baked into the vertices (--lights, light_bake.h).
	LightOptions light;
	// fix148: without --lights, the large triangles near the runtime's lamps are still cut (their light is per corner).
	float lampCell = 150.0f; // cm
	u32 lampExtra = 40000;   // triangles it may add (0: none cut)
	// The sun's shadow on the ground (--sun-shadow, sun_bake.h): a mask per cell of the chunk grid, outdoor worlds only.
	SunOptions sun;
	// The new grass (--grass, grass_bake.h): tufts sown by the density map, outdoor worlds only.
	GrassOptions grass;
	// The far layer (G10, --far-lod): a coarse copy of the world drawn beyond the draw distance.
	FarOptions far;
	// Experimental 2D far LOD for the buildings of the world mesh (--impostor-world).
	WorldImpostorOptions impostorWorld;
	// Visibility (--vis): which parts of the world are hidden from which cell (see visibility.h).
	VisOptions vis;
	LodOptions lod;
	// Fewer triangles in everything (--simplify): the world's meshes in place (lod.h) and the characters' (model_simplify.h).
	SimplifyOptions simplify;
	ModelSimplifyOptions simplifyModels;
	// The inhabitants' bodies and heads keep their mesh in an entry of its own, shared by those that differ in their textures only.
	bool sharedMeshes = false;
	// --npc-lod: a second, coarse body for each character, shown beyond npcLodDistance and swapped for the full one when near.
	bool npcLod = false;
	// --npc-impostor: a 2D billboard model per look for characters seen from afar (meta/npclod).
	bool npcImpostor = false;
	int npcImpostorTile = 32; // atlas tile edge, pixels (power of two)
	// The triangles of every batch reordered for the vertex cache (--no-vcache: left as the chunker made them).
	bool vertexCache = true;
	ModelSimplifyOptions npcLodSimplify = {true, 0.3f, 6.0f, 60, true};
};

struct BakeWorld {
	std::string name;  // asset name: the world is stored as "world/<name>"
	std::string level; // source file name ("OLDMINE.ZEN"): what portals refer to
	SrcScene scene;
};

struct BakeResult {
	std::string report;
	size_t textures = 0;
	size_t chunks = 0;
	size_t models = 0;
	// With scripts:
	size_t characters = 0;  // put into the worlds by their start-up scripts
	size_t looks = 0;       // different looks among them
	size_t looksBaked = 0;  // of which with models
	size_t npcModels = 0;   // skeletons, bodies and heads baked for them
	bool scriptChecked = false, scriptSame = false; // against the reference interpreter
};

// Where the models of the worlds' inhabitants come from. Each call fills
// `model` (the baker names it) and returns false, with the reason in
// model.notes, if there is no such thing. Names are lower case, without
// extension, as the scripts give them ("humans", "hum_grdm_armor").
// fix150: the Barrier's dome (g3ds/barrier.h): triangles in world cm with their texture coordinates.
struct SrcBarrier {
	std::vector<float> pos; // x y z per vertex
	std::vector<float> uv;  // u v per vertex
	std::vector<u32> indices; // triangles
	std::string texture;      // as the material names it ("BARRIERE.TGA")
	std::string mesh;         // the file it came from
};

struct LookSource {
	// The skeleton of a model script with its animations, and no mesh: those
	// a character stands and goes about in, and of the names in `wanted`
	// (animations the scripts mention, upper case) the ones this model has.
	// A name ending in a star stands for every animation beginning like it
	// ("T_BENCH_*": all there is to using a bench).
	// `humanoid`: it has a head of its own.
	std::function<bool(const std::string& script, bool humanoid, const std::set<std::string>& wanted, SrcModel& model)> rig;
	// A body or an armour, in the texture variant `tex` and skin colour `skin`.
	std::function<bool(const std::string& script, const std::string& mesh, int tex, int skin, SrcModel& model)> body;
	std::function<bool(const std::string& script, const std::string& head, int tex, int skin, int teeth, SrcModel& model)> head;
	// A thing lying about in the worlds: the mesh of the visual its script
	// gives (lower case, without extension), one node. May be empty: the
	// things are placed, and not drawn.
	std::function<bool(const std::string& visual, SrcModel& model)> item;
	// A picture by the name the scripts give it ("FIRE_A0.TGA"); false if there is none.
	std::function<bool(const std::string& name, SrcImage& image)> texture;
	// An overlay of a model script ("humans", "HUMANS_MILITIA"): the skeleton and the overlay's own animations.
	std::function<bool(const std::string& base, const std::string& overlay, SrcModel& model)> overlay;
	// The overlays the game has for a model script.
	std::function<std::vector<std::string>(const std::string& base)> overlays;
	// fix150: the Barrier's mesh (MAGICFRONTIER_OUT) as the game has it; false with `why` set if there is none.
	std::function<bool(SrcBarrier& barrier, std::string& why)> barrier;
	// fix151: what a transforming spell makes the player's character (Npc_SetActiveSpellInfo: a wolf, a meatbug): the
	// whole creature - skeleton, body and every animation the hero's own movement and fists ask for - as one model,
	// the way the hero is baked. May be empty: no transformations then.
	std::function<bool(const std::string& script, const std::string& mesh, int tex, int skin, SrcModel& model)> form;
	// fix202: what the game's files have under "<BASE>_" (for the report when no overlay is found).
	std::function<std::string(const std::string& base)> overlayFiles;
};

// The game's scripts: baked into the archive, run to see who lives in the
// worlds, and their inhabitants' models baked along.
struct BakeScripts {
	const SrcScript* script = nullptr;
	// The compiled file the script was read from, if any: it is then checked
	// against the reference interpreter (script_check.h).
	const std::vector<u8>* dat = nullptr;
	// The fight AI tables' script (FIGHT.DAT), baked into "script/fight".
	// Without it the engine looks for the tables in `script`.
	const SrcScript* fight = nullptr;
	// The sounds (SFX.DAT: C_SFX) and the music themes (MUSIC.DAT: C_MUSICTHEME) are scripts of their own in the
	// game; baked into "script/sfx" and "script/music". Without them the engine looks in `script`.
	const SrcScript* sfx = nullptr;
	const SrcScript* music = nullptr;
	// The menus (MENU.DAT: C_MENU, C_MENU_ITEM): baked into "script/menu", the start menu is built from MENU_MAIN; the
	// pictures it and the engine's start and loading screens show become "pic/<name>" (g3ds/pic.h).
	const SrcScript* menu = nullptr;
	// The particle effects (PARTICLEFX.DAT) and the spells' effects (VISUALFX.DAT), likewise: "script/particlefx", "script/visualfx".
	const SrcScript* particles = nullptr;
	const SrcScript* visualfx = nullptr;
	// The bytes of a sound file of the game by name ("DOOR_OPEN.WAV"); without it no sound is baked.
	std::function<bool(const std::string& file, std::vector<u8>& bytes)> soundFile;
	PakWriter* musicPak = nullptr; // where the music goes (bakeMusic); null: none
	LookSource looks; // without it nobody is drawn
};

// "OldMine.ZEN" -> "oldmine"
std::string worldNameFromLevel(const std::string& level);
// The archive name of a texture: "Foo_Bar.TGA" -> "tex/foo_bar".
std::string texturePakName(const std::string& texture);

// Bakes every world into `pak`. Textures are shared between the worlds, and
// portals are resolved against the worlds of this call. The first world is
// the one the game starts in. Throws std::runtime_error on failure.
// Gives the water's triangles the one light all over (BakeOptions::waterLight); what is not water, and the daylight weight, stay.
// Returns how many triangles it set. (0 as the brightness: nothing is changed.)
size_t applyWaterLight(SrcScene& scene, u8 brightness);
// The colour that light has, as a share of the white (the far layer's water is the texture's average in it).
void waterTint(u8 brightness, float rgb[3], bool swamp = false);
// A swamp's water (its texture's name has "swamp" in it: OWODSEA2SWAMP): murky green-brown instead of the blue-green of the rest.
bool isSwampWaterTexture(const std::string& name);
// Tints the water's triangles by the fog zone they lie in (the zone's colour, taken as a hue, by `strength` 0..1 and the zone's
// weight at the triangle's middle). Returns how many triangles changed. Run after applyWaterLight.
size_t applyWaterBiome(SrcScene& scene, float strength);

BakeResult bakeWorlds(std::vector<BakeWorld>& worlds, const BakeOptions& opt, PakWriter& pak);
// The same, plus animated characters. The first model is the player's
// ("meta/hero" names it); its presence switches the game to third person.
BakeResult bakeWorlds(std::vector<BakeWorld>& worlds, const std::vector<SrcModel>& models, const BakeOptions& opt,
                      PakWriter& pak);
// The same, plus the game's scripts and the characters they put into the worlds.
BakeResult bakeWorlds(std::vector<BakeWorld>& worlds, const std::vector<SrcModel>& models, const BakeScripts& scripts,
                      const BakeOptions& opt, PakWriter& pak);

// The name the scripts know a world by: "OldMine.ZEN" -> "OLDMINE".
std::string worldScriptName(const BakeWorld& world);

} // namespace g3
