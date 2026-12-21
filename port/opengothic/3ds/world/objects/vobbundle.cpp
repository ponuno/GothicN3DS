#include "vobbundle.h"

#include "world/world.h"
#include "resources.h"

VobBundle::VobBundle(World& owner, std::string_view filename, Vob::Flags flags) {
  auto* bundle = Resources::loadVobBundle(filename);
  for(auto& vob:*bundle) {
    // In the Legacy renderer Vob::load may skip visual-only leaves.
    auto p = Vob::load(nullptr,owner,*vob,(flags | Vob::Startup));
    if(p!=nullptr)
      rootVobs.emplace_back(std::move(p));
    }
  }

void VobBundle::setObjMatrix(const Tempest::Matrix4x4& obj) {
  for(auto& i:rootVobs)
    i->setLocalTransform(obj);
  }
