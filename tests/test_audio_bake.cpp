// Baker audio tests: WAV (RIFF) and Ogg Vorbis are told apart by their magic,
// decoded in process, and reach speech.pak / music.pak (including .oga music
// and the no-C_MUSICTHEME Archolos case).
#include "importers.h"
#include "pak_writer.h"
#include "script.h"
#include "script_src.h"
#include "sound_bake.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace g3;

static int gChecks = 0, gFailures = 0;

#define CHECK(cond)                                                                          \
	do {                                                                                     \
		++gChecks;                                                                           \
		if (!(cond)) {                                                                       \
			++gFailures;                                                                     \
			std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                      \
		}                                                                                    \
	} while (0)

static bool loadFile(const std::string& path, std::vector<u8>& out) {
	std::ifstream in(path, std::ios::binary);
	if (!in) return false;
	out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
	return !out.empty();
}

int main(int argc, char** argv) {
	const std::string scratch = argc > 1 ? argv[1] : ".";
	const std::string fixture = std::string(G3DS_TEST_DATA_DIR) + "/ogg_tone.oga";

	std::vector<u8> ogg;
	CHECK(loadFile(fixture, ogg));
	CHECK(audioContainer(ogg) == AudioContainer::Ogg);
	CHECK(audioContainer(makeWav({1, 2, 3}, 22050)) == AudioContainer::Wav);
	CHECK(audioContainer({1, 2, 3}) == AudioContainer::Unknown);

	// ---- Ogg Vorbis decoding and RIFF/WAV compatibility ----
	{
		SrcSound s;
		std::string why;
		CHECK(decodeWav(ogg, s, why) && s.rate == 22050 && s.channels == 1);
		CHECK(s.samples.size() > 2000 && s.samples.size() < 3000);
		int peak = 0;
		for (i16 v : s.samples) peak = std::max(peak, std::abs(int(v)));
		CHECK(peak > 3000);
		SrcSound stereo;
		CHECK(decodeWav(ogg, stereo, why, true) && stereo.channels == 1 && stereo.samples.size() == s.samples.size());
		const std::vector<u8> broken = {'O', 'g', 'g', 'S', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
		SrcSound bad;
		CHECK(!decodeWav(broken, bad, why) && !why.empty());
		// A plain WAV still takes the old path.
		const std::vector<i16> tone(2205, 1000);
		SrcSound wav;
		CHECK(decodeWav(makeWav(tone, 22050), wav, why) && wav.rate == 22050 && wav.samples == tone);
	}

	// ---- an Ogg recording under a .WAV line name reaches speech.pak ----
	{
		PakWriter pak;
		const auto fetch = [&](const std::string& name, std::vector<u8>& bytes) {
			if (name != "DIA_Ogg_Test_01_00.WAV") return false;
			bytes = ogg;
			return true;
		};
		const SpeechBakeResult r = bakeSpeech({"DIA_Ogg_Test_01_00"}, fetch, 22050, 1, pak, true);
		CHECK(r.lines == 1 && r.baked == 1 && r.unusable.empty());
		CHECK(pak.items().size() == 1);
	}

	// ---- a WAV recording under a .WAV line name still bakes ----
	{
		const std::vector<i16> tone(2205, 1000);
		PakWriter pak;
		const auto fetch = [&](const std::string& name, std::vector<u8>& bytes) {
			if (name != "DIA_Wav_Test_01_00.WAV") return false;
			bytes = makeWav(tone, 22050);
			return true;
		};
		const SpeechBakeResult r = bakeSpeech({"DIA_Wav_Test_01_00"}, fetch, 22050, 1, pak, false);
		CHECK(r.lines == 1 && r.baked == 1 && r.unusable.empty() && pak.items().size() == 1);
	}

	// ---- .oga/.wav in --music-dir is matched by the theme's file stem ----
	namespace fs = std::filesystem;
	const std::string dir = scratch + "/music_oga";
	std::error_code ec;
	fs::remove_all(dir, ec);
	fs::create_directories(dir, ec);
	fs::copy_file(fixture, dir + "/TEST_DAY_STD.oga", fs::copy_options::overwrite_existing, ec);
	CHECK(!ec);
	{
		const std::vector<i16> tone(2205, 1000);
		const std::vector<u8> wav = makeWav(tone, 22050);
		std::ofstream(dir + "/TEST_NGT_STD.WAV", std::ios::binary).write(reinterpret_cast<const char*>(wav.data()), std::streamsize(wav.size()));
	}
	{
		SrcScript musicScript;
		buildSyntheticMusicScript(musicScript);
		ScriptBakeResult sbr;
		const std::vector<u8> img = bakeScript(musicScript, sbr);
		ScriptVm vm;
		u8* blob = static_cast<u8*>(std::malloc(img.size()));
		CHECK(blob != nullptr);
		if (blob) {
			std::memcpy(blob, img.data(), img.size());
			CHECK(vm.adopt(blob, u32(img.size())));
			PakWriter pak;
			const MusicBakeResult mr = bakeMusic(vm, dir, 44100, pak);
			CHECK(mr.themes == 4 && mr.baked == 2 && mr.missing.size() == 2 && pak.has("music/test_day_std") &&
			      pak.has("music/test_ngt_std"));
		}
	}
	// ---- no C_MUSICTHEME instances (Archolos): every track in the folder is baked ----
	{
		ScriptVm vm;
		PakWriter pak;
		const MusicBakeResult mr = bakeMusic(vm, dir, 44100, pak);
		CHECK(mr.themes == 0 && mr.files == 2 && mr.baked == 2 && pak.has("music/test_day_std") && pak.has("music/test_ngt_std"));
	}

	std::printf("audio_bake: %d checks, %d failed\n", gChecks, gFailures);
	return gFailures ? 1 : 0;
}
