#include "animation.h"

#include <Tempest/Log>
#include <cctype>
#include <zenkit/Stream.hh>

#include "world/objects/npc.h"
#include "world/objects/interactive.h"
#include "world/world.h"

#include "utils/string_frm.h"
#include "resources.h"
#include "og_loadstats.h"
#ifdef __3DS__
#include "og_vfs_3ds.h"
#include "og_diag.h"
#endif

using namespace Tempest;

#ifdef __3DS__
static bool gPreloadRootMotion = false;
#endif

namespace {
// Root tracks are shared by NPCs. Aliases can clamp transition time differently
// and reverse playback, so cache the forward delta with its clamping mode.
struct MotionSample final {
  const Animation::AnimData* track = nullptr;
  uint64_t                   at    = 0;
  uint64_t                   dt    = 0;
  Vec3                       delta = {};
  bool                       clamp = false;
  };

static MotionSample& motionSlot(const Animation::AnimData* track) {
  static MotionSample slots[128];
  return slots[(reinterpret_cast<uintptr_t>(track) >> 4) % std::size(slots)];
  }

enum class ManChunkType : uint16_t {
  MARKER  = 0xa000u,
  SOURCE  = 0xa010u,
  HEADER  = 0xa020u,
  EVENTS  = 0xa030u,
  SAMPLES = 0xa090u,
  };

struct ManHeader {
  std::string name;
  uint32_t    layer = 0;
  uint32_t    frameCount = 0;
  uint32_t    nodeCount = 0;
  float       fps = 0.f;
  float       posMin = 0.f;
  float       posScale = 1.f;
  };

static bool readManHeader(zenkit::Read* r, ManHeader& out) {
  while(!r->eof()) {
    const auto type = static_cast<ManChunkType>(r->read_ushort());
    const auto size = r->read_uint();
    const auto target = r->tell()+size;
    if(type==ManChunkType::HEADER) {
      (void)r->read_ushort();
      out.name       = r->read_line(false);
      out.layer      = r->read_uint();
      out.frameCount = r->read_uint();
      out.nodeCount  = r->read_uint();
      out.fps        = r->read_float();
      (void)r->read_float();
      out.posMin     = r->read_float();
      out.posScale   = r->read_float();
      r->seek(static_cast<ssize_t>(target), zenkit::Whence::BEG);
      return true;
      }
    r->seek(static_cast<ssize_t>(target), zenkit::Whence::BEG);
    }
  return false;
  }
}

static void setupTime(std::vector<uint64_t>& t0,const std::vector<int32_t>& inp,float fps){
  t0.resize(inp.size());
  for(size_t i=0;i<inp.size();++i){
    t0[i] = uint64_t(float(inp[i])*1000.f/fps);
    }
  }

static uint64_t frameClamp(int32_t frame,uint32_t first,uint32_t numFrames,uint32_t last) {
  if(frame<int(first))
    return 0;
  if(frame>=int(first+numFrames))
    return numFrames-1; //workaround for gin, water, milk
  if(frame>int(last))
    return last-first;
  return uint64_t(frame)-first;
  }

Animation::Animation(zenkit::ModelScript& p, std::string_view name, const bool ignoreErrChunks) {
  ref = std::move(p.aliases);

  for(auto& ani : p.animations) {
    auto& data = loadMAN(ani, std::string(name) + '-' + ani.name + ".MAN");
    data.data->sfx = std::move(ani.sfx);
    data.data->gfx = std::move(ani.sfx_ground);
    data.data->events = std::move(ani.events);
    data.data->mmStartAni = std::move(ani.morph);

    data.data->pfx.resize(ani.pfx.size() + ani.pfx_stop.size());
    for(size_t i=0; i<ani.pfx.size(); ++i) {
      static_cast<zenkit::MdsParticleEffect&>(data.data->pfx[i]) = std::move(ani.pfx[i]);
      }
    for(size_t i=0; i<ani.pfx_stop.size(); ++i) {
      auto& p = data.data->pfx[i + ani.pfx.size()];
      p.index = ani.pfx_stop[i].index;
      p.frame = ani.pfx_stop[i].frame;
      p.pfxStop = true;
      }

    std::stable_sort(data.data->pfx.begin(), data.data->pfx.end(), [](const MdsParticleEffect& l, const MdsParticleEffect& r) {
      return l.frame < r.frame;
      });
    }

  for(auto& co : p.combinations) {
    string_frm name(co.model, 1+(co.last_frame-1)/2);

    bool found=false;
    for(size_t r=0;r<sequences.size();++r) { // reverse search: expect to find animations right before aniComb
      auto& i = sequences[sequences.size()-r-1];
      if(i.askName==name) {
        auto d = i.data;
        sequences.emplace_back();
        Animation::Sequence& ani = sequences.back();
        ani.name     = co.name;
        ani.askName  = co.model;
        ani.layer    = co.layer;
        ani.flags    = co.flags;
        ani.blendIn  = uint64_t(1000*co.blend_in);
        ani.blendOut = uint64_t(1000*co.blend_out);
        ani.next     = std::move(co.next);
        ani.data     = d; // set first as default
        ani.comb.resize(size_t(co.last_frame));
        found=true;
        break;
        }
      }

    if(!found) {
      Log::d("comb not found: ", co.name," -> ", co.model, "(", name, ")"); // error
      }
    }

  mesh = std::move(p.meshes);
  meshDef = std::move(p.skeleton);

  setupIndex();
#ifdef __3DS__
  // Root metadata is needed whenever a sequence enters an NPC pose, even if
  // the character is never rendered. Read the small humanoid set once during
  // loading instead of stalling a gameplay tick on the first use of each clip.
  gPreloadRootMotion = true;
  for(auto& seq:sequences) {
    if(seq.data==nullptr || seq.data->motionLoaded)
      continue;
    const auto& f = seq.data->manFile;
    if(f.size()>=5 &&
       (f[0]=='h'||f[0]=='H') && (f[1]=='u'||f[1]=='U') &&
       (f[2]=='m'||f[2]=='M') && (f[3]=='a'||f[3]=='A') && (f[4]=='n'||f[4]=='N'))
      seq.data->ensureMotion();
    }
  gPreloadRootMotion = false;
#endif
  }

