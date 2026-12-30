// Ogg Vorbis audio decoder for the baker (voices, music): single-header public domain stb_vorbis.c.
// This wrapper only declares the in-memory decode API used by tools/bake/sound_bake.cpp.
#pragma once
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
