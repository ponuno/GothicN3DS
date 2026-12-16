#include "pak_vfs.h"
#include "g3ds/pak.h"
#include "g3ds/script.h"
#include "g3ds/tex.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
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

std::string dataPakFingerprint(const char* pakPath) {
	if (pakPath == nullptr || !*pakPath) return {};
	FILE* f = std::fopen(pakPath, "rb");
	if (!f) return {};
	g3::PakHeader hdr {};
	if (std::fread(&hdr, sizeof(hdr), 1, f) != 1 || hdr.magic != g3::PAK_MAGIC || hdr.version != g3::PAK_VERSION) {
		std::fclose(f);
		return {};
	}
	uint64_t hash = 1469598103934665603ull;
	auto mix = [&](const void* data, std::size_t n) {
		const unsigned char* p = static_cast<const unsigned char*>(data);
		for (std::size_t i = 0; i < n; ++i) {
			hash ^= p[i];
			hash *= 1099511628211ull;
		}
	};
	auto mixRange = [&](uint32_t off, uint32_t size) -> bool {
		if (std::fseek(f, long(off), SEEK_SET) != 0) return false;
		std::vector<unsigned char> buf(64 * 1024);
		while (size > 0) {
			const uint32_t n = std::min<uint32_t>(size, uint32_t(buf.size()));
			if (std::fread(buf.data(), 1, n, f) != n) return false;
			mix(buf.data(), n);
			size -= n;
		}
		return true;
	};
	mix(&hdr, sizeof(hdr));
	const uint64_t tableBytes = uint64_t(hdr.entryCount) * sizeof(g3::PakEntry);
	if (tableBytes > 0xFFFFFFFFull || !mixRange(hdr.tableOffset, uint32_t(tableBytes)) ||
	    (hdr.namesSize != 0 && !mixRange(hdr.namesOffset, hdr.namesSize))) {
		std::fclose(f);
		return {};
	}
	if (std::fseek(f, 0, SEEK_END) == 0) {
		const long sz = std::ftell(f);
		if (sz >= 0) mix(&sz, sizeof(sz));
	}
	std::fclose(f);
	char out[64];
	std::snprintf(out, sizeof(out), "v3-%08llx%08llx", (unsigned long long)(hash >> 32),
	              (unsigned long long)(hash & 0xFFFFFFFFull));
	return out;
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
	// The vfs/ tree carries the original Gothic .VDF archives (the largest is
	// textures.VDF at >100 MB). Copy raw entries in small pieces instead of
	// allocating the whole entry on the console heap.
	std::vector<uint8_t> chunk(4 * 1024 * 1024);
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
		std::ofstream out(dst, std::ios::binary | std::ios::trunc);
		if (!out) return fail("cannot create " + dst.string());
		if (e.codec == g3::PAK_RAW && e.packedSize == e.size) {
			for (uint64_t off = 0; off < e.size;) {
				const uint32_t n = uint32_t(std::min<uint64_t>(chunk.size(), uint64_t(e.size) - off));
				if (!pak.readRange(e, uint32_t(off), chunk.data(), n))
					return fail("cannot read pak entry " + std::string(sv));
				out.write(reinterpret_cast<const char*>(chunk.data()), std::streamsize(n));
				off += n;
			}
		} else {
			std::vector<uint8_t> buf(e.size ? e.size : 1);
			if (e.size && !pak.read(e, buf.data())) return fail("cannot read pak entry " + std::string(sv));
			if (e.size) out.write(reinterpret_cast<const char*>(buf.data()), std::streamsize(e.size));
		}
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

namespace {

void appendU32(std::vector<uint8_t>& b, uint32_t v) {
	const size_t at = b.size();
	b.resize(at + 4);
	std::memcpy(b.data() + at, &v, 4);
}

} // namespace

bool bakedScriptToDat(const uint8_t* blob, size_t size, std::vector<uint8_t>& out, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	out.clear();
	if (blob == nullptr || size < sizeof(g3::ScriptHeader)) return fail("G3SC image is cut short");
	g3::ScriptHeader h {};
	std::memcpy(&h, blob, sizeof(h));
	if (h.magic != g3::SCRIPT_MAGIC) return fail("not a G3SC script image");
	if (h.version != 3 && h.version != 2) return fail("unsupported G3SC version " + std::to_string(h.version));
	if (h.symbolCount == 0 || h.symbolCount > (1u << 24)) return fail("G3SC symbol count is invalid");
	const uint64_t n = h.symbolCount;
	const uint64_t atSymbols = sizeof(g3::ScriptHeader);
	const uint64_t atFunctions = atSymbols + n * sizeof(g3::ScriptSymbol);
	const uint64_t atStates = atFunctions + uint64_t(h.functionCount) * sizeof(g3::ScriptFunction);
	const uint64_t atLoops = atStates + uint64_t(h.stateCount) * sizeof(g3::ScriptState);
	const uint64_t atData = atLoops + uint64_t(h.loopCount) * sizeof(g3::ScriptLoop);
	const uint64_t atOffsets = atData + uint64_t(h.dataCount) * 4u;
	const uint64_t atStrings = atOffsets + uint64_t(h.stringCount) * 4u;
	const uint64_t atCode = atStrings + ((uint64_t(h.stringBytes) + 3u) & ~3ull);
	const uint64_t end = atCode + ((uint64_t(h.codeSize) + 3u) & ~3ull);
	if (end != size) return fail("G3SC tables do not match the image size");
	if (h.reserved[1] == 0 || uint64_t(h.reserved[0]) + h.reserved[1] > h.stringBytes)
		return fail("G3SC image has no embedded symbol names (re-bake with the current g3ds-bake)");
	const size_t namesStart = size_t(atStrings + h.reserved[0]);
	const size_t namesEnd = namesStart + h.reserved[1];
	std::vector<std::string> names;
	names.reserve(size_t(n));
	{
		size_t at = namesStart;
		for (uint64_t i = 0; i < n; ++i) {
			size_t endName = at;
			while (endName < namesEnd && blob[endName] != 0) ++endName;
			if (endName >= namesEnd) return fail("G3SC symbol name table is cut short");
			names.emplace_back(reinterpret_cast<const char*>(blob + at), endName - at);
			at = endName + 1;
		}
		if (at != namesEnd) return fail("G3SC symbol name table has trailing bytes");
	}

	const uint8_t* symbols = blob + atSymbols;
	const uint32_t* data = reinterpret_cast<const uint32_t*>(blob + atData);
	const uint32_t* stringOffsets = reinterpret_cast<const uint32_t*>(blob + atOffsets);
	const char* strings = reinterpret_cast<const char*>(blob + atStrings);

	std::vector<uint32_t> order(static_cast<size_t>(n), 0u);
	for (uint64_t i = 0; i < n; ++i) order[size_t(i)] = uint32_t(i);
	std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return names[a] < names[b]; });

	std::vector<uint8_t> body;
	body.reserve(size);
	body.push_back(50); // compiled Daedalus file version
	appendU32(body, h.symbolCount);
	for (uint32_t i : order) appendU32(body, i);

	for (uint64_t i = 0; i < n; ++i) {
		g3::ScriptSymbol s {};
		std::memcpy(&s, symbols + i * sizeof(g3::ScriptSymbol), sizeof(s));
		const std::string& name = names[size_t(i)];
		const bool member = (s.flags & g3::SCRIPTF_MEMBER) != 0;
		const bool isConst = (s.flags & g3::SCRIPTF_CONST) != 0;
		const bool hasReturn = (s.flags & g3::SCRIPTF_RETURN) != 0;
		const bool external = (s.flags & g3::SCRIPTF_EXTERNAL) != 0;
		if (s.type > g3::SCRIPT_INSTANCE) return fail("G3SC symbol has an unknown type");
		if (member && external) return fail("G3SC member cannot be an external function");
		if (s.parent < -1 || s.parent >= int32_t(n)) return fail("G3SC symbol has an invalid parent");
		uint32_t count = s.count;
		uint32_t type = s.type;
		uint32_t flags = (isConst ? 1u : 0u) | (hasReturn ? 2u : 0u) | (member ? 4u : 0u) | (external ? 8u : 0u);

		uint32_t vary = 0;
		if (member) {
			vary = s.value;
		} else if (type == g3::SCRIPT_CLASS) {
			vary = s.value;
		} else if (type == g3::SCRIPT_FUNC) {
			vary = s.extra <= g3::SCRIPT_INSTANCE ? s.extra : uint32_t(g3::SCRIPT_VOID);
		}

		if (!member && (type == g3::SCRIPT_INT || type == g3::SCRIPT_FLOAT)) {
			if (uint64_t(s.value) + count > h.dataCount) return fail("G3SC symbol value is outside the data table");
		} else if (!member && type == g3::SCRIPT_STRING) {
			if (uint64_t(s.value) + count > h.stringCount) return fail("G3SC string symbol is outside the string table");
			for (uint32_t k = 0; k < count; ++k) {
				const uint32_t off = stringOffsets[uint64_t(s.value) + k];
				if (off != g3::SCRIPT_NONE && (off >= h.reserved[0] || off >= h.stringBytes))
					return fail("G3SC string offset is outside the string pool");
			}
		} else if (type == g3::SCRIPT_FUNC || type == g3::SCRIPT_PROTOTYPE || type == g3::SCRIPT_INSTANCE) {
			if (!member) {
				if (type == g3::SCRIPT_FUNC && external) {
					if (s.value >= h.externalCount) return fail("G3SC external index is out of range");
				} else if (type == g3::SCRIPT_FUNC && isConst) {
					if (s.value != g3::SCRIPT_NONE && s.value >= h.codeSize) return fail("G3SC function address is outside the code");
				} else if (type == g3::SCRIPT_FUNC) {
					if (s.value >= h.dataCount) return fail("G3SC function variable is outside the data table");
				} else if (type == g3::SCRIPT_PROTOTYPE) {
					if (s.value != g3::SCRIPT_NONE && s.value >= h.codeSize) return fail("G3SC prototype address is outside the code");
				} else if (isConst) {
					if (s.value != g3::SCRIPT_NONE && s.value >= h.codeSize) return fail("G3SC instance address is outside the code");
				}
			}
		}

		appendU32(body, name.empty() ? 0u : 1u);
		if (!name.empty()) {
			body.insert(body.end(), name.begin(), name.end());
			body.push_back('\n');
		}
		appendU32(body, vary);
		appendU32(body, (count & 0xFFFu) | ((type & 0xFu) << 12) | ((flags & 0x3Fu) << 16));
		for (int k = 0; k < 5; ++k) appendU32(body, 0);
		if (!member) {
			switch (type) {
			case g3::SCRIPT_INT:
				for (uint32_t k = 0; k < count; ++k) appendU32(body, data[uint64_t(s.value) + k]);
				break;
			case g3::SCRIPT_FLOAT:
				for (uint32_t k = 0; k < count; ++k) appendU32(body, data[uint64_t(s.value) + k]);
				break;
			case g3::SCRIPT_STRING:
				for (uint32_t k = 0; k < count; ++k) {
					const uint32_t off = stringOffsets[uint64_t(s.value) + k];
					if (off != g3::SCRIPT_NONE) {
						const char* str = strings + off;
						for (size_t p = 0; p < h.stringBytes - off && str[p] != '\0'; ++p) {
							const char c = str[p];
							if (c == '\n') {
								body.push_back('\\');
								body.push_back('n');
							} else if (c == '\t') {
								body.push_back('\\');
								body.push_back('t');
							} else {
								body.push_back(uint8_t(c));
							}
						}
					}
					body.push_back('\n');
				}
				break;
			case g3::SCRIPT_CLASS:
				appendU32(body, 0);
				break;
			case g3::SCRIPT_FUNC: {
				uint32_t value = 0;
				if (external)
					value = 0x70000000u + s.value; // synthetic, unique, outside the code range
				else if (isConst)
					value = s.value == g3::SCRIPT_NONE ? 0u : s.value;
				else
					value = s.value < h.dataCount ? data[s.value] : 0u;
				appendU32(body, value);
				break;
			}
			case g3::SCRIPT_PROTOTYPE:
				appendU32(body, s.value == g3::SCRIPT_NONE ? 0u : s.value);
				break;
			case g3::SCRIPT_INSTANCE:
				appendU32(body, isConst && s.value != g3::SCRIPT_NONE ? s.value : 0u);
				break;
			default:
				break;
			}
		}
		appendU32(body, uint32_t(int32_t(s.parent)));
	}
	appendU32(body, h.codeSize);
	body.insert(body.end(), blob + atCode, blob + atCode + h.codeSize);
	out = std::move(body);
	return true;
}

