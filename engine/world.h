// Streaming world: keeps the chunks around the camera resident, frees the
// rest, and draws what is inside the frustum - opaque batches front to back,
// then translucent ones (water, glow) back to front.
#pragma once
#include "g3ds/math.h"
#include "g3ds/pak.h"
#include "collision.h"
#include "g3ds/world.h"
#include "frame_budget.h"
#include "gfx.h"
#include "loader.h"

namespace g3 {

struct StreamConfig {
	float loadRadius = 14000.0f;   // cm: chunks closer than this get loaded
	float unloadRadius = 18000.0f; // cm: chunks farther than this get freed
	float drawDistance = 12000.0f; // cm: matches the fog; farther chunks are skipped
	float lodDistance = 0.0f;      // cm: chunks wholly farther than this are drawn with their simplified stand-ins (0: never)
	float distanceScale = 1.0f;    // the pacer's share of it actually drawn (the fog follows: App::setDistanceScale)
	// How far each DetailClass is drawn. Small and medium objects (barrels,
	// bushes, fences) are most of the world's triangles but invisible from afar.
	float detailDistance[DETAIL_COUNT] = {1.0e9f, 7000.0f, 3500.0f};
	// Scales the distances of the smaller classes; the frame pacer lowers it
	// when the GPU cannot keep up.
	float detailScale = 1.0f;
	// How many of the four thinning layers of the small objects are drawn (4: all; the rest of the
	// bushes, stones and litter is left out for a sparser, lighter picture).
	u8 smallLayers = 4;
	// Small objects by size (worlds baked with size bands, g3ds/world.h sizeBandOf): a band is drawn only as far as
	// its smallest things are still this many pixels across on the screen (a 15 cm cup: about 16 m; 0: off, by the
	// class alone). `focalPx`: pixels per radian of the picture's middle (240 high, 60 degrees: 208).
	float sizePixels = 4.0f;
	float focalPx = 208.0f;
	// What is drawn goes this much farther out than it comes in (1.1: 10%
	// farther), so that an object at its distance does not come and go with
	// every step and every sway of the camera.
	float detailHysteresis = 1.1f;
	// Objects coming into their distance are dissolved in over this long,
	// and dissolved out again when they leave it (see gfx::setFade); 0: they
	// appear and vanish at once, as before. Off-screen they change at once.
	float fadeMs = 400.0f;
	// The simplified stand-ins and the full chunk dissolve into each other slower than objects do (a swap that near is seen),
	// and the way back to the full chunk waits until it is this share of the distance (hysteresis: no flicker at the edge).
	float lodFadeMs = 900.0f;
	float lodHysteresis = 0.8f;
	// With the far layer: a chunk within this share of the draw distance from its edge (at most edgeFadeMax cm) dissolves
	// out as it nears it, the far layer showing through; 0: chunks and far layer meet at the draw distance, as before.
	float edgeFadeShare = 0.3f;
	float edgeFadeMax = 1500.0f;
	// What the last frame left (platform-set): a chunk or texture is handed over only if it fits, by the cost measured of
	// the ones before. Null: no limit.
	const FrameBudget* budget = nullptr;
	u32 maxLoadsPerFrame = 2;      // chunks handed to the GPU per frame: bounds the upload hitch
	u32 readAheadChunks = 2;       // chunks after those being read whose bytes are read ahead from the card (with a ReadAhead)
	u32 maxInFlight = 2;           // chunks being read at once in the background (nearer wishes wait: what is read is still wanted when it arrives)
	// Worlds baked with WORLDF_TIERS: chunks of medium and small objects (tier 1, 2) are wanted only
	// where those are drawn: out to the class's detailDistance, a tenth farther (detailHysteresis) and
	// `detailLead` beyond that, so that they are there when the camera gets to the distance. They are
	// freed `detailSlack` farther out still. Never farther than loadRadius / unloadRadius.
	float detailLead = 1500.0f;
	float detailSlack = 1200.0f;
	// When memory is short a chunk is as good as a plain chunk this much farther away: the world around
	// the camera is worth more than the objects in it (a hole shows, a missing barrel does not).
	float tierBias[DETAIL_COUNT] = {0.0f, 1500.0f, 2500.0f};
	// Chunks ahead of the way the camera moves count this much nearer, those behind it this much farther
	// (cm), for what is loaded first and what is freed first. 0: only distance counts.
	// Chunks ahead of the way the camera goes are wanted this much farther out (cm, at most; the unload distance is the
	// limit), so that they are there before the camera is. 0: the same distance all round.
	float headLead = 0.0f;
	float aheadBonus = 800.0f;
	float behindPenalty = 800.0f;
	u32 maxTextureLoadsPerFrame = 4; // same for textures, background streaming only
	u32 memoryBudget = 24u << 20;  // bytes of mesh + texture memory for the world (at most)
	// Where the platform can say how much memory for meshes and textures is
	// free right now (the 3DS: the linear heap), the world takes no more than
	// what it holds plus that, less `memoryReserve` for everything else that
	// lives there (characters, particles, sound, the overlay). Null: only
	// memoryBudget counts. See World::budget().
	u32 (*freeMemory)() = nullptr;
	u32 memoryReserve = 6u << 20;
	// Background streaming: reading, unpacking and collision building happen
	// off the frame, and textures arrive a few per frame after their chunk.
	// Set both before open(). Without `worker` the same pipeline runs on the
	// calling thread (no threads needed, but no smoother either).
	bool background = false;
	bool worker = true;
	// A renderer embedded in another engine that owns gameplay collision does
	// not need the chunk colliders. Skipping them removes a large CPU/heap cost
	// from every chunk load.
	bool skipCollision = false;
	// Of a chunk in view only the clusters in view and this side of the fog's
	// end are drawn. Off: the whole chunk, as before there were clusters (for
	// comparing).
	bool clusterCulling = true;
	// Graphics+ (gfx::ChunkFx): how much the baked ambient occlusion darkens
	// the light (0..1) and how strongly the plants sway (0 still, 1 as baked,
	// up to 2). Nothing of either in a world baked without it (WORLDF_AO,
	// WORLDF_WIND): hasOcclusion(), hasWind().
	float occlusion = 0.0f;
	float windWeather = 1.0f; // the weather's say on the wind (Weather::windScale), 1 indoors
	float wind = 0.0f;
	// Waves on the water (gfx::ChunkFx::waveHeight): how high the crest lifts the surface, cm; 0 still. Only in a
	// world baked with a fine water grid (hasWaterGrid()).
	float waves = 0.0f;
	// The water's glint (gfx::ChunkFx::waterGlint): unit vector towards the sun and 0..1 strength of the Blinn-Phong
	// highlight and of the Fresnel brightening. The app sets the sun each frame; waterGlint is a quality setting.
	float waterSun[3] = {0.35f, 0.80f, 0.45f};
	float waterGlint = 0.55f;
	// The sun's shadow on the ground (a world baked with --sun-shadow; hasSunMasks()): the masks are loaded with the
	// chunks and handed to the drawing (gfx::ChunkFx::sun); how dark they make the ground is gfx::setSunShadow's.
	bool sunMasks = false;
	// fix186: the clouds' shadows are written into the sun's masks (updateClouds; needs sunMasks): the masks keep a copy of
	// what they were baked with.
	bool clouds = false;
	// The far layer (G10; a world baked with --far-lod): drawn out to here, cm,
	// where the chunks are not - beyond drawDistance, and in place of chunks
	// not loaded yet. 0 (or no farther than drawDistance): not drawn, and not
	// held in memory either.
	float farDistance = 0.0f;
	// In place of chunks not loaded yet within drawDistance the far layer fills in (true), or the gap is left as it is
	// and the far layer is only beyond drawDistance (false): its flat, untextured colours are not seen close by.
	bool farFillNear = true;
	// Baked visibility (a world baked with --vis; hasVisibility()): what the table says cannot be seen from the
	// camera's cell is not drawn. Held in memory (about a megabyte) only while this is on.
	bool visibility = false;
};

struct WorldStats {
	u32 chunksTotal;
	u32 chunksLoaded;
	u32 chunksDrawn;
	u32 chunksPending;   // wanted but not loaded yet
	u32 pendingDetail;   // of them: chunks of medium and small objects (tier 1, 2)
	u32 loadedDetail;    // of chunksLoaded: tier 1, 2
	u32 detailBytes;     // of residentBytes: their meshes
	u32 chunksInFlight;  // of those: being read in the background
	u32 texturesWaiting; // textures of resident chunks that have not arrived yet
	u32 texturesLoaded;
	u32 drawCalls;       // both passes
	u32 blendedDrawCalls;
	u32 windyDrawCalls;  // of them: plants swaying (the vertex shader does more there)
	u32 waveDrawCalls;   // of them: water with waves (WorldF_WATER_GRID, the setting on)
	u32 waveTriangles;   // their triangles
	u32 lampDrawCalls;   // fix148: draw calls lit by lamps (Lamps::pick; the console draws them with the lamps' entry)
	u32 lampTriangles;   // their triangles
	u32 batchesCulled;   // batches of visible chunks skipped: out of view or too far for their size
	u32 sizeCulled;      // of them: small objects nearer than their class's distance, but too small to be seen there
	u32 batchesMerged;   // batches that went out in the draw call of the one before them
	u32 chunksEdgeFading; // chunks drawn dissolving at the draw distance (over the far layer)
	u32 batchesFading;   // batches drawn dissolving in or out (each a draw call of its own)
	u32 trianglesDrawn;
	u32 trisByDetail[3]; // drawn: level geometry and large objects / medium / small (DetailClass)
	u32 trisByDist[3];   // drawn, by the batch's cluster box: nearer than 12 m / 12-25 m / farther
	u32 lodChunks;       // clusters drawn this frame with their simplified stand-ins
	u32 lodTriangles;    // of the drawn triangles: those of the stand-ins
	u32 trianglesInChunks; // all the triangles of the chunks drawn: what drawing whole chunks would cost
	u32 clustersTested;  // boxes of visible chunks looked at ...
	u32 clustersCulled;  // ... and of them wholly out of view or past the fog
	u32 loadsThisFrame;
	u32 budgetRejects;   // chunks the budget had no room for (cumulative; a chunk that keeps waiting counts once)
	u32 allocRejects;    // loads the allocator refused though the budget had room (memory too fragmented; cumulative)
	u32 evictions;       // far chunks freed to make room for nearer ones (cumulative)
	u32 lastFailKB;      // the chunk (its blob, KB) whose loading ran out of heap last
	u32 allocJobs;       // of allocRejects: the loader's own malloc (blob, collision) failed - the ordinary heap, not the linear one
	u32 inFlight;        // chunks being read by the loader now
	u32 loadFailures;    // corrupt or missing data (cumulative)
	u32 residentBytes;   // mesh + texture bytes owned by the world
	u32 peakResidentBytes;
	u32 budgetBytes;     // the budget of the last update (World::budget())
	u32 collisionBytes;  // CPU-side collision data of the resident chunks
	// The far layer (StreamConfig::farDistance).
	u32 farDrawCalls;    // (also counted in drawCalls)
	u32 farTriangles;    // drawn this frame (not in trianglesDrawn)
	u32 farTiles;        // tiles of it drawn this frame
	u32 farSeams;        // strips along its seams to chunks drawn in full
	u32 farBytes;        // its meshes (0: not loaded)
	// Visibility (StreamConfig::visibility).
	u32 chunksHidden;    // chunks in reach not drawn at all this frame: the table says all of them is hidden
	u32 clustersHidden;  // clusters of the others not drawn for the same reason (counted in the draw pass)
	u32 visBytes;        // the table in memory (0: not loaded)
	bool visRow;         // the camera's cell has a row in the table
};

// For finding faults (debug.txt `noladderinfo`): world/<name>/ladderinfo is not read (before a world is opened).
void setLadderInfoWanted(bool on);
void setLadderInfoUsed(bool on);
extern bool gLadderInfoUsed;

class World {
public:
	World() = default;
	~World() { close(); }
	World(const World&) = delete;
	World& operator=(const World&) = delete;

