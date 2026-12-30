// Copyright © 2023-2024 GothicKit Contributors.
// SPDX-License-Identifier: MIT
#include "zenkit/Vfs.hh"
#include "zenkit/Misc.hh"

#include "Internal.hh"
#include "zenkit/Error.hh"
#include "zenkit/Stream.hh"
#include "og_vfs_3ds.h"
#include "og_range_read.h"

#ifdef _ZK_WITH_ZIPPED_VDF
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include <miniz.h>
#endif

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <new>
#include <stack>
#include <unordered_map>
#include <vector>

namespace PortEngine {
	thread_local bool gVfsTinyPrefetch = false;
}

namespace zenkit {
	static constexpr std::size_t kHostChunk = 32 * 1024;
	// On the 3DS the materialized OpenGothic tree is large (several hundred
	// megabytes of worlds, textures, meshes and animation clips) and the heap
	// cannot hold it. Upstream ZenKit's mount_host/mount_disk read every file
	// (and every VDF archive) completely into memory. Instead keep only the
	// VFS directory tree in RAM and read file ranges lazily through the
	// descriptor's memory token.
	struct HostRange {
		std::string path;
		std::uint64_t offset = 0;
		std::uint64_t size = 0;
		bool toEnd = false;
		bool pooled = false;
	};

	static std::mutex& hostRangeMutex() {
		static std::mutex m;
		return m;
	}

	static std::unordered_map<void const*, std::unique_ptr<HostRange>>& hostRanges() {
		static auto* map = new std::unordered_map<void const*, std::unique_ptr<HostRange>>();
		return *map;
	}

	// Opening the multi-hundred-megabyte VDF archives through the 3DS SD
	// filesystem is expensive once per resource. Keep the handful of archive
	// handles open and reuse them across reads; each reader still keeps its
	// own logical position and cache.
	struct PooledFile {
		~PooledFile() { if (file) std::fclose(file); }
		FILE*        file = nullptr;
		std::vector<char> stdioBuf;
		std::uint64_t pos = 0;
		bool         posValid = false;
		bool         tiny = false;
		std::uint64_t lastUse = 0;
		std::mutex   sync;
	};

	// Keep the pool below newlib's 20-file limit: the game also holds the log,
	// mesh store, Legacy pak and collision caches open at the same time.
	static constexpr std::size_t kMaxPooledFiles = 6;

	static std::mutex& hostFilePoolMutex() {
		static std::mutex m;
		return m;
	}

	static std::unordered_map<std::string, std::shared_ptr<PooledFile>>& hostFilePool() {
		static auto* map = new std::unordered_map<std::string, std::shared_ptr<PooledFile>>();
		return *map;
	}

	static std::shared_ptr<PooledFile> acquirePooledFile(const std::string& path, bool tiny = false) {
		std::string key;
		if (tiny) {
			key.reserve(path.size() + 1);
			key.push_back('\x01');
			key += path;
		} else {
			key = path;
		}
		static std::uint64_t poolClock = 0;
		std::lock_guard<std::mutex> guard(hostFilePoolMutex());
		auto& pool = hostFilePool();
		auto it = pool.find(key);
		if (it != pool.end()) {
			it->second->lastUse = ++poolClock;
			return it->second;
		}
		if (pool.size() >= kMaxPooledFiles) {
			auto evict = pool.end();
			for (auto i = pool.begin(); i != pool.end(); ++i) {
				if (i->second.use_count() != 1) continue;
				if (evict == pool.end() || i->second->lastUse < evict->second->lastUse) evict = i;
			}
			if (evict == pool.end()) {
				for (auto i = pool.begin(); i != pool.end(); ++i)
					if (evict == pool.end() || i->second->lastUse < evict->second->lastUse) evict = i;
			}
			if (evict != pool.end()) pool.erase(evict);
		}
		auto pf = std::make_shared<PooledFile>();
		pf->file = std::fopen(path.c_str(), "rb");
		if (pf->file == nullptr) return nullptr;
		pf->tiny = tiny;
		if (tiny) {
			// Header-only readers ask for a few dozen bytes; stdio's read
			// buffer would otherwise still pull a full 32 KB chunk from SD.
			std::setvbuf(pf->file, nullptr, _IONBF, 0);
		} else {
			pf->stdioBuf.resize(kHostChunk);
			std::setvbuf(pf->file, pf->stdioBuf.data(), _IOFBF, pf->stdioBuf.size());
		}
		pf->lastUse = ++poolClock;
		pool.emplace(std::move(key), pf);
		return pf;
	}

	static std::byte const* registerHostRange(std::string path, std::uint64_t offset, std::uint64_t size, bool toEnd,
	                                          bool pooled = false) {
		auto range = std::make_unique<HostRange>();
		range->path = std::move(path);
		range->offset = offset;
		range->size = size;
		range->toEnd = toEnd;
		range->pooled = pooled;
		void const* token = range.get();
		std::lock_guard<std::mutex> guard(hostRangeMutex());
		hostRanges().emplace(token, std::move(range));
		return static_cast<std::byte const*>(token);
	}

	static HostRange const* findHostRange(std::byte const* token) {
		std::lock_guard<std::mutex> guard(hostRangeMutex());
		auto& map = hostRanges();
		auto it = map.find(static_cast<void const*>(token));
		if (it == map.end()) return nullptr;
		return it->second.get();
	}

