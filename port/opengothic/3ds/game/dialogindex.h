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
        svm.clear();
        return false;
        }
      stream = std::move(input);
      archive = std::move(ar);
      return true;
      }

    bool active() const { return archive!=nullptr; }

    bool textLength(std::string_view name, size_t& length) const {
      if(!name.starts_with("SVM_"))
        return false;
      const auto key = hash(name);
      auto it = std::lower_bound(entries.begin(),entries.end(),key,[](const Entry& e,uint32_t k) {
        return e.key<k;
        });
      for(; it!=entries.end() && it->key==key; ++it) {
        if(!packed(*it))
          return false;
        const auto p = svm.data() + (it->offset & ~tag);
        if(name.substr(4)==std::string_view(p+2,uint8_t(p[0]))) {
          length = uint8_t(p[1]);
          return true;
          }
        }
      return false;
      }

    std::string_view find(std::string_view name) const {
      const auto key = hash(name);
      auto it = std::lower_bound(entries.begin(),entries.end(),key,[](const Entry& e,uint32_t k) {
        return e.key<k;
        });
      for(; it!=entries.end() && it->key==key; ++it) {
        auto cached = messages.find(it->text);
        if(cached==messages.end()) {
          std::string id;
          if(packed(*it)) {
            const auto p = svm.data() + (it->offset & ~tag);
            id = "SVM_";
            id.append(p+2,uint8_t(p[0]));
            } else {
            stream->seek(it->offset,zenkit::Whence::BEG);
            id = archive->read_string();
            }
          if(id!=name)
            continue;
          stream->seek(it->text,zenkit::Whence::BEG);
          cached = messages.emplace(it->text,Message{std::move(id),archive->read_string()}).first;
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
    static constexpr uint32_t tag = 1u<<31;
    static bool packed(const Entry& e) { return e.offset>e.text && (e.offset&tag)!=0; }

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
        const auto id = ar.read_string();
        if(ar.read_int()!=1)
          return false;
        ar.read_float();
        if(!ar.read_object_begin(obj) || obj.class_name!="zCCSAtomicBlock" ||
           !ar.read_object_begin(obj) || obj.class_name!="oCMsgConversation:oCNpcMessage:zCEventMessage") {
          return false;
          }
        ar.read_enum();
        const auto pos  = uint32_t(ar.get_stream()->tell());
        const auto text = ar.read_string();
        entries.push_back({hash(id),offset,pos});
        // Keep exact IDs for collision checks. Distant speech needs only the
        // decoded byte length, while subtitles still use the archive offset.
        if(id.starts_with("SVM_") && id.size() - 4 <= 255 && text.size() <= 255 &&
           pos < tag && svm.size() + id.size() - 2 <= 512 * 1024) {
          entries.back().offset = tag | uint32_t(svm.size());
          svm.push_back(char(id.size() - 4));
          svm.push_back(char(text.size()));
          svm.insert(svm.end(), id.begin() + 4, id.end());
          }
        ar.read_string();
        if(!ar.read_object_end() || !ar.read_object_end() || !ar.read_object_end())
          return false;
        }
      std::sort(entries.begin(),entries.end(),[](const Entry& a,const Entry& b) {
        return a.key<b.key || (a.key==b.key && a.text<b.text);
        });
      return ar.read_object_end();
      }

    std::unique_ptr<zenkit::Read>        stream;
    std::unique_ptr<zenkit::ReadArchive> archive;
    std::vector<Entry>                   entries;
    std::vector<char>                    svm;
    mutable std::unordered_map<uint32_t,Message> messages;
  };
