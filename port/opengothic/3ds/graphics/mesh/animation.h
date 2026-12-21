#pragma once

#include <zenkit/ModelScript.hh>
#include <zenkit/ModelAnimation.hh>

#include <Tempest/Vec>
#include <array>
#include <cmath>
#include <memory>

class Npc;
class MdlVisual;
class Interactive;
class World;

class Animation final {
  public:
    enum AnimClass : uint8_t {
      UnknownAnim=0,
      Transition,
      Loop
      };

    struct EvTimed final {
      zenkit::MdsEventType def = zenkit::MdsEventType::UNKNOWN;
      std::string_view     item;
      std::string_view     slot[2] = {};
      uint64_t             time    = 0;
      };

    struct EvMorph final {
      std::string_view node;
      std::string_view anim;
      };

    struct EvCount final {
      uint8_t              def_opt_frame = 0;
      uint8_t              groundSounds = 0;
      zenkit::MdsFightMode weaponCh = zenkit::MdsFightMode::INVALID;
      std::vector<EvTimed> timed;
      std::vector<EvMorph> morph;
      };

    struct MdsParticleEffect : zenkit::MdsParticleEffect {
      bool pfxStop = false;
      };

    struct AnimData final {
      Tempest::Vec3                               translate={};
      Tempest::Vec3                               moveTr={};

      std::string                                 manFile;
      uint32_t                                    nodeCount=0;
      float                                       posMin=0.f;
      float                                       posScale=1.f;
      bool                                        headerLoaded=false;
      bool                                        headerValid=false;
      bool                                        motionLoaded=false;
      bool                                        hasComboWindow=false;
      float                                       totalTimeMs=0.f;
      void                                        ensureHeader() { if(!headerLoaded) loadHeader(); }
      void                                        loadHeader();
      void                                        ensureMotion() { if(!motionLoaded) loadRoot(); }
      void                                        ensureSamples(bool forMotion=false);
      void                                        loadRoot();
      ~AnimData();

      zenkit::AnimationSample                     sample(size_t index) const;
#ifdef __3DS__
      // Interpolate the packed samples directly: one sqrt per bone instead of
      // two sample reconstructions plus the slerp normalization.
      __attribute__((always_inline)) inline void mixSamples(size_t ia, size_t ib, float a, zenkit::AnimationSample& out) const {
        const auto& pa = pages[ia/pageSize][ia%pageSize];
        const auto& pb = pages[ib/pageSize][ib%pageSize];
        const float scale = (1.f/65535.f)*2.1f;
        const float x = ((float(pa[0]) + (float(pb[0]) - float(pa[0]))*a) - 32767.f)*scale;
        const float y = ((float(pa[1]) + (float(pb[1]) - float(pa[1]))*a) - 32767.f)*scale;
        const float z = ((float(pa[2]) + (float(pb[2]) - float(pa[2]))*a) - 32767.f)*scale;
        const float len = x*x + y*y + z*z;
        if(len>1.f) {
          const float inv = 1.f/std::sqrt(len);
          out.rotation = zenkit::Quat(0.f, x*inv, y*inv, z*inv);
          } else {
          out.rotation = zenkit::Quat(std::sqrt(1.f-len), x, y, z);
          }
        out.position.x = (float(pa[3]) + (float(pb[3]) - float(pa[3]))*a)*posScale + posMin;
        out.position.y = (float(pa[4]) + (float(pb[4]) - float(pa[4]))*a)*posScale + posMin;
        out.position.z = (float(pa[5]) + (float(pb[5]) - float(pa[5]))*a)*posScale + posMin;
        }
#endif
      size_t                                      sampleCount=0;
      std::vector<uint32_t>                       nodeIndex;
      std::vector<Tempest::Vec3>                  tr;
      bool                                        hasMoveTr=false;
      bool                                        alwaysStill=false;
      void                                        updateStillFlag();

      uint32_t                                    firstFrame=0;
      uint32_t                                    lastFrame =0;
      float                                       fpsRate   =60.f;
      uint32_t                                    numFrames =0;

      std::vector<zenkit::MdsSoundEffectGround>   gfx;
      std::vector<zenkit::MdsSoundEffect>         sfx;
      std::vector<MdsParticleEffect>              pfx;
      std::vector<zenkit::MdsModelTag>            tag;
      std::vector<zenkit::MdsEventTag>            events;

      std::vector<zenkit::MdsMorphAnimation>      mmStartAni;

      std::vector<uint64_t>                       defHitEnd;   // hit-end time
      std::vector<uint64_t>                       defParFrame;
      std::vector<uint64_t>                       defWindow;

      void                                        setupMoveTr();
      void                                        setupEvents(float fpsRate);