	bool open(Pak* pak, const char* name);
	// `entryHash` is the pak hash of the world asset (what portals store).
	bool open(Pak* pak, u32 entryHash);
	void close();
	bool isOpen() const { return _pak != nullptr; }

	const WorldHeader& header() const { return _hdr; }
	// Chunk table access (statistics, tests).
	const ChunkInfo& chunkInfo(u32 index) const { return _chunks[index]; }
	bool chunkResident(u32 index) const { return _loaded[index].mesh != nullptr; }
	// 0: the world and big things (or everything, in a world without WORLDF_TIERS); 1, 2: medium, small objects only.
	u32 chunkTier(u32 index) const { return _tier ? _tier[index] : 0u; }
	// Things of the world a character needs right now (a bench under a sitting man, a bed): the chunks around `p` are
	// loaded first, whatever their size class (fix92); and settledAt() says whether they have all arrived, so that nobody
	// is shown sitting on air.
	void wantAt(Vec3 p) const;
	bool settledAt(Vec3 p) const;
	bool hasTiers() const { return (_hdr.flags & WORLDF_TIERS) != 0; }
	u32 entryHash() const { return _entryHash; }
	StreamConfig& config() { return _cfg; }
	const StreamConfig& config() const { return _cfg; }
	const WorldStats& stats() const { return _stats; }

