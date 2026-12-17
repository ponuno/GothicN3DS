#pragma once
#include <cstddef>
#include <cstdint>
#ifdef __3DS__
#include <3ds.h>
#endif
namespace PortEngine {
void ogDiag(const char* fmt, ...);
void ogDiagMem(const char* tag);
}
extern size_t gOgZsDead, gOgZsUnconscious, gOgZsTalk, gOgZsAttack, gOgZsMmAttack;