const Animation::Sequence* Animation::sequence(std::string_view name) const {
  if(sqHot!=nullptr && sqHot->name==name)
    return sqHot;
  auto it = std::lower_bound(sequences.begin(),sequences.end(),name,[](const Sequence& s,std::string_view n){
    return s.name<n;
    });

  if(it!=sequences.end() && it->name==name) {
    sqHot = &(*it);
    return &(*it);
    }
  return nullptr;
  }

const Animation::Sequence *Animation::sequenceAsc(std::string_view name) const {
  for(auto& i:sequences)
    if(i.askName==name)
      return &i;
  return nullptr;
  }

void Animation::debug() const {
  for(auto& i:sequences)
    Log::d(i.name);
  }

std::string_view Animation::defaultMesh() const {
  if(!meshDef.name.empty() && !meshDef.disable_mesh)
    return meshDef.name;
  return "";
  }

Animation::Sequence& Animation::loadMAN(const zenkit::MdsAnimation& hdr, std::string_view name) {
  sequences.emplace_back(hdr,name);
  auto& ret = sequences.back();
  if(ret.data==nullptr) {
    ret.data = std::make_shared<AnimData>();
    Log::e("unable to load animation sequence: \"",name,"\"");
    }
  return ret;
  }

void Animation::setupIndex() {
  for(auto& r:ref) {
    Sequence ani;
    for(auto& s:sequences)
      if(s.askName==r.alias)
        ani.data = s.data;

    if(ani.data==nullptr) {
      Log::d("alias not found: ",r.name," -> ",r.alias);
      continue;
      }

    ani.name     = r.name;
    ani.layer    = r.layer;
    ani.flags    = r.flags;
    ani.blendIn  = uint64_t(1000 * r.blend_in);
    ani.blendOut = uint64_t(1000 * r.blend_out);
    ani.reverse  = r.direction != zenkit::AnimationDirection::FORWARD;
    ani.next     = r.next;
    sequences.emplace_back(std::move(ani));
    }
  ref.clear();

  for(auto& sq:sequences) {
    for(auto& i:sq.name)
      i = char(std::toupper(i));
    for(auto& i:sq.next)
      i = char(std::toupper(i));
    }

  std::sort(sequences.begin(),sequences.end(),[](const Sequence& a,const Sequence& b){
    return a.name<b.name;
    });

  for(auto& s:sequences) {
    if(s.comb.size()==0)
      continue;
    for(size_t i=0;i<s.comb.size();++i) {
      string_frm name(s.askName, int(i+1));
      s.comb[i] = sequenceAsc(name);
      }
    }

  for(auto& i:sequences) {
    if((i.next==i.askName && !i.next.empty()) || i.next==i.name)
      i.animCls = Loop;
    if(i.data->hasComboWindow) {
      i.animCls = Transition;
      i.next    = "";
      }

    if(i.name.find("S_")==0)
      i.shortName = &i.name[2];
    if(i.name=="T_1HRUN_2_1H"   || i.name=="T_BOWRUN_2_BOW" ||
       i.name=="T_2HRUN_2_2H"   || i.name=="T_CBOWRUN_2_CBOW" ||
       i.name=="T_MAGRUN_2_MAG" || i.name=="T_FISTRUN_2_FIST")
      i.next = "";
    }

  for(auto& i:sequences) {
    i.nextPtr = sequence(i.next);
    i.owner   = this;
    }
  // for(auto& i:sequences)
  //   Log::i(i.name);
  }


