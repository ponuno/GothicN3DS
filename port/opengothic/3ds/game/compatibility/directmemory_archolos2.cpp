#include "directmemory.h"

#include <Tempest/Log>

#include <algorithm>
#include <cctype>
#include <exception>

#include "gothic.h"
#include "hookaddresses.h"
#include "logbudget.h"
#include "ui/credits.h"
#include "ui/documentmenu.h"
#include "graphics/visualfx.h"
#include "world/objects/item.h"
#include "world/objects/npc.h"
#include "world/world.h"

using namespace Tempest;
using namespace Compatibility;

// The hooks and the calls of the engine that came with the scripts of Archolos 2.0. Every one does here what it does in Gothic2.exe.

namespace {
// oCInformationManager, a static object of the engine
constexpr uint32_t OCINFORMATIONMANAGER      = 0xAAC458;
constexpr uint32_t OCINFORMATIONMANAGER_SIZE = 0x60;
// zCViewDialogChoice: the array of its texts, the scripts look at it by this offset
constexpr uint32_t DLGCHOICE_LINES           = 172;
constexpr int32_t  CINFO_MGR_MODE_INFO       = 1;
constexpr int32_t  CINFO_MGR_MODE_CHOICE     = 2;
}

void DirectMemory::setupArcholos2Functions() {
  auto npcAt = [this](ptr32_t p) -> Npc* {
    auto  inst = handles.instanceAt(p);
    auto* n    = dynamic_cast<zenkit::INpc*>(inst.get());
    return (n!=nullptr && n->user_ptr!=nullptr) ? reinterpret_cast<Npc*>(n->user_ptr) : nullptr;
    };

  // oCNpc::RemoveEffect(name): the effect that Wld_PlayEffect has put on this character, the others keep theirs
  const ptr32_t OCNPC__REMOVEEFFECT = 0x7597D0;
  cpu.register_thiscall(OCNPC__REMOVEEFFECT,[npcAt](ptr32_t self, std::string name) {
    auto* npc = npcAt(self);
    if(npc==nullptr || name.empty())
      return;
    if(const VisualFx* vfx = Gothic::inst().loadVisualFx(name))
      npc->stopEffect(*vfx);
    });

  // oCNpc::AddEffect(name, target): the fire on a burning man, the weakness, the time that a spell slows, the lights of the magic path
  const ptr32_t OCNPC__ADDEFFECT = 0x759530;
  cpu.register_thiscall(OCNPC__ADDEFFECT,[npcAt](ptr32_t self, std::string name, ptr32_t target) {
    auto* npc = npcAt(self);
    if(npc==nullptr || name.empty())
      return;
    const VisualFx* vfx = Gothic::inst().loadVisualFx(name);
    if(vfx==nullptr) {
      Log::e("DMA: oCNpc::AddEffect: no effect \"",name,"\"");
      return;
      }
    auto* to = npcAt(target);
    npc->startEffect(to!=nullptr ? *to : *npc,*vfx);
    });

  // oCNpc::DropUnconscious(azimuth, attacker): the fire and the other magic of 2.0 knock a man out instead of killing him
  const ptr32_t OCNPC__DROPUNCONSCIOUS = 0x735EB0;
  cpu.register_thiscall(OCNPC__DROPUNCONSCIOUS,[npcAt](ptr32_t self, int32_t /*azimuth, a float*/, ptr32_t attacker) {
    if(auto* npc = npcAt(self))
      npc->dropUnconscious(npcAt(attacker));
    });

  // the turn of a character follows the speed of his time, see Npc::turnSpeed
  if(auto* sym = vm.find_symbol_by_name("NPC_SETTURNSPEEDMODIFIER"); sym!=nullptr && sym->type()==zenkit::DaedalusDataType::FUNCTION) {
    turnFollowsTime = true;
    vm.override_function("NPC_SETTURNSPEEDMODIFIER",[](std::shared_ptr<zenkit::INpc> /*npc*/, int32_t /*modifier, a float*/) {});
    }

  // the scripts look through oCNpc.activeOverlays (the texts of a character that stand in no memory here): the crossbows with more bolts
  // and the drink of speed asked for them in a loop that never ended
  auto has = [this](std::string_view name) {
    auto* f = vm.find_symbol_by_name(name);
    return f!=nullptr && f->type()==zenkit::DaedalusDataType::FUNCTION;
    };
  if(has("OCNPC_HASOVERLAY"))
    vm.override_function("OCNPC_HASOVERLAY",[](std::shared_ptr<zenkit::INpc> inst, std::string_view mds) -> int {
      auto* npc = inst!=nullptr ? reinterpret_cast<Npc*>(inst->user_ptr) : nullptr;
      return npc!=nullptr && npc->hasOverlay(mds) ? 1 : 0;
      });
  // BUFF_SPEED_TICK: the running of the drink of speed lies over the walk with a weapon that came later, also with a torch
  if(has("BUFF_SPEED_TICK") && has("BUFF_GETNPC"))
    vm.override_function("BUFF_SPEED_TICK",[this,npcAt](int32_t buff) {
      auto* npc = npcAt(ptr32_t(vm.call_function<int>("BUFF_GETNPC",buff)));
      if(npc==nullptr)
        return;
      auto isOverlay = [](std::string_view file, std::string_view name) {
        file = file.substr(0,file.find('.'));
        return file.size()==name.size() && std::equal(file.begin(),file.end(),name.begin(),[](char l, char r) {
          return std::toupper(static_cast<unsigned char>(l))==std::toupper(static_cast<unsigned char>(r));
          });
        };
      auto last = [npc,isOverlay](std::initializer_list<std::string_view> names) {
        const auto all = npc->overlayNames();
        for(size_t i=all.size(); i>0; --i)
          for(auto& n:names)
            if(isOverlay(all[i-1],n))
              return int(i-1);
        return -1;
        };
      auto raise = [npc](std::string_view name) {
        npc->delOverlay(name);
        npc->addOverlay(name,0);
        };
      const int sprint = last({"HUMANS_SPRINT"});
      const int fight  = last({"HUMANS_CBOWT2","HUMANS_BOWT2","HUMANS_CBOWT1","HUMANS_BOWT1","HUMANS_SPEAR",
                               "HUMANS_2HST2","HUMANS_2HST1","HUMANS_1HST2","HUMANS_1HST1"});
      if(sprint>=0 && fight>sprint)
        raise("HUMANS_SPRINT.MDS");
      const int torchRun = last({"HUMANS_TORCH_SPRINT"});
      if(last({"HUMANS_TORCH"})>=0) {
        if(torchRun<0 || size_t(torchRun)+1!=npc->overlayNames().size())
          raise("HUMANS_TORCH_SPRINT.MDS");
        }
      else if(torchRun>=0)
        npc->delOverlay("HUMANS_TORCH_SPRINT.MDS");
      });
  // the books of the temple (MG103) take the mana while they are open and close when there is none
  if(has("ISDOCUMENTSHOWNONSCREEN"))
    vm.override_function("ISDOCUMENTSHOWNONSCREEN",[]() -> int { return DocumentMenu::isShown() ? 1 : 0; });
  if(has("FORCEEXITDOCUMENT"))
    vm.override_function("FORCEEXITDOCUMENT",[]() { DocumentMenu::requestClose(); });

  // the snow over the island of the second circle (MG102): a vob with particles that goes with the hero
  if(has("SNOW_START") && has("SNOW_LOOP") && has("SNOW_STOP") && has("FF_APPLYONCE") && has("FF_REMOVE")) {
    static constexpr std::string_view snow = "MG102_SNOW_PARTICLE";
    const int32_t loop = int32_t(vm.find_symbol_by_name("SNOW_LOOP")->index());
    auto follow = []() {
      auto* pl = Gothic::inst().player();
      if(pl==nullptr)
        return;
      pl->world().setVobVisual(snow,true,false);
      pl->world().setVobPosition(snow,pl->position());
      };
    vm.override_function("SNOW_START",[this,loop,follow]() {
      follow();
      vm.call_function("FF_APPLYONCE",loop);
      });
    vm.override_function("SNOW_LOOP",[follow]() { follow(); });
    vm.override_function("SNOW_STOP",[this,loop]() {
      gameScript.world().setVobVisual(snow,false,false);
      vm.call_function("FF_REMOVE",loop);
      });
    }

  // the ledger in the house of the player: what he earned and spent in a trade. The script waits for the end of the trade by
  // oCNpc.trader, which is not known here, so it counted the gold when the trade began
  if(has("TRADE_HERO_COUNTALLGOLD") && has("FF_REMOVE")) {
    auto* self  = vm.find_symbol_by_name("TRADE_HERO_COUNTALLGOLD");
    auto* gold  = vm.find_symbol_by_name("ITMI_GOLD");
    auto* had   = vm.find_symbol_by_name("TRADE_CURRENTHEROGOLD");
    auto* plus  = vm.find_symbol_by_name("TRADE_PLUS_COUNTALLGOLD");
    auto* minus = vm.find_symbol_by_name("TRADE_MINUS_COUNTALLGOLD");
    if(gold!=nullptr && had!=nullptr && plus!=nullptr && minus!=nullptr)
      vm.override_function("TRADE_HERO_COUNTALLGOLD",[this,self,gold,had,plus,minus]() {
        if(tradeOpen)
          return;
        vm.call_function("FF_REMOVE",int32_t(self->index()));
        auto* pl = Gothic::inst().player();
        if(pl==nullptr)
          return;
        const int32_t now  = int32_t(pl->itemCount(gold->index()));
        const int32_t diff = now-had->get_int();
        // the spent gold is counted below zero, as the script does it
        auto* sum = diff>0 ? plus : minus;
        sum->set_int(sum->get_int()+diff);
        had->set_int(now);
        });
    }
  // FixAimAnims gives the animations of the aim to the new overlays (oCAniCtrl_Human::SetFightAnis): here every animation is looked for
  // by its name when it starts, with the overlays of that moment
  if(has("FIXAIMANIMS"))
    vm.override_function("FIXAIMANIMS",[](std::shared_ptr<zenkit::INpc>) {});

  // zCActiveSnd::RemoveSoundByVobSlot(vob, slot): the sounds that this character makes now
  const ptr32_t ZCACTIVESND__REMOVESOUNDBYVOBSLOT = 0x4F7440;
  cpu.register_cdecl(ZCACTIVESND__REMOVESOUNDBYVOBSLOT,[this,npcAt](ptr32_t vob, int32_t /*slot*/) {
    if(auto* npc = npcAt(vob))
      gameScript.world().sound()->stopSoundsAt(npc->centerPosition(),100.f);
    });

  // oCNpc::DropAllInHand: only the hook of oCNpc::DoDie calls it, the game drops the weapon itself after the hook, see eventNpcDie
  const ptr32_t OCNPC__DROPALLINHAND = 0x7375E0;
  cpu.register_thiscall(OCNPC__DROPALLINHAND,[npcAt](ptr32_t self) {
    if(auto* npc = npcAt(self))
      npc->dropWeapon();
    });

  try {
    mem32.alloc(OCINFORMATIONMANAGER,OCINFORMATIONMANAGER_SIZE,"oCInformationManager");
    infoManager = OCINFORMATIONMANAGER;
    }
  catch(const std::exception&) {
    Log::e("DMA: oCInformationManager cannot be mapped (its address is in use)");
    }

  // B_FuckItemFlags/B_UnfuckItemFlags: the scripts walk the list of the inventory (zCListSort) and set or clear the flag of an armor, an
  // item with it stays on a dead body (the companions, the characters that the story needs). The inventory here is not such a list.
  auto itemFlags = [this](std::string_view fn, bool set) {
    auto* sym = vm.find_symbol_by_name(fn);
    if(sym==nullptr || sym->type()!=zenkit::DaedalusDataType::FUNCTION)
      return;
    vm.override_function(fn,[set](std::shared_ptr<zenkit::INpc> ref) {
      if(ref==nullptr || ref->user_ptr==nullptr)
        return;
      for(auto it = reinterpret_cast<Npc*>(ref->user_ptr)->inventory().iterator(Inventory::T_Inventory); it.isValid(); ++it) {
        auto& itm = *it->handlePtr();
        if(set)
          itm.flags = zenkit::ItemFlag(int32_t(itm.flags) | int32_t(ITM_CAT_ARMOR));
        else if(int32_t(itm.main_flag)!=int32_t(ITM_CAT_ARMOR))
          itm.flags = zenkit::ItemFlag(int32_t(itm.flags) & ~int32_t(ITM_CAT_ARMOR));
        }
      });
    };
  itemFlags("B_FUCKITEMFLAGS",  true);
  itemFlags("B_UNFUCKITEMFLAGS",false);

  setupLogSections();
  }