	class HostFileRead final : public Read, public PortEngine::RangeReadable {
	public:
		HostFileRead(std::string const& path, std::uint64_t offset, std::uint64_t size, bool toEnd,
		             bool pooled = false)
		    : _m_base(offset), _m_path(path) {
			if (pooled) {
				_m_pool = acquirePooledFile(path, PortEngine::gVfsTinyPrefetch);
				if (!_m_pool || !_m_pool->file) return;
				_m_ok = true;
				if (toEnd) {
					std::lock_guard<std::mutex> guard(_m_pool->sync);
					if (std::fseek(_m_pool->file, 0, SEEK_END) == 0) {
						const long end = std::ftell(_m_pool->file);
						if (end >= 0 && static_cast<std::uint64_t>(end) > offset)
							_m_length = static_cast<std::uint64_t>(end) - offset;
					}
					_m_pool->posValid = false;
				} else {
					_m_length = size;
				}
				return;
			}
			_m_file = std::fopen(path.c_str(), "rb");
			if (_m_file == nullptr) return;
			_m_stdio.resize(kHostChunk);
			std::setvbuf(_m_file, _m_stdio.data(), _IOFBF, _m_stdio.size());
			_m_ok = true;
			if (toEnd) {
				if (std::fseek(_m_file, 0, SEEK_END) == 0) {
					const long end = std::ftell(_m_file);
					if (end >= 0 && static_cast<std::uint64_t>(end) > offset)
						_m_length = static_cast<std::uint64_t>(end) - offset;
				}
			} else {
				_m_length = size;
			}
		}

		~HostFileRead() noexcept override {
			if (_m_file != nullptr) std::fclose(_m_file);
		}

		std::unique_ptr<Read> openRange(std::uint64_t offset, std::uint64_t size) const override {
			if (!_m_ok || _m_path.empty()) return nullptr;
			auto sub = std::make_unique<HostFileRead>(_m_path, _m_base + offset, size, false, false);
			if (!sub->ok()) return nullptr;
			return sub;
		}

		bool ok() const noexcept { return _m_ok; }

		std::string read_line_then_ignore(std::string_view chars) noexcept override {
			// Most ASCII ZEN records fit in the current block. Leave boundary
			// crossings and EOF handling to ZenKit with the cursor untouched.
			if (_m_position >= _m_cachePos && _m_position < _m_cachePos + _m_cacheLen) {
				const auto* data = reinterpret_cast<const char*>(_m_cache.get());
				const auto* begin = data + std::size_t(_m_position - _m_cachePos);
				const auto* end = data + _m_cacheLen;
				auto* p = begin;
				while (p != end && *p != '\0' && *p != '\r' && *p != '\n') ++p;
				if (p != end) {
					const auto* next = p + 1;
					if (*p != '\0' && !chars.empty()) {
						while (next != end && *next != '\0' && chars.find(*next) != std::string_view::npos) ++next;
						if (next == end || *next == '\0') return Read::read_line_then_ignore(chars);
					}
					_m_position += next - begin;
					return std::string(begin, p);
				}
			}
			return Read::read_line_then_ignore(chars);
		}

		std::size_t read(void* buf, std::size_t len) noexcept override {
			if (!_m_ok || _m_position >= _m_length || len == 0) return 0;
			const std::size_t maxn = static_cast<std::size_t>(std::min<std::uint64_t>(len, _m_length - _m_position));
			unsigned char* out = static_cast<unsigned char*>(buf);
			std::size_t done = 0;
			while (done < maxn) {
				if (_m_position >= _m_cachePos && _m_position < _m_cachePos + _m_cacheLen) {
					const std::size_t off = static_cast<std::size_t>(_m_position - _m_cachePos);
					const std::size_t n = std::min(maxn - done, static_cast<std::size_t>(_m_cacheLen - off));
					std::memcpy(out + done, _m_cache.get() + off, n);
					_m_position += n;
					done += n;
					continue;
				}
				if (maxn - done >= kChunk / 2) {
					const std::size_t n = std::min(maxn - done, kChunk);
					if (!readRaw(_m_position, out + done, n)) break;
					_m_position += n;
					done += n;
					continue;
				}
				const std::size_t want = static_cast<std::size_t>(
				    std::min<std::uint64_t>(kHostChunk, _m_length - _m_position));
				std::size_t need = want;
				if (PortEngine::gVfsTinyPrefetch) {
					// Explicit one-off header read (ZTEX/MAN): do not pull
					// a full 32 KB chunk out of the VDF.
					const std::size_t request = maxn - done;
					need = std::min(want, std::max(request, std::size_t(64)));
				}
				if (!fillCache(_m_position, need)) {
					const std::size_t n = std::min(maxn - done, want);
					if (!readRaw(_m_position, out + done, n)) break;
					_m_position += n;
					done += n;
				}
			}
			return done;
		}

		void seek(ssize_t off, Whence whence) noexcept override {
			long long next = 0;
			switch (whence) {
			case Whence::BEG: next = off; break;
			case Whence::CUR: next = static_cast<long long>(_m_position) + off; break;
			case Whence::END: next = static_cast<long long>(_m_length) + off; break;
			}
			if (next < 0) return;
			if (static_cast<std::uint64_t>(next) > _m_length) return;
			_m_position = static_cast<std::uint64_t>(next);
		}

		[[nodiscard]] std::size_t tell() const noexcept override { return static_cast<std::size_t>(_m_position); }
		[[nodiscard]] bool eof() const noexcept override { return _m_position >= _m_length; }

	private:
		static constexpr std::size_t kChunk = kHostChunk;

		bool readAt(FILE* f, std::uint64_t& cachedPos, bool& cachedValid, std::uint64_t pos, void* dst,
		            std::size_t n) noexcept {
			if (f == nullptr) return false;
			if (!cachedValid || cachedPos != pos) {
				if (std::fseek(f, static_cast<long>(pos), SEEK_SET) != 0) {
					cachedValid = false;
					return false;
				}
				cachedPos = pos;
				cachedValid = true;
			}
			const std::size_t got = std::fread(dst, 1, n, f);
			if (got != 0) cachedPos += got;
			return got == n;
		}

