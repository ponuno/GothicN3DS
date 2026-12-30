// Copyright © 2021-2024 GothicKit Contributors.
// SPDX-License-Identifier: MIT
#include "zenkit/DaedalusScript.hh"
#include "zenkit/Stream.hh"
#ifdef __3DS__
#include "og_range_read.h"
#endif

#include "Internal.hh"

#include <algorithm>
#include <cstring>

namespace zenkit {
	namespace {
	OcnpcGetIntFn    gOcnpcGetInt    = nullptr;
	OcnpcSetIntFn    gOcnpcSetInt    = nullptr;
	OcnpcGetFloatFn  gOcnpcGetFloat  = nullptr;
	OcnpcSetFloatFn  gOcnpcSetFloat  = nullptr;
	OcnpcGetStringFn gOcnpcGetString = nullptr;
	OcnpcSetStringFn gOcnpcSetString = nullptr;
	}

	void set_ocnpc_member_hooks(OcnpcGetIntFn getInt,
	                            OcnpcSetIntFn setInt,
	                            OcnpcGetFloatFn getFloat,
	                            OcnpcSetFloatFn setFloat,
	                            OcnpcGetStringFn getString,
	                            OcnpcSetStringFn setString) {
		gOcnpcGetInt    = getInt;
		gOcnpcSetInt    = setInt;
		gOcnpcGetFloat  = getFloat;
		gOcnpcSetFloat  = setFloat;
		gOcnpcGetString = getString;
		gOcnpcSetString = setString;
	}

	namespace {
	constexpr std::uintptr_t kPackedStringTag =
	    std::uintptr_t(1) << (sizeof(std::uintptr_t) * 8 - 1);
	constexpr std::uintptr_t kPackedStringMask = ~kPackedStringTag;

	int compareNameFold(std::string_view name, std::string_view query) noexcept {
		const size_t n = std::min(name.size(), query.size());
		for (size_t i = 0; i < n; ++i) {
			unsigned char a = static_cast<unsigned char>(name[i]);
			unsigned char b = static_cast<unsigned char>(query[i]);
			if (b >= 'a' && b <= 'z') b = static_cast<unsigned char>(b - 'a' + 'A');
			if (a != b) return a < b ? -1 : 1;
		}
		if (name.size() == query.size()) return 0;
		return name.size() < query.size() ? -1 : 1;
	}
	}

#ifdef __3DS__
	std::uint64_t gOgInstrHit = 0, gOgInstrMiss = 0;
#endif
	DaedalusSymbolNotFound::DaedalusSymbolNotFound(std::string&& sym_name)
	    : DaedalusScriptError("symbol not found: " + sym_name), name(sym_name) {}

	DaedalusMemberRegistrationError::DaedalusMemberRegistrationError(DaedalusSymbol const* s, std::string&& msg)
	    : DaedalusScriptError("cannot register member " + s->name() + ": " + msg), sym(s) {}

	DaedalusInvalidRegistrationDataType::DaedalusInvalidRegistrationDataType(DaedalusSymbol const* s,
	                                                                         std::string&& provided)
	    : DaedalusMemberRegistrationError(s,
	                                      "wrong datatype: provided '" + provided + "' expected " +
	                                          DAEDALUS_DATA_TYPE_NAMES[static_cast<std::uint32_t>(s->type())]) {}

	DaedalusIllegalTypeAccess::DaedalusIllegalTypeAccess(DaedalusSymbol const* s, DaedalusDataType expected_dt)
	    : DaedalusIllegalAccess("illegal access of type " + std::to_string(static_cast<int32_t>(expected_dt)) +
	                            " on DaedalusSymbol " + s->name() + " which is another type (" +
	                            std::to_string(static_cast<int32_t>(s->type())) + ")"),
	      sym(s), expected(expected_dt) {}

	DaedalusIllegalIndexAccess::DaedalusIllegalIndexAccess(DaedalusSymbol const* s, std::size_t idx)
	    : DaedalusIllegalAccess("illegal access of out-of-bounds index " + std::to_string(idx) + " while reading " +
	                            s->name()),
	      sym(s), index(idx) {}

	DaedalusIllegalConstAccess::DaedalusIllegalConstAccess(DaedalusSymbol const* s)
	    : DaedalusIllegalAccess("illegal mutable access of const symbol " + s->name()), sym(s) {}

	DaedalusIllegalInstanceAccess::DaedalusIllegalInstanceAccess(DaedalusSymbol const* s, std::uint32_t parent)
	    : DaedalusIllegalAccess("illegal access of member " + s->name() +
	                            " which does not have the same parent "
	                            "class as the context instance (" +
	                            std::to_string(s->parent()) + " != " + std::to_string(parent) + ")"),
	      sym(s), expected_parent(parent) {}

	DaedalusUnboundMemberAccess::DaedalusUnboundMemberAccess(DaedalusSymbol const* s)
	    : DaedalusIllegalAccess("illegal access of unbound member " + s->name()), sym(s) {}

	DaedalusNoContextError::DaedalusNoContextError(DaedalusSymbol const* s)
	    : DaedalusIllegalAccess("illegal access of member " + s->name() + " without a context set."), sym(s) {}

