// g3ds-og-pack: packages a raw directory tree as "vfs/..." raw entries inside a
// G3PK data.pak so OpenGothic's Resources/World loaders can mount it through
// the port's data.pak VFS bridge (see port/opengothic/src/pak_vfs.cpp).
#include "g3ds/base.h"
#include "g3ds/pak.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace g3;

namespace {

struct Item {
	std::string name;
	u32 hash = 0;
	u64 offset = 0;
	u32 size = 0;
	fs::path src;
};

} // namespace

int main(int argc, const char** argv) {
	if (argc < 3) {
		std::fprintf(stderr, "usage: g3ds-og-pack <out.pak> <root-dir> [rel-file ...]\n");
		return 2;
	}
	const fs::path outPath = argv[1];
	const fs::path root = argv[2];
	std::vector<Item> items;
	auto addFile = [&](const fs::path& p, const fs::path& rel) {
		std::error_code ec;
		const u64 sz = fs::file_size(p, ec);
		if (ec || sz > 0xFFFFFFFFull) return;
		Item it;
		it.name = "vfs/" + rel.generic_string();
		it.hash = hashName(it.name.c_str());
		it.size = u32(sz);
		it.src = p;
		items.push_back(std::move(it));
	};
	if (argc > 3) {
		for (int i = 3; i < argc; ++i) {
			const fs::path rel = fs::path(argv[i]);
			std::error_code ec;
			if (fs::is_directory(root / rel, ec)) {
				for (auto it = fs::recursive_directory_iterator(root / rel, ec);
				     !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
					if (!it->is_regular_file(ec)) continue;
					addFile(it->path(), fs::relative(it->path(), root, ec));
				}
			} else {
				addFile(root / rel, rel);
			}
		}
	} else {
		std::error_code ec;
		for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
			if (!it->is_regular_file(ec)) continue;
			addFile(it->path(), fs::relative(it->path(), root, ec));
		}
	}
	std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.hash < b.hash; });
	for (size_t i = 1; i < items.size(); ++i) {
		if (items[i].hash == items[i - 1].hash) {
			std::fprintf(stderr, "g3ds-og-pack: hash collision between '%s' and '%s'\n", items[i - 1].name.c_str(), items[i].name.c_str());
			return 1;
		}
	}
	std::vector<PakEntry> table;
	std::string names;
	u64 offset = sizeof(PakHeader);
	for (auto& it : items) {
		it.offset = offset;
		PakEntry e {};
		e.hash = it.hash;
		e.offset = u32(it.offset);
		e.packedSize = it.size;
		e.size = it.size;
		e.type = ASSET_BLOB;
		e.codec = PAK_RAW;
		e.nameOffset = u32(names.size());
		names.insert(names.end(), it.name.begin(), it.name.end());
		names.push_back('\0');
		table.push_back(e);
		offset += (u64(it.size) + 3) & ~u64(3);
		if (offset > 0xFFFFFFFFull) {
			std::fprintf(stderr, "g3ds-og-pack: archive exceeds 4 GB\n");
			return 1;
		}
	}
	PakHeader h {};
	h.magic = PAK_MAGIC;
	h.version = PAK_VERSION;
	h.entryCount = u32(table.size());
	h.tableOffset = u32(offset);
	h.namesOffset = u32(offset + table.size() * sizeof(PakEntry));
	h.namesSize = u32(names.size());
	std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
	if (!out) {
		std::fprintf(stderr, "g3ds-og-pack: cannot create '%s'\n", outPath.string().c_str());
		return 1;
	}
	out.write(reinterpret_cast<const char*>(&h), sizeof(h));
	static const char pad[4] = {};
	std::vector<char> buf(1 << 20);
	for (const auto& it : items) {
		std::ifstream in(it.src, std::ios::binary);
		if (!in) {
			std::fprintf(stderr, "g3ds-og-pack: cannot read '%s'\n", it.src.string().c_str());
			return 1;
		}
		u64 left = it.size;
		while (left) {
			const size_t chunk = size_t(std::min<u64>(left, buf.size()));
			in.read(buf.data(), std::streamsize(chunk));
			if (size_t(in.gcount()) != chunk) {
				std::fprintf(stderr, "g3ds-og-pack: short read '%s'\n", it.src.string().c_str());
				return 1;
			}
			out.write(buf.data(), std::streamsize(chunk));
			left -= chunk;
		}
		const size_t rem = (4 - (it.size & 3)) & 3;
		if (rem) out.write(pad, std::streamsize(rem));
	}
	if (!table.empty()) out.write(reinterpret_cast<const char*>(table.data()), std::streamsize(table.size() * sizeof(PakEntry)));
	if (!names.empty()) out.write(names.data(), std::streamsize(names.size()));
	out.close();
	if (!out) {
		std::fprintf(stderr, "g3ds-og-pack: write failed\n");
		return 1;
	}
	std::printf("g3ds-og-pack: %zu entries, %.2f MB -> %s\n", items.size(), double(offset + table.size() * sizeof(PakEntry) + names.size()) / 1048576.0,
	            outPath.string().c_str());
	return 0;
}
