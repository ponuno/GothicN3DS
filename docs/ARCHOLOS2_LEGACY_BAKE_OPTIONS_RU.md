# Archolos 2.0: штатные опции бейка `legacy.pak` и экономия памяти 3DS

Дата: 22.12.2026. Репозиторий: `C:\gothic3ds`.

Работа выполнена без изменения исходного кода и без коммитов. Временные файлы
лежат в `C:\Users\vasya\AppData\Local\Temp\opencode\lod20\`. Сборка 3DS и Azahar
не запускались, `build-3ds\gothic3ds.3dsx` не трогался. Использовался готовый
`C:\gothic3ds\build-imp\g3ds-bake.exe` (mtime 21.12.2026 21:51:45, включает
текущие правки `tools/bake`); пересборка не потребовалась.

## 0. Краткий итог

- **Точная команда лаунчера для Archolos 2.0 (галочки «Recommended»)**:

  ```powershell
  g3ds-bake.exe world --game "<TheChroniclesOfMyrtana>" --mod-all `
    -o "<out>\legacy.pak" --no-script-check --zen "ARCHOLOS_MAINLAND.ZEN" `
    --wind --ao low --far-lod --vis --max-tex 256 --lights --sun-shadow `
    --grass --water-clear --npc-lod --far-tris 200 --far-cell 2 `
    --impostor --impostor-world --npc-impostor --voice-codec ima --water-grid 2
  ```

  (плюс `--music-dir` при включённой музыке; видео/голоса по умолчанию тоже
  включены — для теста добавляются `--no-video --no-voices --no-follow`).
  Важно: в лаунчере **`--lod`, `--simplify` и `--simplify-ratio-large` по
  умолчанию ВЫКЛЮЧЕНЫ** (`gLod`, `gSimplify`, `gSimplifyLarge` имеют
  `recommended=false`), а `--max-tex 256`, `--far-lod`, `--vis`, `--grass`,
  `--lights`, `--sun-shadow`, `--ao low`, `--npc-lod` и звук — **ВКЛЮЧЕНЫ**.

- **Тестовый бейк Mainland 2.0 с LOD/impostor/Simplify-флагами** (`--npc-lod
  --impostor --impostor-world --npc-impostor --lod --simplify
  --simplify-ratio-large 0.4`, без `--max-tex 256`/`--wind`/`--lights` и т.д.,
  чтобы сравнивать с `bakecheck\new_mainland_scripts.pak` один-в-один):
  - `mainland_lod.pak`: **48 044 entries, 626 523 231 байт (597.50 MiB)**;
  - время: **413.7 с** (wall 414.8 с), пик Working Set: **6221.6 МБ**;
  - baseline `new_mainland_scripts.pak`: **40 300 entries, 608 292 496 байт
    (580.11 MiB)**, 324.4 с (wall 325.2 с), пик 7261 МБ.
  - Итог: штатные LOD/impostor/Simplify-флаги **увеличили pak на 18 230 735
    байт (+17.39 MiB, +3.0 %)** и время на ~89 с, а не уменьшили. Причина:
    `--simplify` реально убрал ~34 MB raw геометрии чанков, но `--lod` добавил
    +30.87 MB raw стенд-инов; 2D-импосторы добавили +3616 текстур (+12.30 MiB
    packed) и +4085 моделей (+4.73 MiB packed), в т.ч. бесполезный на 3DS
    OpenGothic `--npc-lod` (~4.15 MiB packed).

- **Почему старый `legacy.pak` 1.2.11 весил 348.85 MB, а тестовый 2.0 — 608.29 MB.**
  В старом пакете **вообще нет звуков** (0 записей `ASSET_SOUND`), а в тестовом
  2.0 их **2179 записей / 185.81 MiB (194 835 618 байт)** — это `--no-sound`
  не был передан. Остальные ~64.6 MB — рост контента 2.0: клипы
  10 071→15 814 (+29.05 MiB), чанки 202.95→229.08 MiB (+26.13 MiB), скрипты
  +2.04 MiB, meta +1.76 MiB, текстуры +1.72 MiB. При этом старый пак собран с
  `--wind --impostor --impostor-world --npc-impostor` и `--max-tex 128`, но
  **без** `--simplify`, `--lod` и `--npc-lod` (это видно по его `meta/report`).

- **`--no-sound` даёт главную экономию размера**: минус **194 835 618 байт
  (185.81 MiB)**. Для 3DS-рантайма OpenGothic (`OPENGOTHIC=1`) это безопасно:
  звуковые эффекты идут через OpenGothic `AsyncSoundFx::loadWav` →
  `Resources::getFileData` из `data.pak` VFS, голоса — из `speech*.pak`, музыка —
  из `music.pak`; `ASSET_SOUND` в `legacy.pak` читает только собственный старый
  движок (`engine/sound.cpp`), а не `runOpenGothic3ds()`. Старый `legacy.pak`
  1.2.11 без звуков это подтверждает.
  Размеры без звука: baseline 2.0 — **413 456 878 байт (394.30 MiB)**,
  `mainland_lod.pak` — **431 687 613 байт (411.69 MiB)**.

- **Память 3DS / падение на старте скриптов флагами бейка НЕ лечится.**
  В логе `azahar20\run_mainland_col\g3og_mainland_col.log` падение
  `alloc: fail` происходит внутри конструктора `GameSession` (загрузка скриптов,
  мира и `STARTUP_ARCHOLOS_MAINLAND` → 1024 NPC), а `LegacyScene::open()` и
  `preload()` вызываются в `OpenGothicRuntime::start()` **уже после**
  возврата `GameSession`. В логе нет ни `start: GameSession ok`, ни
  `start: Legacy world ok`, ни `legacy: opened world/...`. Из `legacy.pak` до
  падения открываются только `LegacyScene::probe()` (таблица/имена, временно) и
  UI-пак (`ui: pak=...legacy.pak open=1`). Сами `skel`/`manS`/анимации при
  инициализации NPC (в логе `skel=6645/192`, `manS=2658`) грузятся из
  `data.pak` VFS через `port/opengothic/3ds/resources.cpp`, а не из `legacy.pak`.
  Флаги бейка влияют только на данные legacy-рендера после старта, причём часть
  из них (2D-импосторы, `--lod`) расходует linear heap сильнее.

- **Что реально использует 3DS OpenGothic**:
  - `--npc-impostor` (`meta/npclod`, `model/npc.impN`, `tex/npcimp_N`) —
    **используется** в `og_legacy.cpp` для NPC дальше 20 м; старый 1.2.11 дал с
    ним +5.5 FPS в Azahar (47.3→52.8) и меньше GPU-времени.
  - `--impostor` и `--impostor-world` — **используются** через `BatchLod` в
    `engine/world.cpp`; в свежих настройках `farGeometry=2` (40 м) включён по
    умолчанию. Сильно режут треугольники вдали, но полная геометрия остаётся в
    чанках, а атласы добавляют память/размер.
  - `--lod` — **используется** при `farGeometry>0`, но добавляет +30.87 MB raw
    чанков и дублирует геометрию (full + far batches в одном чанке) → для
    тесного linear heap скорее вреден, чем полезен.
  - `--simplify` — **реально уменьшает** геометрию (7.52M→5.55M треуг. в 1487
    чанках, вершин −1.70M, raw чанков ~−34 MB), может помочь linear/GPU после
    старта, но не влияет на падение на старте; в лаунчере по умолчанию выключен.
  - `--npc-lod` (`LookEntry.bodyLow`) — **не используется** в 3DS OpenGothic:
    `og_legacy.cpp` берёт только `body/head`, а `prepareLod()` строит runtime-LOD
    из полной модели. `bodyLow` читает только `engine/npcs.cpp` (старый
    собственный движок, не `OPENGOTHIC=1`). Это мёртвый груз ~4.15 MiB packed и
    +время бейка.
  - `--max-tex 256` (дефолт лаунчера) — **вреден для памяти**: ~4× текселей и
    линейной памяти текстур; старый 1.2.11 и baseline используют 128.
  - `--far-lod`, `--vis`, `--grass`, `--lights`, `--sun-shadow`, `--ao` —
    добавляют данные/размер; в пресете Speed по умолчанию `farLayer=0`,
    `visibility=0`, `grass=0`, `occlusion=0`, `wind=0` (то есть часть данных
    лежит мёртвым грузом). `--wind` всегда включён лаунчером и стоит ~10 %
    вершин растений. Для memory-constrained 2.0 их лучше не включать.

## 1. Фактические дефолты и команда лаунчера

Изучены `windows/launcher.cpp` (`Choices`, `pipeline()`, `startPressed()`,
`option(...)`, `--bake-cli`), `windows/README.md`, `docs/HANDOFF_baker_2dlod_RU.md`.

### 1.1. Галочки «Recommended» в GUI (`windows/launcher.cpp`)

| Опция GUI | Recommended | Флаг(и) baker |
|---|---:|---|
| Music | да | `extract`+`dmrender`; `--music-dir` |
| Voices | да | без флага (или `--no-voices` если снять) |
| Compact voices IMA | да | `--voice-codec ima` |
| Graphics+ | да | `--ao low --far-lod --vis` |
| Finer far view | да | `--far-tris 200 --far-cell 2` (только с Graphics+) |
| Sharper textures 256 px | да | `--max-tex 256` |
| Baked light | да | `--lights` |
| Simplified far characters | да | `--npc-lod` |
| Sun shadows | да | `--sun-shadow` |
| Finer water grid 2 | да | `--water-grid 2` |
| Clearer water | да | `--water-clear` |
| Original water texture | **нет** | `--water-texture original` если включить |
| New grass | да | `--grass` |
| Simplified far geometry | **нет** | `--lod` если включить |
| Simplify all geometry | **нет** | `--simplify` если включить |
| Large objects simplified harder | **нет** | `--simplify-ratio-large 0.4` если включить |
| Grass report / Debug report | **нет** | `--grass-report` / `--debug-report` |
| 2D far objects | да | `--impostor` |
| 2D far characters | да | `--npc-impostor` |
| 2D far buildings/terrain | да | `--impostor-world` |

Всегда в `pipeline()`:
- `--no-script-check`;
- для Archolos 2.0: `--mod-all` (нет `TheChroniclesOfMyrtana.ini`), `--zen
  "<мир из Gothic.ini [INTERNAL] gamePath или ARCHOLOS_MAINLAND.ZEN>"`;
- `--wind` (всегда);
- `c.sound = true` и `c.video = true` жёстко заданы в `startPressed()` (в GUI
  нет галочек sound/video; только `--no-video`/`--no-voices` в CLI quick);
- для 1.2.11: `--mod TheChroniclesOfMyrtana`;
- в конце цепочки отдельным шагом `g3ds-og-host.exe` генерирует collision-кэши
  (`.col/.vbs/.wp` + бинарный raw ZEN) и пишется `mod.txt`/`world.txt`.

Итоговая команда `g3ds-bake world` для 2.0 при штатных галочках (без музыки,
для наглядности; музыка добавляет `--music-dir`):

```powershell
g3ds-bake.exe world --game "C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana" `
  --mod-all -o "out\legacy.pak" --no-script-check --zen "ARCHOLOS_MAINLAND.ZEN" `
  --wind --ao low --far-lod --vis --max-tex 256 --lights --sun-shadow `
  --grass --water-clear --npc-lod --far-tris 200 --far-cell 2 `
  --impostor --impostor-world --npc-impostor --voice-codec ima --water-grid 2