		bool readRaw(std::uint64_t pos, void* dst, std::size_t n) noexcept {
			const std::uint64_t filePos = _m_base + pos;
			if (_m_pool) {
				std::lock_guard<std::mutex> guard(_m_pool->sync);
				return readAt(_m_pool->file, _m_pool->pos, _m_pool->posValid, filePos, dst, n);
			}
			return readAt(_m_file, _m_filePos, _m_filePosValid, filePos, dst, n);
		}

		bool fillCache(std::uint64_t pos, std::size_t want) noexcept {
			if (want > kChunk) want = kChunk;
			if (!_m_cache || _m_cacheCap < want) {
				auto* next = new (std::nothrow) unsigned char[want];
				if (!next) return false;
				_m_cache.reset(next);
				_m_cacheLen = 0;
				_m_cacheCap = want;
			}
			std::uint64_t filePos = _m_base + pos;
			std::size_t got = 0;
			if (_m_pool) {
				std::lock_guard<std::mutex> guard(_m_pool->sync);
				FILE* f = _m_pool->file;
				if (f == nullptr) return false;
				if (!_m_pool->posValid || _m_pool->pos != filePos) {
					if (std::fseek(f, static_cast<long>(filePos), SEEK_SET) != 0) {
						_m_pool->posValid = false;
						return false;
					}
					_m_pool->pos = filePos;
					_m_pool->posValid = true;
				}
				got = std::fread(_m_cache.get(), 1, want, f);
				if (got != 0) _m_pool->pos += got;
			} else {
				if (!readAt(_m_file, _m_filePos, _m_filePosValid, filePos, _m_cache.get(), want)) {
					_m_cacheLen = 0;
					return false;
					}
				got = want;
			}
			_m_cachePos = pos;
			_m_cacheLen = got;
			return got > 0;
		}

		FILE* _m_file = nullptr;
		std::shared_ptr<PooledFile> _m_pool;
		bool _m_ok = false;
		std::uint64_t _m_base = 0;
		std::uint64_t _m_length = 0;
		std::uint64_t _m_position = 0;
		std::uint64_t _m_cachePos = 0;
		std::size_t _m_cacheLen = 0;
		std::uint64_t _m_filePos = 0;
		bool _m_filePosValid = false;
		std::string _m_path;
		std::vector<char> _m_stdio;
		std::unique_ptr<unsigned char[]> _m_cache;
		std::size_t _m_cacheCap = 0;
	};

	std::unique_ptr<Read> openVobTreeFile(const std::string& path, size_t offset) {
		auto file = std::make_unique<HostFileRead>(path, offset, 0, true, false);
		if (!file->ok()) return nullptr;
		return file;
	}

	static constexpr std::string_view VFS_DISK_SIGNATURE_G1 = "PSVDSC_V2.00\r\n\r\n";
	static constexpr std::string_view VFS_DISK_SIGNATURE_G2 = "PSVDSC_V2.00\n\r\n\r";
	static constexpr std::string_view VFS_DISK_SIGNATURE_VDFSTOOL = "PSVDSC_V2.00\x1A\x1A\x1A\x1A";

	/// Volume header flags (VolumeHeader.Flags in Union VDFS).
	/// These indicate whether file data within the VDF is stored compressed.
	/// The catalog/file table is always uncompressed regardless of this flag;
	/// only the actual file contents at each entry's offset are affected.
	static constexpr uint32_t VFS_VOLUME_FLAG_NORMAL = 0x50; ///< 80 — file data is stored uncompressed
	static constexpr uint32_t VFS_VOLUME_FLAG_ZIPPED = 0xA0; ///< 160 — file data is stored as ZippedStream blocks

	VfsBrokenDiskError::VfsBrokenDiskError(std::string const& signature)
	    : Error("VFS disk signature not recognized: \"" + signature + "\"") {}

	VfsFileExistsError::VfsFileExistsError(std::string const& name) : Error("file exists: \"" + name + "\"") {}

	VfsNotFoundError::VfsNotFoundError(std::string const& name) : Error("not found: \"" + name + "\"") {}

	VfsFileDescriptor::VfsFileDescriptor(std::byte const* mem, size_t len, bool del, bool zip, size_t raw)
	    : memory(mem), size(len), raw_size(raw == 0 ? len : raw), zipped(zip), refcnt(del ? new size_t(1) : nullptr) {}

	VfsFileDescriptor::VfsFileDescriptor(VfsFileDescriptor const& cpy)
	    : memory(cpy.memory), size(cpy.size), raw_size(cpy.raw_size), zipped(cpy.zipped), refcnt(cpy.refcnt) {
		if (this->refcnt == nullptr) return;
		*this->refcnt += 1;
	}

	VfsFileDescriptor::~VfsFileDescriptor() noexcept {
		if (this->refcnt == nullptr) return;
		*this->refcnt -= 1;

		if (*this->refcnt == 0) {
			delete[] memory;
			delete this->refcnt;
		}
	}

	bool VfsNodeComparator::operator()(VfsNode const& a, VfsNode const& b) const noexcept {
		return icompare(a.name(), b.name());
	}

	bool VfsNodeComparator::operator()(VfsNode const& a, std::string_view b) const noexcept {
		return icompare(a.name(), b);
	}

	bool VfsNodeComparator::operator()(std::string_view a, VfsNode const& b) const noexcept {
		return icompare(a, b.name());
	}

	VfsNode::VfsNode(std::string_view name, time_t ts) : _m_name(name), _m_time(ts), _m_data(ChildContainer {}) {}

	VfsNode::VfsNode(std::string_view name, VfsFileDescriptor dev, time_t ts)
	    : _m_name(name), _m_time(ts), _m_data(dev) {}

