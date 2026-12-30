#include "gamesession.h"
#include "savegameheader.h"

#include <Tempest/Log>
#include <Tempest/MemReader>
#include <Tempest/MemWriter>
#include <cctype>
#include <cstdio>
#include <cstring>

#include "utils/string_frm.h"
#include "worldstatestorage.h"
#include "world/objects/npc.h"
#include "world/world.h"
#include "serialize.h"
#include "game/questlog.h"
#include "camera.h"
#include "gothic.h"
#include "og_archolos.h"
#ifdef G3DS_RG52
#include "game/compatibility/directmemory.h"
#endif
#include "og_diag.h"
#include "sys.h"

using namespace Tempest;

namespace {
bool hasNonSpace(std::string_view v) {
  for(char c : v)
    if(c!=' ' && c!='\t' && c!='\r' && c!='\n')
      return true;
  return false;
  }

void writeQuestLogLocalizationEntry(Serialize& fout, zenkit::DaedalusVm& vm, const QuestLog& log) {
  const auto refs = g3::og::buildQuestLogLocalization(vm, log);
  fout.write(g3::og::kQuestLogLocalizationMagic, g3::og::kQuestLogLocalizationVersion);
  fout.write(uint32_t(refs.size()));
  for(const auto& r : refs) {
    fout.write(r.topicSymbol);
    fout.write(uint32_t(r.entrySymbols.size()));
    for(const auto& e : r.entrySymbols)
      fout.write(e);
    }
  }

bool readQuestLogLocalizationEntry(Serialize& fin, zenkit::DaedalusVm& vm, QuestLog& log) {
  try {
    uint32_t magic = 0;
    uint16_t version = 0;
    fin.read(magic, version);
    if(magic != g3::og::kQuestLogLocalizationMagic || version != g3::og::kQuestLogLocalizationVersion)
      return false;
    uint32_t qc = 0;
    fin.read(qc);
    if(qc > 100000u)
      return false;
    std::vector<g3::og::QuestLogLocalizationRefs> refs(qc);
    for(uint32_t i=0; i<qc; ++i) {
      fin.read(refs[i].topicSymbol);
      uint32_t ec = 0;
      fin.read(ec);
      if(ec > 1000000u)
        return false;
      refs[i].entrySymbols.resize(ec);
      for(uint32_t j=0; j<ec; ++j)
        fin.read(refs[i].entrySymbols[j]);
      }
    g3::og::applyQuestLogLocalizationRefs(vm, log, refs);
    return true;
    } catch(const std::exception&) {
    } catch(...) {
    }
  return false;
  }

void applyArcholosHardcore(GameScript& script, bool newGame) {
  auto& vm = script.getVm();
  if(g3::og::detectContentProfile(vm, Gothic::inst().version().game) != g3::og::ContentProfile::Archolos2)
    return;
  const g3::og::HardcoreMode mode = g3::og::readHardcoreModeFromSettings();
  if(newGame && g3::og::writeHardcoreModeToSettings(mode))
    Gothic::flushSettings();
  g3::og::applyHardcoreModeToVm(vm, mode, newGame);
  std::fprintf(stderr, "[og] Archolos 2.0 Hardcore: %s (enabled=%d difficulty=%d)\n",
               g3::og::hardcoreModeName(mode), int(g3::og::hardcoreModeEnabled(mode)),
               g3::og::hardcoreModeDifficulty(mode));
  }
} // namespace

