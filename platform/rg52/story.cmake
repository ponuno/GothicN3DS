# Only patch the build-tree copy: the 3DS WorldObjects overlay depends on
# console-specific physics, animation and timing code.
g3ds_patch_og_file("${OG_SRC}/common/game/serialize.h"
    "rgRemaining()" "  public:" "  public:\n    size_t rgRemaining() const { return readOffset<entryBuf.size() ? entryBuf.size()-readOffset : 0; }")
# Pop VM arguments in declaration order. GCC can evaluate make_tuple arguments
# right-to-left. See borsuczyna/OpenGothic-Android, touch-ui 0f89aa3.
g3ds_patch_og_file("${OG_SRC}/common/game/compatibility/cpu32.h"
    "std::tuple<Args...> v{" "auto v = std::make_tuple(this->pop<Args>()...);"
    "std::tuple<Args...> v{this->pop<Args>()...};")
g3ds_patch_og_file("${OG_SRC}/common/graphics/objvisual.cpp"
    "rgBakedStatic" "  const bool       enableCollision = vob.cd_dynamic;" [=[  // Baked scenery is already in legacy.pak. Keep Bullet collision meshes,
  // children and interactive objects; avoid duplicate static GPU views.
  const bool rgBakedStatic = staticDraw && PortEngine::legacyWorldEnabled() &&
                            (vob.type==zenkit::VirtualObjectType::zCVob ||
                             vob.type==zenkit::VirtualObjectType::zCVobStair);
  if(rgBakedStatic && (!vob.show_visual || !vob.cd_dynamic))
    return;
  const bool       enableCollision = vob.cd_dynamic;]=])
g3ds_patch_og_file("${OG_SRC}/common/graphics/objvisual.cpp"
    "namespace PortEngine { bool legacyWorldEnabled();" "void ObjVisual::setVisual(const zenkit::VirtualObject&"
    "namespace PortEngine { bool legacyWorldEnabled(); }\nvoid ObjVisual::setVisual(const zenkit::VirtualObject&")
g3ds_patch_og_file("${OG_SRC}/common/graphics/objvisual.cpp"
    "if(vob.show_visual && !rgBakedStatic)" "if(vob.show_visual) {\n        mesh.view"
    "if(vob.show_visual && !rgBakedStatic) {\n        mesh.view")
g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.h"
    "legacySkeletonScheme()" "    void      runEffect  (Effect&& e);" [=[    void      runEffect  (Effect&& e);
    std::string_view legacySkeletonScheme() const { return visual.visualSkeletonScheme(); }
    const Pose& legacyPose() const { return visual.pose(); }
    const Skeleton* legacySkeleton() const { return visual.visualSkeleton(); }]=])
g3ds_patch_og_file("${OG_SRC}/common/world/objects/vob.cpp"
    "world.movers.push_back" "      return std::unique_ptr<Vob>(new MoveTrigger(parent,world,reinterpret_cast<const zenkit::VMover&>(vob),flags));"
    [=[      {
      const auto& mover=static_cast<const zenkit::VMover&>(vob);
      auto obj=std::make_unique<MoveTrigger>(parent,world,mover,flags);
      if(mover.keyframes.size()>=2 && vob.show_visual && vob.visual && !vob.visual->name.empty()) {
        const auto& p=vob.position;
        const auto& b=vob.bbox;
        auto extent=[](float x,float a,float z){return std::max(std::abs(x-a),std::abs(x-z));};
        Vec3 r(extent(p.x,b.min.x,b.max.x),extent(p.y,b.min.y,b.max.y),extent(p.z,b.min.z,b.max.z));
        world.movers.push_back({obj.get(),vob.visual->name,r.length()});
        }
      return obj;
      }]=])
g3ds_patch_og_file("${OG_SRC}/common/world/objects/interactive.h"
    "rgVisualName()" "  public:" [=[  public:
    const std::string& rgVisualName() const { return mdlVisual; }
    bool rgVisible() const { return showVisual; }
    const ObjVisual& rgVisual() const { return visual; }]=])
g3ds_patch_og_file("${OG_SRC}/common/graphics/objvisual.h"
    "rgPose()" "  public:" [=[  public:
    const Pose* rgPose() const { return type==M_Mdl ? &mdl.view.pose() : nullptr; }]=])
set(rgObjects "${OG_SRC}/common/world/worldobjects.cpp")
set(rgActor "${OG_SRC}/common/world/objects/npc.cpp")
foreach(h worldobjects objects/npc)
    g3ds_patch_og_file("${OG_SRC}/common/world/${h}.h" "og_npc_schedule.h" "#pragma once"
        "#pragma once\n#include \"og_npc_schedule.h\"")
endforeach()
configure_file("${CMAKE_SOURCE_DIR}/platform/rg52/npc_ticket.inc" "${OG_SRC}/common/world/objects/npc_ticket.inc" COPYONLY)
g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.h"
    "npc_ticket.inc" "    ~Npc();" "    ~Npc();\n#include \"npc_ticket.inc\"")
g3ds_patch_og_file("${OG_SRC}/common/world/worldobjects.h"
    "rgDormant" "  private:" [=[  private:
    size_t rgFarCursor=0;
    PortEngine::NpcSchedule::Dormant rgDormant;
    Tempest::Vec3 rgCenter{};
    std::vector<Npc*> rgAnim;
    void rgWakeAll();]=])
g3ds_patch_og_file("${OG_SRC}/common/world/worldobjects.h"
    "rgCullMask" "  public:" [=[  public:
    static constexpr float rgParkRadius=9100.f;
    const PortEngine::NpcSchedule::Dormant* rgCullMask(const Tempest::Vec3& eye,float range) const {
      // Cutscene and free cameras can leave the simulation bubble.
      const float margin=rgParkRadius-range;
      return margin>0 && (eye-rgCenter).quadLength()<margin*margin ? &rgDormant : nullptr;
    }]=])
