#pragma once
#include <string>

// Packs the original game's archives, config files and compiled scripts into a
// G3PK "vfs/" archive for the OpenGothic runtime (data.pak). The audio and
// video archives are left out: sounds, voices, music and videos are baked into
// their own archives by the world baker. Archolos 2.0 has no loose _work: the
// required _work dirs are represented by zero-byte placeholder entries. The
// archive is kept below the 2 GiB G3PK/Pak seek limit (if over it, the 2.0
// KM_Textures.mod is omitted first: legacy.pak carries the baked textures).
int bakeGameVfs(const std::string& gameDir, const std::string& outPath);