Animation::Sequence::Sequence(const zenkit::MdsAnimation& hdr, std::string_view fname) {
  // The MAN file is large for common skeletons (HUMANS: 864 clips), while
  // the MDS record already has everything needed to build the animation
  // index.  Header metadata (real fps/frame count) and samples are loaded on
  // first use; this avoids thousands of VFS lookups and VDF opens at startup.
  data = std::make_shared<AnimData>();
  // setupIndex runs before the MAN is read. Index real clips as well as aliases.
  name       = hdr.name;
  askName    = hdr.name;
  layer      = hdr.layer;
  flags      = hdr.flags;
  blendIn    = uint64_t(1000*hdr.blend_in);
  blendOut   = uint64_t(1000*hdr.blend_out);
  next       = hdr.next;
  reverse    = hdr.direction != zenkit::AnimationDirection::FORWARD;

  data->firstFrame = uint32_t(hdr.first_frame);
  data->lastFrame  = uint32_t(hdr.last_frame);
  data->manFile    = std::string(fname);
  for(const auto& e:hdr.events)
    if(e.type==zenkit::MdsEventType::COMBO_WINDOW)
      data->hasComboWindow = !e.frames.empty();
  }

void Animation::AnimData::loadHeader() {
  headerLoaded = true;
  const double t0 = PortEngine::ogTimeMs();
  if(!manFile.empty()) {
    const auto* entry = PortEngine::ogFindVfs(manFile);
    if(entry!=nullptr) {
#ifdef __3DS__
      PortEngine::VfsTinyPrefetch tinyRead;
#endif
      auto reader = entry->open_read();
      ManHeader mh;
      if(readManHeader(reader.get(), mh)) {
        fpsRate   = mh.fps;
        numFrames = mh.frameCount;
        nodeCount = mh.nodeCount;
        posMin    = mh.posMin;
        posScale  = mh.posScale;
        headerValid = true;
        }
      }
    }
  setupEvents(fpsRate);
  if(!headerValid) {
    motionLoaded = true;
    return;
    }
  totalTimeMs = fpsRate>0.f ? float(numFrames)*1000.f/fpsRate : 0.f;
  ++PortEngine::loadStats().manOpen.count;
  PortEngine::loadStats().manOpen.ms += PortEngine::ogTimeMs() - t0;
  }

Animation::AnimData::~AnimData() {
  auto& slot = motionSlot(this);
  if(slot.track==this)
    slot.track = nullptr;
  unlinkSamples();
  }

void Animation::AnimData::unlinkSamples() {
  if(newer==nullptr && newest!=this)
    return;
  if(newer) newer->older = older; else newest = older;
  if(older) older->newer = newer; else oldest = newer;
  newer = older = nullptr;
  residentBytes -= sampleCount*sizeof(PackedSample);
  }

void Animation::AnimData::trimSamples(size_t incoming) {
  while(oldest!=nullptr && residentBytes+incoming>768u*1024u) {
    auto* victim = oldest;
    victim->unlinkSamples();
    victim->pages.clear();
    victim->sampleCount = 0;
    }
  }

zenkit::AnimationSample Animation::AnimData::sample(size_t index) const {
  const auto& p = pages[index/pageSize][index%pageSize];
  zenkit::AnimationSample ret{};
  auto& q = ret.rotation;
  const float scale = (1.f/65535.f)*2.1f;
  q.x = (float(p[0])-32767.f)*scale;
  q.y = (float(p[1])-32767.f)*scale;
  q.z = (float(p[2])-32767.f)*scale;
  const float len = q.x*q.x + q.y*q.y + q.z*q.z;
  if(len>1.f) {
    const float inv = 1.f/std::sqrt(len);
    q.x *= inv;
    q.y *= inv;
    q.z *= inv;
    q.w = 0.f;
    } else {
    q.w = std::sqrt(1.f-len);
    }
  ret.position.x = float(p[3])*posScale+posMin;
  ret.position.y = float(p[4])*posScale+posMin;
  ret.position.z = float(p[5])*posScale+posMin;
  return ret;
  }