	VfsNode::ChildContainer const& VfsNode::children() const {
		return std::get<ChildContainer>(_m_data);
	}

	std::string_view trim_trailing_whitespace(std::string_view s) {
		while (!s.empty() && std::isspace(s.back())) {
			s = s.substr(0, s.size() - 1);
		}

		return s;
	}

	VfsNode const* VfsNode::child(std::string_view name) const {
		auto& children = std::get<ChildContainer>(_m_data);

		name = trim_trailing_whitespace(name);
		auto it = children.find(name);
		if (it == children.end() || !iequals(it->name(), name)) return nullptr;
		return &*it;
	}

	VfsNode* VfsNode::child(std::string_view name) {
		auto& children = std::get<ChildContainer>(_m_data);

		name = trim_trailing_whitespace(name);
		auto it = children.find(name);
		if (it == children.end() || !iequals(it->name(), name)) return nullptr;
		return const_cast<VfsNode*>(&*it);
	}

	VfsNode* VfsNode::create(VfsNode node) {
		this->remove(node.name());

		auto& children = std::get<ChildContainer>(_m_data);
		auto it = children.insert(std::move(node));
		return const_cast<VfsNode*>(&*it.first);
	}

	bool VfsNode::remove(std::string_view name) {
		auto& children = std::get<ChildContainer>(_m_data);

		name = trim_trailing_whitespace(name);
		auto it = children.find(name);
		if (it == children.end() || !iequals(it->name(), name)) return false;

		children.erase(it);
		return true;
	}

	std::unique_ptr<Read> VfsNode::open_read() const {
		auto fd = std::get<VfsFileDescriptor>(_m_data);
		if (HostRange const* range = findHostRange(fd.memory)) {
			auto reader = std::make_unique<HostFileRead>(range->path, range->offset, range->size, range->toEnd,
			                                             range->pooled);
			if (reader->ok()) return reader;
			return Read::from(fd.memory, 0);
		}
		auto reader = Read::from(fd.memory, fd.size);

#ifdef _ZK_WITH_ZIPPED_VDF
		if (fd.zipped) {
			auto zipped = Read::from_zipped(std::move(reader));
			if (zipped != nullptr) {
				return zipped;
			}

			// ZippedStream header validation failed (e.g. raw Ogg Vorbis audio).
			// Fall back to raw data using the catalog entry size.
			return Read::from(fd.memory, fd.raw_size);
		}
#endif

		return reader;
	}

	VfsNode VfsNode::directory(std::string_view name) {
		return directory(name, -1);
	}

	VfsNode VfsNode::file(std::string_view name, VfsFileDescriptor dev) {
		return file(name, dev, -1);
	}

	VfsNode VfsNode::directory(std::string_view name, std::time_t ts) {
		return VfsNode(name, ts);
	}

	VfsNode VfsNode::file(std::string_view name, VfsFileDescriptor dev, std::time_t ts) {
		return VfsNode(name, dev, ts);
	}

	VfsNodeType VfsNode::type() const noexcept {
		return std::holds_alternative<VfsFileDescriptor>(_m_data) ? VfsNodeType::FILE : VfsNodeType::DIRECTORY;
	}

	std::time_t VfsNode::time() const noexcept {
		return _m_time;
	}

	std::string const& VfsNode::name() const noexcept {
		return _m_name;
	}

	Vfs::Vfs() : _m_root(VfsNode::directory("/")) {}

	VfsNode const* Vfs::resolve(std::string_view path) const noexcept {
		auto* context = &_m_root;

		while (context != nullptr && !path.empty()) {
			auto next = path.find('/');
			if (next == 0) {
				path = path.substr(next + 1);
				continue;
			}

			auto name = path.substr(0, next);
			context = context->child(name);

			if (next == std::string_view::npos) break;

			path = path.substr(next + 1);
		}

		return context;
	}

	VfsNode const* Vfs::find(std::string_view name) const noexcept {
		std::stack<VfsNode const*> tree {{&_m_root}};

		while (!tree.empty()) {
			auto* node = tree.top();
			tree.pop();

			if (auto* child = node->child(name); child != nullptr) return child;

			auto& children = node->children();
			for (auto const& x : children) {
				if (x.type() == VfsNodeType::FILE) continue;

				tree.push(&x);
			}
		}

		return nullptr;
	}

	VfsNode* Vfs::resolve(std::string_view path) noexcept {
		return const_cast<VfsNode*>(const_cast<Vfs const*>(this)->resolve(path));
	}

	VfsNode* Vfs::find(std::string_view name) noexcept {
		return const_cast<VfsNode*>(const_cast<Vfs const*>(this)->find(name));
	}

	static uint32_t count_nodes(VfsNode const* node) {
		uint32_t count = 1; /* self */

		if (node->type() == VfsNodeType::DIRECTORY) {
			for (auto& child : node->children()) {
				count += count_nodes(&child);
			}
		}

		return count;
	}

	static std::uint32_t vfs_unix_to_dos_time(std::time_t unix_) noexcept {
		tm t = *gmtime(&unix_);

		uint32_t dos = 0;
		dos |= (t.tm_year - 80) << 25;
		dos |= (t.tm_mon + 1) << 21;
		dos |= (t.tm_mday) << 16;
		dos |= (t.tm_hour) << 11;
		dos |= (t.tm_min) << 5;
		dos |= (t.tm_sec / 2);

		return dos;
	}

#ifdef _ZK_WITH_ZIPPED_VDF
	/// Default ZippedStream block size (8 KB), matching Union's default.
	static constexpr uint32_t VFS_ZIPPED_BLOCK_SIZE = 8192;