bool materializeBakedScripts(const char* pakPath, const std::string& destDir,
                             PakVfsStats* stats, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		return false;
	};
	g3::Pak pak;
	if (pakPath == nullptr || !pak.open(pakPath)) return fail("cannot open data.pak as G3PK");
	std::error_code ec;
	const fs::path outDir = fs::path(destDir) / "_work" / "Data" / "Scripts" / "_compiled";
	fs::create_directories(outDir, ec);
	if (ec) return fail("cannot create script VFS directory: " + ec.message());
	PakVfsStats st;
	for (uint32_t i = 0; i < pak.count(); ++i) {
		const g3::PakEntry& e = pak.entry(i);
		if (e.type != g3::ASSET_SCRIPT) continue;
		const char* rawName = pak.name(e);
		if (rawName == nullptr) continue;
		std::string_view name(rawName);
		if (name.rfind("script/", 0) != 0) continue;
		std::string base(name.substr(7));
		const size_t slash = base.find_last_of('/');
		if (slash != std::string::npos) base = base.substr(slash + 1);
		if (base.empty()) continue;
		if (base == "gothic") base = "GOTHIC";
		else if (base == "menu") base = "MENU";
		else if (base == "sfx") base = "SFX";
		else if (base == "particlefx") base = "PARTICLEFX";
		else if (base == "visualfx") base = "VISUALFX";
		else if (base == "music") base = "MUSIC";
		else if (base == "camera") base = "CAMERA";
		for (char& c : base) c = char(std::toupper(static_cast<unsigned char>(c)));
		std::vector<uint8_t> blob(e.size);
		if (e.size && !pak.read(e, blob.data())) return fail("cannot read script " + std::string(name));
		std::vector<uint8_t> dat;
		std::string err;
		if (!bakedScriptToDat(blob.data(), blob.size(), dat, &err))
			return fail(std::string("cannot translate ") + std::string(name) + ": " + err);
		const fs::path dst = outDir / (base + ".DAT");
		std::ofstream out(dst, std::ios::binary | std::ios::trunc);
		if (!out) return fail("cannot create " + dst.string());
		out.write(reinterpret_cast<const char*>(dat.data()), std::streamsize(dat.size()));
		out.close();
		if (!out) return fail("cannot write " + dst.string());
		++st.entries;
		st.bytes += dat.size();
	}
	if (stats) *stats = st;
	return true;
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
		// fix233: OpenGothic's animated renderer resolves a material's V/C
		// variant tags from the actor's look at load time.  Proto meshes also
		// load a default texture under the canonical V0/C0 (or exact
		// HUM_TEETH_V0.TGA) name first, so materialize those aliases beside the
		// baked variants (Pixmap detects DDS by its magic, not by the suffix).
		const auto writeAlias = [&](const std::string& fileName) -> bool {
			const fs::path aliasPath = outDir / fileName;
			if (fs::exists(aliasPath)) return true;
			std::ofstream ao(aliasPath, std::ios::binary | std::ios::trunc);
			if (!ao) return fail("cannot create " + aliasPath.string());
			ao.write(reinterpret_cast<const char*>(dds.data()), std::streamsize(dds.size()));
			ao.close();
			if (!ao) return fail("cannot write " + aliasPath.string());
			++st.entries;
			st.bytes += dds.size();
			return true;
		};
		const bool teeth = base.rfind("HUM_TEETH", 0) == 0 || base.rfind("HUM_MOUTH", 0) == 0;
		if (teeth) {
			if (!writeAlias(base + ".TGA")) return false;
			std::string noColor = base;
			for (size_t at = 0; at + 2 < noColor.size();) {
				if (noColor[at] == '_' && noColor[at + 1] == 'C' &&
				    std::isdigit(static_cast<unsigned char>(noColor[at + 2]))) {
					size_t end = at + 2;
					while (end < noColor.size() && std::isdigit(static_cast<unsigned char>(noColor[end]))) ++end;
					noColor.erase(at, end - at);
				} else {
					++at;
				}
			}
			if (noColor != base && !writeAlias(noColor + ".TGA")) return false;
			const std::string canonical = base.rfind("HUM_TEETH", 0) == 0 ? "HUM_TEETH_V0.TGA" : "HUM_MOUTH_V0.TGA";
			if (!writeAlias(canonical)) return false;
		} else {
			std::string zeroed = base;
			bool tagged = false;
			for (size_t at = 0; at + 2 < zeroed.size();) {
				if (zeroed[at] == '_' && (zeroed[at + 1] == 'V' || zeroed[at + 1] == 'C') &&
				    std::isdigit(static_cast<unsigned char>(zeroed[at + 2]))) {
					size_t end = at + 2;
					while (end < zeroed.size() && std::isdigit(static_cast<unsigned char>(zeroed[end]))) ++end;
					zeroed.replace(at + 2, end - (at + 2), "0");
					at += 3;
					tagged = true;
				} else {
					++at;
				}
			}
			if (tagged && zeroed != base && !writeAlias(zeroed + ".DDS")) return false;
		}
	}
	if (stats) *stats = st;
	return true;
}

std::string makeUniqueTempDir(const char* tag, const char* parent) {
	std::error_code ec;
	fs::path base;
	if (parent != nullptr && *parent) {
		base = fs::path(parent);
		fs::create_directories(base, ec);
		ec.clear();
	} else {
		base = fs::temp_directory_path(ec);
	}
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
