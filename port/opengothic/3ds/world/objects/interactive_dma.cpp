#include "world/objects/interactive.h"
#include "world/world.h"

#include <algorithm>

void Interactive::setPickLockProgress(uint32_t count) {
  const auto limit = std::min<size_t>(pickLockStr.size(),0x3fffffffu);
  compatPickLockProgress = uint32_t(std::min<size_t>(count,limit));
  }

bool Interactive::startModelAnim(std::string_view name) {
  return visual.startAnimAndGet(name,world.tickCount(),true)!=nullptr;
  }

void Interactive::setVobVisual(bool show, bool collideDynamic) {
  showVisual = show;
  visual.setShown(show, collideDynamic?1:0, world, transform());
  }

void Interactive::startMorphAnim(std::string_view name) {
  visual.startMorphAnim(name);
  }
