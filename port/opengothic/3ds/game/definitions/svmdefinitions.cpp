#include "svmdefinitions.h"
#include "utils/string_frm.h"

#ifdef __3DS__
namespace {
// SVM_<voice> instances only initialize the 1346 string fields of C_SVM.
// Allocating and filling an opaque instance per voice costs several
// milliseconds and ~50 KiB. Read the simple PUSHV/PUSHV/MOVS initializer
// directly instead; fall back to the VM instance for any other form.
bool scanSvmInit(const zenkit::DaedalusVm& vm, const zenkit::DaedalusSymbol* proto,
                 const zenkit::DaedalusSymbol* key, std::string_view& out) {
  if(proto == nullptr || proto->address() == 0)
    return false;
  if(proto->type() != zenkit::DaedalusDataType::PROTOTYPE &&
     proto->type() != zenkit::DaedalusDataType::INSTANCE)
    return false;
  const std::uint32_t end = vm.size();
  std::uint32_t pc = proto->address();
  const zenkit::DaedalusSymbol* src = nullptr;
  const zenkit::DaedalusSymbol* dst = nullptr;
  bool found = false;
  std::string_view value;
  for(size_t steps = 0; steps < 20000 && pc < end; ++steps) {
    const auto ins = vm.instruction_at(pc);
    pc += ins.size;
    switch(ins.op) {
      case zenkit::DaedalusOpcode::PUSHV:
      case zenkit::DaedalusOpcode::PUSHVI: {
        const auto* sym = vm.find_symbol_by_index(ins.symbol);
        if(sym == nullptr)
          return false;
        if(src == nullptr) {
          if(sym->type() != zenkit::DaedalusDataType::STRING || sym->is_member())
            return false;
          src = sym;
          }
        else {
          if(!sym->is_member())
            return false;
          dst = sym;
          }
        break;
        }
      case zenkit::DaedalusOpcode::MOVS:
        if(src == nullptr || dst == nullptr)
          return false;
        if(dst == key) {
          value = src->get_string(0, nullptr);
          found = true;
          }
        src = nullptr;
        dst = nullptr;
        break;
      case zenkit::DaedalusOpcode::NOP:
      case zenkit::DaedalusOpcode::RSR:
        if(ins.op == zenkit::DaedalusOpcode::RSR) {
          if(src != nullptr || dst != nullptr)
            return false;
          if(!found) {
            value = {};
            found = true;
            }
          if(found)
            out = value;
          return found;
          }
        break;
      default:
        return false;
      }
    }
  return false;
  }
}
#endif

SvmDefinitions::SvmDefinitions(zenkit::DaedalusVm& vm):vm(vm) {
  }

SvmDefinitions::~SvmDefinitions() {
  }

std::string_view SvmDefinitions::find(std::string_view speech, int intId) {
  if(!speech.empty() && speech[0]=='$' && intId>=0) {
    const size_t id=size_t(intId);

    string_frm name("SVM_",int(id));
    if(svm.size()<=id)
      svm.resize(id+1);

#ifdef __3DS__
    if(svm[id] == nullptr) {
      auto* proto = vm.find_symbol_by_name(name);
      if(proto == nullptr)
        return "";
      const auto keyName = string_frm("C_SVM.",speech.substr(1));
      auto* key = vm.find_symbol_by_name(keyName);
      if(key == nullptr)
        return "";
      std::string_view value;
      if(scanSvmInit(vm, proto, key, value))
        return value;
      svm[id] = vm.init_opaque_instance(proto);
      return key->get_string(0, svm[id].get());
      }
#else
    if(svm[id] == nullptr) {
      auto* i = vm.find_symbol_by_name(name);
      if (i == nullptr)
          return "";
      svm[id] = vm.init_opaque_instance(i);
      }
#endif

    speech = speech.substr(1);
    name = string_frm("C_SVM.",speech);

    auto* i = vm.find_symbol_by_name(name);
    if(i==nullptr)
      return "";
    return i->get_string(0,svm[size_t(id)].get());
    }

  return "";
  }
