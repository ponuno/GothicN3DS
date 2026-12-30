#include "serialize.h"

#include <cstring>
#include <exception>

#include "savegameheader.h"
#include "world/world.h"
#include "world/fplock.h"
#include "world/waypoint.h"

#include <Tempest/MemReader>
#include <Tempest/MemWriter>
#include <Tempest/Log>
#include <Tempest/Application>

#ifdef __3DS__
#include <3ds.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
namespace {
// The 3DS heap is fragmented and often near full during a save.  Large save
// entries (world item list is >1 MiB, script vars >10 MiB in 2.0) must not be
// collected as one contiguous vector.  The writer streams stored-ZIP entries
// with a 4 KiB write buffer and data descriptors (no seek needed on
// Tempest::WFile); the reader streams entries through miniz's extract
// iterator with a 4 KiB read buffer.
constexpr size_t kZipChunk = 32u * 1024u;
constexpr size_t kIoBufSize = 4u * 1024u;
constexpr size_t kMaxSerStates = 4u;

struct ChunkPool {
	std::vector<std::vector<uint8_t>> chunks;
	size_t usedChunks = 0;
	size_t tail       = 0;
	size_t total      = 0;
	void reset() {
		for (auto& c : chunks) c.clear();
		usedChunks = tail = total = 0;
	}
	void append(const void* data, size_t n) {
		const uint8_t* src = static_cast<const uint8_t*>(data);
		while (n != 0) {
			if (usedChunks == 0 || tail == kZipChunk) {
				if (usedChunks == chunks.size()) chunks.emplace_back();
				auto& c = chunks[usedChunks];
				c.clear();
				if (c.capacity() < kZipChunk) c.reserve(kZipChunk);
				++usedChunks;
				tail = 0;
			}
			auto& c = chunks[usedChunks - 1];
			const size_t take = std::min(n, kZipChunk - tail);
			c.insert(c.end(), src, src + take);
			src += take; n -= take; tail += take; total += take;
		}
	}
};

void put16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
void put32(uint8_t* p, uint32_t v) { p[0]=uint8_t(v); p[1]=uint8_t(v>>8); p[2]=uint8_t(v>>16); p[3]=uint8_t(v>>24); }

struct WriterState {
	const Serialize*  owner = nullptr;
	Tempest::ODevice* dev   = nullptr;
	uint32_t offset  = 0;
	uint32_t entries = 0;
	ChunkPool cd;
	bool     entryOpen   = false;
	uint32_t entryCrc    = MZ_CRC32_INIT;
	uint32_t entrySize   = 0;
	uint32_t entryOffset = 0;
	size_t   ioLen       = 0;
	uint8_t  io[kIoBufSize] = {};
};

WriterState gWriters[kMaxSerStates];

WriterState* findWriter(const Serialize* self) {
	for (auto& st : gWriters)
		if (st.owner == self) return &st;
	return nullptr;
}
WriterState* acquireWriter(const Serialize* self) {
	WriterState* st = nullptr;
	for (auto& c : gWriters) {
		if (c.owner == nullptr) { st = &c; break; }
	}
	if (st == nullptr) return nullptr;
	st->dev = nullptr;
	st->offset = st->entries = 0;
	st->cd.reset();
	st->entryOpen = false;
	st->entryCrc = MZ_CRC32_INIT;
	st->entrySize = st->entryOffset = 0;
	st->ioLen = 0;
	st->owner = self;
	return st;
}
void releaseWriter(WriterState* st) {
	if (st == nullptr) return;
	st->cd.reset();
	st->entryOpen = false;
	st->ioLen = 0;
	st->dev = nullptr;
	st->owner = nullptr;
}

bool flushWriterIo(WriterState& st) {
	if (st.ioLen == 0) return true;
	if (st.dev == nullptr) return false;
	const size_t wrote = st.dev->write(st.io, st.ioLen);
	if (wrote != st.ioLen) return false;
	st.ioLen = 0;
	return true;
}

bool writerWrite(WriterState& st, const void* data, size_t n) {
	if (n == 0) return true;
	if (uint64_t(st.offset) + uint64_t(n) > 0x7FFFFFFFull) return false;
	const size_t n0 = n;
	const uint8_t* p = static_cast<const uint8_t*>(data);
	while (n != 0) {
		const size_t take = std::min(n, kIoBufSize - st.ioLen);
		std::memcpy(st.io + st.ioLen, p, take);
		st.ioLen += take;
		p += take; n -= take;
		if (st.ioLen == kIoBufSize && !flushWriterIo(st))
			return false;
	}
	st.offset += uint32_t(n0);
	return true;
}

bool writerWriteN(WriterState& st, const void* data, size_t n) {
	return writerWrite(st, data, n);
}

bool writerEnsureEntry(WriterState& st, std::string_view name) {
	if (st.entryOpen) return true;
	if (name.empty() || name.size() > 0xFFFFu) return false;
	st.entryOffset = st.offset;
	st.entryCrc    = MZ_CRC32_INIT;
	st.entrySize   = 0;
	uint8_t h[30] = {};
	put32(h + 0, 0x04034b50u);
	put16(h + 4, 20);
	put16(h + 6, 0x0008); // data descriptor follows the data
	put16(h + 8, 0);      // stored (no compression)
	put16(h + 26, uint16_t(name.size()));
	if (!writerWriteN(st, h, sizeof(h)) ||
	    !writerWriteN(st, name.data(), name.size()))
		return false;
	st.entryOpen = true;
	return true;
}

void appendZipCentral(WriterState& st, const char* name, uint32_t crc, uint32_t size,
                      uint32_t localOffset, uint16_t flags) {
	const size_t nlen = std::strlen(name);
	uint8_t h[46] = {};
	put32(h + 0, 0x02014b50u);
	put16(h + 4, 20);
	put16(h + 6, 20);
	put16(h + 8, flags);
	put16(h + 10, 0); // stored
	put16(h + 12, 0);
	put16(h + 14, 0);
	put32(h + 16, crc);
	put32(h + 20, size);
	put32(h + 24, size);
	put16(h + 28, uint16_t(nlen));
	put32(h + 42, localOffset);
	st.cd.append(h, sizeof(h));
	st.cd.append(name, nlen);
}

bool writeZipDirectory(WriterState& st, const char* name) {
	const size_t nlen = std::strlen(name);
	uint8_t h[30] = {};
	put32(h + 0, 0x04034b50u);
	put16(h + 4, 20);
	put16(h + 26, uint16_t(nlen));
	const uint32_t localOffset = st.offset;
	if (!writerWriteN(st, h, sizeof(h)) || !writerWriteN(st, name, nlen))
		return false;
	appendZipCentral(st, name, 0, 0, localOffset, 0);
	++st.entries;
	return true;
}

struct ReaderState {
	const Serialize* owner = nullptr;
	mz_zip_reader_extract_iter_state* iter = nullptr;
	bool     active   = false;
	uint64_t total    = 0;
	uint64_t consumed = 0;
	uint64_t fetched  = 0;
	size_t   bufPos   = 0;
	size_t   bufLen   = 0;
	uint8_t  buf[kIoBufSize] = {};
};

ReaderState gReaders[kMaxSerStates];

ReaderState* findReader(const Serialize* self) {
	for (auto& st : gReaders)
		if (st.owner == self) return &st;
	return nullptr;
}
ReaderState* acquireReader(const Serialize* self) {
	for (auto& st : gReaders) {
		if (st.owner != nullptr) continue;
		st.owner = self;
		st.iter = nullptr;
		st.active = false;
		st.total = st.consumed = st.fetched = 0;
		st.bufPos = st.bufLen = 0;
		return &st;
	}
	return nullptr;
}
void readerCloseEntry(ReaderState& st) {
	if (st.iter != nullptr) {
		mz_zip_reader_extract_iter_free(st.iter);
		st.iter = nullptr;
	}
	st.active = false;
	st.total = st.consumed = st.fetched = 0;
	st.bufPos = st.bufLen = 0;
}
void releaseReader(ReaderState* st) {
	if (st == nullptr) return;
	readerCloseEntry(*st);
	st->owner = nullptr;
}

void readerRead(ReaderState& st, void* dst, size_t n) {
	if (!st.active || st.consumed + n > st.total || st.iter == nullptr)
		throw std::runtime_error("unable to read save-game file");
	uint8_t* out = static_cast<uint8_t*>(dst);
	while (n != 0) {
		if (st.bufPos == st.bufLen) {
			const size_t want = size_t(std::min<uint64_t>(kIoBufSize, st.total - st.fetched));
			if (want == 0)
				throw std::runtime_error("unable to read save-game file");
			const size_t got = mz_zip_reader_extract_iter_read(st.iter, st.buf, want);
			if (got == 0)
				throw std::runtime_error("unable to read save-game file");
			st.fetched += got;
			st.bufPos = 0;
			st.bufLen = got;
		}
		const size_t take = std::min(n, st.bufLen - st.bufPos);
		std::memcpy(out, st.buf + st.bufPos, take);
		out += take; n -= take;
		st.bufPos += take;
		st.consumed += take;
	}
	if (st.consumed == st.total && st.iter != nullptr) {
		const mz_bool ok = mz_zip_reader_extract_iter_free(st.iter);
		st.iter = nullptr;
		if (!ok)
			throw std::runtime_error("unable to read save-game file");
	}
}

struct alignas(16) Mz3dsHdr { uint64_t magic; size_t size; uint64_t linear; };
constexpr uint64_t kMz3dsMagic = 0x4D5A334453484452ull;
alignas(16) uint8_t gZipIoBuf[MZ_ZIP_MAX_IO_BUF_SIZE];
bool gZipIoBufInUse = false;
void* mz3dsAlloc(void*, size_t items, size_t size) {
	if (size != 0 && items > (size_t(-1) / size)) return nullptr;
	const size_t bytes = items * size;
	if (bytes > 0x7FFFF000u) return nullptr;
	if (bytes == sizeof(gZipIoBuf) && !gZipIoBufInUse) {
		gZipIoBufInUse = true;
		return gZipIoBuf;
	}
	const size_t total = bytes + sizeof(Mz3dsHdr);
	void* base = std::malloc(total);
	uint64_t lin = 0;
	if (base == nullptr) {
		if (linearSpaceFree() < total + 256u * 1024u) return nullptr;
		base = linearAlloc(total);
		if (base == nullptr) return nullptr;
		lin = 1;
	}
	auto* h = static_cast<Mz3dsHdr*>(base);
	h->magic = kMz3dsMagic;
	h->size = bytes;
	h->linear = lin;
	return static_cast<uint8_t*>(base) + sizeof(Mz3dsHdr);
}
void mz3dsFree(void*, void* ptr) {
	if (ptr == nullptr) return;
	if (ptr == gZipIoBuf) { gZipIoBufInUse = false; return; }
	auto* base = static_cast<uint8_t*>(ptr) - sizeof(Mz3dsHdr);
	auto* h = reinterpret_cast<Mz3dsHdr*>(base);
	if (h->magic != kMz3dsMagic) { std::free(ptr); return; }
	if (h->linear) linearFree(base); else std::free(base);
}
void* mz3dsRealloc(void* opaque, void* ptr, size_t items, size_t size) {
	if (ptr == nullptr) return mz3dsAlloc(opaque, items, size);
	if (size != 0 && items > (size_t(-1) / size)) return nullptr;
	const size_t bytes = items * size;
	if (bytes == 0) { mz3dsFree(opaque, ptr); return nullptr; }
	if (bytes > 0x7FFFF000u) return nullptr;
	auto* base = static_cast<uint8_t*>(ptr) - sizeof(Mz3dsHdr);
	auto* h = reinterpret_cast<Mz3dsHdr*>(base);
	if (h->magic != kMz3dsMagic) return nullptr;
	if (h->linear == 0) {
		const size_t total = bytes + sizeof(Mz3dsHdr);
		void* nb = std::realloc(base, total);
		if (nb != nullptr) {
			auto* nh = static_cast<Mz3dsHdr*>(nb);
			nh->size = bytes;
			return static_cast<uint8_t*>(nb) + sizeof(Mz3dsHdr);
		}
	}
	const size_t oldBytes = h->size;
	void* np = mz3dsAlloc(opaque, 1, bytes);
	if (np == nullptr) return nullptr;
	std::memcpy(np, ptr, oldBytes < bytes ? oldBytes : bytes);
	mz3dsFree(opaque, ptr);
	return np;
}
}
#endif

