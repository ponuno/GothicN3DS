#include "worldsound.h"

#include <Tempest/SoundEffect>

#include "camera.h"
#include "game/definitions/musicdefinitions.h"
#include "game/gamesession.h"
#include "world/triggers/abstracttrigger.h"
#include "world/objects/npc.h"
#include "world/objects/sound.h"
#include "utils/string_frm.h"
#include "world.h"
#include "gamemusic.h"
#ifdef G3DS_RG52
#include "og_archolos.h"
#include <cstdio>
#endif
#include "gothic.h"
#include "og_archolos.h"
#include "og_diag.h"

const float WorldSound::maxDist   = 7000; // 70 meters
const float WorldSound::talkRange = 2000;

struct WorldSound::WSound final {
  Sound          current;
  std::string    eff0;
  std::string    eff1;
  bool           err0 = false;
  bool           err1 = false;

  std::string    vobName;
  uint32_t       vobObjectID = uint32_t(-1);
  Tempest::Vec3  pos;
  float          sndRadius      = 2500;

  bool           loop           = false;
  bool           active         = false;
  uint64_t       delay          = 0;
  uint64_t       delayVar       = 0;
  uint64_t       restartTimeout = 0;

  gtime          sndStart;
  gtime          sndEnd;
  };

struct WorldSound::Zone final {
  Tempest::Vec3 bbox[2]={};
  std::string   name;
  int32_t       priority = 0;
  bool          enabled  = true;
  bool          checkPos(const Tempest::Vec3& v) const { return checkPos(v.x, v.y, v.z); }
  bool          checkPos(float x, float y, float z) const {
    return
        bbox[0].x <= x && x<bbox[1].x &&
        bbox[0].y <= y && y<bbox[1].y &&
        bbox[0].z <= z && z<bbox[1].z;
    }
  };

void WorldSound::Effect::setPosition(const Tempest::Vec3& p) {
  pos = p;
  eff.setPosition(p);
  }

void WorldSound::Effect::setOcclusion(float v) {
  occ = v;
  eff.setVolume(occ*vol);
  }

void WorldSound::Effect::setVolume(float v) {
  vol = v;
  eff.setVolume(occ*vol);
  }

WorldSound::WorldSound(GameSession &game, World& owner)
  :game(game), owner(owner) {
  plPos = {-1000000,-1000000,-1000000};
  effect.reserve(256);
  }

WorldSound::~WorldSound() {
  }

void WorldSound::shrinkToFit() {
  worldEff.shrink_to_fit();
  zones.shrink_to_fit();
  currentZone = nullptr;
  }

void WorldSound::setDefaultZone(const zenkit::VZoneMusic &vob) {
  def.reset(new Zone());
  def->bbox[0] = {vob.bbox.min.x, vob.bbox.min.y, vob.bbox.min.z};
  def->bbox[1] = {vob.bbox.max.x, vob.bbox.max.y, vob.bbox.max.z};
  def->name    = vob.vob_name;
  }

void WorldSound::addZone(const zenkit::VZoneMusic &vob) {
  Zone z;
  z.bbox[0]  = {vob.bbox.min.x, vob.bbox.min.y, vob.bbox.min.z};
  z.bbox[1]  = {vob.bbox.max.x, vob.bbox.max.y, vob.bbox.max.z};
  z.name     = vob.vob_name;
  z.priority = vob.priority;

  auto at = std::upper_bound(zones.begin(), zones.end(), z.priority, [](int32_t prio, const Zone& z){ return prio > z.priority; });
  zones.insert(at, std::move(z));
  currentZone = nullptr; // just in case
  }

