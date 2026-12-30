#include "vob.h"

#include <Tempest/Log>
#include <Tempest/Vec>

#include "world/objects/fireplace.h"
#include "world/objects/interactive.h"
#include "world/objects/staticobj.h"
#include "world/triggers/earthquake.h"
#include "world/triggers/movetrigger.h"
#include "world/triggers/movercontroler.h"
#include "world/triggers/codemaster.h"
#include "world/triggers/triggerlist.h"
#include "world/triggers/triggerscript.h"
#include "world/triggers/triggerworldstart.h"
#include "world/triggers/zonetrigger.h"
#include "world/triggers/messagefilter.h"
#include "world/triggers/pfxcontroller.h"
#include "world/triggers/trigger.h"
#include "world/triggers/touchdamage.h"
#include "world/triggers/cscamera.h"
#include "world/voblight.h"
#include "world/world.h"
#include "physics/dynamicworld.h"
#include "game/serialize.h"
#ifdef __3DS__
#include "og_legacy.h"
#endif

using namespace Tempest;

Vob::Vob(World& owner)
  : world(owner) {
  }

Vob::Vob(Vob* parent, World& owner, const zenkit::VirtualObject& vob, Flags flags)
  : world(owner), vobType(vob.type), vobObjectID(vob.id), parent(parent) {
  pos   = Tempest::Matrix4x4(vob.rotation.columns[0].x, vob.rotation.columns[1].x, vob.rotation.columns[2].x, vob.position.x,
                             vob.rotation.columns[0].y, vob.rotation.columns[1].y, vob.rotation.columns[2].y, vob.position.y,
                             vob.rotation.columns[0].z, vob.rotation.columns[1].z, vob.rotation.columns[2].z, vob.position.z,
                             0, 0, 0, 1);
  local = pos;

  if(parent!=nullptr) {
    auto m = parent->transform();
    m.inverse();
    m.mul(local);
    local = m;
    }
#ifdef __3DS__
  if(PortEngine::legacyWorldEnabled() && vobObjectID!=uint32_t(-1) &&
     (vobType==zenkit::VirtualObjectType::oCMobDoor || vobType==zenkit::VirtualObjectType::zCMover))
    world.physic()->setDynamicVobTransform(vobObjectID,pos);
#endif

  if(!vob.vob_name.empty()) {
    registeredName = vob.vob_name;
    owner.registerVob(registeredName,this);
    }

  for(auto& i:vob.children) {
    auto p = Vob::load(this,owner,*i,flags);
    if(p!=nullptr)
      child.emplace_back(std::move(p));
    }
  }

Vob::~Vob() {
  if(!registeredName.empty())
    world.unregisterVob(registeredName,this);
#ifdef __3DS__
  if(vobType==zenkit::VirtualObjectType::zCMover)
    std::erase_if(world.movers,[this](const auto& m){ return m.object==this; });
#endif
  }

Vec3 Vob::position() const {
  return Vec3(pos.at(3,0),pos.at(3,1),pos.at(3,2));
  }

void Vob::setGlobalTransform(const Matrix4x4& p) {
  pos   = p;
  local = pos;

  if(parent!=nullptr) {
    auto m = parent->transform();
    m.inverse();
    m.mul(local);
    local = m;
    }
  }

void Vob::setLocalTransform(const Matrix4x4& p) {
  local = p;
  recalculateTransform();
  }

bool Vob::setMobState(std::string_view scheme, int32_t st) {
  bool ret = true;
  for(auto& i:child)
    ret &= i->setMobState(scheme,st);
  return ret;
  }

void Vob::moveEvent() {
  }

void Vob::setVobVisual(bool, bool) {
  }

void Vob::startMorphAnim(std::string_view) {
  }

bool Vob::isDynamic() const {
  return false;
  }

float Vob::extendedSearchRadius() const {
  return 0;
  }