/// oCNpc::DoDie: who the story needs (C_ISUNLOOTABLE) keeps his weapon and gives no loot, the hook of the others drops what is in the hands.
/// Returns true when the weapon stays (or has fallen already)
bool DirectMemory::eventNpcDie(Npc& npc) {
  if(!hasHook(HookAdr::DoDie))
    return false;
  HookRegs r;
  r.esi = ptrOf(npc);
  inDropUnconscious = true;   // the weapon that the hook takes from the hand goes back to the belt
  keepHandWeapons   = false;
  fireHook(HookAdr::DoDie,r);
  inDropUnconscious = false;
  keepHandWeapons   = false;
  return true;
  }

/// oCNpc::OpenDeadNpc: the hook puts the player in the place of the body that must not be searched
bool DirectMemory::eventOpenDeadNpc(Npc& body) {
  if(!hasHook(HookAdr::OpenDeadNpc))
    return true;
  HookRegs r;
  const auto ptr = ptrOf(body);
  r.eax = ptr;
  fireHook(HookAdr::OpenDeadNpc,r);
  return r.eax==ptr;
  }

/// The description of an item by its function (C_ITEM.MAGIC is the function, OCITEM__INITBYSCRIPT_HOOK, OCITEM__GETDESCRIPTION_HOOK):
/// the damage with the bonuses, the set that it belongs to
void DirectMemory::eventItemDescription(const std::shared_ptr<zenkit::IItem>& item, bool created) {
  const uint32_t adr = created ? HookAdr::ItemInitByScript : HookAdr::ItemGetDescription;
  if(item==nullptr || item->magic<=0 || !hasHook(adr))
    return;
  auto* fn = vm.find_symbol_by_index(uint32_t(item->magic));
  if(fn==nullptr || fn->type()!=zenkit::DaedalusDataType::FUNCTION)
    return;
  auto*      sItem = vm.global_item();
  const auto prev  = sItem->get_instance();
  sItem->set_instance(item);
  try {
    vm.call_function<void>(fn);
    }
  catch(const std::exception& e) {
    if(logBudget("item-description"))
      Log::e("DMA: ",fn->name()," has failed: ",e.what());
    }
  sItem->set_instance(prev);
  }

