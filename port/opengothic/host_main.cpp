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
#include "pak_vfs.h"
#include "og_runtime.h"

#include "audio_host.h"
#include "app.h"
#include "gfx_soft.h"
#include "g3ds/pak.h"

#include "game/gamesession.h"
#include "world/world.h"
#include "world/objects/npc.h"
#include "graphics/shaders.h"

#include <Tempest/Attachment>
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

int runOpengothicHost(int argc, const char** argv, const char* defaultG, bool hasG, std::string world,
                      const char* outPath, const char* vfsSource) {
	std::vector<const char*> args;
	args.reserve(size_t(argc) + 2);
	args.push_back(argv[0]);
	if (!hasG) {
		args.push_back("-g");
		args.push_back(defaultG);
	}
	const char* settingsPath = nullptr;
	bool openMenu = false;
	for (int i = 1; i < argc; ++i) {
		const char* a = argv[i];
		if (std::strcmp(a, "--settings") == 0 && i + 1 < argc) {
			settingsPath = argv[++i];
			continue;
		}
		if (std::strcmp(a, "--menu") == 0) {
			openMenu = true;
			continue;
		}
		args.push_back(a);
	}

	g3::HostAudio audio;
	PortEngine::setAudioOut(&audio);
	if (!g3::gfx::init()) {
		std::fprintf(stderr, "error: gfx init failed\n");
		return 1;
	}

	PortEngine::OpenGothicConfig cfg;
	cfg.world = world.empty() ? nullptr : world.c_str();
	cfg.settingsPath = settingsPath;
	cfg.width = 400;
	cfg.height = 240;
	cfg.argc = int(args.size());
	cfg.argv = args.data();
	cfg.tempParent = nullptr;
	PortEngine::OpenGothicRuntime runtime;
	std::string err;
	if (!runtime.start(cfg, &err)) {
		std::fprintf(stderr, "error: %s\n", err.c_str());
		g3::gfx::shutdown();
		return 1;
	}
	if (vfsSource != nullptr && *vfsSource)
		std::printf("data.pak=%s vfs=yes\n", vfsSource);
	std::printf("shaders=real options=%d\n", int(Shaders::options().doShadows));

	auto* session = runtime.session();
	auto* w = runtime.world();
	auto* pl = runtime.player();
	std::printf("world=%s npcs=%u hero=%s\n", w ? std::string(w->name()).c_str() : "(null)",
	            w ? w->npcCount() : 0u, pl ? "yes" : "no");

	// Optional multi-frame host smoke test (the 3DS main drives the same
	// tick/render loop continuously).
	int frames = 1;
	for (int i = 1; i + 1 < argc; ++i)
		if (std::strcmp(argv[i], "--frames") == 0) frames = std::atoi(argv[i + 1]);
	for (int i = 1; i < frames; ++i) runtime.tick(33, PortEngine::OpenGothicInput {});
	if (openMenu) runtime.openMenu();
	const auto& cfgSettings = runtime.settings();
	std::printf("settings=%s draw=%um objects=%u npc=%u antialias=%u stereo=%u wide=%u menu=%s\n",
	            settingsPath ? settingsPath : "(defaults)", unsigned(cfgSettings.drawMetres), unsigned(cfgSettings.objects),
	            unsigned(cfgSettings.npcDistance), unsigned(cfgSettings.antialias), unsigned(cfgSettings.stereo),
	            unsigned(cfgSettings.wideScreen() ? 1 : 0), openMenu ? "open" : "closed");

	if (outPath && *outPath && session != nullptr && session->view() != nullptr) {
		if (!runtime.render(0)) {
			std::fprintf(stderr, "error: port renderer produced no frame\n");
			runtime.stop();
			g3::gfx::shutdown();
			return 3;
		}
		const g3::u8* fb = g3::gfx::softFramebuffer();
		Tempest::Pixmap frame(g3::gfx::SCREEN_W, g3::gfx::SCREEN_H, Tempest::TextureFormat::RGBA8);
		const size_t bytes = size_t(g3::gfx::SCREEN_W) * g3::gfx::SCREEN_H * 4;
		std::memcpy(frame.data(), fb, bytes);
		unsigned nonBlack = 0, distinctBuckets = 0;
		unsigned buckets[256] = {};
		for (size_t i = 0; i + 3 < bytes; i += 4) {
			if (fb[i] || fb[i + 1] || fb[i + 2]) ++nonBlack;
			const unsigned rgb = (unsigned(fb[i]) << 16) | (unsigned(fb[i + 1]) << 8) | fb[i + 2];
			const unsigned h = (rgb * 2654435761u) & 255u;
			if (buckets[h] == 0) ++distinctBuckets;
			if (buckets[h] < 256) ++buckets[h];
		}
		const auto rs = PortEngine::renderStats();
		const auto os = g3::gfx::ogStats();
		const auto ss = g3::gfx::softStats();
		frame.save(outPath, "png");
		std::printf("renderer=port frame=%s size=%ux%u nonblack=%u distinctColors=%u\n",
		            outPath, g3::gfx::SCREEN_W, g3::gfx::SCREEN_H, nonBlack, distinctBuckets);
		std::printf("raster=soft clusters=%llu/%llu batches=%u tris=%llu submitted=%u clipped=%u backface=%u rasterised=%u pixelsWritten=%u\n",
		            (unsigned long long)rs.visibleClusters, (unsigned long long)rs.visibilityClusters,
		            unsigned(os.batches), (unsigned long long)rs.sceneTriangles, ss.trianglesSubmitted,
		            ss.trianglesClipped, ss.trianglesBackface, ss.trianglesRasterised, ss.pixelsWritten);
		if (rs.visibleClusters == 0 || rs.sceneTriangles == 0 || nonBlack == 0 || distinctBuckets < 8) {
			std::fprintf(stderr, "error: port renderer produced no rasterized geometry\n");
			runtime.stop();
			g3::gfx::shutdown();
			return 3;
		}
	}
	runtime.stop();
	g3::gfx::shutdown();
	return 0;
}