namespace g3::og {
HardcoreMode readHardcoreModeFromSettings() {
  const std::string enabled(Gothic::settingsGetS("HARDCORE", "Hardcore_Enabled"));
  const std::string difficulty(Gothic::settingsGetS("HARDCORE", "Hardcore_Difficulty"));
  // An original PC Gothic.ini has only the option keys in [HARDCORE] (no
  // Hardcore_Enabled); treat a present section with Hardcore_Difficulty as
  // hardcore enabled for compatibility.
  if(!hasNonSpace(enabled) && hasNonSpace(difficulty) && Gothic::settingsHasSection("HARDCORE"))
    return parseHardcoreMode("1", difficulty);
  return parseHardcoreMode(enabled, difficulty);
  }

bool writeHardcoreModeToSettings(HardcoreMode mode) {
  auto get = [](std::string_view key) {
    return std::string(Gothic::settingsGetS("HARDCORE", key));
    };
  bool changed = false;
  auto setIfChanged = [&](const char* key, std::string_view value) {
    if(get(key) != value) {
      Gothic::settingsSetS("HARDCORE", key, value);
      changed = true;
      }
    };

  if(mode == HardcoreMode::Normal) {
    // Do not create a [HARDCORE] section on a clean Normal start; only clear
    // an explicit enable flag left by a previous Hardcore choice.
    if(get("Hardcore_Enabled") == "1") {
      Gothic::settingsSetS("HARDCORE", "Hardcore_Enabled", "0");
      changed = true;
      }
    return changed;
    }

  setIfChanged("Hardcore_Enabled", "1");
  char diff[2] = {char('0' + hardcoreModeDifficulty(mode)), '\0'};
  setIfChanged("Hardcore_Difficulty", diff);
  // Ensure the Custom option keys exist.  Existing user values are kept; only
  // missing keys get the INIT_MOD defaults (INIT_MOD itself skips the whole
  // block once the section exists).
  for(const HardcoreIniDefault& d : hardcoreIniDefaults()) {
    if(get(d.key).empty()) {
      Gothic::settingsSetS("HARDCORE", d.key, d.value);
      changed = true;
      }
    }
  return changed;
  }
} // namespace g3::og

// rate 14.5 to 1
const uint64_t GameSession::multTime=14500;
const uint64_t GameSession::divTime =1000;

void GameSession::HeroStorage::save(Npc& npc) {
  storage.clear();
  Tempest::MemWriter wr{storage};
  Serialize          sr{wr};
  sr.setEntry("hero");

  npc.save(sr,0,"/npc/");
  }

void GameSession::HeroStorage::putToWorld(World& owner, std::string_view wayPoint) const {
  if(storage.size()==0)
    return;
  Tempest::MemReader rd{storage};
  Serialize          sr{rd};
  sr.setEntry("hero");

  if(auto pl = owner.player()) {
    pl->load(sr,0,"/npc/");
    auto pos = owner.findPoint(wayPoint);
    if(pos==nullptr) {
       // freemine.zen
       pos = &owner.startPoint();
      }
    pl->attachToPoint(pos);
    } else {
    auto ptr = std::make_unique<Npc>(owner,-1,wayPoint);
    ptr->load(sr,0,"/npc/");
    owner.insertPlayer(std::move(ptr),wayPoint);
    }

  if(auto pl = owner.player()) {
    if(auto pos = pl->currentWayPoint()) {
      pl->setPosition (pos->position() );
      pl->setDirection(pos->direction());
      }
    if(pl->isInAir()) {
      pl->stopAnim("");
      pl->setAnim(Npc::Anim::Idle);
      }
    pl->clearSpeed();
    pl->updateTransform();
    }
  }


GameSession::GameSession(std::string file) {
  PortEngine::ogDiagMem("session begin");
  cam.reset(new Camera());

  Gothic::inst().setLoadingProgress(0);
  setupSettings();
  setTime(gtime(8,0));

  PortEngine::ogDiagMem("session before vm");
  vm.reset(new GameScript(*this));
  applyArcholosHardcore(*vm, true);
  PortEngine::ogDiagMem("session after vm");
  initPerceptions();
  PortEngine::ogDiagMem("session after perc");

  setWorld(std::unique_ptr<World>(new World(*this,std::move(file),true,[&](int v){
    Gothic::inst().setLoadingProgress(int(v*0.55));
    })));
  PortEngine::ogDiagMem("session after world");

  vm->initDialogs();
  PortEngine::ogDiagMem("session after dialogs");
  Gothic::inst().setLoadingProgress(70);

  const bool testMode = false;
  if(!testMode) {
    initScripts(true);
    PortEngine::ogDiagMem("session after initScripts");
    }

  std::string_view hero = testMode ? "PC_ROCKEFELLER" : Gothic::inst().defaultPlayer();
  //std::string_view hero = "PC_ROCKEFELLER";
  //std::string_view hero = "PC_HERO";
  //std::string_view hero = "FireGolem";
  //std::string_view hero = "Dragon_Undead";
  //std::string_view hero = "Wolf";
  //std::string_view hero = "Sheep";
  //std::string_view hero = "Giant_Bug";
  //std::string_view hero = "OrcWarrior_Rest";
  //std::string_view hero = "Snapper";
  //std::string_view hero = "Lurker";
  //std::string_view hero = "Scavenger";
  //std::string_view hero = "StoneGolem";
  //std::string_view hero = "Waran";
  //std::string_view hero = "FireWaran";
  //std::string_view hero = "Bloodfly";
  //std::string_view hero = "Gobbo_Skeleton";
  //std::string_view hero = "Swampshark";
  if(!Gothic::inst().isBenchmarkMode())
    wrld->createPlayer(hero);
  PortEngine::ogDiagMem("session after player");
  wrld->postInit();

  wrld->triggerOnStart(true);
  PortEngine::ogDiagMem("session after startup");
  cam->reset(wrld->player());
  PortEngine::ogDiagMem("session done");
  Gothic::inst().setLoadingProgress(96);
  ticks = 1;
  // wrld->setDayTime(8,0);
  }

