// Data.pak -> OpenGothic resource bridge.
//
// OpenGothic reads its resources through ZenKit's VFS, which can mount host
// directories and VDF archives.  G3PK archives (the port's data.pak format)
// can carry a virtual OpenGothic installation tree under the "vfs/" prefix;
// this helper materialises that tree into a temporary directory so the
// unmodified OpenGothic Resources/World loaders can mount it as their normal
// game root.
#pragma once

#include <cstdint>
#include <string>

namespace PortEngine {

struct PakVfsStats {
	uint32_t entries = 0;
	uint64_t bytes = 0;
};

bool dataPakHasVfs(const char* pakPath, uint32_t* entryCount = nullptr);
bool materializeDataPakVfs(const char* pakPath, const std::string& destDir,
                           PakVfsStats* stats = nullptr, std::string* error = nullptr);
// Translates baked ASSET_TEXTURE entries (G3TX PICA textures) into plain DDS
// files under <destDir>/_work/Data/Textures/_compiled/<NAME>.DDS, which the
// unmodified OpenGothic Resources::loadTexture can read through its normal
// VFS mount as DDS.
bool materializeBakedTextures(const char* pakPath, const std::string& destDir,
                              PakVfsStats* stats = nullptr, std::string* error = nullptr);
std::string makeUniqueTempDir(const char* tag);
void removeDirTree(const std::string& dir);

} // namespace PortEngine
