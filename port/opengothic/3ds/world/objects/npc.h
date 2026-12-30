#pragma once

#include "graphics/mesh/pose.h"
#include "graphics/mesh/animation.h"
#include "graphics/meshobjects.h"
#include "graphics/mdlvisual.h"
#include "game/gametime.h"
#include "game/movealgo.h"
#include "game/inventory.h"
#include "game/fightalgo.h"
#include "game/gamescript.h"
#include "physics/dynamicworld.h"
#include "world/aiqueue.h"
#include "world/fplock.h"
#include "world/waypath.h"
#include "og_npc_schedule.h"

#include <cstdint>
#include <string>

#include <zenkit/addon/daedalus.hh>

class Interactive;
class WayPoint;

extern size_t gOgZsDead, gOgZsUnconscious, gOgZsTalk, gOgZsAttack, gOgZsMmAttack;

class Npc final {
  public:
    using JumpStatus = MoveAlgo::JumpStatus;

    enum GoToHint : uint8_t {
      GT_No,
      GT_Way,
      GT_NextFp,
      GT_Enemy,
      GT_Item,
      GT_Point,
      GT_EnemyG, //deprecated
      GT_Flee,
      };

    enum HitSound : uint8_t {
      HS_NoSound = 0,
      HS_Dead    = 1
      };

    enum CastState : uint8_t {
      CS_NoCast      = 0,
      CS_Finalize    = 1,

      CS_Invest_0    = 16,
      CS_Invest_1    = 17,
      CS_Invest_2    = 18,
      CS_Invest_3    = 19,
      CS_Invest_4    = 20,
      CS_Invest_5    = 21,
      CS_Invest_6    = 22,
      CS_Invest_Last = 31,

      CS_Cast_0      = 32,
      CS_Cast_1      = 33,
      CS_Cast_2      = 34,
      CS_Cast_3      = 35,
      CS_Cast_Last   = 47,

      CS_Emit_0      = 48,
      CS_Emit_Last   = 63,
      };

    enum BeginCastResult : uint8_t {
      BC_No,
      BC_NoMana,
      BC_Cast,
      BC_Invest,
      };

    using Anim = AnimationSolver::Anim;

    Npc(World &owner, size_t instance, std::string_view waypoint, NpcProcessPolicy aiPolicy = NpcProcessPolicy::AiNormal);
    Npc(const Npc&)=delete;
    ~Npc();

    void       save(Serialize& fout, size_t id, std::string_view directory);
    void       load(Serialize& fout, size_t id, std::string_view directory);
    void       postValidate();

    void       drawVobBox(DbgPainter& p) const;
    void       drawVobRay(DbgPainter& p, const Npc& npc) const;

    bool       setPosition (float x,float y,float z);
    bool       setPosition (const Tempest::Vec3& pos);
    void       teleportToPoint(const WayPoint& point);
    void       setDirection(const Tempest::Vec3& pos);
    void       setDirection(float rotation);
    void       setDirectionY(float rotation);
    void       setRunAngle  (float angle);

    auto       transform()  const -> Tempest::Matrix4x4;
    auto       position()   const -> Tempest::Vec3 { return Tempest::Vec3(x,y,z); }
    auto       cameraBone(bool isFirstPerson = false) const -> Tempest::Vec3;
    auto       cameraMatrix(bool isFirstPerson = false) const -> Tempest::Matrix4x4;
    float      rotation() const { return angle; }
    float      rotationRad() const { return angle*float(M_PI)/180.f; }
    float      rotationY() const { return angleY; }
    float      rotationYRad() const { return angleY*float(M_PI)/180.f; }
    float      runAngle() const { return runAng; }
    float      fatness() const { return bdFatness; }
    auto       modelScale() const -> Tempest::Vec3 { return Tempest::Vec3(sz[0],sz[1],sz[2]); }
    Bounds     bounds() const;
    auto       bBox() const -> const Tempest::Vec3*;
    auto       bBoxCol() const -> const Tempest::Vec3*;

    void       stopDlgAnim();
    void       clearSpeed();
    bool       resetPositionToTA();

    void       setProcessPolicy(NpcProcessPolicy t);
    auto       processPolicy() const -> NpcProcessPolicy { return aiPolicy; }