void WorldSound::addSound(const zenkit::VSound &vob) {
  WSound s;
  s.vobName     = vob.vob_name;
  s.vobObjectID = vob.id;
  s.loop        = vob.mode==zenkit::SoundMode::LOOP;
  s.active    = vob.initially_playing;
  s.delay     = uint64_t(vob.random_delay * 1000);
  s.delayVar  = uint64_t(vob.random_delay_var * 1000);
  s.eff0      = vob.sound_name;

  s.pos       = {vob.position.x,vob.position.y,vob.position.z};
  s.sndRadius = vob.radius;

  if(vob.type==zenkit::VirtualObjectType::zCVobSoundDaytime) {
    auto& prDay = (const zenkit::VSoundDaytime&) vob;
    float b     = prDay.start_time;
    float e     = prDay.end_time;

    s.sndStart = gtime(int(b),int(b*60)%60);
    s.sndEnd   = gtime(int(e),int(e*60)%60);
    s.eff1     = prDay.sound_name2;
    } else {
    s.sndStart = gtime(0,0);
    s.sndEnd   = gtime(24,0);
    }

  const size_t index = worldEff.size();
  worldEff.emplace_back(std::move(s));
  if(vob.id!=uint32_t(-1)) {
    std::lock_guard guard(sync);
    soundByVobId[vob.id] = index;
    }
  }

void WorldSound::setSoundPositionById(uint32_t vobObjectID, const Tempest::Vec3& pos) {
  if(vobObjectID==uint32_t(-1))
    return;
  std::lock_guard guard(sync);
  const auto it = soundByVobId.find(vobObjectID);
  if(it==soundByVobId.end() || it->second>=worldEff.size())
    return;
  auto& w = worldEff[it->second];
  if(w.pos.x==pos.x && w.pos.y==pos.y && w.pos.z==pos.z)
    return;
  w.pos = pos;
  if(!w.current.isEmpty())
    w.current.setPosition(pos);
  }

void WorldSound::setSoundPosition(std::string_view vobName, const Tempest::Vec3& pos) {
  if(vobName.empty())
    return;
  std::lock_guard guard(sync);
  for(auto& w:worldEff) {
    if(w.vobName!=vobName)
      continue;
    if(w.pos.x==pos.x && w.pos.y==pos.y && w.pos.z==pos.z)
      continue;
    w.pos = pos;
    if(!w.current.isEmpty())
      w.current.setPosition(pos);
    }
  }

Sound WorldSound::addDlgSound(const Tempest::Sound& snd, const Tempest::Vec3& pos, float range) {
  if(snd.isEmpty() || !isInListenerRange(pos,range))
    return Sound();

  auto ret = implAddSound(game.loadSound(snd), pos, range);
  if(ret.isEmpty())
    return Sound();

  //WA for https://github.com/Try/OpenGothic/issues/922
  static float fixupMultiplyer = 2.f;

  std::lock_guard guard(sync);
  initSlot(*ret.val);
  ret.setVolume(fixupMultiplyer);
  effect.emplace_back(ret.val);
  return ret;
  }

bool WorldSound::hasFreeSoundSlot(const std::string& name) const {
  std::lock_guard guard(sync);
  auto slot = this->freeSlot.find(name);
  if(slot != this->freeSlot.end() && !slot->second->eff.isFinished())
    return false;
  return true;
  }

Sound WorldSound::addSound(SoundType type, const Tempest::Sound& snd, const Tempest::Vec3& pos, float range,
                           bool freeSlot, std::string_view slot, float volumeMul, bool loop) {
  if(!isInListenerRange(pos, range))
    return Sound();

  auto name = freeSlot ? std::string(slot) : std::string();
  if(freeSlot && !hasFreeSoundSlot(name))
    return Sound();

  auto ret = implAddSound(game.loadSound(snd), pos, range);
  if(ret.isEmpty())
    return ret;

  std::lock_guard guard(sync);
  initSlot(*ret.val);

  switch(type) {
    case SoundType::T_Ambient:
    case SoundType::T_Vob:
    case SoundType::T_Regular: {
      if(freeSlot) {
        this->freeSlot[std::move(name)] = ret.val;
        } else {
        effect.emplace_back(ret.val);
        }
      break;
      }
    case SoundType::T_3D: {
      effect3d.emplace_back(ret.val);
      break;
      }
    }

  ret.setVolume(ret.volume() * volumeMul);
  ret.setLooping(loop);
  if(type==T_Ambient) {
    ret.setAmbient(true);
    }
  ret.play();
  return ret;
  }

