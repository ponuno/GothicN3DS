#include "resources.h"

const Tempest::Texture2d* Resources::loadTextureWorld(std::string_view name) {
  return inst->implLoadTexture(name,true);
  }