/// oCItem::GetStateEffectFunc: an item is used, the scripts note that the document has been read
void DirectMemory::eventItemUse(Item& item) {
  if(!hasHook(HookAdr::ItemStateFunc))
    return;
  HookRegs r;
  r.ecx = ptrOf(item);
  fireHook(HookAdr::ItemStateFunc,r);
  }

/// OCITEM__RENDERITEM_HOOK: a document of the inventory that has not been read yet has a label in its corner
bool DirectMemory::isUnreadDocument(const Item& item) {
  if(!hasHook(HookAdr::ItemRender))
    return false;
  constexpr int32_t ITEM_KAT_DOCS = 64;
  auto& h = item.handle();
  if(h.main_flag!=ITEM_KAT_DOCS || h.nutrition<=0)
    return false;
  auto* enabled = vm.find_symbol_by_name("UNREADDOCUMENTSLABELENABLED");
  auto* states  = vm.find_symbol_by_name("DOCUMENTSREADSTATES");
  if(enabled==nullptr || states==nullptr || enabled->type()!=zenkit::DaedalusDataType::INT ||
     states->type()!=zenkit::DaedalusDataType::INT || enabled->get_int()==0)
    return false;
  return uint32_t(h.nutrition)<states->count() && states->get_int(uint16_t(h.nutrition))==0;
  }