	/// Returns true if the file name has a .WAV or .OGG extension (case-insensitive).
	/// These files are stored uncompressed in zipped VDFs, following Union's convention.
	static bool vfs_is_wave_file(std::string_view name) {
		if (name.size() < 4) return false;
		auto ext = name.substr(name.size() - 4);
		return iequals(ext, ".wav") || iequals(ext, ".ogg");
	}

	/// Writes file data as a ZippedStream to the output.
	///
	/// ZippedStream layout:
	///   Stream header:  Length (4) | BlockSize (4) | BlocksCount (4)
	///   Per block (interleaved):
	///     Block header:  LengthSource (4) | LengthCompressed (4) | BlockSize (4)
	///     Block data:    [LengthCompressed bytes of zlib-compressed data]
	static void vfs_write_zipped(Write* w, std::byte const* data, size_t size) {
		uint32_t block_size = VFS_ZIPPED_BLOCK_SIZE;
		uint32_t blocks_count = static_cast<uint32_t>((size + block_size - 1) / block_size);

		// Write stream header
		w->write_uint(static_cast<uint32_t>(size)); // Length (uncompressed)
		w->write_uint(block_size);                  // BlockSize
		w->write_uint(blocks_count);                // BlocksCount

		// Write each block: header + compressed data (interleaved)
		std::vector<uint8_t> cmp_buf;
		for (uint32_t i = 0; i < blocks_count; i++) {
			size_t src_offset = static_cast<size_t>(i) * block_size;
			uint32_t src_len = static_cast<uint32_t>(std::min<size_t>(block_size, size - src_offset));

			mz_ulong cmp_len = mz_compressBound(src_len);
			cmp_buf.resize(cmp_len);

			int res =
			    mz_compress(cmp_buf.data(), &cmp_len, reinterpret_cast<uint8_t const*>(data + src_offset), src_len);
			assert(res == MZ_OK && "mz_compress failed with a correctly sized buffer — this is a bug");

			// Block header
			w->write_uint(src_len);                        // LengthSource
			w->write_uint(static_cast<uint32_t>(cmp_len)); // LengthCompressed
			w->write_uint(block_size);                     // BlockSize

			// Block data
			w->write(cmp_buf.data(), cmp_len);
		}
	}

	void Vfs::save_compressed(Write* w, GameVersion version, time_t unix_t) const {
		save_internal(w, version, unix_t, true);
	}
#endif // _ZK_WITH_ZIPPED_VDF

	void Vfs::save(Write* w, GameVersion version, time_t unix_t) const {
		save_internal(w, version, unix_t, false);
	}

	void Vfs::save_internal(Write* w, GameVersion version, time_t unix_t, [[maybe_unused]] bool compressed) const {
		std::vector<std::byte> catalog;
		auto write_catalog = Write::to(&catalog);

		// Skip the header, we'll write it at the end.
		unsigned header_size = 256 + 16 + 6 * 4;
		unsigned catalog_size = (count_nodes(&_m_root) - 1) * (64 + 4 * 4); // -1 because the root node is not counted
		w->seek(header_size + catalog_size, Whence::BEG);

		std::vector<std::byte> cache;
		std::string name;
		uint32_t index = 0;
		uint32_t files = 0;

		std::function<void(VfsNode const*)> write_node = [&](VfsNode const* node) {
			unsigned i = 0;
			std::vector<std::pair<uint32_t, VfsNode const*>> dirs;

			for (auto& child : node->children()) {
				name = child.name();
				name.resize(64, '\x20');

				write_catalog->write_string(name);

				if (child.type() == VfsNodeType::FILE) {
					auto rd = child.open_read();
					rd->seek(0, Whence::END);
					auto sz = rd->tell();
					rd->seek(0, Whence::BEG);

					cache.resize(sz);
					rd->read(cache.data(), sz);

					write_catalog->write_uint(w->tell()); // Offset
					write_catalog->write_uint(sz);        // Size (always uncompressed)
					write_catalog->write_uint(i + 1 == node->children().size() ? 0x40000000 : 0); // Type

#ifdef _ZK_WITH_ZIPPED_VDF
					if (compressed && !vfs_is_wave_file(child.name())) {
						vfs_write_zipped(w, cache.data(), sz);
					} else {
						w->write(cache.data(), sz);
					}
#else
					w->write(cache.data(), sz);
#endif

					files += 1;
				} else {
					dirs.emplace_back(write_catalog->tell(), &child);
					write_catalog->write_uint(0);                                                          // Offset
					write_catalog->write_uint(0);                                                          // Size
					write_catalog->write_uint(i + 1 == node->children().size() ? 0xC0000000 : 0x80000000); // Type
				}

				write_catalog->write_uint(0); // Attributes

				i++;
				index++;
			}

			for (auto [off, dir] : dirs) {
				auto here = static_cast<ssize_t>(write_catalog->tell());
				write_catalog->seek(off, Whence::BEG);
				write_catalog->write_uint(index);
				write_catalog->seek(here, Whence::BEG);

				write_node(dir);
			}
		};

		write_node(&_m_root);

		// Write the header
		std::string comment = "Created using ZenKit";
		comment.resize(256, '\x1A');

		auto off = w->tell();
		w->seek(0, Whence::BEG);
		w->write_string(comment);
		w->write_string(version == GameVersion::GOTHIC_1 ? VFS_DISK_SIGNATURE_G1 : VFS_DISK_SIGNATURE_G2);
		w->write_uint(index);
		w->write_uint(files);
		w->write_uint(unix_t == 0 ? vfs_unix_to_dos_time(time(nullptr)) : vfs_unix_to_dos_time(unix_t));
		w->write_uint(off + catalog.size());
		w->write_uint(header_size);
#ifdef _ZK_WITH_ZIPPED_VDF
		w->write_uint(compressed ? VFS_VOLUME_FLAG_ZIPPED : VFS_VOLUME_FLAG_NORMAL);
#else
		w->write_uint(VFS_VOLUME_FLAG_NORMAL);
#endif
		w->seek(static_cast<ssize_t>(header_size), Whence::BEG);
		w->write(catalog.data(), catalog.size());
	}

