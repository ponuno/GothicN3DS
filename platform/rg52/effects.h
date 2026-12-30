#pragma once
#include "audio.h"
#include "score.h"
#include <SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace g3 {
class Effects final : public AudioOut {
    struct Voice {
        const i16* pcm=nullptr;
        u32 length=0,rate=0;
        double position=0;
        float left=0,right=0,pitch=1;
        bool loop=false;
    };
    std::array<Voice,AUDIO_MAX_CHANNELS> voices{};
    SDL_AudioDeviceID device=0;
    unsigned starts=0, audible=0;
    struct Lock {
        SDL_AudioDeviceID id;
        explicit Lock(SDL_AudioDeviceID d):id(d){ SDL_LockAudioDevice(id); }
        ~Lock(){ SDL_UnlockAudioDevice(id); }
    };
    static void mix(void* self,Uint8* dst,int bytes) {
        auto& mixer=*static_cast<Effects*>(self);
        auto* out=reinterpret_cast<float*>(dst);
        const int n=bytes/int(sizeof(float));
        std::fill_n(out,n,0.f);
        for(auto& v:mixer.voices) {
            if(!v.pcm) continue;
            const double step=v.rate*double(v.pitch)/48000.;
            for(int i=0;i+1<n;i+=2) {
                if(v.position>=v.length) {
                    if(!v.loop) { v.pcm=nullptr; break; }
                    v.position=std::fmod(v.position,double(v.length));
                }
                float value=v.pcm[size_t(v.position)]/32768.f;
                out[i]+=value*v.left;
                out[i+1]+=value*v.right;
                v.position+=step;
            }
        }
        bool active=false;
        for(int i=0;i<n;++i) {
            out[i]=std::clamp(out[i]*.5f,-1.f,1.f);
            active |= std::abs(out[i])>.0001f;
        }
        mixer.audible+=active;
        mixer.score.mix(out,n);
    }
public:
    Score score;
    void music(const std::string& track,int volume) {
        score.volume=std::clamp(volume,0,10);
        score.request(track,device);
    }
    bool open() {
        if(SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
        SDL_AudioSpec spec{};
        spec.freq=48000;
        spec.channels=2;
        spec.format=AUDIO_F32SYS;
        spec.samples=1024;
        spec.callback=mix;
        spec.userdata=this;
        device=SDL_OpenAudioDevice(nullptr,0,&spec,nullptr,0);
        if(!device) return false;
        SDL_PauseAudioDevice(device,0);
        std::printf("effects=%s\n",SDL_GetCurrentAudioDriver());
        return true;
    }
    ~Effects() override {
        score.close();
        if(device) SDL_CloseAudioDevice(device);
        std::printf("effects started=%u nonSilentBuffers=%u\n",starts,audible);
    }
    u32 channels() const override { return AUDIO_MAX_CHANNELS; }
    void* allocSamples(u32 n) override { return std::malloc(n); }
    void freeSamples(void* p) override {
        if(!p) return;
        Lock lock(device);
        for(auto& v:voices) if(v.pcm==p) v.pcm=nullptr;
        std::free(p);
    }
    void publishSamples(const void*,u32) override {}
    void start(u32 ch,const i16* pcm,u32 n,u32 hz,bool loop,float l,float r,float pitch) override {
        if(ch>=channels() || !n || !hz || !pcm) return;
        Lock lock(device);
        voices[ch]={pcm,n,hz,0,l,r,std::clamp(pitch,.01f,8.f),loop};
        if(starts==0)
            std::printf("audio: first start ch=%u rate=%u frames=%u loop=%d\n",ch,hz,n,int(loop));
        ++starts;
    }
    void set(u32 ch,float l,float r,float pitch) override {
        if(ch>=channels()) return;
        Lock lock(device);
        voices[ch].left=l;
        voices[ch].right=r;
        voices[ch].pitch=std::clamp(pitch,.01f,8.f);
    }
    void stop(u32 ch) override {
        Lock lock(device);
        if(ch<channels()) voices[ch].pcm=nullptr;
    }
    bool playing(u32 ch) override {
        Lock lock(device);
        return ch<channels() && voices[ch].pcm;
    }
};
}
