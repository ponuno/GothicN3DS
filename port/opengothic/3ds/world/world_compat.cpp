#include "world.h"
#include "world/objects/vob.h"
#include "world/objects/interactive.h"
#include <algorithm>
#include <cctype>

static std::string upperName(std::string_view name) {
  std::string ret(name);
  for(char& c:ret)
    c = char(std::toupper(static_cast<unsigned char>(c)));
  return ret;
  }

void World::registerVob(std::string_view name, Vob* vob) {
  if(!name.empty() && vob!=nullptr)
    vobNames.emplace(upperName(name),vob);
  }

void World::unregisterVob(std::string_view name, Vob* vob) {
  if(name.empty())
    return;
  auto range = vobNames.equal_range(upperName(name));
  for(auto i=range.first; i!=range.second; ++i)
    if(i->second==vob) {
      vobNames.erase(i);
      return;
      }
  }

size_t World::setVobVisual(std::string_view name, bool show, bool collide) {
  size_t count = 0;
  auto range = vobNames.equal_range(upperName(name));
  for(auto i=range.first; i!=range.second; ++i) {
    i->second->setVobVisual(show,collide);
    ++count;
    }
  return count;
  }

void World::setVobPosition(std::string_view name, const Tempest::Vec3& pos) {
  auto range = vobNames.equal_range(upperName(name));
  for(auto i=range.first; i!=range.second; ++i) {
    auto m = i->second->transform();
    m.set(3,0,pos.x);
    m.set(3,1,pos.y);
    m.set(3,2,pos.z);
    i->second->setGlobalTransform(m);
    }
  }

bool World::startVobMorphAnim(std::string_view name, std::string_view anim) {
  auto range = vobNames.equal_range(upperName(name));
  if(range.first==range.second)
    return false;
  range.first->second->startMorphAnim(upperName(anim));
  return true;
  }

Interactive* World::mobsiByName(std::string_view name) const {
  auto range = vobNames.equal_range(upperName(name));
  for(auto i=range.first; i!=range.second; ++i)
    if(auto* mob = dynamic_cast<Interactive*>(i->second))
      return mob;
  return nullptr;
  }

size_t World::setMobFocusName(std::string_view name, std::string_view focusSymbol) {
  size_t count = 0;
  auto range = vobNames.equal_range(upperName(name));
  for(auto i=range.first; i!=range.second; ++i)
    if(auto* mob = dynamic_cast<Interactive*>(i->second)) {
      mob->setFocusName(focusSymbol);
      ++count;
      }
  return count;
  }

bool World::vobPosition(std::string_view name, Tempest::Vec3& pos) const {
  auto range = vobNames.equal_range(upperName(name));
  if(range.first==range.second)
    return false;
  pos = range.first->second->position();
  return true;
  }

bool World::isRaining() const {
  return order.rain && time().toInt()>=order.from && time().toInt()<order.to;
  }

void World::orderRain(float weight, float days) {
  const int64_t now = time().toInt();
  const double  len = std::clamp(double(days),0.0,10000.0)*24.0*60.0*60.0*1000.0;
  order.rain   = true;
  order.from   = now;
  order.to     = now + int64_t(len);
  order.atOnce = len>0 && weight>=1.f;
  }

void World::orderSky(bool darkSky, bool lightning) {
  order.darkSky   = darkSky;
  order.lightning = lightning;
  }
