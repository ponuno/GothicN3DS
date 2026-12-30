#include "game/gamescript.h"
#include "game/compatibility/directmemory.h"

#include <Tempest/Log>

#include "game/inventory.h"
#include "game/serialize.h"
#include "world/objects/item.h"
#include "world/objects/npc.h"
#include "world/objects/interactive.h"

using namespace Tempest;

template <typename T>
struct ScopeVar final {
  ScopeVar(zenkit::DaedalusSymbol& sym, const std::shared_ptr<T>& h) : sym(sym) {
    const auto& cur = sym.getInstanceFast();
    if(cur.get()==h.get()) {
      if(cur==nullptr) {
        nullSame = true;
        return;
        }
      prev = cur.get();
      return;
      }
    prev = cur.get();
    if(h)
      sym.setInstanceFast(std::shared_ptr<zenkit::DaedalusInstance>(std::shared_ptr<zenkit::DaedalusInstance>(), h.get()));
    else
      sym.setInstanceFast(std::shared_ptr<zenkit::DaedalusInstance>());
    }
  ScopeVar(const ScopeVar&)=delete;
  ~ScopeVar() {
    if(nullSame) {
      if(sym.getInstanceFast()!=nullptr)
        sym.setInstanceFast(std::shared_ptr<zenkit::DaedalusInstance>());
      return;
      }
    if(prev != nullptr)
      sym.setInstanceFast(std::shared_ptr<zenkit::DaedalusInstance>(std::shared_ptr<zenkit::DaedalusInstance>(), prev));
    else
      sym.setInstanceFast(std::shared_ptr<zenkit::DaedalusInstance>());
    }
  zenkit::DaedalusInstance* prev = nullptr;
  zenkit::DaedalusSymbol& sym;
  bool nullSame = false;
};

std::string GameScript::dmaReport() {
  return dma==nullptr ? std::string() : dma->report();
  }

void GameScript::dmaChangeLevel(bool begin) {
  if(dma!=nullptr) {
    if(begin)
      dma->clearMobs();
    dma->eventChangeLevel(begin);
    }
  }

void GameScript::dmaSave(Serialize& fout) {
  if(dma!=nullptr)
    dma->eventSaveGame(fout);
  }

void GameScript::dmaBeforeSave() {
  if(dma!=nullptr)
    dma->eventBeforeSaveGame();
  }

auto GameScript::dmaSaveWorldName(std::string_view fallback) -> std::string {
  return dma==nullptr ? std::string(fallback) : dma->saveWorldName(fallback);
  }

auto GameScript::dmaLoadingTexture() -> std::string {
  return dma==nullptr ? std::string() : dma->loadingTexture();
  }

void GameScript::dmaLoad(Serialize& fin) {
  if(dma!=nullptr)
    dma->eventLoadGame(fin);
  }

void GameScript::dmaItemTaken(Npc& owner, Item& item) {
  if(dma!=nullptr)
    dma->eventItemTaken(owner,item);
  }

int GameScript::dmaChangeAttribute(Npc& npc, int attribute, int change) {
  return dma==nullptr ? change : dma->eventChangeAttribute(npc,attribute,change);
  }

void GameScript::dmaKey(int key) {
  if(dma!=nullptr)
    dma->eventKey(key);
  }

void GameScript::dmaMouse(int& dx, int& dy, int& wheel, bool left, bool mid, bool right) {
  if(dma!=nullptr)
    dma->eventMouse(dx,dy,wheel,left,mid,right);
  }

void GameScript::dmaKeyState(int key, bool down) {
  if(dma!=nullptr)
    dma->eventKeyState(key,down);
  }

void GameScript::dmaZoneMusic(std::string_view name) {
  if(dma!=nullptr)
    dma->eventZoneMusic(name);
  }

void GameScript::dmaMobCanOpen(Interactive& mob) {
  if(dma!=nullptr)
    dma->eventMobCanOpen(mob);
  }

void GameScript::dmaInventoryOpen(Npc& npc) {
  if(dma!=nullptr)
    dma->eventInventoryOpen(npc);
  }

void GameScript::dmaItemInfo(const Item& item) {
  if(dma!=nullptr)
    dma->eventItemInfo(item);
  }