/// oCMobLockable::PickLock: a wrong turn breaks the lock pick when rand()%limit is not below the dexterity, the scripts set the limit
int DirectMemory::lockPickBreakLimit(int limit) {
  if(!hasHook(HookAdr::PickLockBreak))
    return limit;
  HookRegs r;
  r.ecx = uint32_t(limit);
  fireHook(HookAdr::PickLockBreak,r);
  return std::max(int(r.ecx),1);
  }

/// oCAIArrow::ReportCollisionToAI: the arrows of the player do not hurt the companions, nobody hurts who must not be hit
bool DirectMemory::eventArrowHit(Npc& target, Npc& offender) {
  if(!hasHook(HookAdr::ArrowCollision))
    return true;
  const ptr32_t ai = mem32.alloc(128,"oCAIArrow");
  if(ai==0)
    return true;
  mem32.writeInt(ai+92,int32_t(ptrOf(offender)));
  HookRegs r;
  r.ebp = ai;
  r.args.assign(8,0);
  r.args[5] = 100;                      // [esp+24]: the chance to hit
  r.args[6] = int32_t(ptrOf(target));   // [esp+28]
  fireHook(HookAdr::ArrowCollision,r);
  mem32.free(ai);
  return r.args[5]!=0;
  }

/// oCNpc::DoShootArrow: the crossbows that shoot more bolts without loading (C_ITEM.RANGE counts them)
void DirectMemory::eventShootArrow(Npc& npc) {
  if(!hasHook(HookAdr::ShootArrow))
    return;
  HookRegs r;
  r.ecx = ptrOf(npc);
  fireHook(HookAdr::ShootArrow,r);
  }

