// Copyright © 2021-2023 GothicKit Contributors.
// SPDX-License-Identifier: MIT
#include "zenkit/DaedalusVm.hh"

#include "Internal.hh"

#include <utility>
#ifdef __3DS__
#include <Tempest/Log>
#include "og_diag.h"
#ifdef G3DS_OG_PROFILE
extern "C" double gOgExtMs = 0.0;
extern "C" uint32_t gOgExtCount = 0;
#endif
namespace {
struct BlCacheEntry {
	const void*     owner = nullptr;
	std::uint32_t   addr  = 0;
	zenkit::DaedalusSymbol* sym = nullptr;
};
constexpr std::uint32_t kBlCacheSize = 512;
BlCacheEntry gBlCache[kBlCacheSize];
struct ExtCacheEntry {
	const void*                             owner = nullptr;
	zenkit::DaedalusSymbol*                 sym   = nullptr;
	std::function<void(zenkit::DaedalusVm&)>* fn   = nullptr;
#ifdef G3DS_OG_PROFILE
	double                                  ms    = 0.0;
	std::uint32_t                           count = 0;
#endif
};
ExtCacheEntry gExtCache[kBlCacheSize];
}
#ifdef G3DS_OG_PROFILE
extern "C" void ogExtProfDumpReset() {
	if (gOgExtCount == 0 && gOgExtMs <= 0.0) return;
	PortEngine::ogDiag("runtime.ext tick count=%u ms=%.1f",
	                   unsigned(gOgExtCount), gOgExtMs);
	for (int rank = 0; rank < 8; ++rank) {
		int best = -1;
		for (int i = 0; i < int(kBlCacheSize); ++i) {
			if (gExtCache[i].sym == nullptr || gExtCache[i].ms <= 0.0) continue;
			if (best < 0 || gExtCache[i].ms > gExtCache[best].ms) best = i;
		}
		if (best < 0) break;
		char name[32];
		const auto sv = gExtCache[best].sym->name();
		const size_t n = sv.size() < sizeof(name) - 1 ? sv.size() : sizeof(name) - 1;
		for (size_t i = 0; i < n; ++i) name[i] = sv.data()[i];
		name[n] = 0;
		PortEngine::ogDiag("runtime.exttop %d ms=%.1f n=%u %s",
		                   rank, gExtCache[best].ms, unsigned(gExtCache[best].count), name);
		gExtCache[best].ms = 0.0;
		gExtCache[best].count = 0;
	}
	for (int i = 0; i < int(kBlCacheSize); ++i) {
		gExtCache[i].ms = 0.0;
		gExtCache[i].count = 0;
	}
	gOgExtMs = 0.0;
	gOgExtCount = 0;
}
#endif
#endif

namespace zenkit {
	/// \brief A helper class for preventing stack corruption.
	///
	/// This class can be used to guard against stack corruption when a value is expected to be
	/// pushed onto the stack but the push does not happen for some reason. Unless #inhibit is called,
	/// when an instance of this class is destructed, a default value of the given datatype is pushed
	/// into the stack.
	///
	/// \code
	/// // construct the stack guard
	/// stack_guard guard {this, DaedalusDataType::int_};
	///
	/// // ... do something that might fail to push an int to the stack ...
	///
	/// // make sure to inhibit the guard if pushing the value succeeded
	/// guard.inhibit();
	/// \endcode
	struct StackGuard {
		/// \brief Creates a new stack guard.
		/// \param machine The VM this instance is guarding.
		/// \param type The type of value to push if the guard is triggered.
		StackGuard(DaedalusVm* machine, DaedalusDataType type) : _m_type(type), _m_machine(machine) {}

		/// \brief Triggers this guard.
		///
		/// Unless #inhibit was called, this destructor will push a value of the datatype passed in the
		/// constructor onto the stack of the VM passed in the constructor.
		~StackGuard() {
			if (_m_inhibited) return;

			StackGuard::fix(_m_machine, _m_type);
		}

		/// \brief Inhibits this guard.
		///
		/// Calling this function will cause the guard to disengage and thus not push a
		/// value onto the stack.
		void inhibit() {
			_m_inhibited = true;
		}

		static void fix(DaedalusVm* vm, DaedalusDataType type) {
			switch (type) {
			case DaedalusDataType::FLOAT:
				vm->push_float(0);
				break;
			case DaedalusDataType::INT:
			case DaedalusDataType::FUNCTION:
				vm->push_int(0);
				break;
			case DaedalusDataType::STRING:
				vm->push_string("");
				break;
			case DaedalusDataType::INSTANCE:
				vm->push_instance(nullptr);
				break;
			case DaedalusDataType::VOID:
			case DaedalusDataType::CLASS:
			case DaedalusDataType::PROTOTYPE:
				break;
			}
		}

	private:
		DaedalusDataType _m_type;
		DaedalusVm* _m_machine;
		bool _m_inhibited {false};
	};

	DaedalusVm::DaedalusVm(DaedalusScript&& scr, std::uint8_t flags) : DaedalusScript(std::move(scr)), _m_flags(flags) {
#ifdef __3DS__
		for (auto& e : gBlCache) e.owner = nullptr;
		for (auto& e : gExtCache) e.owner = nullptr;
#endif
		_m_temporary_strings = add_temporary_strings_symbol();
		_m_temporary_strings_free.reserve(128);
		_m_temporary_strings_free.push_back(0);

		_m_self_sym = find_symbol_by_name("SELF");
		_m_other_sym = find_symbol_by_name("OTHER");
		_m_victim_sym = find_symbol_by_name("VICTIM");
		_m_hero_sym = find_symbol_by_name("HERO");
		_m_item_sym = find_symbol_by_name("ITEM");
	}

	std::shared_ptr<DaedalusInstance> DaedalusVm::init_opaque_instance(DaedalusSymbol* sym) {
		auto cls = sym;
		while (cls != nullptr && cls->type() != DaedalusDataType::CLASS) {
			cls = find_symbol_by_index(cls->parent());
		}
		if (cls == nullptr) {
			// We're probably trying to initialize $INSTANCE_HELP which is not permitted
			throw DaedalusVmException {"Cannot init " + sym->name() +
			                           ": parent class not found (did you try to initialize $INSTANCE_HELP?)"};
		}

		// create the instance
		auto inst = std::make_shared<DaedalusOpaqueInstance>(*cls, find_class_members(*cls));
		init_instance(inst, sym);
		return inst;
	}

