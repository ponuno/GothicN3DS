// Adapted from borsuczyna/OpenGothic-Android commit 0f89aa3b97344bbf758dd964106dedbea8224898
// common/game/compatibility/directmemory_{files,archolos2}.cpp, MIT (see LICENSE-android).
#include <cstring>
#include <stdexcept>

// LeGo BR_Text writes the backing bytes after it has set the zSTRING length.
void DirectMemory::rgSyncStrings(uint32_t addr,uint32_t size) {
  for(auto& [id,s]:rgStrings) {
    if(!s.external || !s.length || uint64_t(addr)+size<=s.external ||
       uint64_t(s.external)+s.length<=addr) continue;
    auto [p,n]=mem32.deref(s.external);
    if(!p || n<s.length) continue;
    s.synced.assign(static_cast<const char*>(p),s.length);
    vm.find_symbol_by_index(id)->set_string(s.synced);
    }
  }

void DirectMemory::rgDialog(Npc* player, Npc* other) {
  if(!rgInfo) return;
  auto bind=[&](const char* field, Npc* who) {
    auto* sym=vm.find_symbol_by_name(field);
    if(!sym || sym->offset_as_member()>0x5c) return;
    mem32.writeInt(rgInfo+sym->offset_as_member(),who ? int32_t(scriptVariables+who->instanceSymbol()*sizeof(ScriptVar)) : 0);
    };
  bind("OCINFORMATIONMANAGER.NPC",other);
  bind("OCINFORMATIONMANAGER.PLAYER",player);
  if(other) {
    auto* seen=vm.find_symbol_by_name("ZSTALKBUGFIX2");
    if(seen && seen->type()==zenkit::DaedalusDataType::INT && !seen->is_const()) seen->set_int(1);
    }
  }

void DirectMemory::rgSetup() {
  cpu.register_cdecl(8254144,[this](uint32_t a,uint32_t b,int32_t count)->int32_t {
    if(count<=0) return 0;
    auto text=[this](uint32_t addr) {
      auto [p,n]=mem32.deref(addr);
      auto* str=static_cast<const char*>(p);
      return str ? std::string(str,strnlen(str,n)) : std::string{};
      };
    return std::strncmp(text(a).c_str(),text(b).c_str(),size_t(count));
    });
  rgInfo=mem32.alloc(0xaac458,0x60,"oCInformationManager");
  auto opts=mem32.alloc(512,"zCOption");
  mem32.alloc(9230728,4,"zoptions*");
  mem32.writeInt(9230728,opts);
  for(unsigned i=0;i<5;i++)
    memAssignString(*mem32.deref<zString>(opts+124+i*sizeof(zString)),i==2 ? "\\Saves\\" : "\\");
  rgSlot=mem32.alloc(4096,"oCMenuSavegame");
  auto* slot=vm.find_symbol_by_name("CGAMEMANAGER.MENU_LOAD_SAVEGAME");
  if(slot && slot->offset_as_member()<=508) mem32.writeInt(gameman_Ptr+slot->offset_as_member(),rgSlot);
  mem32.writeInt(rgSlot+3276,1);

  // Script filenames are keys inside this session. No access to host paths.
  cpu.register_stdcall(8079394,[this](){return fileError;});
  cpu.register_stdcall(8079286,[this](uint32_t name,uint32_t access,uint32_t,uint32_t,
                                      uint32_t mode,uint32_t,uint32_t)->int32_t {
    auto [p,n]=mem32.deref(name);
    if(!p || !n || mode<1 || mode>5) { fileError=87; return -1; }
    const auto* text=static_cast<const char*>(p);
    std::string key(text,strnlen(text,n));
    for(auto& c:key) {
      if(c=='\\') c='/';
      if(c>='A' && c<='Z') c=char(c+32);
      }
    const bool exists=scriptFiles.count(key)!=0;
    if(mode==1 && exists) { fileError=80; return -1; }
    if((mode==3 || mode==5) && !exists) { fileError=2; return -1; }
    auto& data=scriptFiles[key];
    if(mode==2 || mode==5) data.clear();
    fileError=0;
    const auto id=nextFile;
    nextFile+=4;
    scriptHandles.emplace(id,ScriptFile{key,0,(access&0x50000002u)!=0});
    return int32_t(id);
    });
  cpu.register_stdcall(8079190,[this](uint32_t id)->int {return scriptHandles.erase(id)!=0;});
  cpu.register_stdcall(8079310,[this](uint32_t id,uint32_t high)->int32_t {
    auto it=scriptHandles.find(id);
    if(it==scriptHandles.end()) return -1;
    if(high) mem32.writeInt(high,0);
    return int32_t(scriptFiles.at(it->second.key).size());
    });
  for(bool writing:{true,false}) {
    cpu.register_stdcall(writing ? 8079292 : 8272388,
      [this,writing](uint32_t id,uint32_t addr,uint32_t n,uint32_t done,uint32_t)->int {
        auto it=scriptHandles.find(id);
        if(it==scriptHandles.end() || (writing && !it->second.writable)) return 0;
        auto& handle=it->second;
        auto& data=scriptFiles.at(handle.key);
        if(!writing) n=uint32_t(std::min<size_t>(n,data.size()-std::min(data.size(),handle.pos)));
        if(n) {
          auto [ptr,avail]=mem32.deref(addr);
          if(!ptr || n>avail || handle.pos>UINT32_MAX-n) return 0;
          if(writing) {
            if(data.size()<handle.pos+n) data.resize(handle.pos+n);
            std::memcpy(data.data()+handle.pos,ptr,n);
            } else {
            auto* dst=mem32.derefv(addr,n);
            if(!dst) return 0;
            std::memcpy(dst,data.data()+handle.pos,n);
            }
          handle.pos+=n;
          }
        if(done) mem32.writeInt(done,int32_t(n));
        return 1;
        });
    }
  }

