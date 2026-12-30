#include "objvisual.h"

#include <Tempest/Log>

#include "world/world.h"
#include "game/serialize.h"
#include "graphics/mesh/pose.h"
#include "graphics/mesh/skeleton.h"
#include "utils/fileext.h"
#include "og_legacy.h"

ObjVisual::ObjVisual() {
  }

ObjVisual::ObjVisual(ObjVisual&& other)
  : ptr(other.ptr), type(other.type) {
  other.ptr  = nullptr;
  other.type = M_None;
  }

ObjVisual& ObjVisual::operator =(ObjVisual&& other) {
  if(this==&other)
    return *this;
  cleanup();
  ptr  = other.ptr;
  type = other.type;
  other.ptr  = nullptr;
  other.type = M_None;
  return *this;
  }

ObjVisual::~ObjVisual() {
  cleanup();
  }

void ObjVisual::save(Serialize& fout, const Interactive& mob) const {
  if(type==M_Mdl)
    return mdl().view.save(fout,mob);
  }

void ObjVisual::load(Serialize& fin, Interactive& mob) {
  if(type==M_Mdl)
    return mdl().view.load(fin,mob);
  }

void ObjVisual::cleanup() {
  switch(type) {
    case M_None:
      break;
    case M_Mdl:
      delete static_cast<Mdl*>(ptr);
      break;
    case M_Mesh:
      delete static_cast<Mesh*>(ptr);
      break;
    case M_Pfx:
      delete static_cast<PfxEmitter*>(ptr);
      break;
    case M_Bundle:
      delete static_cast<VobBundle*>(ptr);
      break;
    case M_Legacy:
      break;
    }
  ptr  = nullptr;
  type = M_None;
  }

void ObjVisual::setType(Type t) {
  if(t==type)
    return;
  cleanup();
  switch(t) {
    case M_None:
      break;
    case M_Mdl:
      ptr = new Mdl();
      break;
    case M_Mesh:
      ptr = new Mesh();
      break;
    case M_Pfx:
      ptr = new PfxEmitter();
      break;
    case M_Bundle:
      ptr = new VobBundle();
      break;
    case M_Legacy:
      ptr = nullptr;
      break;
    }
  type = t;
  }

void ObjVisual::setVisual(const zenkit::IItem& hitem, World& world, bool staticDraw) {
  cleanup();

  if(FileExt::hasExt(hitem.visual,"ZEN")) {
    setType(M_Bundle);
    bundle() = VobBundle(world,hitem.visual,(staticDraw ? Vob::Static : Vob::None));
    } else {
    setType(M_Mesh);
    mesh().view = world.addView(hitem);
    }
  }

void ObjVisual::setVisual(const zenkit::VirtualObject& vob, World& world, bool staticDraw) {
  cleanup();

  const bool       enableCollision = vob.cd_dynamic;    // collide with player
  std::string_view visName         = vob.visual->name;  // *.PFX; *.TGA; *.3DS; *.MDS; *.ASC; *.MMS
#ifdef __3DS__
  const bool       legacyVisual    = PortEngine::legacyWorldEnabled();
  if(legacyVisual) {
    // The Legacy renderer draws static VOBs from the baked pak.  Keep only
    // the lightweight metadata ProtoMesh (scheme, ZS_POS attachments and the
    // skeleton for door hinges); no MdlVisual/Pose/PhysicMesh is needed.
    if(visName.empty())
      return;
    const auto vt = vob.visual->type;
    if(vt==zenkit::VisualType::MESH || vt==zenkit::VisualType::MULTI_RESOLUTION_MESH) {
      const ProtoMesh* view = Resources::loadLegacyMesh(visName,
                                                         Tempest::Vec3(vob.bbox.min.x,vob.bbox.min.y,vob.bbox.min.z),
                                                         Tempest::Vec3(vob.bbox.max.x,vob.bbox.max.y,vob.bbox.max.z));
      if(view==nullptr)
        return;
      setType(M_Legacy);
      ptr = const_cast<ProtoMesh*>(view);
      return;
      }
    if(vt==zenkit::VisualType::MODEL || vt==zenkit::VisualType::MORPH_MESH) {
      std::string visual(visName);
      FileExt::exchangeExt(visual,"ASC","MDL");
      const ProtoMesh* view = Resources::loadLegacyModel(visual);
      if(view==nullptr)
        return;
      setType(M_Legacy);
      ptr = const_cast<ProtoMesh*>(view);
      return;
      }
    }
#endif

  if(visName.empty())
    return;

  // NOTE: .ZEN / M_Bundle is unused only by items - just assert it for now
  assert(!FileExt::hasExt(visName,"ZEN"));

  switch (vob.visual->type) {
    case zenkit::VisualType::MESH:
    case zenkit::VisualType::MULTI_RESOLUTION_MESH: {
#ifdef __3DS__
      auto view = legacyVisual ? Resources::loadLegacyMesh(visName,
                                                             Tempest::Vec3(vob.bbox.min.x,vob.bbox.min.y,vob.bbox.min.z),
                                                             Tempest::Vec3(vob.bbox.max.x,vob.bbox.max.y,vob.bbox.max.z))
                               : Resources::loadMesh(visName);
#else
      auto view = Resources::loadMesh(visName);
#endif
      if(!view)
        return;
      setType(M_Mesh);
      mesh().proto = view;
      if(vob.show_visual) {
#ifdef __3DS__
        if(!legacyVisual)
#endif
        {
        mesh().view = world.addStaticView(view,staticDraw);
        mesh().view.setWind(vob.anim_mode,vob.anim_strength);
        }
      }

      const bool windy = (vob.anim_mode!=zenkit::AnimationType::NONE && vob.anim_strength>0);
#ifdef __3DS__
      if(!legacyVisual)
#endif
      if(vob.show_visual && enableCollision && !windy) {
        mesh().physic = PhysicMesh(*view,*world.physic(),false);
        }
      break;
      }
    case zenkit::VisualType::MODEL:
    case zenkit::VisualType::MORPH_MESH:{
      // *.MDS; *.ASC; *.MMS
      auto visual = std::string(visName);
      FileExt::exchangeExt(visual,"ASC","MDL");

#ifdef __3DS__
      const ProtoMesh* view = legacyVisual ? Resources::loadLegacyModel(visual) : nullptr;
      if(view==nullptr)
        view = Resources::loadMesh(visual);
#else
      auto view = Resources::loadMesh(visual);
#endif
      if(!view)
        return;
      setType(M_Mdl);
      mdl().proto = view;
      mdl().view.setYTranslationEnable(false);
      mdl().view.setVisual(view->skeleton.get());

      if(vob.show_visual) {
#ifdef __3DS__
        if(!legacyVisual)
#endif
        {
        if((view->skeleton==nullptr || view->skeleton->animation()==nullptr) && enableCollision)
          mdl().view.setVisualBody(world,world.addStaticView(view,true)); else
          mdl().view.setVisualBody(world,world.addView(view));
        }
      }

      if(vob.show_visual && enableCollision) {
#ifdef __3DS__
        if(!legacyVisual)
#endif
        {
        mdl().physic = PhysicMesh(*view,*world.physic(),true);
        mdl().physic.setSkeleton(view->skeleton.get());
        }
      }
      break;
      }
    case zenkit::VisualType::DECAL: {
      // *.TGA
      if(vob.sprite_camera_facing_mode!=zenkit::SpriteAlignment::NONE) {
        setType(M_Pfx);
        pfx() = world.addPfxView(vob);
        pfx().setActive(true);
        pfx().setLooped(true);
        }
      else if(auto decal = dynamic_cast<const zenkit::VisualDecal*>(vob.visual.get())) {
        setType(M_Mesh);
        mesh().view = world.addDecalView(*decal);
        }
      break;
      }
    case zenkit::VisualType::PARTICLE_EFFECT: {
      // *.PFX
      setType(M_Pfx);
      pfx() = world.addPfxView(vob);
      pfx().setActive(true);
      pfx().setLooped(true);
      break;
      }
    case zenkit::VisualType::AI_CAMERA:
    case zenkit::VisualType::UNKNOWN:
      break;
    }
  }

