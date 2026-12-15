// Compatibility replacement for the CMake-generated squish_export.h on the
// standalone devkitARM Makefile build. All symbols are static in the 3DS
// binary, so no visibility attributes are needed.
#pragma once

#ifndef SQUISH_EXPORT
#define SQUISH_EXPORT
#endif
#ifndef SQUISH_NO_EXPORT
#define SQUISH_NO_EXPORT
#endif
#ifndef SQUISH_DEPRECATED
#define SQUISH_DEPRECATED
#endif
#ifndef SQUISH_DEPRECATED_EXPORT
#define SQUISH_DEPRECATED_EXPORT
#endif
#ifndef SQUISH_DEPRECATED_NO_EXPORT
#define SQUISH_DEPRECATED_NO_EXPORT
#endif