size_t Serialize::writeFunc(void* pOpaque, uint64_t file_ofs, const void* pBuf, size_t n) {
  auto& self = *reinterpret_cast<Serialize*>(pOpaque);
  file_ofs += mz_zip_get_archive_file_start_offset(&self.impl);
  if(file_ofs!=self.curOffset) {
    self.impl.m_last_error = MZ_ZIP_FILE_SEEK_FAILED;
    return 0;
    }
  size_t ret = self.fout->write(pBuf,n);
  self.curOffset+=ret;
  return ret;
  }

size_t Serialize::readFunc(void* pOpaque, uint64_t file_ofs, void* pBuf, size_t n) {
  auto& self = *reinterpret_cast<Serialize*>(pOpaque);
  file_ofs += mz_zip_get_archive_file_start_offset(&self.impl);
  if(self.curOffset<file_ofs) {
    size_t diff = size_t(file_ofs-self.curOffset);
    size_t mv   = self.fin->seek(diff);
    self.curOffset += uint64_t(mv);
    if(diff!=mv) {
      self.impl.m_last_error = MZ_ZIP_FILE_SEEK_FAILED;
      return 0;
      }
    }
  if(self.curOffset>file_ofs) {
    size_t diff = size_t(self.curOffset-file_ofs);
    size_t mv   = self.fin->unget(diff);
    self.curOffset -= uint64_t(mv);
    if(diff!=mv) {
      self.impl.m_last_error = MZ_ZIP_FILE_SEEK_FAILED;
      return 0;
      }
    }
  size_t ret = self.fin->read(pBuf,n);
  self.curOffset+=ret;
  return ret;
  }

