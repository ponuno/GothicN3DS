#include "port_engine.h"
#include "og_runtime.h"
#include "audio_host.h"
#include "effects.h"
#include "world/world.h"
#include "world/objects/npc.h"
#include "world/objects/item.h"
#include "game/gamesession.h"
#include "game/gamescript.h"
#include "game/inventory.h"
#include "game/questlog.h"
#include "og_ui.h"
#include "og_archolos.h"
#include <zenkit/addon/daedalus.hh>
#include <cctype>
#include "gfx_soft.h"
#include "settings.h"
#include <SDL.h>
#include "union_input.h"
#include "panel.h"
#ifdef G3DS_GLES
#include "gles.h"
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <sys/resource.h>

namespace {
using namespace PortEngine;
using namespace g3::gfx;

struct Pad {
    SDL_GameController* device = nullptr;
    bool centered[2]{};
    float rawAxes[4]{};
    bool useRaw=false;
    // On some RK3562 boots the driver stores a rail value as stick center.
    // Recover in this process only, leaving launcher and kernel settings alone.
    bool sampleRaw(bool probe) {
        std::ifstream file("/sys/devices/platform/joypad/calibration");
        const char* names[]={"x","y","rx","ry"};
        bool badCenter=false;
        for (int i=0;i<4;i++) {
            std::string line;
            char name[8]{};
            int raw,center,invert;
            if (!std::getline(file,line) ||
                std::sscanf(line.c_str(),"%7s raw=%d center=%d fixed=%*d neg=%*d pos=%*d deadzone=%*d max=%*d invert=%d",
                            name,&raw,&center,&invert)!=4 || std::string(name)!=names[i]) return false;
            badCenter |= center<900 || center>2800;
            float value=std::clamp((raw-1800)/1600.f,-1.f,1.f);
            rawAxes[i]=invert ? -value : value;
        }
        return !probe || badCenter;
    }
    unsigned held = 0, pressed = 0;
    int navX=0,navY=0;
    Uint32 nextNav=0;
    bool navPulse=false;
    ~Pad() { if (device) SDL_GameControllerClose(device); }
    bool down(SDL_GameControllerButton b) const { return held & (1u << b); }
    bool hit(SDL_GameControllerButton b) const { return pressed & (1u << b); }
    float axis(SDL_GameControllerAxis a) const {
        if ((!device && !useRaw) || !centered[a/2]) return 0;
        const float v = useRaw ? rawAxes[a] : SDL_GameControllerGetAxis(device, a) / 32768.f;
        return std::abs(v) < 0.18f ? 0.f : v;
    }
    bool poll() {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT || (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE))
                return false;
        }
        if (device && !SDL_GameControllerGetAttached(device)) {
            SDL_GameControllerClose(device);
            device = nullptr;
            centered[0]=centered[1]=false;
        }
        if (!device) {
            for (int i = 0; i < SDL_NumJoysticks() && !device; ++i)
                if (SDL_IsGameController(i)) device = SDL_GameControllerOpen(i);
            if (device) {
                useRaw=std::string(SDL_GameControllerName(device))=="r36s_Gamepad" && sampleRaw(true);
                std::printf("pad=%s rawFallback=%d\n", SDL_GameControllerName(device),useRaw);
            }
        }
        unsigned prev = held;
        held = 0;
        if (device) {
            if (useRaw && !sampleRaw(false)) {
                useRaw=false;
                centered[0]=centered[1]=false;
            }
            for (int stick=0;stick<2;++stick) {
                if (centered[stick]) continue;
                int x=SDL_GameControllerGetAxis(device,SDL_GameControllerAxis(stick*2));
                int y=SDL_GameControllerGetAxis(device,SDL_GameControllerAxis(stick*2+1));
                if (useRaw ? (std::abs(rawAxes[stick*2])<.18f && std::abs(rawAxes[stick*2+1])<.18f)
                           : (std::abs(x)<5900 && std::abs(y)<5900)) {
                    centered[stick]=true;
                    std::printf("stick %d centered\n",stick);
                }
            }
            for (int i = 0; i < SDL_CONTROLLER_BUTTON_MAX; ++i)
                if (SDL_GameControllerGetButton(device, SDL_GameControllerButton(i))) held |= 1u << i;
        }
        pressed = held & ~prev;
        const float ax=axis(SDL_CONTROLLER_AXIS_LEFTX), ay=axis(SDL_CONTROLLER_AXIS_LEFTY);
        const int x=std::abs(ax)>.55f && std::abs(ax)>std::abs(ay) ? (ax>0 ? 1 : -1) : 0;
        const int y=!x && std::abs(ay)>.55f ? (ay>0 ? 1 : -1) : 0;
        const auto now=SDL_GetTicks();
        const bool changed=x!=navX || y!=navY;
        navPulse=(x || y) && (changed || Sint32(now-nextNav)>=0);
        if(navPulse) nextNav=now+(changed ? 350 : 135);
        navX=x; navY=y;
        return !(down(SDL_CONTROLLER_BUTTON_START) && down(SDL_CONTROLLER_BUTTON_BACK));
    }
};

