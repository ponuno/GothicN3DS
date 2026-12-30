// g3ds-bake vfs: pack the original game files the OpenGothic runtime mounts
// through its VFS bridge into one raw G3PK archive (data.pak).
#include "vfs_pack.h"
#include "g3ds/base.h"
#include "g3ds/pak.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct VfsItem {
	std::string name;
	g3::u32 hash = 0;
	g3::u32 size = 0;
	fs::path src;
	g3::u64 offset = 0;
};

std::string lowerCopy(std::string s) {
	for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

bool hasExt(const fs::path& p, const char* ext) {
	return lowerCopy(p.extension().string()) == ext;
}

// Sounds, voices, music and videos are baked into their own archives by `world`
// (legacy.pak / music.pak / speech*.pak / video.pak), not mounted as the game's
// original archives (they are several GB in Archolos; videos are 240 MB in 2.0).
bool bakedMediaArchive(const fs::path& p) {
	const std::string n = lowerCopy(p.filename().string());
	return n.find("sound") != std::string::npos || n.find("speech") != std::string::npos ||
	       n.find("music") != std::string::npos || n.find("video") != std::string::npos;
}

bool baseTexturesArchive(const fs::path& p) {
	const std::string n = lowerCopy(p.filename().string());
	return n == "textures.vdf" || n == "textures_addon.vdf";
}

void addFiles(const fs::path& root, const fs::path& dir, const std::function<bool(const fs::path&)>& filter,
              std::vector<VfsItem>& items) {
	std::error_code ec;
	if (!fs::is_directory(dir, ec)) return;
	for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
	     !ec && it != end; it.increment(ec)) {
		if (!it->is_regular_file(ec)) continue;
		const fs::path& p = it->path();
		if (!filter(p)) continue;
		fs::path rel = fs::relative(p, root, ec);
		if (ec || rel.empty()) continue;
		const std::string name = "vfs/" + rel.generic_string();
		const g3::u64 sz = fs::file_size(p, ec);
		if (ec || sz > 0xFFFFFFFFull) throw std::runtime_error("vfs: unreadable or too large file: " + p.string());
		VfsItem item;
		item.name = name;
		item.hash = g3::hashName(name.c_str());
		item.size = g3::u32(sz);
		item.src = p;
		items.push_back(std::move(item));
	}
}

// A zero-byte VFS entry whose only job is to make the runtime's VFS bridge
// create the directory when it materializes the tree. Archolos 2.0 has no loose
// _work directory (scripts and configs come from the .mod archives), while
// OpenGothic's CommandLine still checks that _work/Data/Scripts/_compiled exists.
void addPlaceholder(std::vector<VfsItem>& items, const std::string& name) {
	VfsItem item;
	item.name = name;
	item.hash = g3::hashName(name.c_str());
	item.size = 0;
	items.push_back(std::move(item));
}

bool hasUnder(const std::vector<VfsItem>& items, const std::string& prefix) {
	for (const VfsItem& it : items)
		if (it.name.size() > prefix.size() && it.name.compare(0, prefix.size(), prefix) == 0) return true;
	return false;
}

} // namespace