void Vob::recalculateTransform() {
  auto old = position();
  if(parent!=nullptr) {
    pos = parent->transform();
    pos.mul(local);
    } else {
    pos = local;
    }
  const bool moved = old!=position();
  if(moved && (vobType==zenkit::VirtualObjectType::zCVobSound ||
               vobType==zenkit::VirtualObjectType::zCVobSoundDaytime))
    world.updateVobSoundById(vobObjectID,position());
  if(moved && !isDynamic()) {
    switch(vobType) {
      case zenkit::VirtualObjectType::oCMOB:
      case zenkit::VirtualObjectType::oCMobBed:
      case zenkit::VirtualObjectType::oCMobDoor:
      case zenkit::VirtualObjectType::oCMobInter:
      case zenkit::VirtualObjectType::oCMobContainer:
      case zenkit::VirtualObjectType::oCMobSwitch:
      case zenkit::VirtualObjectType::oCMobLadder:
      case zenkit::VirtualObjectType::oCMobWheel:
        world.invalidateVobIndex();
        break;
      default:
        break;
      }
    }
  moveEvent();
#ifdef __3DS__
  if(PortEngine::legacyWorldEnabled() && vobObjectID!=uint32_t(-1) &&
     (vobType==zenkit::VirtualObjectType::oCMobDoor || vobType==zenkit::VirtualObjectType::zCMover))
    world.physic()->setDynamicVobTransform(vobObjectID,pos);
#endif
  for(auto& i:child) {
    i->recalculateTransform();
    }
  }