void GameScript::dmaDialogChoice(const DlgChoice* choice, bool subChoice, int selection) {
  if(dma!=nullptr) {
    ScopeVar self(*vm.global_self(),vm.global_self()->get_instance());
    ScopeVar other(*vm.global_other(),vm.global_other()->get_instance());
    ScopeVar item(*vm.global_item(),vm.global_item()->get_instance());
    dma->eventDialogChoice(choice,subChoice,selection);
    }
  }

bool GameScript::dmaTakeInventoryClose() {
  return dma!=nullptr && dma->takeInventoryClose();
  }

bool GameScript::dmaInFinalBoards() const {
  return dma!=nullptr && dma->inFinalBoards();
  }

bool GameScript::dmaCanFocusNpc(Npc& npc, bool armed) {
  return dma==nullptr || dma->canFocusNpc(npc,armed);
  }

bool GameScript::dmaShowFocusBar(Npc& npc) {
  return dma==nullptr || dma->showFocusBar(npc);
  }

bool GameScript::dmaCanOpenInventory() {
  return dma==nullptr || dma->canOpenInventory();
  }

bool GameScript::dmaCanShowManaBar() {
  return dma!=nullptr && dma->canShowManaBar();
  }

bool GameScript::dmaCanProgressTime() {
  return dma==nullptr || dma->canProgressTime();
  }

bool GameScript::dmaForceUntransform() {
  return dma!=nullptr && dma->forceUntransform();
  }

bool GameScript::dmaCanUntransform() {
  return dma==nullptr || dma->canUntransform();
  }

bool GameScript::dmaNpcDie(Npc& npc) {
  return dma!=nullptr && dma->eventNpcDie(npc);
  }

bool GameScript::dmaCanOpenDead(Npc& body) {
  return dma==nullptr || dma->eventOpenDeadNpc(body);
  }

void GameScript::dmaItemDescription(const Item& item) {
  if(dma!=nullptr)
    dma->eventItemDescription(item.handlePtr(),false);
  }

void GameScript::dmaItemUse(Item& item) {
  if(dma!=nullptr)
    dma->eventItemUse(item);
  }

bool GameScript::dmaIsUnreadDocument(const Item& item) {
  return dma!=nullptr && dma->isUnreadDocument(item);
  }

int GameScript::dmaLockPickBreakLimit(int limit) {
  return dma==nullptr ? limit : dma->lockPickBreakLimit(limit);
  }

bool GameScript::dmaArrowHit(Npc& target, Npc& offender) {
  return dma==nullptr || dma->eventArrowHit(target,offender);
  }

void GameScript::dmaShootArrow(Npc& npc) {
  if(dma!=nullptr)
    dma->eventShootArrow(npc);
  }

void GameScript::dmaTradeBegin() {
  if(dma!=nullptr)
    dma->eventTradeBegin();
  }

void GameScript::dmaTradeEnd() {
  if(dma!=nullptr)
    dma->eventTradeEnd();
  }

GameScript::LogSection GameScript::dmaLogSection(bool bounties) {
  return dma==nullptr ? LogSection() : dma->logSection(bounties);
  }

void GameScript::dmaGodMode() {
  if(dma!=nullptr)
    dma->eventGodMode();
  }

void GameScript::dmaDialogUpdate(Npc* npc, Npc* player, const std::vector<DlgChoice>& choices, bool active, int selection) {
  if(dma!=nullptr)
    dma->eventDialogUpdate(npc,player,choices,active,selection);
  }

bool GameScript::dmaHasParadeRules() const {
  return dma!=nullptr && dma->hasUnionCallbacks();
  }

bool GameScript::dmaCanParadeBlock(Npc& npc, Npc& enemy) {
  return dma==nullptr || dma->canParadeBlock(npc,enemy);
  }

bool GameScript::dmaCanParadeJump(Npc& npc, Npc& enemy) {
  return dma==nullptr || dma->canParadeJump(npc,enemy);
  }

void GameScript::dmaSpellBegin(Npc& caster) {
  if(dma!=nullptr)
    dma->eventSpellBegin(caster);
  }

bool GameScript::dmaSpellKeepsItem(int spellId) {
  return dma!=nullptr && dma->spellKeepsItem(spellId);
  }

const std::vector<std::string>& GameScript::inventoryCategoryNames() {
  if(!invCategoryNamesInit) {
    invCategoryNamesInit = true;
    auto* sym = vm.find_symbol_by_name("TXT_INV_CAT");
    if(sym!=nullptr && sym->type()==zenkit::DaedalusDataType::STRING)
      for(uint32_t i=0; i<sym->count(); ++i)
        invCategoryNames.push_back(sym->get_string(uint16_t(i)));
    }
  return invCategoryNames;
  }

