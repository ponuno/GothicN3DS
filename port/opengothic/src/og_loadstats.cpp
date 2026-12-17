#include "og_loadstats.h"
#include "og_diag.h"
#include "sys.h"

#include <cstdio>

namespace PortEngine {

LoadStats& loadStats() {
	static LoadStats s;
	return s;
}

double ogTimeMs() {
	return g3::sys::timeMs();
}

void ogLoadStatsDump(const char* tag) {
	const LoadStats& s = loadStats();
	ogDiag("res[%s] tex=%llu/%llu(%.0fms) xAnim=%llu mesh=%llu/%llu(%.0fms) parse=%.0fms build=%.0fms "
	       "mat=%llu/%llu skel=%llu/%llu(%.0fms) anim=%llu/%llu(%.0fms) mds=%llu manH=%llu(%.0fms) manS=%llu(%.0fms)",
	       tag,
	       (unsigned long long)s.texHit.count, (unsigned long long)s.texMiss.count, s.texMiss.ms,
	       (unsigned long long)s.texAnim.count,
	       (unsigned long long)s.meshHit.count, (unsigned long long)s.meshMiss.count, s.meshMiss.ms,
	       s.meshParse.ms, s.meshBuild.ms,
	       (unsigned long long)s.matHit.count, (unsigned long long)s.matMiss.count,
	       (unsigned long long)s.skelHit.count, (unsigned long long)s.skelMiss.count, s.skelMiss.ms,
	       (unsigned long long)s.animHit.count, (unsigned long long)s.animMiss.count, s.animMiss.ms,
	       (unsigned long long)s.mdsLoad.count, (unsigned long long)s.manOpen.count, s.manOpen.ms,
	       (unsigned long long)s.manSamples.count, s.manSamples.ms);
	ogDiag("scr[%s] npcInit=%llu/%.0fms routine=%llu/%.0fms add=%llu/%.0fms vis=%llu/%.0fms "
	       "body=%llu/%.0fms itemInit=%llu/%.0fms itemAdd=%llu inv=%llu",
	       tag,
	       (unsigned long long)s.npcInit.count, s.npcInit.ms,
	       (unsigned long long)s.npcRoutine.count, s.npcRoutine.ms,
	       (unsigned long long)s.npcAdd.count, s.npcAdd.ms,
	       (unsigned long long)s.npcVisual.count, s.npcVisual.ms,
	       (unsigned long long)s.npcVisualBody.count, s.npcVisualBody.ms,
	       (unsigned long long)s.itemInit.count, s.itemInit.ms,
	       (unsigned long long)s.itemAdd.count, (unsigned long long)s.invItem.count);
	ogDiag("vfs[%s] find=%llu hit=%llu(%.0fms)",
	       tag, (unsigned long long)s.vfsFind.count, (unsigned long long)s.vfsHit.count, s.vfsFind.ms);
}

} // namespace PortEngine
