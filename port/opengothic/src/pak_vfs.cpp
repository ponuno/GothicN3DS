#include "pak_vfs.h"
#include "g3ds/pak.h"
#include "g3ds/tex.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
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

static void putU32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
	if (off + 4 > b.size()) b.resize(off + 4, 0);
	std::memcpy(b.data() + off, &v, 4);
}

static std::vector<uint8_t> makeDdsRGBA8(uint32_t w, uint32_t h, const std::vector<uint8_t>& rgba) {
	std::vector<uint8_t> dds(128, 0);
	std::memcpy(dds.data(), "DDS ", 4);
	putU32(dds, 4, 124); // dwSize
	putU32(dds, 8, 0x1u | 0x2u | 0x4u | 0x8u | 0x1000u); // CAPS|HEIGHT|WIDTH|PITCH|PIXELFORMAT
	putU32(dds, 12, h);
	putU32(dds, 16, w);
	putU32(dds, 20, w * 4u); // pitch
	putU32(dds, 24, 0);      // depth
	putU32(dds, 28, 1);      // mip count
	putU32(dds, 76, 32);     // ddspf.dwSize
	putU32(dds, 80, 0x41u);  // DDPF_ALPHAPIXELS|DDPF_RGB
	putU32(dds, 84, 0);      // fourCC
	putU32(dds, 88, 32);
	putU32(dds, 92, 0x000000ffu);
	putU32(dds, 96, 0x0000ff00u);
	putU32(dds, 100, 0x00ff0000u);
	putU32(dds, 104, 0xff000000u);
	putU32(dds, 108, 0x1000u); // DDSCAPS_TEXTURE
	const size_t n = size_t(w) * h * 4u;
	const size_t old = dds.size();
	dds.resize(old + n);
	if (rgba.size() >= n) std::memcpy(dds.data() + old, rgba.data(), n);
	return dds;
}

bool materializeBakedTextures(const char* pakPath, const std::string& destDir,
                              PakVfsStats* stats, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	g3::Pak pak;
	if (pakPath == nullptr || !pak.open(pakPath)) return fail("cannot open data.pak as G3PK");
	std::error_code ec;
	const fs::path outDir = fs::path(destDir) / "_work" / "Data" / "Textures" / "_compiled";
	fs::create_directories(outDir, ec);
	if (ec) return fail("cannot create texture VFS directory: " + ec.message());
	PakVfsStats st;
	for (uint32_t i = 0; i < pak.count(); ++i) {
		const g3::PakEntry& e = pak.entry(i);
		if (e.type != g3::ASSET_TEXTURE || e.size < sizeof(g3::TexHeader)) continue;
		const char* rawName = pak.name(e);
		if (rawName == nullptr) continue;
		std::string_view name(rawName);
		const size_t slash = name.find_last_of('/');
		std::string base(slash == std::string_view::npos ? name : name.substr(slash + 1));
		if (base.empty()) continue;
		std::vector<uint8_t> blob(e.size);
		if (!pak.read(e, blob.data())) return fail("cannot read texture " + std::string(name));
		g3::TexHeader h {};
		std::memcpy(&h, blob.data(), sizeof(h));
		if (!g3::texValidate(h, e.size - uint32_t(sizeof(h)))) continue;
		const uint32_t w = h.width, hh = h.height;
		std::vector<uint8_t> rgba(size_t(w) * hh * 4u, 0);
		g3::texDecodeLevel(h, blob.data() + sizeof(h), 0, rgba.data());
		for (char& c : base) c = char(std::toupper(static_cast<unsigned char>(c)));
		const std::string fileName = base + ".DDS";
		const fs::path dst = outDir / fileName;
		const std::vector<uint8_t> dds = makeDdsRGBA8(w, hh, rgba);
		std::ofstream out(dst, std::ios::binary | std::ios::trunc);
		if (!out) return fail("cannot create " + dst.string());
		out.write(reinterpret_cast<const char*>(dds.data()), std::streamsize(dds.size()));
		out.close();
		if (!out) return fail("cannot write " + dst.string());
		++st.entries;
		st.bytes += dds.size();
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
