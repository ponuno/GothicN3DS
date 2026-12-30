#pragma once
#include "../../third_party/stb/stb_vorbis.h"
#include <fstream>
#include <cctype>
#include <cstring>
#include <unordered_map>
#include <SDL.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <algorithm>
#include <thread>
#include <vector>
#include <pthread.h>

namespace g3 {
class Score {
    // Audio callback consumes 48 kHz stereo. Only the producer touches Vorbis and disk.
    std::array<float,32768> ring{};
    size_t readPos=0,queued=0;
    float gain=0,target=0;
    unsigned audible=0,starved=0;
    SDL_AudioDeviceID device=0;
    std::thread producer;
    std::atomic<bool> stop{false};
    std::mutex commands;
    std::string requested;
    std::condition_variable changed;
    struct Lock {
        SDL_AudioDeviceID id;
        Lock(SDL_AudioDeviceID d):id(d){SDL_LockAudioDevice(id);}
        ~Lock(){SDL_UnlockAudioDevice(id);}
    };
    void run() {
        pthread_setname_np(pthread_self(),"Music");
        // Archolos KM_Music.mod contains uncompressed Ogg entries. Read only
        // the VDF directory and selected compressed song, even without mmap.
        std::ifstream archive("audio/KM_Music.mod",std::ios::binary|std::ios::ate);
        const auto length=archive.tellg();
        if(length<296) { std::fprintf(stderr,"music: KM_Music.mod unavailable\n"); return; }
        archive.seekg(256);
        struct Header { char magic[16]; uint32_t count,files,time,size,offset,version; } header{};
        struct Entry { char name[64]; uint32_t offset,size,flags,attributes; } entry{};
        static_assert(sizeof(Header)==40 && sizeof(Entry)==80);
        if(!archive.read(reinterpret_cast<char*>(&header),sizeof header) ||
           std::memcmp(header.magic,"PSVDSC_V2.00",12)!=0 ||
           header.offset+uint64_t(header.count)*80>uint64_t(length)) {
            std::fprintf(stderr,"music: invalid KM_Music.mod\n");
            return;
        }
        std::unordered_map<std::string,Entry> index;
        archive.seekg(header.offset);
        for(uint32_t i=0;i<header.count;++i) {
            if(!archive.read(reinterpret_cast<char*>(&entry),sizeof entry)) return;
            if((entry.flags&0x80000000u) || uint64_t(entry.offset)+entry.size>uint64_t(length) ||
               !entry.size || entry.size>INT32_MAX) continue;
            std::string name(entry.name,strnlen(entry.name,64));
            name.resize(name.find_last_not_of(' ')+1);
            for(char& c:name) c=char(std::tolower(static_cast<unsigned char>(c)));
            if(name.ends_with(".oga")) index.emplace(name,entry);
        }
        std::string playing;
        std::vector<unsigned char> data;
        std::unique_ptr<stb_vorbis,decltype(&stb_vorbis_close)> decoder(nullptr,stb_vorbis_close);
        std::unique_ptr<SDL_AudioStream,decltype(&SDL_FreeAudioStream)> stream(nullptr,SDL_FreeAudioStream);
        std::array<float,4096> buf;
        while(!stop) {
            std::unique_lock lock(commands);
            if(playing!=requested) {
                {
                    Lock audio(device);
                    target=0;
                    if(!decoder || gain<=0 || !queued) {
                        queued=readPos=0;
                        gain=0;
                        playing=requested;
                    }
                }
                if(playing==requested) {
                    lock.unlock();
                    decoder.reset();
                    if(playing.empty() || playing=="nosound") continue;
                    auto file=index.find(playing+".oga");
                    if(file==index.end()) { std::fprintf(stderr,"music missing=%s\n",playing.c_str()); continue; }
                    data.resize(file->second.size);
                    archive.clear();
                    archive.seekg(file->second.offset);
                    if(!archive.read(reinterpret_cast<char*>(data.data()),data.size())) {
                        std::fprintf(stderr,"music read error=%s\n",playing.c_str());
                        continue;
                    }
                    int error=0;
                    decoder.reset(stb_vorbis_open_memory(data.data(),int(data.size()),&error,nullptr));
                    if(!decoder) { std::fprintf(stderr,"music decode error=%d\n",error); continue; }
                    auto info=stb_vorbis_get_info(decoder.get());
                    stream.reset(SDL_NewAudioStream(AUDIO_F32SYS,2,info.sample_rate,AUDIO_F32SYS,2,48000));
                    if(!stream) { decoder.reset(); continue; }
                    std::printf("music playing=%s rate=%u channels=%d\n",playing.c_str(),info.sample_rate,info.channels);
                    Lock audio(device);
                    target=1;
                    continue;
                }
            }
            if(!decoder) { changed.wait(lock,[&]{return stop || requested!=playing;}); continue; }
            { Lock audio(device); target=playing==requested ? 1.f : 0.f; }
            lock.unlock();
            size_t space;
            { Lock audio(device); space=ring.size()-queued; }
            if(space<buf.size()) { SDL_Delay(12); continue; }
            if(SDL_AudioStreamAvailable(stream.get())>0) {
                int bytes=SDL_AudioStreamGet(stream.get(),buf.data(),sizeof(buf));
                if(bytes<=0) { decoder.reset(); continue; }
                Lock audio(device);
                for(int i=0;i<bytes/4;++i) {
                    ring[(readPos+queued)%ring.size()]=buf[i];
                    ++queued;
                }
                continue;
            }
            auto decode=[&]{return stb_vorbis_get_samples_float_interleaved(decoder.get(),2,buf.data(),buf.size());};
            int n=decode();
            if(!n && stb_vorbis_seek_start(decoder.get())) n=decode();
            if(!n || SDL_AudioStreamPut(stream.get(),buf.data(),n*8)<0) decoder.reset();
        }
    }
public:
    std::atomic<int> volume{6};
    void request(const std::string& track,SDL_AudioDeviceID id) {
        if(!id) return;
        std::lock_guard lock(commands);
        if(requested==track) return;
        requested=track;
        if(!producer.joinable()) {
            device=id;
            producer=std::thread([this]{
                try { run(); }
                catch(const std::exception& e){ std::fprintf(stderr,"music: %s\n",e.what()); }
            });
        }
        changed.notify_one();
    }
    void close() {
        { std::lock_guard lock(commands); stop=true; }
        changed.notify_one();
        if(producer.joinable()) producer.join();
    }
    ~Score(){ close(); std::printf("music nonSilentBuffers=%u underruns=%u\n",audible,starved); }
    void mix(float* out,int n) {
        bool active=false;
        float level=volume.load()*.065f;
        if(queued<size_t(n) && gain>0 && target>0) ++starved;
        for(int i=0;i<n && queued;++i) {
            gain+=std::clamp(target-gain,-1.f/24000,1.f/48000);
            float value=ring[readPos]*gain*level;
            readPos=(readPos+1)%ring.size();
            --queued;
            out[i]=std::clamp(out[i]+value,-1.f,1.f);
            active|=std::abs(value)>.0001f;
        }
        audible+=active;
    }
};
}