bool step(OpenGothicRuntime& game, const Pad& pad, const UnionInput& bindings, unsigned ms) {
    OpenGothicMenuInput menu{};
    menu.up = pad.hit(SDL_CONTROLLER_BUTTON_DPAD_UP);
    menu.down = pad.hit(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
    menu.left = pad.hit(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
    menu.right = pad.hit(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
    if(pad.navPulse && (game.uiPageOpen() || game.startMenuActive() || game.menuOpen())) {
        menu.left |= pad.navX<0; menu.right |= pad.navX>0;
        menu.up |= pad.navY<0; menu.down |= pad.navY>0;
    }
    menu.confirm = pad.hit(SDL_CONTROLLER_BUTTON_A);
    menu.rename = pad.hit(SDL_CONTROLLER_BUTTON_X);
    menu.back = pad.hit(SDL_CONTROLLER_BUTTON_B);
    menu.close = pad.hit(SDL_CONTROLLER_BUTTON_START);
    // The host runtime's subtitle-only intro has no video frames. Dismiss
    // it after the runtime's skip guard, before processing gameplay input.
    if (game.videoActive()) {
        OpenGothicInput skip{};
        skip.panel.confirm=true;
        game.tick(ms,skip);
        return true;
    }
    if (game.creditsActive()) {
        OpenGothicInput credits{};
        credits.panel.assign=pad.hit(bindings.pause);
        credits.panel.nextTab=pad.down(bindings.speed);
        credits.panel.back=pad.hit(bindings.back) || menu.close;
        credits.panel.up=menu.up;
        credits.panel.down=menu.down;
        game.tick(ms,credits);
        return true;
    }
    if (game.startMenuActive() && !game.videoActive()) {
        if (game.startMenuInput(menu) == OpenGothicStartMenuResult::Exit) return false;
        game.tick(ms);
        return true;
    }
    if (game.menuOpen()) return game.menuInput(menu) != OpenGothicMenuResult::Exit;
    if (menu.close && !game.videoActive()) {
        game.openMenu();
        return true;
    }
    OpenGothicInput in{};
    in.panel.select = pad.hit(SDL_CONTROLLER_BUTTON_BACK);
    in.panel.selectHeld = pad.down(SDL_CONTROLLER_BUTTON_BACK);
    for(int stick=0;stick<2;++stick) {
        const float x=pad.axis(SDL_GameControllerAxis(2*stick));
        const float y=-pad.axis(SDL_GameControllerAxis(2*stick+1));
        if(x*x+y*y<.4f*.4f) continue;
        in.panel.radialSlot=(int(std::lround(std::atan2(x,y)*g3::QUICK_SLOTS/6.2831853f))+g3::QUICK_SLOTS)%g3::QUICK_SLOTS;
        break;
    }
    in.panel.quickMenu = pad.hit(SDL_CONTROLLER_BUTTON_LEFTSTICK);
    in.panel.up = menu.up;
    in.panel.down = menu.down;
    in.panel.left = menu.left;
    in.panel.right = menu.right;
    in.panel.confirm = menu.confirm;
    in.panel.back = menu.back;
    in.panel.prevTab = pad.hit(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
    in.panel.nextTab = pad.hit(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
    in.panel.assign = pad.hit(SDL_CONTROLLER_BUTTON_X);
    in.panel.drop = pad.hit(SDL_CONTROLLER_BUTTON_Y);
    if (game.uiPage()==g3::InventoryPanel::PAGE_DIALOG)
        in.panel.back=pad.hit(bindings.skip);
    if (game.uiPage()==g3::InventoryPanel::PAGE_INVENTORY) {
        in.panel.prevTab=pad.hit(bindings.previous);
        in.panel.nextTab=pad.hit(bindings.next);
    }
    in.panel.torch=!game.uiPageOpen() && !in.panel.select && pad.hit(bindings.torch);
    if (in.panel.select && !game.uiPageOpen()) {
        in.panel.prevTab |= pad.down(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
        in.panel.nextTab |= pad.down(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
        in.panel.quickMenu |= pad.down(SDL_CONTROLLER_BUTTON_Y);
    }
    if (!game.uiPageOpen() && !in.panel.select && !in.panel.quickMenu && !in.panel.torch) {
        in.moveX = pad.axis(SDL_CONTROLLER_AXIS_LEFTX);
        in.moveY = -pad.axis(SDL_CONTROLLER_AXIS_LEFTY);
        in.lookX = pad.axis(SDL_CONTROLLER_AXIS_RIGHTX);
        in.lookY = -pad.axis(SDL_CONTROLLER_AXIS_RIGHTY);
        if (pad.down(SDL_CONTROLLER_BUTTON_A)) in.buttons |= OGButton_Action;
        if (pad.down(SDL_CONTROLLER_BUTTON_B)) in.buttons |= OGButton_Jump;
        if (pad.down(SDL_CONTROLLER_BUTTON_X)) in.buttons |= OGButton_Weapon;
        if (pad.down(SDL_CONTROLLER_BUTTON_Y)) in.buttons |= OGButton_Parade;
        if (pad.down(SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) in.buttons |= OGButton_Cycle;
        if (pad.down(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) in.buttons |= OGButton_Focus;
        if (!pad.centered[0] || !pad.centered[1]) {
            const float dx=int(pad.down(SDL_CONTROLLER_BUTTON_DPAD_RIGHT))-int(pad.down(SDL_CONTROLLER_BUTTON_DPAD_LEFT));
            const float dy=int(pad.down(SDL_CONTROLLER_BUTTON_DPAD_UP))-int(pad.down(SDL_CONTROLLER_BUTTON_DPAD_DOWN));
            if (pad.down(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) {
                in.buttons &= ~OGButton_Focus;
                in.lookX=dx; in.lookY=dy;
            } else if (dx || dy) {
                in.moveX=dx; in.moveY=dy;
            }
        } else {
            if (pad.down(SDL_CONTROLLER_BUTTON_DPAD_UP)) in.buttons |= OGButton_DpadUp;
            if (pad.down(SDL_CONTROLLER_BUTTON_DPAD_DOWN)) in.buttons |= OGButton_DpadDown;
            if (pad.down(SDL_CONTROLLER_BUTTON_DPAD_LEFT)) in.buttons |= OGButton_DpadLeft;
            if (pad.down(SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) in.buttons |= OGButton_DpadRight;
        }
    }
    game.tick(ms, in);
    return true;
}

size_t findExtItem(GameScript& script) {
    auto& vm = script.getVm();
    for (auto& s : vm.symbols()) {
        if (s.type() != zenkit::DaedalusDataType::INSTANCE) continue;
        const std::string n = s.name();
        if (n.rfind("IT", 0) == 0 && n.find("GOLD") == std::string::npos)
            return s.index();
    }
    return size_t(-1);
}

void storyState(OpenGothicRuntime& game, const char* stage) {
    auto& script=game.world()->script();
    auto* mission=script.getVm().find_symbol_by_name("MIS_Q101");
    const auto& log=script.questLog();
    size_t entries=0;
    for(size_t i=0;i<log.questCount();++i) entries+=log.quest(i).entry.size();
    const auto p=game.player()->position();
    std::printf("story-state %s MIS_Q101=%d topics=%zu entries=%zu xyz=%.1f,%.1f,%.1f\n",
                stage,mission && mission->type()==zenkit::DaedalusDataType::INT ? mission->get_int() : -999,
                log.questCount(),entries,p.x,p.y,p.z);
}

int run(SDL_Window* window, SDL_Renderer* renderer, SDL_Texture* screen, int limit) {
    Pad pad;
    g3::HostAudio audio;
    g3::Effects effects;
    if (effects.open()) setAudioOut(&effects);
    else {
        std::fprintf(stderr,"audio unavailable: %s\n",SDL_GetError());
        setAudioOut(&audio);
    }
    struct ResetAudio { ~ResetAudio(){ setAudioOut(nullptr); } } resetAudio;
    OpenGothicConfig cfg;
    cfg.pakPath = "data.pak";
    cfg.legacyPakPath = "legacy.pak";
    cfg.uiPakPath = "legacy.pak";
    cfg.settingsPath = "rg52-settings.bin";
    const bool testSave=limit && std::getenv("RG52_FIXED") && std::getenv("RG52_STORY_TEST") &&
                        std::getenv("RG52_SAVE_TEST");
    if(testSave) {
        // Never reuse an existing directory or touch a player's quicksave.
        if(!std::filesystem::create_directory("rg52-save-test")) return 5;
        cfg.settingsPath="rg52-save-test/rg52-settings.bin";
    }
    const bool testExt = limit && std::getenv("RG52_FIXED") && std::getenv("RG52_EXT_TEST");
    const bool extSave = testExt && std::getenv("RG52_EXT_SAVE");
    const bool extLoad = testExt && std::getenv("RG52_EXT_LOAD");
    if (testExt) {
        if (extSave) {
            std::error_code ec;
            std::filesystem::remove_all("rg52-ext-save", ec);
            if (!std::filesystem::create_directory("rg52-ext-save")) {
                std::printf("ext: cannot create save directory\n");
                return 5;
            }
        }
        cfg.settingsPath = "rg52-ext-save/rg52-settings.bin";
    }
    cfg.collisionDir = "collision";
    cfg.tempParent = "cache";
    cfg.modIni = "Gothic.ini";
    std::string world;
    std::ifstream("world.txt") >> world;
    // This VFS has Gothic.ini but no mod INI: the engine fallback NEWWORLD.ZEN
    // is absent. New Game begins on the mainland.
    if (!world.empty() && world != "ARCHOLOS_ISLAND.ZEN" && world != "ARCHOLOS_MAINLAND.ZEN") {
        std::fprintf(stderr,"Unsupported test map: %s\n",world.c_str());
        return 2;
    }
    cfg.world = world.empty() ? "ARCHOLOS_MAINLAND.ZEN" : world.c_str();
    cfg.startMenu = world.empty();
    std::printf("loading=%s\n",cfg.world);
    std::error_code ec;
    std::filesystem::create_directories(cfg.tempParent,ec);
    if (ec) {
        std::fprintf(stderr,"cache: %s\n",ec.message().c_str());
        return 2;
    }
    OpenGothicRuntime game;
    std::string err;
    if (!game.start(cfg, &err)) {
        std::fprintf(stderr, "start failed: %s\n", err.c_str());
        return 2;
    }
    UnionInput bindings;
    bindings.load();
    if (const char* value = std::getenv("RG52_DRAW_METRES")) {
        game.settings().drawMetres = std::clamp(std::atoi(value),40,200);
        game.applySettings();
    }
    std::printf("started npcs=%u hero=%d menu=%d distance=%um\n", game.world()?unsigned(game.world()->npcCount()):0u, game.player()!=nullptr, game.startMenuActive(),
                unsigned(game.settings().drawMetres));
    const char* fpsSetting=std::getenv("RG52_FPS");
    const bool fast=fpsSetting ? std::string(fpsSetting)=="60" : std::filesystem::exists("60fps.flag");
    const unsigned target=fast ? 60 : 30;
    std::printf("target=%u fps\n",target);
    std::vector<Uint32> intervals;
    Uint32 last = SDL_GetTicks(), since = last, update = 0, draw = 0, count = 0;
    const Uint32 start=last;
    Pad neutral;
    const bool fixed=limit && std::getenv("RG52_FIXED");
    const bool testUi=fixed && std::getenv("RG52_UI_TEST");
    const bool testUnion=fixed && std::getenv("RG52_UNION_TEST") && !game.startMenuActive();
    const bool testStory=fixed && std::getenv("RG52_STORY_TEST") && !game.startMenuActive();
    bool sawDialog=false;
    bool saved=false,restored=false;
    int freeFrames=0;
    int extStage=0, extTimer=0, extTries=0, extFreeFrames=0;
    int extCatBefore=-1;
    bool extSawDialog=false, extDone=false;
    Npc* extTrader=nullptr;
    size_t extItemId=size_t(-1), extMoney=size_t(-1);
    size_t extGoldBefore=0, extBuyGoldBefore=0, extBuyCountBefore=0, extSellGoldBefore=0;
    size_t extSaveItems=0, extSaveGold=0;
    std::string extItemName;
    for (int frame = 0; !limit || frame < limit; ++frame) {
        if (!pad.poll()) break;
        const Uint32 now = SDL_GetTicks();
        if (frame && limit) intervals.push_back(now-last);
        const auto fixedStep=1000u*(frame%3+1)/target-1000u*(frame%3)/target;
        const auto dt = frame && !limit ? std::clamp(now-last, 1u, 100u) : fixedStep;
        last = now;
        audio.advance(dt * 0.001f);
        if (testUi) {
            neutral.pressed=0;
            if (frame==10 || frame==30 || frame==50) neutral.pressed=1u<<SDL_CONTROLLER_BUTTON_BACK;
            if (frame==14) neutral.pressed=1u<<SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
            if (frame==22) neutral.pressed=1u<<SDL_CONTROLLER_BUTTON_LEFTSHOULDER;
            if (frame==30) neutral.pressed |= 1u<<SDL_CONTROLLER_BUTTON_LEFTSHOULDER;
            if (frame==32 || frame==34 || frame==36 || frame==38 || frame==40)
                neutral.pressed=1u<<SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
            if (frame==42) neutral.pressed=1u<<SDL_CONTROLLER_BUTTON_DPAD_DOWN;
            if (frame==50) neutral.pressed |= 1u<<SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
            if (frame==70) neutral.pressed=1u<<SDL_CONTROLLER_BUTTON_LEFTSTICK;
            neutral.useRaw=true;
            neutral.centered[0]=true;
            neutral.rawAxes[0]=frame==72 ? .95106f : 0.f;
            neutral.rawAxes[1]=frame==72 ? .30902f : 0.f;
            if (frame%20==5 && frame>10) neutral.pressed=1u<<SDL_CONTROLLER_BUTTON_B;
        }
        if (testUnion) {
            neutral.pressed=neutral.held=0;
            if (frame==10) neutral.pressed=1u<<bindings.torch;
            if (frame==35) std::printf("credits open=%d\n",game.openCredits());
            if (game.creditsActive()) {
                if (frame==40 || frame==52) neutral.pressed=1u<<bindings.pause;
                if (frame>=54 && frame<70) neutral.held=1u<<bindings.speed;
                if (frame==70) neutral.pressed=1u<<bindings.back;
            }
            if (frame==71) std::printf("credits closed=%d\n",!game.creditsActive());
        }
        if (testStory && game.player()) {
            if(frame==0) storyState(game,"initial");
            neutral.pressed=neutral.held=0;
            const bool dialog=game.uiPage()==g3::InventoryPanel::PAGE_DIALOG;
            sawDialog |= dialog;
            if (dialog && frame%12==0)
                neutral.pressed=1u<<(frame%60 ? bindings.skip : SDL_CONTROLLER_BUTTON_A);
            if (sawDialog && !game.uiPageOpen() && !game.world()->isCutsceneLock() && !game.videoActive()) {
                if (++freeFrames>15 && freeFrames<=45) neutral.held=1u<<SDL_CONTROLLER_BUTTON_DPAD_UP;
            } else freeFrames=0;
            if (freeFrames==15 && !saved) {
                storyState(game,"after-dialog");
                if(testSave) {
                    if(!game.quickSave()) return 6;
                    saved=true;
                }
            }
            if(testSave && saved && !restored && freeFrames==90) {
                storyState(game,"before-load");
                if(!game.quickLoad() || !game.world() || !game.player()) return 7;
                restored=true;
                storyState(game,"after-load");
            }
            if(frame==limit-1) storyState(game,"final");
            if (frame%60==0 || freeFrames==15 || freeFrames==46) {
                const auto p=game.player()->position();
                std::printf("story frame=%d dialog=%d lock=%d free=%d xyz=%.1f,%.1f,%.1f\n",
                            frame,dialog,game.world()->isCutsceneLock(),freeFrames,p.x,p.y,p.z);
            }
        }
        if (testExt && !extDone && game.player()) {
            neutral.pressed = 0;
            neutral.held = 0;
            const bool extDialog = game.uiPage() == g3::InventoryPanel::PAGE_DIALOG;
            extSawDialog |= extDialog;
            if (frame < 260 && (frame % 30 == 0))
                std::printf("extdbg frame=%d stage=%d dialog=%d saw=%d uiOpen=%d lock=%d video=%d\n",
                            frame, extStage, int(extDialog), int(extSawDialog), int(game.uiPageOpen()),
                            int(game.world() && game.world()->isCutsceneLock()), int(game.videoActive()));
            if (extDialog && frame % 12 == 0) {
                neutral.pressed = 1u << (frame % 60 ? bindings.skip : SDL_CONTROLLER_BUTTON_A);
            } else if (extSawDialog && !game.world()->isCutsceneLock() && !game.videoActive() &&
                       (extStage != 0 || !game.uiPageOpen())) {
                if (extLoad) {
                    if (extStage == 0) {
                        const bool ok = game.quickLoad();
                        std::printf("ext load call ok=%d\n", int(ok));
                        std::string expWorld, expItem;
                        double ex = 0, ey = 0, ez = 0;
                        size_t expGold = 0, expItems = 0;
                        {
                            std::ifstream sf("rg52-ext-save/state.txt");
                            std::string l;
                            while (std::getline(sf, l)) {
                                if (l.rfind("world=", 0) == 0) expWorld = l.substr(6);
                                else if (l.rfind("xyz=", 0) == 0) std::sscanf(l.c_str() + 4, "%lf,%lf,%lf", &ex, &ey, &ez);
                                else if (l.rfind("gold=", 0) == 0) expGold = size_t(std::strtoull(l.c_str() + 5, nullptr, 10));
                                else if (l.rfind("items=", 0) == 0) expItems = size_t(std::strtoull(l.c_str() + 6, nullptr, 10));
                                else if (l.rfind("item=", 0) == 0) expItem = l.substr(5);
                            }
                        }
                        World* lw = game.world();
                        Npc* lh = game.player();
                        const std::string actual = lw ? std::string(lw->name()) : std::string();
                        size_t gold = lh ? lh->inventory().goldCount() : 0;
                        size_t items = 0;
                        if (lh && !expItem.empty()) {
                            if (auto* sym = lw->script().getVm().find_symbol_by_name(expItem))
                                items = lh->inventory().itemCount(sym->index());
                        }
                        double dist = 99999.0;
                        if (lh) {
                            const auto p = lh->position();
                            dist = std::sqrt((p.x - ex) * (p.x - ex) + (p.y - ey) * (p.y - ey) + (p.z - ez) * (p.z - ez));
                        }
                        const bool matched = ok && !actual.empty() && (expWorld.empty() || actual == expWorld) &&
                                             gold == expGold && items == expItems && dist < 5.0;
                        const auto lp = lh ? lh->position() : Tempest::Vec3 {};
                        std::printf("ext loaded world=%s player=%d gold=%zu items=%zu dist=%.2f compare=%d xyz=%.1f,%.1f,%.1f exp=%.1f,%.1f,%.1f\n",
                                    actual.c_str(), int(lh != nullptr), gold, items, dist, int(matched),
                                    lp.x, lp.y, lp.z, ex, ey, ez);
                        extDone = true;
                    }
                } else if (extStage == 0) {
                    if (!game.uiPageOpen()) {
                        neutral.pressed = 1u << SDL_CONTROLLER_BUTTON_BACK;
                        extStage = 1;
                        extTimer = 8;
                    }
                } else if (extStage == 1) {
                    if (--extTimer <= 0) {
                        const bool invOpen = game.uiPageOpen() && game.uiPage() == g3::InventoryPanel::PAGE_INVENTORY;
                        size_t invItems = game.player() ? game.player()->inventory().goldCount() : 0;
                        std::printf("ext inventory open=%d page=%u gold=%zu\n", int(invOpen), game.uiPage(), invItems);
                        if (World* w = game.world()) extCatBefore = w->script().inventoryScriptCategory();
                        neutral.pressed = 1u << SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
                        extStage = 101;
                        extTimer = 5;
                    }
                } else if (extStage == 101) {
                    if (--extTimer <= 0) {
                        World* w = game.world();
                        GameScript* sc = w ? &w->script() : nullptr;
                        const size_t cats = sc ? sc->inventoryCategoryNames().size() : 0;
                        const int after = sc ? sc->inventoryScriptCategory() : -1;
                        std::string catName;
                        if (sc && after >= 0 && size_t(after) < cats) catName = sc->inventoryCategoryNames()[size_t(after)];
                        std::printf("ext inventory category before=%d after=%d count=%zu name=%s\n",
                                    extCatBefore, after, cats, catName.c_str());
                        neutral.pressed = 1u << SDL_CONTROLLER_BUTTON_B;
                        extStage = 2;
                        extTimer = 5;
                    }
                } else if (extStage == 2) {
                    if (--extTimer <= 0 && !game.uiPageOpen()) {
                        World* w = game.world();
                        GameSession* sess = game.session();
                        Npc* hero = game.player();
                        GameScript& script = w->script();
                        extMoney = script.goldId() ? script.goldId()->index() : size_t(-1);
                        extItemId = size_t(-1);
                        for (uint32_t i = w->npcCount(); i > 0; --i) {
                            Npc* n = w->npcById(i - 1);
                            if (n != nullptr && n != hero && !n->isPlayer() && !n->isDown()) {
                                extTrader = n;
                                break;
                            }
                        }
                        if (extTrader != nullptr) {
                            for (auto it = extTrader->inventory().iterator(Inventory::T_Inventory); it.isValid(); ++it) {
                                if (it->clsId() == extMoney) continue;
                                const Item* item = it.operator->();
                                if (item != nullptr && item->cost() > 0) { extItemId = item->clsId(); break; }
                            }
                        }
                        if (extItemId == size_t(-1) && hero != nullptr) {
                            for (auto it = hero->inventory().iterator(Inventory::T_Inventory); it.isValid(); ++it) {
                                if (it->clsId() == extMoney) continue;
                                const Item* item = it.operator->();
                                if (item != nullptr && item->cost() > 0) { extItemId = item->clsId(); break; }
                            }
                        }
                        if (extItemId == size_t(-1)) extItemId = findExtItem(script);
                        if (extItemId == size_t(-1) || extMoney == size_t(-1) || extTrader == nullptr || sess == nullptr) {
                            std::printf("ext trade setup ok=0 item=%zu money=%zu trader=%d\n",
                                        extItemId, extMoney, int(extTrader != nullptr));
                            extDone = true;
                        } else {
                            if (auto* sym = script.getVm().find_symbol_by_index(uint32_t(extItemId)))
                                extItemName = sym->name();
                            extTrader->clearInventory();
                            extTrader->addItem(extItemId, 1);
                            hero->addItem(extMoney, 100000);
                            extGoldBefore = hero->inventory().goldCount();
                            Item* sample = extTrader->getItem(extItemId);
                            const long cost = sample ? long(sample->cost()) : 0;
                            const bool ok = game.ui() && game.ui()->beginTrade(*extTrader);
                            const std::string traderName(extTrader->displayName());
                            std::printf("ext trade begin ok=%d trader=%s item=%zu name=%s cost=%ld gold=%zu\n",
                                        int(ok), traderName.c_str(), extItemId, extItemName.c_str(), cost, extGoldBefore);
                            extStage = 3;
                            extTimer = 2;
                        }
                    }
                } else if (extStage == 3) {
                    if (--extTimer <= 0) {
                        extBuyGoldBefore = game.player()->inventory().goldCount();
                        extBuyCountBefore = game.player()->inventory().itemCount(extItemId);
                        neutral.pressed = 1u << SDL_CONTROLLER_BUTTON_X;
                        extStage = 4;
                        extTimer = 2;
                    }
                } else if (extStage == 4) {
                    if (--extTimer <= 0) {
                        Npc* hero = game.player();
                        const size_t goldAfter = hero->inventory().goldCount();
                        const size_t countAfter = hero->inventory().itemCount(extItemId);
                        const bool ok = countAfter > extBuyCountBefore && goldAfter <= extBuyGoldBefore;
                        std::printf("ext trade buy ok=%d gold=%zu->%zu item=%zu->%zu trading=%d\n",
                                    int(ok), extBuyGoldBefore, goldAfter, extBuyCountBefore, countAfter,
                                    int(game.ui() && game.ui()->trading()));
                        hero->clearInventory();
                        hero->addItem(extMoney, 100000);
                        hero->addItem(extItemId, 1);
                        extTrader->addItem(extMoney, 100000);
                        extSellGoldBefore = hero->inventory().goldCount();
                        neutral.pressed = 1u << SDL_CONTROLLER_BUTTON_LEFTSHOULDER;
                        extStage = 5;
                        extTimer = 2;
                    }
                } else if (extStage == 5) {
                    if (--extTimer <= 0) {
                        neutral.pressed = 1u << SDL_CONTROLLER_BUTTON_X;
                        extStage = 6;
                        extTimer = 2;
                    }
                } else if (extStage == 6) {
                    if (--extTimer <= 0) {
                        const size_t goldAfter = game.player()->inventory().goldCount();
                        if (goldAfter > extSellGoldBefore) {
                            std::printf("ext trade sell ok=1 gold=%zu->%zu\n", extSellGoldBefore, goldAfter);
                            neutral.pressed = 1u << SDL_CONTROLLER_BUTTON_B;
                            extStage = 7;
                            extTimer = 3;
                        } else if (++extTries < 8) {
                            neutral.pressed = 1u << SDL_CONTROLLER_BUTTON_DPAD_RIGHT;
                            extStage = 5;
                            extTimer = 1;
                        } else {
                            std::printf("ext trade sell ok=0 gold=%zu->%zu\n", extSellGoldBefore, goldAfter);
                            neutral.pressed = 1u << SDL_CONTROLLER_BUTTON_B;
                            extStage = 7;
                            extTimer = 3;
                        }
                    }
                } else if (extStage == 7) {
                    if (--extTimer <= 0) {
                        const bool ended = game.ui() && !game.ui()->trading();
                        std::printf("ext trade end ok=%d page=%u\n", int(ended), game.uiPage());
                        if (GameSession* sess = game.session()) {
                            sess->changeWorld("ARCHOLOS_ISLAND.ZEN", "");
                            std::printf("ext world request ARCHOLOS_ISLAND.ZEN\n");
                            extStage = 8;
                            extTimer = 0;
                        } else {
                            extDone = true;
                        }
                    }
                } else if (extStage == 8) {
                    World* w = game.world();
                    if (w != nullptr && w->player() != nullptr) {
                        std::string wn(w->name());
                        for (char& c : wn) c = char(std::tolower(static_cast<unsigned char>(c)));
                        if (wn.find("island") != std::string::npos) {
                            if (++extTimer >= 12) {
                                Npc* hero = w->player();
                                if (hero != nullptr) hero->addItem(extItemId, 1);
                                extSaveGold = hero ? hero->inventory().goldCount() : 0;
                                extSaveItems = hero ? hero->inventory().itemCount(extItemId) : 0;
                                const auto pos = hero ? hero->position() : Tempest::Vec3 {};
                                std::printf("ext world change ok=1 world=%s xyz=%.1f,%.1f,%.1f gold=%zu items=%zu npcs=%u\n",
                                            w->name().data(), pos.x, pos.y, pos.z, extSaveGold, extSaveItems, unsigned(w->npcCount()));
                                if (extSave) {
                                    FILE* f = std::fopen("rg52-ext-save/state.txt", "wb");
                                    if (f) {
                                        std::fprintf(f, "world=%s\nxyz=%.1f,%.1f,%.1f\ngold=%zu\nitems=%zu\nitem=%s\n",
                                                     w->name().data(), pos.x, pos.y, pos.z, extSaveGold, extSaveItems, extItemName.c_str());
                                        std::fclose(f);
                                    }
                                    const bool savedOk = game.quickSave();
                                    std::printf("ext save ok=%d world=%s\n", int(savedOk), w->name().data());
                                }
                                extDone = true;
                            }
                        }
                    }
                }
            }
            if (extDone) {
                std::fflush(stdout);
                break;
            }
        }

        if (!step(game, fixed ? neutral : pad, bindings, dt)) break;
        if(testStory && frame==300 && std::getenv("RG52_SLEEP_TEST")) {
            auto* world=game.world();
            auto* attr=world->script().getVm().find_symbol_by_name("C_NPC.ATTRIBUTE");
            unsigned asleep=0,passed=0;
            for(uint32_t i=0;i<world->npcCount();++i) {
                auto* n=world->npcById(i);
                if(!n || !n->rgTicket.set) continue;
                ++asleep;
                if(asleep>3) continue;
                auto* set=n->rgTicket.set;
                auto index=n->rgTicket.slot;
                if(asleep==1 && attr) {
                    auto& h=n->handle();
                    attr->set_int(h.attribute[0],0,&h);
                } else if(asleep==2) n->setPosition(n->position());
                else if(asleep==3) PortEngine::NpcSchedule::Ticket::changed(&n->legacyPose());
                if(!n->rgTicket.set && set->next(index)==index) ++passed;
            }
            std::printf("sleep test asleep=%u vm/position/pose=%u/3\n",asleep,passed);
            if(passed!=3) return 18;
        }
        const auto overrideTrack=g3::og::musicOverrideSnapshot();
        std::string track;
        if(game.startMenuActive()) track="02";
        else if(overrideTrack.active)
            track=g3::og::musicTrackStem(overrideTrack.trackFile,overrideTrack.trackName);
        else if(auto* w=game.world()) track=w->sound()->zoneTrack;
        effects.music(track,game.settings().musicVolume);
        const Uint32 beginDraw = SDL_GetTicks();
        update += beginDraw-now;
        if (!game.render(frame & 1)) return 3;
        draw += SDL_GetTicks()-beginDraw;
        const auto* fb = softFramebuffer();
#ifndef G3DS_GLES
        if (SDL_UpdateTexture(screen, nullptr, fb, SCREEN_W*4) ||
            SDL_RenderClear(renderer) || SDL_RenderCopy(renderer, screen, nullptr, nullptr)) return 4;
#endif
#ifdef G3DS_GLES
        int width,height;
        SDL_GL_GetDrawableSize(window,&width,&height);
        gpu::present(width,height);
        SDL_GL_SwapWindow(window);
        if (auto error=glGetError()) {
            std::fprintf(stderr,"GLES frame %d error 0x%x\n",frame,error);
            return 6;
        }
        const unsigned triangles=softStats().trianglesSubmitted;
#else
        SDL_RenderPresent(renderer);
        const unsigned triangles=softStats().trianglesRasterised;
#endif
        if ((testUi || testUnion) && frame%20==19) {
#ifdef G3DS_GLES
            gpu::readFrame();
#endif
            char file[48];
            std::snprintf(file,sizeof(file),"%s-%d.bmp",testUnion ? "union" : "gamepad",frame+1);
            std::printf("UI test %s open=%d page=%u\n",file,game.uiPageOpen(),game.uiPage());
            auto* image=SDL_CreateRGBSurfaceWithFormatFrom(const_cast<Uint8*>(fb),SCREEN_W,SCREEN_H,32,SCREEN_W*4,SDL_PIXELFORMAT_RGBA32);
            if (image) { SDL_SaveBMP(image,file); SDL_FreeSurface(image); }
        }
        if (limit && frame == limit-1) {
            if(!intervals.empty()){
                std::sort(intervals.begin(),intervals.end());
                std::printf("interval median=%ums p95=%ums worst=%ums\n",intervals[intervals.size()/2],
                            intervals[intervals.size()*95/100],intervals.back());
            }
            std::printf("total=%d average=%.2f fps axes=%.2f,%.2f,%.2f,%.2f\n",limit,
                        limit*1000./std::max(1u,SDL_GetTicks()-start),
                        pad.axis(SDL_CONTROLLER_AXIS_LEFTX),pad.axis(SDL_CONTROLLER_AXIS_LEFTY),
                        pad.axis(SDL_CONTROLLER_AXIS_RIGHTX),pad.axis(SDL_CONTROLLER_AXIS_RIGHTY));
#ifdef G3DS_GLES
            gpu::readFrame();
#endif
            if (std::getenv("RG52_CAPTURE")) {
                auto* image=SDL_CreateRGBSurfaceWithFormatFrom(const_cast<Uint8*>(fb),SCREEN_W,SCREEN_H,32,SCREEN_W*4,SDL_PIXELFORMAT_RGBA32);
                if (image) { SDL_SaveBMP(image,"capture.bmp"); SDL_FreeSurface(image); }
            }
            unsigned lit = 0;
            for (int i=0; i<SCREEN_W*SCREEN_H*4; i+=4) lit += !!(fb[i]|fb[i+1]|fb[i+2]);
            std::printf("frame=%d nonblack=%u triangles=%u\n", frame+1, lit,triangles);
            if (!lit || (!game.startMenuActive() && !game.player())) return 5;
        }
        ++count;
        const Uint32 end = SDL_GetTicks();
        if (end-since >= 3000 || (limit && frame+1==limit)) {
            rusage usage{};
            getrusage(RUSAGE_SELF,&usage);
            std::printf("fps=%.1f tick=%.1fms render=%.1fms peak=%ldKiB triangles=%u\n",
                        count*1000./std::max(1u,end-since),double(update)/count,double(draw)/count,
                        usage.ru_maxrss,triangles);
            since=end;
            count=update=draw=0;
        }
        if (end-now < 1000/target) SDL_Delay(1000/target-(end-now));
    }
    return 0;
}
}

int main(int argc, char** argv) {
    std::setvbuf(stdout,nullptr,_IOLBF,0);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER)) {
        std::fprintf(stderr,"SDL init: %s\n",SDL_GetError());
        return 1;
    }
    SDL_ShowCursor(SDL_DISABLE);
#ifdef G3DS_GLES
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,0);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE,8);
    auto* window=SDL_CreateWindow("Archolos",0,0,1280,720,SDL_WINDOW_FULLSCREEN_DESKTOP|SDL_WINDOW_OPENGL);
    auto ctx=window ? SDL_GL_CreateContext(window) : nullptr;
    int result=1;
    if(ctx && g3::gfx::init()){
        SDL_GL_SetSwapInterval(1);
        glBindFramebuffer(GL_FRAMEBUFFER,0);
        glClearColor(.035f,.04f,.05f,1);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_SCISSOR_TEST);
        glScissor(600,358,80,4);
        glClearColor(.85f,.7f,.4f,1);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
        SDL_GL_SwapWindow(window);
        result=run(window,nullptr,nullptr,argc>1 ? std::atoi(argv[1]) : 0);
        g3::gfx::shutdown();
    }else std::fprintf(stderr,"GLES init: %s\n",SDL_GetError());
    if(ctx) SDL_GL_DeleteContext(ctx);
#else
    auto* window = SDL_CreateWindow("Archolos",0,0,1280,720,SDL_WINDOW_FULLSCREEN_DESKTOP);
    auto* renderer = window ? SDL_CreateRenderer(window,-1,0) : nullptr;
    auto texture = [&](Uint32 format,int w,int h) {
        return renderer ? SDL_CreateTexture(renderer,format,SDL_TEXTUREACCESS_STREAMING,w,h) : nullptr;
    };
    auto* screen = texture(SDL_PIXELFORMAT_RGBA32,SCREEN_W,SCREEN_H);
    int result = 1;
    if (screen && !SDL_RenderSetLogicalSize(renderer,SCREEN_W,SCREEN_H) && g3::gfx::init()) {
        SDL_RendererInfo info{};
        SDL_GetRendererInfo(renderer,&info);
        std::printf("video=%s renderer=%s pads=%d\n",SDL_GetCurrentVideoDriver(),info.name,SDL_NumJoysticks());
        SDL_RenderClear(renderer);
        // Show an hourglass during the first unpack, before any game UI is available.
        SDL_SetRenderDrawColor(renderer,218,180,104,255);
        for (int i=0; i<=20; ++i) {
            const int w=std::abs(i-10);
            SDL_RenderDrawLine(renderer,200-w,110+i,200+w,110+i);
        }
        SDL_SetRenderDrawColor(renderer,0,0,0,255);
        SDL_RenderPresent(renderer);
        result = run(window,renderer,screen,argc>1 ? std::atoi(argv[1]) : 0);
        g3::gfx::shutdown();
    }
    if (result == 1 || result == 4) std::fprintf(stderr,"SDL: %s\n",SDL_GetError());
    SDL_DestroyTexture(screen);
    SDL_DestroyRenderer(renderer);
#endif
    SDL_DestroyWindow(window);
    SDL_Quit();
    return result;
}