	void DaedalusVm::unsafe_call(DaedalusSymbol const* sym) {
		push_call(sym);
		jump(sym->address());

		// execute until an op_return is reached
		while (exec())
			;
		pop_call();
	}

	void DaedalusVm::unsafe_jump(uint32_t address) {
		this->jump(address);
	}

	std::shared_ptr<DaedalusInstance> DaedalusVm::unsafe_get_gi() {
		return _m_instance;
	}

	void DaedalusVm::unsafe_set_gi(std::shared_ptr<DaedalusInstance> i) {
		_m_instance = std::move(i);
	}

	bool DaedalusVm::exec() {
		auto instr = instruction_at(_m_pc);

		try {
			std::int32_t a, b;
			DaedalusSymbol* sym;

			switch (instr.op) {
			case DaedalusOpcode::ADD:
				push_int(pop_int() + pop_int());
				break;
			case DaedalusOpcode::SUB:
				a = pop_int();
				b = pop_int();
				push_int(a - b);
				break;
			case DaedalusOpcode::MUL:
				push_int(pop_int() * pop_int());
				break;
			case DaedalusOpcode::DIV:
				a = pop_int();
				b = pop_int();

				if (b == 0) throw DaedalusVmException {"vm: division by zero"};

				push_int(a / b);
				break;
			case DaedalusOpcode::MOD:
				a = pop_int();
				b = pop_int();

				if (b == 0) throw DaedalusVmException {"vm: division by zero"};

				push_int(a % b);
				break;
			case DaedalusOpcode::OR:
				push_int(pop_int() | pop_int());
				break;
			case DaedalusOpcode::ANDB:
				push_int(pop_int() & pop_int());
				break;
			case DaedalusOpcode::LT:
				a = pop_int();
				b = pop_int();
				push_int(a < b);
				break;
			case DaedalusOpcode::GT:
				a = pop_int();
				b = pop_int();
				push_int(a > b);
				break;
			case DaedalusOpcode::LSL:
				a = pop_int();
				b = pop_int();
				push_int(a << b);
				break;
			case DaedalusOpcode::LSR:
				a = pop_int();
				b = pop_int();
				push_int(a >> b);
				break;
			case DaedalusOpcode::LTE:
				a = pop_int();
				b = pop_int();
				push_int(a <= b);
				break;
			case DaedalusOpcode::EQ:
				push_int(pop_int() == pop_int());
				break;
			case DaedalusOpcode::NEQ:
				push_int(pop_int() != pop_int());
				break;
			case DaedalusOpcode::GTE:
				a = pop_int();
				b = pop_int();
				push_int(a >= b);
				break;
			case DaedalusOpcode::PLUS:
				push_int(+pop_int());
				break;
			case DaedalusOpcode::NEGATE:
				push_int(-pop_int());
				break;
			case DaedalusOpcode::NOT:
				push_int(!pop_int());
				break;
			case DaedalusOpcode::CMPL:
				push_int(~pop_int());
				break;
			case DaedalusOpcode::ORR:
				a = pop_int();
				b = pop_int();
				push_int(a || b);
				break;
			case DaedalusOpcode::AND:
				a = pop_int();
				b = pop_int();
				push_int(a && b);
				break;
			case DaedalusOpcode::NOP:
				// Do nothing
				break;
			case DaedalusOpcode::RSR:
				return false;
			case DaedalusOpcode::BL: {
				// Check if the function is overridden and if it is, call the resulting external.
				const std::uint32_t bidx = (instr.address >> 1) & (kBlCacheSize - 1);
				if (gBlCache[bidx].owner == this && gBlCache[bidx].addr == instr.address) {
					sym = gBlCache[bidx].sym;
				} else {
					sym = find_symbol_by_address(instr.address);
					gBlCache[bidx] = {this, instr.address, sym};
				}
				if (!_m_function_overrides.empty()) {
					if (auto cb = _m_function_overrides.find(instr.address); cb != _m_function_overrides.end()) {
						// Guard against exceptions during external invocation.
						StackGuard guard {this, sym->rtype()};
						// Call maybe naked.
						cb->second(*this);
						// The stack is left intact.
						guard.inhibit();
						break;
					}
				}
				{
					if (sym == nullptr) {
						throw DaedalusVmException {"bl: no symbol found for address " + std::to_string(instr.address)};
					}

					unsafe_call(sym);
				}

				break;
			}
			case DaedalusOpcode::BE: {
				const auto& syms = symbols();
				sym = instr.symbol < syms.size() ? const_cast<DaedalusSymbol*>(&syms[instr.symbol]) : nullptr;
				if (sym == nullptr) {
					throw DaedalusVmException {"be: no external found for index"};
				}

				// Guard against exceptions during external invocation.
				StackGuard guard {this, sym->rtype()};

				const std::uint32_t eidx = (reinterpret_cast<std::uintptr_t>(sym) >> 3) & (kBlCacheSize - 1);
				std::function<void(DaedalusVm&)>* fn = nullptr;
				if (gExtCache[eidx].owner == this && gExtCache[eidx].sym == sym) {
					fn = gExtCache[eidx].fn;
				} else {
					auto cb = _m_externals.find(sym);
					if (cb != _m_externals.end()) {
						fn = &cb->second;
						gExtCache[eidx] = {this, sym, fn};
					}
				}
				if (fn == nullptr) {
					if (_m_default_external.has_value()) {
						(*_m_default_external)(*this, *sym);
						guard.inhibit();
						break;
					}

					throw DaedalusVmException {"be: no external registered for " + sym->name()};
				}

				push_call(sym);
#if defined(__3DS__) && defined(G3DS_OG_PROFILE)
				const double extT0 = g3::sys::timeMs();
#endif
				(*fn)(*this);
#if defined(__3DS__) && defined(G3DS_OG_PROFILE)
				{
					const double dtExt = g3::sys::timeMs() - extT0;
					gOgExtMs += dtExt;
					++gOgExtCount;
					if (gExtCache[eidx].owner == this && gExtCache[eidx].sym == sym) {
						gExtCache[eidx].ms += dtExt;
						++gExtCache[eidx].count;
					}
				}
#endif
				pop_call();

				// The stack is left intact.
				guard.inhibit();
				break;
			}
			case DaedalusOpcode::PUSHI:
				push_int(instr.immediate);
				break;
			case DaedalusOpcode::PUSHVI:
			case DaedalusOpcode::PUSHV: {
				const auto& syms = symbols();
				sym = instr.symbol < syms.size() ? const_cast<DaedalusSymbol*>(&syms[instr.symbol]) : nullptr;
				if (sym == nullptr) {
					throw DaedalusVmException {"pushv: no symbol found for index"};
				}
				if (sym->has_access_trap() && _m_access_trap) {
					_m_access_trap(*sym);
				} else {
					push_reference(sym, 0);
				}
				break;
			}
			case DaedalusOpcode::MOVI:
			case DaedalusOpcode::MOVVF: {
				auto [ref, idx, context] = pop_reference();
				auto value = pop_int();

				this->set_int(context, ref, idx, value);
				break;
			}
			case DaedalusOpcode::MOVF: {
				auto [ref, idx, context] = pop_reference();
				auto value = pop_float();

				this->set_float(context, ref, idx, value);
				break;
			}
			case DaedalusOpcode::MOVS: {
				auto [target, target_idx, context] = pop_reference();
				auto source = pop_string();

				this->set_string(context, target, target_idx, source);
				break;
			}
			case DaedalusOpcode::MOVSS:
				throw DaedalusVmException {"not implemented: movss"};
			case DaedalusOpcode::ADDMOVI: {
				auto [ref, idx, context] = pop_reference();
				auto value = pop_int();

				if (ref->is_const() && !(_m_flags & DaedalusVmExecutionFlag::IGNORE_CONST_SPECIFIER)) {
					throw DaedalusIllegalConstAccess(ref);
				}

				if (!ref->is_member() || context != nullptr ||
				    !(_m_flags & DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS)) {
					auto result = ref->get_int(idx, context.get()) + value;
					ref->set_int(result, idx, context.get());
				} else if (ref->is_member()) {
					ZKLOGE("DaedalusVm", "Accessing member \"%s\" without an instance set", ref->name().c_str());
				}

				break;
			}
			case DaedalusOpcode::SUBMOVI: {
				auto [ref, idx, context] = pop_reference();
				auto value = pop_int();

				if (ref->is_const() && !(_m_flags & DaedalusVmExecutionFlag::IGNORE_CONST_SPECIFIER)) {
					throw DaedalusIllegalConstAccess(ref);
				}

				if (!ref->is_member() || context != nullptr ||
				    !(_m_flags & DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS)) {
					auto result = ref->get_int(idx, context.get()) - value;
					ref->set_int(result, idx, context.get());
				} else if (ref->is_member()) {
					ZKLOGE("DaedalusVm", "Accessing member \"%s\" without an instance set", ref->name().c_str());
				}
				break;
			}
			case DaedalusOpcode::MULMOVI: {
				auto [ref, idx, context] = pop_reference();
				auto value = pop_int();

				if (ref->is_const() && !(_m_flags & DaedalusVmExecutionFlag::IGNORE_CONST_SPECIFIER)) {
					throw DaedalusIllegalConstAccess(ref);
				}

				if (!ref->is_member() || context != nullptr ||
				    !(_m_flags & DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS)) {
					auto result = ref->get_int(idx, context.get()) * value;
					ref->set_int(result, idx, context.get());
				} else if (ref->is_member()) {
					ZKLOGE("DaedalusVm", "Accessing member \"%s\" without an instance set", ref->name().c_str());
				}

				break;
			}
			case DaedalusOpcode::DIVMOVI: {
				auto [ref, idx, context] = pop_reference();
				auto value = pop_int();

				if (value == 0) {
					throw DaedalusVmException {"vm: division by zero"};
				}

				if (ref->is_const() && !(_m_flags & DaedalusVmExecutionFlag::IGNORE_CONST_SPECIFIER)) {
					throw DaedalusIllegalConstAccess(ref);
				}

				if (!ref->is_member() || context != nullptr ||
				    !(_m_flags & DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS)) {
					auto result = ref->get_int(idx, context.get()) / value;
					ref->set_int(result, idx, context.get());
				} else if (ref->is_member()) {
					ZKLOGE("DaedalusVm", "Accessing member \"%s\" without an instance set", ref->name().c_str());
				}

				break;
			}
			case DaedalusOpcode::MOVVI: {
				auto [target, target_idx, _] = pop_reference();
				target->set_instance(pop_instance());
				break;
			}
			case DaedalusOpcode::B:
				jump(instr.address);
				return true;
			case DaedalusOpcode::BZ:
				if (pop_int() == 0) {
					jump(instr.address);
					return true;
				}
				break;
			case DaedalusOpcode::GMOVI: {
				const auto& syms = symbols();
				sym = instr.symbol < syms.size() ? const_cast<DaedalusSymbol*>(&syms[instr.symbol]) : nullptr;
				if (sym == nullptr) {
					throw DaedalusVmException {"gmovi: no symbol found for index"};
				}
				_m_instance = sym->get_instance();
				break;
			}
			case DaedalusOpcode::PUSHVV: {
				const auto& syms = symbols();
				sym = instr.symbol < syms.size() ? const_cast<DaedalusSymbol*>(&syms[instr.symbol]) : nullptr;
				if (sym == nullptr) {
					throw DaedalusVmException {"pushvv: no symbol found for index"};
				}

				push_reference(sym, instr.index);
				break;
			}
			}

			_m_pc += instr.size;
		} catch (DaedalusScriptError& err) {
			uint32_t prev_pc = _m_pc;

			if (_m_exception_handler) {
				auto strategy = (*_m_exception_handler)(*this, err, instr);

				if (strategy == DaedalusVmExceptionStrategy::FAIL) {
					ZKLOGE("DaedalusVm", "+++ Error while executing script: %s +++", err.what());
					print_stack_trace();
					throw;
				}

				if (strategy == DaedalusVmExceptionStrategy::RETURN) {
					return false;
				}
			} else {
				ZKLOGE("DaedalusVm", "+++ Error while executing script: %s +++", err.what());
				print_stack_trace();
				throw;
			}

			if (_m_pc == prev_pc) {
				_m_pc += instr.size;
			}
		}

		return true;
	}