	DaedalusIllegalContextType::DaedalusIllegalContextType(DaedalusSymbol const* s, std::type_info const& ctx)
	    : DaedalusIllegalAccess("cannot access member " + s->name() + " on context instance of type " + ctx.name() +
	                            " because this symbol is registered to instances of type " + s->registered_to().name()),
	      sym(s), context_type(ctx) {}

	DaedalusInstruction DaedalusInstruction::decode(Read* in) {
		DaedalusInstruction s {};
		s.op = static_cast<DaedalusOpcode>(in->read_ubyte());
		s.size = 1;

		switch (s.op) {
		case DaedalusOpcode::BL:
		case DaedalusOpcode::BZ:
		case DaedalusOpcode::B:
			s.address = in->read_uint();
			s.size += sizeof(std::uint32_t);
			break;
		case DaedalusOpcode::PUSHI:
			s.immediate = in->read_int();
			s.size += sizeof(std::uint32_t);
			break;
		case DaedalusOpcode::BE:
		case DaedalusOpcode::PUSHV:
		case DaedalusOpcode::PUSHVI:
		case DaedalusOpcode::GMOVI:
			s.symbol = in->read_uint();
			s.size += sizeof(std::uint32_t);
			break;
		case DaedalusOpcode::PUSHVV:
			s.symbol = in->read_uint();
			s.index = in->read_ubyte();
			s.size += sizeof(std::uint32_t) + sizeof(std::uint8_t);
			break;
		default:
			break;
		}

		return s;
	}

	DaedalusScript::~DaedalusScript() {
		releaseOwnedStrings();
	}

	const char* DaedalusScript::allocRawString(std::string_view s) {
		const std::size_t need = s.size() + 1;
		if (_m_arenaCur == nullptr || _m_arenaLeft < need) {
			const std::size_t cap = std::max<std::size_t>(64u * 1024u, need);
			auto block = std::make_unique<char[]>(cap);
			_m_arenaCur = block.get();
			_m_arenaLeft = std::uint32_t(cap);
			_m_arenaBlocks.emplace_back(std::move(block));
		}
		char* dst = _m_arenaCur;
		if (!s.empty()) std::memcpy(dst, s.data(), s.size());
		dst[s.size()] = '\0';
		_m_arenaCur += need;
		_m_arenaLeft -= std::uint32_t(need);
		return dst;
	}

	void DaedalusScript::releaseOwnedStrings() {
		for (auto& sym : _m_symbols)
			sym.releasePackedStrings();
		_m_symbols.clear();
		_m_nameOrder.clear();
		_m_addrKeys.clear();
		_m_addrVals.clear();
		_m_arenaBlocks.clear();
		_m_arenaCur = nullptr;
		_m_arenaLeft = 0;
#ifdef __3DS__
		_m_code.clear();
#else
		_m_text.reset();
#endif
	}

	void DaedalusScript::buildNameOrderFromSymbols() {
		_m_nameOrder.resize(_m_symbols.size());
		for (std::uint32_t i = 0; i < _m_symbols.size(); ++i) _m_nameOrder[i] = i;
		std::sort(_m_nameOrder.begin(), _m_nameOrder.end(), [this](std::uint32_t a, std::uint32_t b) {
			const std::string_view na = _m_symbols[a].name_view();
			const std::string_view nb = _m_symbols[b].name_view();
			const size_t n = std::min(na.size(), nb.size());
			const int c = n ? std::memcmp(na.data(), nb.data(), n) : 0;
			if (c != 0) return c < 0;
			return na.size() < nb.size();
		});
	}

	void DaedalusScript::insertNameOrder(std::uint32_t index) {
		if (_m_nameOrder.empty() && _m_symbols.size() <= 1) {
			_m_nameOrder.push_back(index);
			return;
		}
		if (_m_nameOrder.size() != index) {
			buildNameOrderFromSymbols();
			return;
		}
		const std::string_view name = _m_symbols[index].name_view();
		auto it = std::lower_bound(_m_nameOrder.begin(), _m_nameOrder.end(), name,
		                           [this](std::uint32_t e, std::string_view n) {
			                           return compareNameFold(_m_symbols[e].name_view(), n) < 0;
		                           });
		_m_nameOrder.insert(it, index);
	}