	// Loads/unloads chunks around the camera. Call once per frame.
	void update(Vec3 camera);
	// Loads everything inside loadRadius immediately (loading screen).
	void preload(Vec3 camera);
	// True if chunks are streamed in the background, and whether a worker
	// thread does it.
	// Chunks about to be wanted are read from the card ahead of time (readahead.h); the loader reads through it too.
	void setReadAhead(class ReadAhead* ahead);
	bool backgroundStreaming() const { return _loader.running(); }
	bool workerThread() const { return _loader.threaded(); }
	// The longest a background job took since the last call, ms.
	float takeWorstLoadMs() { return _loader.takeWorstJobMs(); }
	// Opaque geometry; gfx::frameBegin must have been called. `timeMs` drives
	// texture animation and scrolling. `reflection` (a second pass inside the
	// same frame, for the water's planar reflections): the water itself and
	// everything wholly below its surface is not drawn, and the frame state
	// that drives the dissolves is left as it was afterwards; `waterY` is the
	// water level, cm. Runs before the main pass.
	void draw(const Mat4& viewProj, Vec3 camera, u32 timeMs, bool reflection = false, float waterY = 0.0f);
	// Translucent geometry of the chunks draw() found visible. Call after
	// gfx::setPass(PASS_BLEND).
	void drawBlended();

