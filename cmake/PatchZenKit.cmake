# Compatibility patch for the pinned ZenKit revision (see CMakeLists.txt).
#
# Run as a script:
#   cmake -DZENKIT_SOURCE_DIR=<path> -P cmake/PatchZenKit.cmake
#
# The patch is idempotent (it checks for its own marker) and is applied at
# configure time, before any ZenKit source file is compiled.
#
# 1. ArchiveBinary.cc: ReadArchiveBinary::read_header() used
#    read_line_then_ignore("\n"), which skips *all* following newline bytes.
#    The binary object count of World's material archive can start with 0x0A
#    (e.g. 3338 = 0x0D0A), so the first byte of the count was eaten and
#    Mesh::load tried to allocate gigabytes of materials.
# 2. BuildSupport.cmake: the Win32 mmap probe calls CreateFile(L"...") in C,
#    which fails under MinGW without UNICODE defined. Use CreateFileW so
#    Windows builds get ZenKit's memory-mapped VFS instead of loading every
#    archive completely into RAM.

if (NOT DEFINED ZENKIT_SOURCE_DIR OR ZENKIT_SOURCE_DIR STREQUAL "")
    message(FATAL_ERROR "PatchZenKit: ZENKIT_SOURCE_DIR is not set")
endif ()

function(g3ds_patch_zenkit_file rel marker old_text new_text)
    set(path "${ZENKIT_SOURCE_DIR}/${rel}")
    if (NOT EXISTS "${path}")
        message(FATAL_ERROR "PatchZenKit: ${path} does not exist")
    endif ()
    file(READ "${path}" content)
    string(FIND "${content}" "${marker}" already)
    if (NOT already EQUAL -1)
        return()
    endif ()
    string(FIND "${content}" "${old_text}" pos)
    if (pos EQUAL -1)
        message(FATAL_ERROR "PatchZenKit: expected code was not found in ${path}; "
                            "the pinned ZenKit revision changed?")
    endif ()
    string(REPLACE "${old_text}" "${new_text}" content "${content}")
    file(WRITE "${path}" "${content}")
    message(STATUS "ZenKit: patched ${rel}")
endfunction()

g3ds_patch_zenkit_file("src/archive/ArchiveBinary.cc"
    "G3DS_ZENKIT_HEADER_NEWLINE_FIX"
    [==[		if (read->read_line_then_ignore("\n") != "END") {
			throw ParserError {"ReadArchiveBinary", "second END missing"};
		}
]==]
    [==[		// G3DS_ZENKIT_HEADER_NEWLINE_FIX: consume exactly the two line
		// breaks after END.  Do not skip arbitrary whitespace: the binary
		// object count can begin with 0x0A (e.g. 3338 = 0x0D0A).
		std::string end_line;
		char c = '\0';
		while ((c = read->read_char()) != '\0' && c != '\r' && c != '\n') {
			end_line.push_back(c);
		}
		if (c == '\r') {
			c = read->read_char();
		}
		if (end_line != "END") {
			throw ParserError {"ReadArchiveBinary", "second END missing"};
		}
		// The writer terminates the header with "END\n" as a line plus its
		// own line terminator, so one more line break follows.
		if (c == '\n') {
			c = read->read_char();
			if (c == '\r') c = read->read_char();
		} else if (c != '\0') {
			read->seek(-1, Whence::CUR);
		}
]==])