    bool       isPlayer() const { return aiPolicy==NpcProcessPolicy::Player; }
    void       setWalkMode(WalkBit m);
    WalkBit    walkMode() const;
    using TickWork = PortEngine::NpcSchedule::Work;
    TickWork   tick(uint64_t dt);
    void       pinLinks(PortEngine::NpcSchedule::Links& links) const;
    void       updateBand(const Npc& player);
    TickWork   bubbleWork(uint64_t dt, bool linked, bool stationary);
    void       tickDeferred(TickWork work);
    bool       due(uint64_t now) const { return ticket.due(now,blockedThrough,aiState.loopNextTime); }
    void       schedule(TickWork work);
    bool       resumeSleep(uint64_t dt, bool linked);
    void       park(PortEngine::NpcSchedule::Dormant& set, size_t index, const Tempest::Vec3& center);
    uint64_t   expireSleep(uint64_t now);
    bool       farSleepEligible(bool linked, const Npc& player) const;
    bool       enterFarSleep();
    bool       isFarSleeping() const { return ticket.work == TickWork::FarSleep; }
    void       wakeSleep() { ticket.wake(); }
    void       tickAnimationTags(uint64_t tickNow);
    bool       startClimb(JumpStatus jump);

    auto       world() -> World& { return owner; }

    auto       centerPosition() const -> Tempest::Vec3;
    auto       collosionCenter() const -> Tempest::Vec3;
    Npc*       lookAtTarget() const;
    auto       portalName() -> std::string_view;
    auto       formerPortalName() -> std::string_view;

    float      qDistTo(const Tempest::Vec3 pos) const;
    float      qDistTo(const WayPoint* p) const;
    float      qDistTo(const Npc& p) const;
    float      qDistTo(const Interactive& p) const;
    float      qDistTo(const Item& p) const;
    auto       fightDistanceTo(const Npc& npc) const -> Tempest::Vec3;

    void       updateAnimation(uint64_t dt, bool force = false, bool updateSamples = true);
    void       updateTransform();
    void       releaseLegacyPoseSamples() { visual.releasePoseSamples(); }

    std::string_view displayName() const;
    auto       displayPosition() const -> Tempest::Vec3;
    void       setVisual    (std::string_view visual);
    void       setVisual    (const Skeleton*  visual);
    bool       hasOverlay   (std::string_view sk) const;
    bool       hasOverlay   (const Skeleton*  sk) const;
    void       addOverlay   (std::string_view sk, uint64_t time);
    void       addOverlay   (const Skeleton*  sk, uint64_t time);
    void       delOverlay   (std::string_view sk);
    void       delOverlay   (const Skeleton*  sk);

    bool       toggleTorch();
    void       setTorch(bool use);
    bool       isUsingTorch() const;

    void       setVisualBody (int32_t headTexNr, int32_t teethTexNr,
                              int32_t bodyVer, int32_t bodyColor,
                              std::string_view body, std::string_view head);
    void       updateArmor   ();
    void       setSword      (MeshObjects::Mesh&& sword);
    void       setRangedWeapon(MeshObjects::Mesh&& bow);
    void       setShield     (MeshObjects::Mesh&& shield);
    void       setMagicWeapon(Effect&& spell);
    void       setSlotItem   (MeshObjects::Mesh&& itm, std::string_view slot);
    void       setStateItem  (MeshObjects::Mesh&& itm, std::string_view slot);
    void       setAmmoItem   (MeshObjects::Mesh&& itm, std::string_view slot);
    void       clearSlotItem (std::string_view slot);
    void       setPhysic     (DynamicWorld::NpcItem&& item);
    void       setFatness    (float f);
    void       setScale      (float x,float y,float z);

    bool       setAnim(Anim a);
    auto       setAnimAngGet(Anim a) -> const Animation::Sequence*;
    auto       setAnimAngGet(Anim a, uint8_t comb) -> const Animation::Sequence*;
    void       setAnimRotate(int rot);
    bool       setAnimItem(std::string_view scheme, int state);
    void       stopAnim(std::string_view ani);
    void       startFaceAnim(std::string_view anim, float intensity, uint64_t duration);
    bool       stopItemStateAnim();
    bool       hasAnim(std::string_view scheme) const;
    bool       hasAnim(Anim a) const;
    bool       hasSwimAnimations() const;
    bool       isFinishingMove() const;

    auto       animMoveSpeed(uint64_t dt) const -> Tempest::Vec3;

