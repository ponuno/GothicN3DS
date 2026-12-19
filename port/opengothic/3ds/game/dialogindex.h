#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <zenkit/Archive.hh>
#include <zenkit/Stream.hh>

// Flat BIN_SAFE output units can be addressed directly. Keep the stream alive
// and retain only requested subtitles, since callers hold string_views.
class DialogIndex final {
  public:
    bool load(std::unique_ptr<zenkit::Read>& input, std::unique_ptr<zenkit::ReadArchive>& ar) {
      if(ar->get_header().format!=zenkit::ArchiveFormat::BINSAFE || ar->is_save_game())
        return false;
      const auto start = input->tell();
      if(!scan(*ar)) {
        input->seek(start,zenkit::Whence::BEG);
        entries.clear();
        return false;
        }
      stream = std::move(input);
      archive = std::move(ar);
      return true;
      }

    bool active() const { return archive!=nullptr; }

    std::string_view find(std::string_view name) const {
      const auto key = hash(name);
      auto it = std::lower_bound(entries.begin(),entries.end(),key,[](const Entry& e,uint32_t k) {
        return e.key<k;
        });
      for(; it!=entries.end() && it->key==key; ++it) {
        auto cached = messages.find(it->offset);
        if(cached==messages.end()) {
          stream->seek(it->offset,zenkit::Whence::BEG);
          auto id = archive->read_string();
          if(id!=name)
            continue;
          stream->seek(it->text,zenkit::Whence::BEG);
          cached = messages.emplace(it->offset,Message{std::move(id),archive->read_string()}).first;
          }
        if(cached->second.id==name)
          return cached->second.text;
        }
      return {};
      }

  private:
    struct Entry {
      uint32_t key,offset,text;
      };
    struct Message {
      std::string id,text;
      };

    static uint32_t hash(std::string_view name) {
      return uint32_t(std::hash<std::string_view>{}(name));
      }

    bool scan(zenkit::ReadArchive& ar) {
      zenkit::ArchiveObject obj;
      if(!ar.read_object_begin(obj) || obj.class_name!="zCCSLib")
        return false;
      const auto count = ar.read_int();
      if(count<0)
        return false;
      entries.reserve(size_t(count));
      for(int i=0;i<count;++i) {
        if(!ar.read_object_begin(obj) || obj.class_name!="zCCSBlock")
          return false;
        const auto offset = uint32_t(ar.get_stream()->tell());
        const auto key = hash(ar.read_string());
        if(ar.read_int()!=1)
          return false;
        ar.read_float();
        if(!ar.read_object_begin(obj) || obj.class_name!="zCCSAtomicBlock" ||
           !ar.read_object_begin(obj) || obj.class_name!="oCMsgConversation:oCNpcMessage:zCEventMessage") {
          return false;
          }
        ar.read_enum();
        entries.push_back({key,offset,uint32_t(ar.get_stream()->tell())});
        ar.read_string();
        ar.read_string();
        if(!ar.read_object_end() || !ar.read_object_end() || !ar.read_object_end())
          return false;
        }
      std::sort(entries.begin(),entries.end(),[](const Entry& a,const Entry& b) {
        return a.key<b.key || (a.key==b.key && a.offset<b.offset);
        });
      return ar.read_object_end();
      }

    std::unique_ptr<zenkit::Read>        stream;
    std::unique_ptr<zenkit::ReadArchive> archive;
    std::vector<Entry>                   entries;
    mutable std::unordered_map<uint32_t,Message> messages;
  };
