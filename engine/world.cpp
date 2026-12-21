#include "world.h"

#include "clouds.h"
#include "lamps.h"
#include "triggers.h"

#include "readahead.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __3DS__
#include <3ds.h>
#include "og_diag.h"
#endif

namespace g3 {

// Graphics+: how many waves of the wind go by a plant in a second (G2).
static const float kWindWavesPerSecond = 0.35f;

void World::setReadAhead(ReadAhead* ahead) {
	_ahead = ahead;
	_loader.setReadAhead(ahead);
}

bool World::open(Pak* pak, const char* name) {
	char path[96];
	snprintf(path, sizeof(path), "world/%s", name);
	if (!open(pak, hashName(path))) {
		logf("world: '%s' not found in pak (or baked by another version)", path);
		return false;
	}
	return true;
}

bool World::open(Pak* pak, u32 entryHash) {
	close();
	const PakEntry* e = pak->find(entryHash);
	if (!e || e->type != ASSET_WORLD || e->size < sizeof(WorldHeader)) return false;
	u8* blob = static_cast<u8*>(pak->readAlloc(*e));
	if (!blob) return false;

	memcpy(&_hdr, blob, sizeof(_hdr));
	const u64 matBytes = u64(_hdr.materialCount) * sizeof(WorldMaterial);
	const u64 texBytes = u64(_hdr.textureCount) * sizeof(u32);
	const u64 portalBytes = u64(_hdr.portalCount) * sizeof(WorldPortal);
	const u64 ladderBytes = u64(_hdr.ladderCount) * sizeof(WorldLadder);
	const u64 chunkBytes = u64(_hdr.chunkCount) * sizeof(ChunkInfo);
	const u64 tierBytes = (_hdr.flags & WORLDF_TIERS) ? u64(_hdr.chunkCount) : 0u;
	bool ok = _hdr.magic == WORLD_MAGIC && _hdr.version == WORLD_VERSION &&
	          u64(e->size) == sizeof(WorldHeader) + matBytes + texBytes + portalBytes + ladderBytes + chunkBytes + tierBytes;
	if (ok) {
		_materials = static_cast<WorldMaterial*>(malloc(size_t(matBytes) + 1));
		_matFlags = static_cast<u16*>(malloc(size_t(_hdr.materialCount) * sizeof(u16) + 1));
		_textures = static_cast<u32*>(malloc(size_t(texBytes) + 1));
		_portals = static_cast<WorldPortal*>(malloc(size_t(portalBytes) + 1));
		_ladders = static_cast<WorldLadder*>(malloc(size_t(ladderBytes) + 1));
		_chunks = static_cast<ChunkInfo*>(malloc(size_t(chunkBytes) + 1));
		_loaded = static_cast<Loaded*>(calloc(size_t(_hdr.chunkCount) + 1, sizeof(Loaded)));
		_tex = static_cast<TexSlot*>(calloc(size_t(_hdr.textureCount) + 1, sizeof(TexSlot)));
		_resident = static_cast<u32*>(malloc((size_t(_hdr.chunkCount) + 1) * sizeof(u32)));
		_order = static_cast<u32*>(malloc((size_t(_hdr.chunkCount) + 1) * sizeof(u32)));
		_orderKey = static_cast<float*>(malloc((size_t(_hdr.chunkCount) + 1) * sizeof(float)));
		_tier = tierBytes ? static_cast<u8*>(malloc(size_t(tierBytes))) : nullptr;
		ok = _materials && _matFlags && _textures && _portals && _ladders && _chunks && _loaded && _tex && _resident && _order &&
		     _orderKey && (_tier || !tierBytes);
	}
	if (ok) {
		const u8* p = blob + sizeof(WorldHeader);
		memcpy(_materials, p, size_t(matBytes));
		for (u32 i = 0; i < _hdr.materialCount; ++i) _matFlags[i] = _materials[i].flags;
		p += matBytes;
		memcpy(_textures, p, size_t(texBytes));
		p += texBytes;
		memcpy(_portals, p, size_t(portalBytes));
		p += portalBytes;
		memcpy(_ladders, p, size_t(ladderBytes));
		p += ladderBytes;
		memcpy(_chunks, p, size_t(chunkBytes));
		p += chunkBytes;
		if (_tier) {
			memcpy(_tier, p, size_t(tierBytes));
			for (u32 i = 0; i < _hdr.chunkCount; ++i)
				if (_tier[i] >= DETAIL_COUNT) _tier[i] = u8(DETAIL_COUNT - 1);
		}
		// Every material must stay inside the texture table with all its frames.
		for (u32 i = 0; ok && i < _hdr.materialCount; ++i)
			ok = _materials[i].frameCount >= 1 && u32(_materials[i].texture) + _materials[i].frameCount <= _hdr.textureCount;
	}
	free(blob);
	if (!ok) {
		_hdr = {};
		close();
		return false;
	}
	_pak = pak;
	_entryHash = entryHash;
	_stats = {};
	_stats.chunksTotal = _hdr.chunkCount;
	_frame = 0;
	_textureRetryAt = 0;
	_chunksInFlight = _inFlightBytes = 0;
	_candValid = false;
	_candCount = 0;
	_headStrength = 0.0f;
	_anchorFrame = 0xFFFFFFFFu;
	_lastRejected = 0xFFFFFFFFu;
	loadLadderInfo();
	buildGrid();
	loadSun();
	// Failing to start the loader is not fatal: update() then loads on the spot.
	if (_cfg.background) _loader.start(pak->path(), _materials, _hdr.materialCount, _cfg.worker);
	return true;
}

void World::close() {
	_loader.stop(); // before the tables it reads go away
	freeFar();
	_farTried = false;
	freeVis();
	_visTried = false;
	if (_loaded) {
		for (u32 i = 0; i < _hdr.chunkCount; ++i)
			if (_loaded[i].mesh) unloadChunk(i);
	}
	for (u32 i = 0; i < 48; ++i) {
		if (_solid[i]) gfx::textureDestroy(_solid[i]);
		_solid[i] = nullptr;
		_solidColour[i] = 0;
	}
	_solidNext = 0;
	free(_materials);
	free(_matFlags);
	free(_textures);
	free(_portals);
	free(_ladders);
	free(_ladderInfo);
	free(_chunks);
	free(_loaded);
	if (_tex)
		for (u32 i = 0; i < _hdr.textureCount; ++i) freeCloud(_tex[i]);
	free(_tex);
	free(_cloudBuf);
	_cloudBuf = nullptr;
	_cloudBufSize = 0;
	_cloudsLive = false;
	free(_resident);
	free(_order);
	free(_orderKey);
	free(_tier);
	free(_sun);
	_sun = nullptr;
	_sunHdr = {};
	freeGrid();
	_materials = nullptr;
	_matFlags = nullptr;
	_textures = nullptr;
	_portals = nullptr;
	_ladders = nullptr;
	_ladderInfo = nullptr;
	_chunks = nullptr;
	_loaded = nullptr;
	_tex = nullptr;
	_resident = nullptr;
	_order = nullptr;
	_orderKey = nullptr;
	_tier = nullptr;
	_pak = nullptr;
	_entryHash = 0;
	_visible = 0;
	_texturesWaiting = 0;
	_hdr = {};
	_stats = {}; // counters describe the world that was open
}

static float aabbDistance(const float mn[3], const float mx[3], Vec3 c) {
	const float dx = max(max(mn[0] - c.x, c.x - mx[0]), 0.0f);
	const float dy = max(max(mn[1] - c.y, c.y - mx[1]), 0.0f);
	const float dz = max(max(mn[2] - c.z, c.z - mx[2]), 0.0f);
	return sqrtf(dx * dx + dy * dy + dz * dz);
}

static float aabbDistanceSq(const float mn[3], const float mx[3], Vec3 c) {
	const float dx = max(max(mn[0] - c.x, c.x - mx[0]), 0.0f);
	const float dy = max(max(mn[1] - c.y, c.y - mx[1]), 0.0f);
	const float dz = max(max(mn[2] - c.z, c.z - mx[2]), 0.0f);
	return dx * dx + dy * dy + dz * dz;
}

bool World::pointShown(Vec3 p, Vec3 eye, int& chunk, bool wasOn) const {
	if (chunk == -2) {
		chunk = -1;
		for (u32 i = 0; i < _hdr.chunkCount && chunk < 0; ++i) {
			const ChunkInfo& c = _chunks[i];
			if (p.x >= c.bbMin[0] - 50.0f && p.x <= c.bbMax[0] + 50.0f && p.y >= c.bbMin[1] - 50.0f && p.y <= c.bbMax[1] + 50.0f &&
			    p.z >= c.bbMin[2] - 50.0f && p.z <= c.bbMax[2] + 50.0f)
				chunk = int(i);
		}
	}
	if (chunk >= 0 && (u32(chunk) >= _hdr.chunkCount || !_loaded[chunk].mesh)) return false;
	const float dx = p.x - eye.x, dy = p.y - eye.y, dz = p.z - eye.z;
	const float reach = min(_cfg.drawDistance, _cfg.detailDistance[DETAIL_SMALL] * _cfg.detailScale) * (wasOn ? _cfg.detailHysteresis : 1.0f);
	return dx * dx + dy * dy + dz * dz <= reach * reach;
}

bool World::chunkLoadedAt(Vec3 p, int& chunk) const {
	if (chunk == -2) {
		chunk = -1;
		for (u32 i = 0; i < _hdr.chunkCount && chunk < 0; ++i) {
			const ChunkInfo& c = _chunks[i];
			if (p.x >= c.bbMin[0] - 50.0f && p.x <= c.bbMax[0] + 50.0f && p.y >= c.bbMin[1] - 50.0f && p.y <= c.bbMax[1] + 50.0f &&
			    p.z >= c.bbMin[2] - 50.0f && p.z <= c.bbMax[2] + 50.0f)
				chunk = int(i);
		}
	}
	// (In no chunk: a lamp in the air, or the world's chunks lie elsewhere - it shines.)
	return chunk < 0 || (u32(chunk) < _hdr.chunkCount && _loaded[chunk].mesh != nullptr);
}

float World::distanceTo(u32 index, Vec3 c) const { return aabbDistance(_chunks[index].bbMin, _chunks[index].bbMax, c); }

void World::setWaiting(TexSlot& s, bool waiting) {
	if (s.waiting == waiting) return;
	s.waiting = waiting;
	if (waiting)
		++_texturesWaiting;
	else
		--_texturesWaiting;
}

bool World::textureJob(u32 texture, LoadJob& job) const {
	const PakEntry* e = _pak->find(_textures[texture]);
	if (!e) return false;
	job = LoadJob {};
	job.kind = LOAD_TEXTURE;
	job.index = texture;
	job.entry = *e;
	return true;
}

bool World::chunkJob(u32 index, LoadJob& job) const {
	const PakEntry* e = _pak->find(_chunks[index].entryHash);
	if (!e) return false;
	job = LoadJob {};
	job.kind = LOAD_CHUNK;
	job.index = index;
	job.entry = *e;
	job.info = _chunks[index];
	job.noCollision = _cfg.skipCollision;
	return true;
}

// Takes a texture the loader has read and checked. Bad data is remembered
// and never retried. Running out of memory is not: the texture stays
// `waiting` and update() tries again later.
void World::finishTexture(LoadResult& r) {
	TexSlot& s = _tex[r.index];
	s.requested = false;
	if (s.refs == 0 || s.tex || s.failed) {
		r.discard(); // nobody wants it any more
		return;
	}
	if (r.status == LOAD_BAD_DATA) {
		s.failed = true; // do not hit the SD card again every frame
		++_stats.loadFailures;
		setWaiting(s, false);
	} else if (r.status == LOAD_OK) {
		TexHeader h;
		memcpy(&h, r.blob, sizeof(h));
		s.tex = gfx::textureCreate(h, r.blob + sizeof(TexHeader));
		if (s.tex && h.format == TEX_L4 && _cfg.clouds) cloudSource(s, r.blob, r.size);
		if (s.tex) {
			s.bytes = h.dataSize;
			_stats.residentBytes += s.bytes;
			_stats.peakResidentBytes = max(_stats.peakResidentBytes, _stats.residentBytes);
			++_stats.texturesLoaded;
			setWaiting(s, false);
		}
	}
	if (!s.tex && !s.failed) {
		setWaiting(s, true);
		_textureRetryAt = _frame + 30;
	}
	r.discard();
}

void World::loadTextureNow(u32 texture) {
	TexSlot& s = _tex[texture];
	if (s.tex || s.failed) return;
	LoadJob job;
	LoadResult r {};
	r.kind = LOAD_TEXTURE;
	r.index = texture;
	r.status = LOAD_BAD_DATA;
	if (textureJob(texture, job)) StreamLoader::process(*_pak, job, _materials, _hdr.materialCount, r);
	finishTexture(r);
}

void World::acquireTexture(u32 texture) {
	TexSlot& s = _tex[texture];
	++s.refs;
	if (s.tex || s.failed) return;
	if (_loader.running() && !_immediate)
		setWaiting(s, true); // update() sends for it
	else
		loadTextureNow(texture);
}

void World::releaseTexture(u32 texture) {
	TexSlot& s = _tex[texture];
	if (s.refs == 0 || --s.refs != 0) return;
	freeCloud(s);
	if (s.tex) {
		gfx::textureDestroy(s.tex);
		_stats.residentBytes -= s.bytes;
		--_stats.texturesLoaded;
	}
	setWaiting(s, false);
	s.tex = nullptr;
	s.bytes = 0;
}

void World::acquireMaterial(u32 material) {
	const WorldMaterial& m = _materials[material];
	for (u32 f = 0; f < m.frameCount; ++f) acquireTexture(u32(m.texture) + f);
}

void World::releaseMaterial(u32 material) {
	const WorldMaterial& m = _materials[material];
	for (u32 f = 0; f < m.frameCount; ++f) releaseTexture(u32(m.texture) + f);
}

// Turns a chunk the loader has read, checked and built colliders for into a
// resident chunk: the only steps left are the ones that need the GPU.
LoadStatus World::finishChunk(LoadResult& r) {
	const u32 index = r.index;
	if (r.status != LOAD_OK) {
		const LoadStatus status = r.status;
		r.discard();
		return status;
	}
	ChunkHeader h;
	memcpy(&h, r.blob, sizeof(h));
	const ChunkBatch* batches = reinterpret_cast<const ChunkBatch*>(r.blob + sizeof(ChunkHeader));
	const WorldVertex* verts = reinterpret_cast<const WorldVertex*>(batches + h.batchCount);
	const u16* indices = reinterpret_cast<const u16*>(verts + h.vertexCount);

	Loaded l {};
	u32 clusterCount = 1;
	for (u32 b = 0; b < h.batchCount; ++b) clusterCount = max<u32>(clusterCount, u32(batches[b].cluster) + 1);
	l.batches = static_cast<Batch*>(malloc(size_t(h.batchCount) * sizeof(Batch) + 1));
	l.clusters = static_cast<Cluster*>(malloc(size_t(clusterCount) * sizeof(Cluster)));
	l.mesh = l.batches && l.clusters ? gfx::meshCreate(verts, h.vertexCount, indices, h.indexCount) : nullptr;
	if (!l.mesh) {
#ifdef __3DS__
		static int dbg = 0;
		if (dbg++ < 8)
			PortEngine::ogDiag("runtime.legacy finish fail idx=%u batches=%d clusters=%d mesh=%d v=%u i=%u b=%u lin=%u",
			                   unsigned(index), l.batches != nullptr ? 1 : 0, l.clusters != nullptr ? 1 : 0,
			                   l.mesh != nullptr ? 1 : 0, unsigned(h.vertexCount), unsigned(h.indexCount),
			                   unsigned(h.batchCount), unsigned(linearSpaceFree()));
#endif
		free(l.batches);
		free(l.clusters);
		r.discard();
		return LOAD_NO_MEMORY;
	}
	for (u32 c = 0; c < clusterCount; ++c) {
		l.clusters[c].lod = false;
		l.clusters[c].lodMix = 0;
		l.clusters[c].mixFrame = 0;
		for (int a = 0; a < 3; ++a) {
			l.clusters[c].bbMin[a] = 1e30f;
			l.clusters[c].bbMax[a] = -1e30f; // (a number nobody uses stays inside out: never in view)
		}
	}
	for (u32 b = 0; b < h.batchCount; ++b) {
		const ChunkBatch& src = batches[b];
		Batch& dst = l.batches[b];
		dst.material = src.material;
		dst.detail = (src.detail & 3) < DETAIL_COUNT ? u8(src.detail & 3) : u8(DETAIL_COUNT - 1);
		dst.layer = u8((src.detail >> 2) & 3);
		dst.band = dst.detail == DETAIL_SMALL ? batchSizeBand(src.detail) : u8(0);
		dst.cluster = src.cluster;
		dst.lodMode = batchLod(src.detail);
		l.hasLod = l.hasLod || dst.lodMode == BATCH_LOD_FAR_ONLY;
		dst.shown = 0;
		dst.firstIndex = src.firstIndex;
		dst.indexCount = src.indexCount;
		Cluster& cluster = l.clusters[src.cluster];
		for (int a = 0; a < 3; ++a) {
			dst.bbMin[a] = h.origin[a] + float(src.bbMin[a]) * h.posScale;
			dst.bbMax[a] = h.origin[a] + float(src.bbMax[a]) * h.posScale;
			if (!src.indexCount) continue;
			cluster.bbMin[a] = min(cluster.bbMin[a], dst.bbMin[a]);
			cluster.bbMax[a] = max(cluster.bbMax[a], dst.bbMax[a]);
		}
		l.hasBlended = l.hasBlended || (_materials[src.material].flags & MATF_TRANSLUCENT) != 0;
	}
	l.batchCount = h.batchCount;
	l.clusterCount = u16(clusterCount);
	l.triangles = h.indexCount / 3;
	memcpy(l.origin, h.origin, sizeof(l.origin));
	l.posScale = h.posScale;
	l.uvScale = h.uvScale;
	l.bytes = h.vertexCount * u32(sizeof(WorldVertex)) + h.indexCount * u32(sizeof(u16));
#ifndef G3DS_OPENGOTHIC_RUNTIME
	l.collider = r.collider; // ownership moves to the chunk
	l.water = r.water;
	r.collider = ChunkCollider {};
	r.water = ChunkCollider {};
#endif
	l.slot = _stats.chunksLoaded;
	_resident[l.slot] = index;
	_loaded[index] = l;
	_stats.residentBytes += l.bytes;
#ifndef G3DS_OPENGOTHIC_RUNTIME
	_stats.collisionBytes += l.collider.bytes() + l.water.bytes();
#endif
	++_stats.chunksLoaded;
	if (chunkTier(index)) {
		++_stats.loadedDetail;
		_stats.detailBytes += l.bytes;
	}
	if (_lastRejected == index) _lastRejected = 0xFFFFFFFFu;
	for (u32 b = 0; b < l.batchCount; ++b) acquireMaterial(l.batches[b].material);
	_stats.peakResidentBytes = max(_stats.peakResidentBytes, _stats.residentBytes);
	r.discard(); // the blob: its contents now live in the mesh
	return LOAD_OK;
}

LoadStatus World::loadChunkNow(u32 index) {
	LoadJob job;
	LoadResult r {};
	r.kind = LOAD_CHUNK;
	r.index = index;
	r.status = LOAD_BAD_DATA;
	if (chunkJob(index, job)) StreamLoader::process(*_pak, job, _materials, _hdr.materialCount, r);
	return finishChunk(r);
}

// The sun table (WorldHeader::sunEntry): small, kept while the world is open. A table that does not fit the world is
// ignored (the world is drawn without the sun's shadow).
void World::loadSun() {
	if (!_hdr.sunEntry || indoor()) return;
	const PakEntry* e = _pak->find(_hdr.sunEntry);
	if (!e || e->size < sizeof(SunHeader)) return;
	u8* blob = static_cast<u8*>(_pak->readAlloc(*e));
	if (!blob) return;
	SunHeader h;
	memcpy(&h, blob, sizeof(h));
	bool ok = h.magic == SUN_MAGIC && h.version == SUN_VERSION && h.chunkCount == _hdr.chunkCount && e->size == sunBlobSize(h);
	if (ok) {
		_sun = static_cast<SunChunk*>(malloc(size_t(h.chunkCount) * sizeof(SunChunk) + 1));
		ok = _sun != nullptr;
	}
	if (ok) {
		memcpy(_sun, blob + sizeof(SunHeader), size_t(h.chunkCount) * sizeof(SunChunk));
		for (u32 i = 0; i < h.chunkCount; ++i)
			if (_sun[i].texture != SUN_NONE && _sun[i].texture >= _hdr.textureCount) _sun[i].texture = SUN_NONE;
		_sunHdr = h;
	} else {
		free(_sun);
		_sun = nullptr;
	}
	free(blob);
}

// The chunk's sun mask if it is wanted and there (asked for the first time here: the menu may switch it on later).
gfx::Texture* World::sunMaskFor(Loaded& l, u32 index) {
	if (!_sun || !_cfg.sunMasks || _sun[index].texture == SUN_NONE) return nullptr;
	if (!l.sunHeld) {
		l.sunHeld = true;
		acquireTexture(_sun[index].texture);
	}
	return _tex[_sun[index].texture].tex;
}

// ---- fix186: the clouds' shadows, written into the sun's masks ----

void World::cloudSource(TexSlot& s, const u8* blob, u32 size) {
	if (s.cloud || size < sizeof(TexHeader)) return;
	TexHeader h;
	memcpy(&h, blob, sizeof(h));
	const u32 bytes = u32(h.width) * h.height / 2u;
	if (h.format != TEX_L4 || h.mipCount < 1 || size < sizeof(TexHeader) + bytes) return;
	CloudSlot* c = static_cast<CloudSlot*>(calloc(1, sizeof(CloudSlot)));
	u8* src = static_cast<u8*>(malloc(bytes));
	if (!c || !src) {
		free(c);
		free(src);
		return;
	}
	memcpy(src, blob + sizeof(TexHeader), bytes);
	c->src = src;
	c->w = h.width;
	c->h = h.height;
	s.cloud = c;
}

void World::freeCloud(TexSlot& s) {
	if (!s.cloud) return;
	free(s.cloud->src);
	free(s.cloud);
	s.cloud = nullptr;
}

// The mask as the GPU takes it: texel = 255 * (1 - sun * (1 - baked / 15)) * (1 - dark * (1 - field)), drawn with strength 1.
// `restore`: as baked (texel = baked * 17), for the ordinary way (setSunShadow's strength).
void World::writeCloud(TexSlot& s, float sun, float dark, bool restore) {
	CloudSlot& c = *s.cloud;
	const u32 w = c.w, h = c.h, n = w * h;
	if (!s.tex || !w || !h) return;
	if (_cloudBufSize < n) {
		u8* b = static_cast<u8*>(realloc(_cloudBuf, n));
		if (!b) return;
		_cloudBuf = b;
		_cloudBufSize = n;
	}
	float lut[16];
	for (int m = 0; m < 16; ++m) lut[m] = restore ? float(m * 17) : 255.0f * (1.0f - sun * (1.0f - float(m) * (1.0f / 15.0f)));
	const bool field = !restore && _clouds && dark > 0.003f;
	// The field at the corners of the 8 x 8 tiles (the clouds are tens of metres across: between them it is drawn straight).
	const u32 gw = w / 8u + 1u, gh = h / 8u + 1u;
	static float corner[33 * 33];
	if (field && gw <= 33 && gh <= 33) {
		for (u32 j = 0; j < gh; ++j)
			for (u32 i = 0; i < gw; ++i) {
				const float x = c.x0 + float(i * 8u) / float(w) / c.scaleX, z = c.z0 + float(j * 8u) / float(h) / c.scaleZ;
				corner[j * gw + i] = 1.0f - dark * (1.0f - _clouds->light(x, z));
			}
	}
	const bool useField = field && gw <= 33 && gh <= 33;
	// In the order the texels lie in memory (g3ds/tex.h texL4Nibble): 8 x 8 tiles from the bottom row of the image up, each
	// in Morton order (x bit, row bit, ...) with its rows from the bottom too. In fixed point: the light 0..256, the texel 0..255.
	static u8 tileX[64], tileRow[64];
	static bool tileReady = false;
	if (!tileReady) {
		for (u32 at = 0; at < 64; ++at) {
			tileX[at] = u8((at & 1u) | ((at >> 1) & 2u) | ((at >> 2) & 4u));
			tileRow[at] = u8(((at >> 1) & 1u) | ((at >> 2) & 2u) | ((at >> 3) & 4u)); // (counted from the tile's bottom)
		}
		tileReady = true;
	}
	u32 level[16];
	for (int m = 0; m < 16; ++m) level[m] = u32(lut[m] <= 0.0f ? 0.0f : lut[m] >= 255.0f ? 255.0f : lut[m] + 0.5f);
	u32 kk[8][8]; // the light of the tile's texels, by image row and column within it (256 = all)
	u32 pos = 0;
	const u32 tilesX = w / 8u, tilesY = h / 8u;
	for (u32 sty = 0; sty < tilesY; ++sty) {
		const u32 j = tilesY - 1u - sty; // (the tile's row in the image)
		for (u32 i = 0; i < tilesX; ++i) {
			if (useField) {
				const float a = corner[j * gw + i], b = corner[j * gw + i + 1], cc = corner[(j + 1) * gw + i], d = corner[(j + 1) * gw + i + 1];
				for (u32 y = 0; y < 8; ++y) {
					const float fy = (float(y) + 0.5f) * 0.125f;
					const float left = a + (cc - a) * fy, right = b + (d - b) * fy;
					for (u32 x = 0; x < 8; ++x) {
						const float k = left + (right - left) * ((float(x) + 0.5f) * 0.125f);
						kk[y][x] = u32(k <= 0.0f ? 0.0f : k >= 1.0f ? 256.0f : k * 256.0f + 0.5f);
					}
				}
			}
			const u8* src = c.src + (pos >> 1);
			u8* out = _cloudBuf + pos;
			if (useField) {
				for (u32 at = 0; at < 64; at += 2) {
					const u32 pair = src[at >> 1];
					out[at] = u8((level[pair & 15u] * kk[7u - tileRow[at]][tileX[at]]) >> 8);
					out[at + 1] = u8((level[pair >> 4] * kk[7u - tileRow[at + 1]][tileX[at + 1]]) >> 8);
				}
			} else {
				for (u32 at = 0; at < 64; at += 2) {
					const u32 pair = src[at >> 1];
					out[at] = u8(level[pair & 15u]);
					out[at + 1] = u8(level[pair >> 4]);
				}
			}
			pos += 64;
		}
	}
	gfx::textureUpdateMask(s.tex, _cloudBuf);
	c.ready = !restore;
	c.written = _cloudTick;
	c.sun = sun;
	c.dark = field ? dark : 0.0f;
	++_cloudWrites;
}

void World::updateClouds(const Clouds& clouds, float sunDark) {
	++_cloudTick;
	_clouds = &clouds;
	const bool want = _cfg.clouds && _cfg.sunMasks && _sun && _tex && !indoor();
	if (!want) {
		// Off (or no masks): what was written goes back as baked, and the copies go.
		_cloudsLive = false;
		if (_tex)
			for (u32 i = 0; i < _hdr.textureCount; ++i) {
				TexSlot& s = _tex[i];
				if (!s.cloud) continue;
				if (s.cloud->ready) writeCloud(s, 1.0f, 0.0f, true);
				freeCloud(s);
			}
		return;
	}
	const float dark = clouds.dark();
	// Nothing to draw (night, overcast, rain, and the sun's shadow gone too): the masks are left as they are and the
	// chunks take setSunShadow's strength (about 0) - no texture is read for it.
	_cloudsLive = sunDark > 0.003f || dark > 0.003f;
	if (!_cloudsLive) return;
	// The masks of the resident chunks: where they lie; the copy of one that came before the clouds were on (one a frame);
	// and the ones most worth writing: never written first, then the longest ago.
	TexSlot* pick[3] = {nullptr, nullptr, nullptr};
	u32 pickAge[3] = {0, 0, 0};
	bool fetched = false;
	for (u32 r = 0; r < _stats.chunksLoaded; ++r) {
		const u32 index = _resident[r];
		const Loaded& l = _loaded[index];
		if (!l.sunHeld || _sun[index].texture == SUN_NONE) continue;
		TexSlot& s = _tex[_sun[index].texture];
		if (!s.tex) continue;
		if (!s.cloud) {
			if (fetched || !_pak) continue;
			fetched = true;
			if (const PakEntry* e = _pak->find(_textures[_sun[index].texture]))
				if (u8* blob = static_cast<u8*>(_pak->readAlloc(*e))) {
					cloudSource(s, blob, e->size);
					free(blob);
				}
			if (!s.cloud) continue;
		}
		CloudSlot& c = *s.cloud;
		if (!c.placed) {
			const SunChunk& sc = _sun[index];
			c.x0 = sc.x0;
			c.z0 = sc.z0;
			c.scaleX = sc.scaleX > 0.0f ? sc.scaleX : 1.0f;
			c.scaleZ = sc.scaleZ > 0.0f ? sc.scaleZ : 1.0f;
			c.placed = true;
		}
		if (c.written == _cloudTick) continue; // (another chunk of the same cell)
		// Up to date: no clouds then nor now, and the sun's strength as it was.
		if (c.ready && dark <= 0.003f && c.dark <= 0.003f && fabsf(c.sun - sunDark) < 0.01f) continue;
		const u32 age = c.ready ? _cloudTick - c.written : 0xFFFFFFFFu;
		for (int k = 0; k < 3; ++k)
			if (!pick[k] || age > pickAge[k]) {
				for (int m = 2; m > k; --m) {
					pick[m] = pick[m - 1];
					pickAge[m] = pickAge[m - 1];
				}
				pick[k] = &s;
				pickAge[k] = age;
				break;
			}
	}
	// One a frame (all of a cell grid's masks in well under a second at 60 fps); three while some were never written.
	const int count = pick[0] && pickAge[0] == 0xFFFFFFFFu ? 3 : 1;
	for (int k = 0; k < count; ++k)
		if (pick[k] && (k == 0 || pickAge[k] == 0xFFFFFFFFu)) writeCloud(*pick[k], sunDark, dark, false);
}

float World::cloudShade(float x, float z) const {
	if (!_cloudsLive || !_clouds) return 1.0f;
	return _clouds->shade(x, z);
}

u32 World::cloudMasksReady() const {
	u32 n = 0;
	if (_tex)
		for (u32 i = 0; i < _hdr.textureCount; ++i) n += _tex[i].cloud && _tex[i].cloud->ready;
	return n;
}

void World::unloadChunk(u32 index) {
	Loaded& l = _loaded[index];
	if (!l.mesh) return;
	if (l.sunHeld && _sun && _sun[index].texture != SUN_NONE) releaseTexture(_sun[index].texture);
	for (u32 b = 0; b < l.batchCount; ++b) releaseMaterial(l.batches[b].material);
	gfx::meshDestroy(l.mesh);
	free(l.batches);
	free(l.clusters);
#ifndef G3DS_OPENGOTHIC_RUNTIME
	_stats.collisionBytes -= l.collider.bytes() + l.water.bytes();
	l.collider.release();
	l.water.release();
#endif
	_stats.residentBytes -= l.bytes;
	if (chunkTier(index)) {
		--_stats.loadedDetail;
		_stats.detailBytes -= l.bytes;
	}
	// Keep the resident list dense: the last entry takes the freed slot.
	--_stats.chunksLoaded;
	const u32 last = _resident[_stats.chunksLoaded];
	_resident[l.slot] = last;
	_loaded[last].slot = l.slot;
	l = {};
	_visible = 0; // the sorted list of the last draw() may name this chunk
}

float World::loadReach(u32 tier) const {
	if (tier == 0 || tier >= DETAIL_COUNT) return _cfg.loadRadius;
	return min(_cfg.detailDistance[tier] * _cfg.detailHysteresis + _cfg.detailLead, _cfg.loadRadius);
}

float World::unloadReach(u32 tier) const {
	if (tier == 0 || tier >= DETAIL_COUNT) return _cfg.unloadRadius;
	return min(loadReach(tier) + _cfg.detailSlack, _cfg.unloadRadius);
}

// How much farther a chunk ahead of the way the camera goes is wanted: the world arrives before the camera does.
// Never so far that the chunk would be freed again at once (the unload distance is farther than the load distance).
float World::headLeadFor(u32 index, Vec3 camera) const {
	if (_cfg.headLead <= 0.0f || _headStrength <= 0.0f) return 0.0f;
	const ChunkInfo& ci = _chunks[index];
	const float vx = (ci.bbMin[0] + ci.bbMax[0]) * 0.5f - camera.x, vz = (ci.bbMin[2] + ci.bbMax[2]) * 0.5f - camera.z;
	const float len = sqrtf(vx * vx + vz * vz);
	if (len < 100.0f) return 0.0f;
	const float dot = (vx * _headX + vz * _headZ) / len;
	if (dot <= 0.0f) return 0.0f;
	const u32 tier = chunkTier(index);
	const float room = unloadReach(tier) - loadReach(tier) - 200.0f;
	return room > 0.0f ? min(_cfg.headLead * dot * _headStrength, room) : 0.0f;
}

bool World::wanted(const ChunkInfo& ci, const Vec3* list, u32 count) const {
	for (u32 i = 0; i < count; ++i)
		if (list[i].x > ci.bbMin[0] - 150.0f && list[i].x < ci.bbMax[0] + 150.0f && list[i].z > ci.bbMin[2] - 150.0f &&
		    list[i].z < ci.bbMax[2] + 150.0f && list[i].y > ci.bbMin[1] - 300.0f && list[i].y < ci.bbMax[1] + 300.0f)
			return true;
	return false;
}

void World::wantAt(Vec3 p) const {
	if (_wantNowCount < 16) _wantNow[_wantNowCount++] = p;
}

// False while a chunk around `p` is still to come (it was listed as missing by the last update()).
bool World::settledAt(Vec3 p) const {
	for (u32 k = 0; k < _missingCount; ++k)
		if (!_loaded[_missing[k]].mesh && wanted(_chunks[_missing[k]], &p, 1)) return false;
	return true;
}

float World::priority(u32 index, float d, Vec3 camera) const {
	const u32 tier = chunkTier(index);
	float key = d + _cfg.tierBias[tier < DETAIL_COUNT ? tier : 0u];
	// A thing a character needs (a bench): as near as a building at the same distance, not more (it must not push out the rest).
	if (_wantPrevCount && tier && wanted(_chunks[index], _wantPrev, _wantPrevCount)) key -= _cfg.tierBias[tier < DETAIL_COUNT ? tier : 0u];
	if (_headStrength > 0.0f) {
		const ChunkInfo& ci = _chunks[index];
		const float vx = (ci.bbMin[0] + ci.bbMax[0]) * 0.5f - camera.x, vz = (ci.bbMin[2] + ci.bbMax[2]) * 0.5f - camera.z;
		const float len = sqrtf(vx * vx + vz * vz);
		if (len > 100.0f) {
			const float dot = (vx * _headX + vz * _headZ) / len;
			key += dot > 0.0f ? -_cfg.aheadBonus * dot * _headStrength : -_cfg.behindPenalty * dot * _headStrength;
		}
	}
	return key;
}

// Which way the camera has been going, from where it was a few frames ago. Standing still lets the
// certainty fade out over about three seconds; a jump (a teleport) forgets it.
void World::trackHeading(Vec3 camera) {
	if (_anchorFrame == 0xFFFFFFFFu) {
		_anchor = camera; // (the first look: nowhere to have come from)
		_anchorFrame = _frame;
		return;
	}
	if (_frame - _anchorFrame < 10) return;
	const float dx = camera.x - _anchor.x, dz = camera.z - _anchor.z;
	const float dist = sqrtf(dx * dx + dz * dz);
	if (dist > 3000.0f) {
		_headStrength = 0.0f;
	} else if (dist > 40.0f) {
		float nx = dx / dist, nz = dz / dist;
		if (_headStrength > 0.0f) {
			nx = _headX * 0.5f + nx * 0.5f;
			nz = _headZ * 0.5f + nz * 0.5f;
			const float l = sqrtf(nx * nx + nz * nz);
			if (l > 0.01f) {
				nx /= l;
				nz /= l;
			} else {
				nx = dx / dist;
				nz = dz / dist;
			}
		}
		_headX = nx;
		_headZ = nz;
		_headStrength = 1.0f;
	} else {
		_headStrength = max(0.0f, _headStrength - 0.1f);
	}
	_anchor = camera;
	_anchorFrame = _frame;
}

static const float kCandidateMargin = 500.0f; // cm the camera may move before the candidate list is made anew

void World::freeGrid() {
	free(_gridStart);
	free(_gridItems);
	free(_big);
	free(_seen);
	free(_cand);
	_gridStart = _gridItems = _big = _seen = _cand = nullptr;
	_gridW = _gridH = 0;
	_bigCount = _candCount = _seenStamp = 0;
	_candValid = false;
}

void World::buildGrid() {
	freeGrid();
	const u32 n = _hdr.chunkCount;
	_seen = static_cast<u32*>(calloc(size_t(n) + 1, sizeof(u32)));
	_cand = static_cast<u32*>(malloc((size_t(n) + 1) * sizeof(u32)));
	_big = static_cast<u32*>(malloc((size_t(n) + 1) * sizeof(u32)));
	if (!_seen || !_cand || !_big || n == 0) {
		freeGrid(); // (without a grid every chunk is looked at, as before)
		_cand = static_cast<u32*>(malloc((size_t(n) + 1) * sizeof(u32)));
		_seen = static_cast<u32*>(calloc(size_t(n) + 1, sizeof(u32)));
		return;
	}
	float x0 = 1e30f, z0 = 1e30f, x1 = -1e30f, z1 = -1e30f;
	for (u32 i = 0; i < n; ++i) {
		x0 = min(x0, _chunks[i].bbMin[0]);
		z0 = min(z0, _chunks[i].bbMin[2]);
		x1 = max(x1, _chunks[i].bbMax[0]);
		z1 = max(z1, _chunks[i].bbMax[2]);
	}
	float cell = max(_hdr.chunkSize, 500.0f);
	if (!(x1 >= x0) || !(z1 >= z0) || !(x1 - x0 < 1e8f) || !(z1 - z0 < 1e8f)) return;
	while (double((x1 - x0) / cell + 1.0) * double((z1 - z0) / cell + 1.0) > double(1 << 18)) cell *= 2.0f;
	_gridW = int((x1 - x0) / cell) + 1;
	_gridH = int((z1 - z0) / cell) + 1;
	_gridX0 = x0;
	_gridZ0 = z0;
	_gridCell = cell;
	const size_t cells = size_t(_gridW) * size_t(_gridH);
	_gridStart = static_cast<u32*>(calloc(cells + 1, sizeof(u32)));
	if (!_gridStart) {
		freeGrid();
		_cand = static_cast<u32*>(malloc((size_t(n) + 1) * sizeof(u32)));
		_seen = static_cast<u32*>(calloc(size_t(n) + 1, sizeof(u32)));
		return;
	}
	auto span = [&](u32 i, int& cx0, int& cx1, int& cz0, int& cz1) {
		cx0 = clamp(int((_chunks[i].bbMin[0] - x0) / cell), 0, _gridW - 1);
		cx1 = clamp(int((_chunks[i].bbMax[0] - x0) / cell), 0, _gridW - 1);
		cz0 = clamp(int((_chunks[i].bbMin[2] - z0) / cell), 0, _gridH - 1);
		cz1 = clamp(int((_chunks[i].bbMax[2] - z0) / cell), 0, _gridH - 1);
		return (cx1 - cx0 + 1) * (cz1 - cz0 + 1);
	};
	// Two passes: count the entries of each cell, then fill them.
	u64 total = 0;
	for (u32 i = 0; i < n; ++i) {
		int a, b, c, d;
		if (span(i, a, b, c, d) > 64) {
			_big[_bigCount++] = i;
			continue;
		}
		for (int z = c; z <= d; ++z)
			for (int x = a; x <= b; ++x) {
				++_gridStart[size_t(z) * size_t(_gridW) + size_t(x) + 1];
				++total;
			}
	}
	for (size_t k = 0; k < cells; ++k) _gridStart[k + 1] += _gridStart[k];
	_gridItems = static_cast<u32*>(malloc(size_t(total) * sizeof(u32) + 1));
	u32* fill = static_cast<u32*>(malloc(cells * sizeof(u32) + 1));
	if (!_gridItems || !fill) {
		free(fill);
		freeGrid();
		_cand = static_cast<u32*>(malloc((size_t(n) + 1) * sizeof(u32)));
		_seen = static_cast<u32*>(calloc(size_t(n) + 1, sizeof(u32)));
		return;
	}
	memcpy(fill, _gridStart, cells * sizeof(u32));
	for (u32 i = 0; i < n; ++i) {
		int a, b, c, d;
		if (span(i, a, b, c, d) > 64) continue;
		for (int z = c; z <= d; ++z)
			for (int x = a; x <= b; ++x) _gridItems[fill[size_t(z) * size_t(_gridW) + size_t(x)]++] = i;
	}
	free(fill);
}

// Lists the chunks that may be wanted before the camera has moved `kCandidateMargin`: those within
// their reach of it, plus that margin. Made anew only when the camera has moved farther than that,
// or a reach has changed; in between, collectPending() looks at this short list only.
void World::gatherCandidates(Vec3 camera) {
	float reach[DETAIL_COUNT];
	bool same = _candValid;
	for (u32 t = 0; t < DETAIL_COUNT; ++t) {
		reach[t] = loadReach(t);
		same = same && reach[t] == _candReach[t];
	}
	if (same) {
		const Vec3 m = camera - _candCam;
		if (m.x * m.x + m.y * m.y + m.z * m.z <= kCandidateMargin * kCandidateMargin) return;
	}
	if (!_cand || !_seen) return;
	_candValid = true;
	_candCam = camera;
	_candCount = 0;
	float widest = 0.0f;
	for (u32 t = 0; t < DETAIL_COUNT; ++t) {
		_candReach[t] = reach[t];
		widest = max(widest, reach[t]);
	}
	if (++_seenStamp == 0) {
		memset(_seen, 0, (size_t(_hdr.chunkCount) + 1) * sizeof(u32));
		_seenStamp = 1;
	}
	auto consider = [&](u32 i) {
		if (_seen[i] == _seenStamp) return;
		_seen[i] = _seenStamp;
		if (distanceTo(i, camera) < reach[chunkTier(i)] + kCandidateMargin * 2.0f + _cfg.headLead) _cand[_candCount++] = i;
	};
	if (_gridStart) {
		const float r = widest + kCandidateMargin * 2.0f + _cfg.headLead;
		const int cx0 = clamp(int(floorf((camera.x - r - _gridX0) / _gridCell)), 0, _gridW - 1);
		const int cx1 = clamp(int(floorf((camera.x + r - _gridX0) / _gridCell)), 0, _gridW - 1);
		const int cz0 = clamp(int(floorf((camera.z - r - _gridZ0) / _gridCell)), 0, _gridH - 1);
		const int cz1 = clamp(int(floorf((camera.z + r - _gridZ0) / _gridCell)), 0, _gridH - 1);
		for (int z = cz0; z <= cz1; ++z)
			for (int x = cx0; x <= cx1; ++x) {
				const size_t cell = size_t(z) * size_t(_gridW) + size_t(x);
				for (u32 k = _gridStart[cell]; k < _gridStart[cell + 1]; ++k) consider(_gridItems[k]);
			}
		for (u32 k = 0; k < _bigCount; ++k) consider(_big[k]);
	} else {
		for (u32 i = 0; i < _hdr.chunkCount; ++i) consider(i);
	}
}

// Frees chunks that are too far away and lists the missing ones that are
// near enough in _order/_orderKey (by priority). Returns how many are missing.
u32 World::collectPending(Vec3 camera) {
	trackHeading(camera);
	// (Downwards: freeing a chunk moves the last one into its place, which has been looked at.)
	for (u32 k = _stats.chunksLoaded; k-- > 0;) {
		const u32 i = _resident[k];
		if (distanceTo(i, camera) > unloadReach(chunkTier(i)) && !(_wantPrevCount && wanted(_chunks[i], _wantPrev, _wantPrevCount))) unloadChunk(i);
	}
	gatherCandidates(camera);
	u32 pending = 0;
	for (u32 c = 0; c < _candCount; ++c) {
		const u32 i = _cand[c];
		if (_loaded[i].mesh || _loaded[i].failed) continue;
		const float d = distanceTo(i, camera);
		if (d >= loadReach(chunkTier(i)) + headLeadFor(i, camera)) continue;
		_order[pending] = i;
		_orderKey[pending] = priority(i, d, camera);
		++pending;
	}
	// What a character needs (the bench under a sitting man), though it is beyond the reach of its size class: wanted all the same.
	for (u32 w = 0; w < _wantPrevCount; ++w) {
		const Vec3 p = _wantPrev[w];
		auto addNear = [&](u32 i) {
			if (_loaded[i].mesh || _loaded[i].failed || !wanted(_chunks[i], &p, 1)) return;
			const float d = distanceTo(i, camera);
			if (d >= _cfg.loadRadius) return;
			for (u32 k = 0; k < pending; ++k)
				if (_order[k] == i) return;
			_order[pending] = i;
			_orderKey[pending] = priority(i, d, camera);
			++pending;
		};
		if (_gridStart) {
			const int cx0 = clamp(int(floorf((p.x - 250.0f - _gridX0) / _gridCell)), 0, _gridW - 1);
			const int cx1 = clamp(int(floorf((p.x + 250.0f - _gridX0) / _gridCell)), 0, _gridW - 1);
			const int cz0 = clamp(int(floorf((p.z - 250.0f - _gridZ0) / _gridCell)), 0, _gridH - 1);
			const int cz1 = clamp(int(floorf((p.z + 250.0f - _gridZ0) / _gridCell)), 0, _gridH - 1);
			for (int z = cz0; z <= cz1; ++z)
				for (int x = cx0; x <= cx1; ++x) {
					const size_t cell = size_t(z) * size_t(_gridW) + size_t(x);
					for (u32 k = _gridStart[cell]; k < _gridStart[cell + 1]; ++k) addNear(_gridItems[k]);
				}
			for (u32 k = 0; k < _bigCount; ++k) addNear(_big[k]);
		} else {
			for (u32 i = 0; i < _hdr.chunkCount; ++i) addNear(i);
		}
	}
	_visible = 0; // _order is shared scratch space
	return pending;
}

// Moves the nearest of entries [n, pending) to position n.
void World::sortNearest(u32 n, u32 pending) {
	u32 best = n;
	for (u32 k = n + 1; k < pending; ++k)
		if (_orderKey[k] < _orderKey[best]) best = k;
	const u32 ti = _order[n];
	_order[n] = _order[best];
	_order[best] = ti;
	const float tf = _orderKey[n];
	_orderKey[n] = _orderKey[best];
	_orderKey[best] = tf;
}

void World::update(Vec3 camera) {
	_stats.loadsThisFrame = 0;
	if (!_pak) return;
	++_frame;
	for (u32 i = 0; i < _wantNowCount; ++i) _wantPrev[i] = _wantNow[i];
	_wantPrevCount = _wantNowCount;
	_wantNowCount = 0;
	const u32 pending = collectPending(camera);
	if (_loader.running() && !_immediate)
		updateBackground(pending, camera);
	else
		updateImmediate(pending, camera);
	{
		u32 missing = 0, missingDetail = 0;
		_missingCount = 0;
		for (u32 k = 0; k < pending; ++k) {
			const u32 i = _order[k];
			if (_loaded[i].mesh) continue;
			if (!_loaded[i].failed && _missingCount < 256) _missing[_missingCount++] = i;
			++missing;
			missingDetail += chunkTier(i) != 0;
		}
		_stats.chunksPending = missing;
	_stats.inFlight = _chunksInFlight;
		_stats.pendingDetail = missingDetail;
	}
	_stats.chunksInFlight = _chunksInFlight;
	_stats.texturesWaiting = _texturesWaiting;
	_stats.budgetBytes = budget();
	// The far layer: in memory while it is asked for.
	const bool wantFar = hasFarLayer() && _cfg.farDistance > _cfg.drawDistance;
	if (wantFar && !_farTiles && !_farTried) {
		loadFar();
	} else if (!wantFar) {
		if (_farTiles) freeFar();
		_farTried = false;
	}
	_stats.farBytes = _farBytes;
	// The visibility table: in memory while it is asked for.
	if (_cfg.visibility && hasVisibility() && !_visBlob && !_visTried) {
		loadVis();
	} else if (!_cfg.visibility) {
		if (_visBlob) freeVis();
		_visTried = false;
	}
	_stats.visBytes = _visBlob ? visBlobSize(_vis) : 0u;
}

void World::freeVis() {
	free(_visBlob);
	free(_visBase);
	free(_visAllHidden);
	free(_visViewersOwned);
	_visViewersOwned = nullptr;
	_visFirst = _visCount = 0;
	_visPick = -1;
	_visBlob = nullptr;
	_visBase = nullptr;
	_visAllHidden = nullptr;
	_visCellX = _visCellZ = nullptr;
	_visClusters = nullptr;
	_visOrder = nullptr;
	_visViewers = nullptr;
	_visBits = nullptr;
	_visRow = _visHave = false;
	_vis = {};
	_stats.visBytes = 0;
}

void World::loadVis() {
	_visTried = true;
	const PakEntry* e = _pak ? _pak->find(_hdr.visEntry) : nullptr;
	if (!e || e->size < sizeof(VisHeader)) return;
	u8* blob = static_cast<u8*>(_pak->readAlloc(*e));
	if (!blob) return;
	VisHeader h;
	memcpy(&h, blob, sizeof(h));
	bool ok = h.magic == VIS_MAGIC && (h.version == VIS_VERSION || h.version == VIS_VERSION_FLOORS || h.version == VIS_VERSION_OLD) && h.chunkCount == _hdr.chunkCount && h.viewerCount > 0 &&
	          h.viewerCount < (1u << 24) && h.chunkCount < (1u << 24) && h.bitCount < 0xFFFFFFE0u && h.cellSize > 0.0f &&
	          h.radius > 0.0f && h.radius < 1.0e7f && u64(e->size) == u64(visBlobSize(h));
	if (ok) {
		const u8* p = blob + sizeof(VisHeader);
		_visCellX = reinterpret_cast<const i16*>(p);
		p += size_t(h.chunkCount) * 2;
		_visCellZ = reinterpret_cast<const i16*>(p);
		p += size_t(h.chunkCount) * 2;
		_visClusters = p;
		p += size_t(h.chunkCount) + visPad(h.chunkCount);
		_visOrder = reinterpret_cast<const u32*>(p);
		p += size_t(h.chunkCount) * 4;
		_visRooms = h.version >= VIS_VERSION;
		if (h.version == VIS_VERSION_OLD || h.version == VIS_VERSION_FLOORS) {
			// Older tables: the same rows as of the outside (room 0); version 1 with a range that holds every height.
			const bool one = h.version == VIS_VERSION_OLD;
			const u8* rowsAt = p;
			p += size_t(h.viewerCount) * (one ? sizeof(VisViewer) : sizeof(VisViewer2));
			_visViewersOwned = static_cast<VisViewer3*>(malloc(size_t(h.viewerCount) * sizeof(VisViewer3)));
			ok = _visViewersOwned != nullptr;
			for (u32 i = 0; ok && i < h.viewerCount; ++i) {
				if (one) {
					const VisViewer o = reinterpret_cast<const VisViewer*>(rowsAt)[i];
					_visViewersOwned[i] = VisViewer3 {o.x, o.z, o.bitOffset, -1.0e30f, 1.0e30f, 0u};
				} else {
					VisViewer2 o;
					memcpy(&o, rowsAt + size_t(i) * sizeof(VisViewer2), sizeof(o));
					_visViewersOwned[i] = VisViewer3 {o.x, o.z, o.bitOffset, o.yMin, o.yMax, 0u};
				}
			}
			_visViewers = _visViewersOwned;
		} else {
			_visViewers = reinterpret_cast<const VisViewer3*>(p);
			p += size_t(h.viewerCount) * sizeof(VisViewer3);
		}
		_visBits = reinterpret_cast<const u32*>(p);
		for (u32 i = 0; ok && i < h.chunkCount; ++i) ok = _visOrder[i] < h.chunkCount;
		for (u32 i = 0; ok && i < h.viewerCount; ++i) {
			ok = _visViewers[i].bitOffset <= h.bitCount && _visViewers[i].yMin <= _visViewers[i].yMax && _visViewers[i].room < 65536u;
			if (ok && i > 0) {
				const VisViewer3& a = _visViewers[i - 1];
				const VisViewer3& b = _visViewers[i];
				// (sorted by cell, then room, and by height within it)
				ok = a.z < b.z || (a.z == b.z && (a.x < b.x || (a.x == b.x && (a.room < b.room || (a.room == b.room && a.yMin <= b.yMin)))));
			}
		}
	}
	_visBase = ok ? static_cast<u32*>(malloc(size_t(h.chunkCount) * 4 + 4)) : nullptr;
	_visAllHidden = ok ? static_cast<u8*>(calloc(size_t(h.chunkCount) + 1, 1)) : nullptr;
	if (!ok || !_visBase || !_visAllHidden) {
		logf("world: the visibility table is damaged or does not fit; drawn without it");
		free(blob);
		freeVis();
		_visTried = true;
		return;
	}
	_vis = h;
	_visBlob = blob;
	_visRow = _visHave = false;
}

// The row of the table for the cell the camera is in: where each chunk's clusters begin in it.
void World::updateVisibility(Vec3 camera) {
	_stats.visRow = false;
	if (!visibilityActive()) {
		_visRow = _visHave = false;
		return;
	}
	const int cx = int(floorf(camera.x / _vis.cellSize)), cz = int(floorf(camera.z / _vis.cellSize));
	if (!_visHave || cx != _visCellNowX || cz != _visCellNowZ) {
		_visHave = true;
		_visCellNowX = cx;
		_visCellNowZ = cz;
		_visPick = -1;
		_visRow = false;
		_visFirst = _visCount = 0;
		// The rows of the cell: the cells are sorted by z, then x (and by height).
		u32 lo = 0, hi = _vis.viewerCount;
		while (lo < hi) {
			const u32 mid = (lo + hi) / 2;
			const VisViewer3& v = _visViewers[mid];
			if (v.z < cz || (v.z == cz && v.x < cx))
				lo = mid + 1;
			else
				hi = mid;
		}
		u32 end = lo;
		while (end < _vis.viewerCount && _visViewers[end].z == cz && _visViewers[end].x == cx) ++end;
		_visFirst = lo;
		_visCount = end - lo;
	}
	if (_visCount == 0) return;
	// The row: of the room the camera is in (a table before version 3 has only rows of the outside), and of the floor: the
	// row in use while the camera's height is still in its range (floors overlap a little: no change back and forth at
	// the edge), else the first row whose range holds it. A camera in a room that has no row here: none (all is drawn).
	const u32 room = _visRooms ? u32(_camRoom) : 0u;
	auto holds = [&](u32 i) { return _visViewers[i].room == room && camera.y >= _visViewers[i].yMin && camera.y < _visViewers[i].yMax; };
	int pick = -1;
	if (_visPick >= 0 && holds(u32(_visPick))) {
		pick = _visPick;
	} else {
		for (u32 i = _visFirst; i < _visFirst + _visCount && pick < 0; ++i)
			if (holds(i)) pick = int(i);
	}
	if (pick == _visPick) {
		_stats.visRow = _visRow;
		return;
	}
	_visPick = pick;
	_visRow = false;
	if (pick < 0) return; // (no floor of the cell is near the camera: everything is drawn)
	const u32 lo = u32(pick);
	for (u32 i = 0; i < _vis.chunkCount; ++i) {
		_visBase[i] = 0xFFFFFFFFu;
		_visAllHidden[i] = 0;
	}
	u64 bit = _visViewers[lo].bitOffset;
	const int reach = int(ceilf(_vis.radius / _vis.cellSize)) + 1;
	bool ok = true;
	for (int dz = -reach; dz <= reach && ok; ++dz)
		for (int dx = -reach; dx <= reach && ok; ++dx) {
			const float gx = float(max(abs(dx) - 1, 0)) * _vis.cellSize, gz = float(max(abs(dz) - 1, 0)) * _vis.cellSize;
			if (sqrtf(gx * gx + gz * gz) > _vis.radius) continue;
			const int tz = cz + dz, tx = cx + dx;
			// The chunks of that cell: the first of them in `order` by (z, x).
			u32 a = 0, b = _vis.chunkCount;
			while (a < b) {
				const u32 mid = (a + b) / 2;
				const u32 c = _visOrder[mid];
				if (_visCellZ[c] < tz || (_visCellZ[c] == tz && _visCellX[c] < tx))
					a = mid + 1;
				else
					b = mid;
			}
			for (u32 k = a; k < _vis.chunkCount; ++k) {
				const u32 c = _visOrder[k];
				if (_visCellZ[c] != tz || _visCellX[c] != tx) break;
				const u32 n = _visClusters[c];
				if (bit + n > _vis.bitCount) {
					ok = false;
					break;
				}
				_visBase[c] = u32(bit);
				bool any = false;
				for (u32 cl = 0; cl < n && !any; ++cl) any = (_visBits[(bit + cl) >> 5] & (1u << ((bit + cl) & 31))) != 0;
				_visAllHidden[c] = n > 0 && !any;
				bit += n;
			}
		}
	if (!ok) {
		for (u32 i = 0; i < _vis.chunkCount; ++i) {
			_visBase[i] = 0xFFFFFFFFu;
			_visAllHidden[i] = 0;
		}
		return;
	}
	_visRow = true;
	_stats.visRow = true;
}

void World::loadFar() {
	_farTried = true;
	const PakEntry* e = _pak ? _pak->find(_hdr.farEntry) : nullptr;
	if (!e || e->size < sizeof(FarHeader)) return;
	u8* blob = static_cast<u8*>(_pak->readAlloc(*e));
	if (!blob) return;
	FarHeader h;
	memcpy(&h, blob, sizeof(h));
	bool ok = h.magic == FAR_MAGIC && h.version == FAR_VERSION && h.tileCount > 0 && h.tileCount < (1u << 20) &&
	          h.rangeCount < (1u << 24) && h.chunkRefCount < (1u << 24) && h.vertexCount < (1u << 26) && h.indexCount < (1u << 28) &&
	          u64(e->size) == u64(farBlobSize(h));
	const u8* p = blob + sizeof(FarHeader);
	const FarTile* tiles = reinterpret_cast<const FarTile*>(p);
	const u8* rangeBytes = p + size_t(h.tileCount) * sizeof(FarTile);
	const u8* refBytes = rangeBytes + size_t(h.rangeCount) * sizeof(FarRange);
	const u8* vertexBytes = refBytes + size_t(h.chunkRefCount) * sizeof(u32);
	const u8* indexBytes = vertexBytes + size_t(h.vertexCount) * sizeof(WorldVertex);
	if (ok) {
		_farTiles = static_cast<FarTileRt*>(calloc(h.tileCount, sizeof(FarTileRt)));
		_farRanges = static_cast<FarRange*>(malloc(size_t(h.rangeCount) * sizeof(FarRange) + 1));
		_farRefs = static_cast<u32*>(malloc(size_t(h.chunkRefCount) * sizeof(u32) + 1));
		_farOrder = static_cast<u32*>(malloc(size_t(h.tileCount) * sizeof(u32)));
		_farKey = static_cast<float*>(malloc(size_t(h.tileCount) * sizeof(float)));
		ok = _farTiles && _farRanges && _farRefs && _farOrder && _farKey;
	}
	if (ok) {
		memcpy(_farRanges, rangeBytes, size_t(h.rangeCount) * sizeof(FarRange));
		memcpy(_farRefs, refBytes, size_t(h.chunkRefCount) * sizeof(u32));
		_farTileCount = h.tileCount;
		_farRangeCount = h.rangeCount;
		_farRefCount = h.chunkRefCount;
		for (u32 i = 0; ok && i < h.chunkRefCount; ++i) ok = _farRefs[i] < _hdr.chunkCount;
		for (u32 i = 0; ok && i < h.tileCount; ++i) {
			FarTile t;
			memcpy(&t, &tiles[i], sizeof(t));
			ok = t.vertexCount > 0 && t.vertexCount <= CHUNK_MAX_VERTICES && u64(t.firstVertex) + t.vertexCount <= h.vertexCount &&
			     u64(t.firstIndex) + t.indexCount <= h.indexCount && t.indexCount % 3 == 0 &&
			     u64(t.firstRange) + t.rangeCount <= h.rangeCount && t.posScale > 0.0f;
			for (u32 r = 0; ok && r < t.rangeCount; ++r) {
				const FarRange& fr = _farRanges[t.firstRange + r];
				ok = u64(fr.firstIndex) + fr.indexCount <= t.indexCount && fr.indexCount % 3 == 0 &&
				     u64(fr.firstChunk) + fr.chunkCount + fr.otherCount <= h.chunkRefCount && fr.seam <= 1 &&
				     true;
			}
			const u16* idx = reinterpret_cast<const u16*>(indexBytes) + t.firstIndex;
			for (u32 k = 0; ok && k < t.indexCount; ++k) {
				u16 v;
				memcpy(&v, idx + k, sizeof(v));
				ok = v < t.vertexCount;
			}
			if (!ok) break;
			_farTiles[i].t = t;
		}
	}
	if (ok) {
		// One mesh per tile. One that does not fit in memory is left out (a
		// hole far away rather than no layer at all).
		for (u32 i = 0; i < h.tileCount; ++i) {
			const FarTile& t = _farTiles[i].t;
			_farTiles[i].mesh = gfx::meshCreate(reinterpret_cast<const WorldVertex*>(vertexBytes) + t.firstVertex, t.vertexCount,
			                                    reinterpret_cast<const u16*>(indexBytes) + t.firstIndex, t.indexCount);
			if (_farTiles[i].mesh) _farBytes += t.vertexCount * u32(sizeof(WorldVertex)) + t.indexCount * u32(sizeof(u16));
		}
	}
	free(blob);
	if (!ok) {
		logf("world: the far layer is damaged; drawn without it");
		freeFar();
		_farTried = true;
	}
}

void World::freeFar() {
	if (_farTiles)
		for (u32 i = 0; i < _farTileCount; ++i)
			if (_farTiles[i].mesh) gfx::meshDestroy(_farTiles[i].mesh);
	free(_farTiles);
	free(_farRanges);
	free(_farRefs);
	free(_farOrder);
	free(_farKey);
	_farTiles = nullptr;
	_farRanges = nullptr;
	_farRefs = nullptr;
	_farOrder = nullptr;
	_farKey = nullptr;
	_farTileCount = _farRangeCount = _farRefCount = 0;
	_farBytes = 0;
	_stats.farBytes = 0;
}

// Everything on the spot: read, unpack, upload. Simple and predictable, and
// each load is a hitch as long as the chunk is big.
// What is loaded is not kept for the chunk's own sake: a nearer chunk that does not fit takes the room of the
// farthest ones (before, the memory stayed with whatever came first - the place the player started in - and
// every place reached later stayed empty, though the chunks that held the room were out of sight).
u32 World::budget() const {
	u32 b = _cfg.memoryBudget;
	if (_cfg.freeMemory) {
		const u32 free = _cfg.freeMemory();
		const u32 spare = free > _cfg.memoryReserve ? free - _cfg.memoryReserve : 0u;
		b = min(b, _stats.residentBytes + spare);
	}
	return b;
}

int World::pickVictim(Vec3 camera, float forKey) const {
	int victim = -1;
	float far = forKey + 300.0f; // (a chunk about as far is not worth a swap)
	for (u32 k = 0; k < _stats.chunksLoaded; ++k) {
		const u32 i = _resident[k];
		const float key = priority(i, distanceTo(i, camera), camera);
		if (key > far) {
			far = key;
			victim = int(i);
		}
	}
	return victim;
}

bool World::makeRoom(Vec3 camera, float forKey, u32 need, u32 reserved) {
	const u32 limit = max(budget(), need);
	while (_stats.residentBytes + reserved + need > limit) {
		const int victim = pickVictim(camera, forKey);
		if (victim < 0) return false;
		unloadChunk(u32(victim));
		++_stats.evictions;
	}
	return true;
}

// The budget turned a chunk away. A chunk that goes on waiting is one refusal, not one per frame.
void World::countReject(u32 index) {
	if (_lastRejected == index) return;
	_lastRejected = index;
	++_stats.budgetRejects;
}

void World::updateImmediate(u32 pending, Vec3 camera) {
	// Nearest first; only a handful per frame so a selection scan is enough.
	u32 remaining = pending;
	const u32 loads = min(pending, _cfg.maxLoadsPerFrame);
	for (u32 n = 0; n < loads; ++n) {
		if (_cfg.budget && !_cfg.budget->allow(_chunkCostMs, _refusedChunks)) break; // no time left in the frame
		sortNearest(n, pending);
		const u32 index = _order[n];
		if (_stats.residentBytes + meshBytes(_chunks[index]) > budget() && !makeRoom(camera, _orderKey[n], meshBytes(_chunks[index]), 0)) {
			countReject(index);
			break; // everything else is farther away; try again next frame
		}
		const double tLoad = sys::timeMs();
		const LoadStatus status = loadChunkNow(index);
		_chunkCostMs = _chunkCostMs * 0.8f + float(sys::timeMs() - tLoad) * 0.2f;
		if (status == LOAD_NO_MEMORY) {
			// The budget said yes, the allocator said no (the memory is in pieces, or something else took it). Free
			// the farthest chunk there is and try again next frame.
			++_stats.allocRejects;
#ifdef __3DS__
			{
				static int dbg = 0;
				if (dbg++ < 8)
					PortEngine::ogDiag("runtime.legacy imm fail idx=%u chunkSize=%u bmin=%.0f/%.0f/%.0f res=%u bud=%u lin=%u",
					                   unsigned(index), unsigned(_chunks[index].size),
					                   double(_chunks[index].bbMin[0]), double(_chunks[index].bbMin[1]), double(_chunks[index].bbMin[2]),
					                   unsigned(_stats.residentBytes), unsigned(budget()), unsigned(linearSpaceFree()));
			}
#endif
			if (_ahead) _ahead->relieve(400);
			const int victim = pickVictim(camera, _orderKey[n]);
			if (victim >= 0) {
				unloadChunk(u32(victim));
				++_stats.evictions;
			}
			break;
		}
		if (status == LOAD_OK) {
			++_stats.loadsThisFrame;
		} else {
			_loaded[index].failed = true;
			++_stats.loadFailures;
		}
		--remaining;
	}
	(void)remaining;

	// Textures that did not fit when their chunk arrived.
	if (_texturesWaiting) {
		u32 loaded = 0;
		for (u32 i = 0; i < _hdr.textureCount && loaded < _cfg.maxTextureLoadsPerFrame; ++i) {
			if (!_tex[i].waiting) continue;
			loadTextureNow(i);
			++loaded;
		}
	}
}

// The loader reads and prepares; this only hands finished work to the GPU, a
// little each frame, and keeps the loader supplied with the nearest wishes.
void World::updateBackground(u32 pending, Vec3 camera) {
	// 1. Finished work, within this frame's allowance.
	u32 chunksDone = 0, texturesDone = 0;
	LoadKind kind;
	while (_loader.peek(kind)) {
		if (kind == LOAD_CHUNK ? chunksDone >= _cfg.maxLoadsPerFrame : texturesDone >= _cfg.maxTextureLoadsPerFrame) break;
		if (_cfg.budget && !_cfg.budget->allow(kind == LOAD_CHUNK ? _chunkCostMs : _textureCostMs,
		                                       kind == LOAD_CHUNK ? _refusedChunks : _refusedTextures))
			break; // no time left in the frame: it waits for the next
		LoadResult r;
		if (!_loader.poll(r)) break;
		if (r.kind == LOAD_TEXTURE) {
			++texturesDone;
			const double tTex = sys::timeMs();
			finishTexture(r);
			_textureCostMs = _textureCostMs * 0.8f + float(sys::timeMs() - tTex) * 0.2f;
			continue;
		}
		const double tChunk = sys::timeMs();
		++chunksDone;
		Loaded& l = _loaded[r.index];
		l.requested = false;
		--_chunksInFlight;
		_inFlightBytes -= meshBytes(_chunks[r.index]);
		if (r.status == LOAD_OK && distanceTo(r.index, camera) > unloadReach(chunkTier(r.index))) {
			r.discard(); // the camera has moved on in the meantime
			continue;
		}
		const bool jobNoMemory = r.status == LOAD_NO_MEMORY;
		if (jobNoMemory) {
			++_stats.allocJobs;
			_stats.lastFailKB = _chunks[r.index].size / 1024;
		}
		const LoadStatus status = finishChunk(r);
		_chunkCostMs = _chunkCostMs * 0.8f + float(sys::timeMs() - tChunk) * 0.2f;
		if (status == LOAD_OK) {
			++_stats.loadsThisFrame;
		} else if (status == LOAD_BAD_DATA) {
			_loaded[r.index].failed = true;
			++_stats.loadFailures;
		} else {
			// Out of memory though the budget had room: the memory is in pieces. Free the farthest chunk
			// there is (if it is farther than this one) and try again in a couple of frames; if there is
			// none, wait a while instead of reading from the card again every frame.
			++_stats.allocRejects;
			if (_ahead) _ahead->relieve(400);
			// The loader's own malloc failed (the ordinary heap): freeing a chunk does not give that back, and the ground the
			// player stands on must not go for it. Wait a little instead.
			const int victim = jobNoMemory ? -1 : pickVictim(camera, priority(r.index, distanceTo(r.index, camera), camera));
			if (victim >= 0) {
				unloadChunk(u32(victim));
				++_stats.evictions;
				_loaded[r.index].retryAt = _frame + 2;
			} else {
				_loaded[r.index].retryAt = _frame + (jobNoMemory ? 12 : 30);
			}
		}
	}

	// 2. New wishes, nearest first. Only a couple at a time, so that what is
	// being read is still what is wanted when it arrives.
	const u32 maxInFlight = _cfg.maxInFlight > 0 ? _cfg.maxInFlight : 1;
	for (u32 n = 0; n < pending && _chunksInFlight < maxInFlight; ++n) {
		sortNearest(n, pending);
		const u32 index = _order[n];
		Loaded& l = _loaded[index];
		if (l.mesh || l.requested || l.failed || _frame < l.retryAt) continue;
		const u32 need = meshBytes(_chunks[index]);
		if (_stats.residentBytes + _inFlightBytes + need > budget() && !makeRoom(camera, _orderKey[n], need, _inFlightBytes)) {
			countReject(index);
			break; // everything else is farther away
		}
		LoadJob job;
		if (!chunkJob(index, job)) {
			l.failed = true;
			++_stats.loadFailures;
			continue;
		}
		if (!_loader.submit(job)) break;
		l.requested = true;
		++_chunksInFlight;
		_inFlightBytes += need;
	}

	// 2b. The chunks after those: their bytes come off the card now, while the loader is busy with collision grids,
	// so that their jobs find them waiting. Only what the budget has room for as it is (no point in reading what
	// would be turned away).
	if (_ahead && _ahead->running() && _ahead->enabled()) {
		u32 asked = 0, spare = _stats.residentBytes + _inFlightBytes;
		for (u32 n = 0; n < pending && asked < _cfg.readAheadChunks; ++n) {
			sortNearest(n, pending);
			const u32 index = _order[n];
			const Loaded& l = _loaded[index];
			if (l.mesh || l.requested || l.failed) continue;
			const u32 need = meshBytes(_chunks[index]);
			if (spare + need > budget()) break; // (everything farther is no nearer to fitting)
			spare += need;
			_ahead->request(_chunks[index].entryHash);
			++asked;
		}
	}

	// 3. Textures of the chunks that have arrived.
	if (_texturesWaiting && _frame >= _textureRetryAt) {
		for (u32 i = 0; i < _hdr.textureCount && _loader.outstanding() < StreamLoader::CAPACITY; ++i) {
			TexSlot& s = _tex[i];
			if (!s.waiting || s.requested) continue;
			LoadJob job;
			if (!textureJob(i, job)) {
				s.failed = true;
				++_stats.loadFailures;
				setWaiting(s, false);
				continue;
			}
			if (!_loader.submit(job)) break;
			s.requested = true;
		}
	}
}

void World::preload(Vec3 camera) {
	if (!_pak) return;
	// Whatever the loader is busy with is about to be loaded right here.
	if (_loader.running()) {
		_loader.cancelAll();
		for (u32 i = 0; i < _hdr.chunkCount; ++i) _loaded[i].requested = false;
		for (u32 i = 0; i < _hdr.textureCount; ++i) _tex[i].requested = false;
		_chunksInFlight = 0;
		_inFlightBytes = 0;
	}
	const u32 saved = _cfg.maxLoadsPerFrame;
	_cfg.maxLoadsPerFrame = 0xFFFFFFFFu;
	_immediate = true;
	update(camera);
	for (u32 i = 0; i < _hdr.textureCount && _texturesWaiting; ++i)
		if (_tex[i].waiting) loadTextureNow(i);
	_immediate = false;
	_cfg.maxLoadsPerFrame = saved;
	_stats.texturesWaiting = _texturesWaiting;
}

#ifdef G3DS_OPENGOTHIC_RUNTIME
// The OpenGothic runtime answers collision through its own World and
// WorldCollisionCache; the Legacy renderer's g3::World has no colliders.
bool World::rayDown(Vec3, float, float&, Vec3&, u8*, u8*) const { return false; }
bool World::waterBelow(Vec3, float, float&, float*) const { return false; }
bool World::pushSphere(Vec3&, float) const { return false; }
bool World::boxFree(const float[3], const float[3]) const { return true; }
#else
bool World::rayDown(Vec3 from, float maxDrop, float& hitY, Vec3& normal, u8* light, u8* group) const {
	bool found = false;
	float best = from.y - maxDrop;
	for (u32 k = 0; k < _stats.chunksLoaded; ++k) {
		const u32 i = _resident[k];
		const ChunkInfo& ci = _chunks[i];
		if (from.x < ci.bbMin[0] || from.x > ci.bbMax[0] || from.z < ci.bbMin[2] || from.z > ci.bbMax[2]) continue;
		if (from.y < ci.bbMin[1] || best > ci.bbMax[1]) continue;
		float y;
		Vec3 n;
		u8 l[4] = {255, 255, 255, 255};
		u8 g = 0;
		// Each chunk only needs to beat the best hit so far.
		if (_loaded[i].collider.rayDown(from, from.y - best, y, n, light ? l : nullptr, group ? &g : nullptr) && y >= best) {
			best = y;
			hitY = y;
			normal = n;
			if (light) memcpy(light, l, 4);
			if (group) *group = g;
			found = true;
		}
	}
	// A lift's floor, a drawbridge, a shut door.
	if (_dynamic) {
		float y;
		Vec3 n;
		if (_dynamic->rayDown(from, from.y - best, y, n) && y >= best) {
			hitY = y;
			normal = n;
			if (light) light[0] = light[1] = light[2] = 180, light[3] = 255;
			if (group) *group = 0;
			found = true;
		}
	}
	return found;
}

bool World::waterBelow(Vec3 from, float maxDrop, float& surfaceY, float* waveWeight) const {
	bool found = false;
	float best = from.y - maxDrop;
	for (u32 k = 0; k < _stats.chunksLoaded; ++k) {
		const u32 i = _resident[k];
		if (!_loaded[i].water.triangleCount) continue;
		const ChunkInfo& ci = _chunks[i];
		if (from.x < ci.bbMin[0] || from.x > ci.bbMax[0] || from.z < ci.bbMin[2] || from.z > ci.bbMax[2]) continue;
		float y;
		Vec3 n;
		float weight = 0.0f;
		if (_loaded[i].water.rayDown(from, from.y - best, y, n, nullptr, nullptr, &weight) && y >= best) {
			best = y;
			if (waveWeight) *waveWeight = weight;
			surfaceY = y;
			found = true;
		}
	}
	return found;
}

bool World::pushSphere(Vec3& center, float radius) const {
	bool moved = false;
	for (u32 k = 0; k < _stats.chunksLoaded; ++k) {
		const u32 i = _resident[k];
		const ChunkInfo& ci = _chunks[i];
		if (center.x + radius < ci.bbMin[0] || center.x - radius > ci.bbMax[0] || center.y + radius < ci.bbMin[1] ||
		    center.y - radius > ci.bbMax[1] || center.z + radius < ci.bbMin[2] || center.z - radius > ci.bbMax[2])
			continue;
		moved = _loaded[i].collider.pushSphere(center, radius) || moved;
	}
	if (_dynamic) moved = _dynamic->pushSphere(center, radius) || moved;
	return moved;
}

bool World::boxFree(const float mn[3], const float mx[3]) const {
	for (u32 k = 0; k < _stats.chunksLoaded; ++k) {
		const u32 i = _resident[k];
		const ChunkInfo& ci = _chunks[i];
		if (mx[0] < ci.bbMin[0] || mn[0] > ci.bbMax[0] || mx[1] < ci.bbMin[1] || mn[1] > ci.bbMax[1] || mx[2] < ci.bbMin[2] ||
		    mn[2] > ci.bbMax[2])
			continue;
		if (!_loaded[i].collider.boxFree(mn, mx)) return false;
	}
	return !_dynamic || !_dynamic->boxTouches(mn, mx);
}
#endif

bool World::lineFree(Vec3 a, Vec3 b, float radius) const {
	const float mn[3] = {min(a.x, b.x) - radius, min(a.y, b.y) - radius, min(a.z, b.z) - radius};
	const float mx[3] = {max(a.x, b.x) + radius, max(a.y, b.y) + radius, max(a.z, b.z) + radius};
	if (boxFree(mn, mx)) return true;
	// Steps of 1.5 radii: a wall between two of them is at most 0.75 radii
	// from the nearer one, so it touches that sphere.
	const Vec3 d = b - a;
	const float len = length(d);
	const int steps = clamp(int(len / (radius * 1.5f)) + 1, 1, 400);
	for (int i = 0; i <= steps; ++i) {
		Vec3 c = a + d * (float(i) / float(steps));
		if (pushSphere(c, radius)) return false;
	}
	return true;
}

#ifdef G3DS_OPENGOTHIC_RUNTIME
bool World::sightFree(Vec3, Vec3) const { return true; }
bool World::sightBlocked(Vec3, Vec3) const { return false; }
#else
bool World::sightFree(Vec3 a, Vec3 b) const {
	const float mn[3] = {min(a.x, b.x), min(a.y, b.y), min(a.z, b.z)};
	const float mx[3] = {max(a.x, b.x), max(a.y, b.y), max(a.z, b.z)};
	for (u32 k = 0; k < _stats.chunksLoaded; ++k) {
		const u32 i = _resident[k];
		const ChunkInfo& ci = _chunks[i];
		if (mx[0] < ci.bbMin[0] || mn[0] > ci.bbMax[0] || mx[1] < ci.bbMin[1] || mn[1] > ci.bbMax[1] || mx[2] < ci.bbMin[2] ||
		    mn[2] > ci.bbMax[2])
			continue;
		if (_loaded[i].collider.segmentBlocked(a, b, false)) return false;
	}
	return !_dynamic || !_dynamic->segmentHits(a, b);
}

bool World::sightBlocked(Vec3 a, Vec3 b) const {
	const float mn[3] = {min(a.x, b.x), min(a.y, b.y), min(a.z, b.z)};
	const float mx[3] = {max(a.x, b.x), max(a.y, b.y), max(a.z, b.z)};
	for (u32 k = 0; k < _stats.chunksLoaded; ++k) {
		const u32 i = _resident[k];
		if (chunkTier(i) != 0) continue; // medium and small objects: they hide too little of a person
		const ChunkInfo& ci = _chunks[i];
		if (mx[0] < ci.bbMin[0] || mn[0] > ci.bbMax[0] || mx[1] < ci.bbMin[1] || mn[1] > ci.bbMax[1] || mx[2] < ci.bbMin[2] ||
		    mn[2] > ci.bbMax[2])
			continue;
		if (_loaded[i].collider.segmentBlocked(a, b)) return true;
	}
	return _dynamic && _dynamic->segmentHits(a, b);
}
#endif

u32 World::plantBoxes(Vec3 around, float radius, float minHeight, PlantBox* out, u32 max) const {
	const u16 want = hasWind() ? u16(MATF_WIND) : u16(MATF_ALPHA_TEST);
	u32 n = 0;
	for (u32 k = 0; k < _stats.chunksLoaded && n < max; ++k) {
		const u32 i = _resident[k];
		const Loaded& l = _loaded[i];
		if (!l.mesh || !l.batches) continue;
		const ChunkInfo& ci = _chunks[i];
		const float cx = clamp(around.x, ci.bbMin[0], ci.bbMax[0]), cz = clamp(around.z, ci.bbMin[2], ci.bbMax[2]);
		if ((cx - around.x) * (cx - around.x) + (cz - around.z) * (cz - around.z) > radius * radius) continue;
		for (u32 b = 0; b < l.batchCount && n < max; ++b) {
			const Batch& batch = l.batches[b];
			const u16 flags = _materials[batch.material].flags;
			if (!(flags & want) || (flags & (MATF_WATER | MATF_TRANSLUCENT)) || batch.lodMode == BATCH_LOD_FAR_ONLY) continue;
			if (batch.bbMax[1] - batch.bbMin[1] < minHeight) continue;
			const float bx = (batch.bbMin[0] + batch.bbMax[0]) * 0.5f - around.x, bz = (batch.bbMin[2] + batch.bbMax[2]) * 0.5f - around.z;
			if (bx * bx + bz * bz > radius * radius) continue;
			PlantBox& o = out[n++];
			memcpy(o.bbMin, batch.bbMin, sizeof(o.bbMin));
			memcpy(o.bbMax, batch.bbMax, sizeof(o.bbMax));
		}
	}
	return n;
}

const WorldPortal* World::portalAt(Vec3 p) const {
	for (u32 i = 0; i < _hdr.portalCount; ++i) {
		const WorldPortal& q = _portals[i];
		if (p.x >= q.bbMin[0] && p.x <= q.bbMax[0] && p.y >= q.bbMin[1] && p.y <= q.bbMax[1] && p.z >= q.bbMin[2] &&
		    p.z <= q.bbMax[2])
			return &q;
	}
	return nullptr;
}

// debug.txt `noladderinfo` (fix139): the table is not read, the ladders are climbed by their boxes.
bool gLadderInfoWanted = true;
void setLadderInfoWanted(bool on) { gLadderInfoWanted = on; }
// debug.txt `ladderunused` (fix140): the table is read, but World::ladderInfo says nothing (reading vs using).
bool gLadderInfoUsed = true;
void setLadderInfoUsed(bool on) { gLadderInfoUsed = on; }

// What the bake knew of the ladders themselves ("world/<name>/ladderinfo"); an archive without it climbs the boxes.
void World::loadLadderInfo() {
	free(_ladderInfo);
	_ladderInfo = nullptr;
	if (!gLadderInfoWanted) return;
	if (!_pak || !_hdr.ladderCount) return;
	const PakEntry* w = _pak->find(_entryHash);
	if (!w) return;
	char name[128];
	snprintf(name, sizeof(name), "%s/ladderinfo", _pak->name(*w));
	const PakEntry* e = _pak->find(name);
	if (!e || e->size != sizeof(LadderInfoHeader) + u64(_hdr.ladderCount) * sizeof(LadderInfo)) return;
	u8* blob = static_cast<u8*>(_pak->readAlloc(*e));
	if (!blob) return;
	LadderInfoHeader h;
	memcpy(&h, blob, sizeof(h));
	bool ok = h.magic == LADDERINFO_MAGIC && h.version == LADDERINFO_VERSION && h.count == _hdr.ladderCount;
	LadderInfo* info = ok ? static_cast<LadderInfo*>(malloc(size_t(h.count) * sizeof(LadderInfo))) : nullptr;
	if (info) {
		memcpy(info, blob + sizeof(h), size_t(h.count) * sizeof(LadderInfo));
		for (u32 i = 0; i < h.count; ++i) {
			LadderInfo& l = info[i];
			bool good = l.halfWidth > 0.0f && l.halfWidth < 1000.0f && l.halfDepth >= 0.0f && l.halfDepth < 1000.0f && l.head[1] > l.foot[1];
			for (int a = 0; a < 3 && good; ++a) good = isfinite(l.foot[a]) && isfinite(l.head[a]);
			const float n = l.normal[0] * l.normal[0] + l.normal[1] * l.normal[1];
			good = good && n > 0.8f && n < 1.2f;
			if (!good) l.halfWidth = 0.0f; // (says nothing: the box)
			if (l.side > 1 || l.side < -1) l.side = 0;
		}
		_ladderInfo = info;
	}
	free(blob);
}

const WorldLadder* World::ladderAt(Vec3 p) const {
	for (u32 i = 0; i < _hdr.ladderCount; ++i) {
		const WorldLadder& q = _ladders[i];
		if (p.x >= q.bbMin[0] && p.x <= q.bbMax[0] && p.y >= q.bbMin[1] && p.y <= q.bbMax[1] && p.z >= q.bbMin[2] &&
		    p.z <= q.bbMax[2])
			return &q;
	}
	return nullptr;
}

// Every texture of the full batches of a box is in (or will never come).
bool World::clusterTexturesThere(const Loaded& l, u32 cluster) const {
	for (u32 b = 0; b < l.batchCount; ++b) {
		const Batch& batch = l.batches[b];
		if (batch.cluster != cluster || batch.lodMode == BATCH_LOD_FAR_ONLY) continue;
		const WorldMaterial& m = _materials[batch.material];
		if (m.flags & (MATF_NO_TEXTURE | MATF_WATER)) continue;
		const TexSlot& slot = _tex[m.texture];
		if (!slot.tex && !slot.failed) return false;
	}
	return true;
}

// How far the farthest point of a box is from `c`.
static float aabbFarDistance(const float mn[3], const float mx[3], Vec3 c) {
	const float dx = max(c.x - mn[0], mx[0] - c.x), dy = max(c.y - mn[1], mx[1] - c.y), dz = max(c.z - mn[2], mx[2] - c.z);
	return sqrtf(dx * dx + dy * dy + dz * dz);
}

static float aabbFarDistanceSq(const float mn[3], const float mx[3], Vec3 c) {
	const float dx = max(c.x - mn[0], mx[0] - c.x), dy = max(c.y - mn[1], mx[1] - c.y), dz = max(c.z - mn[2], mx[2] - c.z);
	return dx * dx + dy * dy + dz * dz;
}

// Looks at the boxes of a chunk once; drawBatches() then knows of most
// batches what to do without looking at them.
void World::classify(const Loaded& l, u32 index, bool count) {
	for (u32 c = 0; c < l.clusterCount; ++c) {
		Cluster& k = l.clusters[c];
		if (k.bbMin[0] > k.bbMax[0]) {
			_clusterState[c] = CLUSTER_OUT; // nothing in it
			if (!_reflMode) {
				k.stateCache = CLUSTER_OUT;
				k.nearCache = 0.0f;
				k.farCache = 0.0f;
				k.cacheFrame = _drawFrame;
			}
			continue;
		}
		// Hidden from the camera's cell (the baked table) counts as out of view.
		const bool hidden = _visRow && visHidden(index, c);
		_stats.clustersHidden += count && hidden;
		const float cx = (k.bbMin[0] + k.bbMax[0]) * 0.5f;
		const float cy = (k.bbMin[1] + k.bbMax[1]) * 0.5f;
		const float cz = (k.bbMin[2] + k.bbMax[2]) * 0.5f;
		const float ex = (k.bbMax[0] - k.bbMin[0]) * 0.5f;
		const float ey = (k.bbMax[1] - k.bbMin[1]) * 0.5f;
		const float ez = (k.bbMax[2] - k.bbMin[2]) * 0.5f;
		int where = 1;
		if (hidden) {
			where = 0;
		} else if (_cfg.clusterCulling) {
			for (int i = 0; i < 6; ++i) {
				const float* pl = _frustum.p[i];
				const float dist = pl[0] * cx + pl[1] * cy + pl[2] * cz + pl[3];
				const float ext = std::fabs(pl[0]) * ex + std::fabs(pl[1]) * ey + std::fabs(pl[2]) * ez;
				if (dist + ext < 0.0f) { where = 0; break; }
				if (dist - ext < 0.0f) where = 2;
			}
		}
		_clusterState[c] = where == 0 ? u8(CLUSTER_OUT) : where == 1 ? u8(CLUSTER_IN) : u8(CLUSTER_PARTLY);
		_stats.clustersTested += count;
		_stats.clustersCulled += count && where == 0 && !hidden;
		// (Also out of view: whether its objects are within their distance is
		// kept up to date there too, so that turning the view finds them as
		// they should be, not dissolving in.)
		const float dx = std::fabs(_camera.x - cx), dy = std::fabs(_camera.y - cy), dz = std::fabs(_camera.z - cz);
		const float ndx = max(dx - ex, 0.0f), ndy = max(dy - ey, 0.0f), ndz = max(dz - ez, 0.0f);
		_clusterNear[c] = ndx * ndx + ndy * ndy + ndz * ndz;
		// Reflection uses the current LOD state, but must not advance or
		// retarget the main camera's transitions (including mixFrame).
		if (_reflMode) {
			if (where != 0) {
				const float fx = dx + ex, fy = dy + ey, fz = dz + ez;
				_clusterFar[c] = fx * fx + fy * fy + fz * fz;
			}
			continue;
		}
		k.stateCache = _clusterState[c];
		k.nearCache = _clusterNear[c];
		k.farCache = 0.0f;
		k.cacheFrame = _drawFrame;
		// Far enough from the camera for the stand-ins (a cluster's own distance: a chunk is 40 m wide).
		const float lodLimit = k.lod ? _cfg.lodDistance * _cfg.lodHysteresis : _cfg.lodDistance;
		bool wantLod = l.hasLod && _cfg.lodDistance > 0.0f && _clusterNear[c] > lodLimit * lodLimit;
		// Near enough for the full batches, but their textures have not come: the stand-ins stay (a chunk shows white, or
		// its mean colours, until then). At most a few seconds: a texture that never comes must not keep them for ever.
		if (l.hasLod && _cfg.lodDistance > 0.0f) {
			if (wantLod) {
				k.texOk = 0;
				k.holdFrames = 0;
			} else if (!k.texOk && k.mixFrame != _drawFrame) {
				if (clusterTexturesThere(l, c)) {
					k.texOk = 1;
				} else if (k.holdFrames < 240) {
					++k.holdFrames;
					wantLod = true;
				}
			} else if (!k.texOk && k.holdFrames > 0 && k.holdFrames < 240) {
				wantLod = true; // (a second classify() of the same frame: the same answer)
			}
		}
		k.lod = wantLod;
		_stats.lodChunks += count && k.lod;
		// The stand-ins and the full batches dissolve into each other (a chunk not drawn the frame before takes its state at once).
		if (k.mixFrame != _drawFrame) {
			k.mixFrame = _drawFrame;
			const int target = k.lod ? 255 : 0;
			if (_fadeStep >= 255 || l.drawnFrame + 1 != _drawFrame)
				k.lodMix = u8(target);
			else if (k.lodMix < target)
				k.lodMix = u8(min(int(k.lodMix) + _lodStep, 255));
			else if (k.lodMix > target)
				k.lodMix = u8(max(int(k.lodMix) - _lodStep, 0));
		}
		if (where == 0) continue;
		const float fx = dx + ex, fy = dy + ey, fz = dz + ez;
		_clusterFar[c] = fx * fx + fy * fy + fz * fz;
		k.farCache = _clusterFar[c];
	}
}

bool World::restoreClassified(const Loaded& l) {
	if (l.clusterCount == 0) return true;
	if (l.clusters[0].cacheFrame != _drawFrame) return false;
	for (u32 c = 0; c < l.clusterCount; ++c) {
		const Cluster& k = l.clusters[c];
		_clusterState[c] = k.stateCache;
		_clusterNear[c] = k.nearCache;
		_clusterFar[c] = k.farCache;
	}
	return true;
}

#ifdef __3DS__
namespace {
uint64_t gOgWdBatchCount = 0;
uint64_t gOgWdClassifyCycles = 0;
uint64_t gOgWdChunkCycles = 0;
uint64_t gOgWdSampSetupCycles = 0;
uint64_t gOgWdSampDrawCycles = 0;
uint64_t gOgWdSampChunkCycles = 0;
uint64_t gOgWdSampClassCycles = 0;
uint32_t gOgWdSampDraws = 0;
}
#endif

void World::drawBatches(Loaded& l, bool blended, int phase) {
#ifdef __3DS__
	gOgWdBatchCount += l.batchCount;
	const bool sampFlush = ((_drawFrame % 60u) == 1u);
#endif
	const u32 ms = _timeMs;
	float reachTab[DETAIL_COUNT][4];
	for (u32 d = 0; d < DETAIL_COUNT; ++d) {
		const float base = _cfg.detailDistance[d] * _cfg.detailScale;
		reachTab[d][0] = base;
		for (u32 b = 1; b < 4; ++b)
			reachTab[d][b] = (_cfg.sizePixels > 0.0f)
			    ? min(base, 2.0f * sizeBandRadius(u8(b)) * _cfg.focalPx / _cfg.sizePixels)
			    : base;
	}
	bool transformSet = false;
	// A chunk that was not drawn the frame before (it has just come into view,
	// or just been loaded) shows its objects as they are, without dissolving;
	// so does the translucent pass. (The second pass over a chunk takes the first one's answer.)
	bool snap;
	if (phase == 2) {
		snap = l.snapNow;
	} else {
		snap = blended || _fadeStep >= 255 || l.drawnFrame + 1 != _drawFrame;
		l.snapNow = snap;
		l.windBatches = 0;
		if (!blended && !_reflMode) l.drawnFrame = _drawFrame; // отражение не считается отрисовкой кадра
	}
	// The chunk as a whole may be dissolving at the draw distance: its batches share that, and merge as they would.
	const u8 edge = blended ? u8(255) : l.edgeShare;
	u8 runShown = edge;
	// A culled stretch this short between two runs of a material is drawn
	// along with them: a draw call costs the GPU about what 300 triangles do
	// (measured on the console: ~25 us a draw, ~0.07 ms per 1000 triangles),
	// and triangles out of view are clipped, which is cheaper still.
	const u32 bridge = 256 * 3;
	u32 runFirst = 0, runCount = 0, gap = 0, runMaterial = 0;
	// fix148: the lamps round the chunk (not for the translucent pass, nor for what sways: the full entry has none).
	const u32 kNoLamps = 0xFFFFFFFFu;
	u32 chunkLamps = 0, runLamps = kNoLamps;
	if (!blended && phase != 2 && _lamps && _lamps->lightsWorld()) {
		const ChunkInfo& ci = _chunks[u32(&l - _loaded)];
		chunkLamps = _lamps->touching(ci.bbMin, ci.bbMax);
		++_lampStamp;
	}
	auto lampsOf = [&](u32 c) -> u32 {
		if (!chunkLamps) return kNoLamps;
		if (_clusterLampStamp[c] != _lampStamp) {
			_clusterLampStamp[c] = _lampStamp;
			const Cluster& k = l.clusters[c];
			_clusterLamps[c] = _lamps->pick(k.bbMin, k.bbMax, chunkLamps);
		}
		return _clusterLamps[c];
	};
	auto flush = [&]() {
		gap = 0;
		if (!runCount) return;
#ifdef __3DS__
		const uint64_t sf0 = sampFlush ? svcGetSystemTick() : 0;
#endif
		if (!transformSet) {
			gfx::ChunkFx fx;
			fx.occlusion = _fxOcclusion;
			if (_windX != 0.0f || _windZ != 0.0f) {
				fx.windX = _windX;
				fx.windZ = _windZ;
				fx.windPhase = gfx::windPhaseAt(l.origin, _windSeconds, kWindWavesPerSecond);
			}
			fx.waterGrid = hasWaterGrid();
			if (_sun) {
				const u32 index = _resident[l.slot];
				if (gfx::Texture* mask = sunMaskFor(l, index)) {
					const SunChunk& sc = _sun[index];
					fx.sun = mask;
					fx.sunX0 = sc.x0;
					fx.sunZ0 = sc.z0;
					fx.sunScaleX = sc.scaleX;
					fx.sunScaleZ = sc.scaleZ;
					const CloudSlot* cs = _tex[sc.texture].cloud;
					if (_cloudsLive && cs && cs->ready) fx.sunDark = 1.0f; // (the mask holds the whole darkness: updateClouds)
				}
			}
			if (_waveHeight > 0.0f) {
				fx.waveA = gfx::wavePhaseAt(l.origin, _windSeconds, 0);
				fx.waveB = gfx::wavePhaseAt(l.origin, _windSeconds, 1);
				fx.waveC = gfx::wavePhaseAt(l.origin, _windSeconds, 2);
				fx.waveHeight = _waveHeight;
				fx.waveShade = _waveShade;
			}
			for (int c = 0; c < 3; ++c) {
				fx.waterSun[c] = _cfg.waterSun[c];
			}
			fx.waterGlint = _cfg.waterGlint;
			gfx::setChunkTransform(l.origin, l.posScale, l.uvScale, &fx);
			transformSet = true;
		}
		const WorldMaterial& m = _materials[runMaterial];
		_stats.windyDrawCalls += (m.flags & MATF_WIND) != 0 && (_windX != 0.0f || _windZ != 0.0f);
		if (_waveHeight > 0.0f && (m.flags & MATF_WATER) != 0) {
			++_stats.waveDrawCalls;
			_stats.waveTriangles += runCount / 3;
		}
		const u32 frame = (m.frameCount > 1 && m.frameMs) ? (ms / m.frameMs) % m.frameCount : 0;
		float offset[2] = {0, 0};
		for (int a = 0; a < 2; ++a) {
			if (!m.scroll[a]) continue;
			// Whole repeats are dropped in integers, so the scroll stays smooth
			// however long the game has been running.
			const u32 period = 4096u * 1000u; // scroll units * ms per repeat
			const u32 scrollPhase = u32((u64(ms) * u32(m.scroll[a] < 0 ? -m.scroll[a] : m.scroll[a])) % period);
			const float f = float(scrollPhase) / float(period);
			offset[a] = m.scroll[a] < 0 ? 1.0f - f : f;
		}
		gfx::Texture* tex = _tex[u32(m.texture) + frame].tex;
		// (A texture that has not arrived: the material's mean colour instead of white. Not for glass, glow, cut-outs and
		// water: their look comes from the texture's alpha.)
		if (!tex && m.average && !(m.flags & (MATF_BLEND | MATF_ADD | MATF_ALPHA_TEST | MATF_NO_TEXTURE))) tex = solidFor(m.average);
		gfx::setMaterial(tex, m.flags, float(m.opacity) * (1.0f / 255.0f), offset[0], offset[1]);
		if (!blended) gfx::setFade(float(runShown) * (1.0f / 255.0f));
		if (runLamps != kNoLamps && !(m.flags & MATF_WIND)) {
			gfx::LampSet set;
			_lamps->setFor(runLamps, set);
			gfx::setLamps(&set);
			++_stats.lampDrawCalls;
			_stats.lampTriangles += runCount / 3;
		} else {
			gfx::setLamps(nullptr);
		}
#ifdef __3DS__
		const uint64_t sd0 = sampFlush ? svcGetSystemTick() : 0;
#endif
		gfx::draw(l.mesh, runFirst, runCount);
#ifdef __3DS__
		if (sampFlush) {
			const uint64_t sd1 = svcGetSystemTick();
			gOgWdSampSetupCycles += sd0 - sf0;
			gOgWdSampDrawCycles  += sd1 - sd0;
			++gOgWdSampDraws;
		}
#endif
		++_stats.drawCalls;
		_stats.blendedDrawCalls += blended;
		_stats.trianglesDrawn += runCount / 3;
		runCount = 0;
	};
	for (u32 b = 0; b < l.batchCount; ++b) {
		Batch& batch = l.batches[b];
		const u16 bflags = _matFlags[batch.material];
		if (((bflags & MATF_TRANSLUCENT) != 0) != blended || batch.indexCount == 0) continue;
		// Отражение: воду не рисуем вовсе, равно как и то, что целиком под её
		// поверхностью (в зеркале видно только то, что над водой).
		if (_reflMode && ((bflags & MATF_WATER) || batch.bbMax[1] <= _reflWater)) continue;
		// What sways is drawn after everything else: on the console it is a different vertex shader, and a change
		// of shader between two draw calls costs more than the calls do.
		if (phase != 0 && ((bflags & MATF_WIND) != 0) != (phase == 2)) {
			l.windBatches += phase == 1;
			continue;
		}
		// A chunk far enough away shows its simplified stand-ins in place of the batches they replace.
		const u32 c = batch.cluster < l.clusterCount ? batch.cluster : 0u;
		// (Not dissolving - the translucent pass, or no dissolve at all - it is one or the other at once.)
		u8 lodShare = 255;
		if (batch.lodMode != BATCH_LOD_BOTH) {
			if (blended) {
				if (batch.lodMode != (l.clusters[c].lod ? BATCH_LOD_FAR_ONLY : BATCH_LOD_FULL_ONLY)) continue;
			} else {
				const u8 mix = l.clusters[c].lodMix;
				lodShare = batch.lodMode == BATCH_LOD_FAR_ONLY ? mix : u8(255 - mix);
				if (lodShare == 0) continue;
			}
		}
		bool visible = _clusterState[c] != CLUSTER_OUT;
		u8 shown = 255;
		if (batch.detail != DETAIL_ALWAYS && _clusterState[c] != CLUSTER_OUT) {
			// Too far for its size? Mostly the box's distance says so already.
			// What is drawn goes a little farther out than it comes in.
			const float limit = reachTab[batch.detail][batch.band];
			const float reach = batch.shown ? limit * _cfg.detailHysteresis : limit;
			const float reach2 = reach * reach;
			bool inRange = true;
			if ((batch.detail == DETAIL_SMALL && batch.layer >= _cfg.smallLayers) || _clusterNear[c] > reach2)
				inRange = false;
			else if (_clusterFar[c] > reach2) {
				const float dx = max(max(batch.bbMin[0] - _camera.x, _camera.x - batch.bbMax[0]), 0.0f);
				const float dy = max(max(batch.bbMin[1] - _camera.y, _camera.y - batch.bbMax[1]), 0.0f);
				const float dz = max(max(batch.bbMin[2] - _camera.z, _camera.z - batch.bbMax[2]), 0.0f);
				inRange = dx * dx + dy * dy + dz * dz <= reach2;
			}
			// (Counted where the size alone keeps it away: within its class's distance, beyond its band's.)
			const float detailLimit = _cfg.detailDistance[batch.detail] * _cfg.detailScale;
			if (!inRange && batch.band && batch.shown == 0 && _clusterNear[c] <= detailLimit * detailLimit &&
			    !(batch.detail == DETAIL_SMALL && batch.layer >= _cfg.smallLayers))
				++_stats.sizeCulled;
			const int target = inRange ? 255 : 0;
			if (_reflMode) {
				shown = u8(target);
			} else {
				if (snap)
					batch.shown = u8(target);
				else if (batch.shown < target)
					batch.shown = u8(min(int(batch.shown) + _fadeStep, 255));
				else if (batch.shown > target)
					batch.shown = u8(max(int(batch.shown) - _fadeStep, 0));
				shown = batch.shown;
			}
			visible = shown > 0;
		} else if (batch.detail != DETAIL_ALWAYS) {
			// Out of view: in or out at once, by the nearest point of the box.
			const float limit = reachTab[batch.detail][batch.band];
			const float lim = batch.shown ? limit * _cfg.detailHysteresis : limit;
			const bool thinned = batch.detail == DETAIL_SMALL && batch.layer >= _cfg.smallLayers;
			if (!_reflMode) batch.shown = !thinned && _clusterNear[c] <= lim * lim ? 255 : 0;
		}
		if (lodShare != 255) {
			shown = u8(int(shown) * int(lodShare) / 255);
			visible = visible && shown > 0;
		}
		// (Own dissolve and the chunk's together; `own` is what differs from the chunk's share.)
		const bool own = shown != 255;
		if (edge != 255 && !blended) {
			shown = u8(int(shown) * int(edge) / 255);
			visible = visible && shown > 0;
		}
		if (visible && _clusterState[c] == CLUSTER_PARTLY) visible = aabbInFrustum(_frustum, batch.bbMin, batch.bbMax);
		if (visible && !blended) {
			const u32 t = batch.indexCount / 3;
			_stats.trisByDetail[batch.detail & 3u] += t;
			const float nd2 = _clusterNear[c];
			_stats.trisByDist[nd2 < 1200.0f * 1200.0f ? 0 : nd2 < 2500.0f * 2500.0f ? 1 : 2] += t;
			if (batch.lodMode == BATCH_LOD_FAR_ONLY) _stats.lodTriangles += t;
		}
		const bool contiguous = runCount && batch.material == runMaterial && batch.firstIndex == runFirst + runCount + gap;
		if (!visible) {
			++_stats.batchesCulled;
			// (A culled stretch bridged over is drawn with the run's lamps.)
			if (contiguous && gap + batch.indexCount <= bridge)
				gap += batch.indexCount;
			else
				flush();
			continue;
		}
		const u32 lampKey = lampsOf(c);
		const bool follows = contiguous && lampKey == runLamps;
		if (own || (edge != 255 && shown != edge)) {
			// Dissolving: a draw call of its own.
			flush();
			runFirst = batch.firstIndex;
			runCount = batch.indexCount;
			runMaterial = batch.material;
			runLamps = lampKey;
			runShown = shown;
			flush();
			runShown = edge;
			++_stats.batchesFading;
			continue;
		}
		if (follows) {
			runCount += gap + batch.indexCount;
			gap = 0;
			++_stats.batchesMerged;
			continue;
		}
		flush();
		runFirst = batch.firstIndex;
		runCount = batch.indexCount;
		runMaterial = batch.material;
		runLamps = lampKey;
	}
	flush();
	gfx::setLamps(nullptr);
	if (edge != 255) gfx::setFade(1.0f);
	if (!blended) gfx::setFade(1.0f);
}

void World::draw(const Mat4& viewProj, Vec3 camera, u32 timeMs, bool reflection, float waterY) {
	if (reflection) {
		if (!_pak) return;
		// Отражение — вторая отрисовка внутри того же кадра: растворение и
		// статистику главного прохода сохраняем и возвращаем; воду и то,
		// что целиком под ней, отсекает drawBatches.
		const WorldStats st = _stats;
		const u32 frame = _drawFrame;
		const u32 lastMs = _lastDrawMs;
		const int fadeStep = _fadeStep;
		const int lodStep = _lodStep;
		// The mirror pass draws at the main pass's draw distance. fix238's
		// 70 m cap is removed on request: the far shore was visibly missing
		// from the reflection.
		_reflMode = true;
		_reflWater = waterY;

		draw(viewProj, camera, timeMs);

		_reflMode = false;
		_stats = st;
		_drawFrame = frame;
		_lastDrawMs = lastMs;
		_fadeStep = fadeStep;
		_lodStep = lodStep;
		return;
	}

	_stats.chunksDrawn = 0;
	_stats.chunksEdgeFading = 0;
	_stats.drawCalls = 0;
	_stats.blendedDrawCalls = 0;
	_stats.windyDrawCalls = 0;
	_stats.waveDrawCalls = 0;
	_stats.waveTriangles = 0;
	_stats.lampDrawCalls = 0;
	_stats.lampTriangles = 0;
	_stats.batchesCulled = 0;
	_stats.sizeCulled = 0;
	_stats.batchesMerged = 0;
	_stats.batchesFading = 0;
	_stats.trianglesDrawn = 0;
	_stats.trianglesInChunks = 0;
	for (int i = 0; i < 3; ++i) _stats.trisByDetail[i] = _stats.trisByDist[i] = 0;
	_stats.lodChunks = _stats.lodTriangles = 0;
	_stats.clustersTested = 0;
	_stats.clustersCulled = 0;
	_stats.farDrawCalls = 0;
	_stats.farTriangles = 0;
	_stats.farTiles = 0;
	_stats.farSeams = 0;
	_stats.chunksHidden = 0;
	_stats.clustersHidden = 0;
	_visible = 0;
	if (!_pak) return;
#ifdef __3DS__
	const double wt0 = sys::timeMs();
#endif
	updateVisibility(camera);
#ifdef __3DS__
	const double wtVis = sys::timeMs();
#endif

	_frustum = frustumFromViewProj(viewProj);
	const Frustum whole = _frustum;
	// With the far layer the fog ends farther out than the chunks are drawn:
	// a chunk in reach is drawn to its end (the far layer leaves out all of
	// it, not a part).
	const float chunkReach = drawReach() + (farActive() ? _hdr.chunkSize * 1.5f : 0.0f);
	// The far plane is where the fog ends (the draw distance): what lies
	// wholly behind it has the fog's colour all over and need not be drawn.
	// (The projection's own far plane is further out, to leave room for the
	// boxes that straddle this one.)
	{
		float* nearPlane = _frustum.p[4];
		const float len = sqrtf(nearPlane[0] * nearPlane[0] + nearPlane[1] * nearPlane[1] + nearPlane[2] * nearPlane[2]);
		if (len > 0.0f && _cfg.clusterCulling) {
			const float ahead[3] = {nearPlane[0] / len, nearPlane[1] / len, nearPlane[2] / len};
			float* farPlane = _frustum.p[5];
			farPlane[0] = -ahead[0];
			farPlane[1] = -ahead[1];
			farPlane[2] = -ahead[2];
			farPlane[3] = ahead[0] * camera.x + ahead[1] * camera.y + ahead[2] * camera.z + chunkReach;
		}
	}
	_camera = camera;
	// How far the objects that dissolve get this frame. (A long pause - the
	// first frame, a world switch - finishes them; so does a frame of the same
	// moment again, a still picture.)
	const u32 sinceMs = timeMs - _lastDrawMs;
	if (_cfg.fadeMs <= 0.0f || !gfx::fadeSupported() || _drawFrame == 1 || sinceMs == 0 || sinceMs > 250)
		_fadeStep = 255;
	else
		_fadeStep = clamp(int(float(sinceMs) * 255.0f / _cfg.fadeMs + 0.5f), 1, 255);
	_lodStep = _fadeStep >= 255 ? 255 : clamp(int(float(_fadeStep) * _cfg.fadeMs / max(_cfg.lodFadeMs, 1.0f) + 0.5f), 1, 255);
	_lastDrawMs = timeMs;
	++_drawFrame;
	_timeMs = timeMs;
	// Graphics+: as strong as asked, where the world has it. The wind comes
	// in gusts: two slow waves of different length make it uneven.
	_fxOcclusion = hasOcclusion() ? clamp(_cfg.occlusion, 0.0f, 1.0f) : 0.0f;
	_windX = _windZ = 0.0f;
	_windSeconds = double(timeMs) * 0.001;
	_waveHeight = hasWaterGrid() ? clamp(_cfg.waves, 0.0f, 60.0f) : 0.0f;
	_waveShade = 0.10f + 0.0065f * _waveHeight;
	_pushX = _pushZ = 0.0f;
	if (_cfg.wind > 0.0f) { // (the grass sways even in a world baked without --wind: it carries its own sway)
		const double t = _windSeconds;
		const float gust = 0.75f + 0.25f * float(sin(t * 0.31) * sin(t * 0.17 + 1.3));
		// (kWindGain: the sway the baker gives - a tree's crown 4..20 cm, a bush's 2..10 - is what a big screen shows; on the
		// 3DS's 400x240 it was a sway of 2..8 cm in clear weather, nothing to see. Three and a half times that reads as wind.)
		constexpr float kWindGain = 3.5f;
		const float push = clamp(_cfg.wind * _cfg.windWeather * kWindGain, 0.0f, 7.0f) * WORLD_WIND_UNIT * gust;
		_pushX = push * 0.8f;
		_pushZ = push * 0.6f;
		if (hasWind()) {
			_windX = _pushX;
			_windZ = _pushZ;
		}
	}
	u32 n = 0;
	for (u32 r = 0; r < _stats.chunksLoaded; ++r) {
		const u32 i = _resident[r];
		const float d = distanceTo(i, camera);
		if (d > drawReach() || !aabbInFrustum(_frustum, _chunks[i].bbMin, _chunks[i].bbMax)) continue;
		if (_visRow && _visAllHidden[i]) {
			++_stats.chunksHidden;
			continue;
		}
		// Insertion sort, front to back, so the depth test rejects hidden pixels early.
		u32 k = n++;
		while (k > 0 && _orderKey[k - 1] > d) {
			_order[k] = _order[k - 1];
			_orderKey[k] = _orderKey[k - 1];
			--k;
		}
		_order[k] = i;
		_orderKey[k] = d;
	}
	_visible = n;
#ifdef __3DS__
	const double wtSort = sys::timeMs();
	uint64_t wtBatch0 = gOgWdBatchCount;
#endif

	const bool sampFrame = ((_drawFrame % 60u) == 1u);
#ifdef __3DS__
	if (sampFrame) {
		gOgWdSampSetupCycles = gOgWdSampDrawCycles = gOgWdSampChunkCycles = gOgWdSampClassCycles = 0;
		gOgWdSampDraws = 0;
	}
#endif
	const float band = edgeBand();
	for (u32 k = 0; k < n; ++k) {
		Loaded& l = _loaded[_order[k]];
		l.edgeShare = 255;
		if (band > 0.0f) {
			const float left = _cfg.drawDistance - _orderKey[k];
			if (left < band) l.edgeShare = u8(clamp(left / band, 0.0f, 1.0f) * 255.0f);
		}
		_stats.chunksEdgeFading += l.edgeShare != 255;
#ifdef __3DS__
		const uint64_t ct0 = svcGetSystemTick();
#endif
		classify(l, _order[k], true);
#ifdef __3DS__
		const uint64_t ct1 = svcGetSystemTick();
		gOgWdClassifyCycles += ct1 - ct0;
		if (sampFrame) gOgWdSampClassCycles += ct1 - ct0;
		const uint64_t bt0 = svcGetSystemTick();
#endif
		drawBatches(l, false, 1);
#ifdef __3DS__
		const uint64_t bt1 = svcGetSystemTick();
		gOgWdChunkCycles += bt1 - bt0;
		if (sampFrame) gOgWdSampChunkCycles += bt1 - bt0;
#endif
		++_stats.chunksDrawn;
		_stats.trianglesInChunks += l.triangles;
	}
	// The colour-only far layer has no material flags to exclude its water.
	// Stage 1 reflects resident geometry only, rather than reflecting water into itself.
#ifdef __3DS__
	const double wtPass1 = sys::timeMs();
#endif
	if (!_reflMode && farActive()) drawFar(whole);
#ifdef __3DS__
	const double wtFar = sys::timeMs();
#endif
	for (u32 k = 0; k < n; ++k) {
		Loaded& l = _loaded[_order[k]];
		if (!l.windBatches) continue;
		// The shared cluster arrays still hold the last chunk of the first pass: restore this one's cached state.
		if (!restoreClassified(l)) classify(l, _order[k], false);
		drawBatches(l, false, 2);
	}
#ifdef __3DS__
	const double wtEnd = sys::timeMs();
	if (!_reflMode) {
		static double aVis=0, aSort=0, aP1=0, aWind=0, aFar=0, aAll=0;
		static uint32_t aN=0;
		static uint64_t aBatches=0, aClassCyc=0, aChunkCyc=0;
		static uint64_t aChunks=0, aDC=0, aCull=0, aMerge=0, aLamp=0, aFade=0, aSizeCull=0, aClusters=0, aClCull=0;
		aVis += wtVis-wt0; aSort += wtSort-wtVis; aP1 += wtPass1-wtSort;
		aWind += wtEnd-wtFar; aFar += wtFar-wtPass1;
		aChunks += _stats.chunksDrawn; aDC += _stats.drawCalls;
		aCull += _stats.batchesCulled; aMerge += _stats.batchesMerged;
		aLamp += _stats.lampDrawCalls; aFade += _stats.batchesFading; aSizeCull += _stats.sizeCulled;
		aClusters += _stats.clustersTested; aClCull += _stats.clustersCulled;
		aBatches += gOgWdBatchCount-wtBatch0;
		aClassCyc += gOgWdClassifyCycles; aChunkCyc += gOgWdChunkCycles;
		gOgWdClassifyCycles = gOgWdChunkCycles = 0;
		aAll += wtEnd-wt0;
		if (++aN >= 60) {
			const double inv = 1.0/double(aN);
			const double cyc = 1.0/(268000.0*double(aN));
			const double scyc = 1.0 / 268000.0;
			PortEngine::ogDiag("runtime.wdraw vis=%.2f sort=%.2f p1=%.2f wind=%.2f far=%.2f all=%.2f batches=%.0f chunk=%.2f classify=%.2f ch=%.0f dc=%.0f cull=%.0f merge=%.0f lamp=%.0f fade=%.0f scull=%.0f cl=%.0f clcull=%.0f sChunk=%.2f sClass=%.2f sSetup=%.2f sDraw=%.2f sN=%u",
			                   aVis*inv, aSort*inv, aP1*inv, aWind*inv, aFar*inv, aAll*inv,
			                   double(aBatches)*inv, double(aChunkCyc)*cyc, double(aClassCyc)*cyc,
			                   double(aChunks)*inv, double(aDC)*inv, double(aCull)*inv, double(aMerge)*inv,
			                   double(aLamp)*inv, double(aFade)*inv, double(aSizeCull)*inv,
			                   double(aClusters)*inv, double(aClCull)*inv,
			                   double(gOgWdSampChunkCycles)*scyc, double(gOgWdSampClassCycles)*scyc,
			                   double(gOgWdSampSetupCycles)*scyc, double(gOgWdSampDrawCycles)*scyc,
			                   unsigned(gOgWdSampDraws));
			aVis=aSort=aP1=aWind=aFar=aAll=0; aN=0; aBatches=0;
			aClassCyc=aChunkCyc=0;
			aChunks=aDC=aCull=aMerge=aLamp=aFade=aSizeCull=aClusters=aClCull=0;
		}
	}
#endif
}

void World::grassFx(const float origin[3], gfx::ChunkFx& fx) const {
	fx = gfx::ChunkFx {};
	if (_pushX == 0.0f && _pushZ == 0.0f) return;
	fx.windX = _pushX;
	fx.windZ = _pushZ;
	fx.windPhase = gfx::windPhaseAt(origin, _windSeconds, kWindWavesPerSecond);
}

bool World::farCovered(u32 firstChunk, u32 count) const {
	if (!count) return false;
	for (u32 k = 0; k < count; ++k) {
		const u32 c = _farRefs[firstChunk + k];
		// What draw() draws: loaded, and within the draw distance. (Without farFillNear a chunk within the draw distance
		// counts as drawn whether it is loaded or not: nothing coarse stands in for it.)
		if (distanceTo(c, _camera) > _cfg.drawDistance - edgeBand()) return false;
		if (!_loaded[c].mesh && _cfg.farFillNear) return false;
	}
	return true;
}

void World::drawFar(const Frustum& view) {
	// Out to the end of the fog, which is the far layer's reach.
	Frustum f = view;
	{
		float* nearPlane = f.p[4];
		const float len = sqrtf(nearPlane[0] * nearPlane[0] + nearPlane[1] * nearPlane[1] + nearPlane[2] * nearPlane[2]);
		if (len > 0.0f) {
			const float ahead[3] = {nearPlane[0] / len, nearPlane[1] / len, nearPlane[2] / len};
			float* farPlane = f.p[5];
			farPlane[0] = -ahead[0];
			farPlane[1] = -ahead[1];
			farPlane[2] = -ahead[2];
			farPlane[3] = ahead[0] * _camera.x + ahead[1] * _camera.y + ahead[2] * _camera.z + _cfg.farDistance;
		}
	}
	// Front to back, after the chunks (which hide most of what is near).
	u32 n = 0;
	for (u32 i = 0; i < _farTileCount; ++i) {
		const FarTile& t = _farTiles[i].t;
		if (!_farTiles[i].mesh) continue;
		const float d = aabbDistance(t.bbMin, t.bbMax, _camera);
		if (d > _cfg.farDistance || !aabbInFrustum(f, t.bbMin, t.bbMax)) continue;
		u32 k = n++;
		while (k > 0 && _farKey[k - 1] > d) {
			_farOrder[k] = _farOrder[k - 1];
			_farKey[k] = _farKey[k - 1];
			--k;
		}
		_farOrder[k] = i;
		_farKey[k] = d;
	}
	if (!n) return;
	// One flat colour per corner: no texture, no cut-outs, no fade.
	gfx::setMaterial(nullptr, 0);
	gfx::setFade(1.0f);
	for (u32 o = 0; o < n; ++o) {
		const FarTileRt& tile = _farTiles[_farOrder[o]];
		const FarTile& t = tile.t;
		bool transformSet = false, any = false;
		u32 runFirst = 0, runCount = 0;
		auto flush = [&]() {
			if (!runCount) return;
			if (!transformSet) {
				// A hair farther from the eye than it is (scaled about the eye:
				// the same pixels, a deeper depth), so that where it overlaps a
				// chunk drawn in full along their seam, the chunk is in front.
				const float push = 1.01f;
				const float origin[3] = {_camera.x + (t.origin[0] - _camera.x) * push, _camera.y + (t.origin[1] - _camera.y) * push,
				                         _camera.z + (t.origin[2] - _camera.z) * push};
				gfx::ChunkFx fx;
				fx.occlusion = _fxOcclusion; // (the vertices' w carries the cell's average occlusion)
				gfx::setChunkTransform(origin, t.posScale * push, 1.0f, &fx);
				transformSet = true;
			}
			gfx::draw(tile.mesh, runFirst, runCount);
			++_stats.farDrawCalls;
			++_stats.drawCalls;
			_stats.farTriangles += runCount / 3;
			any = true;
			runCount = 0;
		};
		for (u32 r = 0; r < t.rangeCount; ++r) {
			const FarRange& fr = _farRanges[t.firstRange + r];
			if (fr.seam) {
				// A seam: drawn where one of its cells is in full and the other is not.
				const bool a = farCovered(fr.firstChunk, fr.chunkCount), b = farCovered(fr.firstChunk + fr.chunkCount, fr.otherCount);
				flush();
				if (a == b || aabbDistance(fr.bbMin, fr.bbMax, _camera) > _cfg.farDistance || !aabbInFrustum(f, fr.bbMin, fr.bbMax))
					continue;
				runFirst = fr.firstIndex;
				runCount = fr.indexCount;
				gfx::setTwoSided(true);
				flush();
				gfx::setTwoSided(false);
				++_stats.farSeams;
				continue;
			}
			const bool draw = !farCovered(fr.firstChunk, fr.chunkCount) && aabbDistance(fr.bbMin, fr.bbMax, _camera) <= _cfg.farDistance &&
			                  aabbInFrustum(f, fr.bbMin, fr.bbMax);
			if (!draw) {
				flush();
				continue;
			}
			if (runCount && fr.firstIndex == runFirst + runCount) {
				runCount += fr.indexCount;
			} else {
				flush();
				runFirst = fr.firstIndex;
				runCount = fr.indexCount;
			}
		}
		flush();
		_stats.farTiles += any;
	}
}

void World::drawBlended() {
	// Back to front, so nearer water blends over farther water.
	for (u32 k = _visible; k-- > 0;) {
		Loaded& l = _loaded[_order[k]];
		if (!l.mesh || !l.hasBlended) continue;
		if (!restoreClassified(l)) classify(l, _order[k], false);
		drawBatches(l, true);
	}
}

gfx::Texture* World::solidFor(u16 rgb565) {
	// 4 bits a channel: few colours, so the table stays small.
	const u16 key = u16(rgb565 & 0xF79E); // (the 4 high bits of each channel, as far as 565 goes)
	for (u32 i = 0; i < 48; ++i)
		if (_solid[i] && _solidColour[i] == key) return _solid[i];
	const u32 at = _solidNext++ % 48;
	if (_solid[at]) return _solid[at]; // (full: some other colour's texture is better than a white one)
	const u8 r = u8(((key >> 11) & 31) << 3 | 4), g = u8(((key >> 5) & 63) << 2 | 2), b = u8((key & 31) << 3 | 4);
	TexHeader h;
	u8 data[32];
	texSolid(r, g, b, h, data);
	_solid[at] = gfx::textureCreate(h, data);
	_solidColour[at] = key;
	return _solid[at];
}

} // namespace g3