uint32_t GameScript::inventoryCategoryMask(int index) const {
  auto* groups = vm.find_symbol_by_name("INV_CAT_GROUPS");
  if(groups==nullptr || groups->type()!=zenkit::DaedalusDataType::INT || index<0 || uint32_t(index)>=groups->count())
    return 0;
  return uint32_t(groups->get_int(uint16_t(index)));
  }

int GameScript::inventoryScriptCategory() const {
  auto* category = vm.find_symbol_by_name("CATINV_ACTIVECATEGORY");
  return category!=nullptr && category->type()==zenkit::DaedalusDataType::INT ? category->get_int() : -1;
  }

void GameScript::setInventoryScriptCategory(int index) {
  auto* category = vm.find_symbol_by_name("CATINV_ACTIVECATEGORY");
  auto* groups = vm.find_symbol_by_name("INV_CAT_GROUPS");
  if(category==nullptr || groups==nullptr || groups->count()==0 ||
     category->type()!=zenkit::DaedalusDataType::INT || groups->type()!=zenkit::DaedalusDataType::INT)
    return;
  auto* g1 = vm.find_symbol_by_name("CATINV_G1MODE");
  const int first = g1!=nullptr && g1->get_int()!=0 ? std::min(1,int(groups->count())-1) : 0;
  category->set_int(std::clamp(index,first,int(groups->count())-1));
  }

size_t GameScript::dmaPickLockLength(Interactive& mob, size_t length) {
  return dma==nullptr ? length : dma->eventPickLockLength(mob,length);
  }

bool GameScript::dmaFinishingMove(Npc& npc, Npc& target) {
  return dma!=nullptr && dma->eventFinishingMove(npc,target);
  }

bool GameScript::dmaSellItem(Npc& npc, Item& item) {
  return dma!=nullptr && dma->eventSellItem(npc,item);
  }

std::string GameScript::dmaLastCallOther() const {
  return dma!=nullptr ? dma->lastCallOther() : std::string();
  }

bool GameScript::dmaInCamera() const {
  return dma!=nullptr && dma->inCamera();
  }

bool GameScript::dmaCutsceneMenuBlocked() const {
  return dma!=nullptr && dma->cutsceneMenuBlocked();
  }

bool GameScript::dmaConsoleCommand(std::string_view cmd, std::string& answer) {
  return dma!=nullptr && dma->consoleCommand(cmd,answer);
  }

bool GameScript::dmaFocusNameColor(uint32_t& argb) {
  return dma!=nullptr && dma->focusNameColor(argb);
  }

bool GameScript::dmaAlwaysShowHpBar() const {
  return dma!=nullptr && dma->alwaysShowHpBar();
  }

int32_t GameScript::dmaOverheal() const {
  return dma!=nullptr ? dma->overheal() : 0;
  }

bool GameScript::dmaTurnWithTime() const {
  return dma!=nullptr && dma->isTurnWithTime();
  }

bool GameScript::dmaPlayerStatusShown() const {
  return dma==nullptr || dma->playerStatusShown();
  }

bool GameScript::dmaCutsceneStatusHidden() const {
  return dma!=nullptr && dma->cutsceneStatusHidden();
  }

void GameScript::dmaDialogMessage(std::string& name, uint32_t& color, bool& bottom, bool playerLine) {
  if(dma!=nullptr)
    dma->eventDialogMessage(name,color,bottom,playerLine);
  }

bool GameScript::dmaSaveDisabled() {
  if(dma==nullptr)
    return false;
  bool save = true;
  return dma->saveDisabled() || !dma->menuEnabled(save) || !save;
  }

bool GameScript::dmaLoadDisabled() const {
  return dma!=nullptr && dma->loadDisabled();
  }

bool GameScript::dmaDialogCameraOff() const {
  return dma!=nullptr && dma->dialogCameraDisabled();
  }

bool GameScript::dmaTrialogFinishPending() const {
  return dma!=nullptr && dma->trialogFinishPending();
  }

bool GameScript::dmaUnderwaterPickup() const {
  return dma!=nullptr && dma->underwaterPickup();
  }

bool GameScript::dmaDropUnconscious(Npc& npc) {
  return dma!=nullptr && dma->eventDropUnconscious(npc);
  }

