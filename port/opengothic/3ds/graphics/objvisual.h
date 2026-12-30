#pragma once

#include "world/objects/pfxemitter.h"
#include "world/objects/vobbundle.h"
#include "physics/physicmesh.h"
#include "graphics/mdlvisual.h"

class Npc;
class World;

class ObjVisual {
  public:
    ObjVisual();
    ObjVisual(ObjVisual&& other);
    ObjVisual& operator = (ObjVisual&& other);
    ~ObjVisual();

    void save(Serialize& fout, const Interactive& mob) const;
    void load(Serialize& fin,  Interactive &mob);

    void setVisual(const zenkit::IItem& visual, World& world, bool staticDraw);
    void setVisual(const zenkit::VirtualObject& visual, World& world, bool staticDraw);
    void setObjMatrix(const Tempest::Matrix4x4& obj);
    void setShown(bool show, int collide, World& world, const Tempest::Matrix4x4& obj);
    void startMorphAnim(std::string_view name);

    void setSlotItem(MeshObjects::Mesh&& itm, std::string_view slot);

    void setInteractive(Interactive* it);

    const Animation::Sequence* startAnimAndGet(std::string_view name, uint64_t tickCount, bool force = false);
    bool hasAnim(std::string_view name) const;

    bool updateAnimation(Npc* npc, Interactive* mobsi, World& world, uint64_t dt, bool force);
    bool hasPendingLayers() const;
    void processLayers(World& world);
    void syncPhysics();

    const ProtoMesh* protoMesh() const;
    Tempest::Matrix4x4 bone(size_t i) const;
    bool isLegacy() const { return type==M_Legacy; }

  private:
    enum Type : uint8_t {
      M_None = 0,
      M_Mdl,
      M_Mesh,
      M_Pfx,
      M_Bundle,
      M_Legacy,
      };

    struct Mdl {
      PhysicMesh       physic;
      MdlVisual        view;
      const ProtoMesh* proto = nullptr;
      };

    struct Mesh {
      PhysicMesh        physic;
      MeshObjects::Mesh view;
      const ProtoMesh*  proto = nullptr;
      };

    void* ptr = nullptr;
    Type  type = M_None;

    Mdl&        mdl() const { return *static_cast<Mdl*>(ptr); }
    Mesh&       mesh() const { return *static_cast<Mesh*>(ptr); }
    PfxEmitter& pfx() const { return *static_cast<PfxEmitter*>(ptr); }
    VobBundle&  bundle() const { return *static_cast<VobBundle*>(ptr); }

    void cleanup();
    void setType(Type t);
  };