	void DaedalusScript::load(Read* r) {
		releaseOwnedStrings();
		this->_m_version = r->read_ubyte();
		auto symbol_count = r->read_uint();

		this->_m_symbols.reserve(symbol_count + 64);
		this->_m_symbols.resize(symbol_count);

		// The sort table is a list of indexes into the symbol table sorted
		// lexicographically by symbol name. Keep it as the lookup index.
		_m_nameOrder.resize(symbol_count);
		if (symbol_count != 0)
			r->read(_m_nameOrder.data(), symbol_count * sizeof(std::uint32_t));

		std::vector<std::pair<std::uint32_t, std::uint32_t>> addrMap;
		addrMap.reserve(symbol_count / 4);

		for (std::uint32_t i = 0; i < symbol_count; ++i) {
			auto& sym = this->_m_symbols[i];
			sym.load(r, this);

			sym.setIndex(i);

			if (sym.type() == DaedalusDataType::PROTOTYPE || sym.type() == DaedalusDataType::INSTANCE ||
			    (sym.type() == DaedalusDataType::FUNCTION && sym.is_const() && !sym.is_member())) {
				addrMap.emplace_back(sym.address(), i);
			}
		}

		bool orderOk = true;
		for (std::uint32_t i = 0; i < symbol_count; ++i) {
			if (_m_nameOrder[i] >= symbol_count) {
				orderOk = false;
				break;
			}
			if (i + 1 < symbol_count) {
				const std::string_view a = _m_symbols[_m_nameOrder[i]].name_view();
				const std::string_view b = _m_symbols[_m_nameOrder[i + 1]].name_view();
				const size_t n = std::min(a.size(), b.size());
				const int c = n ? std::memcmp(a.data(), b.data(), n) : 0;
				if (c > 0 || (c == 0 && a.size() > b.size())) {
					orderOk = false;
					break;
				}
			}
		}
		if (!orderOk) buildNameOrderFromSymbols();

		// Compact address -> symbol index map (sorted vectors instead of
		// unordered_map buckets). Duplicate addresses keep the last symbol,
		// matching the previous operator[] behaviour.
		std::stable_sort(addrMap.begin(), addrMap.end(),
		                 [](auto const& a, auto const& b) { return a.first < b.first; });
		_m_addrKeys.reserve(addrMap.size());
		_m_addrVals.reserve(addrMap.size());
		for (size_t i = 0; i < addrMap.size(); ++i) {
			if (i + 1 < addrMap.size() && addrMap[i].first == addrMap[i + 1].first) continue;
			_m_addrKeys.push_back(addrMap[i].first);
			_m_addrVals.push_back(addrMap[i].second);
		}

		std::uint32_t text_size = r->read_uint();
#ifdef __3DS__
		this->_m_code.assign(text_size, std::byte {});
		r->read(this->_m_code.data(), text_size);
#else
		std::vector code(text_size, std::byte {});
		r->read(code.data(), text_size);
		this->_m_text = Read::from(std::move(code));
#endif
	}

#ifndef __3DS__
	DaedalusInstruction DaedalusScript::instruction_at(std::uint32_t address) const {
		_m_text->seek(address, Whence::BEG);
		return DaedalusInstruction::decode(_m_text.get());
	}
#endif

	DaedalusSymbol const* DaedalusScript::find_symbol_by_index(std::uint32_t index) const {
		if (index >= _m_symbols.size()) {
			return nullptr;
		}
		return &_m_symbols[index];
	}

	DaedalusSymbol const* DaedalusScript::find_symbol_by_name(std::string_view name) const {
		if (_m_nameOrder.empty()) return nullptr;
		auto it = std::lower_bound(_m_nameOrder.begin(), _m_nameOrder.end(), name,
		                           [this](std::uint32_t e, std::string_view n) {
			                           return compareNameFold(_m_symbols[e].name_view(), n) < 0;
		                           });
		if (it == _m_nameOrder.end()) return nullptr;
		const std::uint32_t idx = *it;
		if (compareNameFold(_m_symbols[idx].name_view(), name) == 0)
			return find_symbol_by_index(idx);
		return nullptr;
	}

	DaedalusSymbol const* DaedalusScript::find_symbol_by_address(std::uint32_t address) const {
		auto it = std::lower_bound(_m_addrKeys.begin(), _m_addrKeys.end(), address);
		if (it != _m_addrKeys.end() && *it == address)
			return find_symbol_by_index(_m_addrVals[size_t(it - _m_addrKeys.begin())]);
		return nullptr;
	}

	DaedalusSymbol* DaedalusScript::find_symbol_by_index(std::uint32_t index) {
		if (index >= _m_symbols.size()) {
			return nullptr;
		}
		return &_m_symbols[index];
	}

	DaedalusSymbol* DaedalusScript::find_symbol_by_name(std::string_view name) {
		return const_cast<DaedalusSymbol*>(
		    static_cast<DaedalusScript const*>(this)->find_symbol_by_name(name));
	}

	DaedalusSymbol* DaedalusScript::find_symbol_by_address(std::uint32_t address) {
		return const_cast<DaedalusSymbol*>(
		    static_cast<DaedalusScript const*>(this)->find_symbol_by_address(address));
	}

	void DaedalusScript::enumerate_instances_by_class_name(std::string_view name,
	                                                       std::function<void(DaedalusSymbol&)> const& callback) {
		auto* cls = find_symbol_by_name(name);
		if (cls == nullptr) return;

		std::vector<uint32_t> prototypes {};
		for (auto& sym : _m_symbols) {
			if (sym.type() == DaedalusDataType::PROTOTYPE && sym.parent() == cls->index()) {
				prototypes.push_back(sym.index());
			} else if (sym.type() == DaedalusDataType::INSTANCE && sym.is_const() &&
			           (std::find(prototypes.begin(), prototypes.end(), sym.parent()) != prototypes.end() ||
			            sym.parent() == cls->index())) {
				callback(sym);
			}
		}
	}

	std::span<DaedalusSymbol> DaedalusScript::find_parameters_for_function(DaedalusSymbol const* parent) {
		return std::span<DaedalusSymbol>(_m_symbols.begin() + parent->index() + 1,
		                                 _m_symbols.begin() + parent->index() + parent->count() + 1);
	}