int materializeCache(const char* pak, const char* parent) {
	if (pak == nullptr || parent == nullptr) {
		std::fprintf(stderr, "usage: g3ds-og-host --materialize-cache <data.pak> <parent-dir>\n");
		return 2;
	}
	uint32_t vfsEntries = 0;
	if (!PortEngine::dataPakHasVfs(pak, &vfsEntries)) {
		std::fprintf(stderr, "error: data.pak has no OpenGothic vfs/ tree: %s\n", pak);
		return 1;
	}
	const std::string fingerprint = PortEngine::dataPakFingerprint(pak);
	if (fingerprint.empty()) {
		std::fprintf(stderr, "error: cannot fingerprint %s\n", pak);
		return 1;
	}
	namespace fs = std::filesystem;
	std::error_code ec;
	const fs::path dir = fs::path(parent) / ("g3og-" + fingerprint);
	fs::remove_all(dir, ec);
	ec.clear();
	fs::create_directories(dir, ec);
	if (ec) {
		std::fprintf(stderr, "error: cannot create %s: %s\n", dir.string().c_str(), ec.message().c_str());
		return 1;
	}
	const std::string root = dir.string();
	PortEngine::PakVfsStats st;
	std::string err;
	auto step = [&](const char* what, bool ok) {
		if (!ok) {
			std::fprintf(stderr, "error: cannot materialize %s: %s\n", what, err.c_str());
			return false;
		}
		std::printf("%s: entries=%u bytes=%llu\n", what, st.entries, (unsigned long long)st.bytes);
		return true;
	};
	if (!step("vfs", PortEngine::materializeDataPakVfs(pak, root, &st, &err))) return 1;
	err.clear();
	if (!step("textures", PortEngine::materializeBakedTextures(pak, root, &st, &err))) return 1;
	err.clear();
	if (!step("scripts", PortEngine::materializeBakedScripts(pak, root, &st, &err))) return 1;
	err.clear();
	if (!step("models", PortEngine::materializeBakedModels(pak, root, &st, &err))) return 1;
	err.clear();
	if (!step("worlds", PortEngine::materializeBakedWorlds(pak, root, &st, &err))) return 1;
	std::ofstream ok(dir / ".ok", std::ios::binary | std::ios::trunc);
	ok << "g3og vfs cache\n";
	ok.close();
	if (!ok) {
		std::fprintf(stderr, "error: cannot write marker\n");
		return 1;
	}
	std::printf("materialized %s (vfs_entries=%u fingerprint=%s)\n", root.c_str(), vfsEntries,
	            fingerprint.c_str());
	return 0;
}

} // namespace

