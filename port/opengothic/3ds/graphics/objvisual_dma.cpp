#include "graphics/objvisual.h"
#include "world/world.h"

void ObjVisual::setShown(bool show, int collide, World& world, const Tempest::Matrix4x4& obj) {
  (void)collide; (void)world; (void)obj;
  if(type==M_Pfx)
    pfx.setActive(show);
  }

void ObjVisual::startMorphAnim(std::string_view name) {
  (void)name;
  }