int bakeGameVfs(const std::string& gameDir, const std::string& outPath) {
	if (gameDir.empty()) throw std::runtime_error("vfs: --game DIR is required");
	const fs::path root(gameDir);
	std::error_code ec;
	if (!fs::is_directory(root, ec)) throw std::runtime_error("vfs: game folder not found: " + gameDir);

	std::vector<VfsItem> items;
	addFiles(root, root / "Data", [](const fs::path& p) {
		return (hasExt(p, ".vdf") || hasExt(p, ".mod")) && !bakedMediaArchive(p);
	}, items);
	addFiles(root, root / "system", [](const fs::path& p) {
		return hasExt(p, ".ini") && lowerCopy(p.parent_path().filename().string()) == "system";
	}, items);
	const std::string scriptsDir = "vfs/_work/Data/Scripts/_compiled/";
	const std::string cutsceneDir = "vfs/_work/Data/Scripts/content/CUTSCENE/";
	addFiles(root, root / "_work" / "Data" / "Scripts" / "_compiled", [](const fs::path&) { return true; }, items);
	addFiles(root, root / "_work" / "Data" / "Scripts" / "content" / "CUTSCENE",
	         [](const fs::path&) { return true; }, items);
	if (!hasUnder(items, scriptsDir)) addPlaceholder(items, scriptsDir + ".keep");
	if (!hasUnder(items, cutsceneDir)) addPlaceholder(items, cutsceneDir + ".keep");

	if (items.empty()) throw std::runtime_error("vfs: no game files found in " + gameDir + " (expected Data with .vdf/.mod)");

	// g3::Pak seeks with a 32-bit long on the console and on Windows, so the
	// whole archive must stay below 2 GiB. Archolos 2.0's VFS alone is ~2.4 GiB
	// with the 2.0 texture pack; the base Textures*.vdf are needed as fallback
	// for the original game textures, while legacy.pak already carries every
	// baked 2.0 texture the console renders (LegacyScene). When over the limit,
	// omit KM_Textures.mod first (and the base Textures*.vdf only if still too
	// large).
	const g3::u64 kPakLimit = 0x7FFFFFFFull;
	auto totalBytes = [&items]() {
		g3::u64 total = sizeof(g3::PakHeader) + (sizeof(g3::PakEntry) + 64) * items.size() + 65536;
		for (const VfsItem& it : items) total += (g3::u64(it.size) + 3) & ~g3::u64(3);
		return total;
	};
	auto omitArchives = [&](const std::function<bool(const VfsItem&)>& match, const char* what) {
		std::vector<VfsItem> kept;
		kept.reserve(items.size());
		size_t omitted = 0;
		g3::u64 omittedBytes = 0;
		for (VfsItem& it : items) {
			if (!it.src.empty() && match(it)) {
				omittedBytes += it.size;
				++omitted;
				continue;
			}
			kept.push_back(std::move(it));
		}
		if (!omitted) return false;
		items = std::move(kept);
		std::printf("vfs: over the 2 GiB G3PK/Pak limit: omitted %zu archive(s) (%s, %.0f MB); "
		            "legacy.pak carries the baked textures the console renders\n",
		            omitted, what, double(omittedBytes) / 1048576.0);
		return true;
	};
	if (totalBytes() > kPakLimit) {
		omitArchives([](const VfsItem& it) { return lowerCopy(it.src.filename().string()) == "km_textures.mod"; },
		             "KM_Textures.mod");
	}
	if (totalBytes() > kPakLimit) omitArchives([](const VfsItem& it) { return baseTexturesArchive(it.src); }, "Textures*.vdf");
	if (totalBytes() > kPakLimit)
		throw std::runtime_error("vfs: archive would exceed the 2 GiB G3PK/Pak seek limit (too many or too large archives)");

	std::sort(items.begin(), items.end(), [](const VfsItem& a, const VfsItem& b) { return a.hash < b.hash; });
	for (size_t i = 1; i < items.size(); ++i)
		if (items[i].hash == items[i - 1].hash)
			throw std::runtime_error("vfs: name hash collision between '" + items[i - 1].name + "' and '" + items[i].name + "'");

	g3::u64 offset = sizeof(g3::PakHeader);
	for (VfsItem& it : items) {
		it.offset = offset;
		offset += (g3::u64(it.size) + 3) & ~g3::u64(3);
		if (offset > kPakLimit) throw std::runtime_error("vfs: archive exceeds the 2 GiB G3PK/Pak seek limit");
	}

	std::vector<g3::PakEntry> table;
	std::string names;
	table.reserve(items.size());
	for (const VfsItem& it : items) {
		g3::PakEntry e {};
		e.hash = it.hash;
		e.offset = g3::u32(it.offset);
		e.packedSize = it.size;
		e.size = it.size;
		e.type = g3::ASSET_BLOB;
		e.codec = g3::PAK_RAW;
		e.nameOffset = g3::u32(names.size());
		names += it.name;
		names.push_back('\0');
		table.push_back(e);
	}

	g3::PakHeader h {};
	h.magic = g3::PAK_MAGIC;
	h.version = g3::PAK_VERSION;
	h.entryCount = g3::u32(table.size());
	h.tableOffset = g3::u32(offset);
	h.namesOffset = g3::u32(offset + table.size() * sizeof(g3::PakEntry));
	h.namesSize = g3::u32(names.size());
	const g3::u64 archiveEnd = g3::u64(h.namesOffset) + names.size();
	if (archiveEnd > kPakLimit) throw std::runtime_error("vfs: archive exceeds the 2 GiB G3PK/Pak seek limit");

	FILE* out = std::fopen(outPath.c_str(), "wb");
	if (!out) throw std::runtime_error("vfs: cannot create '" + outPath + "'");
	bool ok = std::fwrite(&h, sizeof(h), 1, out) == 1;
	static const unsigned char pad[4] = {0, 0, 0, 0};
	std::vector<char> buf(1 << 20);
	g3::u64 copied = 0;
	for (size_t i = 0; i < items.size() && ok; ++i) {
		const VfsItem& it = items[i];
		if (!it.src.empty()) {
			FILE* in = std::fopen(it.src.string().c_str(), "rb");
			if (!in) {
				std::fprintf(stderr, "vfs: cannot read '%s'\n", it.src.string().c_str());
				ok = false;
				break;
			}
			g3::u64 left = it.size;
			while (left > 0 && ok) {
				const size_t want = size_t(std::min<g3::u64>(left, buf.size()));
				const size_t got = std::fread(buf.data(), 1, want, in);
				if (got != want) {
					std::fprintf(stderr, "vfs: short read '%s'\n", it.src.string().c_str());
					ok = false;
					break;
				}
				ok = std::fwrite(buf.data(), 1, got, out) == got;
				left -= got;
				copied += got;
			}
			std::fclose(in);
			const size_t rem = (4 - (size_t(it.size) & 3)) & 3;
			if (ok && rem) ok = std::fwrite(pad, 1, rem, out) == rem;
		}
		if ((i & 3) == 0 || i + 1 == items.size()) {
			std::printf("\rvfs: %zu/%zu files, %.0f MB", i + 1, items.size(), double(copied) / 1048576.0);
			std::fflush(stdout);
		}
	}
	std::printf("\n");
	if (ok && !table.empty()) ok = std::fwrite(table.data(), sizeof(g3::PakEntry), table.size(), out) == table.size();
	if (ok && !names.empty()) ok = std::fwrite(names.data(), 1, names.size(), out) == names.size();
	if (std::fclose(out) != 0) ok = false;
	if (!ok) {
		std::remove(outPath.c_str());
		throw std::runtime_error("vfs: write to '" + outPath + "' failed");
	}
	std::printf("wrote %s: %zu files, %.2f MB (original archives, configs and compiled scripts)\n",
	            outPath.c_str(), items.size(), double(offset + table.size() * sizeof(g3::PakEntry) + names.size()) / 1048576.0);
	return 0;
}