	static std::time_t vfs_dos_to_unix_time(std::uint32_t dos) noexcept;

	void Vfs::mount_disk(std::filesystem::path const& host, VfsOverwriteBehavior overwrite) {
		std::error_code ec;
		const auto fileSize = std::filesystem::file_size(host, ec);
		if (ec || fileSize == 0) {
			throw VfsBrokenDiskError {"<unreadable>"};
		}
		const std::string path = host.generic_string();
		const std::uint64_t size = static_cast<std::uint64_t>(fileSize);
		auto r = std::make_unique<HostFileRead>(path, 0, size, false, true);
		if (!r->ok()) {
			throw VfsBrokenDiskError {"<unreadable>"};
		}

		auto comment = r->read_string(256);
		auto signature = r->read_string(16);
		[[maybe_unused]] auto entry_count = r->read_uint();
		[[maybe_unused]] auto file_count = r->read_uint();
		auto timestamp = vfs_dos_to_unix_time(r->read_uint());
		[[maybe_unused]] auto archive_size = r->read_uint();
		auto catalog_offset = r->read_uint();
		auto volume_flags = r->read_uint();

		bool zipped = false;
		if (volume_flags == VFS_VOLUME_FLAG_NORMAL) {
			zipped = false;
		} else if (volume_flags == VFS_VOLUME_FLAG_ZIPPED) {
#ifdef _ZK_WITH_ZIPPED_VDF
			zipped = true;
#else
			throw VfsBrokenDiskError {"Detected compressed VDF (build ZenKit with ZK_ENABLE_ZIPPED_VDF=ON to enable support)"};
#endif
		} else {
			ZKLOGW("Vfs", "Unknown volume flags: 0x%X (%u), assuming uncompressed", volume_flags, volume_flags);
		}

		if (signature == VFS_DISK_SIGNATURE_VDFSTOOL) {
			ZKLOGI("Vfs", "VDFS tool disk detected");
		} else if (signature == VFS_DISK_SIGNATURE_G1) {
			ZKLOGD("Vfs", "Gothic 1 disk detected");
		} else if (signature == VFS_DISK_SIGNATURE_G2) {
			ZKLOGD("Vfs", "Gothic 2 disk detected");
		} else {
			throw VfsBrokenDiskError {signature};
		}

		if (auto it = comment.find('\x1A'); it != std::string::npos) {
			comment.resize(it);
		}

		if (catalog_offset == 0) {
			catalog_offset = r->tell();
		}

		std::function<bool(VfsNode*)> load_entry =
		    [&load_entry, overwrite, catalog_offset, timestamp, zipped, &r, path, size](VfsNode* parent) {
			    auto e_name = r->read_string(64);
			    auto e_offset = r->read_uint();
			    auto e_size = r->read_uint();
			    auto e_type = r->read_uint();
			    [[maybe_unused]] auto attributes = r->read_uint();

			    auto it = std::find_if(e_name.rbegin(), e_name.rend(), [](char c) {
				    return !std::isspace(static_cast<unsigned char>(c));
			    });
			    if (it != e_name.rend()) {
				    auto n = e_name.rend() - it;
				    e_name.resize(static_cast<unsigned long>(n));
			    }

			    VfsNode* existing = parent->child(e_name);
			    bool dir = (e_type & 0x80000000) != 0;
			    bool last = (e_type & 0x40000000) != 0;

			    ZKLOGT("Vfs",
			           "Parsing node name='%s' offset=%x size=%x dir=%d last=%d existing='%s'",
			           e_name.c_str(),
			           e_offset,
			           e_size,
			           dir,
			           last,
			           existing == nullptr ? "(NIL)" : existing->name().c_str());

			    if (dir) {
				    if (existing == nullptr) {
					    existing = parent->create(VfsNode::directory(e_name, timestamp));
				    } else if (existing->type() != VfsNodeType::DIRECTORY) {
					    switch (overwrite) {
					    case VfsOverwriteBehavior::NONE:
						    return last;
					    case VfsOverwriteBehavior::NEWER:
						    if (existing->time() <= timestamp) {
							    return last;
						    }
						    break;
					    case VfsOverwriteBehavior::OLDER:
						    if (existing->time() >= timestamp) {
							    return last;
						    }
						    break;
					    case VfsOverwriteBehavior::ALL:
						    break;
					    }
					    parent->remove(e_name);
					    existing = parent->create(VfsNode::directory(e_name, timestamp));
				    }

				    auto self_offset = r->tell();
				    r->seek(static_cast<ssize_t>(catalog_offset + e_offset * 80), Whence::BEG);
				    while (!load_entry(existing))
					    ;
				    r->seek(static_cast<ssize_t>(self_offset), Whence::BEG);
			    } else {
				    if (zipped ? (e_offset >= size) : (std::uint64_t(e_offset) + e_size > size)) {
					    return last;
				    }

				    if (existing != nullptr) {
					    switch (overwrite) {
					    case VfsOverwriteBehavior::NONE:
						    return last;
					    case VfsOverwriteBehavior::NEWER:
						    if (existing->time() <= timestamp) {
							    return last;
						    }
						    break;
					    case VfsOverwriteBehavior::OLDER:
						    if (existing->time() >= timestamp) {
							    return last;
						    }
						    break;
					    case VfsOverwriteBehavior::ALL:
						    break;
					    }
					    parent->remove(e_name);
				    }

				    const std::size_t desc_size = zipped ? static_cast<std::size_t>(size - e_offset)
				                                         : static_cast<std::size_t>(e_size);
				    std::byte const* token = registerHostRange(path, e_offset, e_size, false, true);
				    (void)parent->create(
				        VfsNode::file(e_name, VfsFileDescriptor {token, desc_size, false, zipped, e_size}, timestamp));
			    }

			    return last;
		    };

		r->seek(catalog_offset, Whence::BEG);
		while (!load_entry(&_m_root))
			;
	}

