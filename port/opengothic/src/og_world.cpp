#include "world/world.h"

#include <functional>
#include <future>
#include <cctype>
#include <cstdlib>
#include <map>
#ifdef __3DS__
#include <zenkit/Archive.hh>
#include <zenkit/world/VobTree.hh>
#include "og_vob_tree.h"
#endif

#include <Tempest/Log>
#include <Tempest/Painter>
#include <zenkit/vobs/VirtualObject.hh>

#include "graphics/mesh/submesh/packedmesh.h"
#include "graphics/mesh/protomesh.h"
#include "graphics/visualfx.h"
#include "world/objects/globalfx.h"
#include "world/objects/npc.h"
#include "world/objects/item.h"
#include "world/objects/interactive.h"
#include "world/triggers/abstracttrigger.h"
#include "world/triggers/cscamera.h"
#include "game/globaleffects.h"
#include "game/serialize.h"
#include "utils/string_frm.h"
#include "gothic.h"
#include "world/focus.h"
#include "resources.h"
#include "og_diag.h"
#include "og_archolos.h"
#include "og_collision.h"
#include "og_vob_collision.h"
#include "og_loadstats.h"
#include "og_terrain.h"
#include "og_legacy.h"
#include "sys.h"

#ifdef __3DS__
// Validate both streams before adding any roots: falling back after addRoot
// would duplicate objects and script-visible side effects.
static std::unique_ptr<zenkit::Read> openVobTreeCache(zenkit::Read& world, uint32_t offset,
                                                     uint32_t game, std::string_view name) {
  using namespace PortEngine;
  auto path = collisionCachePathForWorld(collisionCacheDir().c_str(), name);
  path.replace(path.rfind('.'), std::string::npos, ".vbt");
  auto file = zenkit::openVobTreeFile(path, 0);
  if(!file) return nullptr;
  VobTreeHeader h;
  const VobTreeHeader expected;
  if(file->read(&h,sizeof(h))!=sizeof(h) || h.magic!=expected.magic || h.version!=expected.version ||
     h.game!=game || h.sourceOffset!=offset || h.sourceBytes==0 || h.archiveBytes==0)
    return nullptr;
  file->seek(0, zenkit::Whence::END);
  if(file->tell()<sizeof(h) || file->tell()-sizeof(h)!=h.archiveBytes) return nullptr;
  file->seek(sizeof(h), zenkit::Whence::BEG);
  uint32_t crc = 0;
  if(!treeChecksum(*file,h.archiveBytes,crc) || crc!=h.archiveCrc) return nullptr;
  world.seek(offset, zenkit::Whence::BEG);
  if(!treeChecksum(world,h.sourceBytes,crc) || crc!=h.sourceCrc) return nullptr;
  return zenkit::openVobTreeFile(path, sizeof(h));
  }
#endif
#ifdef __3DS__
extern "C" uint64_t gOgColHits, gOgColMisses, gOgColCapsuleCalls;
#endif

const char* materialTag(ItemMaterial src) {
  switch(src) {
    case ItemMaterial::MAT_WOOD:
      return "WO";
    case ItemMaterial::MAT_STONE:
      return "ST";
    case ItemMaterial::MAT_METAL:
      return "ME";
    case ItemMaterial::MAT_LEATHER:
      return "LE";
    case ItemMaterial::MAT_CLAY:
      return "CL";
    case ItemMaterial::MAT_GLAS:
      return "GL";
    case ItemMaterial::MAT_COUNT:
      return "UD";
    }
  return "UD";
  }

const char* materialTag(zenkit::MaterialGroup src) {
  switch(src) {
    case zenkit::MaterialGroup::UNDEFINED:
    case zenkit::MaterialGroup::NONE:
      return "UD";
    case zenkit::MaterialGroup::METAL:
      return "ME";
    case zenkit::MaterialGroup::STONE:
      return "ST";
    case zenkit::MaterialGroup::WOOD:
      return "WO";
    case zenkit::MaterialGroup::EARTH:
      return "EA";
    case zenkit::MaterialGroup::WATER:
      return "WA";
    case zenkit::MaterialGroup::SNOW:
      return "SA"; // sand?
    }
  return "UD";
  }

