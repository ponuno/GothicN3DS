#include "world/triggers/movetrigger.h"

int32_t MoveTrigger::moverState() const {
  const bool atEnd = (frame==targetFrame);
  switch(state) {
    case Idle:
      return frame==0 ? 2 : 0;
    case Open:
    case OpenTimed:
      return atEnd ? 0 : 1;
    case Close:
      return frame==0 ? 2 : 3;
    case Loop:
    case SingleKey:
      return 1;
    }
  return 0;
  }
