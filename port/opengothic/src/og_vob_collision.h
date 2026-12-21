// Compact static-VOB collision built from the world's placed static objects.
//
// The sidecar stores the unique local collision meshes once and every placed
// object as an affine transform + world AABB. At runtime a resident sparse
// grid finds instances near a query and a small LRU reads the needed local
// mesh blob from the card. This keeps static VOB physics exact without
// duplicating every placed building/rock/tree into the terrain cache.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace zenkit {
class VirtualObject;
}

namespace PortEngine {

struct CollisionHit;

struct VobCollisionBakeStats {
	uint32_t kinds = 0;
	uint32_t instances = 0;
	uint32_t triangles = 0;
	uint32_t vertices = 0;
	uint64_t bytes = 0;
};

#ifndef __3DS__
bool bakeStaticVobCollision(const std::vector<std::shared_ptr<zenkit::VirtualObject>>& roots,
                            const char* outPath, VobCollisionBakeStats* stats, std::string* error);
#endif

class StaticVobCollision final {
public:
	StaticVobCollision();
	~StaticVobCollision();
	StaticVobCollision(const StaticVobCollision&) = delete;
	StaticVobCollision& operator=(const StaticVobCollision&) = delete;

	bool open(const char* path, std::string* error = nullptr);
	void close();
	bool isOpen() const { return file != nullptr; }
	void setKindCacheBudget(std::size_t bytes) { kindBudget = bytes; }

	std::size_t kindHits() const { return hits; }
	std::size_t kindMisses() const { return misses; }
	std::size_t kindReads() const { return reads; }
	std::size_t kindBytesRead() const { return bytesRead; }
	std::size_t kindEvictions() const { return evictions; }
	std::size_t cachedKindBytes() const { return loadedBytes; }
	std::size_t instanceCount() const { return instancesCount; }
	std::size_t kindCount() const { return kindsCount; }
	std::size_t dynamicCount() const { return dynRecords.size(); }
	bool setDynamicTransform(uint32_t vobId, const float m[3][4]);
	bool setDynamicActive(uint32_t vobId, bool active);
	uint32_t dynamicVersion() const { return dynVersion_; }
	void releaseKinds() const;

	bool rayDown(const float from[3], const float to[3], bool water, CollisionHit& out) const;
	bool ray(const float from[3], const float to[3], bool water, CollisionHit& out) const;
	bool capsule(float cx, float cy, float cz, float R, float halfH, float outN[3]) const;

#pragma pack(push, 1)
	struct Header {
		char magic[4];
		uint32_t version;
		float bbMin[3];
		float bbMax[3];
		uint32_t kindCount;
		uint32_t instanceCount;
		float gridMinX;
		float gridMinZ;
		float gridCell;
		int32_t gridW;
		int32_t gridH;
		uint32_t gridItemCount;
		uint32_t reserved[8];
	};
	struct KindEntry {
		float bbMin[3];
		float bbMax[3];
		float origin[3];
		float posScale;
		uint32_t blobOffset;
		uint32_t blobSize;
		uint32_t vertexCount;
		uint32_t triangleCount;
		uint32_t reserved[2];
	};
	struct Instance {
		float m[3][4]; // row-major affine: p' = M * p + m[.][3]
		float bbMin[3];
		float bbMax[3];
		uint32_t kind;
		uint32_t reserved;
	};
	struct KindBlobHeader {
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
		uint32_t cellStartCount;
		uint32_t cellItemCount;
		uint32_t reserved[2];
	};
	struct DynRecord {
		uint32_t vobId;
		Instance inst;
	};
#pragma pack(pop)
	static_assert(sizeof(Header) == 96, "vob collision header layout");
	static_assert(sizeof(KindEntry) == 64, "vob collision kind layout");
	static_assert(sizeof(Instance) == 80, "vob collision instance layout");
	static_assert(sizeof(KindBlobHeader) == 64, "vob collision blob layout");
	static_assert(sizeof(DynRecord) == 84, "vob collision dynamic record layout");
	static constexpr uint32_t kDynIndexFlag = 0x80000000u;
	static constexpr uint32_t kDynInactive  = 1u;

private:
	struct KindSubGrid {
		float minX = 0.f, minZ = 0.f, cell = 0.f;
		int w = 0, h = 0;
		uint32_t* start = nullptr;
		uint16_t* items = nullptr;
		size_t bytes = 0;
	};
	struct LoadedKind {
		uint8_t* data = nullptr;
		KindBlobHeader hdr {};
		const int16_t* positions = nullptr;
		const uint16_t* indices = nullptr;
		const uint8_t* groups = nullptr;
		const uint32_t* cellStart = nullptr;
		const uint16_t* cellItems = nullptr;
		mutable KindSubGrid* sub = nullptr;
		mutable uint32_t subQueries = 0;
		mutable uint32_t subLastUse = 0;
		uint64_t lastUse = 0;
	};