/// CGameManager::MenuEnabled(int& save): the scripts lock the menu or the saving in the scenes and for a dead hero
bool DirectMemory::menuEnabled(bool& save) {
  save = true;
  if(!hasHook(HookAdr::MenuEnabled))
    return true;
  const ptr32_t ptr = mem32.alloc(4,"CGameManager::MenuEnabled");
  if(ptr==0)
    return true;
  mem32.writeInt(ptr,1);
  HookRegs r;
  r.eax = 1;
  r.edx = ptr;
  fireHook(HookAdr::MenuEnabled,r);
  save = mem32.readInt(ptr)!=0;
  mem32.free(ptr);
  return r.eax!=0;
  }

/// PLAYERSTATUSCONDITION_HOOK: the life of the player is drawn also when his status is hidden (SetAlwaysShowHPBar)
bool DirectMemory::alwaysShowHpBar() {
  if(!hasHook(HookAdr::PlayerStatusCondition))
    return false;
  auto* s = vm.find_symbol_by_name("ALWAYSSHOWHPBAR");
  return s!=nullptr && s->type()==zenkit::DaedalusDataType::INT && s->get_int()!=0;
  }

/// OVERHEALOVERLAY: the scripts lay a view over the end of the life bar of the original interface, ours has another place
int32_t DirectMemory::overheal() const {
  auto* show  = vm.find_symbol_by_name("OVERHEALOVERLAY_SHOW");
  auto* count = vm.find_symbol_by_name("OVERHEALSPELL_COUNT");
  if(show==nullptr || count==nullptr || show->type()!=zenkit::DaedalusDataType::INT || count->type()!=zenkit::DaedalusDataType::INT)
    return 0;
  return show->get_int()!=0 ? std::max(0,count->get_int()) : 0;
  }