std::unique_ptr<Vob> Vob::load(Vob* parent, World& world, const zenkit::VirtualObject& vob, Flags flags) {
#ifdef __3DS__
  // Legacy renderer skips many visual-only VOB types. A transform-only
  // container whose children were all skipped has no observable effect.
  auto pruneEmpty = [](std::unique_ptr<Vob> p) -> std::unique_ptr<Vob> {
    if (!p || p->child.empty())
      return nullptr;
    return p;
    };
#endif
  switch(vob.type) {
    case zenkit::VirtualObjectType::UNKNOWN:
      return nullptr;
    case zenkit::VirtualObjectType::zCVob:
    case zenkit::VirtualObjectType::zCVobStair:
#ifdef __3DS__
      if (PortEngine::legacyWorldEnabled()) {
        // The Legacy renderer draws baked static VOBs. Leaf static visual
        // objects need neither an OpenGothic Vob nor a visual/physics copy.
        // A container with children stays as a transform-only Vob.
        if (vob.children.empty())
          return nullptr;
        return pruneEmpty(std::unique_ptr<Vob>(new Vob(parent,world,vob,flags)));
        }
#endif
      return std::unique_ptr<Vob>(new StaticObj(parent,world,vob,flags));
    case zenkit::VirtualObjectType::zCVobAnimate:
#ifdef __3DS__
      if (PortEngine::legacyWorldEnabled()) {
        if (vob.children.empty())
          return nullptr;
        return pruneEmpty(std::unique_ptr<Vob>(new Vob(parent,world,vob,flags)));
        }
#endif
      // NOTE: engine animates all objects anyway
      return std::unique_ptr<Vob>(new StaticObj(parent,world,vob,flags));
    case zenkit::VirtualObjectType::zCVobLevelCompo:
#ifdef __3DS__
      if (PortEngine::legacyWorldEnabled() && vob.children.empty())
        return nullptr;
#endif
      return std::unique_ptr<Vob>(new Vob(parent,world,vob,flags));
    case zenkit::VirtualObjectType::oCMobFire:
      return std::unique_ptr<Vob>(new FirePlace(parent,world,reinterpret_cast<const zenkit::VFire&>(vob),flags));
    case zenkit::VirtualObjectType::oCMOB:
      // Irdotar bow-triggers
      // focusOverride=true
      return std::unique_ptr<Vob>(new Interactive(parent,world,reinterpret_cast<const zenkit::VMovableObject&>(vob),flags));
    case zenkit::VirtualObjectType::oCMobInter:
    case zenkit::VirtualObjectType::oCMobBed:
    case zenkit::VirtualObjectType::oCMobDoor:
    case zenkit::VirtualObjectType::oCMobContainer:
    case zenkit::VirtualObjectType::oCMobSwitch:
    case zenkit::VirtualObjectType::oCMobLadder:
    case zenkit::VirtualObjectType::oCMobWheel:
      return std::unique_ptr<Vob>(new Interactive(parent,world,reinterpret_cast<const zenkit::VMovableObject&>(vob),flags));

    case zenkit::VirtualObjectType::zCMover: {
      const auto& mover = static_cast<const zenkit::VMover&>(vob);
      auto obj = std::make_unique<MoveTrigger>(parent,world,mover,flags);
#ifdef __3DS__
      // collectTrigger excludes moving meshes from the static world chunks.
      if(PortEngine::legacyWorldEnabled() && mover.keyframes.size()>=2 && vob.show_visual &&
         vob.visual && !vob.visual->name.empty()) {
        const auto& p = vob.position;
        const auto& b = vob.bbox;
        const auto extent = [](float x,float lo,float hi){ return std::max(std::abs(x-lo),std::abs(x-hi)); };
        const Vec3 r(extent(p.x,b.min.x,b.max.x),extent(p.y,b.min.y,b.max.y),extent(p.z,b.min.z,b.max.z));
        world.movers.push_back({obj.get(),vob.visual->name,r.length()});
        }
#endif
      return obj;
      }
    case zenkit::VirtualObjectType::zCCodeMaster:
      return std::unique_ptr<Vob>(new CodeMaster(parent,world,reinterpret_cast<const zenkit::VCodeMaster&>(vob),flags));
    case zenkit::VirtualObjectType::zCTriggerList:
      return std::unique_ptr<Vob>(new TriggerList(parent,world,reinterpret_cast<const zenkit::VTriggerList&>(vob),flags));
    case zenkit::VirtualObjectType::oCTriggerScript:
      return std::unique_ptr<Vob>(new TriggerScript(parent,world,reinterpret_cast<const zenkit::VTriggerScript&>(vob),flags));
    case zenkit::VirtualObjectType::zCTriggerWorldStart:
      return std::unique_ptr<Vob>(new TriggerWorldStart(parent,world,reinterpret_cast<const zenkit::VTriggerWorldStart&>(vob),flags));
    case zenkit::VirtualObjectType::oCTriggerChangeLevel:
      return std::unique_ptr<Vob>(new ZoneTrigger(parent,world,reinterpret_cast<const zenkit::VTriggerChangeLevel&>(vob),flags));
    case zenkit::VirtualObjectType::zCTrigger:
      return std::unique_ptr<Vob>(new Trigger(parent,world,vob,flags));
    case zenkit::VirtualObjectType::zCMessageFilter:
      return std::unique_ptr<Vob>(new MessageFilter(parent,world,reinterpret_cast<const zenkit::VMessageFilter&>(vob),flags));
    case zenkit::VirtualObjectType::zCPFXController:
      return std::unique_ptr<Vob>(new PfxController(parent,world,reinterpret_cast<const zenkit::VParticleEffectController&>(vob),flags));
    case zenkit::VirtualObjectType::oCTouchDamage:
      return std::unique_ptr<Vob>(new TouchDamage(parent,world,reinterpret_cast<const zenkit::VTouchDamage&>(vob),flags));
    case zenkit::VirtualObjectType::zCTriggerUntouch:
      return std::unique_ptr<Vob>(new Vob(parent,world,vob,flags));
    case zenkit::VirtualObjectType::zCMoverController:
      return std::unique_ptr<Vob>(new MoverControler(parent,world,reinterpret_cast<const zenkit::VMoverController&>(vob),flags));
    case zenkit::VirtualObjectType::zCEarthquake:
      return std::unique_ptr<Vob>(new Earthquake(parent,world,reinterpret_cast<const zenkit::VEarthquake&>(vob),flags));
    case zenkit::VirtualObjectType::zCVobStartpoint: {
      float dx = vob.rotation[2].x;
      float dy = vob.rotation[2].y;
      float dz = vob.rotation[2].z;
      world.addStartPoint(Vec3(vob.position.x,vob.position.y,vob.position.z),Vec3(dx,dy,dz),vob.vob_name);
#ifdef __3DS__
      if (PortEngine::legacyWorldEnabled()) {
        if (vob.children.empty())
          return nullptr;
        return pruneEmpty(std::unique_ptr<Vob>(new Vob(parent,world,vob,flags)));
        }
#endif
      // FIXME
      return std::unique_ptr<Vob>(new Vob(parent,world,vob,flags));
      }
    case zenkit::VirtualObjectType::zCVobSpot: {
      float dx = vob.rotation[2].x;
      float dy = vob.rotation[2].y;
      float dz = vob.rotation[2].z;
      world.addFreePoint(Vec3(vob.position.x,vob.position.y,vob.position.z),Vec3(dx,dy,dz),vob.vob_name);
#ifdef __3DS__
      if (PortEngine::legacyWorldEnabled()) {
        // Free point spots can have child spots (e.g. Archolos FP_ROAM_PART5_*).
        if (vob.children.empty())
          return nullptr;
        return pruneEmpty(std::unique_ptr<Vob>(new Vob(parent,world,vob,flags)));
        }
#endif
      // FIXME
      return std::unique_ptr<Vob>(new Vob(parent,world,vob,flags));
      }
    case zenkit::VirtualObjectType::oCItem: {
      if(flags)
        world.addItem(reinterpret_cast<const zenkit::VItem&>(vob));
#ifdef __3DS__
      if (PortEngine::legacyWorldEnabled()) {
        if (vob.children.empty())
          return nullptr;
        return pruneEmpty(std::unique_ptr<Vob>(new Vob(parent,world,vob,flags)));
        }
#endif
      // FIXME
      return std::unique_ptr<Vob>(new Vob(parent,world,vob,flags));
      }

    case zenkit::VirtualObjectType::zCVobSound:
    case zenkit::VirtualObjectType::zCVobSoundDaytime:
    case zenkit::VirtualObjectType::oCZoneMusic:
    case zenkit::VirtualObjectType::oCZoneMusicDefault: {
      world.addSound(vob);
#ifdef __3DS__
      if (PortEngine::legacyWorldEnabled()) {
        // Keep nested sound VOBs so a moving parent (mover/door) can
        // propagate its transform to WorldSound.
        if (parent!=nullptr && (vob.type==zenkit::VirtualObjectType::zCVobSound ||
                                vob.type==zenkit::VirtualObjectType::zCVobSoundDaytime))
          return std::unique_ptr<Vob>(new Vob(parent,world,vob,flags));
        if (vob.children.empty())
          return nullptr;
        return pruneEmpty(std::unique_ptr<Vob>(new Vob(parent,world,vob,flags)));
        }
#endif
      // FIXME
      return std::unique_ptr<Vob>(new Vob(parent,world,vob,flags));
      }
    case zenkit::VirtualObjectType::zCVobLight: {
#ifdef __3DS__
      if (PortEngine::legacyWorldEnabled()) {
        // Legacy lighting comes from the legacy renderer's world data.
        if (vob.children.empty())
          return nullptr;
        return pruneEmpty(std::unique_ptr<Vob>(new Vob(parent,world,vob,flags)));
        }
#endif
      return std::unique_ptr<Vob>(new VobLight(parent,world,reinterpret_cast<const zenkit::VLight&>(vob),flags));
      }
    case zenkit::VirtualObjectType::zCCSCamera:
      return std::unique_ptr<Vob>(new CsCamera(parent,world,reinterpret_cast<const zenkit::VCutsceneCamera&>(vob),flags));
    case zenkit::VirtualObjectType::zCCamTrj_KeyFrame:
#ifdef __3DS__
      // CsCamera reads its trajectory frames from the zenkit object directly;
      // the child keyframe Vob is not needed by the Legacy renderer.
      if (PortEngine::legacyWorldEnabled())
        return nullptr;
#endif
      break;
    case zenkit::VirtualObjectType::zCZoneZFog:
    case zenkit::VirtualObjectType::zCZoneZFogDefault:
      break;
    case zenkit::VirtualObjectType::zCZoneVobFarPlane:
    case zenkit::VirtualObjectType::zCZoneVobFarPlaneDefault:
      // wont do: no distance culling in any plans
      break;
    case zenkit::VirtualObjectType::zCVobLensFlare:
    case zenkit::VirtualObjectType::zCVobScreenFX:
      break;
    case zenkit::VirtualObjectType::oCNpc:
    case zenkit::VirtualObjectType::oCCSTrigger:
      break;
    }

  return std::unique_ptr<Vob>(new Vob(parent,world,vob,flags));
  }