	// Collision against the resident chunks (see collision.h).
	// `light`, if given, receives the baked light (r g b) and the daylight
	// weight of the surface that was hit: what a character standing there is
	// lit with.
	// `group`, if given, receives the material group of the surface (what a step on it sounds like).
	bool rayDown(Vec3 from, float maxDrop, float& hitY, Vec3& normal, u8* light = nullptr, u8* group = nullptr) const;
	bool pushSphere(Vec3& center, float radius) const;
	// True if nothing solid reaches into the box (a quick "all clear": false
	// only says that something may be there).
	bool boxFree(const float mn[3], const float mx[3]) const;
	// True if nothing that collides comes within `radius` of the straight
	// line from `a` to `b` (a sphere stepped along it): who stands at `a`
	// sees `b`. Only loaded chunks count.
	bool lineFree(Vec3 a, Vec3 b, float radius = 8.0f) const;
	// True if something solid one cannot see through stands between `a` and `b` (a thin line, not a sphere):
	// walls, roofs, the ground and big objects of the loaded chunks of the world itself (not those of medium and
	// small objects, nor leaves, fences or glass), and shut doors and gates. For telling who is hidden from the eye.
	bool sightBlocked(Vec3 a, Vec3 b) const;
	// fix206: the same line for the characters' senses: everything that collides stops it - objects of every size,
	// fences and grates too (what the old stepped sphere of lineFree stopped), and shut doors and gates. One walk
	// along the line through the collision grid, where lineFree pushed a sphere a hundred times and more over every
	// loaded chunk (the senses cost 20-50 ms a frame on the console).
	bool sightFree(Vec3 a, Vec3 b) const;
	// Where leaves hang (the light shafts stand under them): the boxes of the batches of swaying materials (MATF_WIND;
	// in a world baked without --wind, cut-out ones) of the loaded chunks within `radius` cm of `around` on x/z, at
	// least `minHeight` cm tall - crowns of trees, not grass. At most `max`; returns how many.
	struct PlantBox {
		float bbMin[3], bbMax[3];
	};
	u32 plantBoxes(Vec3 around, float radius, float minHeight, PlantBox* out, u32 max) const;
	// What moves and is solid (gates, lifts, shut doors: triggers.h) - asked by these queries too; null: nothing.
	void setDynamic(const class Triggers* dynamic) { _dynamic = dynamic; }
	// fix148: the lamps that light the world's draws round them (null: none). The world asks them once a box of a chunk.
	void setLamps(class Lamps* lamps) { _lamps = lamps; }
	class Lamps* lamps() const { return _lamps; }
	// Highest water surface under `from`, no lower than from.y - maxDrop.
	// `waveWeight`, if given, receives how much of the waves lifts the water there (0..1; 0 where it is still).
	bool waterBelow(Vec3 from, float maxDrop, float& surfaceY, float* waveWeight = nullptr) const;
	// The waves as drawn now: the time they run on (seconds) and the crest height (cm; 0 = still).
	double waveSeconds() const { return _windSeconds; }
	// The wind of this frame for what is drawn beside the chunks with its own sway (the grass, grass.h): the push and the
	// wave's phase at `origin`, as the plants of the chunks get them (all zero while the wind is off). After draw().
	void grassFx(const float origin[3], gfx::ChunkFx& fx) const;
	float waveHeight() const { return _waveHeight; }

	// fix186: the clouds' shadows. Once a frame before draw(): the field of this frame and the strength the sun's shadow
	// has now (gfx::setSunShadow's). Writes a few of the resident sun's masks anew with both in them; the chunks of a mask
	// written so are drawn with gfx::ChunkFx::sunDark 1. With WorldConfig::clouds off it puts back what was changed.
	void updateClouds(const class Clouds& clouds, float sunDark);
	// What the clouds leave of the sky's light at (x, z) now (1: no cloud, or none drawn) - for what takes no mask.
	float cloudShade(float x, float z) const;
	u32 cloudMasksWritten() const { return _cloudWrites; }
	// For the tests: how many of the resident masks carry the clouds now.
	u32 cloudMasksReady() const;