void DirectMemory::eventTradeBegin() {
  tradeOpen = true;
  HookRegs r;
  fireHook(HookAdr::TradeBegin,r);
  }

void DirectMemory::eventGodMode() {
  HookRegs r;
  fireHook(HookAdr::GodMode,r);
  }

int32_t DirectMemory::memberOffset(std::string_view name) {
  auto* s = vm.find_symbol_by_name(name);
  return s!=nullptr && s->is_member() ? int32_t(s->offset_as_member()) : -1;
  }

void DirectMemory::writeMember(ptr32_t object, std::string_view name, int32_t value) {
  const auto off = memberOffset(name);
  if(object!=0 && off>=0)
    mem32.writeInt(object+ptr32_t(off),value);
  }

void DirectMemory::freeDialogView() {
  for(auto i:dlgTexts)
    if(auto* s = mem32.deref<zString>(i); s!=nullptr && s->ptr!=0)
      mem32.free(s->ptr);
  for(auto i:dlgMemory)
    mem32.free(i);
  dlgTexts.clear();
  dlgMemory.clear();
  dlgView = 0;
  dlgKey.clear();
  }

/// The dialog window of the engine as the scripts see it: oCInformationManager with the character, the info, its list of choices
/// (oCInfoChoice) and the view of the choices (zCViewDialogChoice). oCInformationManager::Update is hooked by the talks that show
/// something for the line under the cursor: the barber Figaro (the hair and the beard), the building of the house, tic-tac-toe, the
/// statues of Volfzack.
void DirectMemory::eventDialogUpdate(Npc* npc, Npc* player, const std::vector<GameScript::DlgChoice>& choices, bool active, int selection) {
  if(infoManager==0)
    return;
  if(npc==nullptr || player==nullptr) {
    if(dlgOpen) {
      freeDialogView();
      for(uint32_t i=0; i<OCINFORMATIONMANAGER_SIZE; i+=4)
        mem32.writeInt(infoManager+i,0);
      dlgOpen = false;
      }
    return;
    }
  if(!dlgOpen) {
    // ZS_TALK_LOOP of 2.0 ends the talk only after it has seen the character of oCInformationManager once. The original runs the loop
    // when the dialog opens, before its first line; here the lines are in the queue already and a talk without a choice was over
    // before the first loop: it waited for ever, the player could not move (Jorn on the beach)
    if(auto* seen = vm.find_symbol_by_name("ZSTALKBUGFIX2"); seen!=nullptr && seen->type()==zenkit::DaedalusDataType::INT && !seen->is_const())
      seen->set_int(1);
    }
  dlgOpen = true;

  std::string key = active ? "+" : "-";
  bool        sub = false;
  for(auto& i:choices) {
    key += i.title;
    key += '\n';
    sub |= i.isSubChoice;
    }
  if(dlgView==0 || key!=dlgKey) {
    freeDialogView();
    dlgKey = std::move(key);

    auto make = [this](uint32_t size, const char* what) {
      const ptr32_t p = mem32.alloc(size,what);
      if(p!=0)
        dlgMemory.push_back(p);
      return p;
      };
    const ptr32_t info  = make(160,"oCInfo");
    const ptr32_t lines = make(uint32_t(choices.size()+1)*4,"the texts of zCViewDialogChoice");
    dlgView             = make(300,"zCViewDialogChoice");
    if(info==0 || lines==0 || dlgView==0) {
      freeDialogView();
      return;
      }

    ptr32_t       prev    = 0;
    const int32_t textOff = std::max(memberOffset("OCINFOCHOICE.TEXT"),0);
    if(sub) {
      for(auto& i:choices) {
        const ptr32_t choice = make(uint32_t(textOff)+uint32_t(sizeof(zString))+8,"oCInfoChoice");
        const ptr32_t node   = make(sizeof(zCList),"zCList");
        if(choice==0 || node==0)
          break;
        if(auto* s = mem32.deref<zString>(choice+ptr32_t(textOff))) {
          memAssignString(*s,i.title);
          dlgTexts.push_back(choice+ptr32_t(textOff));
          }
        writeMember(choice,"OCINFOCHOICE.FUNCTION",int32_t(i.scriptFn));
        if(auto* n = mem32.deref<zCList>(node))
          n->data = choice;
        if(prev==0)
          writeMember(info,"OCINFO.LISTCHOICES_NEXT",int32_t(node));
        else if(auto* p = mem32.deref<zCList>(prev))
          p->next = node;
        prev = node;
        }
      }
    if(!choices.empty() && choices.front().handle!=nullptr)
      writeMember(info,"OCINFO.NR",choices.front().handle->nr);

    mem32.writeInt(dlgView+DLGCHOICE_LINES,int32_t(lines));
    writeMember(dlgView,"ZCVIEWDIALOGCHOICE.CHOICES",    int32_t(choices.size()));
    writeMember(dlgView,"ZCVIEWDIALOGCHOICE.ISACTIVATED",active && !choices.empty() ? 1 : 0);

    writeMember(infoManager,"OCINFORMATIONMANAGER.PLAYER",   int32_t(ptrOf(*player)));
    writeMember(infoManager,"OCINFORMATIONMANAGER.INFO",     int32_t(info));
    writeMember(infoManager,"OCINFORMATIONMANAGER.DLGCHOICE",int32_t(dlgView));
    writeMember(infoManager,"OCINFORMATIONMANAGER.MODE",     sub ? CINFO_MGR_MODE_CHOICE : CINFO_MGR_MODE_INFO);

    HookRegs r;
    fireHook(HookAdr::DialogChoicesReset,r);   // zCViewDialogChoice::RemoveAllChoices: the last line of the previous list is forgotten
    }
  writeMember(infoManager,"OCINFORMATIONMANAGER.NPC",int32_t(ptrOf(*npc)));
  writeMember(dlgView,"ZCVIEWDIALOGCHOICE.CHOICESELECTED",selection);
  if(!active || choices.empty())
    return;

  auto it = hooks.find(HookAdr::InfoManagerUpdate);
  if(it==hooks.end())
    return;
  auto*      sSelf  = vm.global_self();
  auto*      sOther = vm.global_other();
  auto*      sItem  = vm.global_item();
  const auto pSelf  = sSelf->get_instance(), pOther = sOther->get_instance(), pItem = sItem->get_instance();
  const auto funcs  = it->second;
  for(auto id:funcs) {
    auto* fn = vm.find_symbol_by_index(id);
    // CRAFTINGVIEW_UPDATE is answered by eventDialogChoice, OCINFORMATIONMANAGER__UPDATE_HOOK by the window for the typed answer
    if(fn==nullptr || !fn->name().ends_with("_INFOMANAGER_UPDATE_HOOK"))
      continue;
    try {
      vm.call_function(fn);
      }
    catch(const std::exception& e) {
      if(logBudget("infomanager-update"))
        Log::e("DMA: ",fn->name()," has failed: ",e.what());
      }
    }
  sSelf ->set_instance(pSelf);
  sOther->set_instance(pOther);
  sItem ->set_instance(pItem);
  }