	std::span<DaedalusSymbol> DaedalusScript::find_locals_for_function(DaedalusSymbol const* parent) {
		std::uint32_t const first = parent->index() + 1 + parent->count();
		const std::string_view parentName = parent->name_view();
		for (size_t i = first; i < _m_symbols.size(); ++i) {
			const std::string_view name = _m_symbols[i].name_view();
			if (name.size() >= parentName.size() && name.substr(0, parentName.size()) == parentName &&
			    name.size() > parentName.size() && name[parentName.size()] == '.') {
				continue;
			}
			return std::span<DaedalusSymbol>(_m_symbols.begin() + first, _m_symbols.begin() + i);
		}
		return {};
	}

	std::span<DaedalusSymbol const> DaedalusScript::find_parameters_for_function(DaedalusSymbol const* parent) const {
		return std::span<DaedalusSymbol const>(_m_symbols.begin() + parent->index() + 1,
		                                       _m_symbols.begin() + parent->index() + parent->count() + 1);
	}

	std::vector<DaedalusSymbol*> DaedalusScript::find_class_members(DaedalusSymbol const& cls) {
		std::vector<DaedalusSymbol*> members {};

		for (auto& sym : _m_symbols) {
			if (!sym.is_member() || sym.parent() != cls.index()) continue;
			members.push_back(&sym);
		}

		return members;
	}

	void DaedalusScript::register_as_opaque(DaedalusSymbol* sym) {
		auto members = find_class_members(*sym);

		auto registered_to = &typeid(DaedalusOpaqueInstance);
		uint32_t class_size = 0;

		for (auto* member : members) {
			member->_m_registered_to = registered_to;

			switch (member->type()) {
			case DaedalusDataType::VOID:
			case DaedalusDataType::FLOAT:
			case DaedalusDataType::INT:
			case DaedalusDataType::CLASS:
			case DaedalusDataType::FUNCTION:
			case DaedalusDataType::PROTOTYPE:
			case DaedalusDataType::INSTANCE:
				member->setMemberOffset(class_size);
				class_size += 4 * member->count();
				break;
			case DaedalusDataType::STRING: {
				auto align = alignof(std::string);
				auto offset = class_size;

				auto remain = offset % align;
				auto offset_remain = remain == 0 ? 0 : align - remain;

				class_size += offset_remain;
				member->setMemberOffset(class_size);

				class_size += sizeof(std::string) * member->count();
				break;
			}
			}
		}

		sym->_m_registered_to = registered_to;
		sym->setClassSize(class_size);
	}

	DaedalusSymbol* DaedalusScript::add_temporary_strings_symbol() {
		DaedalusSymbol sym {};
		auto* name = new std::string("$PHOENIX_FAKE_STRINGS");
		sym._m_name = kPackedStringTag | reinterpret_cast<std::uintptr_t>(name);
		sym.setGenerated(true);
		sym.setType(DaedalusDataType::STRING);
		sym.setCount(1);
		auto* value = new std::string[1];
		sym._m_value = reinterpret_cast<std::string*>(kPackedStringTag | reinterpret_cast<std::uintptr_t>(value));
		auto index = static_cast<std::uint32_t>(_m_symbols.size());
		sym.setIndex(index);
		auto* ret = &_m_symbols.emplace_back(std::move(sym));
		insertNameOrder(index);
		return ret;
	}

	std::uint32_t DaedalusScript::size() const noexcept {
#ifdef __3DS__
		return static_cast<std::uint32_t>(_m_code.size());
#else
		auto off = _m_text->tell();
		_m_text->seek(0, Whence::END);
		auto size = _m_text->tell();
		_m_text->seek(static_cast<ssize_t>(off), Whence::BEG);
		return static_cast<uint32_t>(size);
#endif
	}

	void zk_internal_escape(std::string& s) {
		for (auto i = 0u; i < s.size(); ++i) {
			if (s[i] == '\\') {
				switch (s[i + 1]) {
				case 'n':
					s[i] = '\n';
					s.erase(i + 1, 1);
					break;
				case 't':
					s[i] = '\t';
					s.erase(i + 1, 1);
					break;
				default:
					break;
				}
			}
		}
	}

	void DaedalusSymbol::load(Read* r) {
		load(r, nullptr);
		}

	std::string_view DaedalusSymbol::name_view() const noexcept {
		if (_m_name == 0) return {};
		if (_m_name & kPackedStringTag)
			return *reinterpret_cast<const std::string*>(_m_name & kPackedStringMask);
		return std::string_view(reinterpret_cast<const char*>(_m_name));
	}

	std::string const& DaedalusSymbol::name() const {
		if (_m_name == 0) return emptyName();
		if (_m_name & kPackedStringTag)
			return *reinterpret_cast<const std::string*>(_m_name & kPackedStringMask);
		const char* raw = reinterpret_cast<const char*>(_m_name);
		auto* s = new std::string(raw);
		const_cast<DaedalusSymbol*>(this)->_m_name =
		    kPackedStringTag | reinterpret_cast<std::uintptr_t>(s);
		return *s;
	}