    bool       isJumpAnim() const;
    bool       isFlyAnim() const;
    bool       isFalling() const { return mvAlgo.state()==MoveAlgo::Falling; }
    bool       isFallingDeep() const;
    bool       isSlide() const { return mvAlgo.state()==MoveAlgo::Slide; }
    bool       isInAir() const { return mvAlgo.state()==MoveAlgo::InAir; }
    bool       isJump() const { return mvAlgo.state()==MoveAlgo::Jump; }
    bool       isJumpUp() const { return mvAlgo.state()==MoveAlgo::JumpUp; }
    bool       isStanding() const;
    bool       isSwim() const { return mvAlgo.state()==MoveAlgo::Swim; }
    bool       isInWater() const { return mvAlgo.state()==MoveAlgo::InWater; }
    bool       isDive() const { return mvAlgo.state()==MoveAlgo::Dive; }
    bool       isCasting() const { return castLevel!=CS_NoCast; }

    void       setTalentSkill(Talent t,int32_t lvl);
    int32_t    talentSkill(Talent t) const;

    void       invalidateTalentOverlays(Talent t);
    void       invalidateTalentOverlays();

    void       setTalentValue(Talent t,int32_t lvl);
    int32_t    talentValue(Talent t) const;
    int32_t    hitChance(Talent t) const;

    void       setRefuseTalk(uint64_t milis);
    bool       isRefuseTalk() const;

    int32_t    mageCycle() const;
    bool       canSneak() const;
    int32_t    attribute (Attribute a) const;
    bool       changeAttribute(Attribute a, int32_t val);
    void       changeHitpoints(int32_t val, bool allowUnconscious = false);
    int32_t    protection(Protection p) const;
    void       changeProtection(Protection p, int32_t val);

    uint32_t   instanceSymbol() const;
    uint32_t   guild() const { return std::min(uint32_t(hnpc->guild), uint32_t(GIL_MAX-1)); }
    bool       isMonster() const;
    bool       isHuman() const;
    void       setTrueGuild(int32_t g);
    int32_t    trueGuild() const;
    int32_t    magicCyrcle() const;
    int32_t    level() const;
    int32_t    experience() const;
    int32_t    experienceNext() const;
    int32_t    learningPoints() const;
    int32_t    diveTime() const;

    void      setAttitude(Attitude att);
    Attitude  attitude() const { return permAttitude; }

    bool      isFriend() const;

    void      setTempAttitude(Attitude att);
    Attitude  tempAttitude() const { return tmpAttitude; }

    void      startDialog(Npc& other);
    bool      startState(ScriptFn id, std::string_view wp);
    bool      startState(ScriptFn id, std::string_view wp, gtime endTime, bool noFinalize);
    void      clearState(bool noFinalize);
    BodyState bodyState() const {
      if(isDead())
        return BS_DEAD;
      if(isUnconscious())
        return BS_UNCONSCIOUS;
      if(isFalling())
        return BS_FALL;
      uint32_t s = visual.pose().bodyState();
      if(currentInteract!=nullptr)
        s = interactiveStateMask(s);
      return BodyState(s);
      }
    BodyState bodyStateMasked() const {
      BodyState bs = bodyState();
      return BodyState(bs & (BS_MAX | BS_FLAG_MASK));
      }
    bool      hasState(BodyState s) const;
    bool      hasStateFlag(BodyState flg) const;

    void      setToFightMode(const size_t item);
    void      setToFistMode();

    void      aiPush(AiQueue::AiAction&& a);
    void      aiWaitTillEnd(Npc& other);
    void      resumeAiRoutine();

    bool      canSwitchWeapon() const;
    bool      closeWeapon(bool noAnim);
    bool      drawWeaponFist();
    bool      drawWeaponMelee();
    bool      drawWeaponBow();
    bool      drawMage(uint8_t slot);
    bool      drawSpell(int32_t spell);
    auto      weaponState() const -> WeaponState;

    bool      canFinish(Npc &oth);
    void      fistShoot();
    bool      blockFist();
    bool      finishingMove();
    void      swingSword();
    bool      swingSwordL();
    bool      swingSwordR();
    bool      blockSword();
    auto      beginCastSpell() -> BeginCastResult;
    void      endCastSpell(bool playerCtrl = false);
    void      setActiveSpellInfo(int32_t info);
    int32_t   activeSpellLevel() const;
    bool      aimBow();
    bool      shootBow(Interactive* focOverride = nullptr);
    bool      hasAmmunition() const;