/// The sections "Bestiary" and "Wanted posters" of the log. The scripts fill the items of the menu of the engine (zCMenuItemList, the texts
/// and the pictures of the page) in the hooks of oCMenu_Log. The same functions of the scripts are asked here for the list and for every
/// page, what they write comes to logList and logItems, and GameMenu shows it.
void DirectMemory::setupLogSections() {
  auto safe = [this](std::string_view fn, size_t args, auto&& f) {
    auto* s = vm.find_symbol_by_name(fn);
    if(s!=nullptr && s->type()==zenkit::DaedalusDataType::FUNCTION && s->count()==args)
      vm.override_function(fn,f);
    };
  safe("ZCMENUITEMLIST__DELETECONTENT",1,[this](std::string_view /*list*/) {
    logList.clear();
    });
  safe("ZCMENUITEMLIST__INSERTEND",4,[this](std::string_view title, std::string_view content, std::string_view /*list*/, std::string_view /*viewer*/) {
    GameScript::LogCard c;
    c.title = title;
    c.text  = content;
    logList.push_back(std::move(c));
    });
  safe("ZCMENUITEMTEXT_SETTEXT",2,[this](std::string_view name, std::string_view text) {
    logItems[std::string(name)] = text;
    });
  safe("ZCMENUITEM_INSERTBACK",2,[this](std::string_view name, std::string_view texture) {
    logItems[std::string(name)] = texture;
    });
  // StartMenus(menu): the end of the story opens the authors of both editions, one after another
  safe("STARTMENUS",1,[](std::string_view menu) {
    std::string file;
    if(auto vm = Gothic::inst().createPhoenixVm("MENU.DAT",ScriptLang(Gothic::settingsGetI("GAME","language"))))
      file = Credits::fileOfMenu(*vm,menu);
    if(!file.empty())
      Gothic::inst().onVideo(file); else
      Log::e("DMA: StartMenus: \"",menu,"\" is not a menu with the authors of the game");
    });
  // a page is always opened at its first line
  safe("ZCMENUITEMTEXT_SETTOPLINE",2,[](std::string_view, int32_t) {});
  }

