#include "physicmeshshape.h"

#include "graphics/mesh/submesh/packedmesh.h"
#include "dynamicworld.h"
#include "og_legacy.h"

float PhysicMeshShape::friction() const {
  return frict;
  }

PhysicMeshShape* PhysicMeshShape::load(PackedMesh&& packed) {
#ifdef __3DS__
  // Legacy mode owns collision through the compact world cache; the OpenGothic
  // visual models only need their attachment/skeleton data. Full Bullet
  // shapes for doors/movers overflow linear memory and stall the tick, so
  // dynamic VOBs must use the compact collision representation instead.
  if (PortEngine::legacyWorldEnabled())
    return nullptr;
#endif
  uint32_t count = 0;
  for(auto& i : packed.subMeshes)
    if(!i.material.disable_collision && i.iboLength > 0) {
      count++;
      }
  if(count == 0)
    return nullptr;
  return new PhysicMeshShape(std::move(packed));
  }

PhysicMeshShape::PhysicMeshShape(PackedMesh&& sPacked)
  :mesh(std::move(sPacked)), shape(&mesh, mesh.useQuantization(), true) {
  for(auto& i:sPacked.subMeshes)
    frict += DynamicWorld::materialFriction(i.material.group);
  frict = frict/float(sPacked.subMeshes.size());
  }