Sound WorldSound::implAddSound(Tempest::SoundEffect&& eff, const Tempest::Vec3& pos, float rangeMax) {
  if(eff.isEmpty())
    return Sound();
  auto ex = std::make_shared<Effect>();
  eff.setPosition(pos);
  eff.setMaxDistance(rangeMax);

  ex->eff     = std::move(eff);
  ex->pos     = pos;
  ex->vol     = ex->eff.volume();
  ex->maxDist = rangeMax;
  ex->setOcclusion(0);

  return Sound(ex, pos);
  }

size_t WorldSound::setZoneEnabled(std::string_view name, bool enabled) {
  auto matches = [name](std::string_view candidate) {
    if(candidate.size()!=name.size())
      return false;
    for(size_t i=0; i<name.size(); ++i)
      if(std::toupper(uint8_t(candidate[i]))!=std::toupper(uint8_t(name[i])))
        return false;
    return true;
    };
  size_t count = 0;
  auto apply = [&](Zone& zone) {
    if(!matches(zone.name))
      return;
    if(zone.enabled!=enabled)
      nextSoundUpdate = 0;
    zone.enabled = enabled;
    ++count;
    };
  for(auto& zone:zones)
    apply(zone);
  if(def!=nullptr)
    apply(*def);
  return count;
  }

void WorldSound::stopAllSounds() {
  std::lock_guard<std::recursive_mutex> guard(sync);
  auto stop = [](Effect& sound) {
    sound.active = false;
    sound.loop   = false;
    sound.eff    = Tempest::SoundEffect();
    };
  for(auto& sound:effect)
    stop(*sound);
  for(auto& sound:effect3d)
    stop(*sound);
  for(auto& sound:freeSlot)
    stop(*sound.second);
  for(auto& sound:worldEff) {
    if(sound.current.val!=nullptr)
      stop(*sound.current.val);
    sound.current = Sound();
    }
  effect.clear();
  effect3d.clear();
  freeSlot.clear();
  }

void WorldSound::stopSoundsAt(const Tempest::Vec3& pos, float radius) {
  std::lock_guard<std::recursive_mutex> guard(sync);
  auto stop = [&](Effect& sound) {
    if((sound.pos-pos).quadLength()>radius*radius)
      return;
    sound.active = false;
    sound.loop   = false;
    sound.eff    = Tempest::SoundEffect();
    };
  for(auto& sound:effect3d)
    stop(*sound);
  for(auto& sound:freeSlot)
    stop(*sound.second);
  }

void WorldSound::tick(Npc& player) {
  std::lock_guard lock(sync);

  auto cx = game.camera().listenerPosition();
  plPos = cx.pos;

  game.updateListenerPos(cx);

  for(auto& i:worldEff) {
    if(!i.active || !i.current.isFinished())
      continue;
    i.current.setLooping(false);
    i.current = Sound();

    if(i.restartTimeout>owner.tickCount() && !i.loop)
      continue;

    if(!isInListenerRange(i.pos,i.sndRadius))
      continue;

    auto time = owner.time();
    time = gtime(0,time.hour(),time.minute());

    bool& err = i.sndStart <= time && time < i.sndEnd ? i.err0 : i.err1;
    if(err)
      continue;

    std::string_view name = i.sndStart <= time && time < i.sndEnd ? i.eff0 : i.eff1;
    if(name.empty())
      continue;

    i.current        = Gothic::inst().emitWorldSound(T_Vob, name, i.pos, i.sndRadius, false, 1.f, &owner);
    i.restartTimeout = owner.tickCount() + i.delay;
    if(i.delayVar>0)
      i.restartTimeout += uint64_t(std::rand())%i.delayVar;

    if(!i.loop)
      i.active = false;

    if(i.current.isEmpty())
      err = true;
    }

  tickSlot(effect);
  tickSlot(effect3d);
  for(auto& i:freeSlot)
    tickSlot(*i.second);
  tickSoundZone(player);
  }