	void DaedalusVm::push_call(DaedalusSymbol const* sym) {
		if (sym->has_local_variables_enabled()) {
			push_local_variables(sym);
		}
		auto var_count = sym->count();
		_m_call_stack.push_back({sym, _m_pc, _m_stack_ptr - static_cast<uint32_t>(var_count), _m_instance.get()});
	}

	void DaedalusVm::pop_call() {
		auto const& call = _m_call_stack.back();

		// First, try to fix up the stack.
		if (!call.function->has_return()) {
			// No special logic needed, there are supposed to be no more stack frames for
			// this function, so just reset the stack for the caller.
			_m_stack_ptr = call.stack_ptr;
		} else {
			auto remaining_locals = _m_stack_ptr - call.stack_ptr;
			if (remaining_locals == 0) {
				// The function is supposed to have a return value, but it does not seem to have one.
				// To fix this, we just insert a default value (either 0, "" or NULL).
				StackGuard::fix(this, call.function->rtype());
			} else if (remaining_locals > 1) {
				// Now we have too many items left on the stack. Remove all of them, except the topmost one,
				// since that one is supposed to be the return value of the function.
				DaedalusStackFrame frame = _m_stack[--_m_stack_ptr];
				_m_stack_ptr = call.stack_ptr;
				_m_stack[_m_stack_ptr++] = std::move(frame);
			}
			// else {
			//     We have exactly one value to be returned (as indicated by the symbol's return type).
			//     That means, that the compiler did not mess up the stack management, so we can just
			//     return that value.
			// }
		}

		if (call.function->has_local_variables_enabled()) {
			pop_local_variables(call.function);
		}

		// Second, reset PC and context, then remove the call stack frame
		_m_pc = call.program_counter;
		if (_m_instance.get() != call.context) {
			_m_instance = std::shared_ptr<DaedalusInstance>(std::shared_ptr<DaedalusInstance>(), call.context);
		}
		_m_call_stack.pop_back();
	}