Serialize::Serialize() {}

//static uint64_t time0 = 0;

Serialize::Serialize(Tempest::ODevice& fout) : fout(&fout) {
#ifdef __3DS__
  WriterState* st = acquireWriter(this);
  if(st==nullptr)
    throw std::runtime_error("unable to create game archive");
  st->dev = &fout;
  curOffset = 0;
  entryName.reserve(256);
  return;
#else
  //time0 = Tempest::Application::tickCount();
  entryBuf .reserve(1*1024*1024);
  entryName.reserve(256);
  impl.m_pWrite           = Serialize::writeFunc;
  impl.m_pIO_opaque       = this;
  impl.m_zip_type         = MZ_ZIP_TYPE_USER;
  if(!mz_zip_writer_init_v2(&impl, 0, 0))
    throw std::runtime_error("unable to create game archive");
#endif
  }

Serialize::Serialize(Tempest::IDevice& fin) : fin(&fin) {
#ifdef __3DS__
  // Entries are streamed through ReaderState; entryBuf is only used for the
  // (optional) preview read, so do not reserve it up front.
#else
  entryBuf .resize(1*1024*1024);
#endif
  entryName.reserve(256);

  impl.m_pRead            = Serialize::readFunc;
  impl.m_pIO_opaque       = this;
  impl.m_zip_type         = MZ_ZIP_TYPE_USER;
#ifdef __3DS__
  impl.m_pAlloc           = mz3dsAlloc;
  impl.m_pFree            = mz3dsFree;
  impl.m_pRealloc         = mz3dsRealloc;
  impl.m_pAlloc_opaque    = nullptr;
#endif
  if(!mz_zip_reader_init(&impl, fin.size(), 0))
    throw std::runtime_error("unable to read game archive");
#ifdef __3DS__
  if(acquireReader(this)==nullptr) {
    mz_zip_reader_end(&impl);
    throw std::runtime_error("too many nested save readers");
    }
#endif
  }

