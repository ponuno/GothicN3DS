// G3MD / G3AN: animated characters.
//
// A model ("model/<name>") is a skeleton, a skinned mesh cut into parts (one
// draw call each), a table of the animation clips baked for it and a table
// of the blends its model script defines between them:
//   ModelHeader | ModelNode[nodeCount] | ModelPart[partCount] |
//   ModelClipRef[clipCount] | ModelBlend[blendCount] |
//   WorldVertex[vertexCount] | u16[indexCount]
// With MODELF_SHARED_MESH (fix88, the inhabitants' bodies and heads) the vertices and indices are not
// in the model but in an entry of their own, "mesh/<key>" (MeshHeader | WorldVertex[] | u16[], hash in
// ModelHeader::reserved): bodies and heads that differ only in their textures name the same mesh, which
// is read, checked and put on the GPU once.
// A clip ("anim/<model>/<clip>") is a table of sampled node transforms, and
// for a clip that carries the character somewhere, where it carries it:
//   ClipHeader | u8 trackNode[trackCount] (padded to 4) |
//   ClipSample[frameCount * trackCount]  (frame after frame) |
//   i16 motion[frameCount * 3]           (only with CLIPF_MOVES; padded to 4)
//   ClipFight                            (only with CLIPF_FIGHT)
//
// Root motion, as in ZenGin: an animation's root node travels (a run moves
// forward, a jump rises), and the game moves the character by what the root
// does from frame to frame instead of drawing the root there. So the root's
// horizontal position is taken out of the samples altogether - the body is
// always drawn over the character's position - and its travel since the
// first frame is kept as the motion table (x, y, z per frame, * motionScale).
//
// Skinning: every vertex follows at most two nodes. The vertex has the layout
// of WorldVertex, so it goes through the same vertex buffers and attribute
// setup as the world; the colour bytes carry the skinning instead of light:
//   x, y, z   rest position in model space (* posScale)
//   u, v      texture coordinate (* uvScale)
//   r, g      first and second bone: slot in the part's palette, times 3
//             (the vertex shader indexes rows of 3x4 matrices with them)
//   b         weight of the second bone, 0..255
//   a         shade baked from the rest-pose normal, 0..255
// A part's palette lists the nodes its vertices use (at most MODEL_PALETTE:
// what fits into the PICA200's uniform registers next to everything else).
//
// Model space: Y up, the character stands on y = 0 and faces +Z.
#pragma once
#include "g3ds/base.h"