GameSession::GameSession(Serialize &fin) {
  Gothic::inst().setLoadingProgress(0);
  setupSettings();

  SaveGameHeader hdr;
  fin.setEntry("header");
  fin.read(hdr);
  fin.setGlobalVersion(hdr.version);

  {
  uint16_t wssSize=0;
  fin.read(wssSize);
  visitedWorlds.resize(wssSize);
  for(size_t i=0; i<wssSize; ++i)
    fin.read(visitedWorlds[i].name);
  for(size_t i=0; i<wssSize; ++i)
    visitedWorlds[i].load(fin);
  }

  std::string    wname;
  fin.setEntry("game/session");
  fin.read(ticks,wrldTime,wrldTimePart,wname);

  cam.reset(new Camera());
  vm.reset(new GameScript(*this));
  applyArcholosHardcore(*vm, false);
#ifndef __3DS__
  vm->initDialogs();
#endif

  if(true) {
    setWorld(std::unique_ptr<World>(new World(*this,wname,false,[&](int v){
      Gothic::inst().setLoadingProgress(int(v*0.55));
      })));
    wrld->load(fin);
    }
#ifdef __3DS__
  // Keep the dialog library out of the peak memory used by world loading.
  vm->initDialogs();
#endif

  Gothic::inst().setLoadingProgress(70);

  if(fin.setEntry("game/perc"))
    vm->loadPerc(fin); else
    initPerceptions();

  fin.setEntry("game/quests");
  vm->loadQuests(fin);
  if(g3::og::detectContentProfile(vm->getVm(), Gothic::inst().version().game) == g3::og::ContentProfile::Archolos2) {
    // Optional extra ZIP entry; old saves without it keep the raw text stored
    // in "game/quests".
    if(fin.setEntry("game/quests_meta"))
      readQuestLogLocalizationEntry(fin, vm->getVm(), const_cast<QuestLog&>(vm->questLog()));
    }

  fin.setEntry("game/daedalus");
  vm->loadVar(fin);

  if(auto hero = wrld->player())
    vm->setInstanceNPC("HERO",*hero);

  if(vm->hasDma()) {
    // Ikarus and LeGo restart in a new process: the original engine runs the
    // script init functions after loading, and LeGo restores its handles from
    // the file stored in the savegame.
    initPerceptions();
    fin.setStage("game/dma");
    vm->dmaLoad(fin);
    initScripts(false,true);
    }
  fin.setEntry("game/camera");
  cam->load(fin,wrld->player());
  Gothic::inst().setLoadingProgress(96);
  }

GameSession::~GameSession() {
  }