	static std::time_t vfs_dos_to_unix_time(std::uint32_t dos) noexcept {
		tm t {};

		t.tm_year = static_cast<int32_t>((dos >> 25) & 0x7F) + 80;
		t.tm_mon = static_cast<int32_t>((dos >> 21) & 0xF) - 1;
		t.tm_mday = static_cast<int32_t>((dos >> 16) & 0x1F);
		t.tm_hour = static_cast<int32_t>((dos >> 11) & 0x1F);
		t.tm_min = static_cast<int32_t>((dos >> 5) & 0x3F);
		t.tm_sec = static_cast<int32_t>((dos >> 0) & 0x1F) * 2;

		return mktime(&t);
	}

	void Vfs::mount_disk(Read* buf, VfsOverwriteBehavior overwrite) {
		buf->seek(0, Whence::END);
		auto size = buf->tell();
		buf->seek(0, Whence::BEG);

		auto mem = std::make_unique<std::byte[]>(size);
		buf->read(mem.get(), size);

		this->mount_disk(mem.get(), size, overwrite);
		_m_data.push_back(std::move(mem));
	}

	VfsNode const& Vfs::root() const noexcept {
		return _m_root;
	}

	void Vfs::mount(VfsNode node, std::string_view parent, VfsOverwriteBehavior overwrite) {
		VfsNode* pNode = this->resolve(parent);
		if (pNode == nullptr) {
			throw VfsNotFoundError {std::string {parent}};
		}

		if (pNode->type() != VfsNodeType::DIRECTORY) {
			throw VfsFileExistsError {std::string {parent}};
		}

		std::stack<VfsNode*> sourceTree {{&node}};
		std::stack<VfsNode*> destTree {{pNode}};

		while (!sourceTree.empty()) {
			VfsNode* source = sourceTree.top();
			sourceTree.pop();

			VfsNode* dest = destTree.top();
			destTree.pop();

			VfsNode* existing = dest->child(source->name());
			if (existing == nullptr) {
				dest->create(std::move(*source));
				continue;
			}

			if (existing->type() == VfsNodeType::FILE || source->type() == VfsNodeType::FILE) {
				switch (overwrite) {
				case VfsOverwriteBehavior::NONE:
					continue;
				case VfsOverwriteBehavior::ALL:
					break;
				case VfsOverwriteBehavior::NEWER:
					if (existing->time() <= source->time()) continue;
					break;
				case VfsOverwriteBehavior::OLDER:
					if (existing->time() >= source->time()) continue;
					break;
				}

				dest->remove(existing->name());
				dest->create(std::move(*source));
			} else {
				// Both are directories, merge them.
				for (auto& child : source->children()) {
					sourceTree.push(const_cast<VfsNode*>(&child));
					destTree.push(existing);
				}
			}
		}
	}

	VfsNode& Vfs::mkdir(std::string_view path) {
		auto* context = &_m_root;

		while (!path.empty()) {
			auto next = path.find('/');
			if (next == 0) {
				path = path.substr(next + 1);
				continue;
			}

			auto name = path.substr(0, next);

			if (auto it = context->child(name); it == nullptr) {
				auto now = std::chrono::system_clock::now();
				context = context->create(VfsNode::directory(name, std::chrono::system_clock::to_time_t(now)));
			} else if (it->type() == VfsNodeType::FILE) {
				throw VfsFileExistsError {std::string {name}};
			} else {
				context = it;
			}

			if (next == std::string_view::npos) break;
			path = path.substr(next + 1);
		}

		return *context;
	}

	bool Vfs::remove(std::string_view path) {
		auto lastSlash = path.rfind('/');
		auto parentPath = path.substr(0, lastSlash == std::string_view::npos ? 0 : lastSlash);
		auto childName = path.substr(lastSlash + 1);

		VfsNode* pNode = this->resolve(parentPath);
		if (pNode == nullptr) return false;
		return pNode->remove(childName);
	}

	void Vfs::mount_host(std::filesystem::path const& sourcePath,
	                     std::string_view mountPoint,
	                     VfsOverwriteBehavior overwrite) {
		auto root = VfsNode::directory(sourcePath.filename().string());

		std::function<void(VfsNode*, std::filesystem::path const&)> load_directory =
		    [this, &load_directory](VfsNode* parent, std::filesystem::path const& host) {
			    for (auto const& ref : std::filesystem::directory_iterator(host)) {
				    auto const& path = ref.path();

				    if (ref.is_directory()) {
					    VfsNode* newP = parent->create(VfsNode::directory(path.filename().string(), 0));
					    load_directory(newP, path);
				    } else {
					    const std::string fullPath = path.generic_string();
					    std::byte const* token = registerHostRange(fullPath, 0, 0, true);
					    parent->create(VfsNode::file(path.filename().string(),
					                                 VfsFileDescriptor {token, 0, false},
					                                 0));
				    }
			    }
		    };

		load_directory(&root, sourcePath);

		for (auto& child : root.children()) {
			this->mount(child, mountPoint, overwrite);
		}
	}