World::World(GameSession& game, std::string_view file, bool startup, std::function<void(int)> loadProgress)
  :wname(std::move(file)), game(game), wsound(game,*this), wobj(*this) {
  const double tWorld = g3::sys::timeMs();
  PortEngine::ogDiagMem("world begin");
  const zenkit::VfsNode* entry = nullptr;
#ifdef __3DS__
  {
    const std::string rawPath = "/_work/" + std::string(wname);
    entry = Resources::vdfsIndex().resolve(rawPath);
    if (entry != nullptr) PortEngine::ogDiag("world raw vfs override %s", rawPath.c_str());
  }
#endif
  if (entry == nullptr)
    entry = Resources::vdfsIndex().find(wname);

  if(entry == nullptr) {
    Tempest::Log::e("unable to open Zen-file: \"",wname,"\"");
    return;
    }

  try {
    auto          buf = entry->open_read();
    PortEngine::ogDiagMem("world file opened");
#ifndef __3DS__
    if (const char* ex = std::getenv("G3DS_OG_EXTRACT_WORLD"); ex != nullptr && *ex != '\0') {
      if (FILE* f = std::fopen(ex, "wb")) {
        char tmp[65536];
        size_t total = 0;
        buf->seek(0, zenkit::Whence::BEG);
        for (;;) {
          const size_t n = buf->read(tmp, sizeof(tmp));
          if (n == 0) break;
          std::fwrite(tmp, 1, n, f);
          total += n;
        }
        std::fclose(f);
        std::fprintf(stderr, "world extracted: %s bytes=%zu\n", ex, total);
        std::fflush(stderr);
      }
      buf->seek(0, zenkit::Whence::BEG);
    }
#endif
#ifdef __3DS__
    std::unique_ptr<PortEngine::WorldCollisionCache> collisionCache;
    std::unique_ptr<PortEngine::StaticVobCollision>  vobCollision;
    {
      const std::string& cdir = PortEngine::collisionCacheDir();
      if (!cdir.empty()) {
        const std::string cpath = PortEngine::collisionCachePathForWorld(cdir.c_str(), wname);
        auto c = std::make_unique<PortEngine::WorldCollisionCache>();
        // Mainland 2.0 has ~10k collision chunks and its baseline already
        // fills the 3DS heap; keep the streamable cache small so Legacy
        // world chunks and render buffers still fit (chunks reload on demand).
        c->setMemoryBudget(2u << 20);
        std::string cerr;
        if (c->open(cpath.c_str(), &cerr)) {
          collisionCache = std::move(c);
          PortEngine::ogDiag("collision cache opened %s chunks=%u", cpath.c_str(),
                             collisionCache->chunkCount());
        } else {
          PortEngine::ogDiag("collision cache unavailable %s: %s", cpath.c_str(), cerr.c_str());
        }
        if (collisionCache && PortEngine::legacyWorldEnabled()) {
          std::string vpath = cpath;
          const size_t ext = vpath.rfind('.');
          if (ext != std::string::npos) vpath.resize(ext);
          vpath += ".vbs";
          auto vc = std::make_unique<PortEngine::StaticVobCollision>();
          vc->setKindCacheBudget(1u << 20);
          std::string verr;
          if (vc->open(vpath.c_str(), &verr)) {
            vobCollision = std::move(vc);
            PortEngine::ogDiag("vob collision opened %s kinds=%u instances=%u", vpath.c_str(),
                               unsigned(vobCollision->kindCount()), unsigned(vobCollision->instanceCount()));
          } else {
            PortEngine::ogDiag("vob collision unavailable %s: %s", vpath.c_str(), verr.c_str());
          }
        }
      }
    }
    const bool streamVobs = collisionCache && PortEngine::legacyWorldEnabled();
    struct LegacyLoadGuard {
      bool skipMesh = false;
      bool streamVobs = false;
      ~LegacyLoadGuard() {
        if (skipMesh) PortEngine::setSkipWorldMeshForCollision(false);
        if (streamVobs) PortEngine::setLegacyVobStreaming(false);
      }
    };
    LegacyLoadGuard skipGuard;
    if (collisionCache) {
      PortEngine::setSkipWorldMeshForCollision(true);
      skipGuard.skipMesh = true;
    }
    if (streamVobs) {
      PortEngine::setLegacyVobStreaming(true);
      skipGuard.streamVobs = true;
    }
#else
    const bool streamVobs = false;
#endif
    zenkit::World world;
    const zenkit::GameVersion gver = version().game == 1 ? zenkit::GameVersion::GOTHIC_1 : zenkit::GameVersion::GOTHIC_2;
    world.load(buf.get(), gver);
#ifndef __3DS__
    if (const char* outBin = std::getenv("G3DS_OG_CONVERT_WORLD_BINARY"); outBin != nullptr && *outBin != '\0') {
      auto w = zenkit::Write::to(std::filesystem::path(outBin));
      if (w) {
        auto ar = zenkit::WriteArchive::to(w.get(), zenkit::ArchiveFormat::BINARY);
        zenkit::Mesh savedMesh = std::move(world.world_mesh);
        world.world_mesh = zenkit::Mesh();
        ar->write_object("%", &world, gver);
        ar->write_header();
        world.world_mesh = std::move(savedMesh);
        std::fprintf(stderr, "world binary saved: %s\n", outBin);
        std::fflush(stderr);
      }
    }
    if (std::getenv("G3DS_OG_DIAG") != nullptr) {
      size_t vobCount = 0, maxDepth = 0;
      std::map<int, size_t> byType;
      size_t showVisual = 0, cdDynamic = 0, staticVob = 0, childrenTotal = 0;
      auto walk = [&](const auto& self, const zenkit::VirtualObject& v, size_t d) -> void {
        ++vobCount;
        ++byType[int(v.type)];
        if (v.show_visual) ++showVisual;
        if (v.cd_dynamic) ++cdDynamic;
        if (v.vob_static) ++staticVob;
        childrenTotal += v.children.size();
        if (d > maxDepth) maxDepth = d;
        for (const auto& c : v.children) if (c) self(self, *c, d + 1);
      };
      for (const auto& r : world.world_vobs) if (r) walk(walk, *r, 1);
      std::fprintf(stderr, "vobtree: roots=%u vobs=%zu maxDepth=%zu showVisual=%zu cdDyn=%zu vobStatic=%zu children=%zu sizeofObj=%zu\n",
                   unsigned(world.world_vobs.size()), vobCount, maxDepth, showVisual, cdDynamic, staticVob, childrenTotal,
                   sizeof(zenkit::VirtualObject));
      for (auto& kv : byType) std::fprintf(stderr, "  vobtype %3d: %zu\n", kv.first, kv.second);
      std::vector<std::pair<size_t, int>> roots;
      for (const auto& r : world.world_vobs) {
        size_t n = 0;
        auto cnt = [&](const auto& self, const zenkit::VirtualObject& v) -> void {
          ++n;
          for (const auto& c : v.children) if (c) self(self, *c);
        };
        if (r) cnt(cnt, *r);
        roots.emplace_back(n, r ? int(r->type) : -1);
      }
      std::sort(roots.begin(), roots.end(), [](auto a, auto b){ return a.first > b.first; });
      for (size_t i = 0; i < roots.size() && i < 12; ++i)
        std::fprintf(stderr, "  vobroot %2zu: type=%d count=%zu\n", i, roots[i].second, roots[i].first);
    }
    if (std::getenv("G3DS_OG_VOB_UNIQUE") != nullptr) {
      std::map<std::string, size_t> kinds;
      size_t cand = 0;
      auto walk = [&](const auto& self, const zenkit::VirtualObject& v) -> void {
        const bool passable = v.type == zenkit::VirtualObjectType::zCMover || v.type == zenkit::VirtualObjectType::oCMobDoor;
        if (v.cd_dynamic && !passable && v.show_visual && v.visual && !v.visual->name.empty() &&
            v.type != zenkit::VirtualObjectType::zCVobLevelCompo && v.type != zenkit::VirtualObjectType::oCItem &&
            v.type != zenkit::VirtualObjectType::oCNpc) {
          std::string name = v.visual->name;
          for (char& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
          kinds[name]++;
          ++cand;
        }
        for (const auto& c : v.children) if (c) self(self, *c);
      };
      for (const auto& r : world.world_vobs) if (r) walk(walk, *r);
      size_t uniqueVisTris = 0, placedVisTris = 0, loadedKinds = 0;
      std::vector<std::pair<size_t, std::string>> top;
      for (auto& kv : kinds) {
        std::string name = kv.first;
        std::string loadName = name;
        if (loadName.size() >= 4 && loadName.substr(loadName.size() - 4) == ".ASC") loadName = loadName.substr(0, loadName.size() - 4) + ".MDL";
        const ProtoMesh* pm = Resources::loadMesh(loadName);
        size_t tris = 0;
        if (pm != nullptr) {
          for (const auto& a : pm->attach)
            for (const auto& s : a.sub) tris += s.iboLength / 3;
          ++loadedKinds;
        }
        uniqueVisTris += tris;
        placedVisTris += tris * kv.second;
        top.emplace_back(tris * kv.second, kv.first);
      }
      std::sort(top.begin(), top.end(), [](auto& a, auto& b){ return a.first > b.first; });
      std::fprintf(stderr, "vob unique: candidates=%zu kinds=%zu loaded=%zu uniqueVisualTris=%zu placedVisualTris=%zu\n",
                   cand, kinds.size(), loadedKinds, uniqueVisTris, placedVisTris);
      for (size_t i = 0; i < top.size() && i < 20; ++i)
        std::fprintf(stderr, "  vobvis %-48s placedTris=%zu copies=%zu\n", top[i].second.c_str(), top[i].first,
                     kinds[top[i].second]);
      for (auto& kv : kinds) if (kv.second >= 5) {
        const ProtoMesh* pm = Resources::loadMesh(kv.first);
        (void)pm;
      }
    }
    if (const char* outPath = std::getenv("G3DS_OG_BAKE_COLLISION"); outPath != nullptr && *outPath != '\0') {
      PortEngine::CollisionBakeStats st;
      std::string err;
      float cellCm = 750.0f;
      if (const char* cellEnv = std::getenv("G3DS_OG_COLLISION_CELL_CM"); cellEnv != nullptr && *cellEnv != '\0')
        cellCm = std::strtof(cellEnv, nullptr);
      const bool ok = PortEngine::bakeWorldCollision(world.world_mesh, "", outPath, &st, &err, cellCm);
      std::fprintf(stderr,
                   "collision bake: ok=%d chunks=%u parts=%u tris=%u water=%u verts=%u mats=%u coarsened=%u "
                   "maxErr=%.3f bytes=%llu%s%s\n",
                   ok ? 1 : 0, st.chunks, st.parts, st.triangles, st.waterTriangles, st.vertices, st.materials,
                   st.coarsenedChunks, st.maxPosError, (unsigned long long)st.bytes,
                   ok ? "" : " error=", ok ? "" : err.c_str());
      std::fflush(stderr);
      if (ok && std::getenv("G3DS_OG_VERIFY_COLLISION") != nullptr) {
        std::string verr;
        const bool vok = PortEngine::verifyWorldCollision(world.world_mesh, outPath, &verr);
        std::fprintf(stderr, "collision verify: ok=%d%s%s\n", vok ? 1 : 0, vok ? "" : " error=", vok ? "" : verr.c_str());
        std::fflush(stderr);
      }
    }
    if (const char* outPath = std::getenv("G3DS_OG_BAKE_LEGACY_COLLISION"); outPath != nullptr && *outPath != '\0') {
      const char* legacyPak = std::getenv("G3DS_OG_LEGACY_PAK");
      PortEngine::CollisionBakeStats st;
      std::string err;
      const bool ok = PortEngine::bakeLegacyWorldCollision(legacyPak, wname.c_str(), &world.world_mesh, outPath, &st, &err, 500.0f);
      std::fprintf(stderr,
                   "legacy collision bake: ok=%d chunks=%u parts=%u tris=%u water=%u verts=%u mats=%u coarsened=%u "
                   "maxErr=%.3f bytes=%llu%s%s\n",
                   ok ? 1 : 0, st.chunks, st.parts, st.triangles, st.waterTriangles, st.vertices, st.materials,
                   st.coarsenedChunks, st.maxPosError, (unsigned long long)st.bytes,
                   ok ? "" : " error=", ok ? "" : err.c_str());
      std::fflush(stderr);
    }
    if (const char* vobOut = std::getenv("G3DS_OG_BAKE_VOB_COLLISION"); vobOut != nullptr && *vobOut != '\0') {
      PortEngine::VobCollisionBakeStats st;
      std::string err;
      const bool ok = PortEngine::bakeStaticVobCollision(world.world_vobs, vobOut, &st, &err);
      std::fprintf(stderr,
                   "vob collision bake result: ok=%d kinds=%u instances=%u tris=%u verts=%u bytes=%llu%s%s\n",
                   ok ? 1 : 0, st.kinds, st.instances, st.triangles, st.vertices, (unsigned long long)st.bytes,
                   ok ? "" : " error=", ok ? "" : err.c_str());
      std::fflush(stderr);
    }
    if (const char* wpOut = std::getenv("G3DS_OG_BAKE_WAYPOINTS"); wpOut != nullptr && *wpOut != '\0') {
      const char* colPath = std::getenv("G3DS_OG_COLLISION_CACHE");
      std::vector<PortEngine::WaypointGroundQuery> freePos, startPos;
      auto collect = [&](const auto& self, const zenkit::VirtualObject& v) -> void {
        if (v.type == zenkit::VirtualObjectType::zCVobSpot)
          freePos.push_back({v.position.x, v.position.y, v.position.z});
        else if (v.type == zenkit::VirtualObjectType::zCVobStartpoint)
          startPos.push_back({v.position.x, v.position.y, v.position.z});
        for (const auto& c : v.children) if (c) self(self, *c);
      };
      for (const auto& r : world.world_vobs) if (r) collect(collect, *r);
      std::string werr;
      uint32_t wcount = 0;
      const bool wok = colPath != nullptr && world.way_net &&
                       PortEngine::bakeWaypointGround(*world.way_net, freePos, startPos, colPath, wpOut, &wcount, &werr);
      std::fprintf(stderr, "waypoint ground: ok=%d count=%u%s%s\n", wok ? 1 : 0, wcount,
                   wok ? "" : " error=", wok ? "" : werr.c_str());
      std::fflush(stderr);
    }
#endif
    PortEngine::ogDiag("world parsed verts=%u idx=%u mats=%u vobs=%u ms=%.0f",
                       unsigned(world.world_mesh.vertices.size()),
                       unsigned(world.world_mesh.polygons.vertex_indices.size()),
                       unsigned(world.world_mesh.materials.size()),
                       unsigned(world.world_vobs.size()), g3::sys::timeMs() - tWorld);
    {
      const auto& bt = world.world_bsp_tree;
      size_t sectorIndices = 0;
      for (const auto& s : bt.sectors) sectorIndices += s.node_indices.size() + s.portal_polygon_indices.size();
      PortEngine::ogDiag("world sizes bsp nodes=%u(%uB) polyIdx=%u leafPolys=%u leafNodes=%u lights=%u sectors=%u/%u portals=%u",
                         unsigned(bt.nodes.size()), unsigned(bt.nodes.size()*sizeof(zenkit::BspNode)),
                         unsigned(bt.polygon_indices.size()), unsigned(bt.leaf_polygons.size()),
                         unsigned(bt.leaf_node_indices.size()), unsigned(bt.light_points.size()),
                         unsigned(bt.sectors.size()), unsigned(sectorIndices),
                         unsigned(bt.portal_polygon_indices.size()));
      PortEngine::ogDiag("world sizes mesh verts=%u features=%u geometry=%u vIdx=%u matIdx=%u featIdx=%u lmIdx=%u flags=%u",
                         unsigned(world.world_mesh.vertices.size()), unsigned(world.world_mesh.features.size()),
                         unsigned(world.world_mesh.geometry.size()),
                         unsigned(world.world_mesh.polygons.vertex_indices.size()),
                         unsigned(world.world_mesh.polygons.material_indices.size()),
                         unsigned(world.world_mesh.polygons.feature_indices.size()),
                         unsigned(world.world_mesh.polygons.lightmap_indices.size()),
                         unsigned(world.world_mesh.polygons.flags.size()));
    }
    PortEngine::ogDiagMem("world zen loaded");

    loadProgress(20);
    auto& worldMesh = world.world_mesh;

#if defined(__3DS__) || defined(G3DS_RG52)
    const double tMesh = g3::sys::timeMs();
    // The console cannot hold OpenGothic's padded 64-vertex meshlets for the
    // full world. Keep a compact local-mesh landscape for rendering and give
    // WorldView a tiny bounding proxy so object rendering/camera bounds still
    // work unchanged.
    const bool useLegacyWorld = PortEngine::legacyWorldEnabled();
    float legacyMn[3] = {0, 0, 0}, legacyMx[3] = {0, 0, 0};
    if (useLegacyWorld) {
#ifdef __3DS__
      if (collisionCache) {
        const float* bmn = collisionCache->bbMin();
        const float* bmx = collisionCache->bbMax();
        for (int a = 0; a < 3; ++a) legacyMn[a] = bmn[a], legacyMx[a] = bmx[a];
      } else
#endif
      if (!worldMesh.vertices.empty()) {
        for (int a = 0; a < 3; ++a) legacyMn[a] = 1e30f, legacyMx[a] = -1e30f;
        for (const auto& v : worldMesh.vertices) {
          legacyMn[0] = std::min(legacyMn[0], v.x); legacyMx[0] = std::max(legacyMx[0], v.x);
          legacyMn[1] = std::min(legacyMn[1], v.y); legacyMx[1] = std::max(legacyMx[1], v.y);
          legacyMn[2] = std::min(legacyMn[2], v.z); legacyMx[2] = std::max(legacyMx[2], v.z);
        }
      }
      PortEngine::ogDiag("world terrain skipped: Legacy g3::World active");
    } else {
      PortEngine::terrain().build(worldMesh);
      PortEngine::ogDiag("world terrain chunks=%u verts=%u idx=%u",
                         unsigned(PortEngine::terrain().chunks().size()),
                         unsigned(PortEngine::terrain().vertices().size()),
                         unsigned(PortEngine::terrain().indices().size()));
      PortEngine::ogDiag("world terrain ms=%.0f", g3::sys::timeMs() - tMesh);
      PortEngine::ogDiagMem("world terrain built");
    }
    // The visual-only arrays are already copied into the compact terrain.
    // Collision packing only needs vertices, triangle indices and material
    // indices, so release the feature/geometry copies before building Bullet.
    worldMesh.features.shrink_to_fit();
    std::vector<zenkit::Polygon>().swap(worldMesh.geometry);
    std::vector<uint32_t>().swap(worldMesh.polygon_vertex_indices);
    std::vector<uint32_t>().swap(worldMesh.polygon_feature_indices);
    std::vector<uint32_t>().swap(worldMesh.polygons.feature_indices);
    std::vector<int32_t>().swap(worldMesh.polygons.lightmap_indices);
    std::vector<zenkit::PolygonFlagSet>().swap(worldMesh.polygons.flags);
    std::vector<zenkit::LightMap>().swap(worldMesh.lightmaps);
    PortEngine::ogDiagMem("world visual parts freed");
    // Build collision before allocating the object renderer; release the raw
    // ZenKit mesh before converting the VOB tree to keep the peak below the
    // console heap.
    const double tDyn = g3::sys::timeMs();
#ifdef __3DS__
    if (collisionCache)
      wdynamic.reset(new DynamicWorld(this,worldMesh,std::move(collisionCache),std::move(vobCollision)));
    else
#endif
      wdynamic.reset(new DynamicWorld(this,worldMesh));
    PortEngine::ogDiag("world dynamic ms=%.0f", g3::sys::timeMs() - tDyn);
    PortEngine::ogDiagMem("world dynamic built");
    world.world_mesh = zenkit::Mesh();
    PortEngine::ogDiagMem("world mesh freed");
    {
      float mn[3], mx[3];
      if (useLegacyWorld) {
        for (int a = 0; a < 3; ++a) mn[a] = legacyMn[a], mx[a] = legacyMx[a];
      } else {
        PortEngine::terrain().bounds(mn, mx);
      }
      zenkit::Mesh proxy;
      proxy.vertices.resize(3);
      proxy.vertices[0] = {mn[0], mn[1], mn[2]};
      proxy.vertices[1] = {mx[0], mn[1], mn[2]};
      proxy.vertices[2] = {mn[0], mx[1], mx[2]};
      proxy.features.resize(3);
      proxy.features[0].normal = {0.0f, 1.0f, 0.0f};
      proxy.features[1].normal = {0.0f, 1.0f, 0.0f};
      proxy.features[2].normal = {0.0f, 1.0f, 0.0f};
      proxy.polygons.vertex_indices = {0, 1, 2};
      proxy.polygons.feature_indices = {0, 1, 2};
      proxy.polygons.material_indices = {0};
      proxy.materials.resize(1);
      proxy.materials[0].group = zenkit::MaterialGroup::NONE;
      proxy.materials[0].alpha_func = zenkit::AlphaFunction::NONE;
      const double tView = g3::sys::timeMs();
      PackedMesh vmesh(proxy,PackedMesh::PK_VisualLnd);
      wview.reset(new WorldView(vmesh, wname));
      PortEngine::ogDiag("world view ms=%.0f", g3::sys::timeMs() - tView);
      PortEngine::ogDiagMem("world view built");
    }
#else
    auto wdynamicFut = std::async(std::launch::async, [&]() {
      Workers::setThreadName("Loading: BVH thread");
      return std::unique_ptr<DynamicWorld>(new DynamicWorld(this,worldMesh));
      });
    auto wviewFut = std::async(std::launch::async, [&]() {
      Workers::setThreadName("Loading: PackedMesh thread");
      PackedMesh vmesh(worldMesh,PackedMesh::PK_VisualLnd);
      return std::unique_ptr<WorldView>(new WorldView(vmesh, wname));
      });
#endif

    loadProgress(30);

    {
      bsp.nodes             = std::move(world.world_bsp_tree.nodes);
      bsp.sectors           = std::move(world.world_bsp_tree.sectors);
      bsp.leaf_node_indices = std::move(world.world_bsp_tree.leaf_node_indices);
      bsp.sectorsData.resize(bsp.sectors.size());
      world.world_bsp_tree  = zenkit::BspTree();
    }
    loadProgress(50);

#if !defined(__3DS__) && !defined(G3DS_RG52)
    wview = wviewFut.get();
    loadProgress(60);

    wdynamic = wdynamicFut.get();
    world.world_mesh = zenkit::Mesh();
    loadProgress(70);
#else
    loadProgress(70);
#endif

    globFx.reset(new GlobalEffects(*this));
    wmatrix.reset(new WayMatrix(*this, *world.way_net));
    world.way_net.reset();
    PortEngine::ogDiagMem("world before vobs");
    const double tVobs = g3::sys::timeMs();
#ifdef __3DS__
    if (streamVobs) {
      uint32_t vobOffset = PortEngine::legacyVobTreeOffset();
      if (vobOffset == 0) throw std::runtime_error("missing VobTree stream offset");
      auto binary = openVobTreeCache(*buf, vobOffset, version().game, wname);
      PortEngine::ogDiag("world vbt source=%s checkMs=%.0f", binary ? "binary" : "zen", g3::sys::timeMs()-tVobs);
      if (binary) {
        buf = std::move(binary);
        vobOffset = 0;
      }
      buf->seek(0, zenkit::Whence::BEG);
      auto ar = zenkit::ReadArchive::from(buf.get());
      if (vobOffset) buf->seek(static_cast<ssize_t>(vobOffset), zenkit::Whence::BEG);
      const int rootCount = ar->read_int();
      ar.reset();
      for (int i = 0; i < rootCount; ++i) {
        const size_t rootPos = buf->tell();
        // A fresh archive per root drops ZenKit's object cache (which keeps
        // every parsed VObject alive) as soon as the root is converted.
        buf->seek(0, zenkit::Whence::BEG);
        auto rootAr = zenkit::ReadArchive::from(buf.get());
        buf->seek(static_cast<ssize_t>(rootPos), zenkit::Whence::BEG);
        auto root = zenkit::parse_vob_tree(*rootAr, gver);
        if (root) {
          wobj.addRoot(root, startup);
          root.reset();
        }
        rootAr.reset();
        if ((i % 4) == 3 || i + 1 == rootCount) {
          PortEngine::ogDiag("world vob stream %d/%d", i + 1, rootCount);
          PortEngine::ogDiagMem("vob stream");
        }
      }
      PortEngine::ogDiag("world vobs streamed roots=%d ms=%.0f", rootCount, g3::sys::timeMs() - tVobs);
      PortEngine::ogDiagMem("world vobs streamed");
      buf.reset();
    } else
#endif
    {
      for(auto& vob:world.world_vobs)
        wobj.addRoot(vob,startup);
      PortEngine::ogDiag("world vobs roots=%u ms=%.0f", unsigned(world.world_vobs.size()), g3::sys::timeMs() - tVobs);
    }
    // Vob trees copy everything they keep; release the raw ZenKit tree before
    // the way-network index is built so the tight 3DS heap has room.
    std::vector<std::shared_ptr<zenkit::VirtualObject>>().swap(world.world_vobs);
    if (!streamVobs)
      buf.reset();
    wsound.shrinkToFit();
#ifdef __3DS__
    movers.shrink_to_fit();
#endif
    PortEngine::ogDiagMem("world after vobs");
    PortEngine::ogLoadStatsDump("world after vobs");

    const double tWm = g3::sys::timeMs();
    wmatrix->buildIndex();
    PortEngine::ogDiag("world waynet ms=%.0f total=%.0f", g3::sys::timeMs() - tWm, g3::sys::timeMs() - tWorld);
    loadProgress(100);
    PortEngine::ogLoadStatsDump("world done");
    PortEngine::ogDiagMem("world done");
    }
  catch(const std::exception& e) {
    PortEngine::ogDiag("world exception: %s", e.what());
    Tempest::Log::e("unable to load landscape mesh");
    throw;
    }
  catch(...) {
    PortEngine::ogDiag("world exception: unknown");
    Tempest::Log::e("unable to load landscape mesh");
    throw;
    }
  }

World::~World() {
#if defined(__3DS__) || defined(G3DS_RG52)
  PortEngine::terrain().clear();
#endif
  }

void World::createPlayer(std::string_view cls) {
  size_t id = script().findSymbolIndex(cls);
  if(id==size_t(-1))
    return;
  std::string_view waypoint = wmatrix->startPoint().name;
  auto             npc      = std::make_unique<Npc>(*this, id, waypoint, NpcProcessPolicy::Player);
  npcPlayer = wobj.insertPlayer(std::move(npc), waypoint);
  game.script()->setInstanceNPC("HERO",*npcPlayer);
  }

void World::insertPlayer(std::unique_ptr<Npc> &&npc, std::string_view waypoint) {
  if(npc==nullptr)
    return;
  npcPlayer = wobj.insertPlayer(std::move(npc),waypoint);
  game.script()->setInstanceNPC("HERO",*npcPlayer);
  }

void World::setPlayer(Npc* npc) {
  if(npc==nullptr)
    return;
  npcPlayer->setProcessPolicy(NpcProcessPolicy::AiNormal);
  if(!npcPlayer->isDead()) {
    npcPlayer->resumeAiRoutine();
    }

  npc->setProcessPolicy(NpcProcessPolicy::Player);
  npc->clearState(true);
  npc->clearAiQueue();

  for(size_t i=0;i<PERC_Count;++i)
    npc->setPerceptionDisable(PercType(i));

  npcPlayer = npc;
  }

void World::postInit() {
  // NOTE: level inspector override player stats globaly
  // lvlInspector.reset(new Npc(*this,script().getSymbolIndex("PC_Levelinspektor"),""));

  // game.script()->inserNpc("Snapper",wmatrix->startPoint().name);
  }

void World::load(Serialize &fin) {
  fin.setContext(this);
  fin.setEntry("worlds/",wname,"/world");

  uint32_t sz=0;
  fin.read(sz);
  std::string tag;
  for(size_t i=0;i<sz;++i) {
    int32_t guild=GIL_NONE;
    fin.read(tag,guild);
    if(auto p = portalAt(tag))
      p->guild = guild;
    }

  wobj.load(fin);
  npcPlayer = wobj.findHero();
  }

void World::save(Serialize &fout) {
  fout.setContext(this);
  fout.setEntry("worlds/",wname,"/world");

  fout.write(uint32_t(bsp.sectorsData.size()));
  for(size_t i=0;i<bsp.sectorsData.size();++i) {
    fout.write(bsp.sectors[i].name,bsp.sectorsData[i].guild);
    }

  wobj.save(fout);
  }

uint32_t World::npcId(const Npc *ptr) const {
  return wobj.npcId(ptr);
  }

Npc *World::npcById(uint32_t id) {
  if(id<wobj.npcCount())
    return &wobj.npc(id);
  return nullptr;
  }

uint32_t World::npcCount() const {
  return uint32_t(wobj.npcCount());
  }

#ifdef __3DS__
const std::vector<uint32_t>& World::animNpcCandidates() const {
  return wobj.npcAnimCandidates();
  }
#endif

uint32_t World::mobsiId(const Interactive* ptr) const {
  return wobj.mobsiId(ptr);
  }

Interactive* World::mobsiById(uint32_t id) {
  if(id<wobj.mobsiCount())
    return &wobj.mobsi(id);
  return nullptr;
  }

uint32_t World::itmId(const void *ptr) const {
  return wobj.itmId(ptr);
  }

Item *World::itmById(uint32_t id) {
  if(id<wobj.itmCount())
    return &wobj.itm(id);
  return nullptr;
  }

void World::runEffect(Effect&& e) {
  wobj.runEffect(std::move(e));
  }

void World::stopEffect(const VisualFx& root) {
  auto* vfx = &root;
  while(vfx!=nullptr) {
    globFx->stopEffect(*vfx);
    vfx = vfx->emFXCreate;
    }
  wobj.stopEffect(root);
  }

GlobalFx World::addGlobalEffect(std::string_view what, uint64_t len, const std::string* argv, size_t argc) {
  return globFx->startEffect(what,len,argv,argc);
  }

MeshObjects::Mesh World::addView(std::string_view visual) const {
  return addView(visual,0,0,0);
  }

MeshObjects::Mesh World::addView(std::string_view visual, int32_t headTex, int32_t teetTex, int32_t bodyColor) const {
#ifdef __3DS__
  if(PortEngine::legacyWorldEnabled())
    return MeshObjects::Mesh();
#endif
  return view()->addView(visual,headTex,teetTex,bodyColor);
  }

MeshObjects::Mesh World::addView(const zenkit::IItem& itm) {
#ifdef __3DS__
  if(PortEngine::legacyWorldEnabled())
    return MeshObjects::Mesh();
#endif
  return view()->addView(itm.visual,itm.material,0,itm.material);
  }

MeshObjects::Mesh World::addView(const ProtoMesh* visual) {
#ifdef __3DS__
  if(PortEngine::legacyWorldEnabled())
    return MeshObjects::Mesh();
#endif
  return view()->addView(visual);
  }

MeshObjects::Mesh World::addAtachView(const ProtoMesh::Attach& visual, const int32_t version) {
#ifdef __3DS__
  if(PortEngine::legacyWorldEnabled())
    return MeshObjects::Mesh();
#endif
  return view()->addAtachView(visual,version);
  }

MeshObjects::Mesh World::addStaticView(const ProtoMesh* visual, bool staticDraw) {
#ifdef __3DS__
  if(PortEngine::legacyWorldEnabled())
    return MeshObjects::Mesh();
#endif
  return view()->addStaticView(visual,staticDraw);
  }

MeshObjects::Mesh World::addStaticView(std::string_view visual) {
#ifdef __3DS__
  if(PortEngine::legacyWorldEnabled())
    return MeshObjects::Mesh();
#endif
  return view()->addStaticView(visual);
  }

MeshObjects::Mesh World::addDecalView(const zenkit::VisualDecal& decal) {
  return view()->addDecalView(decal);
  }

LightGroup::Light World::addLight(const zenkit::VLight& vob) {
  return view()->addLight(vob, tickCount());
  }

LightGroup::Light World::addLight(std::string_view preset) {
  return view()->addLight(preset, tickCount());
  }

PfxEmitter World::addPfxView(std::string_view visual) {
  return wview->addPfxView(Gothic::inst().loadParticleFx(visual));
  }

PfxEmitter World::addPfxView(const ParticleFx* effect) {
  return wview->addPfxView(effect);
  }

PfxEmitter World::addPfxView(const zenkit::VirtualObject& vob) {
  return wview->addPfxView(vob);
  }

void World::updateAnimation(uint64_t dt) {
  wobj.updateAnimation(dt);
  }

void World::resetPositionToTA() {
  wobj.resetPositionToTA();
  }

std::unique_ptr<Npc> World::takeHero() {
  return wobj.takeNpc(npcPlayer);
  }

Item* World::findItemByInstance(size_t instance, size_t n) {
  return wobj.findItemByInstance(instance,n);
  }

Npc *World::findNpcByInstance(size_t instance, size_t n) {
  return wobj.findNpcByInstance(instance,n);
  }

std::string_view World::roomAt(const Tempest::Vec3& p) {
  if(bsp.nodes.empty())
    return "";

  const auto* node=&bsp.nodes[0];

  while(true) {
    const auto v    = node->plane;
    float        sgn  = v.x*p.x + v.y*p.y + v.z*p.z - v.w;
    uint32_t     next = (sgn>0) ? uint32_t(node->front_index) : uint32_t(node->back_index);
    if(next>=bsp.nodes.size())
      break;

    node = &bsp.nodes[next];
    }

  if(node->bbox.min.x <= p.x && p.x <node->bbox.max.x &&
     node->bbox.min.y <= p.y && p.y <node->bbox.max.y &&
     node->bbox.min.z <= p.z && p.z <node->bbox.max.z) {
    return roomAt(*node);
    }

  return "";
  }

std::string_view World::roomAt(const zenkit::BspNode& node) {
  const std::string* ret=nullptr;
  size_t       count=0;
  auto         id = &node-bsp.nodes.data();(void)id;

  for(auto& i:bsp.sectors) {
    for(auto r:i.node_indices)
      if(r<bsp.leaf_node_indices.size()){
        size_t idx = bsp.leaf_node_indices[r];
        if(idx>=bsp.nodes.size())
          continue;
        if(&bsp.nodes[idx]==&node) {
          ret = &i.name;
          count++;
          }
        }
    }
  if(count==1) {
    // TODO: portals
    return *ret;
    }
  static std::string empty;
  return empty;
  }

World::BspSector* World::portalAt(std::string_view tag) {
  if(tag.empty())
    return nullptr;

  for(size_t i=0;i<bsp.sectors.size();++i)
    if(bsp.sectors[i].name==tag)
      return &bsp.sectorsData[i];
  return nullptr;
  }

void World::scaleTime(uint64_t& dt) {
  globFx->scaleTime(dt);
  }

#ifdef __3DS__
namespace {
struct WtickPerf {
  double obj=0, dyn=0, snd=0, fx=0, total=0;
  uint32_t n=0;
  void add(double a,double b,double c,double d,double e) {
    obj+=a; dyn+=b; snd+=c; fx+=d; total+=e; ++n;
    if(n < 60) return;
    const double s = 1.0/double(n);
    PortEngine::ogDiag("runtime.wtick n=%u obj=%.2f dyn=%.2f snd=%.2f fx=%.2f total=%.2f",
                       unsigned(n),obj*s,dyn*s,snd*s,fx*s,total*s);
    *this = WtickPerf();
  }
};
WtickPerf gWtickPerf;
}
#endif

#ifdef G3DS_RG52
#include "../../../platform/rg52/timing.h"
#endif
void World::tick(uint64_t dt) {
  static bool doTicks=true;
  if(!doTicks)
    return;
#ifdef __3DS__
  const double wt0 = g3::sys::timeMs();
  const double wtObj0 = wt0;
  wobj.tick(dt,dt);
  const double wt1 = g3::sys::timeMs();
  wdynamic->tick(dt);
  const double wt2 = g3::sys::timeMs();
  if(auto pl = player())
    wsound.tick(*pl);
  const double wt3 = g3::sys::timeMs();
  globFx->tick(dt);
  const double wt4 = g3::sys::timeMs();
  gWtickPerf.add(wt1-wtObj0, wt2-wt1, wt3-wt2, wt4-wt3, wt4-wt0);
  return;
#endif
#if defined(__3DS__) && defined(G3DS_OG_PROFILE)
  static uint32_t dbgTick = 0;
  const uint64_t t0 = g3::sys::timeMs();
  wobj.tick(dt,dt);
  const uint64_t t1 = g3::sys::timeMs();
  wdynamic->tick(dt);
  const uint64_t t2 = g3::sys::timeMs();
  const auto* cc = wdynamic->collisionCachePtr();
  if (dbgTick < 16 || (t2 - t0) > 500) {
    if (cc != nullptr)
      PortEngine::ogDiag("runtime.col tick=%u reads=%llu bytes=%llu evict=%llu hit=%llu miss=%llu msgS=%llu msgW=%llu msgM=%llu skip=%llu cached=%llu",
                         unsigned(dbgTick), (unsigned long long)cc->readCalls(),
                         (unsigned long long)cc->readBytes(), (unsigned long long)cc->evictionCount(),
                         (unsigned long long)cc->cacheHits(), (unsigned long long)cc->cacheMisses(),
                         (unsigned long long)cc->missSolidOnly(), (unsigned long long)cc->missWaterOnly(),
                         (unsigned long long)cc->missMixed(), (unsigned long long)cc->layerSkipped(),
                         (unsigned long long)cc->cachedBytes());
    else
      PortEngine::ogDiag("runtime.col tick=%u cache=none", unsigned(dbgTick));
    const auto* vc = wdynamic->vobCollisionPtr();
    if (vc != nullptr)
      PortEngine::ogDiag("runtime.vob tick=%u reads=%llu bytes=%llu evict=%llu hit=%llu miss=%llu cached=%llu",
                         unsigned(dbgTick), (unsigned long long)vc->kindReads(),
                         (unsigned long long)vc->kindBytesRead(), (unsigned long long)vc->kindEvictions(),
                         (unsigned long long)vc->kindHits(), (unsigned long long)vc->kindMisses(),
                         (unsigned long long)vc->cachedKindBytes());
  }
  if(auto pl = player())
    wsound.tick(*pl);
  globFx->tick(dt);
  const uint64_t t3 = g3::sys::timeMs();
  if (dbgTick < 16 || (t3 - t0) > 500)
    PortEngine::ogDiag("runtime.world tick=%u obj=%llu dyn=%llu fx=%llu colHit=%llu colMiss=%llu cap=%llu",
                       unsigned(dbgTick), (unsigned long long)(t1 - t0),
                       (unsigned long long)(t2 - t1), (unsigned long long)(t3 - t2),
                       (unsigned long long)gOgColHits, (unsigned long long)gOgColMisses,
                       (unsigned long long)gOgColCapsuleCalls);
  ++dbgTick;
#elif defined(G3DS_RG52)
  { rgtime::Timer timer(rgtime::Objects); wobj.tick(dt,dt); }
  { rgtime::Timer timer(rgtime::Physics); wdynamic->tick(dt); }
  { rgtime::Timer timer(rgtime::Sound); if(auto pl=player()) wsound.tick(*pl); }
  globFx->tick(dt);
#else
  wobj.tick(dt,dt);
  wdynamic->tick(dt);
  if(auto pl = player())
    wsound.tick(*pl);
  globFx->tick(dt);
#endif
  }

uint64_t World::tickCount() const {
  return game.tickCount();
  }

void World::setDayTime(int32_t h, int32_t min) {
  gtime now     = game.time();
  auto  day     = now.day();
  gtime dayTime = now.timeInDay();
  gtime next    = gtime(h,min);

  if(dayTime<=next){
    game.setTime(gtime(day,h,min));
    } else {
    game.setTime(gtime(day+1,h,min));
    }
  wobj.resetPositionToTA();
  }

gtime World::time() const {
  return game.time();
  }

Focus World::validateFocus(const Focus &def) {
  Focus ret = def;
  ret.npc         = wobj.validateNpc(ret.npc);
  ret.interactive = wobj.validateInteractive(ret.interactive);
  ret.item        = wobj.validateItem(ret.item);
  if(npcPlayer!=nullptr) {
    if(ret.npc!=nullptr && !g3::og::isValidSpellTargetForPlayer(*npcPlayer,*ret.npc))
      ret.npc = nullptr;
    if(ret.item!=nullptr && !g3::og::isValidSpellTargetForPlayer(*npcPlayer,*ret.item))
      ret.item = nullptr;
    if(ret.interactive!=nullptr && !g3::og::isValidSpellTargetForPlayer(*npcPlayer,*ret.interactive))
      ret.interactive = nullptr;
    }
  if(ret.npc!=nullptr && npcPlayer!=nullptr && !script().dmaCanFocusNpc(*ret.npc, npcPlayer->weaponState()!=WeaponState::NoWeapon))
    ret.npc = nullptr;

  return ret;
  }

// Archolos 2.0 GAME:StepBackTurnToEnemy (default = 1 when the key is absent).
namespace g3::og {
bool stepBackTurnToEnemyEnabled() {
  return parseStepBackTurnToEnemy(Gothic::settingsGetS("GAME", "StepBackTurnToEnemy"));
  }

void writeSaveContentMeta(Serialize& fout, const SaveContentMeta& meta) {
  fout.setEntry("meta/content");
  uint32_t magic = kSaveContentMetaMagic;
  uint16_t version = kSaveContentMetaVersion;
  fout.write(magic, version);
  fout.write(meta.profile, meta.hardcore, meta.initialHardcore, meta.reserved);
  uint16_t gameVersion = meta.gameVersion;
  uint16_t reserved2   = meta.reserved2;
  fout.write(gameVersion, reserved2);
  fout.write(meta.symbolCount, meta.scriptFingerprint);
  char display[48] = {};
  std::memcpy(display, meta.displayWorld, sizeof(display));
  display[sizeof(display) - 1] = '\0';
  fout.writeBytes(display, sizeof(display));
  }

bool readSaveContentMeta(Serialize& fin, SaveContentMeta& meta) {
  SaveContentMeta out;
  try {
    if(!fin.setEntry("meta/content"))
      return false;
    uint32_t magic = 0;
    uint16_t version = 0;
    fin.read(magic, version);
    if(magic!=kSaveContentMetaMagic || version!=kSaveContentMetaVersion)
      return false;
    out.magic   = magic;
    out.version = version;
    fin.read(out.profile, out.hardcore, out.initialHardcore, out.reserved);
    fin.read(out.gameVersion, out.reserved2);
    fin.read(out.symbolCount, out.scriptFingerprint);
    char display[48] = {};
    fin.readBytes(display, sizeof(display));
    display[sizeof(display) - 1] = '\0';
    std::memcpy(out.displayWorld, display, sizeof(out.displayWorld));
    if(out.profile > uint8_t(ContentProfile::Archolos2))
      return false;
    meta = out;
    return true;
    } catch(const std::exception&) {
    } catch(...) {
    }
  return false;
  }
}

namespace {
bool scriptIsArcholos2(GameScript& script) {
  bool bound = false;
  if(g3::og::archolosIsArcholos2(&script,&bound))
    return true;
  if(bound)
    return false;
  return script.hasSymbolName("ARCHOLOSPATCHESAPPLIED") &&
         script.hasSymbolName("SPL_TRFVOLKERDOG") &&
         script.hasSymbolName("SPELL_LOGIC_TRFDOGGO");
  }

int picklockSpellId(GameScript& script) {
  auto& vm = script.getVm();
  auto* s = vm.find_symbol_by_name("SPL_PICKLOCK");
  if(s==nullptr || s->type()!=zenkit::DaedalusDataType::INT || s->count()==0)
    return -1;
  try {
    return s->get_int();
    } catch(...) {
    return -1;
    }
  }

struct SpellCollideCacheEntry {
  const World* world = nullptr;
  uint64_t     tick  = ~uint64_t(0);
  const Npc*   player = nullptr;
  const Npc*   candidate = nullptr;
  int32_t      spellId = 0;
  bool         allow = true;
  };

bool npcCollideAllowedBySpell(const Npc& player, const Npc& candidate, int32_t spellId) {
  constexpr unsigned kCacheSize = 16;
  static thread_local SpellCollideCacheEntry cache[kCacheSize] = {};
  static thread_local unsigned next = 0;
  World& world = const_cast<Npc&>(player).world();
  GameScript& script = world.script();
  const uint64_t tick = world.tickCount();
  for(auto& e:cache) {
    if(e.world==&world && e.tick==tick && e.player==&player &&
       e.candidate==&candidate && e.spellId==spellId)
      return e.allow;
    }
  bool allow = true;
  try {
    const CollideMask mask = script.canNpcCollideWithSpell(
        const_cast<Npc&>(candidate), const_cast<Npc*>(&player), spellId);
    allow = (mask != COLL_DONOTHING);
    } catch(const std::exception&) {
    allow = true;
    } catch(...) {
    allow = true;
    }
  SpellCollideCacheEntry& e = cache[next % kCacheSize];
  ++next;
  e.world = &world;
  e.tick = tick;
  e.player = &player;
  e.candidate = &candidate;
  e.spellId = spellId;
  e.allow = allow;
  return allow;
  }

bool spellInfoForPlayer(const Npc& player, GameScript*& script, int32_t& spellId, TargetType& type) {
  script = nullptr;
  spellId = 0;
  type = TARGET_TYPE_ALL;
  if(player.weaponState()!=WeaponState::Mage)
    return false;
  const Item* weapon = player.inventory().activeWeapon();
  if(weapon==nullptr || !weapon->isSpellOrRune())
    return false;
  script = &const_cast<Npc&>(player).world().script();
  spellId = weapon->spellId();
  const auto& spl = script->spellDesc(spellId);
  type = TargetType(spl.target_collect_type);
  return true;
  }
}

namespace g3::og {
bool isValidSpellTargetForPlayer(const Npc& player, const Npc& candidate) {
  GameScript* script = nullptr;
  int32_t spellId = 0;
  TargetType type = TARGET_TYPE_ALL;
  if(!spellInfoForPlayer(player,script,spellId,type))
    return true;
  if(!candidate.isTargetableBySpell(type))
    return false;
  if(!scriptIsArcholos2(*script))
    return true;
  return npcCollideAllowedBySpell(player,candidate,spellId);
  }

bool isValidSpellTargetForPlayer(const Npc& player, const Item&) {
  GameScript* script = nullptr;
  int32_t spellId = 0;
  TargetType type = TARGET_TYPE_ALL;
  if(!spellInfoForPlayer(player,script,spellId,type))
    return true;
  if(!scriptIsArcholos2(*script))
    return true;
  return (type & (TARGET_TYPE_ALL | TARGET_TYPE_ITEMS)) != 0;
  }

bool isValidSpellTargetForPlayer(const Npc& player, const Interactive& candidate) {
  GameScript* script = nullptr;
  int32_t spellId = 0;
  TargetType type = TARGET_TYPE_ALL;
  if(!spellInfoForPlayer(player,script,spellId,type))
    return true;
  if(!scriptIsArcholos2(*script))
    return true;
  // Archolos 2.0 SPELL_PICKLOCK_FOCUS: the picklock spell targets locked
  // OCMOBLOCKABLE mobs (its target_collect_type is TARGET_TYPE_MOB = 128,
  // which is not part of the vanilla TargetType mask).
  const int pickId = picklockSpellId(*script);
  if(pickId>=0 && spellId==pickId &&
     script->dmaSpellTarget(const_cast<Interactive&>(candidate), type))
    return true;
  return (type & TARGET_TYPE_ALL) != 0;
  }
}

Focus World::findFocus(const Npc &pl, const Focus& def) {
  auto  opt      = WorldObjects::NoFlg;
  auto  collAlgo = TARGET_COLLECT_FOCUS;
  auto  collType = TARGET_TYPE_ALL;
  auto& policy   = searchPolicy(pl,collAlgo,collType,opt);
  auto setFocus  = [&](const Focus& f) -> Focus {
    if(pl.isPlayer())
      g3::og::archolosSetFocusInteractive(&pl, f.interactive);
    return f;
    };

  WorldObjects::SearchOpt optNpc {policy.npc_range1,  policy.npc_range2,  policy.npc_azi,  collAlgo, collType, opt};
  WorldObjects::SearchOpt optMob {policy.mob_range1,  policy.mob_range2,  policy.mob_azi,  collAlgo};
  WorldObjects::SearchOpt optItm {policy.item_range1, policy.item_range2, policy.item_azi, collAlgo, collType};

  if(pl.weaponState()==WeaponState::NoWeapon) {
    // used only for dialogs it seems
    optNpc.rangeMax = std::max(optNpc.rangeMax, policy.npc_longrange);
    }

  auto ws = pl.weaponState();
  bool picklockPrio = false;
  if(ws==WeaponState::Mage) {
    if(auto w = pl.inventory().activeWeapon()) {
      GameScript& sc = script();
      const int pickId = picklockSpellId(sc);
      picklockPrio = pickId>=0 && w->spellId()==pickId &&
                     g3::og::archolosHasEngineHook(&sc,"SPELL_PICKLOCK_PRIO");
      }
    }
  auto n     = policy.npc_prio <0 ? nullptr : wobj.findNpcNear    (pl,def.npc,        optNpc);
  auto it    = policy.item_prio<0 ? nullptr : wobj.findItem       (pl,def.item,       optItm);
  auto inter = policy.mob_prio <0 ? nullptr : wobj.findInteractive(pl,def.interactive,optMob);
  if(ws==WeaponState::Bow || ws==WeaponState::CBow) {
    optMob.flags = WorldObjects::SearchFlg(WorldObjects::FcOverride | WorldObjects::NoRay);
    inter = wobj.findInteractive(pl,def.interactive,optMob);
    }
  // Archolos 2.0 SPELL_PICKLOCK_PRIO: while casting SPL_PICKLOCK, a locked
  // lockable interactive mob wins over NPC/item focus. Focus_Magic normally
  // has mob_prio = -1, so the locked-mob search bypasses that policy.
  if(picklockPrio) {
#ifdef __3DS__
    if(auto* mob = wobj.findInteractiveLocked(pl,def.interactive,optMob)) {
      static bool logged = false;
      if(!logged) {
        logged = true;
        PortEngine::ogDiag("archolos hook: SPELL_PICKLOCK_PRIO locked mob focus mob=%.*s",
                           int(mob->displayName().size()), mob->displayName().data());
        }
      return setFocus(Focus(*mob));
      }
#endif
    inter = nullptr;
    }

  if(policy.npc_prio>=policy.item_prio &&
     policy.npc_prio>=policy.mob_prio) {
    if(n)
      return setFocus(Focus(*n));
    if(policy.item_prio>=policy.mob_prio && it)
      return setFocus(Focus(*it));
    return setFocus(inter ? Focus(*inter) : Focus());
    }

  if(policy.mob_prio>=policy.item_prio &&
     policy.mob_prio>=policy.npc_prio) {
    if(inter)
      return setFocus(Focus(*inter));
    if(policy.npc_prio>=policy.item_prio && n)
      return setFocus(Focus(*n));
    return setFocus(it ? Focus(*it) : Focus());
    }

  if(policy.item_prio>=policy.mob_prio &&
     policy.item_prio>=policy.npc_prio) {
    if(it)
      return setFocus(Focus(*it));
    if(policy.npc_prio>=policy.mob_prio && n)
      return setFocus(Focus(*n));
    return setFocus(inter ? Focus(*inter) : Focus());
    }

  return setFocus(Focus());
  }

Focus World::findFocus(const Focus &def) {
  if(npcPlayer==nullptr || npcPlayer->interactive()!=nullptr) {
    if(npcPlayer!=nullptr)
      g3::og::archolosSetFocusInteractive(npcPlayer, nullptr);
    return Focus();
    }
  return findFocus(*npcPlayer,def);
  }

bool World::testFocusNpc(Npc* def) {
  auto  opt      = WorldObjects::NoFlg;
  auto  collAlgo = TARGET_COLLECT_FOCUS;
  auto  collType = TARGET_TYPE_ALL;
  auto& policy   = searchPolicy(*npcPlayer,collAlgo,collType,opt);

  WorldObjects::SearchOpt optNpc{policy.npc_range1, policy.npc_range2, policy.npc_azi, collAlgo, collType, opt};
  return wobj.testFocusNpc(*npcPlayer,def,optNpc);
  }

Interactive *World::availableMob(const Npc &pl, std::string_view name) {
  return wobj.availableMob(pl,name);
  }

Interactive* World::findInteractive(const Npc& pl) {
  WorldObjects::SearchOpt optMvMob;
  optMvMob.rangeMax = 100;
  optMvMob.flags    = WorldObjects::SearchFlg::NoAngle;

  return wobj.findInteractive(pl,nullptr,optMvMob);
  }

void World::triggerEvent(const TriggerEvent &e) {
  wobj.triggerEvent(e);
  }

void World::execTriggerEvent(const TriggerEvent& e) {
  if(e.timeBarrier > this->tickCount()) {
    triggerEvent(std::move(e));
    return;
    }

  bool emitted = wobj.execTriggerEvent(e);
  if(!emitted) {
    emitted = wsound.execTriggerEvent(e);
    }

  if(!emitted) {
    if(e.target=="EVT_LEFT_ROOM_01_TRAP_MOVER_FOR_DMG_MASTER" ||
       e.target=="EVT_LEFT_UP_01_TOGGLE_TRIGGER_01" ||
       e.target=="EVT_RIGHT_ROOM_01_SPAWN_ROT_02_SOUND" ||
       e.target=="NULL")
      return; // known problem on dragonisland.zen, skip for now
    Tempest::Log::d("unable to process trigger: \"",e.target,"\"");
    }
  }

void World::enableDefTrigger(AbstractTrigger& t) {
  wobj.enableDefTrigger(t);
  }

void World::enableTicks(AbstractTrigger& t) {
  wobj.enableTicks(t);
  }

void World::disableTicks(AbstractTrigger& t) {
  wobj.disableTicks(t);
  }

void World::setCurrentCs(CsCamera* cs) {
  wobj.setCurrentCs(cs);
  }

CsCamera* World::currentCs() const {
  return wobj.currentCs();
  }

bool World::isCutsceneLock() const {
  if(auto cs = wobj.currentCs())
    return !cs->isPlayerMovable();
  return false;
  }

void World::enableCollizionZone(CollisionZone& z) {
  wobj.enableCollizionZone(z);
  }

void World::disableCollizionZone(CollisionZone& z) {
  wobj.disableCollizionZone(z);
  }

void World::triggerChangeWorld(std::string_view world, std::string_view wayPoint) {
  game.changeWorld(world,wayPoint);
  }

void World::setMobRoutine(gtime time, std::string_view scheme, int32_t state) {
  wobj.setMobRoutine(time,scheme,state);
  }

void World::marchInteractives(DbgPainter &p) const {
  wobj.marchInteractives(p);
  }

void World::marchPoints(DbgPainter& p) const {
  wmatrix->marchPoints(p);
  }

void World::marchCsCameras(DbgPainter& p) const {
  wobj.marchCsCameras(p);
  }

void World::drawVobBoxNpcNear(DbgPainter& p) const {
  wobj.drawVobBoxNpcNear(p);
  }

AiOuputPipe *World::openDlgOuput(Npc &player, Npc &npc) {
  return game.openDlgOuput(player,npc);
  }

void World::aiOutputSound(Npc &player, std::string_view msg) {
  wsound.aiOutput(player.position(),msg);
  }

bool World::isInDialog() const {
  return game.isInDialog();
  }

bool World::isTargeted(Npc& npc) {
  return wobj.isTargeted(npc);
  }

Npc *World::addNpc(std::string_view name, std::string_view at) {
  size_t id = script().findSymbolIndex(name);
  if(id==size_t(-1))
    return nullptr;
  return wobj.addNpc(id,at);
  }

Npc *World::addNpc(size_t npcInstance, std::string_view at) {
  return wobj.addNpc(npcInstance,at);
  }

Npc* World::addNpc(size_t npcInstance, const Tempest::Vec3& at) {
  return wobj.addNpc(npcInstance,at);
  }

void World::removeNpc(Npc& npc) {
  return wobj.removeNpc(npc);
  }

Item *World::addItem(size_t itemInstance, std::string_view at) {
  return wobj.addItem(itemInstance,at);
  }

Item* World::addItem(const zenkit::VItem& vob) {
  return wobj.addItem(vob);
  }

Item* World::addItem(size_t itemInstance, const Tempest::Vec3& pos) {
  return wobj.addItem(itemInstance, pos);
  }

Item* World::addItemDyn(size_t itemInstance, const Tempest::Matrix4x4& pos, size_t owner) {
  return wobj.addItemDyn(itemInstance, pos, owner);
  }

std::unique_ptr<Item> World::takeItem(Item &it) {
  return wobj.takeItem(it);
  }

void World::removeItem(Item& it) {
  wobj.removeItem(it);
  }

size_t World::hasItems(std::string_view tag, size_t itemCls) {
  return wobj.hasItems(tag,itemCls);
  }

Bullet& World::shootSpell(const Item &itm, const Npc &npc, const Npc *target) {
  Tempest::Vec3   dir     = {1.f,0.f,0.f};
  auto            pos     = npc.collosionCenter();
  const VisualFx* vfx     = script().spellVfx(itm.spellId());
  float           tgRange = vfx==nullptr ? 0 : vfx->emTrjTargetRange;

  if(target!=nullptr) {
    auto tgPos = target->collosionCenter();
    if(vfx!=nullptr && !vfx->emTrjOriginNode.empty()) {
      pos = npc.mapBone(vfx->emTrjOriginNode);
      }
    if(vfx!=nullptr && !vfx->emTrjTargetNode.empty()) {
      tgPos = target->mapBone(vfx->emTrjTargetNode);
      }
    dir = tgPos-pos;
    } else {
    float a = npc.rotationRad();
    dir.x = std::cos(a);
    dir.z = std::sin(a);
    pos  = npc.mapWeaponBone();
    }

  auto& b = wobj.shootBullet(itm, pos, dir, tgRange, DynamicWorld::spellSpeed);
  b.setTarget(target);
  return b;
  }

Bullet& World::shootBullet(const Item &itm, const Npc &npc, const Npc *target, const Interactive* inter) {
  Tempest::Vec3 dir = {1.f,0.f,0.f};
  auto          pos = npc.mapWeaponBone();

  if(target!=nullptr) {
    dir = target->collosionCenter() - pos;

    float lxz   = std::sqrt(dir.x*dir.x+0*0+dir.z*dir.z);
    float speed = DynamicWorld::bulletSpeed;
    float t     = lxz/speed;

    dir/=t;
    dir.y += 0.5f*DynamicWorld::gravity*t;
    } else
  if(inter!=nullptr) {
    auto  tgPos = inter->position();
    dir = tgPos-pos;

    float lxz   = std::sqrt(dir.x*dir.x+0*0+dir.z*dir.z);
    float speed = DynamicWorld::bulletSpeed;
    float t     = lxz/speed;

    dir/=t;
    dir.y += 0.5f*DynamicWorld::gravity*t;
    } else {
    float a = npc.rotationRad();
    dir.x = std::cos(a);
    dir.z = std::sin(a);
    }

  auto& b = wobj.shootBullet(itm, pos, dir, 0, DynamicWorld::bulletSpeed);
  b.setTarget(target);
  return b;
  }

void World::sendPassivePerc(Npc &self, Npc &other, int32_t perc) {
  wobj.sendPassivePerc(self,other,nullptr,nullptr,perc);
  }

void World::sendPassivePerc(Npc& self, Npc& other, Npc& victim, int32_t perc) {
  wobj.sendPassivePerc(self,other,&victim,nullptr,perc);
  }

void World::sendPassivePerc(Npc& self, Npc& other, Npc& victim, Item& item, int32_t perc) {
  wobj.sendPassivePerc(self,other,&victim,&item,perc);
  }

void World::sendPassivePerc(Npc &self, Npc &other, Item& item, int32_t perc) {
  wobj.sendPassivePerc(self,other,nullptr,&item,perc);
  }

void World::sendImmediatePerc(Npc& self, Npc& other, Npc& victim, int32_t perc) {
  wobj.sendImmediatePerc(self,other,victim,nullptr,perc);
  }

void World::sendImmediatePerc(Npc& self, Npc& other, Npc& victim, Item& item, int32_t perc) {
  wobj.sendImmediatePerc(self,other,victim,&item,perc);
  }

void World::addWeaponHitEffect(Npc& src, const Bullet* srcArrow, Npc& reciver) {
  auto p0 = src.centerPosition();
  auto p1 = reciver.centerPosition();

  Tempest::Matrix4x4 pos;
  pos.identity();
  pos.translate((p0+p1)*0.5f);

  const char* armor = "FL";
  if(auto a = reciver.currentArmor()) {
    auto m = ItemMaterial(a->handle().material);
    // NOTE: in vanilla only those sfx are defined for armor
    if(m==ItemMaterial::MAT_METAL || m==ItemMaterial::MAT_WOOD)
      armor = materialTag(m);
    }

  if(srcArrow!=nullptr && !srcArrow->isSpell()) {
    auto m = ItemMaterial(srcArrow->itemMaterial());
    addHitEffect(materialTag(m),armor,"IAM",pos);
    return;
    }

  if(auto w = src.inventory().activeWeapon()) {
    auto m = ItemMaterial(w->handle().material);
    addHitEffect(materialTag(m),armor,"IAM",pos);
    return;
    }

  if(src.isMonster())
    addHitEffect("JA",armor,"MAM",pos); else
    addHitEffect("FI",armor,"MAM",pos);
  }

void World::addLandHitEffect(ItemMaterial src, zenkit::MaterialGroup reciver, const Tempest::Matrix4x4& pos, float volumeMul) {
  // IHI - item hits item
  // IHL - Item hits Level
  addHitEffect(materialTag(src),materialTag(reciver),"IHL",pos,volumeMul);
  }

void World::addWeaponBlkEffect(ItemMaterial src, ItemMaterial reciver, const Tempest::Matrix4x4& pos) {
  // IAI - item attacks item
  addHitEffect(materialTag(src),materialTag(reciver),"IAI",pos);
  }

void World::addHitEffect(std::string_view src, std::string_view dst, std::string_view scheme, const Tempest::Matrix4x4& pos, float volumeMul) {
  Tempest::Vec3 pos3;
  pos.project(pos3);

  string_frm sound("CS_",scheme,'_',src,'_',dst);
  addSound(WorldSound::T_Regular, sound, pos3, 2500.f, false, volumeMul);

  string_frm buf("CPFX_",scheme,'_',src,'_',dst);
  if(Gothic::inst().loadParticleFx(buf,true)==nullptr) {
    if(dst=="ME")
      buf = string_frm("CPFX_",scheme,"_METAL");
    else if(dst=="WO")
      buf = string_frm("CPFX_",scheme,"_WOOD");
    else if(dst=="ST")
      buf = string_frm("CPFX_",scheme,"_STONE");
    else
      return;
    }
  if(Gothic::inst().loadParticleFx(buf,true)==nullptr)
    return;

  Effect e(addPfxView(buf), "");
  e.setObjMatrix(pos);
  e.setActive(true);
  runEffect(std::move(e));
  }

bool World::isInSfxRange(const Tempest::Vec3& pos) const {
  return wsound.isInListenerRange(pos,WorldSound::talkRange);
  }

bool World::canSeeSoundSource(const Tempest::Vec3& pos) const {
  return wsound.canSeeSource(pos);
  }

bool World::isInPfxRange(const Tempest::Vec3& p) const {
  return wview->isInPfxRange(p);
  }

Sound World::addDlgSound(const Tempest::Sound& snd, const Tempest::Vec3& pos, float range) {
  auto sfx = wsound.addDlgSound(snd,pos,range);
  sfx.play();
  return sfx;
  }

void World::addTrigger(AbstractTrigger* trigger) {
  wobj.addTrigger(trigger);
  }

void World::addInteractive(Interactive* inter) {
  wobj.addInteractive(inter);
  }

void World::addStartPoint(const Tempest::Vec3& pos, const Tempest::Vec3& dir, std::string_view name) {
  wmatrix->addStartPoint(pos,dir,name);
  }

void World::addFreePoint(const Tempest::Vec3& pos, const Tempest::Vec3& dir, std::string_view name) {
  wmatrix->addFreePoint(pos,dir,name);
  }

void World::addSound(const zenkit::VirtualObject& vob) {
  if(vob.type==zenkit::VirtualObjectType::zCVobSound || vob.type==zenkit::VirtualObjectType::zCVobSoundDaytime) {
    wsound.addSound(reinterpret_cast<const zenkit::VSound&>(vob));
    }
  else if(vob.type==zenkit::VirtualObjectType::oCZoneMusic) {
    wsound.addZone(reinterpret_cast<const zenkit::VZoneMusic&>(vob));
    }
  else if(vob.type==zenkit::VirtualObjectType::oCZoneMusicDefault) {
    wsound.setDefaultZone(reinterpret_cast<const zenkit::VZoneMusicDefault&>(vob));
    }
  }

void World::addSound(WorldSound::SoundType type, std::string_view s, const Tempest::Vec3& pos, float range,
                     bool freeSlot, float volumeMul) {
  if(type == WorldSound::T_3D) {
    addSoundHandle(type, s, pos, range, freeSlot, volumeMul);
    return;
    }

  if(range <= 0.f)
    range = 3500.f;

  if(!wsound.isInListenerRange(pos, range))
    return;
  if(freeSlot && !wsound.hasFreeSoundSlot(std::string(s)))
    return;

  Gothic::inst().emitWorldSound(type, s, pos, range, freeSlot, volumeMul);
  }

Sound World::addSound(WorldSound::SoundType type, const Tempest::Sound& s, const Tempest::Vec3& pos, float range,
                     bool freeSlot, std::string_view slot, float volumeMul, bool loop) {
  return wsound.addSound(type, s, pos, range, freeSlot, slot, volumeMul, loop);
  }

Sound World::addSoundHandle(WorldSound::SoundType type, std::string_view s, const Tempest::Vec3& pos, float range,
                            bool freeSlot, float volumeMul) {
  if(range <= 0.f)
    range = 3500.f;

  if(!wsound.isInListenerRange(pos, range))
    return Sound();
  if(freeSlot && !wsound.hasFreeSoundSlot(std::string(s)))
    return Sound();

  return Gothic::inst().emitWorldSound(type, s, pos, range, freeSlot, volumeMul, this);
  }

void World::invalidateVobIndex() {
  wobj.invalidateVobIndex();
  }

const zenkit::IFocus& World::searchPolicy(const Npc& pl, TargetCollect& collAlgo, TargetType& collType, WorldObjects::SearchFlg& opt) const {
  opt      = WorldObjects::NoFlg;
  collAlgo = TARGET_COLLECT_FOCUS;
  collType = TARGET_TYPE_ALL;

  switch(pl.weaponState()) {
    case WeaponState::Fist:
    case WeaponState::W1H:
    case WeaponState::W2H:
      opt = WorldObjects::NoDeath;
      return game.script()->focusMelee();
    case WeaponState::Bow:
    case WeaponState::CBow:
      opt = WorldObjects::SearchFlg(WorldObjects::NoDeath | WorldObjects::NoUnconscious);
      return game.script()->focusRange();
    case WeaponState::Mage:{
      if(auto weapon = pl.inventory().activeWeapon()) {
        int32_t id  = weapon->spellId();
        auto&   spl = script().spellDesc(id);
        collAlgo = TargetCollect(spl.target_collect_algo);
        collType = TargetType(spl.target_collect_type);
        }
      opt = WorldObjects::SearchFlg(WorldObjects::NoDeath | WorldObjects::NoUnconscious);
      return game.script()->focusMage();
      }
    case WeaponState::NoWeapon:
      return game.script()->focusNorm();
    }
  return game.script()->focusNorm();
  }

void World::triggerOnStart(bool firstTime) {
  wobj.triggerOnStart(firstTime);
  }

const WayPoint *World::findPoint(std::string_view name, bool inexact) const {
  return wmatrix->findPoint(name,inexact);
  }

const WayPoint* World::findWayPoint(std::string_view name) const {
  return wmatrix->findWayPoint(name);
  }

const WayPoint* World::findWayPoint(const Tempest::Vec3& pos) const {
  return wmatrix->findWayPoint(pos,[](const WayPoint&){ return true; });
  }

const WayPoint* World::findWayPoint(const Tempest::Vec3& pos, const std::function<bool(const WayPoint&)>& f) const {
  return wmatrix->findWayPoint(pos,f);
  }

const WayPoint* World::findWayPoint(const Tempest::Vec3& pos, std::string_view name) const {
  return wmatrix->findWayPoint(pos,[name](const WayPoint& wp) -> bool {
    if(wp.isLocked())
      return false;
    if(!wp.checkName(name,false))
      return false;
    return true;
    });
  }

const WayPoint* World::findFreePoint(const Npc &npc, std::string_view name) const {
  if(auto p = npc.currentWayPoint()){
    if(p->isFreePoint() && p->checkName(name)) {
      return p;
      }
    }

  const auto pos = npc.centerPosition();
  return wmatrix->findFreePoint(pos,name,[&npc](const WayPoint& wp) -> bool {
    if(wp.isLocked())
      return false;
    if(!npc.canRayHitPoint(Tempest::Vec3(wp.pos.x,wp.pos.y+10,wp.pos.z)))
      return false;
    return true;
    });
  }

const WayPoint* World::findFreePoint(const Tempest::Vec3& pos, std::string_view name) const {
  return wmatrix->findFreePoint(pos,name,[](const WayPoint& wp) -> bool {
    if(wp.isLocked())
      return false;
    return true;
    });
  }

const WayPoint* World::findNextFreePoint(const Npc &npc, std::string_view name) const {
  auto pos = npc.centerPosition();
  auto cur = npc.currentWayPoint();
  if(cur!=nullptr && !cur->checkName(name)) {
    cur = nullptr;
    }
  auto filter = [&](const WayPoint& wp) {
    if(wp.isLocked() || &wp==cur)
      return false;
    if(!npc.canRayHitPoint(Tempest::Vec3(wp.pos.x,wp.pos.y+10,wp.pos.z)))
      return false;
    return true;
    };
  auto wp  = wmatrix->findFreePoint(pos, name, filter);
  return wp;
  }

const WayPoint* World::findNextWayPoint(const Npc &npc) const {
  auto pos     = npc.centerPosition();
  auto nearest = npc.currentWayPoint();
  if(nearest==nullptr || nearest->isFreePoint()) {
    nearest = findWayPoint(pos);
    }
  auto filter  = [&](const WayPoint& wp) {
    if(!npc.canRayHitPoint(Tempest::Vec3(wp.pos.x,wp.pos.y+10,wp.pos.z)))
      return false;
    return nearest != &wp;
    };
  return nearest ? findWayPoint(pos, filter) : nullptr;
  }

const WayPoint *World::findNextPoint(const WayPoint &pos) const {
  return wmatrix->findNextPoint(pos.position());
  }

const WayPoint& World::startPoint() const {
  return wmatrix->startPoint();
  }

const WayPoint& World::deadPoint() const {
  return wmatrix->deadPoint();
  }

void World::detectNpcNear(std::function<void (Npc &)> f) {
  wobj.detectNpcNear(f);
  }

void World::detectNpc(const Tempest::Vec3& p, const float r, const std::function<void(Npc&)>& f) {
  wobj.detectNpc(p.x,p.y,p.z,r,f);
  }

void World::detectItem(const Tempest::Vec3& p, const float r, const std::function<void(Item&)>& f) {
  wobj.detectItem(p.x,p.y,p.z,r,f);
  }

#ifdef __3DS__
void World::detectInteractive(const Tempest::Vec3& p, const float r, const std::function<void(Interactive&)>& f) {
  wobj.detectInteractive(p.x,p.y,p.z,r,f);
  }
#endif

#ifdef __3DS__
extern "C" uint32_t gWmFindVisited;
extern "C" uint32_t gWmFindFilter;
extern "C" uint32_t gWmWayExpanded;
extern "C" uint32_t gWmWayPushed;
extern "C" uint32_t gWmWayPathLen;
#endif
WayPath World::wayTo(const Npc &npc, const WayPoint &end) const {
  const auto npcPos = npc.centerPosition();
#ifdef __3DS__
  const double dbgT0 = g3::sys::timeMs();
#endif

  auto begin = npc.currentWayPoint();
  if(begin==&end && MoveAlgo::isClose(npc,end)) {
    return WayPath();
    }
  if(begin==&end && !end.isConnected() && npc.canRayHitPoint(end.position()+Tempest::Vec3(0,10,0))) {
    WayPath ret;
    ret.add(end);
    return ret;
    }
  if(begin && begin->isConnected() && MoveAlgo::isClose(npc,*begin)) {
    return wmatrix->wayTo(&begin,1,npcPos,end);
    }
#ifdef __3DS__
  auto near = wmatrix->findWayPoint(npcPos, [&npc](const WayPoint &wp) {
    if(!npc.canRayHitPoint(wp.pos))
      return false;
    return true;
    }, float(npc.handlePtr()->senses_range));
#else
  auto near = wmatrix->findWayPoint(npcPos, [&npc](const WayPoint &wp) {
    if(!npc.canRayHitPoint(wp.pos))
      return false;
    return true;
    });
#endif
#ifdef __3DS__
  const double dbgT1 = g3::sys::timeMs();
  const uint32_t dbgVisited = gWmFindVisited, dbgFilter = gWmFindFilter;
#endif

  if(near==nullptr) {
    // fallback to any closest point
    near = wmatrix->findWayPoint(npcPos, [](const WayPoint &wp) { return true; });
    }

  if(near==nullptr)
    return WayPath();
  if(near==&end && MoveAlgo::isClose(npc,*near))
    return WayPath();

  std::vector<const WayPoint*> wpoint;
  wpoint.push_back(near);
  for(auto& i:near->connections()) {
    auto p = i.point->position();
    if(npc.canRayHitPoint(Tempest::Vec3(p.x,p.y+10,p.z)))
      wpoint.push_back(i.point);
    }
#ifdef __3DS__
  const double dbgT1b = g3::sys::timeMs();
#endif

  auto path = wmatrix->wayTo(wpoint.data(),wpoint.size(),npcPos,end);
#ifdef __3DS__
  const double dbgT2 = g3::sys::timeMs();
  if(dbgT2-dbgT0>=5.0) {
    PortEngine::ogDiag("runtime.wayto id=%d total=%.1f find=%.1f conn=%.1f astar=%.1f vis=%u flt=%u begin=%u exp=%u push=%u plen=%u path=%d end=%.0f,%.0f,%.0f",
                       int(npc.handlePtr()->id), dbgT2-dbgT0, dbgT1-dbgT0, dbgT1b-dbgT1, dbgT2-dbgT1b,
                       unsigned(dbgVisited), unsigned(dbgFilter), unsigned(wpoint.size()),
                       unsigned(gWmWayExpanded), unsigned(gWmWayPushed), unsigned(gWmWayPathLen),
                       int(path.last()!=nullptr), end.position().x, end.position().y, end.position().z);
    }
#endif
  return path;
  }

GameScript& World::script() const {
  return *game.script();
  }

const VersionInfo& World::version() const {
  return game.version();
  }

void World::assignRoomToGuild(std::string_view r, int32_t guildId) {
  auto room = std::string(r);
  for(auto& i:room)
    i = char(std::toupper(i));

  if(auto rx=portalAt(room)){
    rx->guild=guildId;
    return;
    }

  Tempest::Log::d("room not found: ",room);
  }

int32_t World::guildOfRoom(const Tempest::Vec3& pos) {
  std::string_view tg = roomAt(pos);
  if(auto room=portalAt(tg)) {
    if(room->guild==GIL_PUBLIC) //FIXME: proper portal implementation
      return room->guild;
    }
  return GIL_NONE;
  }

int32_t World::guildOfRoom(std::string_view portalName) {
  size_t b = portalName.find(':');
  if(b==std::string::npos)
    return -1;
  b++;

  size_t e=portalName.find('_');
  if(e==std::string::npos || b>e)
    return -1;

  auto name = portalName.substr(b,e-b);

  for(size_t i=0;i<bsp.sectors.size();++i) {
    auto& s = bsp.sectors[i].name;
    if(s==name)
      return bsp.sectorsData[i].guild;
    }
  return GIL_NONE;
  }
