#include "resources.h"
#include "port_engine.h"
#include "og_legacy.h"
#include "og_loadstats.h"
#include "og_diag.h"
#ifdef __3DS__
#include "og_vfs_3ds.h"
#endif

#include <cctype>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <Tempest/MemReader>
#include <Tempest/Pixmap>
#include <Tempest/Device>
#include <Tempest/Dir>
#include <Tempest/Application>
#include <Tempest/SoundEffect>
#include <Tempest/TextCodec>
#include <Tempest/Log>
#include <Tempest/Color>

#include <zenkit/MultiResolutionMesh.hh>
#include <zenkit/ModelHierarchy.hh>
#include <zenkit/Model.hh>
#include <zenkit/ModelScript.hh>
#include <zenkit/Material.hh>
#include <zenkit/Texture.hh>
#include <zenkit/addon/texcvt.hh>
#include <zenkit/Texture.hh>

#include "graphics/mesh/submesh/pfxemittermesh.h"
#include "graphics/mesh/submesh/packedmesh.h"
#include "graphics/mesh/skeleton.h"
#include "graphics/mesh/protomesh.h"
#include "graphics/mesh/animation.h"
#include "graphics/mesh/attachbinder.h"
#include "graphics/material.h"
#include "dmusic/directmusic.h"
#include "utils/fileext.h"
#include "utils/gthfont.h"

#include "gothic.h"
#include "utils/string_frm.h"

#include <dmusic.h>

using namespace Tempest;

Resources* Resources::inst=nullptr;