	void Vfs::mount_disk(std::byte const* buf, std::size_t size, VfsOverwriteBehavior overwrite) {
		auto r = Read::from(buf, size);

		auto comment = r->read_string(256);
		auto signature = r->read_string(16);
		[[maybe_unused]] auto entry_count = r->read_uint();
		[[maybe_unused]] auto file_count = r->read_uint();
		auto timestamp = vfs_dos_to_unix_time(r->read_uint());
		[[maybe_unused]] auto archive_size = r->read_uint();
		auto catalog_offset = r->read_uint();
		auto volume_flags = r->read_uint();

		bool zipped = false;
		if (volume_flags == VFS_VOLUME_FLAG_NORMAL) {
			zipped = false;
		} else if (volume_flags == VFS_VOLUME_FLAG_ZIPPED) {
#ifdef _ZK_WITH_ZIPPED_VDF
			zipped = true;
#else
			throw VfsBrokenDiskError {"Detected compressed VDF (build ZenKit with ZK_ENABLE_ZIPPED_VDF=ON to enable support)"};
#endif
		} else {
			ZKLOGW("Vfs", "Unknown volume flags: 0x%X (%u), assuming uncompressed", volume_flags, volume_flags);
		}

		if (signature == VFS_DISK_SIGNATURE_VDFSTOOL) {
			ZKLOGI("Vfs", "VDFS tool disk detected");
		} else if (signature == VFS_DISK_SIGNATURE_G1) {
			ZKLOGD("Vfs", "Gothic 1 disk detected");
		} else if (signature == VFS_DISK_SIGNATURE_G2) {
			ZKLOGD("Vfs", "Gothic 2 disk detected");
		} else {
			throw VfsBrokenDiskError {signature};
		}

		if (auto it = comment.find('\x1A'); it != std::string::npos) {
			comment.resize(it);
		}

		if (catalog_offset == 0) {
			catalog_offset = r->tell();
		}

		std::function<bool(VfsNode*)> load_entry =
		    [&load_entry, overwrite, catalog_offset, timestamp, zipped, &r, buf, size](VfsNode* parent) {
			    auto e_name = r->read_string(64);
			    auto e_offset = r->read_uint();
			    auto e_size = r->read_uint();
			    auto e_type = r->read_uint();
			    [[maybe_unused]] auto attributes = r->read_uint();

			    // Find the first non-space char from the end (refer #77)
			    auto it = std::find_if(e_name.rbegin(), e_name.rend(), [](char c) {
				    return !std::isspace(static_cast<unsigned char>(c));
			    });

			    if (it != e_name.rend()) {
				    auto n = e_name.rend() - it;
				    e_name.resize(static_cast<unsigned long>(n));
			    }

			    VfsNode* existing = parent->child(e_name);
			    bool dir = (e_type & 0x80000000) != 0;
			    bool last = (e_type & 0x40000000) != 0;

			    ZKLOGT("Vfs",
			           "Parsing node name='%s' offset=%x size=%x dir=%d last=%d existing='%s'",
			           e_name.c_str(),
			           e_offset,
			           e_size,
			           dir,
			           last,
			           existing == nullptr ? "(NIL)" : existing->name().c_str());

			    if (dir) {
				    if (existing == nullptr) {
					    existing = parent->create(VfsNode::directory(e_name, timestamp));
				    } else if (existing->type() != VfsNodeType::DIRECTORY) {
					    switch (overwrite) {
					    case VfsOverwriteBehavior::NONE:
						    return last;
					    case VfsOverwriteBehavior::NEWER:
						    if (existing->time() <= timestamp) {
							    return last;
						    }
						    break;
					    case VfsOverwriteBehavior::OLDER:
						    if (existing->time() >= timestamp) {
							    return last;
						    }
						    break;
					    case VfsOverwriteBehavior::ALL:
						    break;
					    }

					    parent->remove(e_name);
					    existing = parent->create(VfsNode::directory(e_name, timestamp));
				    }

				    auto self_offset = r->tell();
				    r->seek(catalog_offset + e_offset * 80, Whence::BEG);
				    while (!load_entry(existing))
					    ;
				    r->seek(static_cast<ssize_t>(self_offset), Whence::BEG);
			    } else {
				    // For zipped VDFs, entry.Size is the uncompressed size; the actual
				    // compressed data at e_offset is smaller. Only check offset validity.
				    // For normal VDFs, the full extent must fit within the archive.
				    if (zipped ? (e_offset >= size) : (e_offset + e_size > size)) {
					    return last;
				    }

				    if (existing != nullptr) {
					    switch (overwrite) {
					    case VfsOverwriteBehavior::NONE:
						    return last;
					    case VfsOverwriteBehavior::NEWER:
						    if (existing->time() <= timestamp) {
							    return last;
						    }
						    break;
					    case VfsOverwriteBehavior::OLDER:
						    if (existing->time() >= timestamp) {
							    return last;
						    }
						    break;
					    case VfsOverwriteBehavior::ALL:
						    break;
					    }

					    parent->remove(e_name);
				    }

				    // For zipped files, the descriptor gets the full remaining buffer
				    // so ReadZipped can read the compressed stream. raw_size preserves
				    // the catalog entry size for fallback (e.g. raw audio files).
				    auto desc_size = zipped ? (size - e_offset) : static_cast<std::size_t>(e_size);
				    (void) parent->create(
				        VfsNode::file(e_name,
				                      VfsFileDescriptor {buf + e_offset, desc_size, false, zipped, e_size},
				                      timestamp));
			    }

			    return last;
		    };

		r->seek(catalog_offset, Whence::BEG);
		while (!load_entry(&_m_root))
			;
	}
} // namespace zenkit

namespace PortEngine {
void setVfsTinyPrefetch(bool on) {
	gVfsTinyPrefetch = on;
}
} // namespace PortEngine