	// The portal whose box contains `p`, or null.
	const WorldPortal* portalAt(Vec3 p) const;
	// The ladder whose climbing box contains `p`, or null.
	const WorldLadder* ladderAt(Vec3 p) const;
	// The ladders: their climbing boxes, and what the bake knew of each ladder itself
	// ("world/<name>/ladderinfo", optional: null without it, or for a ladder it says nothing of).
	u32 ladderCount() const { return _hdr.ladderCount; }
	const WorldLadder& ladder(u32 i) const { return _ladders[i]; }
	const LadderInfo* ladderInfo(u32 i) const {
		return gLadderInfoUsed && _ladderInfo && i < _hdr.ladderCount && _ladderInfo[i].halfWidth > 0.0f ? &_ladderInfo[i] : nullptr;
	}
	bool indoor() const { return (_hdr.flags & WORLDF_INDOOR) != 0; }
	// Whether the world was baked with Graphics+ data (g3ds-bake --ao, --wind).
	bool hasOcclusion() const { return (_hdr.flags & WORLDF_AO) != 0; }
	bool hasWind() const { return (_hdr.flags & WORLDF_WIND) != 0; }
	bool hasWaterGrid() const { return (_hdr.flags & WORLDF_WATER_GRID) != 0; }
	// Whether the world has the sun's shadow baked (g3ds-bake --sun-shadow), and for which sun (unit vector to it).
	bool hasSunMasks() const { return _sun != nullptr; }
	const float* sunMaskDirection() const { return _sunHdr.dir; }
	float sunMaskHour() const { return _sunHdr.hour; }
	// Whether the world has a far layer (g3ds-bake --far-lod), and whether it
	// is drawn now: loaded and asked to reach beyond the draw distance.
	bool hasFarLayer() const { return _hdr.farEntry != 0 && !indoor(); }
	// How far chunks are drawn now: the draw distance, shortened by the pacer (not with the far layer).
	float drawReach() const { return _farTiles != nullptr && _cfg.farDistance > _cfg.drawDistance ? _cfg.drawDistance : _cfg.drawDistance * _cfg.distanceScale; }
	bool farActive() const { return _farTiles != nullptr && _cfg.farDistance > _cfg.drawDistance; }
	// Whether the world has a visibility table (g3ds-bake --vis), and whether it is used now.
	bool hasVisibility() const { return _hdr.visEntry != 0; }
	bool visibilityActive() const { return _visBlob != nullptr && _cfg.visibility; }

private:
	struct Batch {
		u16 material;
		u8 detail;
		u8 layer; // of the small objects: 0..3, see StreamConfig::smallLayers
		u8 band;  // of the small objects: how big they are, 0..3 (g3ds/world.h sizeBandOf; StreamConfig::sizePixels)
		u8 cluster;
		u8 lodMode; // BatchLod: drawn near, far or either way (a chunk with stand-ins; see StreamConfig::lodDistance)
		u8 shown; // smaller classes: how much of it is drawn, 0..255 (dissolving in between; see StreamConfig::fadeMs)
		u32 firstIndex, indexCount;
		float bbMin[3], bbMax[3]; // world space
	};
	// A box of a chunk (see ChunkBatch) with what is known of everything in
	// it: one look at the box settles most of its batches.
	struct Cluster {
		float bbMin[3], bbMax[3];
		bool lod; // drawn with its simplified stand-ins just now (with a little hysteresis)
		u8 lodMix = 0;     // how much of the stand-ins and how little of the full batches is drawn, 0..255: dissolves between the two
		u32 mixFrame = 0;  // the draw() lodMix was last stepped in (classify() runs more than once a frame)
		u8 texOk = 0;      // 1: the textures of its full batches have been seen all there (fix106); 0: not yet looked at
		u8 holdFrames = 0; // frames its stand-ins have been kept for the textures that are on their way
		u32 cacheFrame = 0xFFFFFFFFu;
		u8 stateCache = 0;
		float nearCache = 0.0f, farCache = 0.0f;
	};
	struct Loaded {
		gfx::Mesh* mesh;
		Batch* batches;
		Cluster* clusters;
		u16 clusterCount;
		float origin[3];
		float posScale, uvScale;
		u32 bytes;
		u32 triangles;
		u32 slot; // position in _resident
		u32 retryAt; // frame before which loading is not attempted again (out of memory)
		u32 drawnFrame; // the last draw() that drew it: one that did not draw it the frame before shows its objects at once
		u8 edgeShare = 255;   // 255: in full; less near the draw distance, with the far layer showing through
		bool snapNow = false; // this frame's "shows its objects at once", kept for the second (swaying) pass over the chunk
		u32 windBatches = 0;  // batches of swaying materials the first pass left for the second
		u16 batchCount;
		bool failed;    // bad data: never retried
		bool requested; // handed to the background loader
		bool hasBlended;
		bool hasLod;    // has batches of BATCH_LOD_FAR_ONLY
		bool sunHeld;   // holds its sun mask (acquireTexture)
#ifndef G3DS_OPENGOTHIC_RUNTIME
		// The standalone runtime answers its physics queries from these.
		// OpenGothic has its own collision world, so the Legacy renderer's
		// g3::World never needs them: omit the fields to save ~1.1 MiB.
		ChunkCollider collider;
		ChunkCollider water;
#endif
	};
	// The colour a material is drawn in until its texture has arrived (WorldMaterial::average): one small solid texture
	// per colour (RGB444), made when first wanted.
	gfx::Texture* solidFor(u16 rgb565);
	bool clusterTexturesThere(const Loaded& l, u32 cluster) const;
	gfx::Texture* _solid[48] = {};
	u16 _solidColour[48] = {};
	u32 _solidNext = 0;
	// fix186: a sun's mask the clouds are written into: what it was baked with, where it lies, what it holds now.
	struct CloudSlot {
		u8* src;        // level 0 as baked (TEX_L4, PICA order)
		u16 w, h;
		bool placed;    // x0 ... known (from a chunk that uses it)
		bool ready;     // holds the clouds and the sun (drawn with sunDark 1)
		float x0, z0, scaleX, scaleZ;
		u32 written;    // the updateClouds call that last wrote it
		float sun, dark; // the sun's strength and the clouds' darkness it was written with
	};
	struct TexSlot {
		gfx::Texture* tex;
		u32 refs;
		u32 bytes;
		bool failed;    // bad data: never retried
		bool waiting;   // wanted, but not there yet
		bool requested; // handed to the background loader
		CloudSlot* cloud; // fix186: a sun's mask while the clouds are on (null: none)
	};
	void cloudSource(TexSlot& s, const u8* blob, u32 size);
	void freeCloud(TexSlot& s);
	void writeCloud(TexSlot& s, float sun, float dark, bool restore);
	const class Clouds* _clouds = nullptr;
	bool _cloudsLive = false;  // the masks' chunks take what updateClouds wrote (the effect is on and there)
	u32 _cloudTick = 0;
	u32 _cloudWrites = 0;
	u8* _cloudBuf = nullptr;
	u32 _cloudBufSize = 0;