	std::string* DaedalusSymbol::stringArray() const {
		auto& p = std::get<std::string*>(_m_value);
		const std::uintptr_t v = reinterpret_cast<std::uintptr_t>(p);
		if (v & kPackedStringTag)
			return reinterpret_cast<std::string*>(v & kPackedStringMask);
		if (v == 0) return nullptr;
		const std::uint32_t cnt = count();
		const char* q = reinterpret_cast<const char*>(v);
		auto* arr = new std::string[cnt];
		for (std::uint32_t i = 0; i < cnt; ++i) {
			arr[i] = q;
			q += arr[i].size() + 1;
		}
		p = reinterpret_cast<std::string*>(kPackedStringTag | reinterpret_cast<std::uintptr_t>(arr));
		return arr;
	}

	void DaedalusSymbol::releasePackedStrings() {
		if (_m_name & kPackedStringTag) {
			delete reinterpret_cast<std::string*>(_m_name & kPackedStringMask);
			_m_name = 0;
		}
		if (type() == DaedalusDataType::STRING && !is_member() &&
		    std::holds_alternative<std::string*>(_m_value)) {
			auto& p = std::get<std::string*>(_m_value);
			const std::uintptr_t v = reinterpret_cast<std::uintptr_t>(p);
			if (v & kPackedStringTag) {
				delete[] reinterpret_cast<std::string*>(v & kPackedStringMask);
				p = nullptr;
			}
		}
	}

	void DaedalusSymbol::load(Read* r, DaedalusScript* owner) {
		this->setGenerated(false);
		if (r->read_uint() != 0) {
			std::string nm = r->read_line(false);
			// If the name starts with \xFF, this DaedalusSymbol was automatically generated by the compiler
			if (!nm.empty() && nm[0] == '\xFF') {
				nm[0] = '$';
				this->setGenerated(true);
			}
			if (nm.empty()) {
				this->_m_name = 0;
			} else if (owner != nullptr) {
				this->_m_name = reinterpret_cast<std::uintptr_t>(owner->allocRawString(nm));
			} else {
				auto* s = new std::string(std::move(nm));
				this->_m_name = kPackedStringTag | reinterpret_cast<std::uintptr_t>(s);
			}
		} else {
			this->_m_name = 0;
		}

		auto vary = r->read_uint();
		auto properties = r->read_uint();

		this->setCount((properties >> 0U) & 0xFFFU);                                  // 12 bits
		this->setType(static_cast<DaedalusDataType>((properties >> 12U) & 0xFU));      // 4 bits
		this->setFlags((properties >> 16U) & 0x3FU);                                   // 6 bits

		if (this->is_member()) {
			this->setMemberOffset(vary);
		} else if (this->type() == DaedalusDataType::CLASS) {
			this->setClassSize(vary);
		} else if (this->type() == DaedalusDataType::FUNCTION) {
			this->setRtype(static_cast<DaedalusDataType>(vary));
		}

		// Source location metadata is not used for gameplay; discard it to keep
		// the 206k-symbol table smaller on the console.
		(void) r->read_uint();
		(void) r->read_uint();
		(void) r->read_uint();
		(void) r->read_uint();
		(void) r->read_uint();

		if (!this->is_member()) {
			const std::uint32_t cnt = this->count();
			switch (this->type()) {
			case DaedalusDataType::FLOAT: {
				std::unique_ptr<float[]> value {new float[cnt]};
				r->read(value.get(), cnt * sizeof(float));
				this->_m_value = std::move(value);
				break;
			}
			case DaedalusDataType::INT: {
				std::unique_ptr<std::int32_t[]> value {new std::int32_t[cnt]};
				r->read(value.get(), cnt * sizeof(std::uint32_t));
				this->_m_value = std::move(value);
				break;
			}
			case DaedalusDataType::STRING: {
				if (owner != nullptr) {
					std::string blob;
					for (std::uint32_t i = 0; i < cnt; ++i) {
						std::string value = r->read_line(false);
						zk_internal_escape(value);
						blob.append(value);
						blob.push_back('\0');
					}
					const char* raw = cnt != 0 ? owner->allocRawString(blob) : nullptr;
					this->_m_value = reinterpret_cast<std::string*>(const_cast<char*>(raw));
				} else {
					auto* value = new std::string[cnt];
					for (std::uint32_t i = 0; i < cnt; ++i) {
						value[i] = r->read_line(false);
						zk_internal_escape(value[i]);
					}
					this->_m_value = reinterpret_cast<std::string*>(
					    kPackedStringTag | reinterpret_cast<std::uintptr_t>(value));
				}
				break;
			}
			case DaedalusDataType::CLASS:
				(void)r->read_int(); // class_offset is unused by OpenGothic
				break;
			case DaedalusDataType::INSTANCE:
				this->_m_value = std::shared_ptr<DaedalusInstance> {nullptr};
				this->setAddress(static_cast<std::uint32_t>(r->read_int()));
				break;
			case DaedalusDataType::FUNCTION:
				// Mutable function variables are allocated lazily on first write;
				// most of them stay null and never need a heap block.
				this->setAddress(static_cast<std::uint32_t>(r->read_int()));
				break;
			case DaedalusDataType::PROTOTYPE:
				this->setAddress(static_cast<std::uint32_t>(r->read_int()));
				break;
			default:
				break;
			}
		}

		const std::uint32_t parentValue = static_cast<std::uint32_t>(r->read_int());
		this->setParent(parentValue);
		if (this->type() == DaedalusDataType::STRING && !this->is_member() && this->is_const() &&
		    std::isspace(parentValue & 0xFF)) {

			// Possible string newline issues here.
			auto savepoint = r->tell();

			// Only lookahead four bytes max.
			unsigned byte = 4;
			for (; byte > 0; --byte) {
				r->seek(-3, Whence::CUR);

				if (auto parent_index = r->read_int(); parent_index == -1) {
					// This parent index is valid.
					this->setParent(static_cast<std::uint32_t>(parent_index));
					break;
				}
			}

			if (byte == 0) {
				// We didn't find any match.
				r->seek(static_cast<ssize_t>(savepoint), Whence::BEG);
				this->setParent(static_cast<std::uint32_t>(r->read_int()));
				ZKLOGW("DaedalusSymbol", "Heuristic: No valid endpoint found. Aborting search. Issues might arise.");
			}
		}
	}

