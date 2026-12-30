#include "graphics/mdlvisual.h"
#include "graphics/mesh/skeleton.h"

void MdlVisual::setDecor(MeshObjects::Mesh&& itm, std::string_view bone) {
  if(bone.empty() || skeleton==nullptr)
    return;
  size_t id = skeleton->findNode(bone);
  if(id==size_t(-1))
    return;
  for(auto& i:decor) {
    if(i.boneId==id) {
      i.view=std::move(itm);
      syncAttaches();
      return;
      }
    }
  MeshAttach slt;
  slt.bone = skeleton->nodes[id].name;
  bind(slt,std::move(itm),slt.bone);
  decor.push_back(std::move(slt));
  syncAttaches();
  }

bool MdlVisual::clearDecor(std::string_view bone) {
  size_t id = skeleton==nullptr ? size_t(-1) : skeleton->findNode(bone);
  if(id==size_t(-1))
    return false;
  for(size_t i=0;i<decor.size();++i) {
    if(decor[i].boneId==id) {
      decor[i] = std::move(decor.back());
      decor.pop_back();
      syncAttaches();
      return true;
      }
    }
  return false;
  }