Serialize::~Serialize() noexcept(false) {
#ifdef __3DS__
  if(fin!=nullptr) {
    if(ReaderState* rst = findReader(this))
      releaseReader(rst);
    mz_zip_reader_end(&impl);
    }
  if(fout==nullptr)
    return;
  WriterState* st = findWriter(this);
  try {
    closeEntry();
    if(st==nullptr || st->dev==nullptr)
      throw std::runtime_error("unable to finalize game archive");
    const uint32_t cdOffset = st->offset;
    const uint32_t cdSize   = uint32_t(st->cd.total);
    bool ok = true;
    for(size_t i=0; i<st->cd.usedChunks && ok; ++i) {
      const auto& c = st->cd.chunks[i];
      ok = writerWrite(*st, c.data(), c.size());
      }
    uint8_t eocd[22] = {};
    put32(eocd + 0, 0x06054b50u);
    put16(eocd + 8, uint16_t(st->entries));
    put16(eocd + 10, uint16_t(st->entries));
    put32(eocd + 12, cdSize);
    put32(eocd + 16, cdOffset);
    ok = ok && writerWrite(*st, eocd, sizeof(eocd));
    if (!ok || !flushWriterIo(*st) || !fout->flush())
      throw std::runtime_error("unable to finalize game archive");
    releaseWriter(st);
    }
  catch(...) {
    if(st!=nullptr) releaseWriter(st);
    if(std::uncaught_exceptions()==0)
      throw;
    }
  return;
#else
  if(fin!=nullptr)
    mz_zip_reader_end(&impl);
  if(fout==nullptr)
    return;
  try {
    closeEntry();
    if(!mz_zip_writer_finalize_archive(&impl) || !fout->flush())
      throw std::runtime_error("unable to finalize game archive");
    }
  catch(...) {
    mz_zip_writer_end(&impl);
    if(std::uncaught_exceptions()==0)
      throw;
    return;
    }
  mz_zip_writer_end(&impl);
#endif
  }

