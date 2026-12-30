#include "world/objects/npc.h"
#include "world/objects/item.h"
#include "world/objects/interactive.h"
#include "world/world.h"
#include "game/inventory.h"
#include "graphics/mdlvisual.h"
#include <algorithm>
#include <climits>

void Npc::dropUnconscious(Npc* attacker) {
  if(isDead() || isUnconscious())
    return;
  if(attacker!=nullptr) {
    lastHit = attacker;
    setOther(attacker);
    }
  onNoHealth(false,HS_Dead);
  }

void Npc::dropWeapon() {
  visual.dropWeapon(*this);
  }

void Npc::detachForScriptTeleport() {
  if(currentInteract!=nullptr && setInteraction(nullptr,true)) {
    displacedFromMob = true;
    setAnim(Anim::Idle);
    }
  clearGoTo();
  }

bool Npc::breakOffMob() {
  if(currentInteract==nullptr)
    return true;
  if(currentInteract->isLadder() || !setInteraction(nullptr,true))
    return false;
  visual.interrupt();
  visual.stopAnim(*this,"");
  setAnimRotate(0);
  setAnim(Anim::Idle);
  return true;
  }

std::vector<std::string> Npc::overlayNames() const {
  return {};
  }

int32_t Npc::diveTimeLimit() const {
  if(compatDiveLimit>=0)
    return compatDiveLimit;
  return int32_t(std::clamp<int64_t>(int64_t(owner.script().guildVal().dive_time[guild()])*1000,
                                    INT32_MIN,INT32_MAX));
  }

int32_t Npc::diveBreathLeft() const {
  if(compatDiveLimit>=0)
    return compatDiveRemaining;
  return int32_t(std::clamp<int64_t>(int64_t(diveTimeLimit())-breathUsed,INT32_MIN,INT32_MAX));
  }

void Npc::setDiveBreath(int32_t limit, int32_t remaining) {
  if(limit<0)
    return;
  compatDiveLimit = limit;
  compatDiveRemaining = remaining;
  }

bool Npc::takeItem(Item& item, bool animate) {
  if(!animate) {
    if(interactive()!=nullptr)
      return false;
    if(item.isTorchBurn() && (isUsingTorch() || weaponState()!=WeaponState::NoWeapon))
      return false;
    auto state = bodyStateMasked();
    if(state!=BS_STAND && state!=BS_SNEAK && state!=BS_SWIM && state!=BS_DIVE &&
       state!=BS_WALK && state!=BS_RUN && state!=BS_SPRINT)
      return false;
    std::unique_ptr<Item> ptr = owner.takeItem(item);
    if(ptr!=nullptr && ptr->isTorchBurn())
      return toggleTorch();
    if(ptr==nullptr)
      return false;
    Item* it = addItem(std::move(ptr));
    if(isPlayer() && it!=nullptr)
      owner.sendPassivePerc(*this,*this,*it,PERC_ASSESSTHEFT);
    return it!=nullptr;
    }
  return takeItem(item)!=nullptr;
  }

void Npc::equipItem(size_t item) {
  auto* it = invent.getItem(item);
  if(it==nullptr)
    return;
  if((uint32_t(it->itemFlag()) & uint32_t(ITM_TORCH))!=0) {
    setTorch(true);
    return;
    }
  invent.equip(item,*this,true);
  }

void Npc::equipBestWeapon(ItmFlags category) {
  if(category==ITM_CAT_NF)
    invent.equipBestMeleeWeapon(*this);
  else if(category==ITM_CAT_FF)
    invent.equipBestRangedWeapon(*this);
  }

Item* Npc::itemInSlot(std::string_view slot) {
  std::string name(slot);
  for(auto& c:name)
    c = char(std::toupper(static_cast<unsigned char>(c)));
  const auto mode = visual.fightMode();
  const bool meleeDrawn = mode==WeaponState::W1H || mode==WeaponState::W2H;
  const bool rangedDrawn = mode==WeaponState::Bow || mode==WeaponState::CBow;
  auto* melee = invent.currentMeleeWeapon();
  auto* ranged = invent.currentRangedWeapon();
  if(name=="ZS_RIGHTHAND") {
    if(meleeDrawn)
      return melee;
    if(mode==WeaponState::CBow)
      return ranged;
    } else if(name=="ZS_LEFTHAND") {
    if(mode==WeaponState::Bow)
      return ranged;
    } else if(name=="ZS_SWORD" || name=="ZS_LONGSWORD") {
    if(!meleeDrawn && melee!=nullptr && name==(melee->is2H() ? "ZS_LONGSWORD" : "ZS_SWORD"))
      return melee;
    } else if(name=="ZS_BOW" || name=="ZS_CROSSBOW") {
    if(!rangedDrawn && ranged!=nullptr && name==(ranged->isCrossbow() ? "ZS_CROSSBOW" : "ZS_BOW"))
      return ranged;
    } else if(name=="ZS_LEFTARM" || name=="ZS_SHIELD") {
    if(name==(mode==WeaponState::W1H ? "ZS_LEFTARM" : "ZS_SHIELD"))
      return invent.currentShield();
    }
  return nullptr;
  }

bool Npc::dropFromSlot(std::string_view slot) {
  auto* it = itemInSlot(slot);
  if(it==nullptr)
    return false;
  const size_t id = it->clsId();
  dropItem(id,1);
  return true;
  }

const std::shared_ptr<zenkit::IItem>& Npc::torchItem() const {
  return visual.torchItem();
  }

void Npc::setDecor(MeshObjects::Mesh&& itm, std::string_view slot) {
  visual.setDecor(std::move(itm),slot);
  }

bool Npc::clearDecor(std::string_view slot) {
  return visual.clearDecor(slot);
  }

void Npc::aiWaitTillEnd(Npc& other) {
  if(&other==this)
    return;
  }

std::vector<Npc::AnimLayer> Npc::animationLayers() const {
  return {};
  }

bool Npc::isSpellActive(int32_t spell) const {
  (void)spell;
  return false;
  }