g3ds_patch_zenkit_file("src/DaedalusScript.cc"
    "G3DS_OCNPC_MEMBER_HOOKS"
    [==[namespace zenkit {
	DaedalusSymbolNotFound::DaedalusSymbolNotFound(std::string&& sym_name)
]==]
    [==[namespace zenkit {
	// G3DS_OCNPC_MEMBER_HOOKS: optional runtime hook for Archolos 2.0's
	// engine-only OCNPC members (the stock ZenKit library has no game layer).
	using G3dsOcnpcGetIntFn = bool (*)(DaedalusInstance const*, DaedalusSymbol const*, std::uint16_t, std::int32_t*);
	using G3dsOcnpcSetIntFn = bool (*)(DaedalusInstance*, DaedalusSymbol const*, std::uint16_t, std::int32_t);
	using G3dsOcnpcGetFloatFn = bool (*)(DaedalusInstance const*, DaedalusSymbol const*, std::uint16_t, float*);
	using G3dsOcnpcSetFloatFn = bool (*)(DaedalusInstance*, DaedalusSymbol const*, std::uint16_t, float);
	using G3dsOcnpcGetStringFn = bool (*)(DaedalusInstance const*, DaedalusSymbol const*, std::uint16_t, std::string*);
	using G3dsOcnpcSetStringFn = bool (*)(DaedalusInstance*, DaedalusSymbol const*, std::uint16_t, std::string_view);
	namespace {
	G3dsOcnpcGetIntFn    g3dsOcnpcGetInt    = nullptr;
	G3dsOcnpcSetIntFn    g3dsOcnpcSetInt    = nullptr;
	G3dsOcnpcGetFloatFn  g3dsOcnpcGetFloat  = nullptr;
	G3dsOcnpcSetFloatFn  g3dsOcnpcSetFloat  = nullptr;
	G3dsOcnpcGetStringFn g3dsOcnpcGetString = nullptr;
	G3dsOcnpcSetStringFn g3dsOcnpcSetString = nullptr;
	}
	void set_ocnpc_member_hooks(G3dsOcnpcGetIntFn getInt,
	                            G3dsOcnpcSetIntFn setInt,
	                            G3dsOcnpcGetFloatFn getFloat,
	                            G3dsOcnpcSetFloatFn setFloat,
	                            G3dsOcnpcGetStringFn getString,
	                            G3dsOcnpcSetStringFn setString) {
		g3dsOcnpcGetInt = getInt;
		g3dsOcnpcSetInt = setInt;
		g3dsOcnpcGetFloat = getFloat;
		g3dsOcnpcSetFloat = setFloat;
		g3dsOcnpcGetString = getString;
		g3dsOcnpcSetString = setString;
	}

	DaedalusSymbolNotFound::DaedalusSymbolNotFound(std::string&& sym_name)
]==])

g3ds_patch_zenkit_file("src/DaedalusScript.cc"
    "G3DS_OCNPC_HOOK_GET_STRING"
    [==[			return *get_member_ptr<std::string>(index, context);
]==]
    [==[			// G3DS_OCNPC_HOOK_GET_STRING
			if (_m_registered_to == nullptr) {
				if (g3dsOcnpcGetString != nullptr) {
					// Several string arguments can be evaluated before an
					// external call is made (MDL_SetVisualBody takes body and
					// head).  Keep each returned string in a rotating buffer so
					// earlier string_views stay valid until the call executes.
					static std::string hookRing[32];
					static unsigned hookRingIdx = 0;
					std::string& hookValue = hookRing[hookRingIdx++ & 31u];
					if (g3dsOcnpcGetString(context, this, index, &hookValue)) return hookValue;
				}
				throw DaedalusUnboundMemberAccess(this);
			}
			return *get_member_ptr<std::string>(index, context);
]==])

g3ds_patch_zenkit_file("src/DaedalusScript.cc"
    "G3DS_OCNPC_HOOK_GET_FLOAT"
    [==[			return *get_member_ptr<float>(static_cast<uint8_t>(index), context);
]==]
    [==[			// G3DS_OCNPC_HOOK_GET_FLOAT
			if (_m_registered_to == nullptr) {
				if (g3dsOcnpcGetFloat != nullptr) {
					float hookValue = 0.f;
					if (g3dsOcnpcGetFloat(context, this, index, &hookValue)) return hookValue;
				}
				throw DaedalusUnboundMemberAccess(this);
			}
			return *get_member_ptr<float>(static_cast<uint8_t>(index), context);
]==])

g3ds_patch_zenkit_file("src/DaedalusScript.cc"
    "G3DS_OCNPC_HOOK_GET_INT"
    [==[			return *get_member_ptr<std::int32_t>(index, context);
]==]
    [==[			// G3DS_OCNPC_HOOK_GET_INT
			if (_m_registered_to == nullptr) {
				if (g3dsOcnpcGetInt != nullptr) {
					std::int32_t hookValue = 0;
					if (g3dsOcnpcGetInt(context, this, index, &hookValue)) return hookValue;
				}
				throw DaedalusUnboundMemberAccess(this);
			}
			return *get_member_ptr<std::int32_t>(index, context);
]==])

g3ds_patch_zenkit_file("src/DaedalusScript.cc"
    "G3DS_OCNPC_HOOK_SET_STRING"
    [==[			*get_member_ptr<std::string>(index, context) = value;
]==]
    [==[			// G3DS_OCNPC_HOOK_SET_STRING
			if (_m_registered_to == nullptr) {
				if (g3dsOcnpcSetString != nullptr && g3dsOcnpcSetString(context, this, index, value)) return;
				throw DaedalusUnboundMemberAccess(this);
			}
			*get_member_ptr<std::string>(index, context) = value;
]==])

g3ds_patch_zenkit_file("src/DaedalusScript.cc"
    "G3DS_OCNPC_HOOK_SET_FLOAT"
    [==[			*get_member_ptr<float>(index, context) = value;
]==]
    [==[			// G3DS_OCNPC_HOOK_SET_FLOAT
			if (_m_registered_to == nullptr) {
				if (g3dsOcnpcSetFloat != nullptr && g3dsOcnpcSetFloat(context, this, index, value)) return;
				throw DaedalusUnboundMemberAccess(this);
			}
			*get_member_ptr<float>(index, context) = value;
]==])

g3ds_patch_zenkit_file("src/DaedalusScript.cc"
    "G3DS_OCNPC_HOOK_SET_INT"
    [==[			*get_member_ptr<std::int32_t>(index, context) = value;
]==]
    [==[			// G3DS_OCNPC_HOOK_SET_INT
			if (_m_registered_to == nullptr) {
				if (g3dsOcnpcSetInt != nullptr && g3dsOcnpcSetInt(context, this, index, value)) return;
				throw DaedalusUnboundMemberAccess(this);
			}
			*get_member_ptr<std::int32_t>(index, context) = value;
]==])

# A Linux frontend can observe writes to bound C_NPC fields too. Keep this
# optional for command-line importers and hosts without a simulation.
g3ds_patch_zenkit_file("src/DaedalusScript.cc" "G3DS_NOTIFY_NPC_WRITE"
    "	// G3DS_OCNPC_MEMBER_HOOKS:"
    [==[	// G3DS_NOTIFY_NPC_WRITE
#if defined(__linux__) && defined(__GNUC__)
	extern "C" void rg52NpcWritten(const void*) __attribute__((weak));
	static inline void notifyNpcWrite(const void* p) {
		if (rg52NpcWritten) rg52NpcWritten(p);
	}
#else
	static inline void notifyNpcWrite(const void*) {}
#endif
	// G3DS_OCNPC_MEMBER_HOOKS:]==])
foreach(field INT FLOAT STRING)
    g3ds_patch_zenkit_file("src/DaedalusScript.cc" "notifyNpcWrite(context); // ${field}"
        "// G3DS_OCNPC_HOOK_SET_${field}"
        "// G3DS_OCNPC_HOOK_SET_${field}\n\t\t\tnotifyNpcWrite(context); // ${field}")
endforeach()

g3ds_patch_zenkit_file("support/BuildSupport.cmake"
    "CreateFileW(L\\\"test.txt\\\""
    "CreateFile(L\\\"test.txt\\\""
    "CreateFileW(L\\\"test.txt\\\"")

# --- Archolos 2.0 DMA compatibility layer (legacy VM support) ---
# These additions expose the pieces of the VM that the Android fork's
# DirectMemory layer relies on: calls into raw stack arguments, bytecode
# fallback overrides, inspection of the call stack, a back-to-front argument
# move for functions with fewer locals than parameters, and pushing instance
# symbols as integers.

g3ds_patch_zenkit_file("include/zenkit/DaedalusVm.hh"
    "override_function_or_bytecode"
    [==[			_m_function_overrides[sym->address()] = [callback](DaedalusVm& machine) { callback(machine); };
		}

		/// \brief Overrides a function in Daedalus code with an external definition.
]==]
    [==[			_m_function_overrides[sym->address()] = [callback](DaedalusVm& machine) { callback(machine); };
		}

		/// Overrides a function of the scripts, but the callback may give the call back to its bytecode.
		void override_function_or_bytecode(std::string_view name, std::function<bool(DaedalusVm&)> const& callback) {
			auto* sym = find_symbol_by_name(name);
			if (sym == nullptr) throw DaedalusSymbolNotFound {std::string {name}};
			if (sym->is_external()) throw DaedalusVmException {"symbol " + sym->name() + " is already an external"};
			_m_function_fallback_overrides[sym->address()] = callback;
		}

		/// \brief Overrides a function in Daedalus code with an external definition.
]==])

g3ds_patch_zenkit_file("include/zenkit/DaedalusVm.hh"
    "ZKAPI void invoke_function(DaedalusSymbol const* sym);"
    [==[		ZKAPI void unsafe_call(DaedalusSymbol const* sym);
		ZKAPI void unsafe_jump(uint32_t address);
]==]
    [==[		ZKAPI void unsafe_call(DaedalusSymbol const* sym);
		// G3DS_VM_INVOKE_FUNCTION_DECL: calls a script function, registered
		// override or external with the arguments already on the stack.
		ZKAPI void invoke_function(DaedalusSymbol const* sym);
		ZKAPI void unsafe_jump(uint32_t address);
]==])

g3ds_patch_zenkit_file("include/zenkit/DaedalusVm.hh"
    "uint32_t const* pc_address() const noexcept"
    [==[		[[nodiscard]] ZKAPI uint32_t pc() const noexcept {
			return _m_pc;
		}

		[[nodiscard]] ZKAPI std::int32_t
]==]
    [==[		[[nodiscard]] ZKAPI uint32_t pc() const noexcept {
			return _m_pc;
		}

		// G3DS_VM_CALL_STACK_ACCESS: the frames of the call stack, innermost last.
		[[nodiscard]] ZKAPI std::vector<DaedalusCallStackFrame> const& call_stack() const noexcept {
			return _m_call_stack;
		}

		[[nodiscard]] uint32_t const* pc_address() const noexcept {
			return &_m_pc;
		}

		[[nodiscard]] ZKAPI std::int32_t
]==])

g3ds_patch_zenkit_file("include/zenkit/DaedalusVm.hh"
    "std::function<bool(DaedalusVm&)>> _m_function_fallback_overrides;"
    [==[		std::unordered_map<uint32_t, std::function<void(DaedalusVm&)>> _m_function_overrides;
		std::optional<std::function<void(DaedalusVm&, DaedalusSymbol&)>> _m_default_external {std::nullopt};
]==]
    [==[		std::unordered_map<uint32_t, std::function<void(DaedalusVm&)>> _m_function_overrides;
		// G3DS_VM_FALLBACK_OVERRIDES_MEMBER
		std::unordered_map<uint32_t, std::function<bool(DaedalusVm&)>> _m_function_fallback_overrides;
		std::optional<std::function<void(DaedalusVm&, DaedalusSymbol&)>> _m_default_external {std::nullopt};
]==])

g3ds_patch_zenkit_file("include/zenkit/addon/daedalus.hh"
    "#include <string>"
    [==[#include <cstdint>

#define var
]==]
    [==[#include <cstdint>
// G3DS_INPC_COMPAT_STRING_INCLUDE
#include <string>

#define var
]==])

g3ds_patch_zenkit_file("include/zenkit/addon/daedalus.hh"
    "int32_t compat_focus_vob"
    [==[		var int32_t bodystate_interruptable_override;
		var int32_t no_focus;

		ZKAPI static void register_(DaedalusScript& s);
]==]
    [==[		var int32_t bodystate_interruptable_override;
		var int32_t no_focus;

		// G3DS_INPC_COMPAT_FIELDS: not members of C_NPC. OpenGothic keeps here
		// the members of oCNpc that the Ikarus layer lets the scripts read.
		int32_t compat_focus_vob = 0;
		int32_t compat_interact_mob = 0;
		int32_t compat_magic_book = 0;
		int32_t compat_bitfield[5] = {};
		int32_t compat_dive_time = 0;
		int32_t compat_dive_ctr = 0;
		int32_t compat_trafo[16] = {};
		string compat_body_visual;
		string compat_head_visual;

		ZKAPI static void register_(DaedalusScript& s);
]==])

g3ds_patch_zenkit_file("src/DaedalusVm.cc"
    "void DaedalusVm::invoke_function("
    [==[	void DaedalusVm::unsafe_call(DaedalusSymbol const* sym) {
		push_call(sym);
		jump(sym->address());

		// execute until an op_return is reached
		while (exec())
			;

		pop_call();
	}
]==]
    [==[	void DaedalusVm::unsafe_call(DaedalusSymbol const* sym) {
		push_call(sym);
		auto const depth = _m_call_stack.size();
		try {
			jump(sym->address());

			// execute until an op_return is reached
			while (exec())
				;
		} catch (...) {
			while (_m_call_stack.size() >= depth)
				pop_call();
			throw;
		}

		while (_m_call_stack.size() > depth)
			pop_call();
		pop_call();
	}

	// G3DS_VM_INVOKE_FUNCTION
	void DaedalusVm::invoke_function(DaedalusSymbol const* sym) {
		if (sym == nullptr || sym->type() != DaedalusDataType::FUNCTION)
			throw DaedalusVmException {"invoke_function: not a function"};

		std::function<void(DaedalusVm&)> callback;
		if (sym->is_external()) {
			if (auto it = _m_externals.find(const_cast<DaedalusSymbol*>(sym)); it != _m_externals.end()) {
				callback = it->second;
			} else if (_m_default_external.has_value()) {
				callback = [this, sym](DaedalusVm& vm) {
					(*_m_default_external)(vm, *const_cast<DaedalusSymbol*>(sym));
				};
			} else {
				throw DaedalusVmException {"invoke_function: no external registered for " + sym->name()};
			}
		} else if (auto it = _m_function_overrides.find(sym->address()); it != _m_function_overrides.end()) {
			StackGuard guard {this, sym->rtype()};
			it->second(*this);
			guard.inhibit();
			return;
		} else {
			unsafe_call(sym);
			return;
		}

		push_call(sym);
		try {
			StackGuard guard {this, sym->rtype()};
			callback(*this);
			guard.inhibit();
		} catch (...) {
			pop_call();
			throw;
		}
		pop_call();
	}
]==])

g3ds_patch_zenkit_file("src/DaedalusVm.cc"
    "_m_function_fallback_overrides.find(instr.address)"
    [==[				// Check if the function is overridden and if it is, call the resulting external.
				sym = find_symbol_by_address(instr.address);
				if (auto cb = _m_function_overrides.find(instr.address); cb != _m_function_overrides.end()) {
]==]
    [==[				// Check if the function is overridden and if it is, call the resulting external.
				sym = find_symbol_by_address(instr.address);
				// G3DS_VM_BYTECODE_FALLBACK: an override may hand control back to the bytecode.
				if (auto fb = _m_function_fallback_overrides.find(instr.address);
				    fb != _m_function_fallback_overrides.end() && sym != nullptr) {
					bool done = false;
					{
						StackGuard guard {this, sym->rtype()};
						done = fb->second(*this);
						guard.inhibit();
					}
					if (!done) unsafe_call(sym);
				} else if (auto cb = _m_function_overrides.find(instr.address); cb != _m_function_overrides.end()) {
]==])

g3ds_patch_zenkit_file("src/DaedalusVm.cc"
    "_m_stack[_m_stack_ptr + locals_size + (i - 1)]"
    [==[		// Move function arguments further back, since we're currently at the call instruction and the
		// arguments for the next call have already been pushed.
		_m_stack_ptr -= params.size();
		for (size_t i = 0; i < params.size(); ++i) {
			_m_stack[_m_stack_ptr + locals_size + i] = std::move(_m_stack[_m_stack_ptr + i]);
		}
]==]
    [==[		// Move function arguments further back, since we're currently at the call instruction and the
		// arguments for the next call have already been pushed.
		_m_stack_ptr -= params.size();
		// G3DS_VM_PARAMS_BACK_TO_FRONT: the ranges overlap when there are fewer
		// locals than parameters, so move from the last parameter backwards.
		for (size_t i = params.size(); i > 0; --i) {
			_m_stack[_m_stack_ptr + locals_size + (i - 1)] = std::move(_m_stack[_m_stack_ptr + (i - 1)]);
		}
]==])

g3ds_patch_zenkit_file("src/DaedalusVm.cc"
    "return inst == nullptr ? 0 : static_cast<std::int32_t>(inst->symbol_index());"
    [==[		if (std::holds_alternative<int32_t>(v.value)) {
			return std::get<int32_t>(v.value);
		}

		throw DaedalusVmException {"tried to pop_int but frame does not contain a int."};
]==]
    [==[		if (std::holds_alternative<int32_t>(v.value)) {
			return std::get<int32_t>(v.value);
		}

		// G3DS_VM_POP_INT_INSTANCE: the original engine pushes an instance as
		// the index of its symbol.
		if (std::holds_alternative<std::shared_ptr<DaedalusInstance>>(v.value)) {
			auto const& inst = std::get<std::shared_ptr<DaedalusInstance>>(v.value);
			return inst == nullptr ? 0 : static_cast<std::int32_t>(inst->symbol_index());
		}

		throw DaedalusVmException {"tried to pop_int but frame does not contain a int."};
]==])