void Animation::AnimData::loadRoot() {
  if(motionLoaded)
    return;
  const double t0 = PortEngine::ogTimeMs();
  const auto* entry = manFile.empty() ? nullptr : PortEngine::ogFindVfs(manFile);
  if(entry==nullptr) {
    ensureHeader();
    motionLoaded = true;
    return;
    }
  auto reader = entry->open_read();
  ManHeader mh;
  if(!readManHeader(reader.get(),mh))
    return;
  if(!headerLoaded) {
    headerLoaded = true;
    fpsRate    = mh.fps;
    numFrames  = mh.frameCount;
    nodeCount  = mh.nodeCount;
    posMin     = mh.posMin;
    posScale   = mh.posScale;
    headerValid = true;
    setupEvents(fpsRate);
    totalTimeMs = fpsRate>0.f ? float(numFrames)*1000.f/fpsRate : 0.f;
    }
  if(!headerValid || numFrames==0 || nodeCount==0) {
    motionLoaded = true;
    return;
    }
  const uint64_t stride = uint64_t(nodeCount)*sizeof(PackedSample);
  while(!reader->eof()) {
    const auto type = ManChunkType(reader->read_ushort());
    const auto bytes = reader->read_uint();
    if(type!=ManChunkType::SAMPLES) {
      const auto start = reader->tell();
      reader->seek(bytes,zenkit::Whence::CUR);
      if(reader->tell()-start!=bytes)
        return;
      continue;
      }
    const uint64_t count = uint64_t(nodeCount)*numFrames;
    const uint64_t prefix = 4+uint64_t(nodeCount)*4;
    if(count==0 || prefix>bytes || count>(bytes-prefix)/sizeof(PackedSample))
      return;
    (void)reader->read_uint(); // checksum
    std::vector<uint32_t> ids(nodeCount);
    for(auto& id:ids) {
      id = reader->read_uint();
      if(reader->eof())
        return;
      }
    if(ids[0]!=0) {
      motionLoaded = true;
      return;
      }
    Vec3 first = {};
    Vec3 last  = {};
    Vec3 move  = {};
    std::vector<Vec3> track(numFrames>0 ? numFrames-1 : 0);
    bool moveFlag = false;
    uint16_t raw[6] = {};
    const auto readPos = [&](Vec3& out) -> bool {
      if(reader->read(raw,sizeof(raw))!=sizeof(raw))
        return false;
      out.x = float(raw[3])*posScale+posMin;
      out.y = float(raw[4])*posScale+posMin;
      out.z = float(raw[5])*posScale+posMin;
      return true;
      };
    for(uint32_t fr=0; fr<numFrames; ++fr) {
      Vec3 p = {};
      if(!readPos(p))
        return;
      if(fr==0) {
        first = p;
        translate = p;
        }
      else if(fr<numFrames-1) {
        const Vec3 d = {p.x-first.x,p.y-first.y,p.z-first.z};
        track[fr] = d;
        if(!(std::fabs(d.x)<3.0f && std::fabs(d.y)<3.0f && std::fabs(d.z)<3.0f))
          moveFlag = true;
        }
      else {
        move.x = p.x-first.x;
        move.y = p.y-first.y;
        move.z = p.z-first.z;
        }
      if(fr+1<numFrames)
        reader->seek(ssize_t(stride-sizeof(raw)),zenkit::Whence::CUR);
      }
    nodeIndex = std::move(ids);
    tr         = std::move(track);
    moveTr     = move;
    hasMoveTr  = moveFlag;
    updateStillFlag();
    motionLoaded = true;
    break;
    }
  const double elapsed = PortEngine::ogTimeMs() - t0;
  ++PortEngine::loadStats().manSamples.count;
  PortEngine::loadStats().manSamples.ms += elapsed;
#ifdef __3DS__
  if(elapsed>=1.0 && !gPreloadRootMotion)
    PortEngine::ogDiag("runtime.manload ms=%.2f file=%s frames=%u nodes=%u bytes=%u motion=1 resident=%u",
                       elapsed,manFile.c_str(),unsigned(numFrames),unsigned(nodeIndex.size()),
                       unsigned((numFrames>0 ? numFrames-1 : 0)*sizeof(Vec3)),unsigned(residentBytes));
#endif
  }