GameScript::LogSection DirectMemory::logSection(bool bounties) {
  const std::string pref = bounties ? "BOUNTYLOG" : "BESTIARY";
  GameScript::LogSection ret;

  auto* unlocked = vm.find_symbol_by_name(pref+"UNLOCKED");
  auto* selected = vm.find_symbol_by_name(pref+"_SELECTEDITEMID");
  auto* topics   = vm.find_symbol_by_name(pref+"_SETTOPICS");
  auto* page     = vm.find_symbol_by_name(pref+"_UPDATESELECTEDITEM");
  if(unlocked==nullptr || selected==nullptr || topics==nullptr || page==nullptr ||
     unlocked->type()!=zenkit::DaedalusDataType::INT || selected->type()!=zenkit::DaedalusDataType::INT)
    return ret;
  ret.exists   = true;
  ret.unlocked = unlocked->get_int()!=0;
  if(!ret.unlocked)
    return ret;

  const std::string viewer = "MENU_ITEM_"+pref+"_CONTENT_VIEWER";
  try {
    logList.clear();
    vm.call_function<void>(topics);
    ret.cards = std::move(logList);
    logList.clear();
    for(size_t i=0; i<ret.cards.size(); ++i) {
      auto& c = ret.cards[i];
      logItems.clear();
      selected->set_int(int32_t(i));
      vm.call_function<void>(page);
      if(auto it = logItems.find(viewer); it!=logItems.end())
        c.text = it->second;
      c.details = logItems[viewer+"_DETAILS"];
      c.image   = logItems[viewer+"_IMAGE"];
      c.back    = logItems[viewer+"_BACK"];
      }
    selected->set_int(0);
    logItems.clear();
    }
  catch(const std::exception& e) {
    if(logBudget("log-section"))
      Log::e("DMA: the section of the log ",pref," has failed: ",e.what());
    }

  if(bounties) {
    // ZCMENUITEMLIST__DRAWFRONT_HOOK: the number of the finished ones
    auto* text  = vm.find_symbol_by_name("PRINT_KMCOMPLETEDBOUNTIES");
    auto* count = vm.find_symbol_by_name("BOUNTYLOGCOMPLETEDCOUNT");
    if(text!=nullptr && count!=nullptr && text->type()==zenkit::DaedalusDataType::STRING && count->type()==zenkit::DaedalusDataType::INT)
      ret.info = text->get_string()+std::to_string(count->get_int());
    }
  return ret;
  }