void GameSession::save(Serialize &fout, std::string_view name, const Pixmap& screen) {
  // LeGo's archive callback and CoM's torch check may update script globals.
  // Run them before taking the world or Daedalus snapshot.
  vm->dmaBeforeSave();
  SaveGameHeader hdr;
  g3::og::ContentProfile contentProfile = g3::og::ContentProfile::Unknown;
  hdr.version   = Serialize::Version::Current;
  hdr.name      = name;
  hdr.world     = vm->dmaSaveWorldName(wrld->name());
  {
  time_t now = std::time(nullptr);
  tm*    tp  = std::localtime(&now);
  hdr.pcTime = *tp;
  }
  hdr.wrldTime  = wrldTime;
  hdr.playTime  = ticks;
  hdr.isGothic2 = Gothic::inst().version().game;

  fout.setEntry("header");
  fout.write(hdr);
#ifdef G3DS_RG52
  // The reader consumes this list directly after SaveGameHeader. Switching
  // to meta/content closes the header entry permanently.
  fout.write(uint16_t(visitedWorlds.size()));
  for(auto& i:visitedWorlds)
    fout.write(i.name);
#endif
  {
  // Content-profile metadata lives in its own ZIP entry and does not touch
  // SaveGameHeader/Serialize::Version.  Old readers ignore it; old saves
  // simply have no "meta/content" entry.
  g3::og::SaveContentMeta meta;
  auto& svm = vm->getVm();
  const g3::og::ContentProfile profile = g3::og::detectContentProfile(svm, Gothic::inst().version().game);
  contentProfile = profile;
  meta.profile         = uint8_t(profile);
  meta.gameVersion     = uint16_t(g3::og::vmSymbolInt(svm, "GAME_VERSION", 0));
  meta.hardcore        = g3::og::vmSymbolInt(svm, "HARDCORE", 0) != 0 ? 1 : 0;
  meta.initialHardcore = g3::og::vmSymbolInt(svm, "INITIALISHARDCORE", 0) != 0 ? 1 : 0;
  meta.symbolCount     = uint32_t(svm.symbols().size());
  const std::string vname = g3::og::vmSymbolString(svm, "GAME_VERSION_NAME");
  uint32_t fp = 2166136261u;
  auto mixByte = [&](uint8_t b) { fp ^= b; fp *= 16777619u; };
  for (unsigned char c : vname) mixByte(c);
  mixByte(meta.gameVersion & 0xFF);
  mixByte((meta.gameVersion >> 8) & 0xFF);
  mixByte(meta.profile);
  for (int sh = 0; sh < 32; sh += 8) mixByte(uint8_t((meta.symbolCount >> sh) & 0xFF));
  meta.scriptFingerprint = fp;
  const std::string display = g3::og::archolosGetWorldName(vm.get(), wrld->name());
  const size_t n = std::min(display.size(), sizeof(meta.displayWorld) - 1);
  if (n != 0) std::memcpy(meta.displayWorld, display.data(), n);
  meta.displayWorld[n] = '\0';
  g3::og::writeSaveContentMeta(fout, meta);
  }
#ifndef G3DS_RG52
  {
  uint16_t wssSize = uint16_t(visitedWorlds.size());
  fout.write(wssSize);
  for(auto& i:visitedWorlds)
    fout.write(i.name);
  }
#endif

  fout.setEntry("preview.jpg");
  fout.write(std::tie(screen,"jpg"));

  fout.setEntry("game/session");
  fout.write(ticks,wrldTime,wrldTimePart,wrld->name());
#ifdef __3DS__
  PortEngine::ogDiag("save: session");
#endif

  fout.setEntry("game/camera");
  cam->save(fout);
#ifdef __3DS__
  PortEngine::ogDiag("save: camera");
#endif
  Gothic::inst().setLoadingProgress(5);

  for(auto& i:visitedWorlds) {
    fout.setEntry("worlds/",i.name);
    i.save(fout);
    }
  Gothic::inst().setLoadingProgress(25);

  wrld->save(fout);
#ifdef __3DS__
  PortEngine::ogDiag("save: world");
#endif
  Gothic::inst().setLoadingProgress(60);

  fout.setEntry("game/perc");
  vm->savePerc(fout);
#ifdef __3DS__
  PortEngine::ogDiag("save: perc");
#endif

  fout.setEntry("game/quests");
  vm->saveQuests(fout);
  if(contentProfile == g3::og::ContentProfile::Archolos2) {
    // Separate entry so old OpenGothic readers/saves stay compatible.
    fout.setEntry("game/quests_meta");
    writeQuestLogLocalizationEntry(fout, vm->getVm(), vm->questLog());
    }
#ifdef __3DS__
  PortEngine::ogDiag("save: quests");
#endif

  fout.setEntry("game/daedalus");
  vm->saveVar(fout);
  vm->dmaSave(fout);
  Gothic::inst().setLoadingProgress(80);
#ifdef __3DS__
  PortEngine::ogDiag("save: session stages done");
#endif
  }