	bool chunkJob(u32 index, LoadJob& job) const;
	bool textureJob(u32 texture, LoadJob& job) const;
	LoadStatus loadChunkNow(u32 index);
	LoadStatus finishChunk(LoadResult& r);
	void loadTextureNow(u32 texture);
	void finishTexture(LoadResult& r);
	void setWaiting(TexSlot& s, bool waiting);
	u32 collectPending(Vec3 camera);
	// How far from the camera a chunk of a tier is wanted / kept (cm).
	float loadReach(u32 tier) const;
	float unloadReach(u32 tier) const;
	// What a chunk at distance `d` counts as for the order of loading and of freeing: distance, plus
	// what its tier is worth less, minus (plus) a little for the way the camera is going.
	float headLeadFor(u32 index, Vec3 camera) const;
	float priority(u32 index, float d, Vec3 camera) const;
	void trackHeading(Vec3 camera);
	void buildGrid();
	void freeGrid();
	void gatherCandidates(Vec3 camera);
	// The resident chunk to free for a wish of priority `forKey` (the one farthest by priority, if beyond it), or -1.
	int pickVictim(Vec3 camera, float forKey) const;
	void countReject(u32 index);
	void sortNearest(u32 n, u32 pending);
	bool wanted(const ChunkInfo& ci, const Vec3* list, u32 count) const;
	mutable Vec3 _wantNow[16], _wantPrev[16];
	mutable u32 _wantNowCount = 0, _wantPrevCount = 0;
	u32 _missing[256];
	u32 _missingCount = 0;
	void updateImmediate(u32 pending, Vec3 camera);
	// Frees the farthest loaded chunks (farther than `forDistance`) until `need` more bytes fit the budget; false: they do not.
	bool makeRoom(Vec3 camera, float forDistance, u32 need, u32 reserved);
	// Bytes of mesh and texture memory the world may hold now: memoryBudget,
	// or less where the platform's free memory says so (StreamConfig::freeMemory).
	u32 budget() const;
	void updateBackground(u32 pending, Vec3 camera);
	static u32 meshBytes(const ChunkInfo& ci) {
		return u32(ci.vertexCount) * u32(sizeof(WorldVertex)) + ci.indexCount * u32(sizeof(u16));
	}
	void unloadChunk(u32 index);
	void acquireMaterial(u32 material);
	void releaseMaterial(u32 material);
	void acquireTexture(u32 texture);
	void releaseTexture(u32 texture);
	float distanceTo(u32 index, Vec3 camera) const;
	// phase 0: all batches; 1: the ones that do not sway in the wind; 2: the ones that do (see draw()).
	void drawBatches(Loaded& l, bool blended, int phase = 0);
	// The far layer: read once it is asked for, freed when it is not.
	void loadFar();
	void freeFar();
	void drawFar(const Frustum& view);
	// Whether all of these chunks (of the far layer's chunk list) are drawn in full this frame.
	bool farCovered(u32 firstChunk, u32 count) const;
	float _chunkCostMs = 2.0f, _textureCostMs = 0.8f; // estimates, kept as the loads are timed
	u32 _refusedChunks = 0, _refusedTextures = 0;
	// How far a batch of a smaller class is drawn now (its class, the pacer's scale, and for small objects their size).
	float detailReach(const Batch& b) const {
		float limit = _cfg.detailDistance[b.detail] * _cfg.detailScale;
		if (b.band && _cfg.sizePixels > 0.0f) limit = min(limit, 2.0f * sizeBandRadius(b.band) * _cfg.focalPx / _cfg.sizePixels);
		return limit;
	}
	float edgeBand() const { return _cfg.farDistance > _cfg.drawDistance && _cfg.edgeFadeShare > 0.0f && gfx::fadeSupported() ? min(_cfg.drawDistance * _cfg.edgeFadeShare, _cfg.edgeFadeMax) : 0.0f; }
	void classify(const Loaded& l, u32 index, bool count);
	bool restoreClassified(const Loaded& l);
public:
	// How far a dissolve gets this frame, 1..255 (255: all of it); worked out by draw(). Characters dissolve by it too.
	int fadeStep() const { return _fadeStep; }
	// Whether what stands at `p` (a torch, a fire place) is drawn just now: its chunk is in memory, within the draw distance,
	// and a small object that near is within its distance. `chunk` is the caller's cache (start it at -2).
	bool pointShown(Vec3 p, Vec3 eye, int& chunk, bool wasOn) const;
	// fix148: whether the chunk `p` stands in is in memory (a lamp shines while its torch can be drawn). `chunk` as pointShown's.
	bool chunkLoadedAt(Vec3 p, int& chunk) const;
	// The row of the visibility table for a camera at `camera` (it is looked up while drawing; this is for tests and
	// reports): the floor of the camera's cell in use, or -1 (no row: everything is drawn).
	int visibilityFloor(Vec3 camera) {
		updateVisibility(camera);
		return _visRow ? _visPick - int(_visFirst) : -1;
	}
	// Which clusters of chunk `chunk` the row in use hides, as bits (cluster 0 = bit 0; at most 32); `total` is how many it has.
	u32 hiddenClusters(u32 chunk, u32& total) const {
		total = _visRow && _visBase && chunk < _vis.chunkCount ? _visClusters[chunk] : 0u;
		u32 bits = 0;
		for (u32 cl = 0; cl < total && cl < 32; ++cl) bits |= u32(visHidden(chunk, cl)) << cl;
		return bits;
	}
private:
	const class Triggers* _dynamic = nullptr;
	class Lamps* _lamps = nullptr;
	// fix148: the lamps of each cluster of the chunk being drawn (Lamps::pick's key), worked out when first wanted.
	u32 _clusterLamps[256] = {};
	u32 _clusterLampStamp[256] = {};
	u32 _lampStamp = 0;
	void loadVis();
	void freeVis();
	// Looks up the camera's row of the table when the camera has moved to another cell.
	void updateVisibility(Vec3 camera);
public:
	// The room (Rooms::roomAt, 1..; 0 outside) the player's character is in: a table with rows of rooms uses the room's row.
	void setCameraRoom(u16 room) { _camRoom = room; }
private:
	bool visHidden(u32 chunk, u32 cluster) const {
		return _visRow && _visBase[chunk] != 0xFFFFFFFFu && cluster < _visClusters[chunk] &&
		       (_visBits[(_visBase[chunk] + cluster) >> 5] & (1u << ((_visBase[chunk] + cluster) & 31))) == 0;
	}

