// Compact, streamable collision cache for OpenGothic worlds on 3DS.
//
// The host-side baker converts a zenkit::Mesh collision mesh into 40 m chunks
// with chunk-local 1/8 cm quantized vertices, 16-bit triangle indices and a
// query grid (default cell size 5 m). The 3DS runtime keeps only the small
// directory resident and loads chunk blobs on demand into a small LRU cache.
#pragma once

#include <zenkit/Material.hh>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace zenkit {
class Mesh;
class WayNet;
}

namespace PortEngine {

struct CollisionBakeStats {
	uint32_t chunks = 0;
	uint32_t parts = 0;
	uint32_t triangles = 0;
	uint32_t waterTriangles = 0;
	uint32_t vertices = 0;
	uint32_t materials = 0;
	uint32_t coarsenedChunks = 0;
	float maxPosError = 0.f;
	uint64_t bytes = 0;
};

// Bakes the collision mesh from an OpenGothic world mesh into `outPath`.
bool bakeWorldCollision(const zenkit::Mesh& mesh, const char* worldName, const char* outPath,
                        CollisionBakeStats* stats, std::string* error, float gridCellCm = 500.0f);

#ifndef __3DS__
// Host-only: bakes collision (landscape + baked static VOBs) from the Legacy
// G3WD world/chunks in `pakPath`. When `terrainMesh` is given, triangles that
// match the landscape collision mesh are omitted (VOB-only cache).
bool bakeLegacyWorldCollision(const char* pakPath, const char* worldName, const zenkit::Mesh* terrainMesh,
                              const char* outPath, CollisionBakeStats* stats, std::string* error,
                              float gridCellCm = 500.0f);
#endif

// Static ground heights under the zenkit way-net, used by WayMatrix at startup
// to avoid thousands of one-off collision chunk reads on the SD card.
struct WaypointGroundHeader {
	char magic[4];
	uint32_t version;
	uint32_t counts[3]; // zenkit way-net points, VOB free points, VOB start points
};
struct WaypointGroundEntry {
	float pos[3];
	float ground[3];
	uint32_t hasCol;
	uint32_t reserved;
};
static_assert(sizeof(WaypointGroundEntry) == 32, "waypoint ground entry layout");
struct WaypointGroundQuery {
	float x, y, z;
};
bool bakeWaypointGround(const zenkit::WayNet& net, const std::vector<WaypointGroundQuery>& freePoints,
                        const std::vector<WaypointGroundQuery>& startPoints, const char* collisionPath,
                        const char* outPath, uint32_t* outCount, std::string* error);

// Host-side self check of a baked cache against brute force over the same mesh.
bool verifyWorldCollision(const zenkit::Mesh& mesh, const char* cachePath, std::string* error);

struct CollisionHit {
	bool hasCol = false;
	float v[3] = {0.f, 0.f, 0.f};
	float n[3] = {0.f, 0.f, 0.f};
	float hitFraction = 1.f;
	zenkit::MaterialGroup mat = zenkit::MaterialGroup::UNDEFINED;
	const char* sector = nullptr;
	bool water = false;
	bool movable = false;
};

void setSkipWorldMeshForCollision(bool skip);
bool skipWorldMeshForCollision();

void setCollisionCacheDir(const char* dir);
const std::string& collisionCacheDir();
std::string collisionCachePathForWorld(const char* dir, std::string_view worldName);

class WorldCollisionCache final {
public:
	WorldCollisionCache();
	~WorldCollisionCache();
	WorldCollisionCache(const WorldCollisionCache&) = delete;
	WorldCollisionCache& operator=(const WorldCollisionCache&) = delete;
	bool open(const char* path, std::string* error = nullptr);
	void close();
	bool isOpen() const { return file != nullptr; }
	void setMemoryBudget(std::size_t bytes) { budget = bytes; }
	std::size_t cachedBytes() const { return loadedBytes; }
	std::size_t cacheHits() const { return hits; }
	std::size_t cacheMisses() const { return misses; }
	std::size_t readBytes() const { return bytesRead; }
	std::size_t readCalls() const { return reads; }
	std::size_t evictionCount() const { return evictions; }
	std::size_t missSolidOnly() const { return missSolidOnlyCount; }
	std::size_t missWaterOnly() const { return missWaterOnlyCount; }
	std::size_t missMixed() const { return missMixedCount; }
	std::size_t layerSkipped() const { return layerSkips; }
	void releaseLoaded() const;

	const float* bbMin() const { return header.bbMin; }
	const float* bbMax() const { return header.bbMax; }
	float maxWaterY() const { return header.maxWaterY; }
	bool hasWater() const { return header.waterCount != 0; }
	uint32_t chunkCount() const { return uint32_t(entries.size()); }

	std::string_view validateSectorName(std::string_view name) const;

