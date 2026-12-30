#include "og_script.h"

#include <zenkit/DaedalusScript.hh>
#include <zenkit/DaedalusVm.hh>
#include <zenkit/Stream.hh>
#include <zenkit/addon/daedalus.hh>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "game/definitions/spelldefinitions.h"
#include "game/definitions/svmdefinitions.h"

namespace g3::og {

namespace {

// Mirrors Gothic::setupCommonScriptClasses from OpenGothic
// (common/gothic.cpp): register the script classes ZenKit knows by type, and
// keep C_SVM / C_FIGHTAI type-less (opaque), as Gothic's scripts and mods rely
// on custom layouts for those two.
void setupGothicScriptClasses(zenkit::DaedalusScript& sc) {
	auto registerIfExists = [&](std::string_view sym, auto reg) {
		if (sc.find_symbol_by_name(sym) != nullptr) reg(sc);
	};
	auto registerOpaque = [&](std::string_view sym) {
		if (auto* ptr = sc.find_symbol_by_name(sym)) sc.register_as_opaque(ptr);
	};

	registerIfExists("C_GILVALUES", zenkit::IGuildValues::register_);
	registerIfExists("C_NPC", zenkit::INpc::register_);
	registerIfExists("C_MISSION", zenkit::IMission::register_);
	registerIfExists("C_ITEM", zenkit::IItem::register_);
	registerIfExists("C_FOCUS", zenkit::IFocus::register_);
	registerIfExists("C_INFO", zenkit::IInfo::register_);
	registerIfExists("C_ITEMREACT", zenkit::IItemReact::register_);
	registerIfExists("C_SPELL", zenkit::ISpell::register_);
	registerOpaque("C_SVM");
	registerIfExists("C_MENU", zenkit::IMenu::register_);
	registerIfExists("C_MENU_ITEM", zenkit::IMenuItem::register_);
	registerIfExists("CCAMSYS", zenkit::ICamera::register_);
	registerIfExists("C_MUSICSYS_CFG", zenkit::IMusicSystem::register_);
	registerIfExists("C_MUSICTHEME", zenkit::IMusicTheme::register_);
	registerIfExists("C_MUSICJINGLE", zenkit::IMusicJingle::register_);
	registerIfExists("C_PARTICLEFX", zenkit::IParticleEffect::register_);
	registerIfExists("CFX_BASE", zenkit::IEffectBase::register_);
	registerIfExists("C_PARTICLEFXEMITKEY", zenkit::IParticleEffectEmitKey::register_);
	registerOpaque("C_FIGHTAI");
	registerIfExists("C_SFX", zenkit::ISoundEffect::register_);
	registerIfExists("C_SNDSYS_CFG", zenkit::ISoundSystem::register_);
}

} // namespace

bool hlpStrCmpEquals(std::string_view a, std::string_view b) {
	if (a.size() != b.size()) return false;
	const auto fold = [](unsigned char c) -> unsigned char {
		return (c >= 'a' && c <= 'z') ? static_cast<unsigned char>(c - 32) : c;
	};
	for (std::size_t i = 0; i < a.size(); ++i)
		if (fold(static_cast<unsigned char>(a[i])) != fold(static_cast<unsigned char>(b[i]))) return false;
	return true;
}

Script::Script() = default;
Script::~Script() = default;

void Script::onMissingExternal(std::string_view name) {
	_lastMissing = std::string(name);
	if (std::find(_missing.begin(), _missing.end(), _lastMissing) == _missing.end())
		_missing.push_back(_lastMissing);
}

bool Script::loadMemory(const void* data, std::size_t size, bool gothic1, bool ignoreConst) {
	(void)gothic1;
	_vm.reset();
	_svm.reset();
	_spells.reset();
	_missing.clear();
	_lastMissing.clear();
	if (!data || size == 0) return false;

	try {
		// Read::from(const std::byte*, size) wraps the caller's buffer without
		// copying; DaedalusScript::load consumes it immediately.
		std::unique_ptr<zenkit::Read> rd(zenkit::Read::from(reinterpret_cast<const std::byte*>(data), size));
		if (!rd) return false;
		zenkit::DaedalusScript script;
		script.load(rd.get());

		auto flags = zenkit::DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS;
		if (ignoreConst) flags |= zenkit::DaedalusVmExecutionFlag::IGNORE_CONST_SPECIFIER;
		_vm = std::make_unique<zenkit::DaedalusVm>(std::move(script), flags);
		_vm->register_exception_handler(zenkit::lenient_vm_exception_handler);
		setupClasses();
		setupCommonApi();
		_spells = std::make_unique<SpellDefinitions>(*_vm);
		_svm = std::make_unique<SvmDefinitions>(*_vm);
		return true;
	} catch (const std::exception& ex) {
		std::fprintf(stderr, "[og] script load failed: %s\n", ex.what());
		_vm.reset();
		return false;
	}
}

bool Script::loadFile(const char* path, bool gothic1, bool ignoreConst) {
	try {
		std::unique_ptr<zenkit::Read> rd(zenkit::Read::from(path));
		if (!rd) return false;
		(void)gothic1;
		_vm.reset();
		_svm.reset();
		_spells.reset();
		_missing.clear();
		_lastMissing.clear();

		zenkit::DaedalusScript script;
		script.load(rd.get());
		auto flags = zenkit::DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS;
		if (ignoreConst) flags |= zenkit::DaedalusVmExecutionFlag::IGNORE_CONST_SPECIFIER;
		_vm = std::make_unique<zenkit::DaedalusVm>(std::move(script), flags);
		_vm->register_exception_handler(zenkit::lenient_vm_exception_handler);
		setupClasses();
		setupCommonApi();
		_spells = std::make_unique<SpellDefinitions>(*_vm);
		_svm = std::make_unique<SvmDefinitions>(*_vm);
		return true;
	} catch (const std::exception& ex) {
		std::fprintf(stderr, "[og] script load failed (%s): %s\n", path ? path : "?", ex.what());
		_vm.reset();
		return false;
	}
}

void Script::setupClasses() {
	setupGothicScriptClasses(*_vm);
}

void Script::setupCommonApi() {
	auto& vmRef = *_vm;

	// Gothic::setupVmCommonApi: unresolved externals are reported by name and
	// answered with a zero return, like the original engine does.
	vmRef.register_default_external([this](std::string_view name) { onMissingExternal(name); });

	if (auto* sym = vmRef.find_symbol_by_name("C_SVM")) vmRef.register_as_opaque(sym);
	if (auto* sym = vmRef.find_symbol_by_name("C_FIGHTAI")) vmRef.register_as_opaque(sym);

	vmRef.register_external("concatstrings", [](std::string_view a, std::string_view b) {
		return std::string(a) + std::string(b);
	});
	vmRef.register_external("inttostring", [](int i) { return std::to_string(i); });
	vmRef.register_external("floattostring", [](float f) { return std::to_string(f); });
	vmRef.register_external("inttofloat", [](int i) { return static_cast<float>(i); });
	vmRef.register_external("floattoint", [](float f) { return static_cast<int>(f); });
	vmRef.register_external("hlp_strcmp", [](std::string_view a, std::string_view b) {
		return hlpStrCmpEquals(a, b) ? 1 : 0;
	});

	// The port's deterministic random source; replaced by the game's RNG when
	// GameScript is hooked up.
	vmRef.register_external("hlp_random", [this](int max) -> int {
		if (max <= 1) return 0;
		_rngState = _rngState * 1664525u + 1013904223u;
		return int(_rngState % uint32_t(max));
	});
}

zenkit::DaedalusVm& Script::vm() {
	if (!_vm) throw std::runtime_error("OpenGothic script is not loaded");
	return *_vm;
}

const zenkit::DaedalusVm& Script::vm() const {
	if (!_vm) throw std::runtime_error("OpenGothic script is not loaded");
	return *_vm;
}

std::string_view Script::svmText(std::string_view speech, int id) {
	if (!_svm) return {};
	return _svm->find(speech, id);
}

const SpellDefinitions& Script::spells() const {
	if (!_spells) throw std::runtime_error("OpenGothic script is not loaded");
	return *_spells;
}

int32_t Script::callInt(const char* fn) {
	if (!_vm || !fn) return 0;
	auto* sym = _vm->find_symbol_by_name(fn);
	if (!sym) return 0;
	try {
		if (sym->has_return())
			return _vm->call_function<int32_t>(sym);
		_vm->call_function(sym);
		return 0;
	} catch (const std::exception& ex) {
		std::fprintf(stderr, "[og] call %s failed: %s\n", fn, ex.what());
		return 0;
	}
}

bool Script::hasSymbol(const char* name) const {
	return _vm && name && _vm->find_symbol_by_name(name) != nullptr;
}

} // namespace g3::og