    bool      isEnemy(const Npc& other) const;
    bool      isDead() const { return aiState.funcIni.ptr==gOgZsDead; }
    bool      isLie() const;
    bool      isUnconscious() const { return aiState.funcIni.ptr==gOgZsUnconscious; }
    bool      isDown() const {
      const size_t st = aiState.funcIni.ptr;
      return st==gOgZsUnconscious || st==gOgZsDead;
      }
    bool      isAttack() const {
      const size_t st = aiState.funcIni.ptr;
      return st==gOgZsAttack || st==gOgZsMmAttack;
      }
    bool      isTalk() const { return aiState.funcIni.ptr==gOgZsTalk; }

    bool      isAttackAnim() const;
    bool      isPrehit() const;
    bool      isImmortal() const;

    void      setPerceptionTime   (uint64_t time);
    void      setPerceptionEnable (PercType t, size_t fn);
    void      setPerceptionDisable(PercType t);

    bool      perceptionProcess(Npc& pl);
    bool      perceptionProcess(Npc& pl, Npc *victim, float quadDist, PercType perc);
    bool      hasPerc(PercType perc) const;
    uint64_t  percNextTime() const;

    auto      interactive() const -> Interactive* { return currentInteract; }
    bool      setInteraction(Interactive* id, bool quick=false);
    void      quitInteraction();
    void      processDefInvTorch();

    auto      detectedMob() const -> Interactive*;
    void      setDetectedMob(Interactive* id);

    bool      isInState  (ScriptFn stateFn) const;
    bool      isInRoutine(ScriptFn stateFn) const;
    bool      wasInState (ScriptFn stateFn) const;
    uint64_t  stateTime() const;
    void      setStateTime(int64_t time);

    void      addRoutine(gtime s, gtime e, uint32_t callback, std::string_view point);
    void      excRoutine(size_t callback);
    void      multSpeed(float s);

    bool      testMove(const Tempest::Vec3& pos);
    bool      tryMove(const Tempest::Vec3& dp);
    bool      tryMove     (const Tempest::Vec3& dp, DynamicWorld::CollisionTest& out);
    bool      tryTranslate(const Tempest::Vec3& to);
    bool      tryTranslate(const Tempest::Vec3&         to,
                           DynamicWorld::CollisionTest& out);

    JumpStatus tryJump();
    bool      hasCollision() const { return physic.hasCollision(); }
    bool      collisionInfo(DynamicWorld::CollisionTest& out) const { return physic.collisionInfo(out); }

    void      startDive();
    void      transformBack();
    bool      isTransformed() const { return transformSpl!=nullptr; }
    bool      isTransformedPlayer() const { return isPlayer() && transformSpl!=nullptr; }

    auto      dialogChoices(Npc &player, const std::vector<uint32_t> &except, bool includeImp) -> std::vector<GameScript::DlgChoice>;

    zenkit::INpc&                        handle() { return *hnpc; }
    const std::shared_ptr<zenkit::INpc>& handlePtr() const { return hnpc; }

    auto      inventory() const -> const Inventory& { return invent; }
    size_t    itemCount  (size_t id) const;
    Item*     activeWeapon();
    Item*     getItem    (size_t id);
    Item*     addItem    (size_t id, size_t amount);
    Item*     addItem    (std::unique_ptr<Item>&& i);
    Item*     takeItem   (Item& i);
    void      onWldItemRemoved(const Item& itm);
    void      delItem    (size_t id, uint32_t amount);
    void      useItem    (size_t item);
    void      useItem    (size_t item, uint8_t slotHint, bool force);
    void      setCurrentItem(size_t item);
    void      unequipItem(size_t item);
    void      addItem    (size_t id, Interactive& chest, size_t count=1);
    void      addItem    (size_t id, Npc& from,          size_t count=1);
    void      moveItem   (size_t id, Interactive& to,    size_t count=1);
    void      sellItem   (size_t id, Npc& to,            size_t count=1);
    void      buyItem    (size_t id, Npc& from,          size_t count=1);
    void      dropItem   (size_t id,                     size_t count=1);
    void      clearInventory();
    Item*     currentArmor();
    // Legacy renderer bridge: original look pieces and the evaluated pose.
    std::string_view legacyBody() const { return body; }
    std::string_view legacyHead() const { return head; }
    std::string_view legacySkeletonScheme() const { return visual.visualSkeletonScheme(); }
    int32_t      legacyBodyTex() const { return vColor; }
    int32_t      legacySkin() const { return bdColor; }
    int32_t      legacyHeadTex() const { return vHead; }
    int32_t      legacyTeethTex() const { return vTeeth; }
    const Pose&  legacyPose() const { return visual.pose(); }
    const Skeleton* legacySkeleton() const { return visual.visualSkeleton(); }
    Item*     currentMeleeWeapon();
    Item*     currentRangedWeapon();
    Item*     currentShield();
    auto      mapWeaponBone() const -> Tempest::Vec3;
    auto      mapHeadBone() const -> Tempest::Vec3;
    auto      mapBone(std::string_view bone) const -> Tempest::Vec3;