void Animation::AnimData::ensureSamples(bool forMotion) {
  if(newest==this)
    return;
  if(sampleCount==0) {
    if(motionLoaded && nodeIndex.empty())
      return;
    const double t0 = PortEngine::ogTimeMs();
    const auto* entry = manFile.empty() ? nullptr : PortEngine::ogFindVfs(manFile);
    if(entry==nullptr) {
      ensureHeader();
      motionLoaded = true;
      return;
      }
    auto reader = entry->open_read();
    ManHeader mh;
    if(!readManHeader(reader.get(),mh))
      return;
    if(!headerLoaded) {
      headerLoaded = true;
      fpsRate    = mh.fps;
      numFrames  = mh.frameCount;
      nodeCount  = mh.nodeCount;
      posMin     = mh.posMin;
      posScale   = mh.posScale;
      headerValid = true;
      setupEvents(fpsRate);
      totalTimeMs = fpsRate>0.f ? float(numFrames)*1000.f/fpsRate : 0.f;
      }
    while(!reader->eof()) {
      const auto type = ManChunkType(reader->read_ushort());
      const auto bytes = reader->read_uint();
      if(type!=ManChunkType::SAMPLES) {
        const auto start = reader->tell();
        reader->seek(bytes,zenkit::Whence::CUR);
        if(reader->tell()-start!=bytes)
          return;
        continue;
        }
      const uint64_t count = uint64_t(nodeCount)*numFrames;
      const uint64_t prefix = 4+uint64_t(nodeCount)*4;
      if(count==0 || prefix>bytes || count>(bytes-prefix)/sizeof(PackedSample))
        return;
      trimSamples(size_t(count)*sizeof(PackedSample));
      (void)reader->read_uint(); // checksum
      nodeIndex.resize(nodeCount);
      for(auto& id:nodeIndex)
        id = reader->read_uint();
      pages.clear();
      for(size_t i=0;i<count;i+=pageSize) {
        const size_t n = std::min(pageSize,size_t(count)-i);
        auto page = std::make_unique<PackedSample[]>(n);
        if(reader->read(page.get(),n*sizeof(PackedSample))!=n*sizeof(PackedSample)) {
          pages.clear();
          return;
          }
        pages.push_back(std::move(page));
        }
      sampleCount = size_t(count);
      break;
      }
    if(sampleCount==0)
      return;
    if(!motionLoaded) {
      setupMoveTr();
      updateStillFlag();
      motionLoaded = true;
      }
    const double elapsed = PortEngine::ogTimeMs() - t0;
    ++PortEngine::loadStats().manSamples.count;
    PortEngine::loadStats().manSamples.ms += elapsed;
#ifdef __3DS__
    if(elapsed>=1.0)
      PortEngine::ogDiag("runtime.manload ms=%.2f file=%s frames=%u nodes=%u bytes=%u motion=%u resident=%u",
                         elapsed,manFile.c_str(),unsigned(numFrames),unsigned(nodeIndex.size()),
                         unsigned(sampleCount*sizeof(PackedSample)),unsigned(forMotion),
                         unsigned(residentBytes));
#endif
    }

  // NPC ticks need the root track and node IDs even when the pose is offscreen.
  // Only the full per-bone samples compete for the 3DS pose cache.
  unlinkSamples();
  older = newest;
  if(newest) newest->newer = this; else oldest = this;
  newest = this;
  residentBytes += sampleCount*sizeof(PackedSample);
  }

float Animation::Sequence::atkTotalTime(uint16_t comboLen) const {
  data->ensureHeader();
  if(comboLen<data->defHitEnd.size()) {
    uint64_t time = data->defHitEnd[comboLen];
    return float(time);
    }
  return data->totalTimeMs;
  }

bool Animation::Sequence::isInComboWindow(uint64_t t, uint16_t comboLen) const {
  data->ensureHeader();
  uint16_t id = uint16_t(comboLen*2u);
  return (data->defWindow[id+0]<t && t<=data->defWindow[id+1]);
  }

bool Animation::Sequence::isDefParWindow(uint64_t t) const {
  data->ensureHeader();
  if(data->defParFrame.size()!=2)
    return false;
  return data->defParFrame[0]<=t && t<data->defParFrame[1];
  }

bool Animation::Sequence::isDefWindow(uint64_t t) const {
  data->ensureHeader();
  for(size_t i=0;i+1<data->defWindow.size();i+=2) {
    if(data->defWindow[i+0]<=t && t<data->defWindow[i+1])
      return true;
    }
  return false;
  }

bool Animation::Sequence::isAttackAnim() const {
  for(auto& e:data->events)
    if(e.type == zenkit::MdsEventType::OPTIMAL_FRAME)
      return true;
  return false;
  }

bool Animation::Sequence::isPrehit(uint64_t sTime, uint64_t now) const {
  data->ensureHeader();
  auto& d         = *data;
  auto  numFrames = d.numFrames;
  if(numFrames==0)
    return false;

  int64_t frame = int64_t(float(now-sTime)*d.fpsRate/1000.f);

  for(auto& e:data->events)
    if(e.type == zenkit::MdsEventType::OPTIMAL_FRAME)
      for(auto i : e.frames)
        if(int64_t(i) > frame)
          return true;
  return false;
  }