	void DaedalusVm::push_local_variables(DaedalusSymbol const* sym) {
		bool has_recursion = false;
		for (auto& i : _m_call_stack) {
			if (i.function == sym) {
				has_recursion = true;
				break;
			}
		}

		if (!has_recursion) {
			return;
		}

		auto params = this->find_parameters_for_function(sym);
		auto locals = this->find_locals_for_function(sym);

		// estimate stack storage for local copy of variables
		std::uint32_t locals_size = 0;
		for (auto& l : locals) {
			switch (l.type()) {
			case DaedalusDataType::VOID:
				break;
			case DaedalusDataType::FLOAT:
			case DaedalusDataType::FUNCTION:
			case DaedalusDataType::INT:
			case DaedalusDataType::STRING:
				locals_size += l.count();
				break;
			case DaedalusDataType::INSTANCE:
				locals_size += 1;
				break;
			case DaedalusDataType::CLASS:
			case DaedalusDataType::PROTOTYPE:
				break;
			}
		}

		if (_m_stack_ptr + locals_size > stack_size) {
			throw DaedalusVmException {"stack overflow"};
		}

		if (_m_stack_ptr < params.size()) {
			throw DaedalusVmException {"stack underoverflow"};
		}

		// Move function arguments further back, since we're currently at the call instruction and the
		// arguments for the next call have already been pushed.
		_m_stack_ptr -= params.size();
		for (size_t i = 0; i < params.size(); ++i) {
			_m_stack[_m_stack_ptr + locals_size + i] = std::move(_m_stack[_m_stack_ptr + i]);
		}

		for (auto& l : locals) {
			switch (l.type()) {
			case DaedalusDataType::VOID:
				break;
			case DaedalusDataType::FLOAT:
				for (std::uint32_t i = 0; i < l.count(); ++i) {
					push_float(l.get_float(i));
				}
				break;
			case DaedalusDataType::FUNCTION:
			case DaedalusDataType::INT:
				for (std::uint32_t i = 0; i < l.count(); ++i) {
					push_int(l.get_int(i));
				}
				break;
			case DaedalusDataType::STRING:
				for (std::uint32_t i = 0; i < l.count(); ++i) {
					push_string(l.get_string(i));
				}
				break;
			case DaedalusDataType::INSTANCE:
				push_instance(l.get_instance());
				break;
			case DaedalusDataType::CLASS:
			case DaedalusDataType::PROTOTYPE:
				ZKLOGW("DaedalusVm", "Attempted to save class or prototype in stack frame");
				break;
			}
		}

		_m_stack_ptr += params.size();
	}

	void DaedalusVm::pop_local_variables(DaedalusSymbol const* sym) {
		int has_recursion = 0;
		for (auto& i : _m_call_stack) {
			if (i.function == sym) {
				++has_recursion;
			}
		}

		if (has_recursion <= 1) {
			return;
		}

		DaedalusStackFrame ret;
		if (sym->has_return()) {
			ret = std::move(_m_stack[--_m_stack_ptr]);
		}

		auto locals = this->find_locals_for_function(sym);
		for (size_t i = locals.size(); i > 0;) {
			--i;
			auto& l = locals[i];
			switch (l.type()) {
			case DaedalusDataType::VOID:
				break;
			case DaedalusDataType::FLOAT:
				for (std::uint32_t r = l.count(); r > 0;) {
					--r;
					l.set_float(pop_float(), r);
				}
				break;
			case DaedalusDataType::FUNCTION:
			case DaedalusDataType::INT:
				for (std::uint32_t r = l.count(); r > 0;) {
					--r;
					l.set_int(pop_int(), r);
				}
				break;
			case DaedalusDataType::STRING:
				for (std::uint32_t r = l.count(); r > 0;) {
					--r;
					l.set_string(pop_string(), r);
				}
				break;
			case DaedalusDataType::INSTANCE:
				l.set_instance(pop_instance());
				break;
			case DaedalusDataType::CLASS:
			case DaedalusDataType::PROTOTYPE:
				ZKLOGW("DaedalusVm", "Attempted to restore class or prototype in stack frame");
				break;
			}
		}

		if (sym->has_return()) {
			_m_stack[_m_stack_ptr++] = std::move(ret);
		}
	}

