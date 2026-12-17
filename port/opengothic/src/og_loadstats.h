#pragma once
#include <cstdint>
#include <string_view>

namespace zenkit {
class VfsNode;
}

namespace PortEngine {

struct LoadStat {
	uint64_t count = 0;
	double   ms    = 0.0;
};

struct LoadStats {
	LoadStat texHit, texMiss, texAnim;
	LoadStat meshHit, meshMiss, skelHit, skelMiss, animHit, animMiss;
	LoadStat meshParse, meshBuild;
	LoadStat matHit, matMiss;
	LoadStat manOpen, manSamples;
	LoadStat mdsLoad, skeletonLoad;
	LoadStat npcInit, npcRoutine, npcAdd, npcVisual, npcVisualBody;
	LoadStat itemInit, itemAdd, invItem;
	LoadStat vfsFind, vfsHit;
};

LoadStats& loadStats();
void ogLoadStatsDump(const char* tag);
double ogTimeMs();

// Cached case-insensitive basename lookup in the mounted OpenGothic VFS.
// The VFS is immutable once Gothic has mounted its archives, so results can
// be reused for the whole session.
const zenkit::VfsNode* ogFindVfs(std::string_view name);
void ogClearVfsCache();

struct LoadTimer {
	double t0;
	explicit LoadTimer(double now) : t0(now) {}
	double elapsed(double now) const { return now - t0; }
};

} // namespace PortEngine