bool Animation::Sequence::extractFrames(uint64_t& frameA,uint64_t& frameB,bool& invert,uint64_t barrier, uint64_t sTime, uint64_t now) const {
  data->ensureHeader();
  auto& d         = *data;
  auto  numFrames = d.numFrames;
  if(numFrames==0)
    return false;

  float fpsRate = d.fpsRate;
  frameA  = uint64_t(float(barrier-sTime)*fpsRate/1000.f);
  frameB  = uint64_t(float(now    -sTime)*fpsRate/1000.f);

  if(frameA==frameB)
    return false;

  if(animCls==Animation::Loop){
    frameA%=numFrames;
    frameB%=numFrames;
    } else {
    frameA = std::min<uint64_t>(frameA,numFrames);
    frameB = std::min<uint64_t>(frameB,numFrames);
    }

  if(reverse) {
    frameA = numFrames-frameA;
    frameB = numFrames-frameB;
    std::swap(frameA,frameB);
    }

  invert = (frameB<frameA);
  if(invert)
    std::swap(frameA,frameB);
  return true;
  }

void Animation::Sequence::processSfx(uint64_t barrier, uint64_t sTime, uint64_t now, Npc* npc, Interactive* mob) const {
  if(data->sfx.empty() && (npc==nullptr || data->gfx.empty()))
    return;
  uint64_t frameA=0,frameB=0;
  bool     invert=false;
  if(!extractFrames(frameA,frameB,invert,barrier,sTime,now))
    return;

  auto& d = *data;
  for(auto& i:d.sfx) {
    uint64_t fr = frameClamp(i.frame,d.firstFrame,d.numFrames,d.lastFrame);
    if(((frameA<=fr && fr<frameB) ^ invert) || i.frame==int32_t(d.lastFrame)) {
      if(npc!=nullptr)
        npc->emitSoundEffect(i.name,i.range,i.empty_slot);
      if(mob!=nullptr)
        mob->emitSoundEffect(i.name,i.range,i.empty_slot);
      }
    }
  if(npc!=nullptr && !npc->isInAir()) {
    for(auto& i:d.gfx){
      uint64_t fr = frameClamp(i.frame,d.firstFrame,d.numFrames,d.lastFrame);
      if((frameA<=fr && fr<frameB) ^ invert)
        npc->emitSoundGround(i.name, i.range, i.empty_slot);
      }
    }
  }

void Animation::Sequence::processPfx(uint64_t barrier, uint64_t sTime, uint64_t now, MdlVisual& visual, World& world) const {
  if(data->pfx.empty())
    return;

  uint64_t frameA=0,frameB=0;
  bool     invert=false;
  if(!extractFrames(frameA,frameB,invert,barrier,sTime,now))
    return;

  auto& d = *data;
  if(invert) {
    //NOTE: carefull with ordering, in new loop:
    //  first finish event of current frame, then start events of the next one
    for(auto& i:d.pfx) {
      uint64_t fr = frameClamp(i.frame,d.firstFrame,d.numFrames,d.lastFrame);
      if(!(fr<frameB))
        processPfx(i, visual, world);
      }
    for(auto& i:d.pfx) {
      uint64_t fr = frameClamp(i.frame,d.firstFrame,d.numFrames,d.lastFrame);
      if(!(frameA<=fr))
        processPfx(i, visual, world);
      }
    } else {
    for(auto& i:d.pfx) {
      uint64_t fr = frameClamp(i.frame,d.firstFrame,d.numFrames,d.lastFrame);
      if(frameA<=fr && fr<frameB)
        processPfx(i, visual, world);
      }
    }
  }

void Animation::Sequence::processPfx(const MdsParticleEffect& p, MdlVisual& visual, World& world) const {
  if(p.pfxStop) {
    visual.stopEffect(p.index);
    }
  else if(!p.name.empty()) {
    Effect e(world.addPfxView(p.name), p.position);
    e.setActive(true);
    visual.startEffect(world, std::move(e), p.index, false);
    }
  }

