#include "pak_vfs.h"
#include "g3ds/pak.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace PortEngine {

namespace {

bool safeRelativePath(std::string raw, fs::path& out) {
	for (char& c : raw)
		if (c == '\\') c = '/';
	if (raw.empty() || raw[0] == '/' || raw.find(':') != std::string::npos) return false;
	fs::path p;
	std::size_t start = 0;
	while (start <= raw.size()) {
		const std::size_t slash = raw.find('/', start);
		const std::string part = raw.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
		if (part == "..") return false;
		if (!part.empty() && part != ".") p /= part;
		if (slash == std::string::npos) break;
		start = slash + 1;
	}
	if (p.empty()) return false;
	out = std::move(p);
	return true;
}

} // namespace

bool dataPakHasVfs(const char* pakPath, uint32_t* entryCount) {
	g3::Pak pak;
	if (pakPath == nullptr || !pak.open(pakPath)) return false;
	uint32_t n = 0;
	for (uint32_t i = 0; i < pak.count(); ++i) {
		const char* name = pak.name(pak.entry(i));
		if (name != nullptr && std::string_view(name).rfind("vfs/", 0) == 0) ++n;
	}
	if (entryCount) *entryCount = n;
	return n != 0;
}

bool materializeDataPakVfs(const char* pakPath, const std::string& destDir,
                           PakVfsStats* stats, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	g3::Pak pak;
	if (pakPath == nullptr || !pak.open(pakPath)) return fail("cannot open data.pak as G3PK");
	std::error_code ec;
	fs::create_directories(destDir, ec);
	if (ec) return fail("cannot create VFS directory: " + ec.message());
	PakVfsStats st;
	for (uint32_t i = 0; i < pak.count(); ++i) {
		const g3::PakEntry& e = pak.entry(i);
		const char* name = pak.name(e);
		if (name == nullptr) continue;
		std::string_view sv(name);
		if (sv.rfind("vfs/", 0) != 0) continue;
		fs::path rel;
		if (!safeRelativePath(std::string(sv.substr(4)), rel)) continue;
		const fs::path dst = fs::path(destDir) / rel;
		fs::create_directories(dst.parent_path(), ec);
		if (ec) return fail("cannot create directory for " + std::string(sv) + ": " + ec.message());
		std::vector<uint8_t> buf(e.size ? e.size : 1);
		if (e.size && !pak.read(e, buf.data())) return fail("cannot read pak entry " + std::string(sv));
		std::ofstream out(dst, std::ios::binary | std::ios::trunc);
		if (!out) return fail("cannot create " + dst.string());
		if (e.size) out.write(reinterpret_cast<const char*>(buf.data()), std::streamsize(e.size));
		out.close();
		if (!out) return fail("cannot write " + dst.string());
		++st.entries;
		st.bytes += e.size;
	}
	if (stats) *stats = st;
	return true;
}

std::string makeUniqueTempDir(const char* tag) {
	std::error_code ec;
	fs::path base = fs::temp_directory_path(ec);
	if (ec || base.empty()) base = fs::path(".");
	const auto ticks = std::chrono::high_resolution_clock::now().time_since_epoch().count();
	const uint64_t salt = uint64_t(reinterpret_cast<uintptr_t>(&base)) ^ uint64_t(ticks);
	base /= std::string("g3ds-") + (tag ? tag : "pak") + "-" + std::to_string(salt);
	for (int attempt = 0; attempt < 64; ++attempt) {
		fs::path cand = base;
		if (attempt) cand += "-" + std::to_string(attempt);
		std::error_code mk;
		if (fs::create_directories(cand, mk) && !mk) return cand.string();
	}
	return (base / "fallback").string();
}

void removeDirTree(const std::string& dir) {
	if (dir.empty()) return;
	std::error_code ec;
	fs::remove_all(dir, ec);
}

} // namespace PortEngine
