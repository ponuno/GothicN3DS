// Host implementation of the ZenKit VM extensions used by the 3DS overlay
// sources (port/opengothic/3ds/game/**).
//
// The 3DS build uses its patched ZenKit headers/sources (port/opengothic/3ds/zenkit)
// which expose raw-stack helpers and raw external/override registration. The
// host build links the stock pinned ZenKit library, so port/opengothic/compat/
// zenkit/include adds method-only declarations to the stock headers (identical
// class layout) and this file implements the non-inline methods on top of the
// stock VM API.
#include <zenkit/DaedalusVm.hh>

#include <string>
#include <utility>

namespace zenkit {

void DaedalusVm::register_external_raw(std::string_view name, void (*callback)(DaedalusVm&)) {
	auto* sym = find_symbol_by_name(name);
	if (sym == nullptr) return;
	_m_externals[sym] = callback;
}

void DaedalusVm::override_function_raw(std::string_view name, RawOverrideFn callback, void* user) {
	auto* sym = find_symbol_by_name(name);
	if (sym == nullptr) throw DaedalusSymbolNotFound {std::string {name}};
	if (sym->is_external()) throw DaedalusVmException {"symbol " + sym->name() + " is already an external"};

	_m_function_overrides[sym->address()] = [callback, user, sym](DaedalusVm& machine) {
		machine.push_call(sym);
		try {
			callback(machine, user);
		} catch (...) {
			machine.pop_call();
			throw;
		}
		machine.pop_call();
	};
}

void DaedalusVm::override_function_raw_naked(std::string_view name, RawOverrideFn callback, void* user) {
	auto* sym = find_symbol_by_name(name);
	if (sym == nullptr) throw DaedalusSymbolNotFound {std::string {name}};
	if (sym->is_external()) throw DaedalusVmException {"symbol " + sym->name() + " is already an external"};

	_m_function_overrides[sym->address()] = [callback, user](DaedalusVm& machine) {
		callback(machine, user);
	};
}

void DaedalusVm::set_int_raw(DaedalusSymbol* ref, uint16_t index, DaedalusInstance* context, std::int32_t value) {
	if (ref->is_const() && !(_m_flags & DaedalusVmExecutionFlag::IGNORE_CONST_SPECIFIER))
		throw DaedalusIllegalConstAccess {ref};
	ref->set_int(value, index, context);
}

void DaedalusVm::set_float_raw(DaedalusSymbol* ref, uint16_t index, DaedalusInstance* context, float value) {
	if (ref->is_const() && !(_m_flags & DaedalusVmExecutionFlag::IGNORE_CONST_SPECIFIER))
		throw DaedalusIllegalConstAccess {ref};
	ref->set_float(value, index, context);
}

void DaedalusVm::set_string_raw(DaedalusSymbol* ref,
                                uint16_t index,
                                DaedalusInstance* context,
                                std::string_view value) {
	if (ref->is_const() && !(_m_flags & DaedalusVmExecutionFlag::IGNORE_CONST_SPECIFIER))
		throw DaedalusIllegalConstAccess {ref};
	ref->set_string(value, index, context);
}

std::int32_t DaedalusVm::get_int_raw(DaedalusSymbol* ref, uint16_t index, DaedalusInstance* context) const {
	return ref->get_int(index, context);
}

} // namespace zenkit