	void DaedalusVm::push_int(std::int32_t value) {
		if (_m_stack_ptr == stack_size) {
			throw DaedalusVmException {"stack overflow"};
		}
		auto& f = _m_stack[_m_stack_ptr++];
		f.context = nullptr;
		f.sym     = nullptr;
		f.kind    = DaedalusStackFrame::K_Int;
		f.ival    = value;
	}

	void DaedalusVm::push_reference(DaedalusSymbol* value, std::uint8_t index) {
		if (_m_stack_ptr == stack_size) {
			throw DaedalusVmException {"stack overflow"};
		}
		auto& f = _m_stack[_m_stack_ptr++];
		f.context = _m_instance.get();
		f.sym     = value;
		f.index   = index;
		f.kind    = DaedalusStackFrame::K_Ref;
	}

	void DaedalusVm::push_string(std::string_view value) {
		// We need to push strings without an explicitly attached variable to a
		// virtual string container variable.
		auto index = this->get_free_string();

		_m_temporary_strings->set_string(value, index);
		push_reference(_m_temporary_strings, index);
	}

	void DaedalusVm::push_concat_strings(std::string_view a, std::string_view b) {
		_m_stringScratch.clear();
		_m_stringScratch.append(a);
		_m_stringScratch.append(b);
		push_string(_m_stringScratch);
	}

	void DaedalusVm::push_int_string(std::int32_t value) {
		char buf[16];
		int  n = 0;
		std::uint32_t u = 0;
		if (value < 0) {
			u = static_cast<std::uint32_t>(-(static_cast<std::int64_t>(value)));
			} else {
			u = static_cast<std::uint32_t>(value);
			}
		do {
			buf[n++] = static_cast<char>('0' + u % 10u);
			u /= 10u;
			} while (u != 0u);
		if (value < 0)
			buf[n++] = '-';
		for (int i = 0; i < n / 2; ++i) {
			const char t = buf[i];
			buf[i] = buf[n - 1 - i];
			buf[n - 1 - i] = t;
			}
		push_string(std::string_view(buf, static_cast<size_t>(n)));
	}

	void DaedalusVm::push_float(float value) {
		if (_m_stack_ptr == stack_size) {
			throw DaedalusVmException {"stack overflow"};
		}
		auto& f = _m_stack[_m_stack_ptr++];
		f.context = nullptr;
		f.sym     = nullptr;
		f.kind    = DaedalusStackFrame::K_Float;
		f.fval    = value;
	}

	void DaedalusVm::push_instance(std::shared_ptr<DaedalusInstance> value) {
		if (_m_stack_ptr == stack_size) {
			throw DaedalusVmException {"stack overflow"};
		}
		auto& f = _m_stack[_m_stack_ptr++];
		f.context = nullptr;
		f.sym     = nullptr;
		f.kind    = DaedalusStackFrame::K_Inst;
		f.inst    = std::move(value);
	}

	std::int32_t DaedalusVm::pop_int() {
		if (_m_stack_ptr == 0) {
			return 0;
		}

		auto& v = _m_stack[--_m_stack_ptr];

		if (v.kind == DaedalusStackFrame::K_Ref) {
			auto* sym = v.sym;
			if (sym->is_member() && v.context == nullptr) {
				if (!(_m_flags & DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS)) {
					throw DaedalusNoContextError {sym};
				}
				ZKLOGE("DaedalusVm", "Accessing member \"%s\" without an instance set", sym->name().c_str());
				return 0;
			}
			return sym->get_int(v.index, v.context);
		}

		if (v.kind == DaedalusStackFrame::K_Int) {
			return v.ival;
		}

		throw DaedalusVmException {"tried to pop_int but frame does not contain a int."};
	}

	float DaedalusVm::pop_float() {
		if (_m_stack_ptr == 0) {
			return 0.0f;
		}

		auto& v = _m_stack[--_m_stack_ptr];

		if (v.kind == DaedalusStackFrame::K_Ref) {
			auto* sym = v.sym;
			if (sym->is_member() && v.context == nullptr) {
				if (!(_m_flags & DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS)) {
					throw DaedalusNoContextError {sym};
				}
				ZKLOGE("DaedalusVm", "Accessing member \"%s\" without an instance set", sym->name().c_str());
				return 0.0f;
			}
			return sym->get_float(v.index, v.context);
		}

		if (v.kind == DaedalusStackFrame::K_Float) {
			return v.fval;
		}

		if (v.kind == DaedalusStackFrame::K_Int) {
			auto k = v.ival;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstrict-aliasing"
			return *reinterpret_cast<float*>(&k);
#pragma GCC diagnostic pop
		}

		throw DaedalusVmException {"tried to pop_float but frame does not contain a float."};
	}

	std::tuple<DaedalusSymbol*, std::uint8_t, std::shared_ptr<DaedalusInstance>> DaedalusVm::pop_reference() {
		if (_m_stack_ptr == 0) {
			throw DaedalusVmException {"popping reference from empty stack"};
		}

		auto& v = _m_stack[--_m_stack_ptr];

		if (v.kind != DaedalusStackFrame::K_Ref) {
			throw DaedalusVmException {"tried to pop_reference but frame does not contain a reference."};
		}

		auto sym = v.sym;
		if (sym == _m_temporary_strings) {
			// For virtual strings, we'll mark this string as free when it's popped.
			// This is likely unreliable but until it causes issues, it'll stay as-is.
			this->mark_free_string(v.index);
		}

		std::shared_ptr<DaedalusInstance> context(std::shared_ptr<DaedalusInstance>(), v.context);
		return {sym, v.index, std::move(context)};
	}

	bool DaedalusVm::top_is_reference() const {
		if (_m_stack_ptr == 0) {
			throw DaedalusVmException {"popping from empty stack"};
		}

		return _m_stack[_m_stack_ptr - 1].kind == DaedalusStackFrame::K_Ref;
	}

	std::shared_ptr<DaedalusInstance> DaedalusVm::pop_instance() {
		if (_m_stack_ptr == 0) {
			throw DaedalusVmException {"popping instance from empty stack"};
		}

		auto& v = _m_stack[--_m_stack_ptr];

		if (v.kind == DaedalusStackFrame::K_Ref) {
			return v.sym->get_instance();
		}

		if (v.kind == DaedalusStackFrame::K_Inst) {
			return std::move(v.inst);
		}

		throw DaedalusVmException {"tried to pop_instance but frame does not contain am instance."};
	}

