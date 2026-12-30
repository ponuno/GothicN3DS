# Baking the game data on Windows (one file, no WSL, no installs)

> **The game's data is not distributed.** You need your own legal copy of the game. The files you bake (`data.pak`, `legacy.pak`, `music.pak`, `speech*.pak`, `video.pak`) contain the game's content: keep them for yourself and never publish them.

## What you need

- Windows 10 or 11 (64-bit).
- Your own legal copy of **Gothic**, **Gothic II** or **Chronicles of Myrtana: Archolos**, installed.
- **One file:** `Gothic3DS-Baker.exe`. It contains the baker and the music renderer itself; at the first start it unpacks them into `%LOCALAPPDATA%\Gothic3DS\Baker\bin` automatically.
- A ready `gothic3ds.3dsx` (or `gothic3ds.cia`) for the console.

`ffmpeg.exe` is not required to be beside the program: for the videos the baker uses `ffmpeg.exe` if it is on `PATH` or in its own unpacked folder, otherwise it downloads it once (about 100 MB) into that folder. Without internet the rest still works; only `video.pak` is skipped.

## Steps

1. Put `Gothic3DS-Baker.exe` anywhere (for example `C:\Gothic3DS`) and double-click it.
   - Windows SmartScreen may say "Windows protected your PC" because the program is new and unsigned. Click **More info**, then **Run anyway**.
2. Choose the game in the **Game** list:
   - **Gothic** — the folder with `Data` and `_work` (Steam: `...\steamapps\common\Gothic`);
   - **Gothic II** — the folder with `Data` and `_work`;
   - **Archolos: Chronicles of Myrtana** — the folder with `Data` (1.2.11 also has `_work` and `system\TheChroniclesOfMyrtana.ini`; **2.0** has `Data\KM_*.mod` and `system\Gothic.ini`, with no `_work` and no mod `.ini`).
   The usual Steam/GOG paths are filled in automatically.
3. **Recommended settings** are already selected: music, voices as compact IMA ADPCM, Graphics+, finer far view, 256 px textures, baked light, sun shadows, finer and clearer water, new grass, 2D far objects/characters/buildings. Everything can be changed in **Advanced settings...**.
4. Press **Bake everything** and wait. The log shows progress; the window may look idle for minutes during long steps. Do not close it.

## What it does

The single program automatically:

1. unpacks its embedded tools (`g3ds-bake.exe`, `dmrender.exe`, and for Gothic II/Archolos `g3ds-og-host.exe`);
2. **unpacks** the game's original archives/scripts needed by the runtime and packs them into **`data.pak`** (the VFS: original VDF/MOD archives, `system\*.ini`, compiled scripts, cutscene tables; audio archives are left out because they are baked separately);
3. extracts music themes from the game archives, renders them to WAV with `dmrender` and packs them into **`music.pak`**;
4. bakes the whole game — **worlds, models, textures, animations, characters, sounds, voices, videos, fonts, 2D LOD/impostors** — into **`legacy.pak`** (plus `speech.pak` / `speech2..4.pak` and `video.pak` beside it);
5. for **Gothic II / Archolos** builds the collision caches **`collision\<world>.col/.vbs/.wp`** and extracts the loose world ZEN next to them (plus writes `mod.txt`/`world.txt` for Archolos);
6. removes temporary files.

## Results

Next to `Gothic3DS-Baker.exe` you get:

- `data.pak` — original game files for the runtime VFS;
- `legacy.pak` — baked worlds, characters, textures, sounds and graphics data;
- `music.pak` — rendered music (if music was enabled);
- `speech.pak` (and `speech2.pak` … `speech4.pak` if large) — voices;
- `video.pak` — videos (if ffmpeg was available);
- `bake.log` — the full log (send it if something goes wrong);
- `bake_debug.txt` — only with **Debug report** ticked;
- `collision\` — for Gothic II / Archolos: `<world>.col`, `.vbs`, `.wp` and the loose world `.ZEN`;
- `mod.txt` / `world.txt` — for Archolos.

Tick **Copy finished files to SD card** and choose the SD card root (the drive with `Nintendo 3DS` / `3ds`, or the `3ds\gothic3ds` folder itself) to copy all produced archives into `SD:\3ds\gothic3ds\` automatically.

## Put it on the 3DS manually

Copy to the SD card:

```
SD:/3ds/gothic3ds/gothic3ds.3dsx   (or install gothic3ds.cia with FBI)
SD:/3ds/gothic3ds/data.pak
SD:/3ds/gothic3ds/legacy.pak
SD:/3ds/gothic3ds/music.pak
SD:/3ds/gothic3ds/speech.pak       (and speech2..4.pak if present)
SD:/3ds/gothic3ds/video.pak        (if it was made)
```

For Gothic 1 no `world.txt`/`mod.txt` is needed. For Archolos 1.2.11 put `mod.txt` = `TheChroniclesOfMyrtana.ini`, `world.txt` = `ARCHOLOS_MAINLAND.ZEN`; for Archolos 2.0 put `mod.txt` = `Gothic.ini` (there is no mod `.ini`; all `Data\KM_*.mod` are mounted) and `world.txt` = the start world from `Gothic.ini` `[INTERNAL] gamePath` (usually `ARCHOLOS_MAINLAND.ZEN`). Put `collision\<world>.col/.vbs/.wp` + `collision\<WORLD>.ZEN` on the card (the **Copy finished files to SD card** option does all of this automatically).

## Troubleshooting

| Problem | What to do |
|---|---|
| "This folder has no Data subfolder" | Select the folder where the game is installed, the one that contains `Data` (older games also have `_work`), not `Data` itself. |
| No `music.pak` | Music was unticked, or the music could not be rendered. Read the log; the rest still works. |
| The window seems frozen | It is working. Baking takes several minutes, music rendering up to 30 more. |
| Antivirus quarantines an `.exe` | False alarm for new unsigned programs. Allow it, or build the program yourself (below). |
| Failed | Send `bake.log` when asking for help. |

## Command line (for scripts and testing)

`Gothic3DS-Baker.exe --bake-cli "<game folder>" "<output folder>" [game: 0=G1, 1=G2, 2=Archolos] [quick]`

`quick` skips music, voices, videos, sounds and extra graphics options for a fast test bake. `--unpack-tools` only unpacks the embedded tools and exits (0 on success).

## Build the program yourself

Run `build_baker.bat` in this folder (needs internet; installs the free MSYS2 compiler kit with `winget`; 10-15 minutes). It builds the single `Gothic3DS-Baker.exe` with the tools embedded. The automatic GitHub build is `.github/workflows/windows-baker.yml`.

The reference-interpreter script check is skipped on Windows (it is a developer's check, not needed to play).