      private:
        // Keep MAN samples in their original 12-byte encoding. Pages avoid
        // large contiguous allocations on the shared 3DS heap.
        using PackedSample = std::array<uint16_t,6>;
        static constexpr size_t pageSize = 512;
        std::vector<std::unique_ptr<PackedSample[]>> pages;
        static void trimSamples(size_t incoming);
        void unlinkSamples();
        AnimData* newer = nullptr;
        AnimData* older = nullptr;
        static inline AnimData* newest = nullptr;
        static inline AnimData* oldest = nullptr;
        static inline size_t residentBytes = 0;
      };

    struct Sequence final {
      Sequence()=default;
      Sequence(const zenkit::MdsAnimation& hdr, std::string_view name);

      bool                                   isRotate() const { return bool(flags & zenkit::AnimationFlags::ROTATE); }
      bool                                   isMove()   const { return bool(flags & zenkit::AnimationFlags::MOVE);   }
      bool                                   isFly()    const { return bool(flags & zenkit::AnimationFlags::FLY);    }
      bool                                   isIdle()   const { return bool(flags & zenkit::AnimationFlags::IDLE);   }
      bool                                   isFinished(uint64_t now, uint64_t sTime, uint16_t comboLen) const {
        data->ensureHeader();
        const uint64_t t = now-sTime;
        if(comboLen<data->defHitEnd.size()) {
          if(t>data->defHitEnd[comboLen])
            return true;
          }
        return float(t)>data->totalTimeMs;
        }
      float                                  atkTotalTime(uint16_t comboLen) const;
      bool                                   canInterrupt(uint64_t now, uint64_t sTime, uint16_t comboLen) const {
        data->ensureHeader();
        const uint16_t cId = uint16_t(comboLen*2u);
        if(animCls==Transition) {
          if(size_t(cId+1)<data->defWindow.size() && data->defWindow.size()>0 && !data->defHitEnd.empty()) {
            return !((now-sTime)<=data->defWindow[cId+0]);
            }
          return false;
          }
        if(size_t(cId+1)<data->defWindow.size() && isInComboWindow(now-sTime,comboLen)) {
          return false;
          }
        return true;
        }
      bool                                   isInComboWindow(uint64_t t, uint16_t comboLen) const;
      bool                                   isDefParWindow(uint64_t t) const;
      bool                                   isDefWindow(uint64_t t) const;
      float                                  totalTime() const {
        data->ensureHeader();
        return data->totalTimeMs;
        }

      bool                                   isAttackAnim() const;
      bool                                   isPrehit(uint64_t sTime, uint64_t now) const;
      void                                   processEvents(uint64_t barrier, uint64_t sTime, uint64_t now, EvCount& ev) const;
      void                                   processSfx   (uint64_t barrier, uint64_t sTime, uint64_t now, Npc* npc, Interactive* mob) const;
      void                                   processPfx   (uint64_t barrier, uint64_t sTime, uint64_t now, MdlVisual& visual, World& world) const;
      void                                   processPfx   (const MdsParticleEffect& p, MdlVisual& visual, World& world) const;

      Tempest::Vec3                          speed(uint64_t at, uint64_t dt) const;
      Tempest::Vec3                          translateXZ(uint64_t at) const;
      void                                   schemeName(char buf[64]) const;

      std::string                            name, askName;
      const char*                            shortName = nullptr;
      uint32_t                               layer     = 0;
      zenkit::AnimationFlags                 flags     = zenkit::AnimationFlags::NONE;
      uint64_t                               blendIn   = 0;
      uint64_t                               blendOut  = 0;
      AnimClass                              animCls   = Transition;
      bool                                   reverse   = false;

      std::string                            next;
      const Sequence*                        nextPtr = nullptr;
      const Animation*                       owner   = nullptr;

      std::vector<const Sequence*>           comb;
      std::shared_ptr<AnimData>              data;

      private:
        static void                          processEvent(const zenkit::MdsEventTag& e, EvCount& ev, uint64_t time);
        bool                                 extractFrames(uint64_t &frameA, uint64_t &frameB, bool &invert, uint64_t barrier, uint64_t sTime, uint64_t now) const;
      };


    Animation(zenkit::ModelScript &p, std::string_view name, bool ignoreErrChunks);

    const Sequence*    sequence(std::string_view name) const;
    const Sequence*    sequenceAsc(std::string_view name) const;
    void               debug() const;
    std::string_view   defaultMesh() const;

  private:
    Sequence&          loadMAN(const zenkit::MdsAnimation& hdr, std::string_view name);
    void               setupIndex();

    mutable const Sequence*                  sqHot = nullptr;
    std::vector<Sequence>                    sequences;
    std::vector<zenkit::MdsAnimationAlias>   ref;
    std::vector<std::string>                 mesh;
    zenkit::MdsSkeleton                      meshDef;
  };
