# Gothic 3DS — Gothic 1 on the New Nintendo 3DS

> **Game data is not distributed.** You need your own legal copy of Gothic 1. The files you bake from it (`data.pak`, `music.pak`, `speech.pak`, `video.pak`, the music WAVs) contain the game's content: keep them for yourself and never publish them. Only the source code, the tools and the compiled `gothic3ds.3dsx` / `gothic3ds.cia` (they contain no game data) may be shared.

A port of **Gothic 1** to the **New Nintendo 3DS** on its own engine: C++17, a renderer for the PICA200 GPU and a Daedalus script VM. A PC tool bakes your original game files into compact archives; the console runs the world from them: scripts, dialogue, quests, combat, magic, townsfolk with daily routines, sound, music, voices and videos.

**Status:** Gothic 1 is playable on a real New 3DS and is being played through chapter by chapter; bugs are fixed as they turn up (see [`docs/HANDOFF.md`](docs/HANDOFF.md)). Old 3DS models are not supported. Gothic 2 and mods (Chronicles of Myrtana: Archolos) bake and start, but are not playable yet.

## What works

- **World:** the real Gothic 1 worlds streamed in 40 m chunks, draw distance up to 200 m, day and night, weather, water, portals and interiors, doors, levers, lifts, gates, scripted camera flights, Bink videos (re-encoded by the baker).
- **Hero:** skeletal animation, running, swimming, ladders, jumping and climbing, sneaking; two control schemes (console and classic PC); inventory, quick slots and the diary on the bottom screen; saves with 10 slots, quick save and autosave.
- **Combat and magic:** the game's own rules: target lock, combos, parry, bows and crossbows, runes and scrolls, transformations, summoning; townsfolk fight, shoot and cast too.
- **Townsfolk:** the original scripts: daily routines, perception (sight, hearing, theft, entering houses), dialogue, quests and chapters, teachers, trading.
- **Graphics:** a menu with presets (Speed 60 fps / Balanced / Quality 30 fps) and **Graphics+** for every option: ambient occlusion, swaying plants, new grass, water waves, sun and character shadows, fire light, far layer, anti-aliasing, 3D or wide 800×240 screen. Some options need data baked with extra switches (see the table in step 4).
- **Interface** in Russian, English, Polish and German (the game's texts come from your copy).

**Not there yet:** ZenGin `.CS` cutscenes, gossip between townsfolk, Ikarus/LeGo (needed by Archolos).

**Fixed in this build (please check):**
- Diving in deep water (the body no longer starts walking when the surface is above its head)
- The Barrier is solid: it pushes the hero back inside and hurts him
- Sun and moon no longer have a black outline in the clouds
- Followers (Mud, Shrat, guides) keep following when you walk away — even if they were left behind before the routine said "come along"
- Bows and crossbows are shown in the hands of the townsfolk
- A real white blade trail: the surface the blade sweeps (for the hero and the townsfolk), not the old sparks at the tip
- Blood stains are cleared when a saved game is loaded
- Less stutter during dialogues (the subtitle is wrapped once per line and has no ghost shadow)
- The torch in the hand lights even when "Light of fires" is off, and townsfolk carry their torches in the left hand
- A pack fights in turn, as in the original: while one strikes, the others circle it and wait; now and then a second joins (the combat AI follows OpenGothic's `FightAlgo` more closely: a swing takes the whole animation, and the missing far/mage fight situations are read)

**Known problems (reporting them is still useful):**
- Torches are useless (if they still are after the light and burning-down fixes, send a screenshot and the bake.log line about `ITLSTORCH`)
- Translation accuracy for PL and DE not verified
- Some graphic+ features need fixing (say which option and what it does)
- Some animations are wanky or do not exist (say which action and what is wrong; a video helps)
- Some weird npc behaviour (please report what exactly is wrong: who, where, what he did)
- Magic is not properly tested (probably a lot of missing effects; say which spell and what is missing)
- Not all objects shown on players and NPC hands (say which item and who holds it)


**Further plans:**
- Control and interface improvements based on feedback
- Bug fixes
- Gothic 2 and Gothic 2 NOTR support
- UI redesign with drawn icons(?)
- Refining graphic+ options
- LeGo and Ikarus adaptation(?)
- CoM:Archolos support(?)
- Features exclusive to this version(?)
- More optimization and graphic fixes if needed
- 1st person mode(?)
- Hardcore mode(?)
- Non target ranged attacks(?)
- Trailer for the final release(?)

## What you need

- A **New Nintendo 3DS / New 2DS XL** with custom firmware (Luma3DS) and the Homebrew Launcher.
- Sound works out of the box: since fix228 the game ships with **OpenDSP** (an open-source DSP firmware, BSD-2) built in — no firmware dump is needed. If OpenDSP cannot start, the game falls back to the console's firmware (`sdmc:/3ds/dspfirm.cdc`, dumped once with the **DSP1** app); without either the game runs but is completely silent.
- Gothic 1 installed on the PC (Steam or GOG).
- An SD card with ~3 GB free for the baked data.

## Option A: Windows, no compiling (recommended)

1. From the Releases page download the single `Gothic3DS-Baker.exe` (it contains `g3ds-bake` and `dmrender`; at the first start it unpacks them into `%LOCALAPPDATA%\Gothic3DS\Baker\bin`), plus the ready `gothic3ds.3dsx` or `gothic3ds.cia`.
2. Run `Gothic3DS-Baker.exe`, choose the game (Gothic, Gothic II or Archolos), pick its folder, press **Bake everything**. It unpacks the original archives into `data.pak`, bakes worlds, models, sounds, voices, music and videos into `legacy.pak` / `music.pak` / `speech*.pak` / `video.pak`, and can copy the finished files to the SD card. ffmpeg (for the videos) is used if you have it, otherwise downloaded once by the baker. Details: [`windows/README.md`](windows/README.md).
3. Copy everything to the SD card (step 6 below).

## Option B: build everything yourself (Linux or WSL)

All commands run in an Ubuntu terminal (on Windows: `wsl --install -d Ubuntu`). Keep the project in your Linux home folder (`~`), not under `/mnt/c`: it is many times slower there. In WSL, drive `C:` is `/mnt/c`; quote paths with spaces.

### 1. Tools and the project

```sh
sudo apt update
sudo apt install -y build-essential cmake ninja-build git zip unzip python3 wget
cd ~ && unzip -q gothic3ds.zip && cd ~/gothic3ds
cmake -S . -B build -G Ninja
cmake --build build -j
```

This builds `build/g3ds-bake` (the baker) and `build/g3ds-host` (the same engine on the PC, for debugging). GCC 11+ and CMake 3.16+ are needed. Tests (optional): `ctest --test-dir build`.

### 2. Music (once)

Gothic's music is DirectMusic, which the 3DS cannot play, so `dmrender` renders every theme to a seamless loop:

```sh
cmake -S tools/dmrender -B build-dmrender && cmake --build build-dmrender
build-dmrender/dmrender "/mnt/c/Program Files (x86)/Steam/steamapps/common/Gothic/_work/DATA/Music" ~/music_wavs
```

For games whose music is inside `.vdf`/`.mod` archives, first extract it: `./build/g3ds-bake extract --game "<game folder>" -o ~/music_src`, then render from `~/music_src`.

### 3. Bake the data

```sh
mkdir -p ~/out
./build/g3ds-bake world --game "/mnt/c/Program Files (x86)/Steam/steamapps/common/Gothic" \
    -o ~/out/data.pak --music-dir ~/music_wavs
```

You get `data.pak` (worlds, models, sounds), `music.pak`, `speech.pak` (voices, 1–2 GB at full quality) and `video.pak` (the videos are decoded with ffmpeg: one in `PATH` or beside the baker is used; on Windows, if there is none, the baker downloads it once by itself; on Linux install it with `sudo apt install ffmpeg`). The report is saved in `~/out/bake.log`; `./build/g3ds-bake info ~/out/data.pak` prints it again. **Bake again after every project update** if `docs/HANDOFF.md` says so for that version.

Instead of steps 1–3 and 5, `scripts/build_all.sh` does everything in one go; its settings are in `scripts/build.conf` (copy `scripts/build.conf.example`).

### 4. Optional baker switches

| Switch | What it adds (turned on in Graphics+) |
|---|---|
| `--ao low` / `--ao high` | Shading in corners (ambient occlusion) |
| `--wind` | Trees, bushes and grass sway |
| `--grass` | New grass on the meadows |
| `--water-grid` | Waves on the water |
| `--sun-shadow` | The sun's shadow from trees and houses |
| `--far-lod` | A simplified far layer beyond the draw distance |
| `--lod` | Simplified far chunks |
| `--vis` | Visibility table (hidden parts are not drawn) |
| `--voice-codec ima`, `--voice-rate 11025` | Smaller `speech.pak`; `--no-voices` skips voices |
| `--no-video`, `--video-fps 10` | Skip or shrink the videos |
| `--mod NAME` | Gothic 2 mods: bake the mod named by `System/NAME.ini` |

Without a switch the matching menu option simply does nothing.

### 5. The 3DS program (optional; a ready one is on the Releases page)

Install devkitPro (`sudo dkp-pacman -S 3ds-dev`, see [devkitpro.org](https://devkitpro.org/wiki/Getting_Started)), set `DEVKITPRO=/opt/devkitpro` and `DEVKITARM=/opt/devkitpro/devkitARM`, then:

```sh
make              # gothic3ds.3dsx (+ .smdh) for the Homebrew Launcher
make cia          # gothic3ds.cia for the HOME menu
```

`make cia` also needs `makerom` ([Project_CTR](https://github.com/3DSGuy/Project_CTR)) and `bannertool` ([3ds-bannertool](https://github.com/carstene1ns/3ds-bannertool)) in `PATH`. The icon, banner and app settings are in `platform/3ds/cia/`.

### 6. The SD card

```
/3ds/gothic3ds/gothic3ds.3dsx   <- or install gothic3ds.cia with FBI instead
/3ds/gothic3ds/data.pak
/3ds/gothic3ds/music.pak
/3ds/gothic3ds/speech.pak
/3ds/gothic3ds/video.pak
```

Start it from the Homebrew Launcher (or the HOME menu for the CIA). Settings, saves and reports (`sound.txt`, `hang.txt`) are kept in `/3ds/gothic3ds/`.
## Controls

Two schemes, switched in **Pause → Controls → Scheme**:
- **Console** (as Gothic Classic on consoles): the hero runs where the Circle Pad points, seen from the camera; the C-Stick turns the camera.
- **Classic** (default, as the PC original): Circle Pad up runs forward, down steps back, left/right turn the hero; the camera stays behind him.

### On foot

| Button | Action |
|---|---|
| Circle Pad | Move (a slight tilt walks). With a target locked: circle round it, facing it |
| C-Stick | Turn the camera. With a target locked: flick left/right to switch to the next enemy on that side |
| A | Take, open, use, talk (the hint "A …" shows above the thing or person); otherwise strike |
| B | Jump; let go of a ladder. Jumping at a ledge up to ~2 m high grabs it and climbs up |
| X | Draw / put away the last weapon, bow or spell you used (as Space in the original) |
| Y (hold) | Parry |
| ZL (tap) | Next weapon, bow or spell from the quick slots |
| ZL (hold) | Pick any quick slot with the D-Pad, release ZL to use it |
| ZR | Lock on to the nearest enemy in front / release |
| L / R | Step left / right. Swimming: L dives down, R comes up |
| D-Pad down | Sneak on / off. With a weapon drawn: hop back |
| START | Pause menu |

### Fighting

| Button | Action |
|---|---|
| A | Strike forward; press again within a blow's window to continue the combo |
| D-Pad left / right | Side strike (melee weapon or fists), no need to hold A |
| A held + D-Pad up / left / right | Forward / left / right strike |
| Y (hold) | Parry |
| D-Pad down | Hop back |
| A held (spell in hand) | Charge and cast. D-Pad left / right: choose the spell |

### Inventory and bottom screen

| Button | Action |
|---|---|
| SELECT (tap) | Open / close the inventory. The hero stands still while it is open |
| D-Pad | Move through the items |
| L / R | Previous / next page |
| A | Use, equip, eat, read |
| X | Put into a quick slot (then the D-Pad and A choose the slot) |
| Y | Drop one item; hold half a second to drop the whole stack |
| B | Close |
| Touch | The 10 quick slots (tap to use), the Inventory, Diary and Character buttons |

### Dialogue

The answers appear on the bottom screen: choose with the **D-Pad** and confirm with **A**, or **tap** an answer. Long lists scroll. **A** while someone speaks skips the line; **B** ends the talk.

### Saving

| Button | Action |
|---|---|
| SELECT (hold ~1 s) | Quick save |
| R + START | Quick save |
| R + SELECT | Quick load |
| Pause → Save / Load | 10 named slots plus the quick save and the autosave |

### Menus and videos

- In the pause menu: D-Pad or Circle Pad to choose, left / right to change a value, A to confirm, B to go back, START to return to the game.
- Videos: A, B or START skips.
- Maps: A, L, R zoom; D-Pad and Circle Pad move; B closes.
## Troubleshooting

| Problem | Fix |
|---|---|
| No sound at all | `sound.txt` (written on exit) says which backend: `backend opendsp` — report a bug; `backend ndsp` with `0xD880A7FA` — run DSP1 once (the dump goes to `/3ds/dspfirm.cdc`); in an emulator check the audio output device |
| Sound works, nobody speaks / no music | `speech.pak` / `music.pak` is not next to `data.pak`, or its slider in the Sound menu is 0 |
| A Graphics+ option does nothing | `data.pak` was baked without its switch (step 4) |
| The game crashes or hangs | Send `/3ds/gothic3ds/hang.txt` (and the Luma crash screen's PC and LR) to the developer |
| `unable to find a build program corresponding to "Ninja"` | `sudo apt install -y ninja-build`, delete `build`, repeat step 1 |
| `Please set DEVKITARM in your environment` | Set the variables from step 5 (`source ~/.bashrc`) |
| `makerom not found` on `make cia` | Put `makerom` and `bannertool` in a folder on your `PATH` and open a new terminal |
| The baker cannot find `WORLD.ZEN` | `--game` must point to the folder with `Data` and `_work` |
| Everything is very slow in WSL | The project is under `/mnt/c`: move it to `~` |


## Credits 

Big Thanks to OpenGothic project by Try for creating Open-sourced ZenEngine Reimplementation https://github.com/Try/OpenGothic/tree/master

## More

- [`docs/TECHNICAL.md`](docs/TECHNICAL.md): how the engine works, controls in detail.
- [`docs/HANDOFF.md`](docs/HANDOFF.md): current state (sections 0–4), what needs a re-bake, what is verified on the console, and the history of every version.
- [`docs/ROADMAP.md`](docs/ROADMAP.md): plans.
- [`docs/FORMATS.md`](docs/FORMATS.md): the baked file formats.
- [`third_party/README.md`](third_party/README.md): third-party code and licences. The project's own licence is not chosen yet.