	std::shared_ptr<DaedalusInstance> DaedalusVm::pop_instance_for_external() {
		if (_m_stack_ptr == 0) {
			throw DaedalusVmException {"popping instance from empty stack"};
		}
		auto& v = _m_stack[--_m_stack_ptr];
		if (v.kind == DaedalusStackFrame::K_Ref) {
			auto* obj = v.sym->get_instance().get();
			return std::shared_ptr<DaedalusInstance>(std::shared_ptr<DaedalusInstance>(), obj);
		}
		if (v.kind == DaedalusStackFrame::K_Inst) {
			return std::move(v.inst);
		}
		throw DaedalusVmException {"tried to pop_instance but frame does not contain am instance."};
	}

	std::string const& DaedalusVm::pop_string() {
		static std::string empty {};
		if (_m_stack_ptr == 0) {
			throw DaedalusVmException {"popping reference from empty stack"};
		}
		auto& v = _m_stack[--_m_stack_ptr];
		if (v.kind != DaedalusStackFrame::K_Ref) {
			throw DaedalusVmException {"tried to pop_reference but frame does not contain a reference."};
		}

		auto* s = v.sym;
		if (s == _m_temporary_strings) {
			const std::string& str = s->get_string(v.index, nullptr);
			this->mark_free_string(v.index);
			return str;
		}

		// compatibility: sometimes the context might be zero, but we can't fail so when
		//                the compatibility flag is set, we just return 0
		if (s->is_member() && v.context == nullptr) {
			if (!(_m_flags & DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS)) {
				throw DaedalusNoContextError {s};
			}

			ZKLOGE("DaedalusVm", "Accessing member \"%s\" without an instance set", s->name().c_str());
			return empty;
		}

		return s->get_string(v.index, v.context);
	}

#ifdef __3DS__
	std::string_view DaedalusVm::pop_string_view_fast() {
		if (_m_stack_ptr == 0) {
			throw DaedalusVmException {"popping reference from empty stack"};
		}
		auto& v = _m_stack[--_m_stack_ptr];
		if (v.kind != DaedalusStackFrame::K_Ref) {
			throw DaedalusVmException {"tried to pop_reference but frame does not contain a reference."};
		}

		auto* s = v.sym;
		if (s == _m_temporary_strings) {
			const std::string& str = s->get_string(v.index, nullptr);
			this->mark_free_string(v.index);
			return str;
		}

		if (s->is_member() && v.context == nullptr) {
			if (!(_m_flags & DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS)) {
				throw DaedalusNoContextError {s};
			}
			ZKLOGE("DaedalusVm", "Accessing member \"%s\" without an instance set", s->name().c_str());
			return {};
		}

		return s->get_string(v.index, v.context);
	}

	void DaedalusVm::register_external_raw(std::string_view name, void (*callback)(DaedalusVm&)) {
		auto* sym = find_symbol_by_name(name);
		if (sym == nullptr) return;
		_m_externals[sym] = callback;
	}
#endif

	void DaedalusVm::jump(std::uint32_t address) {
		if (address >= size()) {
			throw DaedalusVmException {"Cannot jump to " + std::to_string(address) + ": illegal address"};
		}

		_m_pc = address;
	}

	void DaedalusVm::register_default_external(std::function<void(std::string_view)> const& callback) {
		this->register_default_external([callback](DaedalusSymbol const& sym) { callback(sym.name()); });
	}

	void DaedalusVm::register_default_external(std::function<void(DaedalusSymbol const&)> const& callback) {
		_m_default_external = [this, callback](DaedalusVm& v, DaedalusSymbol const& sym) {
			// pop all parameters from the stack
			auto params = find_parameters_for_function(&sym);
			for (int i = static_cast<int>(params.size()) - 1; i >= 0; --i) {
				auto& par = params[static_cast<unsigned>(i)];
				if (par.type() == DaedalusDataType::INT)
					(void) v.pop_int();
				else if (par.type() == DaedalusDataType::FLOAT)
					(void) v.pop_float();
				else if (par.type() == DaedalusDataType::INSTANCE || par.type() == DaedalusDataType::STRING)
					(void) v.pop_reference();
			}

			if (sym.has_return()) {
				if (sym.rtype() == DaedalusDataType::FLOAT)
					v.push_float(0.0f);
				else if (sym.rtype() == DaedalusDataType::INT)
					v.push_int(0);
				else if (sym.rtype() == DaedalusDataType::STRING)
					v.push_string("");
				else if (sym.rtype() == DaedalusDataType::INSTANCE)
					v.push_instance(nullptr);
			}

			callback(sym);
		};
	}

	void
	DaedalusVm::register_default_external_custom(std::function<void(DaedalusVm&, DaedalusSymbol&)> const& callback) {
		_m_default_external = callback;
	}

	void DaedalusVm::register_access_trap(std::function<void(DaedalusSymbol&)> const& callback) {
		_m_access_trap = callback;
	}

	void DaedalusVm::register_exception_handler(
	    std::function<DaedalusVmExceptionStrategy(DaedalusVm&,
	                                              DaedalusScriptError const&,
	                                              DaedalusInstruction const&)> const& callback) {
		_m_exception_handler = callback;
	}