void GameSession::setupSettings() {
  const float soundVolume = Gothic::settingsSoundVolume();
  sound.setGlobalVolume(soundVolume);
  }

void GameSession::setWorld(std::unique_ptr<World> &&w) {
  if(wrld) {
    if(!isWorldKnown(wrld->name()))
      visitedWorlds.emplace_back(*wrld);
    }
  wrld = std::move(w);
  }

std::unique_ptr<World> GameSession::clearWorld() {
  if(wrld) {
    if(!isWorldKnown(wrld->name())) {
      visitedWorlds.emplace_back(*wrld);
      }
    }
  return std::move(wrld);
  }

void GameSession::changeWorld(std::string_view world, std::string_view wayPoint) {
  chWorld.zen = world;
  chWorld.wp  = wayPoint;
  }

void GameSession::exitSession() {
  exitSessionFlg=true;
  }

const VersionInfo& GameSession::version() const {
  return Gothic::inst().version();
  }

WorldView *GameSession::view() const {
  if(wrld)
    return wrld->view();
  return nullptr;
  }

Tempest::SoundEffect GameSession::loadSound(const Tempest::Sound &raw) {
  try {
    return sound.load(raw);
    }
  catch(std::bad_alloc&) {
    Tempest::Log::d("Exceeding OpenAL source limit");
    return Tempest::SoundEffect();
    }
  }

Npc* GameSession::player() {
  if(wrld)
    return wrld->player();
  return nullptr;
  }

void GameSession::updateListenerPos(const Camera::ListenerPos& lpos) {
  sound.setListenerPosition (lpos.pos);
  sound.setListenerDirection(lpos.front, lpos.up);
  }

void GameSession::setTime(gtime t) {
  wrldTime = t;
  }

#ifdef __3DS__
namespace {
struct GsTickPerf {
  double scale=0, vm=0, world=0, other=0, total=0;
  uint32_t n=0;
  void add(double a,double b,double c,double d,double e) {
    scale+=a; vm+=b; world+=c; other+=d; total+=e; ++n;
    if(n < 60) return;
    const double s = 1.0/double(n);
    PortEngine::ogDiag("runtime.gstick n=%u scale=%.2f vm=%.2f world=%.2f other=%.2f total=%.2f",
                       unsigned(n),scale*s,vm*s,world*s,other*s,total*s);
    *this = GsTickPerf();
  }
};
GsTickPerf gGsTickPerf;
}
#endif