	std::string const& DaedalusSymbol::get_string(std::uint16_t index, DaedalusInstance const* context) const {
		if (type() != DaedalusDataType::STRING) {
			throw DaedalusIllegalTypeAccess(this, DaedalusDataType::STRING);
		}
		if (count() <= index) {
			throw DaedalusIllegalIndexAccess(this, index);
		}

		if (is_member()) {
			if (context == nullptr) {
				throw DaedalusNoContextError(this);
			}
			if (context->symbol_index() == static_cast<uint32_t>(-1) &&
			    context->_m_type == &typeid(DaedalusTransientInstance)) {
				return reinterpret_cast<DaedalusTransientInstance const&>(*context).get_string(*this, index);
			}
			if (_m_registered_to == nullptr) {
				if (gOcnpcGetString != nullptr) {
					// Several string arguments can be evaluated before an
					// external call is made (MDL_SetVisualBody takes body and
					// head).  Keep each returned string in a rotating buffer so
					// earlier string_views stay valid until the call executes.
					static std::string hookRing[32];
					static unsigned hookRingIdx = 0;
					std::string& hookValue = hookRing[hookRingIdx++ & 31u];
					if (gOcnpcGetString(context, this, index, &hookValue)) return hookValue;
				}
				throw DaedalusUnboundMemberAccess(this);
			}
			if (_m_registered_to != context->_m_type && *_m_registered_to != *context->_m_type) {
				throw DaedalusIllegalContextType {this, *context->_m_type};
			}
			const std::uint8_t* data_ptr = (context->_m_type == &typeid(DaedalusOpaqueInstance))
			    ? context->data()
			    : reinterpret_cast<const std::uint8_t*>(context);
			return *reinterpret_cast<const std::string*>(data_ptr + offset_as_member() + index * sizeof(std::string));
		}

		return stringArray()[index];
	}
	float DaedalusSymbol::get_float(std::uint16_t index, DaedalusInstance const* context) const {
		if (type() != DaedalusDataType::FLOAT) {
			throw DaedalusIllegalTypeAccess(this, DaedalusDataType::FLOAT);
		}
		if (count() <= index) {
			throw DaedalusIllegalIndexAccess(this, index);
		}

		if (is_member()) {
			if (context == nullptr) {
				throw DaedalusNoContextError(this);
			}
			if (context->symbol_index() == static_cast<uint32_t>(-1) &&
			    context->_m_type == &typeid(DaedalusTransientInstance)) {
				return reinterpret_cast<DaedalusTransientInstance const&>(*context).get_float(*this, index);
			}
			if (_m_registered_to == nullptr) {
				if (gOcnpcGetFloat != nullptr) {
					float hookValue = 0.f;
					if (gOcnpcGetFloat(context, this, index, &hookValue)) return hookValue;
				}
				throw DaedalusUnboundMemberAccess(this);
			}
			if (_m_registered_to != context->_m_type && *_m_registered_to != *context->_m_type) {
				throw DaedalusIllegalContextType {this, *context->_m_type};
			}
			const std::uint8_t* data_ptr = (context->_m_type == &typeid(DaedalusOpaqueInstance))
			    ? context->data()
			    : reinterpret_cast<const std::uint8_t*>(context);
			return *reinterpret_cast<const float*>(data_ptr + offset_as_member() + index * sizeof(float));
		}

		return std::get<std::unique_ptr<float[]>>(_m_value)[index];
	}
	std::int32_t DaedalusSymbol::get_int(std::uint16_t index, DaedalusInstance const* context) const {
		if (type() != DaedalusDataType::INT && type() != DaedalusDataType::FUNCTION) {
			throw DaedalusIllegalTypeAccess(this, DaedalusDataType::INT);
		}
		if (count() <= index) {
			throw DaedalusIllegalIndexAccess(this, index);
		}

		if (is_member()) {
			if (context == nullptr) {
				throw DaedalusNoContextError(this);
			}
			if (context->symbol_index() == static_cast<uint32_t>(-1) &&
			    context->_m_type == &typeid(DaedalusTransientInstance)) {
				return reinterpret_cast<DaedalusTransientInstance const&>(*context).get_int(*this, index);
			}
			if (_m_registered_to == nullptr) {
				if (gOcnpcGetInt != nullptr) {
					std::int32_t hookValue = 0;
					if (gOcnpcGetInt(context, this, index, &hookValue)) return hookValue;
				}
				throw DaedalusUnboundMemberAccess(this);
			}
			if (_m_registered_to != context->_m_type && *_m_registered_to != *context->_m_type) {
				throw DaedalusIllegalContextType {this, *context->_m_type};
			}
			const std::uint8_t* data_ptr = (context->_m_type == &typeid(DaedalusOpaqueInstance))
			    ? context->data()
			    : reinterpret_cast<const std::uint8_t*>(context);
			return *reinterpret_cast<const std::int32_t*>(data_ptr + offset_as_member() + index * sizeof(std::int32_t));
		}

		auto& ints = std::get<std::unique_ptr<std::int32_t[]>>(_m_value);
		return ints ? ints[index] : 0;
	}
	void DaedalusSymbol::set_string(std::string_view value, std::uint16_t index, DaedalusInstance* context) {
		if (type() != DaedalusDataType::STRING) {
			throw DaedalusIllegalTypeAccess(this, DaedalusDataType::STRING);
		}
		if (count() <= index) {
			throw DaedalusIllegalIndexAccess(this, index);
		}

		if (is_member()) {
			if (context == nullptr) {
				throw DaedalusNoContextError(this);
			}
			if (context->symbol_index() == static_cast<uint32_t>(-1) &&
			    context->_m_type == &typeid(DaedalusTransientInstance)) {
				reinterpret_cast<DaedalusTransientInstance&>(*context).set_string(*this, index, value);
				return;
			}
			if (_m_registered_to == nullptr) {
				if (gOcnpcSetString != nullptr && gOcnpcSetString(context, this, index, value)) return;
				throw DaedalusUnboundMemberAccess(this);
			}
			if (_m_registered_to != context->_m_type && *_m_registered_to != *context->_m_type) {
				throw DaedalusIllegalContextType {this, *context->_m_type};
			}
			std::uint8_t* data_ptr = (context->_m_type == &typeid(DaedalusOpaqueInstance))
			    ? context->data()
			    : reinterpret_cast<std::uint8_t*>(context);
#ifdef __3DS__
			PortEngine::NpcSchedule::Ticket::changed(context);
#endif
			*reinterpret_cast<std::string*>(data_ptr + offset_as_member() + index * sizeof(std::string)) = value;
		} else {
			stringArray()[index] = value;
		}
	}
	void DaedalusSymbol::set_float(float value, std::uint16_t index, DaedalusInstance* context) {
		if (type() != DaedalusDataType::FLOAT) {
			throw DaedalusIllegalTypeAccess(this, DaedalusDataType::FLOAT);
		}
		if (count() <= index) {
			throw DaedalusIllegalIndexAccess(this, index);
		}

		if (is_member()) {
			if (context == nullptr) {
				throw DaedalusNoContextError(this);
			}
			if (context->symbol_index() == static_cast<uint32_t>(-1) &&
			    context->_m_type == &typeid(DaedalusTransientInstance)) {
				reinterpret_cast<DaedalusTransientInstance&>(*context).set_float(*this, index, value);
				return;
			}
			if (_m_registered_to == nullptr) {
				if (gOcnpcSetFloat != nullptr && gOcnpcSetFloat(context, this, index, value)) return;
				throw DaedalusUnboundMemberAccess(this);
			}
			if (_m_registered_to != context->_m_type && *_m_registered_to != *context->_m_type) {
				throw DaedalusIllegalContextType {this, *context->_m_type};
			}
			std::uint8_t* data_ptr = (context->_m_type == &typeid(DaedalusOpaqueInstance))
			    ? context->data()
			    : reinterpret_cast<std::uint8_t*>(context);
			*reinterpret_cast<float*>(data_ptr + offset_as_member() + index * sizeof(float)) = value;
		} else {
			std::get<std::unique_ptr<float[]>>(_m_value)[index] = value;
		}
	}
	void DaedalusSymbol::set_int(std::int32_t value, std::uint16_t index, DaedalusInstance* context) {
		if (type() != DaedalusDataType::INT && type() != DaedalusDataType::FUNCTION) {
			throw DaedalusIllegalTypeAccess(this, DaedalusDataType::INT);
		}
		if (count() <= index) {
			throw DaedalusIllegalIndexAccess(this, index);
		}

		if (is_member()) {
			if (context == nullptr) {
				throw DaedalusNoContextError(this);
			}
			if (context->symbol_index() == static_cast<uint32_t>(-1) &&
			    context->_m_type == &typeid(DaedalusTransientInstance)) {
				reinterpret_cast<DaedalusTransientInstance&>(*context).set_int(*this, index, value);
				return;
			}
			if (_m_registered_to == nullptr) {
				if (gOcnpcSetInt != nullptr && gOcnpcSetInt(context, this, index, value)) return;
				throw DaedalusUnboundMemberAccess(this);
			}
			if (_m_registered_to != context->_m_type && *_m_registered_to != *context->_m_type) {
				throw DaedalusIllegalContextType {this, *context->_m_type};
			}
			std::uint8_t* data_ptr = (context->_m_type == &typeid(DaedalusOpaqueInstance))
			    ? context->data()
			    : reinterpret_cast<std::uint8_t*>(context);
#ifdef __3DS__
			PortEngine::NpcSchedule::Ticket::changed(context);
#endif
			*reinterpret_cast<std::int32_t*>(data_ptr + offset_as_member() + index * sizeof(std::int32_t)) = value;
		} else {
			auto& ints = std::get<std::unique_ptr<std::int32_t[]>>(_m_value);
			if (!ints) ints.reset(new std::int32_t[count()]());
			ints[index] = value;
		}
	}
	std::shared_ptr<DaedalusInstance> const& DaedalusSymbol::get_instance() {
		if (type() != DaedalusDataType::INSTANCE) {
			throw DaedalusIllegalTypeAccess(this, DaedalusDataType::INSTANCE);
		}

		return std::get<std::shared_ptr<DaedalusInstance>>(_m_value);
	}