    bool      turnTo  (float dx, float dz, bool noAnim, uint64_t dt);
    bool      rotateTo(float dx, float dz, float speed, AnimationSolver::TurnType anim, uint64_t dt);
    bool      whirlTo(float dx, float dz, float step, uint64_t dt);
    bool      isRotationAllowed() const;
    auto      playAnimByName(std::string_view name, BodyState bs) -> const Animation::Sequence*;

    bool      checkGoToNpcdistance(const Npc& other);

    bool      isAiQueueEmpty() const;
    bool      isAiBusy() const;
    void      clearAiQueue();

    auto      currentWayPoint() const -> const WayPoint* { return currentFp; }
    auto      currentTaPoint() const -> const WayPoint*;
    void      attachToPoint(const WayPoint* p);
    GoToHint  moveHint() const { return go2.flag; }
    void      clearGoTo();
    void      stopWalking();

    bool      canSeeNpc(const Npc& oth, bool freeLos) const;
    bool      canSeeItem(const Item& it, bool freeLos) const;
    bool      canSeeSource() const;
    bool      canRayHitPoint(const Tempest::Vec3 pos, bool freeLos = true, float extRange=0.f) const;
    bool      canRayHitPoint(const Tempest::Vec3 pos, float angOverride, float extRange=0.f) const;
    bool      canRayHitPoint(const Tempest::Vec3 self, const Tempest::Vec3 pos, float angOverride, float extRange=0.f) const;

    auto      canSenseNpc(const Npc& oth, bool freeLos, float extRange=0.f) const -> SensesBit;
    auto      canSenseNpc(const Tempest::Vec3 pos, bool freeLos, bool isNoisy, float extRange=0.f) const -> SensesBit;

    void      setTarget(Npc* t);
    Npc*      target() const;

    void      clearNearestEnemy();
    int32_t   lastHitSpellId() const { return lastHitSpell; }

    void      setOther(Npc* ot);
    void      setVictim(Npc* ot);

    bool      haveOutput() const;
    void      setAiOutputBarrier(uint64_t dt, bool overlay);

    bool      doAttack(Anim anim, BodyState bs);
    void      commitSpell();
    void      takeDamage(Npc& other, const Bullet* b);
    void      takeDamage(Npc& other, const Bullet* b, const VisualFx* vfx, int32_t splId);
    bool      isTargetableBySpell(TargetType t) const;

    void      emitSoundEffect(std::string_view sound, float range, bool freeSlot);
    void      emitSoundGround(std::string_view sound, float range, bool freeSlot);
    void      emitSoundSVM   (std::string_view sound);

    void      startEffect(Npc& to, const VisualFx& vfx);
    void      stopEffect (const VisualFx& vfx);
    bool      isAnimActive(std::string_view name) const;
    void      runEffect  (Effect&& e);

  private:
    struct Routine final {
      gtime            start;
      gtime            end;
      ScriptFn         callback;
      const WayPoint*  point = nullptr;
      std::string      fallbackName;

      std::string_view wayPointName() const;
      };

    enum TransformBit : uint8_t {
      TR_Pos  =1,
      TR_Rot  =1<<1,
      TR_Scale=1<<2,
      };

    struct AiState final {
      ScriptFn funcIni;
      ScriptFn funcLoop;
      ScriptFn funcEnd;
      uint64_t sTime   =0;
      gtime    eTime   =gtime::endOfTime();
      bool     started =false;
      uint64_t loopNextTime=0;
      const char* hint="";
      };