namespace g3 {

constexpr u32 MODEL_MAGIC = fourcc('G', '3', 'M', 'D');
constexpr u32 CLIP_MAGIC = fourcc('G', '3', 'A', 'N');
constexpr u32 MODEL_VERSION = 2;
constexpr u16 MODELF_SHARED_MESH = 1; // ModelHeader::flags: the mesh is the entry ModelHeader::reserved names
// fix233: the model blob carries a trailing ModelNames block with the original
// node, clip and blend names.  The block follows the classic tables (padded to
// 4 bytes); archives baked before it simply have no flag and no block.
constexpr u16 MODELF_NAMES = 1 << 1;
constexpr u32 MESH_MAGIC = fourcc('G', '3', 'M', 'S');
constexpr u32 MESH_VERSION = 1;
// "meta/hotmeshes" (ASSET_META): the meshes most inhabitants wear, most worn first; the engine keeps them in memory.
constexpr u32 HOTMESH_MAGIC = fourcc('G', '3', 'H', 'M');
constexpr u32 CLIP_VERSION = 2;

constexpr u32 MODEL_MAX_NODES = 96;
constexpr u32 MODEL_PALETTE = 26;
constexpr float CLIP_ROT_SCALE = 1.0f / 32767.0f;

struct ModelHeader {
	u32 magic;
	u32 version;
	u16 nodeCount;
	u16 partCount;
	u16 clipCount;
	u16 flags;
	u32 vertexCount;
	u32 indexCount;
	float posScale;
	float uvScale;
	float bbMin[3]; // rest pose
	float bbMax[3];
	u32 blendCount;
	u32 reserved; // MODELF_SHARED_MESH: the pak entry hash of the mesh
};
static_assert(sizeof(ModelHeader) == 64, "ModelHeader layout");

// A shared mesh ("mesh/<key>", ASSET_MODEL): the vertices and indices of one or more models.
struct MeshHeader {
	u32 magic;
	u32 version;
	u32 vertexCount;
	u32 indexCount;
};
static_assert(sizeof(MeshHeader) == 16, "MeshHeader layout");
inline u32 meshBlobSize(u32 vertexCount, u32 indexCount) {
	return u32(sizeof(MeshHeader)) + vertexCount * 16u + ((indexCount * 2u + 3u) & ~3u);
}

struct HotMeshHeader {
	u32 magic;
	u32 count; // u32 entry hashes follow
};

struct ModelNode {
	i16 parent; // -1 for a root; parents come before their children
	u16 flags;
	u32 nameHash;      // hashName of the node's name ("BIP01 HEAD"): attachment points
	float restPos[3];  // local transform at rest
	float restRot[4];  // x y z w
	float invBind[12]; // model space -> node space at rest: 3 rows of 4
};
static_assert(sizeof(ModelNode) == 84, "ModelNode layout");

struct ModelPart {
	u32 texture; // pak hash of the texture, 0 for none
	u16 flags;   // MaterialFlags (world.h): alpha test
	u16 boneCount;
	u32 firstIndex;
	u32 indexCount;
	u8 bones[MODEL_PALETTE]; // palette slot -> node
	u8 pad[2];
};
static_assert(sizeof(ModelPart) == 44, "ModelPart layout");

struct ModelClipRef {
	u32 nameHash;  // hashName of the clip's name ("S_RUNL")
	u32 entryHash; // pak entry of the clip
};
static_assert(sizeof(ModelClipRef) == 8, "ModelClipRef layout");

// "aniBlend" of the model script: going from one animation to another is not
// an animation of its own but a fade of this length. Named like a transition
// ("T_RUNL_2_WALKL"), which is how it is looked up.
struct ModelBlend {
	u32 nameHash;
	u32 nextHash; // the animation it leads to
	float time;   // seconds
	u32 reserved;
};
static_assert(sizeof(ModelBlend) == 16, "ModelBlend layout");

enum ClipFlags : u16 {
	CLIPF_LOOP = 1 << 0,  // the clip follows itself
	CLIPF_MOVES = 1 << 1, // the root travels: a motion table follows the samples
	CLIPF_FLY = 1 << 2,   // the script marks it as airborne ("F")
	CLIPF_FIGHT = 1 << 3, // a ClipFight block follows: the frames that matter in a fight
	CLIPF_SOUND = 1 << 4, // a ClipSfx block follows the others: the clip's sound events
};

struct ClipHeader {
	u32 magic;
	u32 version;
	u16 trackCount; // animated nodes
	u16 frameCount;
	float fps;
	u16 flags; // ClipFlags
	u16 layer;
	float blendIn;  // seconds to fade in / out, as the model script says
	float blendOut;
	u32 next;          // name hash of the clip that follows this one; 0 for none
	float moveSpeed;   // cm/s the character travels horizontally, on average
	float posScale;    // position = sample * posScale
	float motionScale; // motion = table entry * motionScale (cm)
	u32 reserved;
};
static_assert(sizeof(ClipHeader) == 48, "ClipHeader layout");

// A node's transform relative to its parent. A root node's x and z are 0
// (see "root motion" above); its height stays.
struct ClipSample {
	i16 pos[3];
	i16 rot[4]; // x y z w, * CLIP_ROT_SCALE
};
static_assert(sizeof(ClipSample) == 14, "ClipSample layout");

// What the model script's event tags say about a clip in a fight, in frames of
// the clip (0 = its first). Unused entries are 0xFFFF.
//  * hit: where a blow lands (DEF_OPT_FRAME) - one per blow of a combo;
//  * hitEnd: where each blow ends (DEF_HIT_END): an attack that is not
//    carried on stops there;
//  * window: pairs of frames (DEF_WINDOW), one pair per blow: pressing
//    attack again between them goes on with the next blow, which begins
//    where this one ends;
//  * parry: from and to (DEF_PAR_FRAME): blows that land meanwhile are fended off;
//  * fightMode: where the weapon goes from the belt into the hand or back
//    (SET_FIGHT_MODE), in the animations of drawing and putting away.
constexpr u32 CLIP_FIGHT_BLOWS = 6;
constexpr u16 CLIP_NO_FRAME = 0xFFFF;
struct ClipFight {
	u8 hits, hitEnds, windows, pad;
	u16 hit[CLIP_FIGHT_BLOWS];
	u16 hitEnd[CLIP_FIGHT_BLOWS];
	u16 window[CLIP_FIGHT_BLOWS * 2];
	u16 parry[2];
	u16 fightMode;
	u16 reserved; // MdsFightMode of fightMode (0..6), 0xFFFF when the archive did not keep it
	u32 reserved2;
};
static_assert(sizeof(ClipFight) == 64, "ClipFight layout");

// The model script's sound tags (*eventSFX, *eventSFXGrnd) of a clip: at
// `frame` (0 = the first) the sound `name` is played where the character
// stands. A ground sound is looked up by what the character stands on: the
// name is followed by the surface ("Run" + "_Earth"), as the game does.
// The block is a u32 count and then the events, last in the clip's blob.
constexpr u32 CLIP_SFX_MAX = 8;
constexpr u32 CLIP_SFX_NAME = 24;
// fix154: the same block carries the item tags of the model script (DEF_CREATE_ITEM and the like), which a thing used by
// the player runs: a forge turns the raw blade in his hand into a glowing one. `name` is the item (CREATE, EXCHANGE),
// empty for the others; the hand is the one slot the game's tags name (ZS_RIGHTHAND, ZS_LEFTHAND).
enum ClipSfxKind : u8 {
	CLIP_SFX_PLAIN = 0,
	CLIP_SFX_GROUND = 1,
	CLIP_ITEM_CREATE = 2,   // makes `name`, in the hand
	CLIP_ITEM_INSERT = 3,   // takes the item the thing wants into the hand
	CLIP_ITEM_REMOVE = 4,   // lets the hand go (the item stays with him)
	CLIP_ITEM_DESTROY = 5,  // the item in the hand is gone
	CLIP_ITEM_PLACE = 6,    // the item in the hand is left in the thing
	CLIP_ITEM_EXCHANGE = 7, // the item in the hand is gone, `name` is in its place
};
struct ClipSfxEvent {
	u16 frame;
	u8 kind;  // ClipSfxKind
	u8 flags; // bit 0: *EMPTY_SLOT (the sound does not stop another of the same name)
	float range; // cm: heard no further than this (0: the default)
	char name[CLIP_SFX_NAME]; // zero-terminated
};
static_assert(sizeof(ClipSfxEvent) == 32, "ClipSfxEvent layout");
constexpr u32 CLIP_SFX_BLOCK_HEAD = 4;

inline u32 clipTrackTableSize(u32 trackCount) { return (trackCount + 3u) & ~3u; }

// Where the samples end (the motion table starts there, 4-byte aligned).
inline u32 clipSamplesEnd(u32 trackCount, u32 frameCount) {
	return (u32(sizeof(ClipHeader)) + clipTrackTableSize(trackCount) + trackCount * frameCount * u32(sizeof(ClipSample)) + 3u) & ~3u;
}

// The blob without the sound block (which has a size of its own: see clipSfxSize).
inline u32 clipBlobSize(u32 trackCount, u32 frameCount, bool motion, bool fight = false) {
	return clipSamplesEnd(trackCount, frameCount) + (motion ? (frameCount * 6u + 3u) & ~3u : 0u) + (fight ? u32(sizeof(ClipFight)) : 0u);
}
inline u32 clipSfxSize(u32 count) { return CLIP_SFX_BLOCK_HEAD + count * u32(sizeof(ClipSfxEvent)); }

inline u32 modelBlobSize(const ModelHeader& h) {
	return u32(sizeof(ModelHeader)) + h.nodeCount * u32(sizeof(ModelNode)) + h.partCount * u32(sizeof(ModelPart)) +
	       h.clipCount * u32(sizeof(ModelClipRef)) + h.blendCount * u32(sizeof(ModelBlend)) +
	       ((h.flags & MODELF_SHARED_MESH) ? 0u : h.vertexCount * 16u + ((h.indexCount * 2u + 3u) & ~3u));
}

// The optional name table at the end of a G3MD blob (MODELF_NAMES):
//   ModelNamesHeader | u32 node[c] | u32 clip[c] | u32 blend[c] | u32 blendNext[c] | char strings[bytes]
// Every offset points into `strings`; offset 0 is always the empty string.
constexpr u32 MODEL_NAMES_MAGIC = fourcc('G', '3', 'N', 'M');
constexpr u16 MODEL_NAMES_VERSION = 1;
struct ModelNamesHeader {
	u32 magic;
	u16 version;
	u16 nodeCount;
	u16 clipCount;
	u16 blendCount;
	u32 stringBytes;
	u32 reserved;
};
static_assert(sizeof(ModelNamesHeader) == 20, "ModelNamesHeader layout");

inline u32 modelNamesOffset(const ModelHeader& h) { return (modelBlobSize(h) + 3u) & ~3u; }
inline u32 modelNamesTableWords(const ModelNamesHeader& h) { return h.nodeCount + h.clipCount + 2u * h.blendCount; }
inline u32 modelNamesBlobSize(const ModelNamesHeader& h) {
	return u32(sizeof(ModelNamesHeader)) + modelNamesTableWords(h) * 4u + h.stringBytes;
}

// "meta/camera": the game's own camera set-ups (its CAMERA.DAT), baked so the
// view behaves as it does there. Ranges in metres, angles in degrees, as the
// scripts have them.
constexpr u32 CAMERA_MAGIC = fourcc('G', '3', 'C', 'M');
constexpr u32 CAMERA_VERSION = 1;

struct CameraMode {
	float bestRange, minRange, maxRange;
	float bestElevation, minElevation, maxElevation;
	float bestAzimuth, minAzimuth, maxAzimuth;
	float rotOffsetX, rotOffsetY;
	float targetOffsetX, targetOffsetY, targetOffsetZ;
	float veloTrans, veloRot;
};
static_assert(sizeof(CameraMode) == 64, "CameraMode layout");

enum CameraModeId : u32 { CAMERA_NORMAL, CAMERA_SWIM, CAMERA_FALL, CAMERA_MODE_COUNT };

struct CameraSet {
	u32 magic;
	u32 version;
	u32 modeCount;
	u32 fromGame; // 1: read from the game's scripts; 0: this project's defaults
	CameraMode mode[CAMERA_MODE_COUNT];
};
static_assert(sizeof(CameraSet) == 16 + 64 * CAMERA_MODE_COUNT, "CameraSet layout");

// What is used when the game's camera scripts cannot be read.
inline CameraSet defaultCameraSet() {
	CameraSet s {};
	s.magic = CAMERA_MAGIC;
	s.version = CAMERA_VERSION;
	s.modeCount = CAMERA_MODE_COUNT;
	s.fromGame = 0;
	const CameraMode normal = {2.5f, 1.4f, 10.0f, 25.0f, 0.0f, 89.0f, 0.0f, -90.0f, 90.0f, 20.0f, 0.0f, 0.0f, 0.0f, 0.0f, 40.0f, 2.0f};
	for (CameraMode& m : s.mode) m = normal;
	return s;
}

} // namespace g3