void Animation::Sequence::processEvents(uint64_t barrier, uint64_t sTime, uint64_t now, EvCount& ev) const {
  uint64_t frameA=0,frameB=0;
  bool     invert=false;
  if(!extractFrames(frameA,frameB,invert,barrier,sTime,now))
    return;

  auto& d       = *data;
  float fpsRate = d.fpsRate;

  for(auto& e:d.events) {
    if(e.type == zenkit::MdsEventType::OPTIMAL_FRAME) {
      for(auto i:e.frames) {
        uint64_t fr = frameClamp(i,d.firstFrame,d.numFrames,d.lastFrame);
        if((frameA<=fr && fr<frameB) ^ invert)
          processEvent(e,ev,uint64_t(float(fr)*1000.f/fpsRate)+sTime);
        }
      } else {
      uint64_t fr = frameClamp(e.frame,d.firstFrame,d.numFrames,d.lastFrame);
      if((frameA<=fr && fr<frameB) ^ invert)
        processEvent(e,ev,uint64_t(float(fr)*1000.f/fpsRate)+sTime);
      }
    }

  for(auto& i:d.gfx){
    uint64_t fr = frameClamp(i.frame,d.firstFrame,d.numFrames,d.lastFrame);
    if((frameA<=fr && fr<frameB) ^ invert)
      ev.groundSounds++;
    }

  for(auto& i:d.mmStartAni){
    uint64_t fr = frameClamp(i.frame,d.firstFrame,d.numFrames,d.lastFrame);
    if((frameA<=fr && fr<frameB) ^ invert) {
      EvMorph e;
      e.anim = i.animation;
      e.node = i.node;
      ev.morph.push_back(e);
      }
    }
  }

void Animation::Sequence::processEvent(const zenkit::MdsEventTag& e, Animation::EvCount &ev, uint64_t time) {
  switch(e.type) {
    case zenkit::MdsEventType::OPTIMAL_FRAME:
      ev.def_opt_frame++;
      break;
    case zenkit::MdsEventType::SET_FIGHT_MODE:
      ev.weaponCh = e.fight_mode;
      break;
    case zenkit::MdsEventType::ITEM_CREATE:
    case zenkit::MdsEventType::ITEM_EXCHANGE:{
      EvTimed ex;
      ex.def     = e.type;
      ex.item    = e.item;
      ex.slot[0] = e.slot;
      ex.time    = time;
      ev.timed.push_back(ex);
      break;
      }
    case zenkit::MdsEventType::ITEM_INSERT:
    case zenkit::MdsEventType::ITEM_REMOVE:
    case zenkit::MdsEventType::ITEM_DESTROY:
    case zenkit::MdsEventType::ITEM_PLACE: {
      EvTimed ex;
      ex.def     = e.type;
      ex.slot[0] = e.slot;
      ex.time    = time;
      ev.timed.push_back(ex);
      break;
      }
    case zenkit::MdsEventType::MUNITION_PLACE:
    case zenkit::MdsEventType::MUNITION_REMOVE: {
      EvTimed ex;
      ex.def     = e.type;
      ex.slot[0] = e.slot;
      ex.time    = time;
      ev.timed.push_back(ex);
      break;
      }
    case zenkit::MdsEventType::MESH_SWAP: {
      EvTimed ex;
      ex.def     = e.type;
      ex.slot[0] = e.slot;
      ex.slot[1] = e.slot2;
      ex.time    = time;
      ev.timed.push_back(ex);
      break;
      }
    case zenkit::MdsEventType::TORCH_DRAW:
    case zenkit::MdsEventType::TORCH_INVENTORY:
    case zenkit::MdsEventType::TORCH_DROP: {
      EvTimed ex;
      ex.def     = e.type;
      ex.slot[0] = e.slot;
      ex.time    = time;
      ev.timed.push_back(ex);
      break;
      }
    default:
      break;
    }
  }

Tempest::Vec3 Animation::Sequence::speed(uint64_t at, uint64_t dt) const {
  auto&      slot  = motionSlot(data.get());
  const bool clamp = animCls == Transition && !isFly();
  if(slot.track!=data.get() || slot.at!=at || slot.dt!=dt || slot.clamp!=clamp) {
    const auto a = translateXZ(at);
    const auto b = translateXZ(at + dt);
    slot = {data->motionLoaded ? data.get() : nullptr, at, dt, b - a, clamp};
    }
  return reverse ? -slot.delta : slot.delta;
  }

Tempest::Vec3 Animation::Sequence::translateXZ(uint64_t at) const {
  data->ensureMotion();
  auto&    d         = *data;
  uint32_t numFrames = d.numFrames;
  if(numFrames==0 || d.tr.size()==0)
    return Tempest::Vec3();

  if(animCls==Transition && !isFly()){
    uint64_t all=uint64_t(totalTime());
    if(at>all)
      at = all;
    }

  float    fr     = float(data->fpsRate*float(at))/1000.f;
  // Avoid fmod and 64-bit software division on ARM for ordinary clip times.
  // The next sample is adjacent unless this step wraps the root-motion track.
  if(fr>=0.f && fr<4294967296.f) {
    const uint32_t frame = uint32_t(fr);
    const uint32_t count = uint32_t(d.tr.size());
    // Root-only clips can be sampled long after they started. Compute the
    // exact cycle directly instead of advancing from a cached reciprocal.
    const uint32_t loop  = frame < count ? 0u : frame / count;
    const uint32_t index = frame - loop * count;
    const bool     wrap  = index+1==count;
    auto pA = d.tr[index] + d.moveTr*float(loop);
    auto pB = d.tr[wrap ? 0 : index+1] + d.moveTr*float(loop+uint32_t(wrap));
    return pA + (pB-pA)*(fr-float(frame));
    }
  float    a      = std::fmod(fr,1.f);
  uint64_t frameA = uint64_t(fr);
  uint64_t frameB = frameA+1;

  auto  mA = frameA/d.tr.size();
  auto  pA = d.tr[size_t(frameA%d.tr.size())];

  auto  mB = frameB/d.tr.size();
  auto  pB = d.tr[size_t(frameB%d.tr.size())];

  pA += d.moveTr*float(mA);
  pB += d.moveTr*float(mB);

  Tempest::Vec3 p = pA + (pB-pA)*a;
  return p;
  }

