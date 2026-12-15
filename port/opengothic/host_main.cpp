// Headless host harness for the OpenGothic port.
//
// It runs the real OpenGothic Gothic/Resources/GameSession/World/GameScript
// code from g3og (unmodified upstream sources) on top of the port's engine
// boundary (headless Tempest implementation in src/tempest_headless.cpp).
//
// Usage: g3ds-og-host -g <Gothic install dir> [-w <world.zen>]
// Without -g the usual install paths are scanned; if no game data is found
// the program exits 0 with a SKIP line (like test_og_script).
#include "port_engine.h"

#include "commandline.h"
#include "gothic.h"
#include "resources.h"
#include "gamemusic.h"
#include "game/gamesession.h"
#include "world/world.h"
#include "world/objects/npc.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

int main(int argc, const char** argv) {
	// Look for a Gothic installation when -g was not passed.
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
			for (const char* p : candidates)
				if (std::filesystem::exists(p)) { defaultG = p; break; }
		}
		if (defaultG.empty()) {
			std::puts("SKIP: Gothic installation not found (pass -g <dir> or set GOTHIC_DIR)");
			return 0;
		}
	}

	std::vector<const char*> args;
	args.reserve(size_t(argc) + 2);
	args.push_back(argv[0]);
	if (!hasG) {
		args.push_back("-g");
		args.push_back(defaultG.c_str());
	}
	for (int i = 1; i < argc; ++i) args.push_back(argv[i]);

	CommandLine cmd(int(args.size()), args.data());
	Tempest::Device& device = PortEngine::device();

	Resources resources(device);
	Gothic gothic;
	gothic.setupGlobalScripts();
	GameMusic music;

	std::string world(gothic.defaultWorld());
	for (int i = 1; i + 1 < argc; ++i)
		if (std::strcmp(argv[i], "-w") == 0) world = argv[i + 1];

	auto session = std::make_unique<GameSession>(world);
	auto* w = session->world();
	auto* pl = session->player();
	std::printf("world=%s npcs=%u hero=%s\n", w ? std::string(w->name()).c_str() : "(null)",
	            w ? w->npcCount() : 0u, pl ? "yes" : "no");
	return 0;
}