std::string_view Serialize::worldName() const {
  if(ctx!=nullptr)
    return ctx->name();
  return "_";
  }

void Serialize::closeEntry() {
  if(fout==nullptr)
    return;
#ifdef __3DS__
  WriterState* st = findWriter(this);
  if(st==nullptr)
    throw std::runtime_error("unable to write entry in game archive");
  if(!st->entryOpen) {
    entryName.clear();
    return;
    }
  uint8_t d[16] = {};
  put32(d + 0, 0x08074b50u);
  put32(d + 4, st->entryCrc);
  put32(d + 8, st->entrySize);
  put32(d + 12, st->entrySize);
  bool ok = writerWrite(*st, d, sizeof(d));
  if (ok) appendZipCentral(*st, entryName.c_str(), st->entryCrc, st->entrySize, st->entryOffset, 0x0008);
  if (ok) ++st->entries;
  st->entryOpen = false;
  entryName.clear();
  if(!ok)
    throw std::runtime_error("unable to write entry in game archive");
  return;
#else
  if(entryBuf.empty())
    return;

  mz_uint level  = entryBuf.size()>256 ? MZ_BEST_SPEED : MZ_NO_COMPRESSION;
  mz_bool status = mz_zip_writer_add_mem(&impl, entryName.c_str(), entryBuf.data(), entryBuf.size(), level);
  entryBuf .clear();
  entryName.clear();
  if(!status)
    throw std::runtime_error("unable to write entry in game archive");
#endif
  }

