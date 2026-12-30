// Script layer of the port: a ZenKit Daedalus VM configured the way
// OpenGothic's GameScript configures it (common script classes and API),
// using OpenGothic's own definition loaders (SvmDefinitions, SpellDefinitions).
//
// This is the first brick of the M1 milestone: OpenGothic script logic runs on
// ZenKit's DaedalusVm, while the engine services are supplied by port code.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace zenkit {
class DaedalusVm;
}

class SvmDefinitions;
class SpellDefinitions;

namespace g3::og {

// HLP_STRCMP: Gothic compares strings ignoring the case of ASCII letters.
bool hlpStrCmpEquals(std::string_view a, std::string_view b);

class Script {
public:
	Script();
	~Script();
	Script(const Script&) = delete;
	Script& operator=(const Script&) = delete;

	// `data` is a compiled Daedalus script (GOTHIC.DAT / *.DAT).
	bool loadMemory(const void* data, std::size_t size, bool gothic1, bool ignoreConst = false);
	bool loadFile(const char* path, bool gothic1, bool ignoreConst = false);

	bool loaded() const { return _vm != nullptr; }
	zenkit::DaedalusVm& vm();
	const zenkit::DaedalusVm& vm() const;

	// OpenGothic's SvmDefinitions / SpellDefinitions over this VM.
	std::string_view svmText(std::string_view speech, int id);
	const SpellDefinitions& spells() const;

	// Calls a script function, returning its int result (0 for void/missing).
	int32_t callInt(const char* fn);

	// Functions the scripts declare as external but nobody registered yet.
	const std::vector<std::string>& missingExternals() const { return _missing; }
	void clearMissingExternals() { _missing.clear(); }
	const std::string& lastMissingExternal() const { return _lastMissing; }

	bool hasSymbol(const char* name) const;

private:
	void setupClasses();
	void setupCommonApi();
	void onMissingExternal(std::string_view name);

	std::unique_ptr<zenkit::DaedalusVm> _vm;
	std::unique_ptr<SvmDefinitions> _svm;
	std::unique_ptr<SpellDefinitions> _spells;
	std::vector<std::string> _missing;
	std::string _lastMissing;
	uint32_t _rngState = 0;
};

} // namespace g3::og