	Pak* _pak = nullptr;
	u32 _entryHash = 0;
	WorldHeader _hdr {};
	WorldMaterial* _materials = nullptr;
	u16* _matFlags = nullptr; // compact copy of material flags for the batch loop
	u32* _textures = nullptr; // texture table: pak hashes
	WorldPortal* _portals = nullptr;
	WorldLadder* _ladders = nullptr;
	LadderInfo* _ladderInfo = nullptr; // parallel to _ladders, or null
	void loadLadderInfo();
	ChunkInfo* _chunks = nullptr;
	Loaded* _loaded = nullptr; // parallel to _chunks; mesh == nullptr when absent
	TexSlot* _tex = nullptr;   // parallel to _textures
	u32* _resident = nullptr;  // indices of the loaded chunks, unordered
	u8* _tier = nullptr;       // parallel to _chunks (null: all 0)
	u32* _order = nullptr;     // scratch: chunk indices sorted for load/draw
	float* _orderKey = nullptr;
	// A grid over the ground plane, cells of a chunk's size, each holding the chunks whose box reaches
	// into it; chunks that reach into very many cells (sea, mountains) are in `_big` instead. Finding
	// the chunks near the camera looks at a handful of cells, not at all of them.
	u32* _gridStart = nullptr; // per cell (+1): first entry in _gridItems
	u32* _gridItems = nullptr;
	u32* _big = nullptr;
	u32 _bigCount = 0;
	u32* _seen = nullptr;      // per chunk: the gather that last listed it
	u32 _seenStamp = 0;
	int _gridW = 0, _gridH = 0;
	float _gridX0 = 0.0f, _gridZ0 = 0.0f, _gridCell = 1.0f;
	// The chunks that may be wanted soon: within reach of where the camera was when this was made, plus
	// `kCandidateMargin`. Rebuilt when the camera has gone farther than that margin or a reach changed.
	u32* _cand = nullptr;
	u32 _candCount = 0;
	Vec3 _candCam {0, 0, 0};
	float _candReach[DETAIL_COUNT] = {};
	bool _candValid = false;
	// Which way the camera has been going (unit vector on the ground) and how sure that is, 0..1.
	Vec3 _anchor {0, 0, 0};
	u32 _anchorFrame = 0;
	float _headX = 0.0f, _headZ = 0.0f, _headStrength = 0.0f;
	u32 _lastRejected = 0xFFFFFFFFu; // the chunk the budget last turned away: counted once while it waits
	u32 _visible = 0;          // entries of _order filled by the last draw()
	u32 _texturesWaiting = 0;  // texture slots with `waiting` set
	class ReadAhead* _ahead = nullptr;
	StreamLoader _loader;      // running only with StreamConfig::background
	bool _immediate = false;   // inside preload(): load on the spot even with a loader
	u32 _frame = 0;            // update() counter
	u32 _chunksInFlight = 0, _inFlightBytes = 0;
	u32 _textureRetryAt = 0;
	// Per-frame view state shared by draw() and drawBlended().
	Frustum _frustum {};
	Vec3 _camera {0, 0, 0};
	// Per cluster of the chunk being drawn: CLUSTER_OUT, CLUSTER_IN (all of
	// it is in view) or CLUSTER_PARTLY (its batches are looked at one by one).
	enum : u8 { CLUSTER_OUT, CLUSTER_IN, CLUSTER_PARTLY };
	u8 _clusterState[256] = {};
	float _clusterNear[256] = {}, _clusterFar[256] = {}; // distance of its box from the camera: nearest and farthest point
	u32 _timeMs = 0;
	u32 _drawFrame = 1;     // draw() counter
	u32 _lastDrawMs = 0;
	int _fadeStep = 255;
	int _lodStep = 255;     // the same for the stand-ins' dissolve (lodFadeMs)
	bool _reflMode = false;  // the reflection pass: a second draw inside the frame; water and what lies below it is left out
	float _reflWater = 0.0f;  // the water surface level for that pass, cm
	// Graphics+ of this frame (draw()): the occlusion's strength, the wind's
	// push along x and z (gusts included), and the time the wave goes by.
	float _fxOcclusion = 0.0f, _windX = 0.0f, _windZ = 0.0f;
	float _pushX = 0.0f, _pushZ = 0.0f; // the wind as set, whether the world's plants have their sway baked or not (grassFx)
	float _waveHeight = 0.0f, _waveShade = 0.0f; // the water's waves of this frame (0: still)
	double _windSeconds = 0.0;
	// The far layer (FarHeader in g3ds/world.h).
	struct FarTileRt {
		FarTile t;
		gfx::Mesh* mesh;
	};
	FarTileRt* _farTiles = nullptr;
	u32 _farTileCount = 0;
	FarRange* _farRanges = nullptr;
	u32 _farRangeCount = 0;
	u32* _farRefs = nullptr;
	u32 _farRefCount = 0;
	u32* _farOrder = nullptr;
	float* _farKey = nullptr;
	u32 _farBytes = 0;
	bool _farTried = false; // read once (and failed, or freed again): not read again until asked anew
	// The visibility table (VisHeader in g3ds/world.h), one blob; the pointers point into it.
	u8* _visBlob = nullptr;
	VisHeader _vis {};
	const i16* _visCellX = nullptr;
	const i16* _visCellZ = nullptr;
	const u8* _visClusters = nullptr;
	const u32* _visOrder = nullptr;
	const VisViewer3* _visViewers = nullptr; // (of a version 1 or 2 table: made from it, _visViewersOwned)
	VisViewer3* _visViewersOwned = nullptr;
	bool _visRooms = false; // the table has rows of rooms (version 3)
	u16 _camRoom = 0;       // the room the camera is in (setCameraRoom), 0: outside
	u32 _visFirst = 0, _visCount = 0; // the rows of the camera's cell, and the one in use:
	int _visPick = -1;
	const u32* _visBits = nullptr;
	u32* _visBase = nullptr;   // per chunk: the first bit of its clusters in the camera's row, or 0xFFFFFFFF (not in it)
	u8* _visAllHidden = nullptr; // per chunk: every cluster of it is hidden from the camera's cell
	bool _visTried = false;
	bool _visRow = false;      // the camera's cell has a row and _visBase is filled from it
	bool _visHave = false;     // _visCellNow is the cell the row was looked up for
	int _visCellNowX = 0, _visCellNowZ = 0;
	// The sun's shadow (G3SN): per chunk its mask (a texture of the table) and where it lies.
	SunHeader _sunHdr {};
	SunChunk* _sun = nullptr;
	void loadSun();
	gfx::Texture* sunMaskFor(Loaded& l, u32 index);
	StreamConfig _cfg;
	WorldStats _stats {};
};

} // namespace g3