void GameScript::dmaEquipItem(Npc& npc, Item& item, bool equip) {
  if(dma!=nullptr)
    dma->eventEquipItem(npc,item,equip);
  }

bool GameScript::dmaEquipBestWeapons(Npc& npc) {
  return dma!=nullptr && dma->eventEquipBestWeapons(npc);
  }

bool GameScript::dmaEnemyCandidate(Npc& npc, Npc& candidate) {
  return dma==nullptr || dma->eventEnemyCandidate(npc,candidate);
  }

bool GameScript::dmaDropVob(Npc& npc, Item& item) {
  return dma!=nullptr && dma->eventDropVob(npc,item);
  }

void GameScript::dmaCsCamera(bool trigger) {
  if(dma!=nullptr)
    dma->eventCsCamera(trigger);
  }

void GameScript::dmaEarthquake(bool trigger) {
  if(dma!=nullptr)
    dma->eventEarthquake(trigger);
  }

void GameScript::dmaStatusScreen(bool show) {
  if(dma!=nullptr)
    dma->eventStatusScreen(show);
  }

void GameScript::dmaGameLoaded() {
  if(dma!=nullptr)
    dma->eventGameLoaded();
  }

void GameScript::dmaApplySettings() {
  if(dma!=nullptr)
    dma->eventApplySettings();
  }

auto GameScript::dmaTakeMenuTexts() -> std::vector<std::pair<std::string,std::string>> {
  return dma==nullptr ? std::vector<std::pair<std::string,std::string>>() : dma->takeMenuTexts();
  }

void GameScript::dmaFocus(Npc& player, const Focus& focus) {
  if(dma!=nullptr)
    dma->eventFocus(player,focus);
  }

void GameScript::dmaSpellFocus(Npc& caster, int spellId) {
  if(dma!=nullptr)
    dma->eventSpellFocus(caster,spellId);
  }

bool GameScript::dmaSpellTarget(Interactive& mob, TargetType type) {
  return dma!=nullptr && dma->eventSpellTarget(mob,type);
  }

/// The focus of the magic: the mods of Ikarus change it while the game runs (the lock picking spell of CoM)
const zenkit::IFocus& GameScript::focusMage() const {
  if(dma!=nullptr)
    dma->syncFocusMage(const_cast<zenkit::IFocus&>(cFocusMage));
  return cFocusMage;
  }

void GameScript::dmaOverlay(std::vector<DmaOverlayItem>& out, int width, int height) {
  if(dma!=nullptr)
    dma->collectOverlay(out,width,height);
  }

auto GameScript::dmaDamageBegin(Npc& victim, Npc& attacker, bool isSpell, int spellId, bool ranged, bool dontKill,
                               const DamageCalculator::Damage& damage) -> DmaDamage {
  DmaDamage ret;
  ret.dontKill = dontKill;
  ret.damage = damage;
  if(dma!=nullptr)
    dma->eventDamageBegin(victim,attacker,isSpell,spellId,ranged,ret);
  return ret;
  }

void GameScript::dmaDamageEnd(Npc& victim, DmaDamage& d) {
  if(dma!=nullptr)
    dma->eventDamageEnd(victim,d);
  }

void GameScript::dmaFallDamage(Npc& npc) {
  if(dma!=nullptr)
    dma->eventFallDamage(npc);
  }


void GameScript::logMoveToTop(std::string_view topic) {
  quests.moveToTop(topic);
  }

bool GameScript::isInfoTold(size_t infoInstance) {
  auto* sym = vm.find_symbol_by_index(uint32_t(infoInstance));
  if(sym==nullptr || !sym->is_instance_of<zenkit::IInfo>())
    return false;
  auto info = std::dynamic_pointer_cast<zenkit::IInfo>(sym->get_instance());
  return info!=nullptr && dlgKnownInfos.find(std::make_pair(size_t(info->npc),infoInstance))!=dlgKnownInfos.end();
  }

void GameScript::setInfoTold(size_t infoInstance, bool told) {
  auto* sym = vm.find_symbol_by_index(uint32_t(infoInstance));
  if(sym==nullptr || !sym->is_instance_of<zenkit::IInfo>())
    return;
  auto info = std::dynamic_pointer_cast<zenkit::IInfo>(sym->get_instance());
  if(info==nullptr)
    return;
  const auto key = std::make_pair(size_t(info->npc),infoInstance);
  if(told)
    dlgKnownInfos.insert(key); else
    dlgKnownInfos.erase(key);
  }
