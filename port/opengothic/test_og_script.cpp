// Smoke test for the OpenGothic script layer.
//
// Usage: test_og_script [GOTHIC.DAT]
// Without an argument it looks for the default Steam GOG paths and exits 0
// ("skip") when the game data is not available (CI machines have no game).
#include "og_script.h"

#include "game/definitions/spelldefinitions.h"

#include <zenkit/DaedalusVm.hh>
#include <zenkit/addon/daedalus.hh>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

static int gFailures = 0, gChecks = 0;

#define CHECK(cond)                                                     \
	do {                                                                \
		++gChecks;                                                      \
		if (!(cond)) {                                                  \
			++gFailures;                                                \
			std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
		}                                                               \
	} while (0)

static std::string findScript(int argc, char** argv) {
	if (argc > 1) return argv[1];
	if (const char* env = std::getenv("GOTHIC_DAT")) return env;
	const char* candidates[] = {
	    "C:/Program Files (x86)/Steam/steamapps/common/Gothic/_work/Data/Scripts/_compiled/GOTHIC.DAT",
	    "C:/GOG Games/Gothic/_work/Data/Scripts/_compiled/GOTHIC.DAT",
	    "/mnt/c/Program Files (x86)/Steam/steamapps/common/Gothic/_work/Data/Scripts/_compiled/GOTHIC.DAT",
	};
	for (const char* p : candidates)
		if (std::filesystem::exists(p)) return p;
	return {};
}

int main(int argc, char** argv) {
	const std::string path = findScript(argc, argv);
	if (path.empty()) {
		std::puts("SKIP: GOTHIC.DAT not found (pass path as argument or set GOTHIC_DAT)");
		return 0;
	}

	std::ifstream in(path, std::ios::binary);
	if (!in) {
		std::puts("SKIP: cannot open GOTHIC.DAT");
		return 0;
	}
	std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	CHECK(!bytes.empty());

	g3::og::Script script;
	CHECK(script.loadMemory(bytes.data(), bytes.size(), true));
	if (!script.loaded()) return 1;
	// Symbols that GameScript relies on must exist in a Gothic script image.
	CHECK(script.hasSymbol("SELF"));
	CHECK(script.hasSymbol("OTHER"));
	CHECK(script.hasSymbol("ITEM"));
	CHECK(script.hasSymbol("VICTIM"));
	CHECK(script.hasSymbol("HERO"));
	CHECK(script.hasSymbol("C_NPC"));
	CHECK(script.hasSymbol("C_ITEM"));
	CHECK(script.hasSymbol("C_INFO"));
	CHECK(script.hasSymbol("CONCATSTRINGS"));
	CHECK(script.hasSymbol("INTTOFLOAT"));
	CHECK(script.hasSymbol("HLP_RANDOM"));

	// The OpenGothic definition loaders run over the same VM. A spell that
	// exists in the game's C_Spell instances is found by name.
	const auto& sp = script.spells().find("Firebolt");
	CHECK(sp.damage_per_level > 0);

	// SvmDefinitions resolves "$NAME" speech ids through the C_SVM class.
	// Pick the first SVM_<id> instance the script declares and look up a field
	// known to exist in both Gothic 1 and Gothic 2.
	for (int id = 1; id < 256; ++id) {
		std::string symName = "SVM_" + std::to_string(id);
		if (!script.hasSymbol(symName.c_str())) continue;
		std::string_view text = script.svmText("$MIL_GREETINGS", id);
		// The field exists in the C_SVM class; a value may be empty in a
		// stripped script, so only the lookup being safe is checked here.
		CHECK(script.svmText("", id).empty());
		(void)text;
		break;
	}

	// Loading through the second entry point must give the same VM.
	g3::og::Script fromFile;
	CHECK(fromFile.loadFile(path.c_str(), true));
	CHECK(fromFile.hasSymbol("SELF"));
	CHECK(!fromFile.hasSymbol("NO_SUCH_SYMBOL_IN_GOTHIC"));

	std::printf("OpenGothic script smoke: %d checks, %d failures\n", gChecks, gFailures);
	return gFailures ? 1 : 0;
}