```

`--bake-cli "<game>" "<out>" 2` (без `quick`) выставляет те же опции, что и
галочки «Recommended» (включая `--voice-codec ima` и звук/видео), но
`--no-voices`/`--no-video` не ставит; `quick` выключает музыку/голоса/видео/
звук и все дополнительные графические опции (включая impostor/npc-lod,
`--water-grid`, `--water-clear`, `--grass`), но `--wind` передаётся всегда.

## 2. Выполненный бейк Mainland 2.0

Команда (файл `lod20\run_mainland_lod.ps1`):

```powershell
$env:PATH = "C:\msys64\ucrt64\bin;" + $env:PATH
C:\gothic3ds\build-imp\g3ds-bake.exe world `
  --game "C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana" `
  --mod-all --zen "ARCHOLOS_MAINLAND.ZEN" `
  --no-follow --no-voices --no-video --no-script-check `
  --npc-lod --impostor --impostor-world --npc-impostor `
  --lod --simplify --simplify-ratio-large 0.4 `
  -o "C:\Users\vasya\AppData\Local\Temp\opencode\lod20\mainland_lod.pak"
```

Почему именно так:
- `--no-follow --no-voices --no-video --no-script-check` — как в baseline
  `bakecheck\new_mainland_scripts.pak` (скрипты включены, reference-check
  пропущен);
- `--npc-lod --impostor --impostor-world --npc-impostor` — штатные галочки
  лаунчера;
- `--lod --simplify --simplify-ratio-large 0.4` — добавлены специально, чтобы
  проверить флаги «Simplify/LOD», которых в дефолте лаунчера нет;
- НЕ добавлялись `--max-tex 256`, `--wind`, `--ao low`, `--far-lod`, `--vis`,
  `--lights`, `--sun-shadow`, `--grass`, `--water-clear`, чтобы сравнение с
  baseline (max-tex 128, без wind/AO/lights/grass) было честным по моделям,
  клипам и 2D-LOD; заодно это избегает 4× роста текстур и долгих AO/lights/vis.

Результат (`lod20\mainland_lod.log`, `mainland_lod.err` 0 байт):

| Показатель | baseline 2.0 | `mainland_lod.pak` |
|---|---:|---:|
| flags | `--no-follow --no-voices --no-video --no-script-check` | + `--npc-lod --impostor --impostor-world --npc-impostor --lod --simplify --simplify-ratio-large 0.4` |
| entries | 40 300 | **48 044** (+7 744) |
| размер файла | 608 292 496 B (580.11 MiB) | **626 523 231 B (597.50 MiB)** |
| время бейка (лог) | 324.4 с | **413.7 с** |
| wall / пик WS | 325.2 с / 7261 МБ | **414.8 с / 6221.6 МБ** |
| звуки в пакете | 2179 / 185.81 MiB | 2179 / 185.81 MiB |

Примечание: `mainland_lod.log.summary` содержит пустой `exit=` (особенность
`Start-Process -PassThru` + `$p.ExitCode` в PowerShell), но в логе есть
`wrote ...: 1 worlds, 48044 entries in 413.7 s`, `mainland_lod.err` пуст (0
байт), `info` открывает пак корректно.

Ключевые строки отчёта `mainland_lod.log`:

```text
2D world impostors (--impostor-world): 395 of 2257 cells,
    270188 full triangles -> 3160 billboard triangles (1.2%), 395 textures