void DirectMemory::rgBeforeSave() {
  if(!rgSlot) return;
  g3::og::EngineHookCall call;
  const auto frame=mem32.alloc(256,"save slot frame");
  if(!frame) throw std::bad_alloc();
  mem32.writeInt(frame+60,1);
  call.ebp=int32_t(frame);
  const bool ran=g3::og::archolosInvokeEngineHook(&gameScript,"_BW_SAVEGAME",call);
  mem32.free(frame);
  PortEngine::ogDiag("LeGo save callback=%d files=%zu",int(ran),scriptFiles.size());
  }

void DirectMemory::rgSave(Serialize& out) {
  if(!rgSlot) return;
  out.setEntry("game/dma");
  out.write(uint32_t(scriptFiles.size()));
  for(const auto& [key,data]:scriptFiles) {
    out.write(key,uint32_t(data.size()));
    if(!data.empty()) out.writeBytes(data.data(),data.size());
    PortEngine::ogDiag("LeGo save file=%s bytes=%zu",key.c_str(),data.size());
    }
  }

void DirectMemory::rgLoad(Serialize& in) {
  if(!rgSlot) return;
  scriptHandles.clear();
  scriptFiles.clear();
  mem32.writeInt(rgSlot+3276,1);
  if(!in.setEntry("game/dma")) return;
  uint32_t count=0;
  in.read(count);
  for(uint32_t i=0;i<count;++i) {
    uint32_t len=0;
    in.read(len);
    if(len>in.rgRemaining()) throw std::runtime_error("invalid DMA filename");
    std::string key(len,'\0');
    if(len) in.readBytes(key.data(),len);
    in.read(len);
    if(len>in.rgRemaining()) throw std::runtime_error("invalid DMA payload");
    auto& data=scriptFiles[key];
    data.resize(len);
    if(len) in.readBytes(data.data(),len);
    PortEngine::ogDiag("LeGo load file=%s bytes=%zu",key.c_str(),data.size());
    }
  }
