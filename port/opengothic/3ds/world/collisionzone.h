#pragma once

#include <Tempest/Vec>

#include <cmath>
#include <functional>
#include <vector>

class World;
class ParticleFx;
class Serialize;
class DbgPainter;
class Npc;

class CollisionZone final {
  public:
    CollisionZone();
    CollisionZone(World& owner, const Tempest::Vec3& pos, const ParticleFx& pfx);
    CollisionZone(World& owner, const Tempest::Vec3& pos, const Tempest::Vec3& size);
    CollisionZone(CollisionZone&& other);
    CollisionZone& operator = (CollisionZone&& other);
    ~CollisionZone();

    void          drawVobBox(DbgPainter& p) const;

    void          save(Serialize& fout) const;
    void          load(Serialize &fin);

    void          setCallback(std::function<void(Npc& npc)> f);

    Tempest::Vec3 position() const { return pos; }
    void          setPosition(const Tempest::Vec3& p);

    const std::vector<Npc*>& intersections() const { return intersect; }

    bool          checkPos(const Npc& npc) const;
    bool          overlapsXZ(const Tempest::Vec3& center, float radius) const {
      const float rz = type == T_Capsule ? size.x : size.z;
      return std::fabs(pos.x - center.x) <= radius + std::fabs(size.x) &&
             std::fabs(pos.z - center.z) <= radius + std::fabs(rz);
      }
    bool          checkPosPrepared(const Tempest::Vec3& p, const Tempest::Vec3& npcSize) const {
      const float dx = p.x - pos.x, dy = p.y - pos.y, dz = p.z - pos.z;
      const float sx = size.x + npcSize.x, sy = size.y + npcSize.y, sz = size.z + npcSize.z;
      if(type == T_BBox)
        return std::fabs(dx) < sx && std::fabs(dy) < sy && std::fabs(dz) < sz;
      if(type == T_Capsule)
        return dx*dx + dz*dz < sx*sx && std::fabs(dy) < std::fabs(sy);
      return false;
      }
    void          onIntersect(Npc& npc);
    void          tick(uint64_t dt);

  private:
    bool          checkPos(const Tempest::Vec3& pos, const Tempest::Vec3* bbox) const;
    bool          checkPos(const Tempest::Vec3& pos, const Tempest::Vec3& size) const;

    World*                    owner = nullptr;
    std::function<void(Npc&)> cb;

    enum Type:uint8_t {
      T_BBox,
      T_Capsule,
      };
    uint64_t          time0 = 0;
    Type              type = T_BBox;
    Tempest::Vec3     pos, size;
    const ParticleFx* pfx = nullptr;

    std::vector<Npc*> intersect;
  };

