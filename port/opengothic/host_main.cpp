// Host harness for the OpenGothic port.
//
// Two modes:
//  1) OpenGothic logic (default / -g <Gothic install dir>): runs the real
//     unmodified Gothic/Resources/GameSession/GameScript/World/Npc code from
//     g3og on top of the port's engine boundary.
//  2) Port renderer from data.pak (--pak <data.pak> [--world N] [--frames N]
//     [--out frame.png]): loads our baked archive through g3::Pak and renders
//     a real frame with the port's software renderer, saved through the port's
//     Tempest::Pixmap PNG writer.
#include "port_engine.h"

#include "audio_host.h"
#include "app.h"
#include "gfx_soft.h"
#include "g3ds/pak.h"

#include "commandline.h"
#include "gothic.h"
#include "resources.h"
#include "gamemusic.h"
#include "game/gamesession.h"
#include "world/world.h"
#include "world/objects/npc.h"
#include "graphics/shaders.h"
#include "graphics/renderer.h"

#include <Tempest/Pixmap>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

int runDataPak(const char* pakPath, const char* world, int frames, const char* outPath) {
	// Check the archive through the port's Pak reader first (data.pak loading).
	g3::Pak probe;
	if (!probe.open(pakPath)) {
		std::fprintf(stderr, "error: cannot open data.pak: %s\n", pakPath);
		return 1;
	}
	const unsigned entries = probe.count();
	const bool hasScript = probe.find("script/gothic") != nullptr;
	probe.close();

	g3::gfx::init();
	g3::App app;
	if (!app.init(pakPath, world)) {
		std::fprintf(stderr, "error: %s\n", app.error());
		g3::gfx::shutdown();
		return 1;
	}
	for (int i = 0; i < frames; ++i)
		app.update(g3::Input {}, 1.0f / 30.0f);
	app.render();

	const g3::u8* fb = g3::gfx::softFramebuffer();
	Tempest::Pixmap pm(g3::gfx::SCREEN_W, g3::gfx::SCREEN_H, Tempest::TextureFormat::RGBA8);
	const size_t bytes = size_t(g3::gfx::SCREEN_W) * g3::gfx::SCREEN_H * 4;
	std::memcpy(pm.data(), fb, bytes);
	unsigned nonBlack = 0, distinct = 0;
	unsigned colors[16] = {};
	for (size_t i = 0; i < bytes; i += 4) {
		const unsigned rgb = (unsigned(fb[i]) << 16) | (unsigned(fb[i + 1]) << 8) | fb[i + 2];
		if (rgb != 0) ++nonBlack;
		unsigned h = (rgb * 2654435761u) & 15u;
		if (colors[h] == 0) ++distinct;
		if (colors[h] < 16) ++colors[h];
	}
	pm.save(outPath, "png");
	std::printf("data.pak=%s entries=%u script=%s frames=%d frame=%s size=%dx%d nonblack=%u distinctColors=%u\n",
	            pakPath, entries, hasScript ? "yes" : "no", frames, outPath, g3::gfx::SCREEN_W, g3::gfx::SCREEN_H,
	            nonBlack, distinct);
	app.shutdown();
	g3::gfx::shutdown();
	return 0;
}