void Animation::Sequence::schemeName(char scheme[64]) const {
  scheme[0] = '\0';
  for(size_t i=0, r=0; i<name.size(); ++i) {
    if(name[i]=='_') {
      for(i++;i<name.size() && r<63;++i) {
        if(name[i]=='_')
          break;
        scheme[r] = name[i];
        ++r;
        }
      scheme[r] = '\0';
      break;
      }
    }
  }

void Animation::AnimData::updateStillFlag() {
  alwaysStill = false;
  if(!hasMoveTr)
    return;
  if(fpsRate <= 0.f || tr.empty()) {
    alwaysStill = true;
    return;
    }
  float maxAdj = 0.f;
  for(size_t i=1;i<tr.size();++i) {
    const auto d = tr[i]-tr[i-1];
    maxAdj = std::max(maxAdj,std::max(std::fabs(d.x),std::max(std::fabs(d.y),std::fabs(d.z))));
    }
  const auto wrap = tr[0]+moveTr-tr[tr.size()-1];
  maxAdj = std::max(maxAdj,std::max(std::fabs(wrap.x),std::max(std::fabs(wrap.y),std::fabs(wrap.z))));
  const float frames = 50.f*fpsRate*0.001f;
  alwaysStill = maxAdj*frames < 0.95f;
  }

void Animation::AnimData::setupMoveTr() {
  size_t sz = nodeIndex.size();
  if(sz==0)
    return;

  if(nodeIndex[0]!=0)
    return;

  if(0<sampleCount && sz<=sampleCount) {
    const auto a = sample(0).position;
    const auto b = sample(sampleCount-sz).position;
    moveTr.x = b.x-a.x;
    moveTr.y = b.y-a.y;
    moveTr.z = b.z-a.z;

    tr.resize(sampleCount/sz - 1);
    for(size_t i=0, r=0; r<tr.size(); i+=sz,++r) {
      auto& p  = tr[r];
      const auto bi = sample(i).position;
      p.x = bi.x-a.x;
      p.y = bi.y-a.y;
      p.z = bi.z-a.z;
      }
    // Idle/breathing clips often sway the root by 1-2 cm; treating that as
    // root motion made every standing NPC evaluate animation speed each tick.
    // Real locomotion clips move tens of centimetres.
    static const float eps = 3.0f;
    for(auto& i:tr) {
      if(std::fabs(i.x)<eps && std::fabs(i.y)<eps && std::fabs(i.z)<eps)
        continue;
      hasMoveTr = true;
      break;
      }
    }

  if(0<sampleCount){
    const auto p = sample(0).position;
    translate.x = p.x;
    translate.y = p.y;
    translate.z = p.z;
    }
  }

void Animation::AnimData::setupEvents(float fpsRate) {
  if(fpsRate<=0.f)
    return;

  int hasOptFrame = std::numeric_limits<int>::max();
  for(size_t i=0; i<events.size(); ++i)
    if(events[i].type==zenkit::MdsEventType::OPTIMAL_FRAME) {
      hasOptFrame = std::min(hasOptFrame, events[i].frames[0]);
      }

  for(size_t i=0; i<events.size(); ++i)
    if(events[i].type==zenkit::MdsEventType::OPTIMAL_FRAME && events[i].frames[0]!=hasOptFrame) {
      events[i] = std::move(events.back());
      events.pop_back();
      }

  for(auto& r:events) {
    if(r.type==zenkit::MdsEventType::HIT_END)
      setupTime(defHitEnd,r.frames,fpsRate);
    if(r.type==zenkit::MdsEventType::PARRY_FRAME)
      setupTime(defParFrame,r.frames,fpsRate);
    if(r.type==zenkit::MdsEventType::COMBO_WINDOW)
      setupTime(defWindow,r.frames,fpsRate);
    }
  }
