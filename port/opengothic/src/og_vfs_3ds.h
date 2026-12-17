#pragma once

namespace PortEngine {

// 3DS VFS reader tuning: normal parsing keeps a large sequential prefetch
// window (32 KB); one-off small header reads (ZTEX/MAN headers) temporarily
// ask for only a tiny prefetch so they do not pull a whole chunk from the VDF.
void setVfsTinyPrefetch(bool on);

struct VfsTinyPrefetch {
	VfsTinyPrefetch() { setVfsTinyPrefetch(true); }
	~VfsTinyPrefetch() { setVfsTinyPrefetch(false); }
	VfsTinyPrefetch(const VfsTinyPrefetch&) = delete;
	VfsTinyPrefetch& operator=(const VfsTinyPrefetch&) = delete;
};

} // namespace PortEngine