	// Terrain/water ray along a vertical (or arbitrary) segment. When `water`
	// is false, WATER materials are ignored. Front faces only, matching the
	// winding of the old PhysicVbo collision mesh.
	bool rayDown(const float from[3], const float to[3], bool water, CollisionHit& out) const;
	bool ray(const float from[3], const float to[3], bool water, CollisionHit& out) const;
	int  rayCrossings(const float from[3], const float to[3], bool water) const;
	bool capsule(float cx, float cy, float cz, float R, float halfH, float outN[3]) const;
	bool waterSurface(float x, float y, float z, float stepHeight, float& outY) const;
	float chunkSizeXZ() const { return header.chunkSize; }

public:
#pragma pack(push, 1)
	struct Header {
		char magic[4];
		uint32_t version;
		float chunkSize;
		float positionStep;
		float bbMin[3];
		float bbMax[3];
		float gridMinX;
		float gridMinZ;
		int32_t gridW;
		int32_t gridH;
		uint32_t chunkCount;
		uint32_t materialCount;
		uint32_t nameBytes;
		float maxWaterY;
		uint32_t waterCount;
		uint32_t reserved[5];
	};
	struct MaterialEntry {
		uint32_t group;
		uint32_t nameOffset;
	};
	struct ChunkEntry {
		int32_t gx;
		int32_t gz;
		float bbMin[3];
		float bbMax[3];
		uint32_t offset;
		uint32_t size;
		uint32_t triangleCount;
		uint32_t vertexCount;
		uint32_t hasWater;
		uint32_t hasSolid;
	};
	struct BlobHeader {
		char magic[4];
		uint32_t version;
		float origin[3];
		float posScale;
		float gridCell;
		int32_t gridX0;
		int32_t gridZ0;
		uint32_t vertexCount;
		uint32_t triangleCount;
		uint16_t gridW;
		uint16_t gridH;
		uint32_t flags;
		uint32_t cellItemCount;
		uint32_t cellStartCount;
		uint32_t reserved;
	};
#pragma pack(pop)
	static_assert(sizeof(Header) == 96, "collision header layout");
	static_assert(sizeof(MaterialEntry) == 8, "collision material layout");
	static_assert(sizeof(ChunkEntry) == 56, "collision chunk directory layout");
	static_assert(sizeof(BlobHeader) == 64, "collision blob header layout");

private:
	struct SubGrid {
		float minX = 0.f, minZ = 0.f, cell = 0.f;
		int w = 0, h = 0;
		uint32_t* start = nullptr;
		uint16_t* items = nullptr;
		size_t bytes = 0;
	};
	struct Blob {
		uint8_t*  data = nullptr;
		BlobHeader hdr {};
		const int16_t*  positions = nullptr;
		const uint16_t* indices = nullptr;
		const uint16_t* materials = nullptr;
		const uint32_t* cellStart = nullptr;
		const uint16_t* cellItems = nullptr;
		SubGrid*  sub = nullptr;
		uint32_t subQueries = 0;
		uint32_t subLastUse = 0;
		float rayMargin = 0.f;
		uint64_t lastUse = 0;
	};
	struct State {
		Blob* blob = nullptr;
		uint8_t ref = 0;
	};
	struct ReadBlock {
		uint32_t index = 0xFFFFFFFFu;
		uint8_t* data = nullptr;
		uint64_t lastUse = 0;
	};
	static constexpr uint32_t kReadBlockSize  = 65536u;
	// Chunks are stored in spatial order and consecutive chunks nearly always
	// share a 64 KB block, so a handful of blocks covers the active area while
	// cutting SD seeks/reads sharply.
	static constexpr uint32_t kReadBlockSlots = 4u;

	Blob* loadBlob(uint32_t index) const;
	void   destroyBlob(Blob* b) const;
	SubGrid* ensureSubGrid(Blob* b) const;
	void   evictToFit(std::size_t extra, uint32_t keep) const;
	bool   readAt(uint32_t offset, void* dst, std::size_t size) const;
	bool   readBlockCached(uint32_t offset, void* dst, std::size_t size) const;
	const uint8_t* fileBlock(uint32_t blockIndex) const;
	void   buildBroadphase();

	FILE* file = nullptr;
	uint64_t fileSize = 0;
	mutable ReadBlock readBlocks[kReadBlockSlots];
	mutable uint64_t readUse = 0;
	Header header {};
	std::vector<MaterialEntry> materials;
	std::vector<char> names;
	std::vector<ChunkEntry> entries;
	std::vector<uint32_t> gridStart;
	std::vector<uint32_t> gridItems;
	std::vector<uint32_t> bigItems;
	mutable std::vector<State> states;
	mutable std::vector<Blob*> subBlobs;
	mutable std::vector<uint32_t> visitStamp;
	mutable std::vector<uint32_t> scratch;
	mutable uint32_t visitGen = 0;
	std::size_t budget = 1u << 20;
	mutable std::size_t loadedBytes = 0;
	mutable uint64_t useCounter = 0;
	mutable uint32_t clockHand = 0;
	mutable std::size_t hits = 0;
	mutable std::size_t misses = 0;
	mutable std::size_t bytesRead = 0;
	mutable std::size_t reads = 0;
	mutable std::size_t evictions = 0;
	mutable std::size_t missSolidOnlyCount = 0;
	mutable std::size_t missWaterOnlyCount = 0;
	mutable std::size_t missMixedCount = 0;
	mutable std::size_t layerSkips = 0;

	void gatherBox(float minX, float minZ, float maxX, float maxZ, std::vector<uint32_t>& out) const;
	void gatherSegment(const float from[3], const float to[3], std::vector<uint32_t>& out) const;
	bool rayChunkSegment(uint32_t entryIndex, const float from[3], const float to[3], bool water,
	                     CollisionHit& best) const;
};

} // namespace PortEngine