void Vob::saveVobTree(Serialize& fin) const {
  for(auto& i:child)
    i->saveVobTree(fin);
  if(vobType==zenkit::VirtualObjectType::zCVob)
    return;
  if(vobObjectID!=uint32_t(-1))
    save(fin);
  }

void Vob::loadVobTree(Serialize& fin) {
  if(fin.version()<43) {
    if(vobType==zenkit::VirtualObjectType::zCEarthquake ||
       vobType==zenkit::VirtualObjectType::zCCSCamera)
      return;
    }

  for(auto& i:child)
    i->loadVobTree(fin);
  if(vobObjectID!=uint32_t(-1) && vobType!=zenkit::VirtualObjectType::zCVob)
    load(fin);
  }

void Vob::save(Serialize& fout) const {
  fout.setEntry("worlds/",fout.worldName(),"/mobsi/",vobObjectID,"/data");
  fout.write(uint8_t(vobType),pos,local);
  }

void Vob::load(Serialize& fin) {
  if(!fin.setEntry("worlds/",fin.worldName(),"/mobsi/",vobObjectID,"/data"))
    return;
  auto type = uint8_t(vobType);
  uint8_t savValue;
  fin.read(savValue,pos,local);

  if(fin.version() > 41) {
    if(savValue!=type)
      throw std::logic_error("inconsistent *.sav vs world");
    }
  moveEvent();
  }
