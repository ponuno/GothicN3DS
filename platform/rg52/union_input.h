#pragma once
#include "resources.h"
#include <miniz.h>
#include <sstream>

// Only map known actions to native handlers. Never execute archive-provided
// code, DLL entry points, or arbitrary emulated keyboard commands.
struct UnionInput {
    using Button = SDL_GameControllerButton;
    Button torch=SDL_CONTROLLER_BUTTON_RIGHTSTICK, skip=SDL_CONTROLLER_BUTTON_B;
    Button pause=SDL_CONTROLLER_BUTTON_A, speed=SDL_CONTROLLER_BUTTON_Y, back=SDL_CONTROLLER_BUTTON_B;
    Button previous=SDL_CONTROLLER_BUTTON_LEFTSHOULDER, next=SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;

    static Button button(const std::string& tag) {
        if (tag=="JOY_A") return SDL_CONTROLLER_BUTTON_A;
        if (tag=="JOY_B") return SDL_CONTROLLER_BUTTON_B;
        if (tag=="JOY_X") return SDL_CONTROLLER_BUTTON_X;
        if (tag=="JOY_Y") return SDL_CONTROLLER_BUTTON_Y;
        if (tag=="JOY_LB") return SDL_CONTROLLER_BUTTON_LEFTSHOULDER;
        if (tag=="JOY_RB") return SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
        if (tag=="JOY_RSTICK") return SDL_CONTROLLER_BUTTON_RIGHTSTICK;
        if (tag=="JOY_LSTICK") return SDL_CONTROLLER_BUTTON_LEFTSTICK;
        return SDL_CONTROLLER_BUTTON_INVALID;
    }

    int parse(std::istream& stream) {
        int mapped=0;
        std::string line,id;
        while (std::getline(stream,line)) {
            std::istringstream row(line);
            std::string key,tag,extra;
            if (!(row>>key)) continue;
            if (key=="KeyRecord" || key=="KeyDisable") id.clear();
            if (key=="Id") { row>>id; continue; }
            if (key!="Combination" || !(row>>tag)) continue;
            if (id=="InventoryCategoryHelp" && tag.back()==',' && row>>extra) {
                tag.pop_back();
                if (button(tag)!=SDL_CONTROLLER_BUTTON_INVALID && button(extra)!=SDL_CONTROLLER_BUTTON_INVALID) {
                    previous=button(tag); next=button(extra); ++mapped;
                }
                continue;
            }
            const Button b=button(tag);
            if (b==SDL_CONTROLLER_BUTTON_INVALID || row>>extra) continue;
            if (id=="Torch") torch=b;
            else if (id=="SkipDialogue") skip=b;
            else if (id=="CreditsSpeedUp") speed=b;
            else if (id=="CreditsPause") pause=b;
            else if (id=="CreditsBack") back=b;
            else continue;
            ++mapped;
        }
        return mapped;
    }

    void load() {
        for (auto file : {"ZUNIONMENU.D","ZUNIONTRIGGER.D","ZUNIONVOB.D","CONTROLS.GAMEPAD.OVERLAY"}) {
            try {
                const auto data=Resources::getFileData(file);
                std::printf("Union resource %s bytes=%zu crc32=%08lx\n",file,data.size(),
                            static_cast<unsigned long>(mz_crc32(0,data.data(),data.size())));
                if (std::string_view(file)=="CONTROLS.GAMEPAD.OVERLAY" && !data.empty()) {
                    std::istringstream input(std::string(data.begin(),data.end()));
                    std::printf("Archolos native gamepad mappings=%d\n",parse(input));
                }
            } catch (const std::exception& e) {
                std::fprintf(stderr,"Union resource %s: %s\n",file,e.what());
            }
        }
    }
};