	void DaedalusVm::print_stack_trace() const {
#ifdef __3DS__
		// ZenKit's default logger callback is not installed in this port, so
		// mirror the call stack into the port's log to make script errors
		// diagnosable in the field. The detailed stack/global dump below is
		// skipped on 3DS: it allocates per stack slot and is not useful in the
		// console log.
		Tempest::Log::e("runtime.stack: pc=", _m_pc, " frames=", static_cast<unsigned>(_m_call_stack.size()));
		{
			uint32_t shown = 0;
			uint32_t pc = _m_pc;
			for (auto it = _m_call_stack.rbegin(); it != _m_call_stack.rend() && shown < 32; ++it, ++shown) {
				const char* fn = (it->function != nullptr) ? it->function->name().c_str() : "?";
				Tempest::Log::e("runtime.stack: in ", fn, " at ", pc);
				pc = it->program_counter;
			}
		}
		return;
#endif

		auto last_pc = _m_pc;
		auto tmp_stack_ptr = _m_stack_ptr;

		std::stack callstack {_m_call_stack};

		ZKLOGE("DaedalusVm", "------- CALL STACK (MOST RECENT CALL FIRST) -------");

		while (!callstack.empty()) {
			auto v = callstack.top();
			ZKLOGE("DaedalusVm", "in %s at %x", v.function->name().c_str(), last_pc);

			last_pc = v.program_counter;
			callstack.pop();
		}

		ZKLOGE("DaedalusVm", "------- STACK (MOST RECENT PUSH FIRST) -------");

		while (tmp_stack_ptr > 0) {
			auto& v = _m_stack[--tmp_stack_ptr];

			if (v.kind == DaedalusStackFrame::K_Ref) {
				auto ref = v.sym;
				auto* ctx = v.context != nullptr ? v.context : _m_instance.get();
				std::string value;

				switch (ref->type()) {
				case DaedalusDataType::FLOAT:
					value = std::to_string(ref->get_float(v.index, ctx));
					break;
				case DaedalusDataType::INT:
					value = std::to_string(ref->get_int(v.index, ctx));
					break;
				case DaedalusDataType::STRING:
					value = "'" + ref->get_string(v.index, ctx) + "'";
					break;
				case DaedalusDataType::FUNCTION: {
					auto index = ref->get_int(v.index, ctx);
					auto sym = find_symbol_by_index(static_cast<uint32_t>(index));
					value = "&" + sym->name();
					break;
				}
				case DaedalusDataType::INSTANCE: {
					if (auto& inst = ref->get_instance(); inst != nullptr) {
						value = "<instance of '" + std::string(inst->_m_type->name()) + "'>";
					} else {
						value = "NULL";
					}
					break;
				}
				default:
					value = "<invalid stack frame>";
				}

				ZKLOGE("DaedalusVm",
				       "%u: [REFERENCE] %s[%hu] = %s",
				       tmp_stack_ptr,
				       ref->name().c_str(),
				       v.index,
				       value.c_str());
			} else if (v.kind == DaedalusStackFrame::K_Float) {
				ZKLOGE("DaedalusVm", "%d: [IMMEDIATE FLOAT] = %f", tmp_stack_ptr, v.fval);
			} else if (v.kind == DaedalusStackFrame::K_Int) {
				ZKLOGE("DaedalusVm", "%d: [IMMEDIATE INT] = %d", tmp_stack_ptr, v.ival);
			} else if (v.kind == DaedalusStackFrame::K_Inst) {
				if (v.inst == nullptr) {
					ZKLOGE("DaedalusVm", "%d: [IMMEDIATE INSTANCE] = NULL", tmp_stack_ptr);
				} else {
					ZKLOGE("DaedalusVm",
					       "%d: [IMMEDIATE INSTANCE] = <instance of '%s'>",
					       tmp_stack_ptr,
					       v.inst->_m_type->name());
				}
			}
		}

		ZKLOGE("DaedalusVm", "------- GLOBAL VARIABLES -------");

		DaedalusSymbol* symbols[] = {
		    _m_hero_sym,
		    _m_self_sym,
		    _m_other_sym,
		    _m_victim_sym,
		    _m_item_sym,
		};

		for (auto* sym : symbols) {
			if (sym == nullptr) continue;

			auto instance = sym->get_instance();
			if (instance != nullptr && instance->symbol_index() != static_cast<uint32_t>(-1)) {
				DaedalusSymbol const* instance_symbol = find_symbol_by_instance(instance);
				ZKLOGE("DaedalusVm",
				       "%s = %s (%u)",
				       sym->name().c_str(),
				       instance_symbol->name().c_str(),
				       instance->symbol_index());
			} else if (instance == nullptr) {
				ZKLOGE("DaedalusVm", "%s = NULL", sym->name().c_str());
			} else {
				ZKLOGE("DaedalusVm", "%s = <TRANSIENT>", sym->name().c_str());
			}
		}

		if (_m_instance != nullptr && _m_instance->symbol_index() != static_cast<uint32_t>(-1)) {
			auto instance_symbol = find_symbol_by_instance(_m_instance);
			ZKLOGE("DaedalusVm", "<__THIS__> = %s (%u)", instance_symbol->name().c_str(), _m_instance->symbol_index());
		} else if (_m_instance == nullptr) {
			ZKLOGE("DaedalusVm", "<__THIS__> = NULL");
		} else {
			ZKLOGE("DaedalusVm", "<__THIS__> = <TRANSIENT>");
		}
	}

	DaedalusIllegalExternalDefinition::DaedalusIllegalExternalDefinition(DaedalusSymbol const* s, std::string&& msg)
	    : DaedalusScriptError(std::move(msg)), sym(s) {}

	DaedalusIllegalExternalReturnType::DaedalusIllegalExternalReturnType(DaedalusSymbol const* s,
	                                                                     std::string&& provided)
	    : DaedalusIllegalExternalDefinition(
	          s,
	          "external " + s->name() + " has illegal return type '" + provided + "', expected '" +
	              DAEDALUS_DATA_TYPE_NAMES[static_cast<std::uint32_t>(s->rtype())] + "'") {}

	DaedalusIllegalExternalParameter::DaedalusIllegalExternalParameter(DaedalusSymbol const* s,
	                                                                   std::string&& provided,
	                                                                   std::uint8_t i)
	    : DaedalusIllegalExternalDefinition(s,
	                                        "external " + s->name() + " has illegal parameter type '" + provided +
	                                            "' (no. " + std::to_string(i) + "), expected '" +
	                                            DAEDALUS_DATA_TYPE_NAMES[static_cast<std::uint32_t>(s->type())] + "'") {
	}

