#pragma once

#include <zenkit/Stream.hh>
#include <miniz.h>
#include <algorithm>
#include <cstdint>
#include <vector>

#ifdef __3DS__
namespace zenkit {
std::unique_ptr<Read> openVobTreeFile(const std::string& path, size_t offset);
}
#endif

namespace PortEngine {
struct VobTreeHeader {
	uint32_t magic = 0x54425647; // GVBT
	uint32_t version = 1;
	uint32_t game = 0;
	uint32_t sourceOffset = 0, sourceBytes = 0, sourceCrc = 0;
	uint32_t archiveBytes = 0, archiveCrc = 0;
};
static_assert(sizeof(VobTreeHeader) == 32);

inline bool treeChecksum(zenkit::Read& in, uint32_t bytes, uint32_t& result) {
	std::vector<unsigned char> block(65536);
	mz_ulong crc = MZ_CRC32_INIT;
	while (bytes) {
		const auto n = std::min<size_t>(bytes, block.size());
		if (in.read(block.data(), n) != n) return false;
		crc = mz_crc32(crc, block.data(), n);
		bytes -= uint32_t(n);
	}
	result = uint32_t(crc);
	return true;
}
} // namespace PortEngine