	void DaedalusSymbol::set_instance(std::shared_ptr<DaedalusInstance> const& inst) {
		if (type() != DaedalusDataType::INSTANCE) {
			throw DaedalusIllegalTypeAccess(this, DaedalusDataType::INSTANCE);
		}

		std::get<std::shared_ptr<DaedalusInstance>>(_m_value) = inst;
	}

	void DaedalusSymbol::grow(uint32_t n) {
		auto& value = this->_m_value;
		const std::uint32_t oldCount = this->count();
		const std::uint32_t newCount = oldCount + n;

		if (std::holds_alternative<std::string*>(value)) {
			auto* old_value = stringArray();
			auto* new_value = new std::string[newCount];

			// Move strings from the current value into the new, larger array.
			for (uint32_t i = 0; i < oldCount; ++i) {
				new_value[i] = std::move(old_value[i]);
			}
			delete[] old_value;
			this->_m_value = reinterpret_cast<std::string*>(
			    kPackedStringTag | reinterpret_cast<std::uintptr_t>(new_value));
		} else if (std::holds_alternative<std::unique_ptr<std::int32_t[]>>(value)) {
			auto new_value = std::make_unique<std::int32_t[]>(newCount);
			auto& old_value = std::get<std::unique_ptr<std::int32_t[]>>(value);

			if (old_value) std::copy_n(&old_value[0], oldCount, &new_value[0]);
			this->_m_value = std::move(new_value);
		} else if (std::holds_alternative<std::unique_ptr<float[]>>(value)) {
			auto new_value = std::make_unique<float[]>(newCount);
			auto& old_value = std::get<std::unique_ptr<float[]>>(value);

			std::copy_n(&old_value[0], oldCount, &new_value[0]);
			this->_m_value = std::move(new_value);
		} else {
			// Cannot grow other symbol types.
			throw DaedalusIllegalTypeAccess(this, this->type());
		}

		this->setCount(newCount);
	}