bool Serialize::implSetEntry(std::string_view fname) {
  size_t prefix = 0;
  if(fout!=nullptr) {
    while(prefix<fname.size() && prefix<entryName.size()) {
      if(entryName[prefix]!=fname[prefix])
        break;
      ++prefix;
      }
    }
  closeEntry();
  entryName = fname;
  if(fout!=nullptr) {
#ifdef __3DS__
    const bool npcTree = entryName.find("/npc/")!=std::string::npos ||
                         entryName.find("/npc_invalid/")!=std::string::npos;
    if(npcTree)
#endif
    for(size_t i=prefix; i<entryName.size(); ++i) {
      if(entryName[i]=='/' && i+1<entryName.size()) {
        const char prev = entryName[i+1];
        entryName[i+1] = '\0';
        const auto it = outFileList.insert(entryName.c_str());
        if(it.second) {
#ifdef __3DS__
          WriterState* st = findWriter(this);
          if(st==nullptr || !writeZipDirectory(*st, entryName.c_str()))
            throw std::runtime_error("unable to allocate entry in game archive");
#else
          mz_bool status = mz_zip_writer_add_mem(&impl, entryName.c_str(), NULL, 0, MZ_NO_COMPRESSION);
          if(!status)
            throw std::runtime_error("unable to allocate entry in game archive");
#endif
          }
        entryName[i+1] = prev;
        }
      }
    return true;
    }
  if(fin!=nullptr) {
#ifdef __3DS__
    ReaderState* st = findReader(this);
    if(st==nullptr)
      throw std::runtime_error("unable to read game archive");
    readerCloseEntry(*st);
    mz_uint32 id = mz_uint32(-1);
    if(mz_zip_reader_locate_file_v2(&impl, entryName.c_str(), nullptr, 0, &id)) {
      mz_zip_archive_file_stat stat = {};
      if(!mz_zip_reader_file_stat(&impl,id,&stat))
        throw std::runtime_error("invalid entry in game archive");
      st->iter = mz_zip_reader_extract_iter_new(&impl, id, 0);
      if(st->iter == nullptr)
        throw std::runtime_error("unable to extract entry from game archive");
      st->active   = true;
      st->total    = stat.m_uncomp_size;
      st->consumed = 0;
      st->fetched  = 0;
      st->bufPos   = 0;
      st->bufLen   = 0;
      }
    readOffset = 0;
    return st->active;
#else
    mz_uint32 id = mz_uint32(-1);
    if(mz_zip_reader_locate_file_v2(&impl, entryName.c_str(), nullptr, 0, &id)) {
      mz_zip_archive_file_stat stat = {};
      if(!mz_zip_reader_file_stat(&impl,id,&stat) || stat.m_uncomp_size>entryBuf.max_size())
        throw std::runtime_error("invalid entry in game archive");
      entryBuf.resize(size_t(stat.m_uncomp_size));
      if(!mz_zip_reader_extract_to_mem(&impl,id,entryBuf.data(),entryBuf.size(),0))
        throw std::runtime_error("unable to extract entry from game archive");
      } else {
      entryBuf.clear();
      }
    readOffset = 0;
    return !entryBuf.empty();
#endif
    }
  return false;
  }

uint32_t Serialize::implDirectorySize(std::string_view e) {
  uint32_t count = 0;
  std::vector<char> filename;
  filename.reserve(256);
  for(mz_uint i=0; i<mz_zip_reader_get_num_files(&impl); ++i) {
    const auto length = mz_zip_reader_get_filename(&impl, i, nullptr, 0);
    if(length==0)
      throw std::runtime_error("unable to locate entry in game archive");
    filename.resize(length);
    if(mz_zip_reader_get_filename(&impl, i, filename.data(), length)!=length)
      throw std::runtime_error("unable to read entry name in game archive");
    std::string_view name(filename.data(), length-1);
    if(name.size()<=e.size() || !name.starts_with(e))
      continue;
    const auto child = name.substr(e.size());
    const auto separator = child.find('/');
    if(separator==std::string_view::npos || separator+1==child.size())
      ++count;
    }
  return count;
  }