bool WorldSound::execTriggerEvent(const TriggerEvent& e) {
  bool emitted=false;
  for(auto& i:worldEff)
    if(i.vobName==e.target) {
      i.active = true;
      emitted = true;
      }
  return emitted;
  }

void WorldSound::tickSoundZone(Npc& player) {
  if(owner.tickCount()<nextSoundUpdate)
    return;
#ifdef G3DS_RG52
  nextSoundUpdate = owner.tickCount()+500;
#else
  nextSoundUpdate = owner.tickCount()+5*1000;
#endif

  Zone* prevZone = currentZone;
  Zone* zone = def.get();
  if(currentZone!=nullptr && currentZone->enabled && currentZone->checkPos(plPos)){
    zone = currentZone;
    } else {
    for(auto& z:zones) {
      if(z.enabled && z.checkPos(plPos)) {
        zone = &z;
        break;
        }
      }
    }

  gtime time  = owner.time().timeInDay();
  bool  isDay = (gtime(4,0)<=time && time<=gtime(21,0));
  bool  isFgt = owner.isTargeted(player) || player.isDead();

  GameMusic::Tags mode = GameMusic::Std;
  if(isFgt) {
    if(player.weaponState()==WeaponState::NoWeapon) {
      mode  = GameMusic::Thr;
      } else {
      mode = GameMusic::Fgt;
      }
    }
  GameMusic::Tags tags = GameMusic::mkTags(isDay ? GameMusic::Day : GameMusic::Ngt,mode);

  if(currentZone==zone && currentTags==tags)
    return;

  currentZone = zone;
  currentTags = tags;
#ifdef G3DS_RG52
  auto& vm=owner.script().getVm();
  zoneTrack.clear();
  try {
    auto* cls=vm.find_symbol_by_name("MUSICZONE");
    if(cls) vm.register_as_opaque(cls);
    for(auto* candidate : {zone,def.get(),static_cast<Zone*>(nullptr)}) {
      if(!cls) break;
      std::string tag=candidate ? candidate->name : "DEF";
      tag.erase(0,tag.find('_')+1);
      auto* sym=vm.find_symbol_by_name(tag);
      if(!sym || sym->type()!=zenkit::DaedalusDataType::INSTANCE) continue;
      auto* base=sym;
      for(int depth=0;depth<16 && base && base!=cls && base->parent()<vm.symbols().size();++depth)
        base=vm.find_symbol_by_index(base->parent());
      if(base!=cls) continue;
      auto inst=sym->get_instance();
      if(!inst) inst=vm.init_opaque_instance(sym);
      if(!inst) continue;
      for(bool day : {isDay,true}) {
        for(auto mood : {mode,mode==GameMusic::Thr ? GameMusic::Fgt : GameMusic::Std,GameMusic::Std}) {
          std::string field=day ? "MUSICZONE.DAY" : "MUSICZONE.NIGHT";
          if(mood==GameMusic::Thr) field+="THREAT";
          if(mood==GameMusic::Fgt) field+="FIGHT";
          auto* member=vm.find_symbol_by_name(field);
          if(!member) continue;
          auto track=g3::og::MusicOverrideState::resolveTrack(vm,member->get_int(0,inst.get()));
          zoneTrack=g3::og::musicTrackStem(track.fileName,track.name);
          if(!zoneTrack.empty()) {
            std::printf("music zone=%s field=%s track=%s file=%s\n",tag.c_str(),field.c_str(),track.name.c_str(),zoneTrack.c_str());
            break;
          }
        }
        if(!zoneTrack.empty()) break;
      }
      if(!zoneTrack.empty()) break;
    }
  } catch(const std::exception& e) { std::fprintf(stderr,"music zone: %s\n",e.what()); }
#endif

  if(zone!=prevZone && zone!=nullptr) {
    // mods of Ikarus and LeGo: the player has entered a place; the script gets
    // the music theme name (zone without its first word + day/mood).
    std::string_view word = zone->name;
    if(const size_t sep = word.find('_'); sep!=std::string_view::npos)
      word = word.substr(sep+1);
    const std::string_view mood = mode==GameMusic::Fgt ? "FGT" : (mode==GameMusic::Thr ? "THR" : "STD");
    const string_frm       theme(word,'_',(isDay ? "DAY" : "NGT"),'_',mood);
    owner.script().dmaZoneMusic(theme);
    }

  Zone*           zTry[]    = {zone, def.get()};
  GameMusic::Tags dayTry[]  = {isDay ? GameMusic::Day : GameMusic::Ngt, GameMusic::Day};
  GameMusic::Tags modeTry[] = {mode, mode==GameMusic::Thr ? GameMusic::Fgt : GameMusic::Std, GameMusic::Std};

  // multi-fallback strategy
  for(auto zone:zTry)
    for(auto day:dayTry)
      for(auto mode:modeTry) {
        if(zone==nullptr)
          continue;
        const size_t sep = zone->name.find('_');
        const char*  tag = zone->name.c_str();
        if(sep!=std::string::npos)
          tag = tag+sep+1;

        tags = GameMusic::mkTags(day,mode);
        if(setMusic(tag,tags))
          return;
        }
  }