int main(int argc, const char** argv) {
	if (argc >= 4 && std::strcmp(argv[1], "--materialize-cache") == 0)
		return materializeCache(argv[2], argv[3]);
	const char* pakPath = nullptr;
	const char* ogPak = nullptr;
	const char* vfsPak = nullptr;
	const char* pakWorld = nullptr;
	const char* outPath = "og_frame.png";
	int frames = 1;

	for (int i = 1; i < argc; ++i) {
		if (std::strcmp(argv[i], "--pak") == 0 && i + 1 < argc) pakPath = argv[++i];
		else if (std::strcmp(argv[i], "--og-pak") == 0 && i + 1 < argc) ogPak = argv[++i];
		else if (std::strcmp(argv[i], "--vfs-pak") == 0 && i + 1 < argc) vfsPak = argv[++i];
		else if (std::strcmp(argv[i], "--world") == 0 && i + 1 < argc) pakWorld = argv[++i];
		else if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) outPath = argv[++i];
		else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) frames = std::atoi(argv[++i]);
	}
	if (pakPath != nullptr) return runDataPak(pakPath, pakWorld, frames > 0 ? frames : 1, outPath);

	if (ogPak != nullptr) {
		uint32_t vfsEntries = 0;
		if (!PortEngine::dataPakHasVfs(ogPak, &vfsEntries)) {
			std::fprintf(stderr, "error: data.pak has no OpenGothic vfs/ tree: %s\n", ogPak);
			return 1;
		}
		const std::string tmpDir = PortEngine::makeUniqueTempDir("vfs");
		PortEngine::PakVfsStats st;
		std::string err;
		if (!PortEngine::materializeDataPakVfs(ogPak, tmpDir, &st, &err)) {
			std::fprintf(stderr, "error: cannot mount data.pak VFS: %s\n", err.c_str());
			PortEngine::removeDirTree(tmpDir);
			return 1;
		}
		PortEngine::PakVfsStats texStats, scriptStats, worldStats, modelStats;
		auto warnBaked = [](const char* what, bool ok, const std::string& err) {
			if (!ok && !err.empty()) std::fprintf(stderr, "warning: baked %s not materialized: %s\n", what, err.c_str());
		};
		std::string bakeErr;
		warnBaked("textures", PortEngine::materializeBakedTextures(ogPak, tmpDir, &texStats, &bakeErr), bakeErr);
		bakeErr.clear();
		warnBaked("scripts", PortEngine::materializeBakedScripts(ogPak, tmpDir, &scriptStats, &bakeErr), bakeErr);
		bakeErr.clear();
		warnBaked("models", PortEngine::materializeBakedModels(ogPak, tmpDir, &modelStats, &bakeErr), bakeErr);
		bakeErr.clear();
		warnBaked("worlds", PortEngine::materializeBakedWorlds(ogPak, tmpDir, &worldStats, &bakeErr), bakeErr);
		std::printf("data.pak=%s vfs_entries=%u vfs_bytes=%llu baked_textures=%u baked_scripts=%u baked_models=%u baked_worlds=%u vfs_root=%s\n",
		            ogPak, st.entries, (unsigned long long)st.bytes, texStats.entries, scriptStats.entries,
		            modelStats.entries, worldStats.entries, tmpDir.c_str());
		std::string worldArg;
		for (int i = 1; i + 1 < argc; ++i)
			if (std::strcmp(argv[i], "-w") == 0) worldArg = argv[i + 1];
		if (worldArg.empty() && pakWorld != nullptr) worldArg = pakWorld;
		std::vector<std::string> childArgs;
#ifdef _WIN32
		childArgs.push_back(_pgmptr);
#else
		childArgs.push_back(argv[0]);
#endif
		childArgs.push_back("-g");
		childArgs.push_back(tmpDir);
		if (!worldArg.empty()) {
			childArgs.push_back("-w");
			childArgs.push_back(worldArg);
		}
		childArgs.push_back("--out");
		childArgs.push_back(outPath);
		if (frames > 1) {
			childArgs.push_back("--frames");
			childArgs.push_back(std::to_string(frames));
		}
		childArgs.push_back("--vfs-pak");
		childArgs.push_back(ogPak ? ogPak : "");
		int code = 1;
#ifdef _WIN32
		std::string command;
		for (const std::string& a : childArgs) {
			if (!command.empty()) command += " ";
			command += "\"";
			for (char c : a) {
				if (c == '"') command += '\\';
				command += c;
			}
			command += "\"";
		}
		STARTUPINFOA si {};
		si.cb = sizeof(si);
		PROCESS_INFORMATION pi {};
		if (CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
			WaitForSingleObject(pi.hProcess, INFINITE);
			DWORD exitCode = 1;
			GetExitCodeProcess(pi.hProcess, &exitCode);
			code = int(exitCode);
			CloseHandle(pi.hThread);
			CloseHandle(pi.hProcess);
		} else {
			std::fprintf(stderr, "error: cannot launch data.pak VFS child process\n");
		}
#else
		std::vector<const char*> cargs;
		for (const std::string& a : childArgs) cargs.push_back(a.c_str());
		code = runOpengothicHost(int(cargs.size()), cargs.data(), tmpDir.c_str(), true, worldArg, outPath, ogPak);
#endif
		PortEngine::removeDirTree(tmpDir);
		return code;
	}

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
	if (world.empty() && pakWorld != nullptr) world = pakWorld;
	return runOpengothicHost(argc, argv, defaultG.c_str(), hasG, world, ogOut.c_str(), vfsPak);
}