g3ds_patch_og_file("${rgObjects}" "rgSimulationThread" "WorldObjects::~WorldObjects() {" [=[
static thread_local bool rgSimulationThread=false;
extern "C" void rg52NpcWritten(const void* ptr) {
  if(rgSimulationThread) PortEngine::NpcSchedule::Ticket::changed(ptr);
}
void WorldObjects::rgWakeAll() {
  rgDormant.drain([this](size_t i) {
    npcArr[i]->rgWake();
    npcArr[i]->rgParked=false;
  });
}
WorldObjects::~WorldObjects() {
  rgWakeAll();]=])
foreach(signature "void WorldObjects::load(Serialize &fin) {" "void WorldObjects::resetPositionToTA() {" "std::unique_ptr<Npc> WorldObjects::takeNpc(const Npc* ptr) {")
    g3ds_patch_og_file("${rgObjects}" "${signature}\n  rgWakeAll();" "${signature}" "${signature}\n  rgWakeAll();")
endforeach()
foreach(signature "Npc::~Npc(){" "bool Npc::setPosition(float ix, float iy, float iz) {"
    "void Npc::setViewPosition(const Tempest::Vec3& pos) {" "void Npc::aiPush(AiQueue::AiAction&& a) {"
    "void Npc::changeHitpoints(int32_t val, bool allowUnconscious) {" "void Npc::clearState(bool noFinalize) {"
    "bool Npc::startState(ScriptFn id, std::string_view wp, gtime endTime, bool noFinalize) {"
    "void Npc::resumeAiRoutine() {" "void Npc::clearAiQueue() {" "bool Npc::doAttack(Anim anim, BodyState bs) {"
    "void Npc::startDialog(Npc& pl) {" "bool Npc::setInteraction(Interactive *id, bool quick) {"
    "void Npc::setAiOutputBarrier(uint64_t dt, bool overlay) {" "void Npc::setStateTime(int64_t time) {")
    g3ds_patch_og_file("${rgActor}" "${signature}\n  rgWake();" "${signature}" "${signature}\n  rgWake();")
endforeach()
foreach(link "currentTarget = t" "currentOther = ot" "currentVictim = ot")
    string(REGEX REPLACE ".* = " "" peer "${link}")
    g3ds_patch_og_file("${rgActor}" "rgWake(); // ${link}" "  ${link};"
        "  rgWake(); // ${link}\n  if(${peer}) ${peer}->rgWake();\n  ${link};")
endforeach()
file(READ "${rgObjects}" rgDispatch)
string(FIND "${rgDispatch}" "  bool needSort = false;" rgBegin)
string(FIND "${rgDispatch}" "  for(auto& i:routines) {\n    auto s = i.stateByTime" rgEnd)
if(rgBegin LESS 0 OR rgEnd LESS_EQUAL rgBegin)
    message(FATAL_ERROR "WorldObjects NPC dispatch changed")
endif()
string(SUBSTRING "${rgDispatch}" 0 ${rgBegin} rgBefore)
string(SUBSTRING "${rgDispatch}" ${rgEnd} -1 rgAfter)
file(WRITE "${rgObjects}" "${rgBefore}#include \"npc_schedule.inc\"\n${rgAfter}")
set(rgPose "${OG_SRC}/common/graphics/mesh/pose.cpp")
g3ds_patch_og_file("${rgPose}" "void rg52NpcWritten(" "#include \"pose.h\""
    "#include \"pose.h\"\nextern \"C\" void rg52NpcWritten(const void*);")
foreach(signature "StartHint hint, uint64_t tickCount) {" "bool Pose::stopAnim(std::string_view name) {"
    "void Pose::interrupt() {" "void Pose::stopAllAnim() {" "void Pose::setSkeleton(const Skeleton* sk) {")
    g3ds_patch_og_file("${rgPose}" "${signature}\n  rg52NpcWritten(this);" "${signature}" "${signature}\n  rg52NpcWritten(this);")
endforeach()
g3ds_patch_og_file("${rgObjects}" "rgDormant.next(0)" "  for(auto& i:npcArr) {\n    float dist = (i->position()-plPos).quadLength();"
    [=[  checkCenter();
  for(size_t j=rgDormant.next(0);j<npcArr.size();j=rgDormant.next(j+1)) {
    auto& i=npcArr[j];
    float dist = (i->position()-plPos).quadLength();]=])
g3ds_patch_og_file("${rgObjects}" "rgtime::Interactive" "  for(auto& i:interactiveObj)\n    i->tick(dt);"
    "  { rgtime::Timer timer(rgtime::Interactive);\n  for(auto& i:interactiveObj)\n    i->tick(dt); }")
g3ds_patch_og_file("${rgObjects}" "rgtime::AnimNpc" "  Workers::parallelTasks(npcArr,[dt]"
    "  { rgtime::Timer timer(rgtime::AnimNpc);\n  Workers::parallelTasks(npcArr,[dt]")
g3ds_patch_og_file("${rgObjects}" "rgtime::AnimObjects" "  interactiveObj.parallelFor([dt]"
    "  }\n  rgtime::Timer timer(rgtime::AnimObjects);\n  interactiveObj.parallelFor([dt]")
g3ds_patch_og_file("${rgObjects}" "#include \"timing.h\"" "#include \"worldobjects.h\"" "#include \"worldobjects.h\"\n#include \"timing.h\"")
# Use absolute world time for poses. Keep distant combatants and speakers
# animated; nearby actors update beyond the largest selectable draw radius.
g3ds_patch_og_file("${rgObjects}" "rgAnimEye" "  Workers::parallelTasks(npcArr,[dt](std::unique_ptr<Npc>& i){"
    [=[  auto camera = Gothic::inst().camera();
  const auto rgAnimEye = camera ? camera->originLwc() : Vec3();
  const bool filter = camera && npcArr.size()>1500;
  const auto* mask=filter ? rgCullMask(rgAnimEye,6000.f) : nullptr;
  auto next=[mask](size_t i){return mask ? mask->next(i) : i;};
  rgAnim.clear();
  for(size_t j=next(0);j<npcArr.size();j=next(j+1))
    rgAnim.push_back(npcArr[j].get());
  Workers::parallelTasks(rgAnim,[dt,rgAnimEye,filter](Npc* i){
    if(filter && (i->position()-rgAnimEye).quadLength()>6000.f*6000.f &&
       !i->isPlayer() && !i->isTalk() && !i->isAttack() && !i->target())
      return;]=])
g3ds_patch_og_file("${OG_SRC}/common/world/objects/interactive.h" "rgNeedsUpdate"
    "    void                tick(uint64_t dt);" [=[    void                tick(uint64_t dt);
    bool rgNeedsUpdate(const Tempest::Vec3& eye, uint64_t now) const {
      if(animChanged || waitAnim>=now || (position()-eye).quadLength()<6000.f*6000.f)
        return true;
      for(const auto& p:attPos)
        if(p.user || p.started!=NotStarted) return true;
      return false;
      }]=])
g3ds_patch_og_file("${rgObjects}" "rgInterEye" "  for(auto& i:interactiveObj)\n    i->tick(dt);"
    [=[  const auto rgInterEye = camera ? camera->originLwc() : Vec3();
  const auto now = owner.tickCount();
  for(auto& i:interactiveObj)
    if(!camera || npcArr.size()<=1500 || i->rgNeedsUpdate(rgInterEye,now)) i->tick(dt);]=])
g3ds_patch_og_file("${rgObjects}" "rgMobEye" "  interactiveObj.parallelFor([dt](Interactive& i){"
    [=[  auto cam = Gothic::inst().camera();
  const auto rgMobEye = cam ? cam->originLwc() : Vec3();
  const auto now = owner.tickCount();
  const bool cull = cam && npcArr.size()>1500;
  interactiveObj.parallelFor([dt,rgMobEye,now,cull](Interactive& i){
    if(cull && !i.rgNeedsUpdate(rgMobEye,now)) return;]=])
g3ds_patch_og_file("${OG_SRC}/common/game/gamescript.h"
    "rgDirectMemory" "    ~GameScript();" "    ~GameScript();\n    DirectMemory* rgDirectMemory() { return dma.get(); }")
# RG52 CPU hot path: NpcBodyList collision broadphase.  See
# platform/rg52/rg52_npc_body_list.inc for the order-preserving spatial grid
# and exact-equivalence notes.  The upstream file is only patched in the
# build-tree copy.
g3ds_patch_og_file("${OG_SRC}/common/physics/dynamicworld.cpp"
    "RG52_NPC_BODY_FIELDS"
    [=[  // relevant for npc-to-npc collison
  float         angle    = 0;
  Tempest::Vec3 bboxCen  = {};
  Tempest::Vec3 bboxSize = {};
  float         maxRXZ   = 0;
  float         maxRY    = 0;

  float         maxR     = 0;]=]
    [=[  // relevant for npc-to-npc collison
  float         angle    = 0;
  // RG52_NPC_BODY_FIELDS: cached sin/cos and active-body spatial grid links.
  float         rgCos    = 1.f;
  float         rgSin    = 0.f;
  Tempest::Vec3 bboxCen  = {};
  Tempest::Vec3 bboxSize = {};
  float         maxRXZ   = 0;
  float         maxRY    = 0;

  float         maxR     = 0;
  uint32_t      rgBodyOrder = 0;
  int32_t       rgCX     = 0;
  int32_t       rgCZ     = 0;
  NpcBody*      rgPrev   = nullptr;
  NpcBody*      rgNext   = nullptr;
  bool          rgInGrid = false;]=])
g3ds_patch_og_file("${OG_SRC}/common/physics/dynamicworld.cpp"
    "RG52_NPC_ROT_CACHE"
    [=[void DynamicWorld::NpcItem::setRotation(float a) {
  obj->angle = float(a*M_PI)/180.f - float(M_PI_2);
  }]=]
    [=[void DynamicWorld::NpcItem::setRotation(float a) {
  obj->angle = float(a*M_PI)/180.f - float(M_PI_2);
  // RG52_NPC_ROT_CACHE: NpcBodyList pair/ray tests reuse these values.
  obj->rgCos = std::cos(obj->angle);
  obj->rgSin = std::sin(obj->angle);
  }]=])
g3ds_patch_og_file("${OG_SRC}/common/physics/dynamicworld.cpp"
    "RG52_NPC_BODY_LIST_BEGIN"
    "struct DynamicWorld::NpcBodyList final {"
    [=[// RG52_NPC_BODY_LIST_BEGIN
#if 0
struct DynamicWorld::NpcBodyList final {]=])
g3ds_patch_og_file("${OG_SRC}/common/physics/dynamicworld.cpp"
    "RG52_NPC_BODY_LIST_INCLUDE"
    [=[  uint64_t              tick   = 0;
  float                 maxRXZ = 0;
  float                 maxRY  = 0;
  };

struct DynamicWorld::BulletsList final {]=]
    [=[  uint64_t              tick   = 0;
  float                 maxRXZ = 0;
  float                 maxRY  = 0;
  };
#endif
// RG52_NPC_BODY_LIST_INCLUDE
#include "rg52_npc_body_list.inc"

struct DynamicWorld::BulletsList final {]=])


# Android OpenGothic compatibility API used by game/compatibility/*.
g3ds_patch_og_file("${OG_SRC}/common/world/objects/interactive.h"
    "G3DS_INTERACTIVE_COMPAT"
    "    bool                isCracked() const { return isLockCracked; }"
    "    // G3DS_INTERACTIVE_COMPAT\n    std::string_view    keyName() const { return keyInstance; }\n    void                setFocusName(std::string_view sym) { focName = sym; }\n    void                setPickLockCode(std::string_view s) { pickLockStr = s; }\n    bool                isLocked() const { return (isContainer() || isDoor()) && locked && !isLockCracked; }\n    uint32_t            pickLockProgress() const { return compatPickLockProgress; }\n    void                setPickLockProgress(uint32_t count);\n    bool                startModelAnim(std::string_view name);\n    bool                isCracked() const { return isLockCracked; }")
g3ds_patch_og_file("${OG_SRC}/common/world/objects/interactive.h"
    "G3DS_INTERACTIVE_FIELD"
    "    std::string         pickLockStr;"
    "    std::string         pickLockStr;\n    // G3DS_INTERACTIVE_FIELD\n    uint32_t            compatPickLockProgress = 0;")
g3ds_patch_og_file("${OG_SRC}/common/world/objects/interactive.h"
    "setVobVisual(bool show, bool collideDynamic) override"
    "    void                moveEvent() override;"
    "    void                moveEvent() override;\n    void                setVobVisual(bool show, bool collideDynamic) override;\n    void                startMorphAnim(std::string_view name) override;")
g3ds_patch_og_file("${OG_SRC}/common/graphics/objvisual.h"
    "G3DS_OBJ_VISUAL_COMPAT"
    "    void setSlotItem(MeshObjects::Mesh&& itm, std::string_view slot);"
    "    // G3DS_OBJ_VISUAL_COMPAT\n    void setShown(bool show, int collide, World& world, const Tempest::Matrix4x4& obj);\n    void startMorphAnim(std::string_view name);\n    void setSlotItem(MeshObjects::Mesh&& itm, std::string_view slot);")


# G3DS_COMPAT_HEADERS: API used by the Android/OpenGothic compatibility layer.
g3ds_patch_og_file("${OG_SRC}/common/gothic.h"
    "G3DS_COMPAT_GOTHIC_H"
    "    static bool                           settingsHasSection(std::string_view sec);"
    "    // G3DS_COMPAT_GOTHIC_H\n    static bool                           settingsHas(std::string_view sec, std::string_view name);\n    static bool                           modSettingsHasSection(std::string_view sec);\n    static bool                           modSettingsHas(std::string_view sec, std::string_view name);\n    static std::string_view               modSettingsGetS(std::string_view sec, std::string_view name);\n    static bool                           settingsHasSection(std::string_view sec);")
g3ds_patch_og_file("${OG_SRC}/common/gothic.h"
    "G3DS_COMPAT_GOTHIC_H_SIGNALS"
    "    Tempest::Signal<void(std::string_view)>                             onVideo;"
    "    Tempest::Signal<void(std::string_view)>                             onVideo;\n    Tempest::Signal<void(Npc&,std::string_view)>                        onSceneLine;\n    Tempest::Signal<void(Npc&)>                                         onDialogGuest;\n    Tempest::Signal<void()>                                            onDialogCameraReset;\n    Tempest::Signal<void()>                                            onStopAllSounds;\n    Tempest::Signal<void(Npc&,Npc&)>                                    onOpenTrade;\n    Tempest::Signal<void()>                                             onCloseSpriteMap;\n    Tempest::Signal<void()>                                             onSessionEnding;")
g3ds_patch_og_file("${OG_SRC}/common/gothic.h"
    "G3DS_COMPAT_GOTHIC_H_SOUND"
    "    void         emitGlobalSoundWav(std::string_view wav);"
    "    void         emitGlobalSoundWav(std::string_view wav);\n    void         stopGlobalSounds();")
g3ds_patch_og_file("${OG_SRC}/common/resources.h"
    "G3DS_COMPAT_RESOURCES_H"
    "    static const Tempest::Texture2d* loadTexture(std::string_view name, bool forceMips = false);"
    "    // G3DS_COMPAT_RESOURCES_H\n    static const Tempest::Texture2d* loadTextureWorld(std::string_view name);\n    static const Tempest::Texture2d* loadTexture(std::string_view name, bool forceMips = false);")
g3ds_patch_og_file("${OG_SRC}/common/gamemusic.h"
    "G3DS_COMPAT_GAMEMUSIC_H"
    "    void      stopMusic();"
    "    void      stopMusic();\n    void      overrideTrack(uint32_t instance);\n    void      clearTrackOverride();")
g3ds_patch_og_file("${OG_SRC}/common/ui/documentmenu.h"
    "G3DS_COMPAT_DOCUMENTMENU_H"
    "    bool isActive() const { return active; }"
    "    bool isActive() const { return active; }\n    // G3DS_COMPAT_DOCUMENTMENU_H\n    static bool isShown();\n    static void requestClose();")
g3ds_patch_og_file("${OG_SRC}/common/graphics/worldview.h"
    "G3DS_COMPAT_WORLDVIEW_H"
    "    MeshObjects::Mesh   addDecalView (const zenkit::VisualDecal& vob);"
    "    MeshObjects::Mesh   addDecalView (const zenkit::VisualDecal& vob);\n    bool                replaceTexture(const Tempest::Texture2d& from, const Tempest::Texture2d& to);")
g3ds_patch_og_file("${OG_SRC}/common/world/objects/item.h"
    "G3DS_COMPAT_ITEM_H"
    "    const std::shared_ptr<zenkit::IItem>&  handlePtr()    { return hitem; }"
    "    const std::shared_ptr<zenkit::IItem>&  handlePtr()    { return hitem; }\n    const std::shared_ptr<zenkit::IItem>&  handlePtr() const { return hitem; }")
g3ds_patch_og_file("${OG_SRC}/common/sound/asyncsoundfx.h"
    "G3DS_COMPAT_ASYNCSOUNDFX_H"
    "    void clearLocalSounds();"
    "    void clearLocalSounds();\n    void clearGlobalSounds();")


# G3DS_COMPAT_NPC_H: methods used by the android compatibility layer.
g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.h"
    "G3DS_COMPAT_NPC_H"
    "    void      runEffect  (Effect&& e);"
    [=[    void      runEffect  (Effect&& e);
    // G3DS_COMPAT_NPC_H
    void      dropUnconscious(Npc* attacker);
    void      dropWeapon();
    void      detachForScriptTeleport();
    bool      breakOffMob();
    std::vector<std::string> overlayNames() const;
    void      setWalkStopChasm(bool enabled) { walkStopChasmEnabled = enabled; }
    bool      walkStopChasm() const { return walkStopChasmEnabled; }
    int32_t   diveTimeLimit() const;
    int32_t   diveBreathLeft() const;
    void      setDiveBreath(int32_t limit, int32_t remaining);
    bool      takeItem(Item& i, bool animate);
    void      equipItem(size_t item);
    void      equipBestWeapon(ItmFlags category);
    Item*     itemInSlot(std::string_view slot);
    bool      dropFromSlot(std::string_view slot);
    const std::shared_ptr<zenkit::IItem>& torchItem() const;
    void      setDecor(MeshObjects::Mesh&& itm, std::string_view slot);
    bool      clearDecor(std::string_view slot);
    void      aiWaitTillEnd(Npc& other);
    struct AnimLayer { std::string name; uint32_t elapsed=0; uint8_t comb=0; uint32_t bs=0; };
    std::vector<AnimLayer> animationLayers() const;
    void      setRandomAni(std::string_view base, std::string_view ani) {}
    void      setRandomAniFreq(std::string_view base, float seconds) {}
    // G3DS_DIALOG_GUEST_PIPE
    void      setOutputPipe(AiOuputPipe* p) { outputPipe = p; }
    bool      haveOutputPipe(const AiOuputPipe* p) const { return outputPipe == p; }
]=])
g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.h"
    "G3DS_COMPAT_NPC_FIELDS"
    "    bool                           invTorch = false;"
    "    bool                           invTorch = false;\n    int32_t                        compatDiveLimit = -1;\n    int32_t                        compatDiveRemaining = 0;\n    int32_t                        breathUsed = 0;\n    bool                           walkStopChasmEnabled = true;")
g3ds_patch_og_file("${OG_SRC}/common/graphics/mdlvisual.h"
    "G3DS_COMPAT_MDLVISUAL_H"
    "    std::vector<MeshAttach>        attach;"
    "    std::vector<MeshAttach>        attach;\n    std::vector<MeshAttach>        decor;")
g3ds_patch_og_file("${OG_SRC}/common/graphics/mdlvisual.h"
    "G3DS_COMPAT_MDLVISUAL_H2"
    "    bool                           isUsingTorch() const;"
    "    bool                           isUsingTorch() const;\n    const std::shared_ptr<zenkit::IItem>& torchItem() const { return torchItemHold; }\n    void                           setDecor(MeshObjects::Mesh&& itm, std::string_view bone);\n    bool                           clearDecor(std::string_view bone);")
g3ds_patch_og_file("${OG_SRC}/common/graphics/mdlvisual.h"
    "G3DS_COMPAT_MDLVISUAL_H3"
    "    TorchSlot                      torch;"
    "    TorchSlot                      torch;\n    std::shared_ptr<zenkit::IItem> torchItemHold;")
g3ds_patch_og_file("${OG_SRC}/common/graphics/mdlvisual.cpp"
    "G3DS_COMPAT_MDLVISUAL_CPP1"
    "  if(!t) {\n    torch.view.reset();\n    return;\n    }"
    "  if(!t) {\n    torch.view.reset();\n    torchItemHold.reset();\n    return;\n    }")
g3ds_patch_og_file("${OG_SRC}/common/graphics/mdlvisual.cpp"
    "G3DS_COMPAT_MDLVISUAL_CPP2"
    "  owner.script().initializeInstanceItem(hitem, torchId);\n  torch.view.reset(new ObjVisual());"
    "  owner.script().initializeInstanceItem(hitem, torchId);\n  torchItemHold = hitem;\n  torch.view.reset(new ObjVisual());")

g3ds_patch_og_file("${OG_SRC}/common/world/worldobjects.h"
    "G3DS_COMPAT_WORLDOBJECTS_H"
    "    void           addTrigger(AbstractTrigger* trigger);"
    "    void           addTrigger(AbstractTrigger* trigger);\n    void           forEachTrigger(const std::function<void(AbstractTrigger&)>& f) { for(auto* t:triggers) if(t!=nullptr) f(*t); }")

g3ds_patch_og_file("${OG_SRC}/common/game/constants.h"
    "G3DS_COMPAT_CONSTANTS_H"
    "  TARGET_TYPE_UNDEAD  = 32,"
    "  TARGET_TYPE_UNDEAD  = 32,\n  // G3DS_COMPAT_CONSTANTS_H\n  TARGET_TYPE_MOB     = 128,")
g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.h"
    "G3DS_COMPAT_NPC_SPELL"
    "    int32_t   activeSpellLevel() const;"
    "    int32_t   activeSpellLevel() const;\n    bool      isSpellActive(int32_t spell) const;")

g3ds_patch_og_file("${OG_SRC}/common/game/serialize.h"
    "G3DS_COMPAT_SERIALIZE_STAGE"
    "    void     setGlobalVersion(uint16_t v) { curVer = v;    }"
    "    void     setGlobalVersion(uint16_t v) { curVer = v;    }\n    // G3DS_COMPAT_SERIALIZE_STAGE\n    void     setStage(std::string_view) {}")

g3ds_patch_og_file("${OG_SRC}/common/game/questlog.h"
    "G3DS_COMPAT_QUESTLOG_H"
    "    void   addEntry (std::string_view name, std::string_view entry);"
    "    void   addEntry (std::string_view name, std::string_view entry);\n    void   moveToTop(std::string_view name);")

# G3DS_INTEGRATION1

g3ds_patch_og_file("${OG_SRC}/common/game/playercontrol.cpp"
    "G3DS_DMA_PLAYER_TRANSFORM"
    "  if(ctrl[Action::K_ENTER]) {
    pl.transformBack();"
    "  if(pl.isTransformedBySpell() && pl.world().script().dmaForceUntransform())
    pl.transformBack();
  if(ctrl[Action::K_ENTER]) {
    if(!pl.isTransformedBySpell() || pl.world().script().dmaCanUntransform())
      pl.transformBack();")

g3ds_patch_og_file("${OG_SRC}/common/game/playercontrol.cpp"
    "G3DS_DMA_PICKLOCK_LEN"
    "  auto cmp = inter.pickLockCode();"
    "  auto cmp = inter.pickLockCode();
  cmp = cmp.substr(0,script.dmaPickLockLength(inter,cmp.size()));")

g3ds_patch_og_file("${OG_SRC}/common/game/playercontrol.cpp"
    "G3DS_DMA_PICKLOCK_BREAK"
    "    if(dex<=int32_t(script.rand(100)))  {"
    "    if(dex<=int32_t(script.rand(uint32_t(script.dmaLockPickBreakLimit(100)))))  {")

g3ds_patch_og_file("${OG_SRC}/common/game/playercontrol.cpp"
    "G3DS_DMA_FOCUS_NPC"
    "    if(!w->testFocusNpc(npc))"
    "    if(!w->testFocusNpc(npc))
      continue;
    if(!w->script().dmaCanFocusNpc(*npc,true))
      continue;")

g3ds_patch_og_file("${OG_SRC}/common/world/bullet.cpp"
    "G3DS_DMA_BULLET_ARROW"
    "  if(ow!=nullptr) {
    // no damage between ally npc's, only emit pfx effect"
    "  if(ow!=nullptr && !isSpell() && !wrld->script().dmaArrowHit(npc,*ow))
    return false;

  if(ow!=nullptr) {
    // no damage between ally npc's, only emit pfx effect")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/interactive.cpp"
    "G3DS_DMA_MOB_CAN_OPEN"
    "  if(needToLockpick(npc)) {
    if(p.attachMode) {"
    "  if(npc.isPlayer() && needToLockpick(npc))
    world.script().dmaMobCanOpen(*this);

  if(needToLockpick(npc)) {
    if(p.attachMode) {")

g3ds_patch_og_file("${OG_SRC}/common/world/world.cpp"
    "G3DS_DMA_WORLD_CUTSCENE"
    "bool World::isCutsceneLock() const {
  if(auto cs = wobj.currentCs())
    return !cs->isPlayerMovable();
  return false;
  }"
    "bool World::isCutsceneLock() const {
  if(script().dmaInCamera())
    return true;
  if(auto cs = wobj.currentCs())
    return !cs->isPlayerMovable();
  return script().dmaInFinalBoards();
  }")

g3ds_patch_og_file("${OG_SRC}/common/world/world.cpp"
    "G3DS_DMA_SPELL_FOCUS"
    "        auto&   spl = script().spellDesc(id);"
    "        auto&   spl = script().spellDesc(id);
        script().dmaSpellFocus(const_cast<Npc&>(pl),id);")

g3ds_patch_og_file("${OG_SRC}/common/world/worldobjects.cpp"
    "G3DS_DMA_WORLDOBJ_TARGET_TYPE"
    "template<class T>
static bool checkTargetType(T&, TargetType) { return true; }

static bool checkTargetType(Npc& n, TargetType t) {
  return n.isTargetableBySpell(t);
  }"
    "template<class T>
static bool checkTargetType(T&, TargetType, World&) { return true; }

static bool checkTargetType(Npc& n, TargetType t, World&) {
  return n.isTargetableBySpell(t);
  }

static bool checkTargetType(Interactive& mob, TargetType t, World& world) {
  return bool(t&TARGET_TYPE_ALL) || world.script().dmaSpellTarget(mob,t);
  }

template<class T>
static bool canFocus(T&, const Npc&, World&) { return true; }

static bool canFocus(Npc& n, const Npc& pl, World& w) {
  return w.script().dmaCanFocusNpc(n,pl.weaponState()!=WeaponState::NoWeapon);
  }")

g3ds_patch_og_file("${OG_SRC}/common/world/worldobjects.cpp"
    "G3DS_DMA_WORLDOBJ_CHECK"
    "  if(!checkTargetType(npc,opt.collectType))
    return false;"
    "  if(!checkTargetType(npc,opt.collectType,owner))
    return false;
  if(!canFocus(npc,pl,owner))
    return false;")

g3ds_patch_og_file("${OG_SRC}/common/world/triggers/earthquake.cpp"
    "G3DS_DMA_EARTHQUAKE_ON"
    "  Log::d(\"TODO: earthquake, \\\"\", name() , \"\\\"\");"
    "  Log::d(\"TODO: earthquake, \\\"\", name() , \"\\\"\");
  world.script().dmaEarthquake(true);")

# G3DS_NPC_DMA_CALLS

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_DIE"
    "  invent.switchActiveWeapon(*this,Item::NSLOT);
  visual.dropWeapon(*this);"
    "  invent.switchActiveWeapon(*this,Item::NSLOT);
  // CoM 2.0: hooks keep the weapon of knocked-out characters and story characters
  if(death ? !owner.script().dmaNpcDie(*this) : !owner.script().dmaDropUnconscious(*this))
    visual.dropWeapon(*this);")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_ATTR"
    "  if(a>=ATR_MAX || val==0)
    return false;"
    "  if(a>=ATR_MAX || val==0)
    return false;
  val = owner.script().dmaChangeAttribute(*this,int(a),val);
  if(val==0)
    return false;")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_PARADE"
    "  const auto& pose    = visual.pose();
  const bool  isJumpb = pose.isJumpBack(owner.tickCount()) && fghAlgo.isInJumpBackAngle(*this,other);
  const bool  isBlock = (!other.isMonster() || other.inventory().activeWeapon()!=nullptr) &&
                         fghAlgo.isInFocusAngle(*this,other) &&
                         pose.isDefence(owner.tickCount());"
    "  auto&       script  = owner.script();
  const auto& pose    = visual.pose();
  const bool  canPar  = script.dmaHasParadeRules() || !other.isMonster() || other.inventory().activeWeapon()!=nullptr;
  const bool  isJumpb = pose.isJumpBack(owner.tickCount()) && fghAlgo.isInJumpBackAngle(*this,other) &&
                         script.dmaCanParadeJump(*this,other);
  const bool  isBlock = canPar &&
                         fghAlgo.isInFocusAngle(*this,other) &&
                         pose.isDefence(owner.tickCount()) &&
                         script.dmaCanParadeBlock(*this,other);")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_DMG1"
    "  const bool               dontKill   = ((b==nullptr && splId==0) || (bMask & COLL_DONTKILL)) && !isSwim() &&
                                         owner.script().canNpcDropUnconscious(*this,other);"
    "  bool                     dontKill   = ((b==nullptr && splId==0) || (bMask & COLL_DONTKILL)) && !isSwim() &&
                                         owner.script().canNpcDropUnconscious(*this,other);")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_DMG2"
    "  hitResult = DamageCalculator::damageValue(other,*this,b,isSpell,dmg,bMask);
  if(!isSpell && !isDown() && hitResult.hasHit)"
    "  auto dmaDamage = owner.script().dmaDamageBegin(*this,other,isSpell,splId,b!=nullptr && !isSpell,dontKill,dmg);
  dontKill = dmaDamage.dontKill;
  if(isSpell)
    dmg = dmaDamage.damage;
  hitResult = DamageCalculator::damageValue(other,*this,b,isSpell,dmg,bMask);
  owner.script().dmaDamageEnd(*this,dmaDamage);
  dontKill = dmaDamage.dontKill;
  if(!isSpell && !isDown() && hitResult.hasHit)")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_FALL"
    "void Npc::takeFallDamage(const Vec3& fallSpeed) {"
    "void Npc::takeFallDamage(const Vec3& fallSpeed) {
  owner.script().dmaFallDamage(*this);")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_ENEMY1"
    "  if(nearestEnemy!=nullptr &&
     (!nearestEnemy->isDown() && canSenseNpc(*nearestEnemy,true)!=SensesBit::SENSE_NONE)) {"
    "  if(nearestEnemy!=nullptr &&
     (!nearestEnemy->isDown() && canSenseNpc(*nearestEnemy,true)!=SensesBit::SENSE_NONE) &&
     owner.script().dmaEnemyCandidate(*this,*nearestEnemy)) {")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_ENEMY2"
    "    if(d<dist && canSenseNpc(n,true)!=SensesBit::SENSE_NONE) {
      ret  = &n;"
    "    if(d<dist && canSenseNpc(n,true)!=SensesBit::SENSE_NONE && owner.script().dmaEnemyCandidate(*this,n)) {
      ret  = &n;")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_SETVB"
    "  vColor  = bodyTexNr;
  bdColor = bodyTexColor;"
    "  vColor  = bodyTexNr;
  bdColor = bodyTexColor;
  hnpc->compat_body_visual = body;
  hnpc->compat_head_visual = head;
  auto packed = [](int32_t value, uint32_t mask, int shift, int32_t previous) {
    return int32_t((uint32_t(previous)&~mask) | ((uint32_t(value)<<shift)&mask));
    };
  hnpc->compat_bitfield[0] = packed(vColor,0x3FFFC000u,14,hnpc->compat_bitfield[0]);
  hnpc->compat_bitfield[1] = packed(vHead, 0xFFFF0000u,16,hnpc->compat_bitfield[1]);
  hnpc->compat_bitfield[2] = packed(vTeeth,0x0000FFFFu, 0,hnpc->compat_bitfield[2]);")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_TRAFO"
    "    visual.setObjMatrix(pos,false);
    durtyTranform = 0;
    }"
    "    visual.setObjMatrix(pos,false);
    durtyTranform = 0;
    const float ra = rotationRad();
    const float rc = std::cos(ra), rs = std::sin(ra);
    const float mt[16] = { rc,0,rs,x, 0,1,0,y, -rs,0,rc,z, 0,0,0,1 };
    std::memcpy(hnpc->compat_trafo,mt,sizeof(mt));
    }")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_ADD1"
    "Item* Npc::addItem(const size_t item, size_t count) {
  return invent.addItem(item,count,owner);
  }

Item* Npc::addItem(std::unique_ptr<Item>&& i) {
  return invent.addItem(std::move(i));
  }"
    "Item* Npc::addItem(const size_t item, size_t count) {
  Item* ret = invent.addItem(item,count,owner);
  if(ret!=nullptr && isPlayer())
    owner.script().dmaItemTaken(*this,*ret);
  return ret;
  }

Item* Npc::addItem(std::unique_ptr<Item>&& i) {
  Item* ret = invent.addItem(std::move(i));
  if(ret!=nullptr && isPlayer())
    owner.script().dmaItemTaken(*this,*ret);
  return ret;
  }")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_SELL"
    "void Npc::sellItem(size_t id, Npc &to, size_t count) {
  if(id==owner.script().goldId()->index())
    return;
  int32_t price = invent.sellPriceOf(id);"
    "void Npc::sellItem(size_t id, Npc &to, size_t count) {
  if(id==owner.script().goldId()->index())
    return;
  if(isPlayer()) {
    if(auto* itm = invent.getItem(id))
      if(owner.script().dmaSellItem(*this,*itm))
        return;
    }
  int32_t price = invent.sellPriceOf(id);")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_DROP"
    "  if(count<1)
    return;

  auto sk = visual.visualSkeleton();"
    "  if(count<1)
    return;
  if(isPlayer()) {
    if(auto* itm = invent.getItem(id))
      if(owner.script().dmaDropVob(*this,*itm))
        return;
    }

  auto sk = visual.visualSkeleton();")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_FINISH"
    "bool Npc::finishingMove() {
  if(currentTarget==nullptr || !canFinish(*currentTarget))
    return false;

  if(doAttack(Anim::AttackFinish,BS_HIT)) {"
    "bool Npc::finishingMove() {
  if(currentTarget==nullptr || !canFinish(*currentTarget))
    return false;
  if(isPlayer() && !isFinishingMove() && owner.script().dmaFinishingMove(*this,*currentTarget))
    return false;

  if(doAttack(Anim::AttackFinish,BS_HIT)) {")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_SPELLBEGIN"
    "  // castLevel        = CS_Invest_0;
  currentSpellCast = active->clsId();"
    "  // castLevel        = CS_Invest_0;
  owner.script().dmaSpellBegin(*this);
  currentSpellCast = active->clsId();")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_SPELLKEEP"
    "  if(active->isSpell()) {
    size_t cnt = active->count();"
    "  if(active->isSpell() && !owner.script().dmaSpellKeepsItem(splId)) {
    size_t cnt = active->count();")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_SHOOT"
    "  if(!setAnim(Anim::Attack))
    return false;

  auto itm = invent.getItem(size_t(munition));"
    "  if(!setAnim(Anim::Attack))
    return false;

  owner.script().dmaShootArrow(*this);
  auto itm = invent.getItem(size_t(munition));")


g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.h"
    "G3DS_COMPAT_NPC_TRANSFORM_ALIAS"
    "isTransformed() const { return transformSpl!=nullptr; }"
    "isTransformed() const { return transformSpl!=nullptr; }\n    // G3DS_COMPAT_NPC_TRANSFORM_ALIAS\n    bool      isTransformedBySpell() const { return transformSpl!=nullptr; }")

g3ds_patch_og_file("${OG_SRC}/common/world/triggers/earthquake.cpp"
    "G3DS_DMA_QUAKE_INC"
    "#include <Tempest/Log>"
    "#include <Tempest/Log>\n#include \"world/world.h\"")

g3ds_patch_og_file("${OG_SRC}/common/ui/documentmenu.h"
    "G3DS_DOC_SETSHOWN"
    "    static bool isShown();"
    "    static bool isShown();\n    static void setDocumentShown(bool shown);")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.h"
    "G3DS_DMA_NPC_DISPLACED_FIELD"
    "    bool                           invTorch = false;"
    "    bool                           invTorch = false;\n    bool                           displacedFromMob = false;")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_TICKROUTINE_CAMERA"
    "void Npc::tickRoutine() {\n  if(!aiState.funcIni.isValid() && !isPlayer()) {"
    "void Npc::tickRoutine() {\n  if(displacedFromMob) {\n    if((owner.currentCs()!=nullptr || owner.script().dmaInCamera()) && isInRoutine(aiState.funcIni))\n      return;\n    displacedFromMob = false;\n    }\n  if(!aiState.funcIni.isValid() && !isPlayer()) {")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_NPC_WATERPICKUP"
    "  const auto  dpos = item.midPosition()-centerPosition();\n  const auto* sq   = setAnimAngGet(Npc::Anim::ItmGet, Pose::calcAniCombVert(dpos));"
    "  const auto  dpos = item.midPosition()-centerPosition();\n  const auto* sq   = (isDive() && owner.script().dmaUnderwaterPickup())\n                       ? playAnimByName(\"T_WATERTAKEITEM\",BS_DIVE)\n                       : setAnimAngGet(Npc::Anim::ItmGet, Pose::calcAniCombVert(dpos));")

# --- Archolos 2.0 time-slow effects and dmaTurnWithTime (Npc turn speed) ---
g3ds_patch_og_file("${OG_SRC}/common/game/globaleffects.h"
    "G3DS_DMA_TIME_EFFECTS"
    "class World;
class VisualFx;
class GlobalFx;

class GlobalEffects {
  public:
    GlobalEffects(World& owner);

    void     tick(uint64_t dt);
    GlobalFx startEffect(std::string_view what, uint64_t len, const std::string* argv, size_t argc);"
    "class World;
class VisualFx;
class GlobalFx;
class Npc;
class Serialize;
namespace zenkit { struct INpc; }

class GlobalEffects {
  public:
    GlobalEffects(World& owner);

    void     tick(uint64_t dt);
    // G3DS_DMA_TIME_EFFECTS
    float    modelTimeScale(const Npc& npc) const;
    bool     hasTimeEffects() const { return !timeEff.empty(); }
    void     save(Serialize& fout) const;
    void     load(Serialize& fin);
    GlobalFx startEffect(std::string_view what, uint64_t len, const std::string* argv, size_t argc);")

g3ds_patch_og_file("${OG_SRC}/common/game/globaleffects.h"
    "G3DS_DMA_TIME_ORIGIN_FIELD"
    "      uint64_t timeWrldRem = 0;
      // TODO: player time scaler
      };"
    "      uint64_t timeWrldRem = 0;
      // G3DS_DMA_TIME_ORIGIN_FIELD
      float modelScale = 1.f;
      std::weak_ptr<zenkit::INpc> origin;
      };")

g3ds_patch_og_file("${OG_SRC}/common/game/globaleffects.cpp"
    "G3DS_DMA_TIME_EFFECTS_CPP"
    "#include \"world/objects/globalfx.h\"
#include \"world/world.h\"
#include \"graphics/visualfx.h\""
    "#include \"world/objects/globalfx.h\"
#include \"world/world.h\"
#include \"graphics/visualfx.h\"
// G3DS_DMA_TIME_EFFECTS_CPP
#include \"game/serialize.h\"
#include \"world/objects/npc.h\"
#include <cmath>
#include <stdexcept>")

g3ds_patch_og_file("${OG_SRC}/common/game/globaleffects.cpp"
    "G3DS_DMA_TIME_MODEL_SCALE"
    "GlobalEffects::GlobalEffects(World& owner):owner(owner) {
  /*
  std::string argv[] = {\"1000\", \"5\", \"5 5 5\"};
  auto g = startEffect(\"earthquake.eqk\", 0, argv, 3);
  auto h = g.h;
  g = GlobalFx();
  h->timeUntil = uint64_t(-1);
  */
  }

void GlobalEffects::tick(uint64_t dt) {"
    "GlobalEffects::GlobalEffects(World& owner):owner(owner) {
  /*
  std::string argv[] = {\"1000\", \"5\", \"5 5 5\"};
  auto g = startEffect(\"earthquake.eqk\", 0, argv, 3);
  auto h = g.h;
  g = GlobalFx();
  h->timeUntil = uint64_t(-1);
  */
  }

// G3DS_DMA_TIME_MODEL_SCALE
float GlobalEffects::modelTimeScale(const Npc& npc) const {
  float scale = 1.f;
  const auto now = owner.tickCount();
  for(const auto& effect:timeEff)
    if(effect->timeUntil>=now && effect->timeUntil!=0 && effect->origin.lock()==npc.handlePtr())
      scale = effect->modelScale;
  return scale;
  }

void GlobalEffects::save(Serialize& fout) const {
  fout.setEntry(\"worlds/\",fout.worldName(),\"/compat-time-effects\");
  uint32_t count = 0;
  for(const auto& e:timeEff)
    if(e->timeUntil!=0 && e->timeUntil>=owner.tickCount())
      ++count;
  fout.write(uint8_t(1),count);
  for(const auto& e:timeEff) {
    if(e->timeUntil==0 || e->timeUntil<owner.tickCount())
      continue;
    const auto ref = e->origin.lock();
    const auto* npc = ref==nullptr ? nullptr : reinterpret_cast<const Npc*>(ref->user_ptr);
    fout.write(e->mul,e->div,e->timeUntil,e->timeStart,e->timeLen,e->timeWrldRem,e->modelScale,npc);
    }
  }

void GlobalEffects::load(Serialize& fin) {
  timeEff.clear();
  if(!fin.setEntry(\"worlds/\",fin.worldName(),\"/compat-time-effects\"))
    return;
  uint8_t version = 0;
  fin.read(version);
  if(version!=1)
    return;
  uint32_t count = 0;
  fin.read(count);
  if(count>100000)
    throw std::runtime_error(\"Invalid saved time effect count\");
  for(uint32_t i=0; i<count; ++i) {
    auto e = std::make_shared<SlowTime>();
    Npc* npc = nullptr;
    fin.read(e->mul,e->div,e->timeUntil,e->timeStart,e->timeLen,e->timeWrldRem,e->modelScale,npc);
    if(e->div==0 || e->mul>1000000 || !std::isfinite(e->modelScale) || e->modelScale<=0.f || e->modelScale>1000.f)
      throw std::runtime_error(\"Invalid saved time effect\");
    if(npc!=nullptr)
      e->origin = npc->handlePtr();
    if(e->timeUntil!=0 && e->timeUntil>=owner.tickCount())
      timeEff.push_back(std::move(e));
    }
  }

void GlobalEffects::tick(uint64_t dt) {")

g3ds_patch_og_file("${OG_SRC}/common/game/globaleffects.cpp"
    "G3DS_DMA_TIME_ADDSLOW_VALIDATE"
    "  uint64_t v[2] = {};
  for(int i=0; i<2; ++i)
    v[i] = uint64_t(val[i]*1000);
  // todo: separated time-scale
  SlowTime s;
  s.mul = v[0];
  s.div = 1000;
  timeEff.emplace_back(std::make_shared<SlowTime>(s));
  return GlobalFx(timeEff.back());"
    "  uint64_t v[2] = {};
  for(int i=0; i<2; ++i) {
    if(!std::isfinite(val[i]) || val[i]<=0.0 || val[i]>1000.0) {
      Log::e(\"invalid time.slw scale [\",i,\"]: \",val[i]);
      val[i] = 1.0;
      }
    v[i] = std::max<uint64_t>(uint64_t(val[i]*1000),1);
    }
  // G3DS_DMA_TIME_ADDSLOW_VALIDATE
  SlowTime s;
  s.mul = v[0];
  s.div = 1000;
  s.modelScale = float(val[1]/val[0]);
  if(!std::isfinite(s.modelScale) || s.modelScale<=0.f || s.modelScale>1000.f)
    s.modelScale = 1.f;
  timeEff.emplace_back(std::make_shared<SlowTime>(s));
  return GlobalFx(timeEff.back());")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/globalfx.h"
    "G3DS_DMA_GLOBALFX_SETORIGIN"
    "    uint64_t effectPrefferedTime() const;"
    "    uint64_t effectPrefferedTime() const;\n    // G3DS_DMA_GLOBALFX_SETORIGIN\n    void     setOrigin(Npc* npc);")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/globalfx.cpp"
    "G3DS_DMA_GLOBALFX_SETORIGIN_CPP"
    "#include \"globalfx.h\""
    "#include \"globalfx.h\"\n#include \"npc.h\"")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/globalfx.cpp"
    "G3DS_DMA_GLOBALFX_SETORIGIN_BODY"
    "uint64_t GlobalFx::effectPrefferedTime() const {"
    "// G3DS_DMA_GLOBALFX_SETORIGIN_BODY
void GlobalFx::setOrigin(Npc* npc) {
  auto effect = std::dynamic_pointer_cast<GlobalEffects::SlowTime>(h);
  if(effect==nullptr)
    return;
  if(npc!=nullptr)
    effect->origin = npc->handlePtr(); else
    effect->origin.reset();
  }

uint64_t GlobalFx::effectPrefferedTime() const {")

g3ds_patch_og_file("${OG_SRC}/common/graphics/effect.cpp"
    "G3DS_DMA_EFFECT_SETUP_ORIGIN"
    "    gfx = owner.addGlobalEffect(root->visName_S,emFXLifeSpan,root->userString, zenkit::IEffectBase::user_string_count);
    return;"
    "    gfx = owner.addGlobalEffect(root->visName_S,emFXLifeSpan,root->userString, zenkit::IEffectBase::user_string_count);
    // G3DS_DMA_EFFECT_SETUP_ORIGIN
    gfx.setOrigin(origin);
    return;")

g3ds_patch_og_file("${OG_SRC}/common/graphics/effect.cpp"
    "G3DS_DMA_EFFECT_SET_ORIGIN"
    "void Effect::setOrigin(Npc* npc) {
  if(next!=nullptr)
    next->setOrigin(npc);
  origin = npc;
  syncAttachesSingle(pos);"
    "void Effect::setOrigin(Npc* npc) {
  if(next!=nullptr)
    next->setOrigin(npc);
  origin = npc;
  // G3DS_DMA_EFFECT_SET_ORIGIN
  gfx.setOrigin(npc);
  syncAttachesSingle(pos);")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_TURN_TIME_INC"
    "#include \"game/gamescript.h\""
    "#include \"game/gamescript.h\"\n#include \"game/globaleffects.h\"")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_TURN_TIME_GL"
    "  float step = float(owner.script().guildVal().turn_speed[gl]);"
    "  float step = float(owner.script().guildVal().turn_speed[gl]);
  // G3DS_DMA_TURN_TIME_GL
  if(auto* effects = owner.globalFx(); effects!=nullptr && effects->hasTimeEffects() && owner.script().dmaTurnWithTime())
    step *= effects->modelTimeScale(*this);")

g3ds_patch_og_file("${OG_SRC}/common/world/objects/npc.cpp"
    "G3DS_DMA_TURN_TIME_GV"
    "  float step = float(gv.turn_speed[gl]);"
    "  float step = float(gv.turn_speed[gl]);
  if(auto* effects = owner.globalFx(); effects!=nullptr && effects->hasTimeEffects() && owner.script().dmaTurnWithTime())
    step *= effects->modelTimeScale(*this);")

g3ds_patch_og_file("${OG_SRC}/common/world/world.cpp"
    "G3DS_DMA_TIME_LOAD"
    "  wobj.load(fin);
  npcPlayer = wobj.findHero();
  }"
    "  wobj.load(fin);
  npcPlayer = wobj.findHero();
  // G3DS_DMA_TIME_LOAD
  globFx->load(fin);
  }")

g3ds_patch_og_file("${OG_SRC}/common/world/world.cpp"
    "G3DS_DMA_TIME_SAVE"
    "  wobj.save(fout);
  }"
    "  wobj.save(fout);
  // G3DS_DMA_TIME_SAVE
  globFx->save(fout);
  }")

# G3DS_VFS_NAME_INDEX: the RG52 runtime uses the upstream Resources class. Its
# lookups called Vfs::find(), which walks the whole mounted VFS on every miss.
# With the large Polish speech archives mounted (about 60k extra entries) world
# loading became several times slower. Index the immutable VFS once instead.
set(rgResources "${OG_SRC}/common/resources.cpp")
g3ds_patch_og_file("${rgResources}" "RG52 Russian"
    "  }\n\nvoid Resources::mountWork(" [=[  // RG52 Russian archives override the cached English files, including OU.BIN.
  const std::filesystem::path ru="ru";
  if(std::filesystem::is_regular_file(ru/"KM_ScriptsRU.mod")) {
    for(auto name:{"KM_LocalizationRU.mod","KM_FontsRU.mod","KM_ScriptsRU.mod"}) {
      const auto path=ru/name;
      if(!std::filesystem::is_regular_file(path)) continue;
      inst->gothicAssets.mount_disk(path.u16string(),zenkit::VfsOverwriteBehavior::ALL);
      Log::i("RG52 Russian: ",name);
      }
    }
  }

void Resources::mountWork(]=])
file(READ "${rgResources}" rgResourcesText)
if(NOT rgResourcesText MATCHES "g3dsFindVfsNode")
    string(REPLACE "Resources::vdfsIndex().find(" "g3dsFindVfsNode(" rgResourcesText "${rgResourcesText}")
    string(REPLACE "inst->gothicAssets.find(name)" "g3dsFindVfsNode(name)" rgResourcesText "${rgResourcesText}")
    string(REPLACE "slf->gothicAssets.find(name)" "g3dsFindVfsNode(name)" rgResourcesText "${rgResourcesText}")
    file(WRITE "${rgResources}" "${rgResourcesText}")
endif()

g3ds_patch_og_file("${rgResources}"
    "G3DS_VFS_INDEX_INCLUDES"
    "#include \"gothic.h\""
    "#include \"gothic.h\"
// G3DS_VFS_INDEX_INCLUDES
#include <cctype>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>")

g3ds_patch_og_file("${rgResources}"
    "G3DS_VFS_NAME_INDEX"
    "Resources* Resources::inst=nullptr;"
    [==[Resources* Resources::inst=nullptr;

// G3DS_VFS_NAME_INDEX
namespace {
struct G3dsVfsCiHash {
  size_t operator()(std::string_view s) const noexcept {
    size_t h = 1469598103934665603ull;
    for(unsigned char c : s) {
      h ^= size_t(std::tolower(c));
      h *= 1099511628211ull;
    }
    return h;
  }
};
struct G3dsVfsCiEq {
  bool operator()(std::string_view a, std::string_view b) const noexcept {
    if(a.size()!=b.size()) return false;
    for(size_t i=0;i<a.size();++i)
      if(std::tolower(static_cast<unsigned char>(a[i]))!=std::tolower(static_cast<unsigned char>(b[i])))
        return false;
    return true;
  }
};
struct G3dsVfsIndex {
  std::mutex sync;
  bool ready = false;
  const zenkit::Vfs* owner = nullptr;
  std::unordered_map<std::string_view,const zenkit::VfsNode*,G3dsVfsCiHash,G3dsVfsCiEq> names;
};
G3dsVfsIndex& g3dsVfsIndex() {
  static G3dsVfsIndex idx;
  return idx;
}
void g3dsVfsIndexReset() {
  auto& idx = g3dsVfsIndex();
  std::lock_guard<std::mutex> guard(idx.sync);
  idx.ready = false;
  idx.owner = nullptr;
  idx.names.clear();
}
const zenkit::VfsNode* g3dsFindVfsNode(std::string_view name) {
  auto& idx = g3dsVfsIndex();
  std::lock_guard<std::mutex> guard(idx.sync);
  const zenkit::Vfs& vfs = Resources::vdfsIndex();
  if(!idx.ready || idx.owner!=&vfs) {
    idx.owner = &vfs;
    idx.ready = true;
    idx.names.clear();
    std::vector<const zenkit::VfsNode*> stack;
    stack.push_back(&vfs.root());
    while(!stack.empty()) {
      const zenkit::VfsNode* node = stack.back();
      stack.pop_back();
      if(node->type()==zenkit::VfsNodeType::FILE) {
        idx.names.emplace(node->name(), node);
        continue;
      }
      for(const auto& ch : node->children()) {
        idx.names.emplace(ch.name(), &ch);
        if(ch.type()==zenkit::VfsNodeType::DIRECTORY)
          stack.push_back(&ch);
      }
    }
  }
  auto it = idx.names.find(name);
  return it==idx.names.end() ? nullptr : it->second;
}
} // namespace
]==])

g3ds_patch_og_file("${rgResources}"
    "G3DS_VFS_LOOKUP_WRAPPER"
    "} // namespace


static void emplaceTag"
    "} // namespace

// G3DS_VFS_LOOKUP_WRAPPER
const zenkit::VfsNode* Resources::findVfsNode(std::string_view name) {
  return g3dsFindVfsNode(name);
}


static void emplaceTag")

g3ds_patch_og_file("${OG_SRC}/common/resources.h"
    "G3DS_VFS_LOOKUP_DECL"
    "    static const zenkit::Vfs&        vdfsIndex();"
    "    static const zenkit::Vfs&        vdfsIndex();
    // G3DS_VFS_LOOKUP_DECL
    static const zenkit::VfsNode*    findVfsNode(std::string_view name);")

# The world and animation loaders also looked nodes up directly in the Vfs;
# with the speech archives mounted this was the largest cost of npcInitialise.
foreach(rgVfsSource "${OG_SRC}/common/world/world.cpp" "${OG_SRC}/common/graphics/mesh/animation.cpp")
    file(READ "${rgVfsSource}" rgVfsSourceText)
    string(REPLACE "Resources::vdfsIndex().find(" "Resources::findVfsNode(" rgVfsSourceText "${rgVfsSourceText}")
    file(WRITE "${rgVfsSource}" "${rgVfsSourceText}")
endforeach()

g3ds_patch_og_file("${rgResources}"
    "G3DS_VFS_INDEX_RESET_MOUNT"
    "void Resources::mountVdfs(const std::vector<std::u16string>& vdfs) {
  std::vector<Archive> archives;"
    "void Resources::mountVdfs(const std::vector<std::u16string>& vdfs) {
  g3dsVfsIndexReset();
  std::vector<Archive> archives;")

g3ds_patch_og_file("${rgResources}"
    "G3DS_VFS_INDEX_RESET_MOUNTWORK"
    "void Resources::mountWork(const std::filesystem::path& path) {
  inst->gothicAssets.mkdir(\"/_work\");"
    "void Resources::mountWork(const std::filesystem::path& path) {
  g3dsVfsIndexReset();
  inst->gothicAssets.mkdir(\"/_work\");")

g3ds_patch_og_file("${rgResources}"
    "G3DS_VFS_INDEX_RESET_UNLOAD"
    "void Resources::unloadAll() {
  device().waitIdle();"
    "void Resources::unloadAll() {
  g3dsVfsIndexReset();
  device().waitIdle();")
configure_file("${CMAKE_SOURCE_DIR}/platform/rg52/workers.h" "${OG_SRC}/common/utils/workers.h" COPYONLY)
file(WRITE "${OG_SRC}/common/utils/workers.cpp" "#include \"workers.h\"\n")
