#include "credits.h"

#include <zenkit/DaedalusVm.hh>
#include <zenkit/addon/daedalus.hh>

#include <cctype>
#include <string>
#include <string_view>

static std::string upperCredits(std::string_view s) {
  std::string r(s);
  for(auto& c:r)
    c = char(std::toupper(static_cast<unsigned char>(c)));
  return r;
  }

bool Credits::isCreditsFile(std::string_view name) {
  return upperCredits(name).ends_with(".STXT");
  }

std::string Credits::fileOfMenu(zenkit::DaedalusVm& vm, std::string_view menu) {
  auto* sym = vm.find_symbol_by_name(menu);
  if(sym==nullptr || sym->type()!=zenkit::DaedalusDataType::INSTANCE)
    return "";
  const auto m = vm.init_instance<zenkit::IMenu>(sym);
  if(m==nullptr || !isCreditsFile(m->back_world))
    return "";
  return m->back_world;
  }