    struct Perc final {
      ScriptFn func;
      };

    struct GoTo final {
      GoToHint         flag = GoToHint::GT_No;
      Npc*             npc  = nullptr;
      const WayPoint*  wp   = nullptr;
      Tempest::Vec3    pos  = {};

      void             save(Serialize& fout) const;
      void             load(Serialize&  fin);
      Tempest::Vec3    target() const;
      bool             isClose(const Npc& self, float dist) const;

      bool             empty() const;
      void             clear();
      void             set(Npc* to, GoToHint hnt = GoToHint::GT_Way);
      void             set(const WayPoint* to, GoToHint hnt = GoToHint::GT_Way);
      void             set(const Item* to);
      void             set(const Tempest::Vec3& to);
      void             setFlee();
      };

    void      updateWeaponSkeleton();
    void      tickTimedEvt(Animation::EvCount &ev);
    void      tickRegen(int32_t& v,const int32_t max,const int32_t chg, const int32_t time0, const int32_t time1);
    void      setViewPosition(const Tempest::Vec3& pos);
    bool      tickCast(uint64_t dt);

    int       aiOutputOrderId() const;
    bool      performOutput(const AiQueue::AiAction &ai);

    auto      currentRoutine(bool assertWp = false) const -> const Routine&;
    gtime     endTime(const Routine& r) const;

    bool      implPointAt(const Tempest::Vec3& to);
    bool      implLookAtWp(uint64_t dt);
    bool      implLookAtNpc(uint64_t dt);
    bool      implLookAt (float dx, float dy, float dz, uint64_t dt);
    bool      implTurnAway(const Npc& oth, uint64_t dt);
    bool      implTurnToFai(const Npc& oth, uint64_t dt);
    bool      isStepBackTurnActive(uint64_t now) const { return stepBackUntil!=0 && now<stepBackUntil; }
    bool      implTurnTo (const Npc& oth, uint64_t dt);
    bool      implTurnTo (const Npc& oth, AnimationSolver::TurnType anim, uint64_t dt);
    bool      implTurnTo (const WayPoint* wp, AnimationSolver::TurnType anim, uint64_t dt);
    bool      implTurnTo (float dx, float dz, AnimationSolver::TurnType anim, uint64_t dt);
    bool      implWhirlTo(const Npc& oth, uint64_t dt);
    bool      implGoTo   (uint64_t dt);
    bool      implGoTo   (uint64_t dt, float destDist);
    bool      implAttack (uint64_t dt);
    bool      implAiTick (uint64_t dt);
    void      implAiWait (uint64_t dt);
    void      implAniWait(uint64_t dt);
    void      implFaiWait(uint64_t dt);
    void      implSetFightMode(const Animation::EvCount& ev);
    bool      implAiFlee(uint64_t dt);

    bool      setGoToLadder();

    bool      isPlayerEnabledState(const ::AiState& st) const;
    void      tickRoutine();
    bool      isInDailyRoutine() const;
    void      nextAiAction(AiQueue& queue, uint64_t dt);
    void      commitDamage();
    Npc*      updateNearestEnemy();
    Npc*      updateNearestBody();
    void      checkHealth(bool allowUnconscious = false, HitSound sndMask = HS_Dead);
    void      onNoHealth(bool death = true, HitSound sndMask = HS_Dead);
    bool      hasAutoroll() const;
    bool      prepareTurn();
    void      stopWalkAnimation();
    void      takeDamage(Npc& other, const Bullet* b, const CollideMask bMask, int32_t splId, bool isSpell);
    void      takeFallDamage(const Tempest::Vec3& fallSpeed);

    void      dropTorch(bool burnout = false);

    void      saveAiState(Serialize& fout) const;
    void      loadAiState(Serialize& fin);
    void      saveTrState(Serialize& fout) const;
    void      loadTrState(Serialize& fin);
    void      clearPendingTransform() { spellInfo = 0; }

    static float angleDir(float x,float z);

    uint8_t   calcAniComb() const;
    uint64_t  perceptionTimeClampt() const;

    uint32_t  interactiveStateMask(uint32_t s) const;
    bool               isAlignedToGround() const;
    Tempest::Vec3      groundNormal() const;
    Tempest::Matrix4x4 mkPositionMatrix() const;

