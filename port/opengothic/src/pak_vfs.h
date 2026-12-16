// Data.pak -> OpenGothic resource bridge.
//
// OpenGothic reads its resources through ZenKit's VFS, which can mount host
// directories and VDF archives.  G3PK archives (the port's data.pak format)
// can carry a virtual OpenGothic installation tree under the "vfs/" prefix;
// this helper materialises that tree into a temporary directory so the
// unmodified OpenGothic Resources/World loaders can mount it as their normal
// game root.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace PortEngine {

struct PakVfsStats {
	uint32_t entries = 0;
	uint64_t bytes = 0;
};

bool dataPakHasVfs(const char* pakPath, uint32_t* entryCount = nullptr);
// Stable cache key derived from the pak header/table/names. Changes whenever
// the archive is rebuilt with different entries or offsets.
std::string dataPakFingerprint(const char* pakPath);
bool materializeDataPakVfs(const char* pakPath, const std::string& destDir,
                           PakVfsStats* stats = nullptr, std::string* error = nullptr);
// Translates baked ASSET_TEXTURE entries (G3TX PICA textures) into plain DDS
// files under <destDir>/_work/Data/Textures/_compiled/<NAME>.DDS, which the
// unmodified OpenGothic Resources::loadTexture can read through its normal
// VFS mount as DDS.
bool materializeBakedTextures(const char* pakPath, const std::string& destDir,
                              PakVfsStats* stats = nullptr, std::string* error = nullptr);
// Converts a G3SC script image (ASSET_SCRIPT) back into a compiled ZenGin
// Daedalus .DAT file that unmodified OpenGothic / ZenKit can load. Symbol
// names come from the name table the current baker embeds at the end of the
// G3SC string pool (ScriptHeader::reserved[0] = offset, reserved[1] = bytes).
bool bakedScriptToDat(const uint8_t* blob, std::size_t size, std::vector<uint8_t>& out,
                      std::string* error = nullptr);
// Materializes baked ASSET_SCRIPT entries as _work/Data/Scripts/_compiled/*.DAT
// files in the VFS tree.
bool materializeBakedScripts(const char* pakPath, const std::string& destDir,
                             PakVfsStats* stats = nullptr, std::string* error = nullptr);
// Translates baked ASSET_WORLD/ASSET_CHUNK (+ optional waynet free points) into
// ZenGin .ZEN files under <destDir>/_work/Data/Worlds/<name>.zen. Materials
// reference the DDS textures materialized by materializeBakedTextures.
bool materializeBakedWorlds(const char* pakPath, const std::string& destDir,
                            PakVfsStats* stats = nullptr, std::string* error = nullptr);
// Translates static baked ASSET_MODEL entries ("model/item.<visual>", shared
// or inline G3MS mesh) into <VISUAL>.MRM files under
// <destDir>/_work/Data/Meshes/_compiled, which OpenGothic loads for item and
// mover visual names such as "<visual>.3DS".
bool materializeBakedModels(const char* pakPath, const std::string& destDir,
                            PakVfsStats* stats = nullptr, std::string* error = nullptr);
// Creates a fresh unique directory under `parent` (or the system temp
// directory when null/empty). On the 3DS the caller passes an SD-card path.
std::string makeUniqueTempDir(const char* tag, const char* parent = nullptr);
void removeDirTree(const std::string& dir);

} // namespace PortEngine
