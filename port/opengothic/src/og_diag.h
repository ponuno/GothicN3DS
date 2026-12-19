#pragma once
#include <cstddef>
#include <cstdint>
#ifdef __3DS__
#include <3ds.h>
#include "sys.h"
// Define G3DS_OG_PROFILE for detailed per-tick timings on the console.
#ifdef G3DS_OG_PROFILE
extern "C" uint64_t gOgProf[56];
extern "C" double gOgExtMs;
extern "C" uint32_t gOgExtCount;
extern "C" void ogExtProfDumpReset();
struct OgProf final {
  int id;
  uint64_t t0;
  explicit OgProf(int i) : id(i), t0(uint64_t(g3::sys::timeMs())) {}
  ~OgProf() { gOgProf[id] += uint64_t(g3::sys::timeMs()) - t0; }
};
#else
struct OgProf final {
  explicit OgProf(int) {}
};
#endif
#endif
namespace PortEngine {
void ogDiag(const char* fmt, ...);
void ogDiagMem(const char* tag);
}
extern size_t gOgZsDead, gOgZsUnconscious, gOgZsTalk, gOgZsAttack, gOgZsMmAttack;