void GameSession::tick(uint64_t dt) {
#ifdef __3DS__
  const double gs0 = g3::sys::timeMs();
#endif
  wrld->scaleTime(dt);
#ifdef __3DS__
  const double gsScale = g3::sys::timeMs();
#endif

  // Archolos 2.0 C_CANPROGRESSTIME: keep only the world clock frozen (the
  // simulation dt below still advances AI/animations/physics). ISINCAMERA is
  // driven from the port's cutscene/free-camera state before the callback.
  const bool progressTime = vm->dmaCanProgressTime();

  // apply ztime multiplyer
  dt = dt*timeMul + timeMulFract;
  timeMulFract = dt%1000;
  dt /= 1000;

  ticks+=dt;

  if(progressTime) {
    uint64_t add = dt*multTime + wrldTimePart;
    wrldTimePart = add%divTime;
    wrldTime.addMilis(add/divTime);
  }
#ifdef __3DS__
  const double gsVm0 = g3::sys::timeMs();
#endif

#if defined(__3DS__) && defined(G3DS_OG_PROFILE)
  {
    static uint32_t dbgTick = 0;
    const uint64_t t0 = g3::sys::timeMs();
    vm->tick(dt);
    const uint64_t t1 = g3::sys::timeMs();
#ifdef __3DS__
    const double gsVm1 = g3::sys::timeMs();
#endif
    wrld->tick(dt);
    const uint64_t t2 = g3::sys::timeMs();
    if (dbgTick < 16 || (t1 - t0) > 500 || (t2 - t1) > 500)
      PortEngine::ogDiag("runtime.session tick=%u vm=%llu world=%llu",
                         unsigned(dbgTick), (unsigned long long)(t1 - t0), (unsigned long long)(t2 - t1));
    ++dbgTick;
  }
#else
  vm->tick(dt);
#ifdef __3DS__
  const double gsVm1 = g3::sys::timeMs();
#endif
  wrld->tick(dt);
#endif
#ifdef __3DS__
  const double gsW1 = g3::sys::timeMs();
  gGsTickPerf.add(gsScale-gs0, gsVm1-gsVm0, gsW1-gsVm1, gsVm0-gsScale, gsW1-gs0);
#endif
  // Archolos 2.0 KM_PERFRAME runs once per frame of an active session, after
  // the script/world update and only outside pause/loading/menu states.
  if(!exitSessionFlg && wrld &&
     Gothic::inst().checkLoading()==Gothic::LoadState::Idle &&
     !Gothic::inst().isPause())
    g3::og::archolosKmPerFrame(vm.get());

  // std::this_thread::sleep_for(std::chrono::milliseconds(60));

  if(exitSessionFlg) {
#ifdef __3DS__
    PortEngine::ogDiag("session: script requested ExitSession");
#endif
    exitSessionFlg = false;
    Gothic::inst().clearGame();
    Gothic::inst().onSessionExit();
    return;
    }

  if(!chWorld.zen.empty()) {
    for(auto& c:chWorld.zen)
      c = char(std::tolower(c));
    size_t beg = chWorld.zen.rfind('\\');
    size_t end = chWorld.zen.rfind('.');

    std::string wname;
    if(beg!=std::string::npos && end!=std::string::npos)
      wname = chWorld.zen.substr(beg+1,end-beg-1);
    else if(end!=std::string::npos)
      wname = chWorld.zen.substr(0,end); else
      wname = chWorld.zen;

    const char *w = (beg!=std::string::npos) ? (chWorld.zen.c_str()+beg+1) : chWorld.zen.c_str();

    if(Resources::hasFile(w)) {
      string_frm name("LOADING_",wname,".TGA"); // format load-screen name, like "LOADING_OLDWORLD.TGA"

      Gothic::inst().startLoad(name,[this](std::unique_ptr<GameSession>&& game){
        auto ret = implChangeWorld(std::move(game),chWorld.zen,chWorld.wp);
        chWorld.zen.clear();
        return ret;
        });
      }
    }
  }

void GameSession::setTimeMultiplyer(float t) {
  timeMul = uint64_t(t*1000);
  }

auto GameSession::implChangeWorld(std::unique_ptr<GameSession>&& game,
                                  std::string_view world, std::string_view wayPoint) -> std::unique_ptr<GameSession> {
  size_t           cut = world.rfind('\\');
  std::string_view w   = world;
  if(cut!=std::string::npos)
    w = world.substr(cut+1);

  if(!Resources::hasFile(w)) {
    Log::i("World not found[",world,"]");
    return std::move(game);
    }

  vm->dmaChangeLevel(true);

  HeroStorage hdata;
  if(auto hero = wrld->player()) {
    // Archolos 2.0 (patch 0x43BE81 / section 41): a level/world transition
    // ends an active transformation form (47..60).  Do this before the hero
    // storage snapshot so the new world receives the normal hero.  G1/G2/
    // 1.2.11 keep the existing behaviour.
    if(hero->isTransformed() &&
       g3::og::detectContentProfile(vm->getVm(), Gothic::inst().version().game) == g3::og::ContentProfile::Archolos2)
      hero->transformBack();
    hdata.save(*hero);
    }
  clearWorld();

  vm->resetVarPointers();

  const WorldStateStorage& wss = findStorage(w);
  // Update world name for non-empty wss in case we have a mixed-case world name - otherwise wss is empty for already visited world
  if(!wss.isEmpty())
    w = wss.name;

  auto loadProgress = [](int v) {
    Gothic::inst().setLoadingProgress(v);
    };

  initPerceptions();
  std::unique_ptr<World> ret = std::unique_ptr<World>(new World(*this,w,wss.isEmpty(),loadProgress));
  setWorld(std::move(ret));

  if(!wss.isEmpty()) {
    Tempest::MemReader rd {wss.storage.data(),wss.storage.size()};
    Serialize          fin{rd};
    wrld->load(fin);
    }

  initScripts(wss.isEmpty());

  if(1) {
    // put hero to world
    hdata.putToWorld(*game->wrld,wayPoint);
    }
  if(auto hero = wrld->player())
    vm->setInstanceNPC("HERO",*hero);

  wrld->triggerOnStart(wss.isEmpty());

  for(auto& i:visitedWorlds)
    if(i.compareName(wrld->name())){
      i = std::move(visitedWorlds.back());
      visitedWorlds.pop_back();
      break;
      }

  vm->dmaChangeLevel(false);
  cam->reset(wrld->player());
  Log::i("Done loading world[",world,"]");
  return std::move(game);
  }