	void DaedalusSymbol::set_access_trap_enable(bool enable) noexcept {
		auto f = flagsBits();
		if (enable)
			f |= DaedalusSymbolFlag::TRAP_ACCESS;
		else
			f &= ~DaedalusSymbolFlag::TRAP_ACCESS;
		setFlags(f);
	}

	void zenkit::DaedalusSymbol::set_local_variables_enable(bool enable) noexcept {
		auto f = flagsBits();
		if (enable)
			f |= DaedalusSymbolFlag::FUNC_LOCALS;
		else
			f &= ~DaedalusSymbolFlag::FUNC_LOCALS;
		setFlags(f);
	}

	DaedalusOpaqueInstance::DaedalusOpaqueInstance(DaedalusSymbol const& sym,
	                                               std::vector<DaedalusSymbol*> const& members) {
		size_t str_count = 0;
		for (auto* member : members) {
			if (member->type() != DaedalusDataType::STRING) continue;
			str_count += member->count();
		}

		_m_storage.reset(new uint8_t[sym.class_size()]);
		_m_strings.resize(str_count, nullptr);

		str_count = 0;
		for (auto* member : members) {
			unsigned offset = member->offset_as_member();

			for (auto i = 0U; i < member->count(); ++i) {
				switch (member->type()) {
				case DaedalusDataType::FLOAT:
					this->construct_at<float>(offset, 0.f);
					offset += 4;
					break;
				case DaedalusDataType::INT:
					this->construct_at<int>(offset, 0);
					offset += 4;
					break;
				case DaedalusDataType::STRING:
					_m_strings[str_count] = this->construct_at<std::string>(offset, "");
					str_count++;
					offset += sizeof(std::string);
					break;
				case DaedalusDataType::FUNCTION:
					this->construct_at<int>(offset, 0);
					offset += 4;
					break;
				case DaedalusDataType::CLASS:
				case DaedalusDataType::PROTOTYPE:
				case DaedalusDataType::INSTANCE:
				case DaedalusDataType::VOID:
					this->construct_at<int>(offset);
					offset += 4;
					break;
				}
			}
		}
	}

	DaedalusOpaqueInstance::~DaedalusOpaqueInstance() {
		for (auto& i : _m_strings)
			i->std::string::~string();
	}

	template <typename T, typename... Args>
	T* DaedalusOpaqueInstance::construct_at(size_t offset, Args&&... args) {
		auto align = alignof(T);
		auto remain = offset % align;
		auto real_offset = remain == 0 ? offset : offset + (align - remain);
		return new (static_cast<void*>(&_m_storage[real_offset])) T(std::forward<Args>(args)...);
	}

	DaedalusTransientInstance::DaedalusTransientInstance() {
		_m_type = &typeid(DaedalusTransientInstance);
	}
} // namespace zenkit