	struct InvCacheEntry {
		uint32_t idx = 0xFFFFFFFFu;
		float inv[3][3] = {};
		float invT[3] = {};
		float invScale = 0.f;
	};
	mutable InvCacheEntry invCache[1024];

	bool instanceInverse(uint32_t ii, const Instance& inst, bool isDyn, float inv[3][3], float invT[3], float* invScale = nullptr) const;
	bool readAt(uint32_t offset, void* dst, std::size_t size) const;
	const LoadedKind* loadKind(uint32_t index) const;
	KindSubGrid* ensureKindSubGrid(const LoadedKind& kind) const;
	void freeKindSubGrid(const LoadedKind& kind) const;
	void evictToFit(std::size_t need, uint32_t keep) const;
	bool transformInverse(const Instance& inst, float inv[3][3], float invT[3]) const;
	void gatherBox(float minX, float minZ, float maxX, float maxZ, std::vector<uint32_t>& out) const;
	void gatherRay(float fromX, float fromZ, float toX, float toZ, std::vector<uint32_t>& out) const;
	void gatherDynBox(float minX, float minZ, float maxX, float maxZ, std::vector<uint32_t>& out) const;
	struct DynRange { uint16_t x0 = 0, x1 = 0, z0 = 0, z1 = 0; };
	void calcDynRange(uint32_t index) const;
	void rebuildDynGrid() const;
	bool rayKind(const LoadedKind& kind, const float lf[3], const float lt[3],
	             int cx0, int cx1, int cz0, int cz1, float& bestT, float bestN[3], uint8_t& bestGroup) const;
	bool queryRay(const float from[3], const float to[3], CollisionHit& out) const;

	FILE* file = nullptr;
	uint64_t fileSize = 0;
	Header header {};
	std::vector<KindEntry> kinds;
	std::vector<Instance> instances;
	std::vector<uint32_t> gridStart;
	std::vector<uint32_t> gridItems;
	std::vector<DynRecord> dynRecords;
	std::vector<uint64_t> dynLookup;
	mutable std::vector<DynRange> dynRanges;
	mutable std::vector<uint32_t> dynMoved;
	mutable std::vector<uint8_t>  dynMovedFlag;
	mutable std::vector<uint32_t> dynCounts;
	mutable std::vector<uint32_t> dynFill;
	mutable std::vector<uint32_t> dynGridStart;
	mutable std::vector<uint32_t> dynGridItems;
	mutable std::vector<uint32_t> dynVisitStamp;
	mutable uint32_t dynVisitGen = 0;
	mutable bool dynDirty = true;
	mutable std::vector<LoadedKind> loaded;
	mutable std::vector<uint32_t> visitStamp;
	mutable std::vector<uint32_t> scratch;
	mutable uint32_t visitGen = 0;
	mutable uint64_t useCounter = 0;
	uint32_t dynVersion_ = 0;
	std::size_t kindBudget = 2u << 20;
	mutable std::size_t loadedBytes = 0;
	mutable std::size_t hits = 0;
	mutable std::size_t misses = 0;
	mutable std::size_t reads = 0;
	mutable std::size_t bytesRead = 0;
	mutable std::size_t evictions = 0;
	std::size_t instancesCount = 0;
	std::size_t kindsCount = 0;
};

} // namespace PortEngine