2D impostors (--impostor): 13804 objects, 583 textures,
    2317757 full triangles -> 113592 billboard triangles (4.9%), drawn as the far LOD
simplified geometry (--simplify): 1487 of 7056 chunks,
    7522501 -> 5545249 triangles of what was simplified (74%),
    vertices 19334149 -> 17631657, 1.8 s
far geometry (--lod): 902 of 7056 chunks got a stand-in,
    3435165 -> 2217071 triangles of the simplified batches (65%), +30.87 MB, 1.3 s
coarse bodies (--npc-lod): 832, 313687 triangles (the full bodies they stand in for: 982458)
2D character impostors (--npc-impostor): 2948 looks, 2946 billboard models,
    2946 textures (from 3869193 triangles of the standing pose)
textures: 2054 baked (828 cut-out), max edge 128, 6.0% of the source texels kept, 0 missing
size: chunks 370.67 MB (229.04 MB packed), textures 21.56 MB (16.04 MB packed)
```

## 3. Сравнение пакетов по секциям

`g3ds-bake info` (тип `ASSET_SOUND=8` в `info` попадает в строку `blob`, т.к.
таблица `typeNames` в `main.cpp` содержит 8 имён; ниже звук выделен отдельно
по фактическому `PakEntry.type`).

| Тип (packed MiB / entries) | old legacy.pak 1.2.11 | baseline 2.0 (`new_mainland_scripts.pak`) | `mainland_lod.pak` |
|---|---:|---:|---:|
| chunk | 202.95 / 7 190 | 229.08 / 7 022 | 229.04 / 7 056 |
| clip | 51.63 / 10 071 | 80.68 / 15 814 | 80.68 / 15 814 |
| texture | 32.64 / 6 731 | 34.36 / 5 139 | 46.66 / 8 755 |
| model | 23.75 / 9 162 | 24.13 / 8 120 | 28.86 / 12 205 |
| meta | 10.75 / 1 194 | 12.51 / 1 871 | 12.54 / 1 872 |
| script | 6.82 / 5 | 8.86 / 5 | 8.86 / 5 |
| blob (прочие) | 2.07 / 128 | 2.42 / 149 | 2.46 / 157 |
| sound (в `info` внутри blob) | **0 / 0** | **185.81 / 2 179** | **185.81 / 2 179** |
| world (`ASSET_WORLD`) | 0.21 / 4 | 0.20 / 1 | 0.21 / 1 |
| **entries / файл** | **34 485 / 348 852 221 B (332.69 MiB)** | **40 300 / 608 292 496 B (580.11 MiB)** | **48 044 / 626 523 231 B (597.50 MiB)** |

Старый 1.2.11 отличался не только 2D LOD:
- в его `meta/report` есть `2D impostors (--impostor)`, `2D world impostors
  (--impostor-world)`, `2D character impostors (--npc-impostor)`, `wind:
  7003930 corners sway` (значит, был `--wind`), `textures ... max edge 128`;
- **нет** строк `simplified geometry (--simplify)`, `far geometry (--lod)`,
  `coarse bodies (--npc-lod)`, нет `sounds:`/`ambient sounds:` (звуков в паке
  нет);
- в нём 4 мира (`archolos_mainland`, `archolos_sewers`, `archolos_silvermine`,
  `archolos_volfzacke`), а не один.

Разница baseline 2.0 − old 1.2.11 = +259 440 275 B:
- звуки `ASSET_SOUND`: **+194 835 618 B (185.81 MiB)**;
- рост контента 2.0 (без звука): **+64 604 657 B (~61.6 MiB)**:
  клипы +29.05 MiB (10 071→15 814; `inhabitants`: 88 скелетов, 7117 анимаций,
  154.95 MiB анимаций против 62 скелетов/4604 анимаций/98.84 MiB в 1.2.11),
  чанки +26.13 MiB (геометрия: 12.43M in / 13.16M out в 2.0 против
  10.33M in / 10.87M out в 1.2.11; world mesh 1.52M треуг. против 1.28M;
  объектов 52 284 против 44 394),
  скрипты +2.04 MiB (образ 24.29 MB против 17.28 MB), meta +1.76 MiB,
  текстуры +1.72 MiB, модели +0.38 MiB, blob +0.35 MiB.

### 3.1. Что именно изменил LOD-impostor-Simplify прогон

`mainland_lod.pak` − baseline (packed):
- texture: `+3 616` записей, **+12.30 MiB** (в т.ч. `tex/npcimp_*`:
  2946 шт., 4.69 MiB packed; остальное — атласы `--impostor` 583 и
  `--impostor-world` 395, минус возможные вытеснения/совпадения);
- model: `+4 085` записей, **+4.73 MiB**:
  - `model/npc.impN`: 2946 шт., 1.03 MiB raw / 0.58 MiB packed;
  - coarse body `model/npc.body*.lo` (`--npc-lod`): **832 шт.**,
    2.88 MiB raw / 2.59 MiB packed + связанные `mesh/*` +2.21 MiB raw /
    1.56 MiB packed (итого ~**4.15 MiB packed** и 832 лишних модели на 3DS, где
    `bodyLow` не читается);
  - прочие `model/*` (6022 шт.) не изменились по размеру: 14.02 MiB packed;
- chunk: `+34` записи, raw `373.74 → 370.67 MiB (−3.07)`, packed
  `229.08 → 229.04 MiB (−0.04)` — `--simplify` сэкономил ~33.9 MiB raw
  (7.52M→5.55M треуг. в 1487 из 7056 чанков, вершин 19 334 149→17 631 657), но
  `--lod` добавил +30.87 MiB raw (902 чанка, 3.44M→2.22M треуг.) и почти
  полностью съел выигрыш (без `--lod` оценка экономии packed ~18–21 MiB);
- meta `+0.03 MiB` (в т.ч. `meta/npclod` 23 600 B, `meta/hotmeshes` +48 B);
- blob `+0.04 MiB`, clip/script без изменений;
- таблица/имена: +7744 entries ≈ +0.32 MiB.

Итог по размеру: **LOD/impostor/Simplify-набор утолстил пак на +17.39 MiB
(+18.23 MB)**. Единственная крупная экономия для 2.0 — **`--no-sound`
(−185.81 MiB)**.

### 3.2. Island 2.0 (без повторного бейка)

Для `bakecheck\new_island_scripts_full.pak` (31744 entries, 353 817 684 B,
310 с):
chunk 3.47 MiB, texture 24.46, model 23.51, clip 78.25, meta 9.02, script 8.86,
blob 2.42, **sound 185.81 MiB (2179 записей)**; жителей/луков:
2955 looks / 2954 модели (почти те же, что у Mainland: 2956 looks/2955 моделей).
То есть у Island внутри `legacy.pak` почти всё — общие с Mainland персонажи,
клипы и звук; world-данные всего ~5 MB. Повторный прогон с `--npc-impostor`
занял бы столько же времени, сколько Mainland (доминирует этап looks/текстур),
поэтому он не запускался. Для production оба мира (и другие нужные) выгодно
печь **одной командой с несколькими `--zen`** — общие `model/*`, `clip/*`,
`tex/*` задублируются меньше; `--no-sound` так же убирает 185.81 MiB.

## 4. Как это влияет на память 3DS

### 4.1. Старт (текущее падение Mainland 2.0)

Лог `azahar20\run_mainland_col\g3og_mainland_col.log`:

```text
[7147]  start: constructing GameSession(ARCHOLOS_MAINLAND.ZEN)
[7149]  mem session begin         arena=13381632 used=11991800 ...
[15916] mem createVm script loaded arena=53395456 used=51948536 ...
[45372] res[world done] ... mesh=223/508(1916ms) ... skel=0/63(998ms) anim=0/63(539ms) mds=63
[45374] mem world done            arena=94359552 used=92913496 free=1446056 lin=16342400/20295680
[53320] mem session after dialogs arena=96993280 used=95557648 ...
[69685] scr[npc] npcInit=512/11483ms ... vis=518/9005ms body=512/2ms
[69686] mem npc arena=100139008 used=99297424 free=841584 lin=7133696/20295680
[75924] scr[npc] npcInit=1024/13252ms ... vis=1030/9263ms body=1024/4ms
[75925] mem npc arena=100139008 used=99801312 free=337696 lin=877056/20295680
[76210] alloc: fail size=46 pc=005d5c08 lin=651520 mid=262144/262144 tiny=196608/196608 book=32768/32768
```

(`res[npc]` к этому моменту: `skel=6645/192(13870ms) anim=0/192(12462ms)
mds=191 manS=2658(9101ms)`.)

Порядок в `OpenGothicRuntime::start()` (`port/opengothic/src/og_runtime.cpp`):
`LegacyScene::probe(legacyPak, worldName)` → `GameSession(worldName)` (внутри
его конструктора `new GameScript`, `new World`, `initScripts(true)` —
выполняется `STARTUP_ARCHOLOS_MAINLAND` и `WLD_INSERTNPC` для 1024 NPC) →
только после успешного возврата `session`: `LegacyScene::open(...)` и
`preload(...)`, затем `start: Legacy world ok`. В упавшем логе этих двух строк
нет — падение происходит **до** открытия `legacy.pak` как рендер-пака.

Что из `legacy.pak` реально читается до падения:
1. `LegacyScene::probe()` — временно открывает `Pak` (таблица `entries*24` +
   имена) и проверяет наличие `world/archolos_mainland`, затем закрывает;
2. `PortUi::init(uiPak=legacy.pak)` (`ui: pak=...legacy.pak open=1`) — UI
   (иконки/картинки/кожа) держит свой Pak/кэш; это часть `mem session begin`
   (~12 MB arena ещё до загрузки скриптов, но туда входят и другие вещи).

Итог:
- **экономии памяти на старте флаги бейка не дают**; более того, LOD-прогон
  добавил +7744 записей → таблица Pak +~0.19 MB и имена +~0.1–0.2 MB, т.е.
  немного **ухудшает** стартовый heap; `--no-sound` убирает 2179 записей
  (~0.1–0.15 MB таблицы/имён), что тоже в пределах шума;
- `skel`/`manS`/модели, потребляющие ~6.4 MB arena и ~5.9 MB linear на этапе
  512→1024 NPC (`lin` free 7.13→0.88 MB), приходят из `data.pak` VFS
  (`port/opengothic/3ds/resources.cpp`: `Resources::loadSkeleton`,
  `ogFindVfs`, ZenKit `MDH/MDM/MDS`), а не из `legacy.pak`; `npc.cpp` в
  legacy-режиме специально подставляет пустые `Mesh()` для body/head, но
  скелеты/позы/строки/скриптовый VM всё равно грузятся из VFS;
- рост 2.0 против 1.2.11: 2274 NPC/239 342 символа/образ скриптов 24.29 MB
  против 1979 NPC/206 712 символов/17.28 MB; это и есть основной источник
  +памяти, а не legacy-пак.

### 4.2. Legacy-рендер после старта (когда `GameSession` будет проходить)

`engine/world.cpp` (используется legacy-рендером и на 3DS) читает
`BatchLod` (`detail >> 6`: `BATCH_LOD_BOTH/FULL_ONLY/FAR_ONLY`) и
`StreamConfig::lodDistance` из `Settings::lodDistanceCm()`. В свежем пресете
Speed (`settings.cpp`, `kGfxSets[GFX_PLUS_OFF]`) `farGeometry=2` → **40 м**;
`farLayer=0`, `visibility=0`, `grass=0`, `occlusion=0`, `wind=0`,
`sunShadows=1`, `lamps=2`.

- `--impostor`: 13 804 объекта, 583 текстуры; вдали 2 317 757 полных треуг.
  заменяются 113 592 биллбордами (4.9 %). Полная геометрия остаётся в чанке как
  `FULL_ONLY`, квады+атлас добавляются в чанки/текстуры. На 3DS при 40 м
  реально рисуется меньше треугольников (плюс к FPS/GPU, как в handoff), но
  память чанка не уменьшается, а атласы занимают место в linear/pak.
- `--impostor-world`: 395 из 2257 ячеек, 270 188→3 160 треуг. (1.2 %), 395
  текстур. Аналогично: меньше far-треугольников, чуть больше данных.
- `--npc-impostor`: 2948 looks / 2946 моделей-квадов / 2946 текстур (из
  3 869 193 треуг. стойки). В `og_legacy.cpp` (#ifdef __3DS__) `meta/npclod`
  читается в `loadLooks()` при первом `drawCharacters`; NPC дальше **20 м**
  рисуются квадом (`impostorFor` → `drawSkinned` с identity), ближе — полная
  модель. Это снижает стоимость дальних NPC; `meta/npclod` = 23.6 KB, сами
  импостор-модели/текстуры маленькие (4.69 MiB packed на 2946 шт.), но они
  конкурируют за `TexturePool` (192 слота)/`MeshPool` (256) — при переполнении
  возможен откат на 3D.
- `--lod`: 902 чанка получают `FAR_ONLY`-стенд-ины (3.44M→2.22M треуг. в этих
  батчах, +30.87 MB raw). На 3DS при 40 м они используются, но при загрузке
  чанка в linear/GPU попадают и full-, и far-батчи; для экономии памяти это
  **плохо**, для FPS может помочь. В memory-constrained 2.0 лучше не включать.
- `--simplify`: реально меньше вершин/индексов в 1487 чанках (оценка raw
  чанков без `--lod`: 370.67−30.87 = ~339.8 MB вместо 373.74 MB, вершин
  −1.70M) и упрощение частей моделей
  (в нашем прогоне `character mesh: 2 of 4 parts, 830→768 triangles`). После
  старта может немного снизить linear/GPU-память резидентных чанков/моделей и
  ускорить разбор, но ценой качества; на падение до `LegacyScene::open` не
  влияет. В дефолте лаунчера выключен.
- `--npc-lod`: 832 coarse body (313 687 треуг., ~4.15 MiB packed). На 3DS
  OpenGothic не используется (`og_legacy.cpp` не обращается к `bodyLow`,
  собственный `Model::prepareLod()` делает runtime-LOD из полной модели при
  `useLod` дальше 6 м). Исключать.
- `--max-tex 256`: текстуры 256 px → ~4× тексельной/линейной памяти и сильно
  больший pak. Для 3DS 2.0 с 20 МБ linear heap это противопоказано; оставлять
  дефолт 128 (как в старом 1.2.11 и baseline).
- `--wind`: +~10 % вершин растений («swaying plants are always baked... about
  10 % more vertices»), при этом в Speed-пресете `wind=0` (по умолчанию
  выключено). В старом паке был; можно не включать ради памяти/размера, если
  качание растений не нужно.
- `--far-lod`/`--vis`/`--grass`/`--lights`/`--sun-shadow`/`--ao`: на 3DS
  `farLayer/visibility/grass/occlusion` в Speed по умолчанию 0 — соответствующие
  блобы не читаются, но лежат в pak; `--lights`/`--sun-shadow`/`--wind` могут
  использоваться (sunShadows=1, lamps=2). Для минимального размера/памяти —
  не включать; визуальный выигрыш к стартовой памяти отношения не имеет.
- Звук: `ASSET_SOUND` (`engine/sound.cpp`) — путь собственного движка; в
  OpenGothic 3DS `AsyncSoundFx::loadWav` читает `Resources::getFileData(name)`
  (VFS `data.pak`), голоса — `speech*.pak`, музыка — `music.pak`. Поэтому
  `--no-sound` для 3DS OpenGothic безопасен (старый 1.2.11 legacy.pak без звуков
  это подтверждает).

### 4.3. Итог для памяти

- **Пиковая память на падении (arena 100.14 MB, linear почти 20.3 MB) от
  флагов legacy-бейка не уменьшится**: до `LegacyScene::open()` флаги не
  применяются; выигрыш/проигрыш — только ~0.1–0.4 MB таблицы/имён Pak.
- **SD-размер** реально уменьшает только `--no-sound` (−194.8 MB), плюс отказ от
  `--npc-lod` (~−4.4 MB), `--max-tex 256` (если бы был включён — экономия
  десятков MB и 4× линейной памяти текстур), и отказ от лишних
  `--far-lod/--vis/--grass/--lights/--sun-shadow/--ao/--wind`.
- **После исправления старта** правильный набор 2D-LOD (`--impostor
  --impostor-world --npc-impostor`) снижает нагрузку на CPU/GPU и время кадра
  (подтверждено handoff 1.2.11: 47.3→52.8 FPS, GPU 13.95→12.89 ms), `--simplify`
  может немного снизить линейную память чанков/моделей, а `--lod` и
  `--max-tex 256` для тесной памяти скорее вредны.

## 5. Рекомендации для production-бейка 2.0

### 5.1. Не использовать GUI-дефолт «Recommended» как есть для 2.0 на 3DS

Он включает `--max-tex 256` (4× текстуры), `--far-lod --vis --far-tris 200
--far-cell 2`, `--grass`, `--lights`, `--sun-shadow`, `--ao low`,
`--npc-lod`, а также звук и видео. Для 3DS с 20 МБ linear heap и 100 МБ heap
это лишний размер и линейная память; при этом `--simplify`/`--lod` там вообще
не включены.

### 5.2. Рекомендуемая команда для `legacy.pak` 2.0 (Mainland + нужные миры)

```powershell
$env:PATH = "C:\msys64\ucrt64\bin;" + $env:PATH
g3ds-bake.exe world `
  --game "C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana" `
  --mod-all `
  --zen "ARCHOLOS_MAINLAND.ZEN" --zen "ARCHOLOS_ISLAND.ZEN" `
  --no-follow `
  --wind --water-grid 2 --water-clear `
  --impostor --impostor-world --npc-impostor `
  --no-sound --no-voices --no-video --no-script-check `
  -o "out\legacy.pak"
```

Пояснения:
- `--no-sound` — минус 185.81 MiB (194.8 MB); для 3DS OpenGothic звук идёт из
  `data.pak` VFS/`speech*.pak`/`music.pak`. Если нужен звук именно для старого
  собственного движка (`OPENGOTHIC=0`), не отключать.
- `--no-voices --no-video` — только скорость бейка; голоса/видео лежат в
  отдельных `speech*.pak`/`video.pak`.
- `--zen` перечислить все нужные миры в одном запуске (Mainland + Island и
  т.д.), чтобы общие персонажи/клипы/текстуры не дублировались; `--no-follow`
  оставить, чтобы не печь все порталы/миры автоматически (в 1.2.11 их было 4).
  Если Island не нужен — оставить только Mainland.
- НЕ добавлять:
  - `--max-tex 256` (оставить дефолт 128);
  - `--npc-lod` (на 3DS OpenGothic не читается, ~4.4 MB и время);
  - `--lod` (дублирует геометрию, +30.87 MB raw, давит linear heap; включать
    только если после фикса старта нужен именно дальний FPS и есть запас
    linear);
  - `--far-lod --vis --grass --lights --sun-shadow --ao` (лишние данные/размер,
    в Speed-пресете mostly off; добавлять только под конкретные визуальные
    требования);
  - `--wind` можно убрать, если не нужно качание растений (экономия ~10 %
    вершин соответствующих растений); для паритета со старым 1.2.11 оставлен.
- `--simplify --simplify-ratio-large 0.4` — **опционально**, только если после
  фикса старта останется тесный linear/GPU heap и качество моделей приемлемо:
  даёт ~−34 MB raw чанков/вершин (оценка packed ~−18–21 MB без `--lod`) и
  меньше резидентной геометрии, но не влияет на стартовое падение.
- Ожидаемый размер Mainland-only: ~430 MB decimal (410 MiB) со звуком выкл. и
  2D-импосторами (против 608 MB тестового baseline и 349 MB старого 1.2.11;
  +Island в том же паке добавит в основном world-данные ~5–10 MB, персонажи
  общие). Без `--npc-lod`/`--lod`/лишних Graphics+ — ещё немного меньше.

### 5.3. Что делать с падением на старте

Флаги бейка его не решают — нужен фикс памяти в коде (сейчас другой субагент
занимается памятью `port/opengothic`): уменьшить/освобождать VM/скрипты/мир/NPC
до `initScripts`, увеличить/перераспределить arena/linear heap, уменьшить
кэши `Resources` (сейчас `gSkelCache` на 64 слота даёт `skel=6645/192` при 192
уникальных скелетах, `manS=2658` за 9 с!), лениво грузить скелеты/анимации/
визуалы NPC и т.п. В `GameSession` до старта NPC уже занято ~92.9 MB arena
(`world done`), затем +6.9 MB arena и почти весь остаток linear на 1024 NPC.

### 5.4. Collision-кэши

`g3ds-bake world` сам `.col/.vbs/.wp` и raw ZEN не делает. Для production их
надо сгенерировать отдельно `g3ds-og-host.exe` с временным host-root для 2.0
(см. `docs/ARCHOLOS2_COLLISION_MAINLAND_RU.md`), либо гнать через лаунчер (но
он добавит свои дефолтные флаги). Готовые кэши Mainland/Island из
`azahar20\collision20\` уже проверены в том отчёте.

## 6. Артефакты и воспроизводимость

В `C:\Users\vasya\AppData\Local\Temp\opencode\lod20\`:
- `mainland_lod.pak` (626 523 231 B), `mainland_lod.log` (176 535 B),
  `mainland_lod.err` (0 B), `mainland_lod.log.summary`;
- `run_mainland_lod.ps1` — точная команда и монитор пикового Working Set;
- `old_report.txt`, `base_report.txt`, `lod_report.txt`,
  `island_base_report.txt` — выводы `g3ds-bake info` для старого
  `azahar20\backup_sd_20261222_000431\legacy.pak`,
  `bakecheck\new_mainland_scripts.pak`, `mainland_lod.pak`,
  `bakecheck\new_island_scripts_full.pak`;
- `pakinspect.py`, `paksplit.py`, `paksplit2.py`, `paklo.py`, `pakmeta.py` —
  вспомогательные разборщики G3PK (секции/префиксы/размеры).

Исходный старый `legacy.pak` 1.2.11: `azahar20\backup_sd_20261222_000431\legacy.pak`
(348 852 221 B, SHA-256 из отчёта о коллизиях). Никакие файлы репозитория,
кроме этого отчёта, не изменялись; коммиты не делались.