void WorldSound::tickSlot(std::vector<PEffect>& effect) {
  for(size_t i=0;i<effect.size();) {
    auto& e = *effect[i];
    if(e.eff.isFinished() && !(e.loop && e.active)){
      effect[i]=std::move(effect.back());
      effect.pop_back();
      } else {
      ++i;
      }
    }
  for(auto& i:effect) {
    tickSlot(*i);
    }
  }

void WorldSound::tickSlot(Effect& slot) {
  if(slot.eff.isFinished()) {
    if(!slot.loop)
      return;
    slot.eff.play();
    }

  if(slot.ambient) {
    slot.setOcclusion(1.f);
    } else {
    auto  dyn  = owner.physic();
    auto  head = plPos;
    auto  pos  = slot.pos;
    float occ  = 1;

    if((pos-head).quadLength()<slot.maxDist*slot.maxDist)
      occ = dyn->soundOclusion(head, pos);
    slot.setOcclusion(std::max(0.f,1.f-occ));
    }
  }

void WorldSound::initSlot(WorldSound::Effect& slot) {
  auto  dyn = owner.physic();
  auto  pos = slot.pos;
  float occ = dyn->soundOclusion(plPos, pos);
  slot.setOcclusion(std::max(0.f,1.f-occ));
  }

bool WorldSound::setMusic(std::string_view zone, GameMusic::Tags tags) {
  bool             isDay = (tags&GameMusic::Ngt)==0;
  std::string_view smode = "STD";
  if(tags&GameMusic::Thr)
    smode = "THR";
  if(tags&GameMusic::Fgt)
    smode = "FGT";

  string_frm name(zone,'_',(isDay ? "DAY" : "NGT"),'_',smode);
  if(auto* theme = Gothic::musicDef()[name]) {
    GameMusic::inst().setMusic(*theme,tags);
    return true;
    }
  return false;
  }

bool WorldSound::isInListenerRange(const Tempest::Vec3& pos, float sndRgn) const {
  float dist = sndRgn+800;
  return (pos-plPos).quadLength()<dist*dist;
  }

bool WorldSound::canSeeSource(const Tempest::Vec3& p) const {
  auto dyn = owner.physic();
  for(auto& i:effect3d) {
    auto rc = dyn->ray(p, i->pos);
    if(!rc.hasCol)
      return true;
    }
  return false;
  }

void WorldSound::aiOutput(const Tempest::Vec3& pos, std::string_view outputname) {
  if(isInListenerRange(pos,talkRange)){
    std::lock_guard guard(sync);
    Gothic::inst().emitGlobalSoundWav(string_frm(outputname,".WAV"));
    }
  }
