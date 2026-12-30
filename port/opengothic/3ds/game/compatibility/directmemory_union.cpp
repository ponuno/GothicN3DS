#include "directmemory.h"

#include <Tempest/Log>

#include <exception>

#include "commandline.h"
#include "logbudget.h"
#include "gothic.h"
#include "og_archolos.h"
#include "world/objects/npc.h"
#include "world/world.h"

using namespace Tempest;
using namespace Compatibility;

// Archolos 2.0 (Mod of the Decade) has moved a part of its LeGo hooks into the engine: System/Patches/zArcholos.patch, that Union
// applies to Gothic2.exe, calls functions of the scripts by their names. OpenGothic does not run the patches of Union, the places
// of the game that have the same meaning call these functions here. Without them the managers of the quests do not run at all.

void DirectMemory::setupUnionCallbacks() {
  // Archolos 2.0 is detected from its scripts; the original Android build
  // stored the result in CommandLine, the RG52 port does not use -archolos2.
  const auto profile = g3::og::detectContentProfile(vm, Gothic::inst().version().game);
  if(profile != g3::og::ContentProfile::Archolos2)
    return;
  auto fn = [this](std::string_view name) -> zenkit::DaedalusSymbol* {
    auto* s = vm.find_symbol_by_name(name);
    if(s==nullptr || s->type()!=zenkit::DaedalusDataType::FUNCTION) {
      Log::e("DMA: the scripts have no ",name,", the engine patch of Archolos 2.0 calls it");
      return nullptr;
      }
    return s;
    };
  unionCalls.perFrame         = fn("KM_PERFRAME");
  unionCalls.worldName        = fn("GETWORLDNAME");
  unionCalls.keyEvent         = fn("GAME_KEYEVENT");
  unionCalls.canOpenInventory = fn("C_CANOPENINVENTORY");
  unionCalls.canShowManaBar   = fn("C_CANSHOWMANABAR");
  unionCalls.canProgressTime  = fn("C_CANPROGRESSTIME");
  unionCalls.canFocusNpc      = fn("C_CANFOCUSNPC");
  unionCalls.showFocusBar     = fn("C_SHOWFOCUSBAR");
  unionCalls.forceUntransform = fn("C_FORCEUNTRANSFORM");
  unionCalls.canUntransform   = fn("C_CANUNTRANSFORM");
  unionCalls.canParadeBlock   = fn("C_CANPARADEBLOCK");
  unionCalls.canParadeJump    = fn("C_CANPARADEJUMP");
  unionCalls.active           = true;

  // INIT_MOD stops the mod with an error when the patches are not there
  if(auto* applied = vm.find_symbol_by_name("ARCHOLOSPATCHESAPPLIED"); applied!=nullptr && applied->type()==zenkit::DaedalusDataType::INT)
    applied->set_int(1);
  Log::i("DMA: the callbacks of the engine patch of Archolos 2.0 are answered by the game");
  }

bool DirectMemory::unionCondition(zenkit::DaedalusSymbol* fn, bool fallback, Npc* self, Npc* other) {
  if(fn==nullptr)
    return fallback;
  auto* sSelf  = vm.global_self();
  auto* sOther = vm.global_other();
  const auto prevSelf  = sSelf ->get_instance();
  const auto prevOther = sOther->get_instance();
  if(self!=nullptr)
    sSelf->set_instance(self->handlePtr());
  if(other!=nullptr)
    sOther->set_instance(other->handlePtr());

  bool ret = fallback;
  try {
    ret = vm.call_function<int>(fn)!=0;
    }
  catch(const std::exception& e) {
    if(logBudget("union-callback"))
      Log::e("DMA: ",fn->name()," has failed: ",e.what());
    }
  sSelf ->set_instance(prevSelf);
  sOther->set_instance(prevOther);
  return ret;
  }

void DirectMemory::tickUnionCallbacks() {
  if(unionCalls.perFrame==nullptr || gameScript.world().player()==nullptr)
    return;
  try {
    vm.call_function<void>(unionCalls.perFrame);
    }
  catch(const std::exception& e) {
    if(logBudget("union-perframe"))
      Log::e("DMA: ",unionCalls.perFrame->name()," has failed: ",e.what());
    }
  }

bool DirectMemory::unionWorldName(std::string& name) {
  if(unionCalls.worldName==nullptr)
    return false;
  try {
    name = vm.call_function<std::string>(unionCalls.worldName);
    }
  catch(const std::exception& e) {
    if(logBudget("union-worldname"))
      Log::e("DMA: ",unionCalls.worldName->name()," has failed: ",e.what());
    return false;
    }
  return !name.empty();
  }

/// The key goes to the scripts (the torch, the summoned creatures, the acrobatics)
void DirectMemory::unionKeyEvent(int key) {
  if(unionCalls.keyEvent==nullptr)
    return;
  try {
    vm.call_function<void>(unionCalls.keyEvent,key);
    }
  catch(const std::exception& e) {
    if(logBudget("union-key"))
      Log::e("DMA: ",unionCalls.keyEvent->name()," has failed: ",e.what());
    }
  }

bool DirectMemory::canOpenInventory()                     { return unionCondition(unionCalls.canOpenInventory,true);         }
bool DirectMemory::canShowManaBar()                       { return unionCondition(unionCalls.canShowManaBar,false);          }
bool DirectMemory::canProgressTime()                      { return unionCondition(unionCalls.canProgressTime,true);          }
bool DirectMemory::forceUntransform()                     { return unionCondition(unionCalls.forceUntransform,false);        }
bool DirectMemory::canUntransform()                       { return unionCondition(unionCalls.canUntransform,true);           }
bool DirectMemory::canParadeBlock(Npc& npc, Npc& enemy)   { return unionCondition(unionCalls.canParadeBlock,true,&npc,&enemy); }
bool DirectMemory::canParadeJump(Npc& npc, Npc& enemy)    { return unionCondition(unionCalls.canParadeJump, true,&npc,&enemy); }

/// Can the player take the character into the focus: 1.x hides the companions (AIV_PARTYMEMBER) from a player with a weapon by
/// the hooks HIDEFOCUSFORPARTYMEMBERS, 2.0 asks C_CANFOCUSNPC
bool DirectMemory::canFocusNpc(Npc& npc, bool armed) {
  if(unionCalls.canFocusNpc!=nullptr)
    return unionCondition(unionCalls.canFocusNpc,true,&npc);
  constexpr size_t AIV_PARTYMEMBER = 15;
  return !armed || npc.handle().aivar[AIV_PARTYMEMBER]==0 || !hidesPartyFocus();
  }

bool DirectMemory::showFocusBar(Npc& npc) {
  if(unionCalls.showFocusBar!=nullptr)
    return unionCondition(unionCalls.showFocusBar,true,&npc);
  constexpr size_t AIV_PARTYMEMBER = 15;
  return npc.handle().aivar[AIV_PARTYMEMBER]==0 || !hidesPartyFocus();
  }
