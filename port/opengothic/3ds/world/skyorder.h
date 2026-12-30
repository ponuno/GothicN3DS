#pragma once

#include <cstdint>

/// The weather that the scripts have ordered through the sky controller of the engine (zCSkyControler_Outdoor); it is a part of the save
struct SkyOrder final {
  bool    rain      = false;   // the scripts have ordered a rain: the plan of that day is not used any more
  bool    atOnce    = false;   // the rain starts with all of its strength
  int64_t from      = 0;       // the time of the game, ms
  int64_t to        = 0;
  bool    lightning = false;
  bool    darkSky   = false;   // m_bDarkSky: Vardhal of the Chronicles of Myrtana
  };