void Serialize::writeBytes(const void* buf, size_t sz) {
  if(sz==0)
    return;
#ifdef __3DS__
  if(fout!=nullptr) {
    WriterState* st = findWriter(this);
    if(st==nullptr)
      throw std::runtime_error("unable to write entry in game archive");
    if(!writerEnsureEntry(*st, entryName))
      throw std::runtime_error("unable to write entry in game archive");
    if(uint64_t(st->entrySize)+uint64_t(sz)>0x7FFFFFFFull)
      throw std::runtime_error("save entry is too large");
    st->entryCrc = mz_crc32(st->entryCrc, static_cast<const mz_uint8*>(buf), sz);
    st->entrySize += uint32_t(sz);
    if(!writerWrite(*st, buf, sz))
      throw std::runtime_error("unable to write entry in game archive");
    return;
    }
#endif
  size_t at = entryBuf.size();
  entryBuf.resize(entryBuf.size()+sz);
  std::memcpy(&entryBuf[at],buf,sz);
  }

void Serialize::readBytes(void* buf, size_t sz) {
#ifdef __3DS__
  if(ReaderState* st = findReader(this)) {
    if(st->active) {
      readerRead(*st, buf, sz);
      return;
      }
    }
#endif
  if(fin==nullptr || readOffset>entryBuf.size() || sz>entryBuf.size()-readOffset)
    throw std::runtime_error("unable to read save-game file");
  std::memcpy(buf,&entryBuf[size_t(readOffset)],sz);
  readOffset+=sz;
  }

void Serialize::implWrite(const std::string& s) {
  uint32_t sz=uint32_t(s.size());
  implWrite(sz);
  writeBytes(s.data(),sz);
  }

void Serialize::implRead(std::string& s) {
  uint32_t sz=0;
  implRead(sz);
  s.resize(sz);
  if(sz>0)
    readBytes(&s[0],sz);
  }

void Serialize::implWrite(std::string_view s) {
  uint32_t sz=uint32_t(s.size());
  implWrite(sz);
  writeBytes(s.data(),sz);
  }

void Serialize::implWrite(WeaponState w) {
  implWrite(uint8_t(w));
  }

void Serialize::implRead(WeaponState &w) {
  implRead(reinterpret_cast<uint8_t&>(w));
  }

void Serialize::implWrite(const WayPoint* wptr) {
  implWrite(wptr ? wptr->name : "");
  }

void Serialize::implRead(const WayPoint*& wptr) {
  implRead(tmpStr);
  wptr = ctx==nullptr ? nullptr : ctx->findPoint(tmpStr,false);
  }

void Serialize::implWrite(const ScriptFn& fn) {
  uint32_t v = uint32_t(-1);
  if(fn.ptr<uint64_t(std::numeric_limits<uint32_t>::max()))
    v = uint32_t(fn.ptr);
  implWrite(v);
  }

void Serialize::implRead(ScriptFn& fn) {
  uint32_t v=0;
  implRead(v);
  if(v==std::numeric_limits<uint32_t>::max())
    fn.ptr = size_t(-1); else
    fn.ptr = v;
  }

void Serialize::implWrite(const Npc* npc) {
  uint32_t id = ctx==nullptr ? uint32_t(-1) : ctx->npcId(npc);
  implWrite(id);
  }

void Serialize::implRead(const Npc *&npc) {
  uint32_t id=uint32_t(-1);
  implRead(id);
  npc = ctx==nullptr ? nullptr : ctx->npcById(id);
  }

void Serialize::implWrite(Npc *npc) {
  uint32_t id = ctx==nullptr ? uint32_t(-1) : ctx->npcId(npc);
  implWrite(id);
  }

void Serialize::implRead(Npc *&npc) {
  uint32_t id=uint32_t(-1);
  read(id);
  npc = ctx==nullptr ? nullptr : ctx->npcById(id);
  }

void Serialize::implWrite(Interactive* mobsi) {
  uint32_t id = ctx==nullptr ? uint32_t(-1) : ctx->mobsiId(mobsi);
  implWrite(id);
  }

void Serialize::implRead(Interactive*& mobsi) {
  uint32_t id=uint32_t(-1);
  implRead(id);
  mobsi = ctx==nullptr ? nullptr : ctx->mobsiById(id);
  }

void Serialize::implWrite(const SaveGameHeader& p) {
  p.save(*this);
  }

void Serialize::implRead(SaveGameHeader& p) {
  p = SaveGameHeader(*this);
  }