const WorldStateStorage& GameSession::findStorage(std::string_view name) {
  for(auto& i:visitedWorlds)
    if(i.compareName(name))
      return i;
  static WorldStateStorage wss;
  return wss;
  }

void GameSession::updateAnimation(uint64_t dt) {
  if(wrld)
    wrld->updateAnimation(dt);
  }

std::vector<GameScript::DlgChoice> GameSession::updateDialog(const GameScript::DlgChoice &dlg, Npc& player, Npc& npc) {
  return vm->updateDialog(dlg,player,npc);
  }

void GameSession::dialogExec(const GameScript::DlgChoice &dlg, Npc& player, Npc& npc) {
  return vm->exec(dlg,player,npc);
  }

std::string_view GameSession::messageFromSvm(std::string_view id, int voice) const {
  if(!vm)
    return "";
  return vm->messageFromSvm(id,voice);
  }

std::string_view GameSession::messageByName(std::string_view id) const {
  if(!vm)
    return "";
  return vm->messageByName(id);
  }

uint32_t GameSession::messageTime(std::string_view id) const {
  if(!vm)
    return 0;
  return vm->messageTime(id);
  }

auto GameSession::messageSound(std::string_view id, bool sync) const -> std::shared_ptr<const Tempest::Sound> {
  if(!vm)
    return std::make_shared<Tempest::Sound>();
  return vm->messageSound(id,sync);
  }

AiOuputPipe *GameSession::openDlgOuput(Npc &player, Npc &npc) {
  AiOuputPipe* ret=nullptr;
  Gothic::inst().openDialogPipe(player, npc, ret);
  return ret;
  }

bool GameSession::isNpcInDialog(const Npc& npc) const {
  return Gothic::inst().isNpcInDialog(npc);
  }

bool GameSession::isInDialog() const {
  return Gothic::inst().isInDialog();
  }

bool GameSession::isWorldKnown(std::string_view name) const {
  for(auto& i:visitedWorlds)
    if(i.name==name)
      return true;
  return false;
  }

void GameSession::initPerceptions() {
  // NOTE: world is null at this point and most scrip-api will be prone to crash
  if(vm->hasSymbolName("initPerceptions"))
    vm->getVm().call_function("initPerceptions");
  }

void GameSession::initScripts(bool firstTime, bool afterLoad) {
  auto wname = wrld->name();
  auto dot   = wname.rfind('.');
  auto name  = (dot==std::string::npos ? wname : wname.substr(0,dot));

  if(firstTime) {
    if(vm->hasSymbolName("startup_global")) {
      vm->getVm().call_function("startup_global");
      PortEngine::ogDiagMem("script startup_global");
      }

    string_frm startup("startup_", name);
    if(vm->hasSymbolName(startup)) {
      vm->getVm().call_function(startup);
      PortEngine::ogDiagMem("script startup_world");
      }
    }

  if(vm->hasSymbolName("init_global")) {
    vm->getVm().call_function("init_global");
    PortEngine::ogDiagMem("script init_global");
    }

  string_frm init("init_",name);
  if(vm->hasSymbolName(init)) {
    vm->getVm().call_function(init);
    PortEngine::ogDiagMem("script init_world");
    }

  if(!afterLoad)
    wrld->resetPositionToTA(); else
    vm->dmaGameLoaded();
  g3::og::archolosLogHookSummary(vm.get());
  }
