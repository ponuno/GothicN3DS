#include "src/og_vob_tree.h"
#include <zenkit/Archive.hh>
#include <zenkit/Vfs.hh>
#include <zenkit/world/VobTree.hh>
#include <zenkit/vobs/VirtualObject.hh>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace zenkit;

// Record reads rather than re-saving VObs: WriteArchive assigns fresh IDs,
// and the ASCII "int" fields have different widths in a binary archive.
class Recorder final : public ReadArchive {
public:
	Recorder(ReadArchive& src, Write& dst) : ReadArchive(src.get_header(), src.get_stream()), in(src), out(dst) {}

	bool read_object_begin(ArchiveObject& obj) override {
		if (!in.read_object_begin(obj)) return false;
		starts.push_back(out.tell());
		out.write_uint(0);
		out.write_ushort(obj.version);
		out.write_uint(obj.index);
		out.write_string0(obj.object_name);
		out.write_string0(obj.class_name);
		return true;
	}
	bool read_object_end() override {
		if (!in.read_object_end()) return false;
		finish();
		return true;
	}
	void skip_object(bool current) override {
		if (!current) throw std::runtime_error("unsupported skipped subtree");
		in.skip_object(true);
		finish();
	}
	std::string read_string() override { auto v = in.read_string(); out.write_string0(v); return v; }
	int32_t read_int() override { auto v = in.read_int(); out.write_int(v); return v; }
	float read_float() override { auto v = in.read_float(); out.write_float(v); return v; }
	uint8_t read_byte() override { auto v = in.read_byte(); out.write_ubyte(v); return v; }
	uint16_t read_word() override { auto v = in.read_word(); out.write_ushort(v); return v; }
	uint32_t read_enum() override {
		auto v = in.read_enum();
		// Archolos has visualCamAlign=-2. ZenKit stores SpriteAlignment
		// as uint8_t even when the source archive uses signed decimal.
		if (v > 255 && v != uint32_t(-2)) throw std::runtime_error("enum does not fit binary archive");
		out.write_ubyte(uint8_t(v));
		return v;
	}
	bool read_bool() override { auto v = in.read_bool(); out.write_ubyte(v); return v; }
	Vec2 read_vec2() override { auto v = in.read_vec2(); out.write_vec2(v); return v; }
	Vec3 read_vec3() override { auto v = in.read_vec3(); out.write_vec3(v); return v; }
	Mat3 read_mat3x3() override { auto v = in.read_mat3x3(); out.write_mat3(v); return v; }
	AxisAlignedBoundingBox read_bbox() override {
		auto v = in.read_bbox();
		out.write_vec3(v.min);
		out.write_vec3(v.max);
		return v;
	}
	Color read_color() override {
		auto v = in.read_color();
		out.write_ubyte(v.b);
		out.write_ubyte(v.g);
		out.write_ubyte(v.r);
		out.write_ubyte(v.a);
		return v;
	}
	std::unique_ptr<Read> read_raw(size_t size) override {
		auto v = in.read_raw(size);
		std::vector<std::byte> data(size);
		if (v->read(data.data(), size) != size || !v->eof()) throw std::runtime_error("raw size mismatch");
		out.write(data.data(), size);
		v->seek(0, Whence::BEG);
		return v;
	}

private:
	void read_header() override {}
	void skip_entry() override { throw std::runtime_error("unexpected skipped entry"); }
	void finish() {
		auto end = out.tell();
		auto start = starts.back();
		starts.pop_back();
		out.seek(ssize_t(start), Whence::BEG);
		out.write_uint(uint32_t(end - start));
		out.seek(ssize_t(end), Whence::BEG);
	}
	ReadArchive& in;
	Write& out;
	std::vector<size_t> starts;
};

static std::vector<std::byte> record(Read& stream, size_t offset, GameVersion game) {
	stream.seek(0, Whence::BEG);
	auto archive = ReadArchive::from(&stream);
	if (offset) stream.seek(ssize_t(offset), Whence::BEG);
	const int roots = archive->read_int();
	if (roots <= 0 || roots > 100000) throw std::runtime_error("invalid root count");
	std::vector<std::byte> data;
	auto out = Write::to(&data);
	out->write_string("ZenGin Archive\nver 1\nzCArchiverGeneric\nBINARY\nsaveGame 0\nEND\nobjects 0\nEND\n");
	out->write_int(roots);
	for (int i = 0; i < roots; ++i) {
		Recorder rec(*archive, *out);
		if (!parse_vob_tree(rec, game)) throw std::runtime_error("missing root " + std::to_string(i));
	}
	std::cerr << "roots=" << roots << " end=" << stream.tell() << " bytes=" << data.size() << '\n';
	return data;
}
}

int main(int argc, char** argv) try {
	if (argc != 5 || (std::string_view(argv[3]) != "1" && std::string_view(argv[3]) != "2"))
		throw std::runtime_error("usage: g3ds-og-vbt worlds.mod WORLD.ZEN 1|2 output.vbt");
	Vfs vfs;
	vfs.mount_disk(argv[1]);
	auto* file = vfs.find(argv[2]);
	if (!file) throw std::runtime_error("world not found");
	auto src = file->open_read();
	auto ar = ReadArchive::from(src.get());
	ArchiveObject obj;
	if (ar->is_save_game() || ar->get_header().format != ArchiveFormat::ASCII ||
	    !ar->read_object_begin(obj) || obj.class_name != "oCWorld:zCWorld" ||
	    !ar->read_object_begin(obj) || obj.object_name != "MeshAndBsp")
		throw std::runtime_error("expected ASCII ZEN with MeshAndBsp");
	(void)src->read_uint();
	const auto size = src->read_uint();
	src->seek(size, Whence::CUR);
	if (!ar->read_object_end() || !ar->read_object_begin(obj) || obj.object_name != "VobTree")
		throw std::runtime_error("expected VobTree after MeshAndBsp");
	PortEngine::VobTreeHeader h;
	h.game = argv[3][0] - '0';
	h.sourceOffset = uint32_t(src->tell());
	auto game = h.game == 1 ? GameVersion::GOTHIC_1 : GameVersion::GOTHIC_2;
	auto data = record(*src, h.sourceOffset, game);
	h.sourceBytes = uint32_t(src->tell()) - h.sourceOffset;
	if (!ar->read_object_end()) throw std::runtime_error("incomplete VobTree");
	auto replay = Read::from(&data);
	if (record(*replay, 0, game) != data || !replay->eof()) throw std::runtime_error("binary replay mismatch");
	h.archiveBytes = uint32_t(data.size());
	src->seek(h.sourceOffset, Whence::BEG);
	replay->seek(0, Whence::BEG);
	if (!PortEngine::treeChecksum(*src, h.sourceBytes, h.sourceCrc) ||
	    !PortEngine::treeChecksum(*replay, h.archiveBytes, h.archiveCrc)) throw std::runtime_error("short read");
	std::ofstream out(argv[4], std::ios::binary);
	out.write(reinterpret_cast<const char*>(&h), sizeof(h));
	out.write(reinterpret_cast<const char*>(data.data()), data.size());
	out.close();
	if (!out) throw std::runtime_error("write failed");
	std::cerr << "verified " << h.sourceBytes << " -> " << h.archiveBytes << '\n';
	return 0;
} catch (const std::exception& e) {
	std::cerr << e.what() << '\n';
	return 1;
}