void Serialize::implWrite(const Tempest::Pixmap& p) {
  implWrite(p, "png");
  }

void Serialize::implWrite(const Tempest::Pixmap& p, const char* ext) {
#ifdef __3DS__
  // The save preview is empty in the port; avoid allocating/encoding it.
  if(p.isEmpty())
    return;
#endif
  std::vector<uint8_t> tmp;
#ifdef __3DS__
  // 4 MiB cannot be allocated contiguously at frame time.
  tmp.reserve(64*1024);
#else
  tmp.reserve(4*1024*1024);
#endif
  Tempest::MemWriter w{tmp};
  p.save(w, ext);
  writeBytes(tmp.data(),tmp.size());
  }

void Serialize::implRead(Tempest::Pixmap& p) {
#ifdef __3DS__
  if(ReaderState* st = findReader(this)) {
    if(st->active) {
      const size_t remain = size_t(st->total - st->consumed);
      entryBuf.resize(remain);
      if(remain!=0)
        readBytes(entryBuf.data(),remain);
      const uint8_t dummy = 0;
      Tempest::MemReader r{remain!=0 ? entryBuf.data() : &dummy, remain};
      p = Tempest::Pixmap(r);
      readOffset = r.cursorPosition();
      entryBuf.clear();
      return;
      }
    }
#endif
  Tempest::MemReader r{&entryBuf[size_t(readOffset)],size_t(entryBuf.size()-readOffset)};
  p = Tempest::Pixmap(r);
  readOffset += r.cursorPosition();
  }

void Serialize::implWrite(const zenkit::INpc& h) {
  write(uint32_t(h.symbol_index()));
  write(h.id,h.name,h.slot,h.effect,int32_t(h.type));
  write(int32_t(h.flags));
  write(h.attribute,h.hitchance,h.protection,h.damage);
  write(h.damage_type,h.guild,h.level);
  write(h.mission);
  write(h.fight_tactic,h.weapon,h.voice,h.voice_pitch,h.body_mass);
  write(h.daily_routine,h.start_aistate);
  write(h.spawnpoint,h.spawn_delay,h.senses,h.senses_range);
  write(h.aivar);
  write(h.wp,h.exp,h.exp_next,h.lp,h.bodystate_interruptable_override,h.no_focus);
  }

void Serialize::readNpc(zenkit::DaedalusVm& vm, std::shared_ptr<zenkit::INpc>& h) {
  uint32_t instanceSymbol=0;
  read(instanceSymbol);

  auto sym = vm.find_symbol_by_index(instanceSymbol);

  if (sym != nullptr) {
    vm.allocate_instance(h, sym);
    } else {
    Tempest::Log::e("Cannot load serialized NPC ", instanceSymbol, ": Symbol not found.");
    }

  read(h->id,h->name,h->slot,h->effect, reinterpret_cast<int32_t&>(h->type));
  read(reinterpret_cast<int32_t&>(h->flags));
  read(h->attribute,h->hitchance,h->protection,h->damage);
  read(h->damage_type,h->guild,h->level);
  read(h->mission);
  read(h->fight_tactic,h->weapon,h->voice,h->voice_pitch,h->body_mass);
  read(h->daily_routine,h->start_aistate);
  read(h->spawnpoint,h->spawn_delay,h->senses,h->senses_range);
  read(h->aivar);
  read(h->wp,h->exp,h->exp_next,h->lp,h->bodystate_interruptable_override,h->no_focus);
  }

void Serialize::implWrite(const FpLock &fp) {
  fp.save(*this);
  }

void Serialize::implRead(FpLock &fp) {
  fp.load(*this);
  }

void Serialize::implWrite(const zenkit::AnimationSample& i) {
  writeBytes(&i,sizeof(i));
  }

void Serialize::implRead(zenkit::AnimationSample& i) {
  if (version() < 40) {
    read(i.position.x,i.position.y,i.position.z);
    read(i.rotation.x,i.rotation.y,i.rotation.z,i.rotation.w);
    } else {
    readBytes (&i,sizeof(i));
    }
  }