int runOpengothicHost(int argc, const char** argv, const char* defaultG, bool hasG, std::string world, const char* outPath) {
	std::vector<const char*> args;
	args.reserve(size_t(argc) + 2);
	args.push_back(argv[0]);
	if (!hasG) {
		args.push_back("-g");
		args.push_back(defaultG);
	}
	for (int i = 1; i < argc; ++i) {
		const char* a = argv[i];
		if (std::strcmp(a, "--pak") == 0 || std::strcmp(a, "--world") == 0 || std::strcmp(a, "--frames") == 0 ||
		    std::strcmp(a, "--out") == 0) {
			++i; // skip port option and its value
			continue;
		}
		args.push_back(a);
	}

	CommandLine cmd(int(args.size()), args.data());
	Tempest::Device& device = PortEngine::device();

	g3::HostAudio audio;
	PortEngine::setAudioOut(&audio);

	Resources resources(device);
	Shaders shaders;
	shaders.waitCompiler();
	std::printf("shaders=real options=%d\n", int(Shaders::options().doShadows));
	Gothic gothic;
	gothic.setupGlobalScripts();
	GameMusic music;

	if (world.empty()) world = std::string(gothic.defaultWorld());
	auto session = std::make_unique<GameSession>(world);
	auto* w = session->world();
	auto* pl = session->player();
	std::printf("world=%s npcs=%u hero=%s\n", w ? std::string(w->name()).c_str() : "(null)",
	            w ? w->npcCount() : 0u, pl ? "yes" : "no");

	if (outPath && *outPath && session->view() != nullptr) {
		Renderer renderer;
		constexpr int W = 400, H = 240;
		Tempest::Attachment result = device.attachment(Tempest::TextureFormat::RGBA8, W, H, false);
		Tempest::CommandBuffer cb = device.commandBuffer();
		{
			auto enc = cb.startEncoding(device);
			renderer.draw(result, enc, 0, *session->view(), session->camera(), session->time(), session->tickCount());
			enc.setDebugMarker("openGothic-frame");
		}
		Tempest::Pixmap frame = device.readPixels(result);
		unsigned nonBlack = 0;
		if (const auto* px = static_cast<const uint8_t*>(frame.data())) {
			for (size_t i = 0; i + 3 < frame.dataSize(); i += 4)
				if (px[i] || px[i + 1] || px[i + 2]) ++nonBlack;
		}
		frame.save(outPath, "png");
		std::printf("renderer=OpenGothic frame=%s size=%ux%u nonblack=%u\n", outPath, frame.w(), frame.h(), nonBlack);
	}
	return 0;
}

} // namespace

int main(int argc, const char** argv) {
	const char* pakPath = nullptr;
	const char* pakWorld = nullptr;
	const char* outPath = "og_frame.png";
	int frames = 1;

	for (int i = 1; i < argc; ++i) {
		if (std::strcmp(argv[i], "--pak") == 0 && i + 1 < argc) pakPath = argv[++i];
		else if (std::strcmp(argv[i], "--world") == 0 && i + 1 < argc) pakWorld = argv[++i];
		else if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) outPath = argv[++i];
		else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) frames = std::atoi(argv[++i]);
	}
	if (pakPath != nullptr) return runDataPak(pakPath, pakWorld, frames > 0 ? frames : 1, outPath);

	// OpenGothic logic mode: look for a Gothic installation when -g was not passed.
	bool hasG = false;
	for (int i = 1; i < argc; ++i)
		if (std::strcmp(argv[i], "-g") == 0) hasG = true;

	std::string defaultG;
	if (!hasG) {
		const char* env = std::getenv("GOTHIC_DIR");
		if (env && *env) defaultG = env;
		if (defaultG.empty()) {
			const char* candidates[] = {
			    "C:/Program Files (x86)/Steam/steamapps/common/Gothic",
			    "C:/GOG Games/Gothic",
			    "/mnt/c/Program Files (x86)/Steam/steamapps/common/Gothic",
			};
			for (const char* p : candidates) {
				std::string probe = std::string(p) + "/_work/Data/Scripts/_compiled/GOTHIC.DAT";
				std::ifstream f(probe, std::ios::binary);
				if (f.good() || std::filesystem::exists(p)) { defaultG = p; break; }
			}
		}
		if (defaultG.empty()) {
			std::puts("SKIP: Gothic installation not found (pass -g <dir> or set GOTHIC_DIR)");
			return 0;
		}
#ifdef _WIN32
		// OpenGothic's CommandLine reads the native wide command line, not
		// argv; re-launch once with an explicit quoted -g argument on Windows.
		std::string command = "\"";
		command += _pgmptr;
		command += "\" -g \"";
		command += defaultG;
		command += "\"";
		for (int i = 1; i < argc; ++i) {
			command += " \"";
			command += argv[i];
			command += "\"";
		}
		STARTUPINFOA si {};
		si.cb = sizeof(si);
		PROCESS_INFORMATION pi {};
		if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
			return 1;
		WaitForSingleObject(pi.hProcess, INFINITE);
		DWORD code = 1;
		GetExitCodeProcess(pi.hProcess, &code);
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		return int(code);
#endif
	}

	std::string world;
	for (int i = 1; i + 1 < argc; ++i)
		if (std::strcmp(argv[i], "-w") == 0) world = argv[i + 1];
	std::string ogOut = "og_world.png";
	for (int i = 1; i + 1 < argc; ++i)
		if (std::strcmp(argv[i], "--out") == 0) ogOut = argv[i + 1];
	return runOpengothicHost(argc, argv, defaultG.c_str(), hasG, world, ogOut.c_str());
}