void ObjVisual::setObjMatrix(const Tempest::Matrix4x4& obj) {
  switch(type) {
    case M_None:
      break;
    case M_Mdl:
      mdl().view.setObjMatrix(obj,true);
      mdl().physic.setObjMatrix(obj);
      break;
    case M_Mesh:
      mesh().view.setObjMatrix(obj);
      mesh().physic.setObjMatrix(obj);
      break;
    case M_Pfx:
      pfx().setObjMatrix(obj);
      break;
    case M_Bundle:
      bundle().setObjMatrix(obj);
      break;
    case M_Legacy:
      break;
    }
  }

void ObjVisual::setShown(bool show, int collide, World& world, const Tempest::Matrix4x4& obj) {
  (void)collide; (void)world; (void)obj;
  if(type==M_Pfx)
    pfx().setActive(show);
  }

void ObjVisual::startMorphAnim(std::string_view name) {
  (void)name;
  }

void ObjVisual::setSlotItem(MeshObjects::Mesh&& itm, std::string_view slot) {
  if(type==M_Mdl)
    mdl().view.setSlotItem(std::move(itm), slot);
  }

void ObjVisual::setInteractive(Interactive* it) {
  switch(type) {
    case M_None:
    case M_Pfx:
    case M_Legacy:
      break;
    case M_Mdl:
      mdl().physic.setInteractive(it);
      break;
    case M_Mesh:
      mesh().physic.setInteractive(it);
      break;
    case M_Bundle:
      //bundle().setObjMatrix(obj);
      break;
    }
  }

const Animation::Sequence* ObjVisual::startAnimAndGet(std::string_view name, uint64_t tickCount, bool force) {
  if(type==M_Mdl) {
    return mdl().view.startAnimAndGet(name,tickCount,force);
    }
  return nullptr;
  }

bool ObjVisual::hasAnim(std::string_view name) const {
  if(type==M_Mdl)
    return mdl().view.hasAnim(name);
  return false;
  }

bool ObjVisual::updateAnimation(Npc* npc, Interactive* mobsi, World& world, uint64_t dt, bool force) {
  if(type==M_Mdl) {
    bool ret = mdl().view.updateAnimation(npc,mobsi,world,dt,force);
    if(ret)
      mdl().view.syncAttaches();
    return ret;
    }
  return false;
  }

bool ObjVisual::hasPendingLayers() const {
  return type==M_Mdl && mdl().view.hasPendingLayers();
  }

void ObjVisual::processLayers(World& world) {
  if(type==M_Mdl) {
    mdl().view.processLayers(world);
    }
  }

void ObjVisual::syncPhysics() {
  if(type==M_Mdl)
    mdl().physic.setPose(mdl().view.pose());
  if(type==M_Mesh)
    ;//mesh().physic.setObjMatrix(mesh().view.);
  }

const ProtoMesh* ObjVisual::protoMesh() const {
  if(type==M_Mdl)
    return mdl().proto;
  if(type==M_Mesh)
    return mesh().proto;
  if(type==M_Legacy)
    return static_cast<const ProtoMesh*>(ptr);
  return nullptr;
  }

Tempest::Matrix4x4 ObjVisual::bone(size_t i) const {
  if(type==M_Mdl)
    return mdl().view.pose().bone(i);
  return Tempest::Matrix4x4::mkIdentity();
  }