	DaedalusVmExceptionStrategy
	lenient_vm_exception_handler(DaedalusVm& v, DaedalusScriptError const& exc, DaedalusInstruction const& instr) {
		ZKLOGE("DaedalusVm", "Internal Exception: %s", exc.what());

		switch (instr.op) {
		case DaedalusOpcode::ADD:
		case DaedalusOpcode::SUB:
		case DaedalusOpcode::MUL:
		case DaedalusOpcode::DIV:
		case DaedalusOpcode::MOD:
		case DaedalusOpcode::OR:
		case DaedalusOpcode::ANDB:
		case DaedalusOpcode::LT:
		case DaedalusOpcode::GT:
		case DaedalusOpcode::ORR:
		case DaedalusOpcode::AND:
		case DaedalusOpcode::LSL:
		case DaedalusOpcode::LSR:
		case DaedalusOpcode::LTE:
		case DaedalusOpcode::EQ:
		case DaedalusOpcode::NEQ:
		case DaedalusOpcode::GTE:
		case DaedalusOpcode::PLUS:
		case DaedalusOpcode::NEGATE:
		case DaedalusOpcode::NOT:
		case DaedalusOpcode::CMPL:
			v.push_int(0);
			break;

		case DaedalusOpcode::ADDMOVI:
		case DaedalusOpcode::SUBMOVI:
		case DaedalusOpcode::MULMOVI:
		case DaedalusOpcode::DIVMOVI:
		case DaedalusOpcode::MOVI:
		case DaedalusOpcode::MOVS:
		case DaedalusOpcode::MOVSS:
		case DaedalusOpcode::MOVVF:
		case DaedalusOpcode::MOVF:
		case DaedalusOpcode::MOVVI:
			// do nothing for now but ideally, this would check the exception and/or remove the offending values
			// from the stack.
			break;
		case DaedalusOpcode::NOP:
		case DaedalusOpcode::RSR:
		case DaedalusOpcode::B:
		case DaedalusOpcode::BZ:
			// if these fail, something has gone horribly wrong. still ignore the error though.
			break;

		case DaedalusOpcode::BL:
		case DaedalusOpcode::BE:
			// ignore the branch
			break;

		case DaedalusOpcode::PUSHI:
			v.push_int(0);
			break;
		case DaedalusOpcode::PUSHV:
		case DaedalusOpcode::PUSHVI:
		case DaedalusOpcode::PUSHVV:
			// push an int and hope it's the right type!
			v.push_int(0);
			break;

		case DaedalusOpcode::GMOVI:
			// do nothing for now but ideally, this would set the `null` instance
			break;
		}

		return DaedalusVmExceptionStrategy::CONTINUE;
	}

	std::int32_t
	DaedalusVm::get_int(std::shared_ptr<DaedalusInstance> const& context,
	                    std::variant<int32_t, float, DaedalusSymbol*, std::shared_ptr<DaedalusInstance>> const& value,
	                    uint16_t index) const {
		auto* sym = std::get<DaedalusSymbol*>(value);

		// compatibility: sometimes the context might be zero, but we can't fail so when
		//                the compatibility flag is set, we just return 0
		if (sym->is_member() && context == nullptr) {
			if (!(_m_flags & DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS)) {
				throw DaedalusNoContextError {sym};
			}

			ZKLOGE("DaedalusVm", "Accessing member \"%s\" without an instance set", sym->name().c_str());
			return 0;
		}

		return sym->get_int(index, context.get());
	}

	float
	DaedalusVm::get_float(std::shared_ptr<DaedalusInstance> const& context,
	                      std::variant<int32_t, float, DaedalusSymbol*, std::shared_ptr<DaedalusInstance>> const& value,
	                      uint16_t index) const {
		auto* sym = std::get<DaedalusSymbol*>(value);

		// compatibility: sometimes the context might be zero, but we can't fail so when
		//                the compatibility flag is set, we just return 0
		if (sym->is_member() && context == nullptr) {
			if (!(_m_flags & DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS)) {
				throw DaedalusNoContextError {sym};
			}

			ZKLOGE("DaedalusVm", "Accessing member \"%s\" without an instance set", sym->name().c_str());
			return 0;
		}

		return sym->get_float(index, context.get());
	}

	void DaedalusVm::set_int(std::shared_ptr<DaedalusInstance> const& context,
	                         DaedalusSymbol* ref,
	                         uint16_t index,
	                         std::int32_t value) {
		if (ref->is_const() && !(_m_flags & DaedalusVmExecutionFlag::IGNORE_CONST_SPECIFIER)) {
			throw DaedalusIllegalConstAccess {ref};
		}

		if (!ref->is_member() || context != nullptr ||
		    !(_m_flags & DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS)) {
			ref->set_int(value, index, context.get());
		} else if (ref->is_member()) {
			ZKLOGE("DaedalusVm", "Accessing member \"%s\" without an instance set", ref->name().c_str());
		}
	}

	void DaedalusVm::set_float(std::shared_ptr<DaedalusInstance> const& context,
	                           DaedalusSymbol* ref,
	                           uint16_t index,
	                           float value) {
		if (ref->is_const() && !(_m_flags & DaedalusVmExecutionFlag::IGNORE_CONST_SPECIFIER)) {
			throw DaedalusIllegalConstAccess {ref};
		}

		if (!ref->is_member() || context != nullptr ||
		    !(_m_flags & DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS)) {
			ref->set_float(value, index, context.get());
		} else if (ref->is_member()) {
			ZKLOGE("DaedalusVm", "Accessing member \"%s\" without an instance set", ref->name().c_str());
		}
	}

	void DaedalusVm::set_string(std::shared_ptr<DaedalusInstance> const& context,
	                            DaedalusSymbol* ref,
	                            uint16_t index,
	                            std::string_view value) {
		if (ref->is_const() && !(_m_flags & DaedalusVmExecutionFlag::IGNORE_CONST_SPECIFIER)) {
			throw DaedalusIllegalConstAccess {ref};
		}

		if (!ref->is_member() || context != nullptr ||
		    !(_m_flags & DaedalusVmExecutionFlag::ALLOW_NULL_INSTANCE_ACCESS)) {
			ref->set_string(value, index, context.get());
		} else if (ref->is_member()) {
			ZKLOGE("DaedalusVm", "Accessing member \"%s\" without an instance set", ref->name().c_str());
		}
	}

	void DaedalusVm::mark_free_string(uint32_t index) {
		this->_m_temporary_strings_free.push_back(index);
	}

	uint32_t DaedalusVm::get_free_string() {
		if (_m_temporary_strings_free.empty()) {
			// Like a normal array, we'll grow exponentially.
			auto prev_size = _m_temporary_strings->count();
			_m_temporary_strings->grow(prev_size * 2);

			// Mark new strings as unused.
			for (uint32_t i = prev_size; i < _m_temporary_strings->count(); ++i) {
				_m_temporary_strings_free.push_back(i);
			}
		}

		auto index = this->_m_temporary_strings_free.back();
		this->_m_temporary_strings_free.pop_back();
		return index;
	}
} // namespace zenkit