namespace PortEngine {

namespace {
struct CiHash {
	using is_transparent = void;
	size_t operator()(std::string_view s) const noexcept {
		size_t h = 1469598103934665603ull;
		for(unsigned char c : s) {
			h ^= size_t(std::tolower(c));
			h *= 1099511628211ull;
			}
		return h;
		}
	size_t operator()(const std::string& s) const noexcept { return operator()(std::string_view(s)); }
};

struct CiEq {
	using is_transparent = void;
	bool operator()(std::string_view a, std::string_view b) const noexcept {
		if(a.size()!=b.size())
			return false;
		for(size_t i=0; i<a.size(); ++i)
			if(std::tolower(static_cast<unsigned char>(a[i]))!=std::tolower(static_cast<unsigned char>(b[i])))
				return false;
		return true;
		}
};

std::mutex                                                     gVfsCacheSync;
std::unordered_map<std::string,const zenkit::VfsNode*,CiHash,CiEq> gVfsCache;
std::unordered_map<std::string_view,const zenkit::VfsNode*,CiHash,CiEq> gVfsNameIndex;
bool gVfsNameIndexBuilt = false;

void buildVfsNameIndex() {
	if(gVfsNameIndexBuilt) return;
	gVfsNameIndexBuilt = true;
	gVfsNameIndex.clear();
	std::vector<const zenkit::VfsNode*> stack;
	stack.push_back(&Resources::vdfsIndex().root());
	while(!stack.empty()) {
		const zenkit::VfsNode* node = stack.back();
		stack.pop_back();
		if(node->type()==zenkit::VfsNodeType::FILE) {
			gVfsNameIndex.emplace(node->name(),node);
			continue;
			}
		for(const auto& ch : node->children()) {
			gVfsNameIndex.emplace(ch.name(),&ch);
			if(ch.type()==zenkit::VfsNodeType::DIRECTORY)
				stack.push_back(&ch);
			}
		}
}

void ogClearVfsCache() {
	std::lock_guard<std::mutex> g(gVfsCacheSync);
	gVfsCache.clear();
	gVfsNameIndex.clear();
	gVfsNameIndexBuilt = false;
}

const zenkit::VfsNode* ogFindVfs(std::string_view name) {
	LoadStats& st = loadStats();
	const double t0 = PortEngine::ogTimeMs();
	std::lock_guard<std::mutex> g(gVfsCacheSync);
	++st.vfsFind.count;
	auto it = gVfsCache.find(name);
	if(it!=gVfsCache.end()) {
		++st.vfsHit.count;
		st.vfsFind.ms += PortEngine::ogTimeMs() - t0;
		return it->second;
		}
	buildVfsNameIndex();
	const zenkit::VfsNode* node = nullptr;
	auto idx = gVfsNameIndex.find(name);
	if(idx!=gVfsNameIndex.end())
		node = idx->second;
	gVfsCache.emplace(std::string(name),node);
	st.vfsFind.ms += PortEngine::ogTimeMs() - t0;
	return node;
}

} // namespace PortEngine

namespace {

uint64_t texKeyHash(std::string_view s) {
  uint64_t h = 1469598103934665603ull;
  for(unsigned char c : s) {
    h ^= uint64_t(c);
    h *= 1099511628211ull;
    }
  return h;
}

// Small direct-mapped hot caches in front of texCache. The canonical cache is
// keyed by std::string, so every hit used to allocate/copy the name string and
// hash it in unordered_map. Material loads hit the same names thousands of
// times (one per NPC body/head submesh).
struct TexNameSlot {
  uint64_t hash = 0;
  bool     valid = false;
  std::string name;
  const Tempest::Texture2d* tex = nullptr;
  };
struct TexVarSlot {
  uint64_t hash = 0;
  int32_t  iv = 0, ic = 0;
  bool     valid = false;
  std::string name;
  const Tempest::Texture2d* tex = nullptr;
  };
struct MeshSlot {
  uint64_t hash = 0;
  bool     valid = false;
  std::string name;
  ProtoMesh* mesh = nullptr;
  };
struct SkelSlot {
  uint64_t hash = 0;
  bool     valid = false;
  std::string name;
  const Skeleton* skel = nullptr;
  };
struct AnimSlot {
  uint64_t hash = 0;
  bool     valid = false;
  std::string name;
  const Animation* anim = nullptr;
  };
struct MatSlot {
  uint64_t hash = 0;
  bool     valid = false;
  std::string name, texture;
  uint32_t fpsBits = 0, mapDirXBits = 0, mapDirYBits = 0, waveAmpBits = 0;
  uint8_t  group = 0, alphaFunc = 0, animMapMode = 0, waveMode = 0;
  uint8_t  r = 0, g = 0, b = 0, a = 0;
  bool     envMap = false, alphaTest = false;
  Material mat;
  };
TexNameSlot gTexNameCache[128];
TexVarSlot  gTexVarCache[128];
MeshSlot    gMeshCache[256];
SkelSlot    gSkelCache[64];
AnimSlot    gAnimCache[128];
MatSlot     gMatCache[256];

void clearLookupCaches() {
  for(auto& s:gTexNameCache) { s.valid=false; s.tex=nullptr; s.name.clear(); }
  for(auto& s:gTexVarCache)  { s.valid=false; s.tex=nullptr; s.name.clear(); }
  for(auto& s:gMeshCache)    { s.valid=false; s.mesh=nullptr; s.name.clear(); }
  for(auto& s:gSkelCache)    { s.valid=false; s.skel=nullptr; s.name.clear(); }
  for(auto& s:gAnimCache)    { s.valid=false; s.anim=nullptr; s.name.clear(); }
  for(auto& s:gMatCache)     { s.valid=false; s.name.clear(); s.texture.clear(); s.mat=Material(); }
  }

uint32_t floatBits(float f) {
  uint32_t u = 0;
  std::memcpy(&u,&f,sizeof(u));
  return u;
  }

void mix64(uint64_t& h, uint64_t v) {
  h ^= v + 0x9e3779b97f4a7c15ull + (h<<6) + (h>>2);
  h *= 1099511628211ull;
  }

void mixStr(uint64_t& h, std::string_view s) {
  for(unsigned char c : s)
    h = (h ^ uint64_t(c)) * 1099511628211ull;
  h = (h ^ 0xffu) * 1099511628211ull;
  }

uint64_t matKeyHash(const zenkit::Material& m, bool enableAlphaTest) {
  uint64_t h = 1469598103934665603ull;
  mixStr(h, m.texture);
  mixStr(h, m.name);
  mix64(h, floatBits(m.texture_anim_fps));
  mix64(h, floatBits(m.texture_anim_map_dir.x));
  mix64(h, floatBits(m.texture_anim_map_dir.y));
  mix64(h, floatBits(m.wave_max_amplitude));
  mix64(h, uint64_t(m.group));
  mix64(h, uint64_t(m.alpha_func));
  mix64(h, uint64_t(m.texture_anim_map_mode));
  mix64(h, uint64_t(m.wave_mode));
  mix64(h, uint64_t(m.color.r) | (uint64_t(m.color.g)<<8) |
            (uint64_t(m.color.b)<<16) | (uint64_t(m.color.a)<<24));
  mix64(h, uint64_t(m.environment_mapping) | (uint64_t(enableAlphaTest)<<1));
  return h;
  }

bool matSame(const MatSlot& s, const zenkit::Material& m, bool enableAlphaTest) {
  return s.group==uint8_t(m.group) && s.alphaFunc==uint8_t(m.alpha_func) &&
         s.animMapMode==uint8_t(m.texture_anim_map_mode) && s.waveMode==uint8_t(m.wave_mode) &&
         s.r==m.color.r && s.g==m.color.g && s.b==m.color.b && s.a==m.color.a &&
         s.fpsBits==floatBits(m.texture_anim_fps) &&
         s.mapDirXBits==floatBits(m.texture_anim_map_dir.x) &&
         s.mapDirYBits==floatBits(m.texture_anim_map_dir.y) &&
         s.waveAmpBits==floatBits(m.wave_max_amplitude) &&
         s.envMap==m.environment_mapping && s.alphaTest==enableAlphaTest &&
         s.name.size()==m.name.size() && (m.name.empty() || std::memcmp(s.name.data(),m.name.data(),m.name.size())==0) &&
         s.texture.size()==m.texture.size() && (m.texture.empty() || std::memcmp(s.texture.data(),m.texture.data(),m.texture.size())==0);
  }

size_t appendDec(char* out, size_t at, size_t cap, int32_t v) {
  char tmp[16];
  size_t n = 0;
  uint32_t u = v<0 ? uint32_t(-int64_t(v)) : uint32_t(v);
  do {
    tmp[n++] = char('0' + (u%10u));
    u /= 10u;
    } while(u!=0);
  if(v<0 && at<cap)
    out[at++] = '-';
  while(n!=0 && at<cap)
    out[at++] = tmp[--n];
  return at;
  }

// Equivalent to the old emplaceTag + snprintf("V%d"/"C%d") sequence: replace
// the first "_V0" with "_V<iv>" and the first "_C0" with "_C<ic>".
size_t formatTextureVariant(std::string_view name, int32_t iv, int32_t ic, char* out, size_t cap) {
  size_t at = 0;
  bool canV = true, canC = true;
  for(size_t i=0; i<name.size(); ++i) {
    const char c = name[i];
    if(i>=1 && name[i-1]=='_' && i+1<name.size() && name[i+1]=='0') {
      if(c=='V' && canV) {
        if(at<cap) out[at++] = 'V';
        at = appendDec(out, at, cap, iv);
        ++i;
        canV = false;
        continue;
        }
      if(c=='C' && canC) {
        if(at<cap) out[at++] = 'C';
        at = appendDec(out, at, cap, ic);
        ++i;
        canC = false;
        continue;
        }
      }
    if(at<cap)
      out[at++] = c;
    }
  return at;
  }

} // namespace

#ifdef __3DS__
static bool loadLazyTextureDds3ds(const void* resolvedNode, std::vector<uint8_t>& out) {
  const auto* entry = static_cast<const zenkit::VfsNode*>(resolvedNode);
  if(entry==nullptr)
    return false;
  auto reader = entry->open_read();
  if(reader==nullptr)
    return false;
  try {
    if(FileExt::hasExt(entry->name(),"TEX")) {
      zenkit::Texture tex;
      tex.load(reader.get());
      auto dds = zenkit::to_dds(tex);
      out.resize(dds.size());
      if(!dds.empty())
        std::memcpy(out.data(), dds.data(), dds.size());
      } else {
      reader->seek(0, zenkit::Whence::END);
      const size_t sz = size_t(reader->tell());
      reader->seek(0, zenkit::Whence::BEG);
      out.resize(sz);
      if(sz!=0 && reader->read(out.data(), sz)!=sz)
        return false;
      }
    return true;
    }
  catch(...) {
    return false;
    }
  }
#endif

Resources::Resources(Tempest::Device &device)
  : dev(device) {
  inst=this;
  PortEngine::ogClearVfsCache();
  clearLookupCaches();

  static const uint16_t index[] = {
      0, 1, 2, 0, 2, 3,
      4, 6, 5, 4, 7, 6,
      1, 5, 2, 2, 5, 6,
      4, 0, 7, 7, 0, 3,
      3, 2, 7, 7, 2, 6,
      4, 5, 0, 0, 5, 1
    };
  cube = device.ibo(index, sizeof(index)/sizeof(index[0]));

  dxMusic.reset(new Dx8::DirectMusic());
  // G2
  dxMusic->addPath(Gothic::nestedPath({u"_work",u"Data",u"Music",u"newworld"},  Dir::FT_Dir));
  dxMusic->addPath(Gothic::nestedPath({u"_work",u"Data",u"Music",u"AddonWorld"},Dir::FT_Dir));
  // G1
  dxMusic->addPath(Gothic::nestedPath({u"_work",u"Data",u"Music",u"dungeon"},  Dir::FT_Dir));
  dxMusic->addPath(Gothic::nestedPath({u"_work",u"Data",u"Music",u"menu_men"}, Dir::FT_Dir));
  dxMusic->addPath(Gothic::nestedPath({u"_work",u"Data",u"Music",u"orchestra"},Dir::FT_Dir));
  // switch-build
  dxMusic->addPath(Gothic::nestedPath({u"_work",u"Data",u"Music"},Dir::FT_Dir));

  // 3DS textures are decoded by the port adapter; the legacy DDS scratch buffer
  // is unused and reserving 8 MB here starves the console heap.
  ddsBuf.reserve(1024);

  {
  Pixmap pm(1,1,TextureFormat::RGBA8);
  uint8_t* pix = reinterpret_cast<uint8_t*>(pm.data());
  pix[0]=255;
  pix[3]=255;
  fallback = device.texture(pm);
  }

  {
  Pixmap pm(1,1,TextureFormat::RGBA8);
  fbZero = device.texture(pm);
  }

  fbImg = device.image2d(TextureFormat::R32U,1,1);

  // Set up the DirectMusic loader
  DmResult rv = DmLoader_create(&dmLoader, DmLoader_DOWNLOAD);
  if(rv != DmResult_SUCCESS) {
    Log::e("Failed to created DmLoader object. Out of memory?");
    }

  DmLoader_addResolver(dmLoader, [](void* ctx, char const* name, size_t* len) -> void* {
      auto* node = PortEngine::ogFindVfs(name);

      if (node == nullptr) {
        return nullptr;
      }

      auto reader = node->open_read();

      reader->seek(0, zenkit::Whence::END);
      *len = reader->tell();

      reader->seek(0, zenkit::Whence::BEG);
      auto* bytes = static_cast<uint8_t *>(malloc(*len));
      reader->read(bytes, *len);

      return bytes;
      }, this);
  }

void Resources::mountVdfs(const std::vector<std::u16string>& vdfs) {
  PortEngine::ogClearVfsCache();
  std::vector<Archive> archives;
  for(auto& file:vdfs) {
    Archive ar;
    ar.name  = file;
    ar.time  = vdfTimestamp(ar.name);
    ar.ord   = uint16_t(archives.size());
    ar.isMod = FileExt::hasExt(file, u"mod");

    if(std::filesystem::file_size(ar.name)>0)
      archives.emplace_back(std::move(ar));
    }

  // addon archives first!
  std::stable_sort(archives.begin(),archives.end(),[](const Archive& a,const Archive& b){
    int aIsMod = a.isMod ? 1 : -1;
    int bIsMod = b.isMod ? 1 : -1;
    return std::make_tuple(aIsMod,a.time,int(a.ord)) >
           std::make_tuple(bIsMod,b.time,int(b.ord));
    });

  for(auto& i:archives) {
    try {
#ifdef __IOS__
      // causes OOM on iPhone7
      if(i.name.find(u"Speech")!=std::string::npos)
        continue;
#endif
      inst->gothicAssets.mount_disk(i.name, zenkit::VfsOverwriteBehavior::OLDER);
      }
    catch(const zenkit::VfsBrokenDiskError& err) {
      Log::e("unable to load archive: \"", TextCodec::toUtf8(i.name), "\", reason: ", err.what());
      }
    catch(const std::exception& err) {
      Log::e("unable to load archive: \"", TextCodec::toUtf8(i.name), "\", reason: ", err.what());
      }
    }
  PortEngine::ogClearVfsCache();
  }

void Resources::mountWork(const std::filesystem::path& path) {
  inst->gothicAssets.mkdir("/_work");
  inst->gothicAssets.mount_host(path, "/_work", zenkit::VfsOverwriteBehavior::NONE);
  PortEngine::ogClearVfsCache();
  }

void Resources::unloadAll() {
  device().waitIdle();

  std::lock_guard musicGuard(inst->musicSync);
  std::lock_guard<std::recursive_mutex> g(inst->sync);
#ifndef __3DS__
  inst->gothicAssets = zenkit::Vfs();
  PortEngine::ogClearVfsCache();
#endif
  clearLookupCaches();
  inst->texCache.clear();
  inst->pixCache.clear();
  inst->aniMeshCache.clear();
  inst->decalMeshCache.clear();
  inst->skeletonCache.clear();
  inst->animCache.clear();
  inst->bindCache.clear();
  inst->emiMeshCache.clear();
  inst->zenCache.clear();

  std::lock_guard<std::recursive_mutex> gf(inst->syncFont);
  inst->gothicFnt.clear();
  }

Resources::~Resources() {
  DmLoader_release(dmLoader);
  inst=nullptr;
  }

bool Resources::hasFile(std::string_view name) {
  std::lock_guard<std::recursive_mutex> g(inst->sync);
  return PortEngine::ogFindVfs(name) != nullptr;
  }

bool Resources::getFileData(std::string_view name, std::vector<uint8_t> &dat) {
  std::lock_guard<std::recursive_mutex> g(inst->sync);
  dat.clear();

  const auto* entry = PortEngine::ogFindVfs(name);
  if(entry==nullptr)
    return false;

  // TODO: This should return a buffer!
  auto reader = entry->open_read();

  reader->seek(0, zenkit::Whence::END);
  dat.resize(reader->tell());
  reader->seek(0, zenkit::Whence::BEG);
  reader->read(dat.data(), dat.size());

  return true;
  }

std::vector<uint8_t> Resources::getFileData(std::string_view name) {
  std::vector<uint8_t> data;
  getFileData(name,data);
  return data;
  }

std::unique_ptr<zenkit::Read> Resources::getFileBuffer(std::string_view name) {
  const auto* entry = PortEngine::ogFindVfs(name);
  if (entry == nullptr)
    throw std::runtime_error("failed to open resource: " + std::string{name});
  return entry->open_read();
  }

std::unique_ptr<zenkit::ReadArchive> Resources::openReader(std::string_view name, std::unique_ptr<zenkit::Read>& read) {
  const auto* entry = PortEngine::ogFindVfs(name);
  if(entry == nullptr)
    throw std::runtime_error("failed to open resource: " + std::string{name});
  auto buf = entry->open_read();
  if(buf == nullptr)
    throw std::runtime_error("failed to open resource: " + std::string{name});
  auto zen = zenkit::ReadArchive::from(buf.get());
  if(zen == nullptr)
    throw std::runtime_error("failed to open resource: " + std::string{name});
  read = std::move(buf);
  return zen;
  }

const char* Resources::renderer() {
  return inst->dev.properties().name;
  }

static Sampler implShadowSampler() {
  Tempest::Sampler smp;
  smp.setFiltration(Tempest::Filter::Nearest);
  smp.setClamping(Tempest::ClampMode::ClampToEdge);
  smp.anisotropic = false;
  return smp;
  }

const Sampler& Resources::shadowSampler() {
  static Tempest::Sampler smp = implShadowSampler();
  return smp;
  }

void Resources::detectVdf(std::vector<Archive>& ret, const std::u16string &root) {
  Dir::scan(root,[this,&root,&ret](const std::u16string& vdf, Dir::FileType t){
    if(t==Dir::FT_File) {
      auto file = root + vdf;
      Archive ar;
      ar.name  = root+vdf;
      ar.time  = vdfTimestamp(ar.name);
      ar.ord   = uint16_t(ret.size());
      ar.isMod = vdf.rfind(u".mod")==vdf.size()-4;

      if(std::filesystem::file_size(ar.name)>0)
        ret.emplace_back(std::move(ar));
      return;
      }

    // switch uses NX extension for language dependant stuff
    if(vdf.find(u".NX.")!=std::string::npos)
      return;

    if(t==Dir::FT_Dir && vdf!=u".." && vdf!=u".") {
      auto dir = root + vdf + u"/";
      detectVdf(ret,dir);
      }
    });
  }

const GthFont& Resources::dialogFont(const float scale) {
  return font("font_old_10_white.tga",FontType::Normal,scale);
  }

const GthFont& Resources::font(const float scale) {
  return font("font_old_10_white.tga",FontType::Normal,scale);
  }

const GthFont& Resources::font(Resources::FontType type, const float scale) {
  return font("font_old_10_white.tga",type,scale);
  }

const GthFont& Resources::font(std::string_view fname, FontType type, const float scale) {
  if(fname.empty())
    return font(scale);
  return inst->implLoadFont(fname, type, scale);
  }

const Texture2d& Resources::fallbackTexture() {
  return inst->fallback;
  }

const Texture2d &Resources::fallbackBlack() {
  return inst->fbZero;
  }

const Tempest::StorageImage& Resources::fallbackImage() {
  return inst->fbImg;
  }

const zenkit::Vfs& Resources::vdfsIndex() {
  return inst->gothicAssets;
  }

const Tempest::IndexBuffer<uint16_t>& Resources::cubeIbo() {
  return inst->cube;
  }

int64_t Resources::vdfTimestamp(const std::u16string& name) {
  enum {
    VDF_COMMENT_LENGTH   = 256,
    VDF_SIGNATURE_LENGTH = 16,
    };
  uint32_t count=0, timestamp=0;
  char sign[VDF_SIGNATURE_LENGTH]={};

  try {
    RFile fin(name);
    fin.seek(VDF_COMMENT_LENGTH);
    fin.read(sign,VDF_SIGNATURE_LENGTH);
    fin.read(&count,sizeof(count));
    fin.seek(4);
    fin.read(&timestamp,sizeof(timestamp));

    return int64_t(timestamp);
    }
  catch(...) {
    return -1;
    }
  }

Tempest::Texture2d* Resources::implLoadTexture(std::string_view cname, bool forceMips) {
  if(cname.empty())
    return nullptr;

  auto& st = PortEngine::loadStats();
  const uint64_t keyHash = texKeyHash(cname);
  TexNameSlot* slot = forceMips ? nullptr : &gTexNameCache[keyHash & 127u];
  if(slot!=nullptr && slot->valid && slot->hash==keyHash &&
     slot->name.size()==cname.size() &&
     (cname.empty() || std::memcmp(slot->name.data(), cname.data(), cname.size())==0)) {
    ++st.texHit.count;
    return const_cast<Texture2d*>(slot->tex);
    }

  //TODO: __cpp_lib_generic_unordered_lookup
  std::string name = std::string(cname);
  auto it=texCache.find(name);
  if(it!=texCache.end()) {
    ++st.texHit.count;
    Texture2d* ret = it->second.get();
    if(slot!=nullptr) {
      slot->valid = true;
      slot->hash  = keyHash;
      slot->name  = name;
      slot->tex   = ret;
      }
    return ret;
    }

  const double t0 = PortEngine::ogTimeMs();
  auto tex = implLoadTextureUncached(cname, forceMips);
  ++st.texMiss.count;
  st.texMiss.ms += PortEngine::ogTimeMs() - t0;
  if(!tex.isEmpty()) {
    std::unique_ptr<Texture2d> t{new Texture2d(std::move(tex))};
    Texture2d* ret=t.get();
    texCache[std::move(name)] = std::move(t);
    if(slot!=nullptr) {
      slot->valid = true;
      slot->hash  = keyHash;
      slot->name.assign(cname.data(), cname.size());
      slot->tex   = ret;
      }
    return ret;
    }
  texCache[std::move(name)] = nullptr;
  if(slot!=nullptr) {
    slot->valid = true;
    slot->hash  = keyHash;
    slot->name.assign(cname.data(), cname.size());
    slot->tex   = nullptr;
    }
  return nullptr;
  }

Texture2d Resources::implLoadTextureUncached(std::string_view name, bool forceMips) {
  if(name.empty())
    return Texture2d();

  if(FileExt::hasExt(name,"TGA")) {
    auto nameAlt = std::string(name);
    nameAlt.resize(nameAlt.size() + 2);
    std::memcpy(&nameAlt[0]+nameAlt.size()-6, "-C.TEX", 6);

    if(const auto* entry = PortEngine::ogFindVfs(nameAlt)) {
#ifdef __3DS__
      // The header has dimensions/format for Material::loadAlphaFunc and UI;
      // the compressed pixels are only read the first time the renderer
      // actually binds this texture. Most loaded materials are out of view
      // at startup and never pay for the VDF read or ETC1 lookup.
      bool lazyOk = false;
      uint32_t lw = 0, lh = 0, lfmt = 0;
      PortEngine::VfsTinyPrefetch tinyRead;
      try {
        auto hdr = entry->open_read();
        unsigned char b[20] = {};
        if(hdr!=nullptr && hdr->read(b,sizeof(b))==sizeof(b) &&
           b[0]=='Z' && b[1]=='T' && b[2]=='E' && b[3]=='X') {
          auto rd32 = [&](size_t o) -> uint32_t {
            return uint32_t(b[o]) | (uint32_t(b[o+1])<<8) |
                   (uint32_t(b[o+2])<<16) | (uint32_t(b[o+3])<<24);
            };
          const uint32_t ver = rd32(4);
          lfmt = rd32(8);
          lw   = rd32(12);
          lh   = rd32(16);
          lazyOk = (ver==0 && lw>0 && lh>0 && lw<=8192 && lh<=8192 && lfmt>=0x0Au && lfmt<=0x0Eu);
          }
        }
      catch(...) {
        lazyOk = false;
        }
      if(lazyOk) {
        Tempest::TextureFormat tf = Tempest::TextureFormat::RGBA8;
        if(lfmt==0x0Au) tf = Tempest::TextureFormat::DXT1;
        else if(lfmt==0x0Bu || lfmt==0x0Cu) tf = Tempest::TextureFormat::DXT3; // DXT2/DXT3
        else if(lfmt==0x0Du || lfmt==0x0Eu) tf = Tempest::TextureFormat::DXT5; // DXT4/DXT5
        return PortEngine::createLazyTexture3ds(entry, lw, lh, uint32_t(tf), &loadLazyTextureDds3ds);
        }
#endif
      zenkit::Texture tex;

      auto reader = entry->open_read();
      tex.load(reader.get());

      if(tex.format() == zenkit::TextureFormat::DXT1 ||
         tex.format() == zenkit::TextureFormat::DXT2 ||
         tex.format() == zenkit::TextureFormat::DXT3 ||
         tex.format() == zenkit::TextureFormat::DXT4 ||
         tex.format() == zenkit::TextureFormat::DXT5) {
        auto dds = zenkit::to_dds(tex);
#ifdef __3DS__
        return PortEngine::textureFromDds3ds(dds.data(), dds.size());
#else
        auto ddsRead = zenkit::Read::from(dds);

        return implLoadTextureUncached(name, *ddsRead, forceMips);
#endif
        } else {
        auto rgba = tex.as_rgba8(0);

        try {
          Tempest::Pixmap    pm(tex.width(), tex.height(), TextureFormat::RGBA8);
          std::memcpy(pm.data(), rgba.data(), rgba.size());
          return dev.texture(pm);
          }
        catch (...) {
          }
        }
      }
    }

  if(auto* entry = PortEngine::ogFindVfs(name)) {
    auto reader = entry->open_read();
    return implLoadTextureUncached(name, *reader, forceMips);
    }
  return Texture2d();
  }

Texture2d Resources::implLoadTextureUncached(std::string_view name, zenkit::Read& data, bool forceMips) {
  try {
    std::vector<uint8_t> raw;
    data.seek(0, zenkit::Whence::END);
    raw.resize(data.tell());
    data.seek(0, zenkit::Whence::BEG);
    data.read(raw.data(), raw.size());

#ifdef __3DS__
    (void)forceMips;
    return PortEngine::textureFromDds3ds(raw.data(), raw.size());
#else
    Tempest::MemReader rd((uint8_t*)raw.data(), raw.size());
    Tempest::Pixmap    pm(rd);

    const bool useMipmap = forceMips || (pm.mipCount()>1); // do not generate mips, if original texture has has none
    return dev.texture(pm, useMipmap);
#endif
    }
  catch(...){
    return Texture2d();
    }
  }

ProtoMesh* Resources::implLoadMesh(std::string_view name) {
  if(name.size()==0)
    return nullptr;

  auto& st   = PortEngine::loadStats();
  const uint64_t keyHash = texKeyHash(name);
  MeshSlot& slot = gMeshCache[keyHash & 255u];
  if(slot.valid && slot.hash==keyHash && slot.name.size()==name.size() &&
     std::memcmp(slot.name.data(), name.data(), name.size())==0) {
    ++st.meshHit.count;
    return slot.mesh;
    }

  auto cname = std::string(name);
  auto it    = aniMeshCache.find(cname);
  if(it!=aniMeshCache.end()) {
    ++st.meshHit.count;
    ProtoMesh* ret = it->second.get();
    slot.valid = true;
    slot.hash  = keyHash;
    slot.name  = cname;
    slot.mesh  = ret;
    return ret;
    }

  const double t0 = PortEngine::ogTimeMs();
  auto  t   = implLoadMeshMain(cname);
  ++st.meshMiss.count;
  st.meshMiss.ms += PortEngine::ogTimeMs() - t0;
  auto  ret = t.get();
  aniMeshCache[cname] = std::move(t);
  slot.valid = true;
  slot.hash  = keyHash;
  slot.name  = cname;
  slot.mesh  = ret;
  if(ret==nullptr)
    Log::e("unable to load mesh \"",cname,"\"");
  return ret;
  }

std::unique_ptr<ProtoMesh> Resources::implLoadMeshMain(std::string name) {
  auto& st = PortEngine::loadStats();
  auto bump = [&](PortEngine::LoadStat& s, double t0) {
    ++s.count;
    s.ms += PortEngine::ogTimeMs() - t0;
    };

  if(FileExt::hasExt(name,"3DS")) {
    FileExt::exchangeExt(name,"3DS","MRM");

    const auto* entry = PortEngine::ogFindVfs(name);
    if(entry == nullptr)
      return nullptr;

    zenkit::MultiResolutionMesh zmsh;

    const double tParse = PortEngine::ogTimeMs();
    auto reader = entry->open_read();
    zmsh.load(reader.get());
    bump(st.meshParse, tParse);

    if(zmsh.sub_meshes.empty())
      return nullptr;

    const double tBuild = PortEngine::ogTimeMs();
    PackedMesh packed(zmsh,PackedMesh::PK_Visual);
    std::unique_ptr<ProtoMesh> ret{new ProtoMesh(std::move(packed),name)};
    bump(st.meshBuild, tBuild);
    return ret;
    }

  if(FileExt::hasExt(name,"MMS") || FileExt::hasExt(name,"MMB")) {
    FileExt::exchangeExt(name,"MMS","MMB");

    const auto* entry = PortEngine::ogFindVfs(name);
    if(entry == nullptr)
      throw std::runtime_error("failed to open resource: " + name);

    zenkit::MorphMesh zmm;
    const double tParse = PortEngine::ogTimeMs();
    auto reader = entry->open_read();
    zmm.load(reader.get());
    bump(st.meshParse, tParse);

    if(zmm.mesh.sub_meshes.empty())
      return nullptr;

    const double tBuild = PortEngine::ogTimeMs();
    PackedMesh packed(zmm.mesh,PackedMesh::PK_VisualMorph);
    std::unique_ptr<ProtoMesh> ret{new ProtoMesh(std::move(packed),zmm.animations,name)};
    bump(st.meshBuild, tBuild);
    return ret;
    }

  if(FileExt::hasExt(name,"MDS")) {
    auto anim = Resources::loadAnimation(name);
    if(anim==nullptr)
      return nullptr;

    auto mesh   = std::string(anim->defaultMesh());

    FileExt::exchangeExt(mesh,nullptr,"MDM") ||
    FileExt::exchangeExt(mesh,"ASC",  "MDM");

    auto mdhName = std::string(anim->defaultMesh());
    if(mdhName.empty())
      mdhName = name;
    FileExt::assignExt(mdhName,"MDH");

    if(const auto* entryMdh = PortEngine::ogFindVfs(mdhName)) {
      // Find a MDH hirarchy file and separate mesh
      zenkit::ModelHierarchy mdh;
      const double tParse = PortEngine::ogTimeMs();
      auto reader = entryMdh->open_read();
      mdh.load(reader.get());
      bump(st.meshParse, tParse);

      std::unique_ptr<Skeleton> sk;
      std::unique_ptr<ProtoMesh> t;
      zenkit::ModelMesh mdm {};
      bool haveMdm = false;
      if(const auto* entry = PortEngine::ogFindVfs(mesh)) {
        const double tMdm = PortEngine::ogTimeMs();
        auto reader = entry->open_read();
        mdm.load(reader.get());
        bump(st.meshParse, tMdm);
        haveMdm = true;
        }
      const double tBuild = PortEngine::ogTimeMs();
      sk.reset(new Skeleton(mdh,anim,name));
      if(haveMdm)
        t.reset(new ProtoMesh(mdm,std::move(sk),name));
      else
        t.reset(new ProtoMesh(mdh,std::move(sk),name));
      bump(st.meshBuild, tBuild);
      return t;
      }

    // MDL files contain both the hirarchy and mesh, try to find one as a fallback
    FileExt::exchangeExt(mdhName,"MDH","MDL");
    if(const auto* entryMdl = PortEngine::ogFindVfs(mdhName)) {
      if(entryMdl==nullptr)
        throw std::runtime_error("failed to open resource: " + mdhName);

      zenkit::Model mdm;
      const double tParse = PortEngine::ogTimeMs();
      auto reader = entryMdl->open_read();
      mdm.load(reader.get());
      bump(st.meshParse, tParse);

      const double tBuild = PortEngine::ogTimeMs();
      std::unique_ptr<Skeleton> sk{new Skeleton(mdm.hierarchy,anim,name)};
      std::unique_ptr<ProtoMesh> t{new ProtoMesh(mdm,std::move(sk),name)};
      bump(st.meshBuild, tBuild);
      return t;
      }
    }

  if(FileExt::hasExt(name,"MDM") || FileExt::hasExt(name,"ASC")) {
    FileExt::exchangeExt(name,"ASC","MDM");

    const auto* entry = PortEngine::ogFindVfs(name);
    if(entry == nullptr)
      return nullptr;

    zenkit::ModelMesh mdm;
    const double tParse = PortEngine::ogTimeMs();
    auto reader = entry->open_read();
    mdm.load(reader.get());
    bump(st.meshParse, tParse);

    const double tBuild = PortEngine::ogTimeMs();
    std::unique_ptr<ProtoMesh> t{new ProtoMesh(std::move(mdm),nullptr,name)};
    bump(st.meshBuild, tBuild);
    return t;
    }

  if(FileExt::hasExt(name,"MDL")) {
    const auto* entry = PortEngine::ogFindVfs(name);
    if(entry == nullptr)
      return nullptr;
    zenkit::Model mdm;
    const double tParse = PortEngine::ogTimeMs();
    auto reader = entry->open_read();
    mdm.load(reader.get());
    bump(st.meshParse, tParse);

    const double tBuild = PortEngine::ogTimeMs();
    std::unique_ptr<Skeleton> sk{new Skeleton(mdm.hierarchy,nullptr,name)};
    std::unique_ptr<ProtoMesh> t{new ProtoMesh(mdm,std::move(sk),name)};
    bump(st.meshBuild, tBuild);
    return t;
    }

  if(FileExt::hasExt(name,"TGA")) {
    Log::e("decals should be loaded by Resources::implDecalMesh instead");
    }

  return nullptr;
  }

PfxEmitterMesh* Resources::implLoadEmiterMesh(std::string_view name) {
  // TODO: reuse code from Resources::implLoadMeshMain
  auto cname = std::string(name);
  auto it    = emiMeshCache.find(cname);
  if(it!=emiMeshCache.end())
    return it->second.get();

  auto& ret = emiMeshCache[cname];

  if(FileExt::hasExt(cname,"3DS")) {
    FileExt::exchangeExt(cname,"3DS","MRM");

    const auto* entry = PortEngine::ogFindVfs(cname);
    if (entry == nullptr) return nullptr;
    zenkit::MultiResolutionMesh zmsh;
    auto reader = entry->open_read();
    zmsh.load(reader.get());

    if(zmsh.sub_meshes.empty())
      return nullptr;

    PackedMesh packed(zmsh,PackedMesh::PK_Visual);
    ret = std::unique_ptr<PfxEmitterMesh>(new PfxEmitterMesh(packed));
    return ret.get();
    }

  if(FileExt::hasExt(name,"MDM")) {
    const auto* entry = PortEngine::ogFindVfs(cname);
    if(entry == nullptr)
      return nullptr;
    zenkit::ModelMesh mdm;
    auto reader = entry->open_read();
    mdm.load(reader.get());

    ret = std::unique_ptr<PfxEmitterMesh>(new PfxEmitterMesh(std::move(mdm)));
    return ret.get();
    }

  return nullptr;
  }

ProtoMesh* Resources::implDecalMesh(const zenkit::VisualDecal& decal) {
  DecalK key;
  key.mat         = Material(decal);
  key.sX          = decal.dimension.x;
  key.sY          = decal.dimension.y;
  key.decal2Sided = decal.two_sided;

  if(key.mat.tex==nullptr)
    return nullptr;

  auto it = decalMeshCache.find(key);
  if(it!=decalMeshCache.end())
    return it->second.get();

  Resources::Vertex vbo[8] = {
    {{-1.f, -1.f, 0.f},{0,0,-1},{0,1}, 0xFFFFFFFF},
    {{ 1.f, -1.f, 0.f},{0,0,-1},{1,1}, 0xFFFFFFFF},
    {{ 1.f,  1.f, 0.f},{0,0,-1},{1,0}, 0xFFFFFFFF},
    {{-1.f,  1.f, 0.f},{0,0,-1},{0,0}, 0xFFFFFFFF},

    {{-1.f, -1.f, 0.f},{0,0, 1},{0,1}, 0xFFFFFFFF},
    {{ 1.f, -1.f, 0.f},{0,0, 1},{1,1}, 0xFFFFFFFF},
    {{ 1.f,  1.f, 0.f},{0,0, 1},{1,0}, 0xFFFFFFFF},
    {{-1.f,  1.f, 0.f},{0,0, 1},{0,0}, 0xFFFFFFFF},
    };
  for(auto& i:vbo) {
    i.pos[0]*=key.sX;
    i.pos[1]*=key.sY;
    }

  std::vector<Resources::Vertex> cvbo(vbo,vbo+8);
  std::vector<uint32_t>          cibo;
  if(key.decal2Sided)
    cibo = { 0,1,2, 0,2,3, 4,6,5, 4,7,6 }; else
    cibo = { 0,1,2, 0,2,3 };

  std::unique_ptr<ProtoMesh> t{new ProtoMesh(key.mat, std::move(cvbo), std::move(cibo))};

  auto ret = t.get();
  decalMeshCache[key] = std::move(t);
  return ret;
  }

std::unique_ptr<Animation> Resources::implLoadAnimation(std::string name) {
  if(name.size()<4)
    return nullptr;

  if(Gothic::inst().version().game==2)
    FileExt::exchangeExt(name,"MDS","MSB");

  const auto* entry = PortEngine::ogFindVfs(name);
  if(entry == nullptr)
    return nullptr;

  if(FileExt::hasExt(name,"MSB") || FileExt::hasExt(name,"MDS")) {
    ++PortEngine::loadStats().mdsLoad.count;
    zenkit::ModelScript mds;
    auto reader = entry->open_read();
    mds.load(reader.get());
    return std::unique_ptr<Animation>{new Animation(mds,name.substr(0,name.size()-4),false)};
    }

  return nullptr;
  }

Dx8::PatternList Resources::implLoadDxMusic(std::string_view name) {
  auto u = Tempest::TextCodec::toUtf16(name);
  return dxMusic->load(u.c_str());
  }

DmSegment* Resources::implLoadMusicSegment(char const* name) {
  DmSegment* sgt = nullptr;
  DmResult rv = DmLoader_getSegment(dmLoader, name, &sgt);
  if(rv != DmResult_SUCCESS) {
    Log::e("Music segment not found: ", name);
    return nullptr;
    }
  return sgt;
  }

GthFont &Resources::implLoadFont(std::string_view name, FontType type, const float scale) {
  std::lock_guard<std::recursive_mutex> g(inst->syncFont);

  auto key   = FontK(std::string(name), type, scale);
  auto it    = gothicFnt.find(key);
  if(it!=gothicFnt.end())
    return *(*it).second;

  std::string_view file = name;
  for(size_t i=0; i<name.size();++i) {
    if(name[i]=='.') {
      file = name.substr(0, i);
      break;
      }
    }

  string_frm tex, fnt;
  switch(type) {
    case FontType::Normal:
    case FontType::Disabled:
    case FontType::Yellow:
    case FontType::Red:
      tex = string_frm(file,".tga");
      fnt = string_frm(file,".fnt");
      break;
    case FontType::Hi:
      tex = string_frm(file,"_hi.tga");
      fnt = string_frm(file,"_hi.fnt");
      break;
    }

  auto color = Tempest::Color(1.f);
  switch(type) {
    case FontType::Normal:
    case FontType::Hi:
      color = Tempest::Color(1.f);
      break;
    case FontType::Disabled:
      color = Tempest::Color(1.f,1.f,1.f,0.6f);
      break;
    case FontType::Yellow:
      color = Tempest::Color(1.f,1.f,0.1f,1.f);
      //color = Tempest::Color(0.81f,0.78f,0.01f,1.f);
      break;
    case FontType::Red:
      color = Tempest::Color(1.f,0.f,0.f,1.f);
      break;
    }

  const auto* entry = PortEngine::ogFindVfs(fnt);
  if(entry == nullptr) {
    Log::e("failed to open resource: ", fnt);
    // throw std::runtime_error("failed to open resource: " + std::string{fnt});
    auto ptr   = std::make_unique<GthFont>();
    GthFont* f = ptr.get();
    gothicFnt[key] = std::move(ptr);
    return *f;
    }

  auto ptr   = std::make_unique<GthFont>(*entry->open_read(),tex,color);
  GthFont* f = ptr.get();
  f->setScale(scale);
  gothicFnt[key] = std::move(ptr);
  return *f;
  }

Texture2d Resources::loadTextureUncached(std::string_view name, bool forceMips) {
  return inst->implLoadTextureUncached(name, forceMips);
  }

const Texture2d* Resources::loadTexture(std::string_view name, bool forceMips) {
  std::lock_guard<std::recursive_mutex> g(inst->sync);
  return inst->implLoadTexture(name,forceMips);
  }

const Texture2d* Resources::loadTexture(Tempest::Color color) {
  if(color==Color())
    return nullptr;
  std::lock_guard<std::recursive_mutex> g(inst->sync);
  auto& cache = inst->pixCache;
  auto it = cache.find(color);
  if(it!=cache.end())
    return it->second.get();

  uint8_t iv[4] = { uint8_t(255.f*color.r()), uint8_t(255.f*color.g()), uint8_t(255.f*color.b()), uint8_t(255.f*color.a()) };
  Pixmap p2(1,1,TextureFormat::RGBA8);
  std::memcpy(p2.data(),iv,4);

  auto t       = std::make_unique<Texture2d>(inst->dev.texture(p2));
  auto ret     = t.get();
  cache[color] = std::move(t);
  return ret;
  }

const Texture2d *Resources::loadTexture(std::string_view name, int32_t iv, int32_t ic) {
  if(name.size()>=128)
    return loadTexture(name);
  if(inst==nullptr)
    return nullptr;

  std::lock_guard<std::recursive_mutex> g(inst->sync);
  uint64_t h = texKeyHash(name);
  h = (h ^ (uint64_t(uint32_t(iv)) * 0x9e3779b97f4a7c15ull)) * 1099511628211ull;
  h = (h ^ (uint64_t(uint32_t(ic)) * 0xbf58476d1ce4e5b9ull)) * 1099511628211ull;
  TexVarSlot& slot = gTexVarCache[h & 127u];
  if(slot.valid && slot.hash==h && slot.iv==iv && slot.ic==ic &&
     slot.name.size()==name.size() &&
     (name.empty() || std::memcmp(slot.name.data(), name.data(), name.size())==0)) {
    ++PortEngine::loadStats().texHit.count;
    return slot.tex;
    }

  char buf[128] = {};
  const size_t len = formatTextureVariant(name, iv, ic, buf, sizeof(buf)-1);
  const Texture2d* ret = inst->implLoadTexture(std::string_view(buf, len), false);
  slot.valid = true;
  slot.hash  = h;
  slot.iv    = iv;
  slot.ic    = ic;
  slot.name.clear();
  if(!name.empty())
    slot.name.assign(name.data(), name.size());
  slot.tex   = ret;
  return ret;
  }

std::vector<const Texture2d*> Resources::loadTextureAnim(std::string_view name) {
  std::vector<const Texture2d*> ret;
  ++PortEngine::loadStats().texAnim.count;
  bool hasAnimTag = false;
  for(size_t i=0; i+2<name.size(); ++i) {
    if(name[i]=='_' && (name[i+1]=='A' || name[i+1]=='a') && name[i+2]=='0') {
      hasAnimTag = true;
      break;
      }
    }
  if(!hasAnimTag)
    return ret;

  for(int id=0; ; ++id) {
    size_t at = 0;
    char   buf[128]={};
    for(size_t i=0;i<name.size();++i) {
      if(i+2<name.size() && name[i]=='_' && (name[i+1]=='A' || name[i+1]=='a') && name[i+2]=='0'){
        at += size_t(std::snprintf(buf+at,sizeof(buf)-at,"_A%d",id));
        i+=2;
        } else {
        buf[at] = name[i];
        if('a'<=buf[at] && buf[at]<='z')
          buf[at] = char(buf[at]+'A'-'a');
        at++;
        }
      if(at>sizeof(buf))
        return ret;
      }
   auto t = loadTexture(buf);
    if(t==nullptr) {
      string_frm buf2(buf,".TGA");
      t = loadTexture(buf2);
      if(t==nullptr)
        return ret;
      }
    ret.push_back(t);
    }
  }

Texture2d Resources::loadTexturePm(const Pixmap &pm) {
  if(pm.isEmpty()) {
    Pixmap p2(1,1,TextureFormat::R8);
    std::memset(p2.data(),0,1);
    return inst->dev.texture(p2);
    }
  return inst->dev.texture(pm);
  }

Material Resources::loadMaterial(const zenkit::Material& src, bool enableAlphaTest) {
  if(inst==nullptr)
    return Material(src,enableAlphaTest);
  auto& st = PortEngine::loadStats();
  const uint64_t h = matKeyHash(src,enableAlphaTest);
  std::lock_guard<std::recursive_mutex> g(inst->sync);
  MatSlot& slot = gMatCache[h & 255u];
  if(slot.valid && slot.hash==h && matSame(slot,src,enableAlphaTest)) {
    ++st.matHit.count;
    return slot.mat;
    }
  ++st.matMiss.count;
  Material mat(src,enableAlphaTest);
  slot.valid     = true;
  slot.hash      = h;
  slot.name      = src.name;
  slot.texture   = src.texture;
  slot.fpsBits   = floatBits(src.texture_anim_fps);
  slot.mapDirXBits = floatBits(src.texture_anim_map_dir.x);
  slot.mapDirYBits = floatBits(src.texture_anim_map_dir.y);
  slot.waveAmpBits = floatBits(src.wave_max_amplitude);
  slot.group     = uint8_t(src.group);
  slot.alphaFunc = uint8_t(src.alpha_func);
  slot.animMapMode = uint8_t(src.texture_anim_map_mode);
  slot.waveMode  = uint8_t(src.wave_mode);
  slot.r = src.color.r; slot.g = src.color.g;
  slot.b = src.color.b; slot.a = src.color.a;
  slot.envMap    = src.environment_mapping;
  slot.alphaTest = enableAlphaTest;
  slot.mat       = mat;
  return mat;
  }

const ProtoMesh* Resources::loadMesh(std::string_view name) {
  if(name.size()==0)
    return nullptr;
#ifdef __3DS__
  // The Legacy renderer draws movers and other visual VOBs from the baked
  // G3 pak. Full OpenGothic meshes/views are only dead weight there; keep
  // lightweight metadata (skeleton/attachments/scheme) instead.
  if(PortEngine::legacyWorldEnabled()) {
    if(FileExt::hasExt(name,"MDS") || FileExt::hasExt(name,"MDL") || FileExt::hasExt(name,"ASC"))
      return Resources::loadLegacyModel(name);
    return Resources::loadLegacyMesh(name, Tempest::Vec3(0,0,0), Tempest::Vec3(0,0,0));
    }
#endif
  std::lock_guard<std::recursive_mutex> g(inst->sync);
  return inst->implLoadMesh(name);
  }

#ifdef __3DS__
const ProtoMesh* Resources::loadLegacyModel(std::string_view name) {
  if(name.empty() || inst==nullptr)
    return nullptr;
  std::lock_guard<std::recursive_mutex> g(inst->sync);
  auto cname = std::string(name);
  auto& cache = inst->aniMeshCache;
  auto it = cache.find(cname);
  if(it!=cache.end())
    return it->second.get();

  auto& st = PortEngine::loadStats();
  const double t0 = PortEngine::ogTimeMs();
  std::unique_ptr<ProtoMesh> t;
  if(FileExt::hasExt(name,"MDS")) {
    // The Legacy renderer only needs skeleton metadata for interactive
    // objects. Try the matching MDH/MDL hierarchy directly so the full MDS
    // animation (and a second Skeleton copy) is not retained.
    std::string mdhName(name);
    FileExt::assignExt(mdhName,"MDH");
    if(const auto* entryMdh = PortEngine::ogFindVfs(mdhName)) {
      zenkit::ModelHierarchy mdh;
      auto reader = entryMdh->open_read();
      mdh.load(reader.get());
      if(mdh.nodes.size()>0) {
        std::unique_ptr<Skeleton> sk {new Skeleton(mdh,nullptr,mdhName)};
        t.reset(new ProtoMesh(std::move(sk),name));
        }
      }
    if(t==nullptr) {
      std::string mdlName(name);
      FileExt::exchangeExt(mdlName,"MDS","MDL");
      if(const auto* entryMdl = PortEngine::ogFindVfs(mdlName)) {
        zenkit::Model mdm;
        auto reader = entryMdl->open_read();
        mdm.load(reader.get());
        if(mdm.hierarchy.nodes.size()>0) {
          std::unique_ptr<Skeleton> sk {new Skeleton(mdm.hierarchy,nullptr,mdlName)};
          t.reset(new ProtoMesh(std::move(sk),name));
          }
        }
      }
    if(t==nullptr) {
      const Skeleton* sk = Resources::loadSkeleton(name);
      if(sk!=nullptr)
        t.reset(new ProtoMesh(*sk,name));
      }
    } else
  if(FileExt::hasExt(name,"MDL") || FileExt::hasExt(name,"ASC")) {
    std::string mdl(name);
    FileExt::exchangeExt(mdl,"ASC","MDL");
    if(const auto* entry = PortEngine::ogFindVfs(mdl)) {
      zenkit::Model mdm;
      auto reader = entry->open_read();
      mdm.load(reader.get());
      if(mdm.hierarchy.nodes.size()>0) {
        std::unique_ptr<Skeleton> sk {new Skeleton(mdm.hierarchy,nullptr,mdl)};
        t.reset(new ProtoMesh(std::move(sk),mdl));
        }
      }
    }
  if(t==nullptr) {
    ++st.meshMiss.count;
    return nullptr;
    }
  ++st.meshMiss.count;
  ++st.meshBuild.count;
  st.meshBuild.ms += PortEngine::ogTimeMs() - t0;
  const ProtoMesh* ret = t.get();
  cache[cname] = std::move(t);
  return ret;
  }

const ProtoMesh* Resources::loadLegacyMesh(std::string_view name,
                                           const Tempest::Vec3& bmin,
                                           const Tempest::Vec3& bmax) {
  if(name.empty() || inst==nullptr)
    return nullptr;
  std::lock_guard<std::recursive_mutex> g(inst->sync);
  auto cname = std::string(name);
  auto& cache = inst->aniMeshCache;
  auto it = cache.find(cname);
  if(it!=cache.end())
    return it->second.get();
  auto t = std::make_unique<ProtoMesh>(name,bmin,bmax);
  auto& st = PortEngine::loadStats();
  ++st.meshHit.count;
  const ProtoMesh* ret = t.get();
  cache[cname] = std::move(t);
  return ret;
  }
#endif

const PfxEmitterMesh* Resources::loadEmiterMesh(std::string_view name) {
  if(name.empty())
    return nullptr;
  std::lock_guard<std::recursive_mutex> g(inst->sync);
  return inst->implLoadEmiterMesh(name);
  }

const Skeleton* Resources::loadSkeleton(std::string_view name) {
  if(name.empty() || inst==nullptr)
    return nullptr;
  std::lock_guard<std::recursive_mutex> g(inst->sync);
  auto& st = PortEngine::loadStats();
  const uint64_t keyHash = texKeyHash(name);
  SkelSlot& slot = gSkelCache[keyHash & 63u];
  if(slot.valid && slot.hash==keyHash && slot.name.size()==name.size() &&
     std::memcmp(slot.name.data(), name.data(), name.size())==0) {
    ++st.skelHit.count;
    return slot.skel;
    }

  auto storeSlot = [&](const Skeleton* sk) {
    slot.valid = true;
    slot.hash  = keyHash;
    slot.name.clear();
    if(!name.empty())
      slot.name.assign(name.data(), name.size());
    slot.skel  = sk;
    return sk;
    };

  // A previously created skeleton-only entry (MDS path) stays authoritative
  // even if the full mesh gets loaded later, so callers always see one
  // Skeleton pointer per name.
  auto cname = std::string(name);
  auto& mdsCache = inst->skeletonCache;
  auto sit = mdsCache.find(cname);
  if(sit!=mdsCache.end()) {
    ++st.skelHit.count;
    return storeSlot(sit->second.get());
    }

  // If the full mesh was already loaded under this name, reuse its skeleton
  // (same pointer identity as before).
  auto mit = inst->aniMeshCache.find(cname);
  if(mit!=inst->aniMeshCache.end()) {
    ++st.skelHit.count;
    return storeSlot(mit->second ? mit->second->skeleton.get() : nullptr);
    }
  if(!FileExt::hasExt(name,"MDS")) {
    auto s = Resources::loadMesh(name);
    const Skeleton* sk = s!=nullptr ? s->skeleton.get() : nullptr;
    if(sk!=nullptr) ++st.skelHit.count; else ++st.skelMiss.count;
    return storeSlot(sk);
    }

  auto& cache = mdsCache;

  const double t0 = PortEngine::ogTimeMs();
  auto anim = Resources::loadAnimation(name);
  if(anim==nullptr) {
    ++st.skelMiss.count;
    st.skelMiss.ms += PortEngine::ogTimeMs() - t0;
    cache[cname] = nullptr;
    return storeSlot(nullptr);
    }

  auto mdhName = std::string(anim->defaultMesh());
  if(mdhName.empty())
    mdhName = cname;
  FileExt::assignExt(mdhName,"MDH");

  std::unique_ptr<Skeleton> sk;
  if(const auto* entryMdh = PortEngine::ogFindVfs(mdhName)) {
    zenkit::ModelHierarchy mdh;
    auto reader = entryMdh->open_read();
    mdh.load(reader.get());
    sk.reset(new Skeleton(mdh,anim,name));
    } else {
    FileExt::exchangeExt(mdhName,"MDH","MDL");
    if(const auto* entryMdl = PortEngine::ogFindVfs(mdhName)) {
      zenkit::Model mdm;
      auto reader = entryMdl->open_read();
      mdm.load(reader.get());
      sk.reset(new Skeleton(mdm.hierarchy,anim,name));
      }
    }
  ++st.skelMiss.count;
  st.skelMiss.ms += PortEngine::ogTimeMs() - t0;
  const Skeleton* ret = sk.get();
  cache[cname] = std::move(sk);
  return storeSlot(ret);
  }

const Animation* Resources::loadAnimation(std::string_view name) {
  if(inst==nullptr)
    return nullptr;
  auto& st   = PortEngine::loadStats();
  const uint64_t keyHash = texKeyHash(name);
  std::lock_guard<std::recursive_mutex> g(inst->sync);
  AnimSlot& slot = gAnimCache[keyHash & 127u];
  if(slot.valid && slot.hash==keyHash && slot.name.size()==name.size() &&
     (name.empty() || std::memcmp(slot.name.data(),name.data(),name.size())==0)) {
    ++st.animHit.count;
    return slot.anim;
    }
  auto cname = std::string(name);
  auto& cache = inst->animCache;
  auto it=cache.find(cname);
  if(it!=cache.end()) {
    ++st.animHit.count;
    const Animation* ret = it->second.get();
    slot.valid = true;
    slot.hash  = keyHash;
    slot.name  = cname;
    slot.anim  = ret;
    return ret;
    }
  const double t0 = PortEngine::ogTimeMs();
  auto t       = inst->implLoadAnimation(cname);
  ++st.animMiss.count;
  st.animMiss.ms += PortEngine::ogTimeMs() - t0;
  auto ret     = t.get();
  cache[cname] = std::move(t);
  slot.valid = true;
  slot.hash  = keyHash;
  slot.name  = std::move(cname);
  slot.anim  = ret;
  return ret;
  }

Dx8::PatternList Resources::loadDxMusic(std::string_view name) {
  std::lock_guard guard(inst->musicSync);
  return inst->implLoadDxMusic(name);
  }

DmSegment* Resources::loadMusicSegment(char const* name) {
  std::lock_guard guard(inst->musicSync);
  return inst->implLoadMusicSegment(name);
  }

const ProtoMesh* Resources::decalMesh(const zenkit::VisualDecal& decal) {
  std::lock_guard<std::recursive_mutex> g(inst->sync);
  return inst->implDecalMesh(decal);
  }

const Resources::VobTree* Resources::loadVobBundle(std::string_view name) {
  std::lock_guard<std::recursive_mutex> g(inst->sync);
  return inst->implLoadVobBundle(name);
  }

void Resources::resetRecycled(uint8_t fId) {
  std::lock_guard g(inst->recycledSync);
  inst->recycledId = fId;
  inst->recycled[fId].ssbo.clear();
  inst->recycled[fId].img.clear();
  inst->recycled[fId].att.clear();
  inst->recycled[fId].zb.clear();
  inst->recycled[fId].tx.clear();
  inst->recycled[fId].arr.clear();
  inst->recycled[fId].rtas.clear();
  }

void Resources::recycle(Tempest::DescriptorArray &&arr) {
  if(arr.isEmpty())
    return;
  std::lock_guard g(inst->recycledSync);
  inst->recycled[inst->recycledId].arr.emplace_back(std::move(arr));
  }

void Resources::recycle(Tempest::StorageBuffer&& ssbo) {
  if(ssbo.isEmpty())
    return;
  std::lock_guard g(inst->recycledSync);
  inst->recycled[inst->recycledId].ssbo.emplace_back(std::move(ssbo));
  }

void Resources::recycle(Tempest::StorageImage&& img) {
  if(img.isEmpty())
    return;
  std::lock_guard g(inst->recycledSync);
  inst->recycled[inst->recycledId].img.emplace_back(std::move(img));
  }

void Resources::recycle(Tempest::Attachment&& img) {
  if(img.isEmpty())
    return;
  std::lock_guard g(inst->recycledSync);
  inst->recycled[inst->recycledId].att.emplace_back(std::move(img));
  }

void Resources::recycle(Tempest::ZBuffer&& img) {
  if(img.isEmpty())
    return;
  std::lock_guard g(inst->recycledSync);
  inst->recycled[inst->recycledId].zb.emplace_back(std::move(img));
  }

void Resources::recycle(Tempest::Texture2d&& img) {
  if(img.isEmpty())
    return;
  std::lock_guard g(inst->recycledSync);
  inst->recycled[inst->recycledId].tx.emplace_back(std::move(img));
  }

void Resources::recycle(Tempest::AccelerationStructure&& rtas) {
  if(rtas.isEmpty())
    return;
  std::lock_guard g(inst->recycledSync);
  inst->recycled[inst->recycledId].rtas.emplace_back(std::move(rtas));
  }

const Resources::VobTree* Resources::implLoadVobBundle(std::string_view filename) {
  auto cname = std::string(filename);
  auto i     = zenCache.find(cname);
  if(i!=zenCache.end())
    return i->second.get();

  std::vector<std::shared_ptr<zenkit::VirtualObject>> bundle;
  try {
    const auto* entry = PortEngine::ogFindVfs(cname);
    if(entry == nullptr)
      throw std::runtime_error("failed to open resource: " + cname);

    zenkit::World wrld;

    auto reader = entry->open_read();
    wrld.load(reader.get(), Gothic::inst().version().game==1 ? zenkit::GameVersion::GOTHIC_1
                                                             : zenkit::GameVersion::GOTHIC_2);

    bundle = std::move(wrld.world_vobs);
    }
  catch(...) {
    Log::e("unable to load Zen-file: \"",cname,"\"");
    }

  auto ret = zenCache.insert(std::make_pair(filename,std::make_unique<VobTree>(std::move(bundle))));
  return ret.first->second.get();
  }

const AttachBinder *Resources::bindMesh(const ProtoMesh &anim, const Skeleton &s) {
  std::lock_guard<std::recursive_mutex> g(inst->sync);

  if(anim.submeshId.size()==0){
    static AttachBinder empty;
    return &empty;
    }
  BindK k = BindK(&s,&anim);

  auto it = inst->bindCache.find(k);
  if(it!=inst->bindCache.end())
    return it->second.get();

  std::unique_ptr<AttachBinder> ret(new AttachBinder(s,anim));
  auto p = ret.get();
  inst->bindCache[k] = std::move(ret);
  return p;
  }

Tempest::VertexBuffer<Resources::Vertex> Resources::sphere(int passCount, float R){
  std::vector<Resources::Vertex> r;
  r.reserve( size_t(4*pow(3, passCount+1)) );

  static const double pi = 3.141592654;

  Resources::Vertex v1 = {
    {1, 0, -0.5},
    {0,0,0},{0,0},0
    };
  Resources::Vertex v2 = {
    {float(cos(2*pi/3)), float(sin(2*pi/3)), -0.5},
    {0,0,0},{0,0},0
    };
  Resources::Vertex v3 = {
    {float(cos(2*pi/3)), -float(sin(2*pi/3)), -0.5},
    {0,0,0},{0,0},0
    };

  Resources::Vertex v4 = {
    {0, 0, 0.5},
    {0,0,0},{0,0},0
    };

  r.push_back(v1);
  r.push_back(v3);
  r.push_back(v2);

  r.push_back(v1);
  r.push_back(v2);
  r.push_back(v4);

  r.push_back(v2);
  r.push_back(v3);
  r.push_back(v4);

  r.push_back(v1);
  r.push_back(v4);
  r.push_back(v3);

  for(size_t i=0; i<r.size(); ++i){
    Resources::Vertex& v = r[i];
    float l = std::sqrt(v.pos[0]*v.pos[0] + v.pos[1]*v.pos[1] + v.pos[2]*v.pos[2]);

    v.pos[0] /= l;
    v.pos[1] /= l;
    v.pos[2] /= l;
    }

  for(int c=0; c<passCount; ++c){
    size_t maxI = r.size();
    for( size_t i=0; i<maxI; i+=3 ){
      Resources::Vertex x = {
        {
          0.5f*(r[i].pos[0]+r[i+1].pos[0]),
          0.5f*(r[i].pos[1]+r[i+1].pos[1]),
          0.5f*(r[i].pos[2]+r[i+1].pos[2])
        },
        {0,0,0},{0,0},0
      };
      Resources::Vertex y = {
        {
          0.5f*(r[i+2].pos[0]+r[i+1].pos[0]),
          0.5f*(r[i+2].pos[1]+r[i+1].pos[1]),
          0.5f*(r[i+2].pos[2]+r[i+1].pos[2])
        },
        {0,0,0},{0,0},0
      };
      Resources::Vertex z = {
        {
          0.5f*(r[i].pos[0]+r[i+2].pos[0]),
          0.5f*(r[i].pos[1]+r[i+2].pos[1]),
          0.5f*(r[i].pos[2]+r[i+2].pos[2])
        },
        {0,0,0},{0,0},0
      };

      r.push_back( r[i] );
      r.push_back( x );
      r.push_back( z );

      r.push_back( x );
      r.push_back( r[i+1] );
      r.push_back( y );

      r.push_back( y );
      r.push_back( r[i+2] );
      r.push_back( z );

      r[i]   = x;
      r[i+1] = y;
      r[i+2] = z;
      }

    for(size_t i=0; i<r.size(); ++i){
      Resources::Vertex & v = r[i];
      float l = std::sqrt(v.pos[0]*v.pos[0] + v.pos[1]*v.pos[1] + v.pos[2]*v.pos[2]);

      v.pos[0] /= l;
      v.pos[1] /= l;
      v.pos[2] /= l;
      }
    }

  for(size_t i=0; i<r.size(); ++i){
    Resources::Vertex & v = r[i];
    v.norm[0] = v.pos[0];
    v.norm[1] = v.pos[1];
    v.norm[2] = v.pos[2];

    v.pos[0] *= R;
    v.pos[1] *= R;
    v.pos[2] *= R;
    }

  return dev.vbo(r);
  }