    World&                         owner;
    // main props
    std::shared_ptr<zenkit::INpc>  hnpc={};
    float                          x=0.f;
    float                          y=0.f;
    float                          z=0.f;
    float                          angle    = 0.f;
    float                          angleCos = 1.f;
    float                          angleSin = 0.f;
    float                          sz[3]={1.f,1.f,1.f};

    // visual props
    std::string                    body,head;
    int32_t                        vHead = 0, vTeeth = 0, vColor = 0;
    int32_t                        bdColor = 0;
    float                          bdFatness = 0;
    MdlVisual                      visual;

    // visual props (cache)
    uint8_t                        durtyTranform=0;
    Tempest::Vec3                  lastGroundNormal;

    DynamicWorld::NpcItem          physic;

    WalkBit                        wlkMode                 =WalkBit::WM_Run;
    WalkBit                        beforeCsWalk            =WalkBit::WM_Run;
    bool                           restoreCsWalk           =false;
    int32_t                        trGuild                 =GIL_NONE;
    int32_t                        talentsSk[TALENT_MAX_G2]={};
    int32_t                        talentsVl[TALENT_MAX_G2]={};
    uint64_t                       refuseTalkMilis         =0;

    // attitude
    Attitude                       permAttitude=ATT_NULL;
    Attitude                       tmpAttitude =ATT_NULL;

    // perception
    uint64_t                       perceptionTime    =0;
    uint64_t                       perceptionNextTime=0;
    Perc                           perception[PERC_Count];

    // inventory
    Inventory                      invent;
    bool                           invTorch = false;
    bool                           displacedFromMob = false;

    // last hit
    Npc*                           lastHit          = nullptr;
    char                           lastHitType      = 'A';
    int32_t                        lastHitSpell     = 0;

    // spell cast
    CastState                      castLevel        = CS_NoCast;
    int32_t                        manaInvested     = 0;
    int32_t                        aiExpectedInvest = 1;
    size_t                         currentSpellCast = size_t(-1);
    uint64_t                       castNextTime     = 0;
    int32_t                        spellInfo        = 0;

    // transform-backshape
    struct TransformBack;
    std::unique_ptr<TransformBack> transformSpl;

    // ai state
    uint64_t                       aniWaitTime=0;
    uint64_t                       waitTime=0;
    uint64_t                       faiWaitTime=0;
    uint64_t                       outWaitTime=0;
    uint64_t                       stepBackUntil=0;
    void                           scheduleWait();

    uint64_t                       aiOutputBarrier=0;
    NpcProcessPolicy               aiPolicy=NpcProcessPolicy::AiNormal;
    AiState                        aiState;
    ScriptFn                       aiPrevState;
    AiQueue                        aiQueue;
    AiQueue                        aiQueueOverlay;
    std::vector<Routine>           routines;

    Interactive*                   currentInteract=nullptr;
    Npc*                           currentOther   =nullptr;
    Npc*                           currentVictim  =nullptr;

    const WayPoint*                currentLookAt=nullptr;
    Npc*                           currentLookAtNpc=nullptr;
    Npc*                           currentTarget  =nullptr;
    Npc*                           nearestEnemy   =nullptr;
    AiOuputPipe*                   outputPipe     =nullptr;

    Tempest::Vec3                  moveMobCacheKey={};
    Interactive*                   moveMob        =nullptr;

    GoTo                           go2;
    const WayPoint*                currentFp      =nullptr;
    FpLock                         currentFpLock;
    WayPath                        wayPath;

    MoveAlgo                       mvAlgo;
    FightAlgo                      fghAlgo;

    float                          angleY   = 0.f;
    float                          runAng   = 0.f;

    Sound                          sfxWeapon;

    // Derived from the three serialized wait timers. Never serialize this.
    uint64_t                       blockedThrough=0;
    PortEngine::NpcSchedule::Band  bubbleBand=PortEngine::NpcSchedule::Band::Cold;
    PortEngine::NpcSchedule::Ticket ticket;
    bool                           drySleep = false;
    bool                           quietScript() const;
    int                            quietBodyReason(uint64_t dt, bool stationary) const;
    bool                           quietBody(uint64_t dt, bool stationary) const { return quietBodyReason(dt,stationary)==0; }

  friend class MoveAlgo;
  };
