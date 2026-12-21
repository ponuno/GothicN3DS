#include "model.h"

#include "g3ds/tex.h"
#include "g3ds/world.h"

#include <stdlib.h>
#include <string.h>

namespace g3 {

namespace {

bool modelNamesValid(const u8* blob, size_t size, const ModelHeader& h) {
	const size_t base = modelBlobSize(h);
	const size_t at = (base + 3u) & ~size_t(3);
	if (base > size || at > size || at - base >= 4u || size - at < sizeof(ModelNamesHeader)) return false;
	ModelNamesHeader nh {};
	memcpy(&nh, blob + at, sizeof(nh));
	if (nh.magic != MODEL_NAMES_MAGIC || nh.version != MODEL_NAMES_VERSION || nh.nodeCount != h.nodeCount ||
	    nh.clipCount != h.clipCount || nh.blendCount != h.blendCount || nh.stringBytes == 0)
		return false;
	const size_t words = size_t(nh.nodeCount) + nh.clipCount + 2u * size_t(nh.blendCount);
	if (words > (1u << 20)) return false;
	const size_t end = at + sizeof(nh) + words * 4u + nh.stringBytes;
	if (end != size) return false;
	const u8* pool = blob + at + sizeof(nh) + words * 4u;
	if (pool[0] != 0) return false;
	for (size_t i = 0; i < words; ++i) {
		u32 off = 0;
		memcpy(&off, blob + at + sizeof(nh) + i * 4u, sizeof(off));
		if (off >= nh.stringBytes) return false;
		size_t p = off;
		while (p < nh.stringBytes && pool[p] != 0) ++p;
		if (p >= nh.stringBytes) return false;
	}
	return true;
}

} // namespace

// ---- Clip ----

bool Clip::load(Pak& pak, u32 entryHash, u32 nodeCount) {
	release();
	const PakEntry* e = pak.find(entryHash);
	if (!e || e->type != ASSET_CLIP || e->size < sizeof(ClipHeader)) return false;
	u8* blob = static_cast<u8*>(pak.readAlloc(*e));
	if (!blob) return false;
	memcpy(&_h, blob, sizeof(_h));
	const bool hasMotion = (_h.flags & CLIPF_MOVES) != 0;
	const bool hasFight = (_h.flags & CLIPF_FIGHT) != 0;
	const bool hasSound = (_h.flags & CLIPF_SOUND) != 0;
	const u32 plainSize = clipBlobSize(_h.trackCount, _h.frameCount, hasMotion, hasFight);
	// (The sound block's count is the file's word: the size has to agree with it.)
	u32 sfxCount = 0;
	bool soundFits = !hasSound;
	if (hasSound && e->size >= plainSize + CLIP_SFX_BLOCK_HEAD) {
		memcpy(&sfxCount, blob + plainSize, sizeof(sfxCount));
		soundFits = sfxCount <= CLIP_SFX_MAX && e->size == plainSize + clipSfxSize(sfxCount);
	}
	bool ok = _h.magic == CLIP_MAGIC && _h.version == CLIP_VERSION && _h.trackCount > 0 && _h.frameCount > 0 &&
	          _h.fps > 0.0f && _h.trackCount <= MODEL_MAX_NODES && soundFits &&
	          (hasSound ? true : e->size == plainSize);
	const u8* tracks = blob + sizeof(ClipHeader);
	for (u32 t = 0; ok && t < _h.trackCount; ++t) ok = tracks[t] < nodeCount;
	if (!ok) {
		free(blob);
		_h = {};
		return false;
	}
	_blob = blob;
	_bytes = e->size;
	_tracks = tracks;
	// 2-byte aligned: the header and the padded track table are multiples of 4.
	_samples = reinterpret_cast<const ClipSample*>(tracks + clipTrackTableSize(_h.trackCount));
	_motion = nullptr;
	_rise = 0;
	if (hasMotion) {
		_motion = reinterpret_cast<const i16*>(blob + clipSamplesEnd(_h.trackCount, _h.frameCount));
		for (u32 f = 0; f < _h.frameCount; ++f) _rise = max(_rise, float(_motion[f * 3 + 1]) * _h.motionScale);
	}
	_fight = nullptr;
	if (hasFight) {
		_fight = reinterpret_cast<const ClipFight*>(blob + clipBlobSize(_h.trackCount, _h.frameCount, hasMotion, false));
		// (Counts beyond the table are the file's lie, not a reason to read past it.)
		ClipFight* f = const_cast<ClipFight*>(_fight);
		f->hits = u8(min<u32>(f->hits, CLIP_FIGHT_BLOWS));
		f->hitEnds = u8(min<u32>(f->hitEnds, CLIP_FIGHT_BLOWS));
		f->windows = u8(min<u32>(f->windows, CLIP_FIGHT_BLOWS));
	}
	_sfx = nullptr;
	_sfxCount = 0;
	if (hasSound && sfxCount > 0) {
		_sfx = reinterpret_cast<const ClipSfxEvent*>(blob + plainSize + CLIP_SFX_BLOCK_HEAD);
		_sfxCount = sfxCount;
		// (A name that runs to the end of its field has no end: give it one.)
		ClipSfxEvent* events = const_cast<ClipSfxEvent*>(_sfx);
		for (u32 i = 0; i < sfxCount; ++i) events[i].name[CLIP_SFX_NAME - 1] = 0;
	}
	return true;
}

Vec3 Clip::motionAt(u32 frame) const {
	const i16* m = _motion + size_t(frame) * 3;
	return Vec3 {float(m[0]), float(m[1]), float(m[2])} * _h.motionScale;
}

Vec3 Clip::motion(float time) const {
	if (!_motion || _h.frameCount < 2) return {0, 0, 0};
	const u32 last = _h.frameCount - 1;
	float f = max(time, 0.0f) * _h.fps;
	if (!loops()) {
		f = min(f, float(last));
		const u32 i = min(u32(f), last - 1);
		const Vec3 a = motionAt(i), b = motionAt(i + 1);
		return a + (b - a) * (f - float(i));
	}
	// A loop: the table covers the way from the first frame to the last; the
	// step from the last frame back into the first is taken at the clip's
	// average pace. Height is not travel: it comes back to where it was.
	const Vec3 whole = motionAt(last);
	Vec3 step = whole * (1.0f / float(last));
	step.y = 0;
	Vec3 pass = whole + step;
	pass.y = 0;
	const float passes = floorf(f / float(_h.frameCount));
	f -= passes * float(_h.frameCount);
	Vec3 at;
	if (f >= float(last)) {
		at = whole + step * (f - float(last));
		at.y = whole.y * (1.0f - (f - float(last)));
	} else {
		const u32 i = u32(f);
		const Vec3 a = motionAt(i), b = motionAt(i + 1);
		at = a + (b - a) * (f - float(i));
	}
	return at + pass * passes;
}

void Clip::release() {
	free(_blob);
	_blob = nullptr;
	_tracks = nullptr;
	_samples = nullptr;
	_motion = nullptr;
	_fight = nullptr;
	_sfx = nullptr;
	_sfxCount = 0;
	_rise = 0;
	_bytes = 0;
	_h = {};
}

float Clip::duration() const {
	if (!_blob) return 0.0f;
	// A loop's last frame leads back into its first.
	const u32 steps = loops() ? _h.frameCount : max<u32>(_h.frameCount, 2) - 1;
	return float(steps) / _h.fps;
}

void Clip::sample(float time, Pose& pose) const {
	if (!_blob) return;
	const u32 frames = _h.frameCount;
	float f = time * _h.fps;
	u32 i0, i1;
	float t;
	if (loops()) {
		f = fmodf(f, float(frames));
		if (f < 0) f += float(frames);
		i0 = min(u32(f), frames - 1);
		i1 = (i0 + 1) % frames;
		t = f - float(i0);
	} else {
		f = clamp(f, 0.0f, float(frames - 1));
		i0 = min(u32(f), frames - 1);
		i1 = min(i0 + 1, frames - 1);
		t = f - float(i0);
	}
	const ClipSample* a = _samples + size_t(i0) * _h.trackCount;
	const ClipSample* b = _samples + size_t(i1) * _h.trackCount;
	const float ps = _h.posScale;
	for (u32 k = 0; k < _h.trackCount; ++k) {
		const u32 node = _tracks[k];
		const Vec3 pa = {float(a[k].pos[0]) * ps, float(a[k].pos[1]) * ps, float(a[k].pos[2]) * ps};
		const Vec3 pb = {float(b[k].pos[0]) * ps, float(b[k].pos[1]) * ps, float(b[k].pos[2]) * ps};
		pose.pos[node] = pa + (pb - pa) * t;
		const Quat qa = {float(a[k].rot[0]), float(a[k].rot[1]), float(a[k].rot[2]), float(a[k].rot[3])};
		const Quat qb = {float(b[k].rot[0]), float(b[k].rot[1]), float(b[k].rot[2]), float(b[k].rot[3])};
		pose.rot[node] = quatNlerp(qa, qb, t); // normalises: the 1/32767 scale drops out
	}
}

// ---- TexturePool ----

gfx::Texture* TexturePool::acquire(Pak& pak, u32 entryHash) {
	if (!entryHash) return nullptr;
	for (u32 i = 0; i < _count; ++i)
		if (_slots[i].hash == entryHash) {
			++_slots[i].users;
			_slots[i].stamp = ++_clock;
			return _slots[i].texture;
		}
	if (_count == CAPACITY) {
		// Room: the texture that nobody has used for longest goes.
		int victim = -1;
		for (u32 i = 0; i < _count; ++i)
			if (_slots[i].users == 0 && (victim < 0 || _slots[i].stamp < _slots[victim].stamp)) victim = int(i);
		if (victim < 0) return nullptr;
		gfx::textureDestroy(_slots[victim].texture);
		_bytes -= _slots[victim].bytes;
		_slots[victim] = _slots[--_count];
	}
	const PakEntry* te = pak.find(entryHash);
	if (!te || te->type != ASSET_TEXTURE || te->size < sizeof(TexHeader)) return nullptr;
	u8* tb = static_cast<u8*>(pak.readAlloc(*te));
	if (!tb) return nullptr;
	TexHeader th;
	memcpy(&th, tb, sizeof(th));
	gfx::Texture* texture = texValidate(th, te->size - u32(sizeof(TexHeader))) ? gfx::textureCreate(th, tb + sizeof(TexHeader)) : nullptr;
	free(tb);
	if (!texture) return nullptr;
	_slots[_count++] = Slot {entryHash, 1, th.dataSize, texture, ++_clock};
	_bytes += th.dataSize;
	return texture;
}

void TexturePool::drop(gfx::Texture* texture) {
	if (!texture) return;
	for (u32 i = 0; i < _count; ++i) {
		if (_slots[i].texture != texture) continue;
		if (_slots[i].users > 0) --_slots[i].users;
		_slots[i].stamp = ++_clock;
		return;
	}
}

void TexturePool::release() {
	for (u32 i = 0; i < _count; ++i) gfx::textureDestroy(_slots[i].texture);
	_count = 0;
	_bytes = 0;
}

// ---- MeshPool ----

bool meshFitsParts(const WorldVertex* vertices, const u16* indices, u32 vertexCount, u32 indexCount, const ModelPart* parts, u32 partCount) {
	for (u32 i = 0; i < indexCount; ++i)
		if (indices[i] >= vertexCount) return false;
	// A vertex must not point past its part's palette.
	for (u32 i = 0; i < partCount; ++i) {
		if (parts[i].firstIndex > indexCount || parts[i].indexCount > indexCount - parts[i].firstIndex) return false;
		for (u32 k = 0; k < parts[i].indexCount; ++k) {
			const WorldVertex& v = vertices[indices[parts[i].firstIndex + k]];
			if (!(v.r % 3 == 0 && v.g % 3 == 0 && u32(v.r) / 3 < parts[i].boneCount && u32(v.g) / 3 < parts[i].boneCount)) return false;
		}
	}
	return true;
}

MeshPool::Slot* MeshPool::find(u32 hash) {
	for (u32 i = 0; i < _count; ++i)
		if (_slots[i].hash == hash) return &_slots[i];
	return nullptr;
}

// Lets the meshes nobody uses go, the longest unused first, until `room` more bytes fit in the idle budget
// (and a slot is free).
void MeshPool::evictIdle(u32 room) {
	while (_count > 0 && (_count == CAPACITY || _idleBytes + room > _idleBudget)) {
		int victim = -1;
		for (u32 i = 0; i < _count; ++i)
			if (_slots[i].users == 0 && !_slots[i].pinned && (victim < 0 || _slots[i].stamp < _slots[victim].stamp)) victim = int(i);
		if (victim < 0) return;
		gfx::meshDestroy(_slots[victim].mesh);
		_bytes -= _slots[victim].bytes;
		_idleBytes -= _slots[victim].bytes;
		_slots[victim] = _slots[--_count];
	}
}

gfx::Mesh* meshFromEntry(Pak& pak, u32 entryHash, const ModelPart* parts, u32 partCount, u32 vertexCount, u32 indexCount, u32* vertexOut,
                         u32* indexOut) {
	const PakEntry* e = pak.find(entryHash);
	if (!e || e->type != ASSET_MODEL || e->size < sizeof(MeshHeader)) return nullptr;
	u8* blob = static_cast<u8*>(pak.readAlloc(*e));
	if (!blob) return nullptr;
	MeshHeader mh;
	memcpy(&mh, blob, sizeof(mh));
	gfx::Mesh* mesh = nullptr;
	bool ok = mh.magic == MESH_MAGIC && mh.version == MESH_VERSION && mh.vertexCount > 0 && mh.vertexCount <= 65535 &&
	          mh.indexCount > 0 && mh.indexCount % 3 == 0 && e->size == meshBlobSize(mh.vertexCount, mh.indexCount) &&
	          (!vertexCount || (mh.vertexCount == vertexCount && mh.indexCount == indexCount));
	if (ok) {
		const WorldVertex* vertices = reinterpret_cast<const WorldVertex*>(blob + sizeof(MeshHeader));
		const u16* indices = reinterpret_cast<const u16*>(vertices + mh.vertexCount);
		ok = meshFitsParts(vertices, indices, mh.vertexCount, mh.indexCount, parts, partCount);
		if (ok) mesh = gfx::meshCreate(vertices, mh.vertexCount, indices, mh.indexCount);
	}
	free(blob);
	if (mesh) {
		if (vertexOut) *vertexOut = mh.vertexCount;
		if (indexOut) *indexOut = mh.indexCount;
	}
	return mesh;
}

gfx::Mesh* MeshPool::make(Pak& pak, u32 entryHash, const ModelPart* parts, u32 partCount, u32 vertexCount, u32 indexCount, bool pin) {
	u32 vc = 0, ic = 0;
	gfx::Mesh* mesh = meshFromEntry(pak, entryHash, parts, partCount, vertexCount, indexCount, &vc, &ic);
	if (!mesh) return nullptr;
	const u32 bytes = vc * 16u + ic * 2u;
	evictIdle(0);
	if (_count == CAPACITY) {
		gfx::meshDestroy(mesh);
		return nullptr;
	}
	_slots[_count++] = Slot {entryHash, pin ? 0u : 1u, bytes, vc, ic, ++_clock, pin, mesh};
	_bytes += bytes;
	++_reads;
	return mesh;
}

gfx::Mesh* MeshPool::acquire(Pak& pak, u32 entryHash, u32 vertexCount, u32 indexCount, const ModelPart* parts, u32 partCount) {
	if (!entryHash) return nullptr;
	if (Slot* s = find(entryHash)) {
		if (s->vertexCount != vertexCount || s->indexCount != indexCount) return nullptr;
		// (parts that do not fit the mesh are caught by the model's own bounds check on its part table)
		if (s->users == 0 && !s->pinned) _idleBytes -= s->bytes;
		++s->users;
		s->stamp = ++_clock;
		++_hits;
		return s->mesh;
	}
	return make(pak, entryHash, parts, partCount, vertexCount, indexCount, false);
}

bool MeshPool::warm(Pak& pak, u32 entryHash) {
	if (Slot* s = find(entryHash)) {
		if (!s->pinned) {
			if (s->users == 0) _idleBytes -= s->bytes;
			s->pinned = true;
		}
		return true;
	}
	return make(pak, entryHash, nullptr, 0, 0, 0, true) != nullptr;
}

void MeshPool::drop(gfx::Mesh* mesh) {
	if (!mesh) return;
	for (u32 i = 0; i < _count; ++i) {
		if (_slots[i].mesh != mesh) continue;
		if (_slots[i].users > 0 && --_slots[i].users == 0 && !_slots[i].pinned) {
			_idleBytes += _slots[i].bytes;
			_slots[i].stamp = ++_clock;
			evictIdle(0);
		}
		return;
	}
}

void MeshPool::release() {
	for (u32 i = 0; i < _count; ++i) gfx::meshDestroy(_slots[i].mesh);
	_count = 0;
	_bytes = _idleBytes = 0;
}

// ---- Model ----

bool Model::load(Pak& pak, const char* name) {
	char path[96];
	snprintf(path, sizeof(path), "model/%s", name);
	return loadEntry(pak, hashName(path));
}

bool Model::sameSkeleton(const Model& o) const {
	if (!_nodes || !o._nodes || _h.nodeCount != o._h.nodeCount) return false;
	for (u32 i = 0; i < _h.nodeCount; ++i)
		if (_nodes[i].parent != o._nodes[i].parent || _nodes[i].nameHash != o._nodes[i].nameHash) return false;
	return true;
}

u32 Model::clipBytes() const {
	u32 bytes = 0;
	for (u32 i = 0; i < _h.clipCount; ++i) bytes += _clips[i].bytes();
	return bytes;
}

bool Model::hasClip(u32 nameHash) const {
	for (u32 i = 0; i < _h.clipCount; ++i)
		if (_clipRefs[i].nameHash == nameHash) return true;
	return false;
}

const Clip* Model::fetch(Pak& pak, u32 nameHash, u32& inMemory, u32 budget, u32 stamp) {
	const Clip* first = nullptr;
	// The clip and what follows it ("T_STAND_2_SIT", then "S_SIT").
	for (int hops = 0; hops < 4 && nameHash; ++hops) {
		u32 at = _h.clipCount;
		for (u32 i = 0; i < _h.clipCount; ++i)
			if (_clipRefs[i].nameHash == nameHash) at = i;
		if (at == _h.clipCount) break;
		Clip& c = _clips[at];
		if (_clipUsed) _clipUsed[at] = stamp;
		if (!c.loaded() && !_clipTried[at]) {
			const PakEntry* e = pak.find(_clipRefs[at].entryHash);
			if (!e || inMemory + e->size > budget) break; // (not marked as tried: there may be room later)
			_clipTried[at] = 1;
			pak.noteClip(nameHash);
			if (c.load(pak, _clipRefs[at].entryHash, _h.nodeCount)) inMemory += c.bytes();
		}
		if (!c.loaded()) break;
		if (!first) first = &c;
		if (c.loops() || c.header().next == nameHash) break;
		nameHash = c.header().next;
	}
	return first;
}

bool Model::chainWaiting(u32 nameHash) const {
	for (int hops = 0; hops < 4 && nameHash; ++hops) {
		u32 at = _h.clipCount;
		for (u32 i = 0; i < _h.clipCount; ++i)
			if (_clipRefs[i].nameHash == nameHash) at = i;
		if (at == _h.clipCount) return false;
		const Clip& c = _clips[at];
		if (!c.loaded()) return !_clipTried[at];
		if (c.loops() || c.header().next == nameHash) return false;
		nameHash = c.header().next;
	}
	return false;
}

int Model::oldestClip(const Clip* const* pinned, u32 pinnedCount, u32 before, u32& stamp) const {
	int best = -1;
	for (u32 i = 0; i < _h.clipCount; ++i) {
		const Clip& c = _clips[i];
		if (!c.loaded() || !_clipUsed || _clipUsed[i] >= before) continue;
		bool pin = false;
		for (u32 k = 0; k < pinnedCount && !pin; ++k) pin = pinned[k] == &c;
		if (pin) continue;
		if (best < 0 || _clipUsed[i] < stamp) {
			best = int(i);
			stamp = _clipUsed[i];
		}
	}
	return best;
}

u32 Model::dropClip(int i) {
	if (i < 0 || u32(i) >= _h.clipCount || !_clips[i].loaded()) return 0;
	const u32 bytes = _clips[i].bytes();
	_clips[i].release();
	_clipTried[i] = 0;
	return bytes;
}

bool Model::loadEntry(Pak& pak, u32 entryHash, TexturePool* pool, bool lazyClips, MeshPool* meshes, bool cpuOnly) {
	release();
	const PakEntry* e = pak.find(entryHash);
	if (!e || e->type != ASSET_MODEL || e->size < sizeof(ModelHeader)) return false;
	u8* blob = static_cast<u8*>(pak.readAlloc(*e));
	if (!blob) return false;

	memcpy(&_h, blob, sizeof(_h));
	const u64 baseSize = _h.magic == MODEL_MAGIC && _h.version == MODEL_VERSION ? modelBlobSize(_h) : 0u;
	const bool hasNames = (_h.flags & MODELF_NAMES) != 0;
	const bool sizeOk = baseSize == 0 ? false
	                                  : hasNames ? (e->size >= baseSize && modelNamesValid(blob, e->size, _h))
	                                             : e->size == baseSize;
	bool ok = _h.magic == MODEL_MAGIC && _h.version == MODEL_VERSION && _h.nodeCount > 0 &&
	          _h.nodeCount <= MODEL_MAX_NODES && _h.vertexCount <= 65535 && _h.indexCount % 3 == 0 &&
	          _h.blendCount <= 4096 && sizeOk &&
	          // Without a mesh there are no parts either, but then there are clips.
	          (_h.vertexCount > 0 ? _h.indexCount > 0 : (_h.partCount == 0 && _h.indexCount == 0 && _h.clipCount > 0)) &&
	          // (a shared mesh needs its entry named, and the model has no mesh of its own)
	          (!(_h.flags & MODELF_SHARED_MESH) || (_h.reserved != 0 && _h.vertexCount > 0)) &&
	          (!cpuOnly || (_h.vertexCount == 0 && _h.partCount == 0));
	const bool shared = ok && (_h.flags & MODELF_SHARED_MESH) != 0;
	const u8* p = blob + sizeof(ModelHeader);
	if (ok) {
		_nodes = static_cast<ModelNode*>(malloc(size_t(_h.nodeCount) * sizeof(ModelNode)));
		_parts = static_cast<ModelPart*>(malloc(size_t(_h.partCount) * sizeof(ModelPart) + 1));
		_clipRefs = static_cast<ModelClipRef*>(malloc(size_t(_h.clipCount) * sizeof(ModelClipRef) + 1));
		_blends = static_cast<ModelBlend*>(malloc(size_t(_h.blendCount) * sizeof(ModelBlend) + 1));
		// Zeroed memory is a valid, empty Clip (and nothing here needs operator new).
		_clips = static_cast<Clip*>(calloc(size_t(_h.clipCount) + 1, sizeof(Clip)));
		_clipTried = static_cast<u8*>(calloc(size_t(_h.clipCount) + 1, 1));
		_clipUsed = static_cast<u32*>(calloc(size_t(_h.clipCount) + 1, sizeof(u32)));
		_textures = static_cast<gfx::Texture**>(calloc(size_t(_h.partCount) + 1, sizeof(gfx::Texture*)));
		ok = _nodes && _parts && _clipRefs && _blends && _clips && _clipTried && _clipUsed && _textures;
	}
	const WorldVertex* vertices = nullptr;
	const u16* indices = nullptr;
	if (ok) {
		memcpy(_nodes, p, size_t(_h.nodeCount) * sizeof(ModelNode));
		p += size_t(_h.nodeCount) * sizeof(ModelNode);
		memcpy(_parts, p, size_t(_h.partCount) * sizeof(ModelPart));
		p += size_t(_h.partCount) * sizeof(ModelPart);
		memcpy(_clipRefs, p, size_t(_h.clipCount) * sizeof(ModelClipRef));
		p += size_t(_h.clipCount) * sizeof(ModelClipRef);
		memcpy(_blends, p, size_t(_h.blendCount) * sizeof(ModelBlend));
		p += size_t(_h.blendCount) * sizeof(ModelBlend);
		if (!shared) {
			vertices = reinterpret_cast<const WorldVertex*>(p); // 4-byte aligned: every table before is
			indices = reinterpret_cast<const u16*>(vertices + _h.vertexCount);
		}
		// Parents come first, parts stay inside the buffers, palettes inside the skeleton.
		for (u32 i = 0; ok && i < _h.nodeCount; ++i) ok = _nodes[i].parent < i16(i) && _nodes[i].parent >= -1;
		for (u32 i = 0; ok && i < _h.partCount; ++i) {
			const ModelPart& part = _parts[i];
			ok = part.boneCount > 0 && part.boneCount <= MODEL_PALETTE && part.firstIndex <= _h.indexCount &&
			     part.indexCount <= _h.indexCount - part.firstIndex;
			for (u32 b = 0; ok && b < part.boneCount; ++b) ok = part.bones[b] < _h.nodeCount;
		}
		if (!shared) {
			for (u32 i = 0; ok && i < _h.indexCount; ++i) ok = indices[i] < _h.vertexCount;
			// A vertex must not point past its part's palette.
			for (u32 i = 0; ok && i < _h.partCount; ++i)
				for (u32 k = 0; ok && k < _parts[i].indexCount; ++k) {
					const WorldVertex& v = vertices[indices[_parts[i].firstIndex + k]];
					ok = v.r % 3 == 0 && v.g % 3 == 0 && u32(v.r) / 3 < _parts[i].boneCount && u32(v.g) / 3 < _parts[i].boneCount;
				}
		}
	}
	if (ok && shared) {
		// The mesh is an entry of its own: from the pool (read once, whoever wears it), or for this model alone.
		if (meshes) {
			_mesh = meshes->acquire(pak, _h.reserved, _h.vertexCount, _h.indexCount, _parts, _h.partCount);
			if (_mesh) _meshPool = meshes;
		} else {
			_mesh = meshFromEntry(pak, _h.reserved, _parts, _h.partCount, _h.vertexCount, _h.indexCount, nullptr, nullptr);
		}
		ok = _mesh != nullptr;
	} else if (ok && _h.vertexCount) {
		_mesh = gfx::meshCreate(vertices, _h.vertexCount, indices, _h.indexCount);
		ok = _mesh != nullptr;
	}
	free(blob);
	if (!ok) {
		release();
		return false;
	}

	// Textures: one per distinct hash. A missing or broken one leaves its
	// parts untextured rather than the model unusable.
	for (u32 i = 0; i < _h.partCount; ++i) {
		if (!_parts[i].texture) continue;
		for (u32 k = 0; k < i && !_textures[i]; ++k)
			if (_parts[k].texture == _parts[i].texture) _textures[i] = _textures[k];
		if (_textures[i]) continue;
		if (pool) {
			_textures[i] = pool->acquire(pak, _parts[i].texture);
			continue;
		}
		const PakEntry* te = pak.find(_parts[i].texture);
		if (!te || te->type != ASSET_TEXTURE || te->size < sizeof(TexHeader)) continue;
		u8* tb = static_cast<u8*>(pak.readAlloc(*te));
		if (!tb) continue;
		TexHeader th;
		memcpy(&th, tb, sizeof(th));
		if (texValidate(th, te->size - u32(sizeof(TexHeader)))) {
			_textures[i] = gfx::textureCreate(th, tb + sizeof(TexHeader));
			if (_textures[i]) _textureBytes += th.dataSize;
		}
		free(tb);
	}
	_pool = pool;
	// Clips: a broken one is simply not there.
	for (u32 i = 0; i < _h.clipCount && !lazyClips; ++i) {
		_clipTried[i] = 1;
		_clips[i].load(pak, _clipRefs[i].entryHash, _h.nodeCount);
	}
	return true;
}

void Model::release() {
	if (_textures) {
		for (u32 i = 0; i < _h.partCount; ++i) {
			if (!_textures[i]) continue;
			gfx::Texture* t = _textures[i];
			for (u32 k = i; k < _h.partCount; ++k)
				if (_textures[k] == t) _textures[k] = nullptr;
			if (_pool)
				_pool->drop(t);
			else
				gfx::textureDestroy(t);
		}
	}
	if (_lodMesh) {
		gfx::meshDestroy(_lodMesh);
		_lodMesh = nullptr;
	}
	free(_lodFirst);
	free(_lodCount);
	_lodFirst = nullptr;
	_lodCount = nullptr;
	_lodState = 0;
	if (_mesh) {
		if (_meshPool)
			_meshPool->drop(_mesh);
		else
			gfx::meshDestroy(_mesh);
	}
	if (_clips)
		for (u32 i = 0; i < _h.clipCount; ++i) _clips[i].release();
	free(_clips);
	free(_clipTried);
	_clipTried = nullptr;
	free(_clipUsed);
	_clipUsed = nullptr;
	free(_textures);
	free(_nodes);
	free(_parts);
	free(_clipRefs);
	free(_blends);
	_blends = nullptr;
	_clips = nullptr;
	_textures = nullptr;
	_nodes = nullptr;
	_parts = nullptr;
	_clipRefs = nullptr;
	_mesh = nullptr;
	_pool = nullptr;
	_meshPool = nullptr;
	_textureBytes = 0;
	_h = {};
}

int Model::findNode(u32 nameHash) const {
	for (u32 i = 0; i < _h.nodeCount; ++i)
		if (_nodes[i].nameHash == nameHash) return int(i);
	return -1;
}

const Clip* Model::clip(u32 nameHash) const {
	for (u32 i = 0; i < _h.clipCount; ++i)
		if (_clipRefs[i].nameHash == nameHash) return _clips[i].loaded() ? &_clips[i] : nullptr;
	return nullptr;
}

const ModelBlend* Model::blend(u32 nameHash) const {
	for (u32 i = 0; i < _h.blendCount; ++i)
		if (_blends[i].nameHash == nameHash) return &_blends[i];
	return nullptr;
}

void Model::restPose(Pose& pose) const {
	for (u32 i = 0; i < _h.nodeCount; ++i) {
		const ModelNode& n = _nodes[i];
		pose.pos[i] = {n.restPos[0], n.restPos[1], n.restPos[2]};
		pose.rot[i] = {n.restRot[0], n.restRot[1], n.restRot[2], n.restRot[3]};
	}
}

void Model::worldTransforms(const Pose& pose, Mat34* world) const {
	for (u32 i = 0; i < _h.nodeCount; ++i) {
		const Mat34 local = mat34From(pose.rot[i], pose.pos[i]);
		const int parent = _nodes[i].parent;
		world[i] = parent < 0 ? local : mul(world[parent], local);
	}
}

// Scratch space of Model::draw: 9 KB that are better not on the console's
// 32 KB stack. Drawing happens on one thread.
static Mat34 gDrawWorld[MODEL_MAX_NODES], gDrawSkin[MODEL_MAX_NODES];

void Model::skinMatrices(const Pose& pose, float yaw, float lean, const float* scale, Mat34* skin) const {
	Mat34* const world = gDrawWorld;
	worldTransforms(pose, world);
	// Skin matrices: rest position -> posed position, then turned to face `yaw`.
	// (Leaning to the right tips the head towards +X: a turn about the model's -Z.)
	const Quat tip = {0, 0, sinf(-lean * 0.5f), cosf(-lean * 0.5f)};
	Mat34 turn = mat34From(quatMul(quatFromYaw(yaw), tip), {0, 0, 0});
	if (scale)
		for (int r = 0; r < 3; ++r)
			for (int c = 0; c < 3; ++c) turn.m[r][c] *= scale[c]; // the model is stretched first, then turned
	for (u32 i = 0; i < _h.nodeCount; ++i) {
		Mat34 inv;
		memcpy(inv.m, _nodes[i].invBind, sizeof(inv.m));
		skin[i] = mul(turn, mul(world[i], inv));
	}
}

bool Model::nodeMatrix(const Pose& pose, int node, float yaw, float lean, const float* scale, Mat34& out) const {
	if (!_nodes || node < 0 || u32(node) >= _h.nodeCount) return false;
	Mat34* const world = gDrawWorld;
	worldTransforms(pose, world);
	const Quat tip = {0, 0, sinf(-lean * 0.5f), cosf(-lean * 0.5f)};
	Mat34 turn = mat34From(quatMul(quatFromYaw(yaw), tip), {0, 0, 0});
	if (scale)
		for (int r = 0; r < 3; ++r)
			for (int c = 0; c < 3; ++c) turn.m[r][c] *= scale[c];
	out = mul(turn, world[node]);
	return true;
}

bool Model::prepareLod(float cellCm) {
	if (_lodState != 0) return _lodState == 1;
	if (!_mesh || _h.partCount == 0 || !(cellCm > 0.0f)) { _lodState = 2; return false; }
	_lodFirst = static_cast<u32*>(calloc(_h.partCount, sizeof(u32)));
	_lodCount = static_cast<u32*>(calloc(_h.partCount, sizeof(u32)));
	if (!_lodFirst || !_lodCount) {
		free(_lodFirst); free(_lodCount);
		_lodFirst = nullptr; _lodCount = nullptr;
		_lodState = 2;
		return false;
	}
	_lodMesh = gfx::meshCreateLod(_mesh, _parts, _h.partCount, _h.posScale, cellCm, _lodFirst, _lodCount);
	if (!_lodMesh) {
		free(_lodFirst); free(_lodCount);
		_lodFirst = nullptr; _lodCount = nullptr;
		_lodState = 2;
		return false;
	}
	_lodState = 1;
	return true;
}

void Model::drawSkinned(const Mat34* skin, Vec3 origin, const float light[3], bool skipUntextured, u32 minPartTris,
                        bool useLod) const {
	if (!_mesh) return;
	const bool lod = useLod && _lodState == 1 && _lodMesh != nullptr;
	gfx::Mesh* const mesh = lod ? _lodMesh : _mesh;
	float palette[MODEL_PALETTE * 12];
	gfx::SkinDraw sd {};
	sd.bones = palette;
	sd.origin[0] = origin.x;
	sd.origin[1] = origin.y;
	sd.origin[2] = origin.z;
	sd.posScale = _h.posScale;
	sd.uvScale = _h.uvScale;
	memcpy(sd.light, light, sizeof(sd.light));
	for (u32 i = 0; i < _h.partCount; ++i) {
		const ModelPart& part = _parts[i];
		if (!part.indexCount) continue;
		if (minPartTris != 0 && part.indexCount < minPartTris * 3u) continue;
		// A missing texture on a character part (some armour meshes carry a
		// head placeholder without material) must not cover the real model
		// with the white vertex-colour fallback.
		if (skipUntextured && !_textures[i]) continue;
		u32 firstIndex = part.firstIndex, indexCount = part.indexCount;
		if (lod) {
			firstIndex = _lodFirst[i];
			indexCount = _lodCount[i];
			if (indexCount == 0) continue;
		}
		for (u32 b = 0; b < part.boneCount; ++b) memcpy(palette + b * 12, skin[part.bones[b]].m, 12 * sizeof(float));
		sd.boneCount = part.boneCount;
		gfx::setMaterial(_textures[i], part.flags);
		gfx::drawSkinned(mesh, firstIndex, indexCount, sd);
	}
}

void Model::draw(const Pose& pose, Vec3 origin, float yaw, const float light[3], float lean, const float* scale) const {
	if (!_mesh) return;
	skinMatrices(pose, yaw, lean, scale, gDrawSkin);
	drawSkinned(gDrawSkin, origin, light);
}

void Model::drawFlat(const Pose& pose, Vec3 origin, float yaw, float lean, const float k[9], const float c[3], gfx::Texture* tex,
                     float opacity) const {
	if (!_mesh || !tex) return;
	static Mat34 flat[MODEL_MAX_NODES];
	skinMatrices(pose, yaw, lean, nullptr, gDrawSkin);
	for (u32 n = 0; n < _h.nodeCount && n < MODEL_MAX_NODES; ++n) {
		const Mat34& s = gDrawSkin[n];
		Mat34& o = flat[n];
		for (int col = 0; col < 4; ++col)
			for (int r = 0; r < 3; ++r)
				o.m[r][col] = k[r * 3] * s.m[0][col] + k[r * 3 + 1] * s.m[1][col] + k[r * 3 + 2] * s.m[2][col] + (col == 3 ? c[r] : 0.0f);
	}
	const float black[3] = {0, 0, 0};
	float palette[MODEL_PALETTE * 12];
	gfx::SkinDraw sd {};
	sd.bones = palette;
	sd.origin[0] = origin.x;
	sd.origin[1] = origin.y;
	sd.origin[2] = origin.z;
	sd.posScale = _h.posScale;
	sd.uvScale = _h.uvScale;
	memcpy(sd.light, black, sizeof(sd.light));
	for (u32 i = 0; i < _h.partCount; ++i) {
		const ModelPart& part = _parts[i];
		if (!part.indexCount) continue;
		for (u32 b = 0; b < part.boneCount; ++b) memcpy(palette + b * 12, flat[part.bones[b]].m, 12 * sizeof(float));
		sd.boneCount = part.boneCount;
		gfx::setMaterial(tex, MATF_BLEND, opacity);
		gfx::drawSkinned(_mesh, part.firstIndex, part.indexCount, sd);
	}
}

void Model::turnNode(Pose& pose, int node, float yaw, float pitch) const {
	if (!_nodes || node < 0 || u32(node) >= _h.nodeCount) return;
	// The parent's rotation in model space: the chain from the root down.
	int chain[MODEL_MAX_NODES], depth = 0;
	for (int k = _nodes[node].parent; k >= 0 && depth < int(MODEL_MAX_NODES); k = _nodes[k].parent) chain[depth++] = k;
	Quat parent = quatIdentity();
	while (depth > 0) parent = quatMul(parent, pose.rot[chain[--depth]]);
	const Vec3 f = quatRotate(pose.rot[0], {0, 0, 1});
	const float look = (f.x * f.x + f.z * f.z > 1e-6f ? atan2f(f.x, f.z) : 0.0f) + yaw;
	const Vec3 across = quatRotate(quatFromYaw(look), {1, 0, 0});
	const float s = sinf(pitch * 0.5f);
	const Quat tilt = {across.x * s, across.y * s, across.z * s, cosf(pitch * 0.5f)};
	const Quat turn = quatMul(tilt, quatFromYaw(yaw));
	const Quat inv = {-parent.x, -parent.y, -parent.z, parent.w};
	pose.rot[node] = quatNormalize(quatMul(inv, quatMul(turn, quatMul(parent, pose.rot[node]))));
}

void Model::turnNodeAbout(Pose& pose, int node, Vec3 axis, float angle) const {
	if (!_nodes || node < 0 || u32(node) >= _h.nodeCount) return;
	int chain[MODEL_MAX_NODES], depth = 0;
	for (int k = _nodes[node].parent; k >= 0 && depth < int(MODEL_MAX_NODES); k = _nodes[k].parent) chain[depth++] = k;
	Quat parent = quatIdentity();
	while (depth > 0) parent = quatMul(parent, pose.rot[chain[--depth]]);
	const float s = sinf(angle * 0.5f);
	const Quat turn = {axis.x * s, axis.y * s, axis.z * s, cosf(angle * 0.5f)};
	const Quat inv = {-parent.x, -parent.y, -parent.z, parent.w};
	pose.rot[node] = quatNormalize(quatMul(inv, quatMul(turn, quatMul(parent, pose.rot[node]))));
}

// ---- Animator ----

void Animator::bind(const Model* model) {
	_model = model;
	_clip = nullptr;
	_time = 0;
	_rate = 1.0f;
	_fade = 1.0f;
	_fadeTime = 0;
	_finished = false;
	_moved = {0, 0, 0};
	_eventCount = 0;
	_eventTime = -1.0f;
	if (model && model->loaded()) {
		model->restPose(_pose);
		_from = _pose;
		_base = _pose;
	}
}

void Animator::play(const Clip* clip, float blend) {
	if (!_model || clip == _clip) return;
	_from = _pose; // what is on screen now is where the fade starts
	// What the clip that ends left the nodes in is what the next one starts
	// from: a node the new clip has no track for stays where it was, as in
	// ZenGin. (The game's "S_BENCH_S1" and "S_BED_FRONT_S1" have no track
	// for the root: it stays as the step into them left it - turned round,
	// down on the seat, lying - and not upright at standing height.)
	if (!clip) _model->restPose(_base); // (nothing to play: back to rest)
	else if (_clip) _clip->sample(_time, _base);
	_clip = clip;
	_time = 0;
	_eventTime = -1.0f;
	_rate = 1.0f;
	_finished = false;
	// Without a time from the caller: the script's, as ZenGin applies it (the
	// longer of the new clip's two fades).
	_fadeTime = blend >= 0.0f ? blend : (clip ? max(clip->header().blendIn, clip->header().blendOut) : 0.15f);
	_fade = _fadeTime > 0.0f ? 0.0f : 1.0f;
	evaluate();
}

void Animator::playReversed(const Clip* clip, float blend) {
	if (!_model || !clip) return;
	// (Always from the top: even if it is the clip now playing, forwards or not.)
	_from = _pose;
	if (_clip) _clip->sample(_time, _base);
	_clip = clip;
	_time = clip->duration();
	_eventTime = clip->duration();
	_rate = -1.0f;
	_finished = false;
	_fadeTime = blend >= 0.0f ? blend : 0.15f;
	_fade = _fadeTime > 0.0f ? 0.0f : 1.0f;
	evaluate();
}

void Animator::restart(float blend) {
	if (!_model || !_clip) return;
	_from = _pose;
	_time = 0;
	_eventTime = -1.0f;
	_finished = false;
	_fadeTime = max(blend, 0.0f);
	_fade = _fadeTime > 0.0f ? 0.0f : 1.0f;
	evaluate();
}

void Animator::seek(float time, float blend) {
	if (!_model || !_clip) return;
	if (blend > 0.0f) {
		_from = _pose;
		_fadeTime = blend;
		_fade = 0.0f;
	}
	time = clamp(time, 0.0f, _clip->duration());
	_moved = _moved + (_clip->motion(time) - _clip->motion(_time));
	_time = time;
	_eventTime = time; // (the frames jumped over make no sound)
	_finished = !_clip->loops() && _time >= _clip->duration();
	if (blend > 0.0f) evaluate();
}

void Animator::evaluate() {
	if (!_model || !_model->loaded()) return;
	Pose target = _base; // nodes the clip does not animate keep what the clips before left them in
	if (_clip) _clip->sample(_time, target);
	if (_fade >= 1.0f) {
		_pose = target;
		return;
	}
	const float t = _fade * _fade * (3.0f - 2.0f * _fade);
	for (u32 i = 0; i < _model->nodeCount(); ++i) {
		_pose.pos[i] = _from.pos[i] + (target.pos[i] - _from.pos[i]) * t;
		_pose.rot[i] = quatNlerp(_from.rot[i], target.rot[i], t);
	}
}

// Notes the sound events of `clip` whose time lies in (from, to]. A loop
// counts its passes: the times are those of the clock that keeps running.
void Animator::collect(const Clip* clip, float from, float to) {
	if (!clip || clip->sfxCount() == 0 || !(to > from)) return;
	const float fps = clip->header().fps;
	const float d = clip->duration();
	const bool loop = clip->loops() && d > 0.0f;
	u32 pass = loop && from > 0.0f ? u32(from / d) : 0;
	for (u32 guard = 0; guard < 4; ++guard, ++pass) {
		const float base = loop ? float(pass) * d : 0.0f;
		if (base > to) break;
		for (u32 i = 0; i < clip->sfxCount(); ++i) {
			const float t = base + float(clip->sfx()[i].frame) / fps;
			if (t > from && t <= to && _eventCount < EVENTS) _events[_eventCount++] = &clip->sfx()[i];
		}
		if (!loop) break;
	}
}

u32 Animator::takeEvents(const ClipSfxEvent** out, u32 max) {
	const u32 n = min(_eventCount, max);
	for (u32 i = 0; i < n; ++i) out[i] = _events[i];
	_eventCount = 0;
	return n;
}

void Animator::advance(float dt) {
	if (!_model) return;
	if (_fade < 1.0f) _fade = _fadeTime > 0.0f ? min(_fade + dt / _fadeTime, 1.0f) : 1.0f;
	if (_clip) {
		const Vec3 before = _clip->motion(_time);
		_time += dt * _rate;
		if (_rate < 0.0f) {
			// Backwards (putting a weapon away): the character stays where it stands, and it ends at the first frame.
			if (_time <= 0.0f) {
				_time = 0.0f;
				_finished = true;
			}
		} else if (!_clip->loops() && _time >= _clip->duration()) {
			_moved = _moved + (_clip->motion(_clip->duration()) - before);
			collect(_clip, _eventTime, _clip->duration());
			// Over: on to the clip the model script names as the next one.
			const Clip* next = _clip->header().next ? _model->clip(_clip->header().next) : nullptr;
			if (next && next != _clip) {
				const float left = _time - _clip->duration();
				// The script's fade, as ZenGin applies it: the longer of the
				// follower's two times.
				play(next, max(next->header().blendIn, next->header().blendOut));
				_time = left;
				collect(next, -1.0f, left);
				_eventTime = left;
				_moved = _moved + next->motion(left);
			} else {
				_time = _clip->duration();
				_eventTime = _time;
				_finished = true;
			}
		} else {
			_moved = _moved + (_clip->motion(_time) - before);
			collect(_clip, _eventTime, _time);
			_eventTime = _time;
			if (_clip->loops()) {
				const float d = _clip->duration();
				if (d > 0.0f && _time >= d * 64.0f) {
					const float wrapped = fmodf(_time, d);
					_eventTime -= _time - wrapped;
					_time = wrapped; // keep the float precise on long stays
				}
			}
		}
	}
}

Vec3 Animator::takeMotion() {
	const Vec3 m = _moved;
	_moved = {0, 0, 0};
	return m;
}

} // namespace g3
