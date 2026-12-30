#include "sound/asyncsoundfx.h"
#include <mutex>

void AsyncSoundFx::clearGlobalSounds() {
  std::lock_guard<std::mutex> guard(sync);
  sndStorage.clear();
  }
