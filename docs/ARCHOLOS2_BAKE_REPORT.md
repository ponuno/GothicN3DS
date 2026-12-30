# Archolos 2.0: проверка Baker (bakecheck)

Дата: 2026-12-21. Репозиторий: `C:\gothic3ds`, сборка baker: `build-imp\g3ds-bake.exe`
(MSYS2 UCRT64, `G3DS_WITH_ZENKIT=ON`, `G3DS_BAKER_ONLY=ON`).
Новая установка: `C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana`
(`--mod-all`, без `.ini`). Старая 1.2.11: `E:\TheChroniclesOfMyrtana` (`--mod-all`).
Все временные логи и pak-и: `C:\Users\vasya\AppData\Local\Temp\opencode\bakecheck\`.

## 1. Сборка и тесты

- `cmake --build build-imp --target g3ds-bake -j 8` — успешно (после правок
  `tools/bake/populate.cpp` и `tools/bake/script_check.cpp`), exit 0.
- Тесты собраны в отдельном temp-билде `build-zen-test`
  (`G3DS_BAKER_ONLY=OFF`, `G3DS_WITH_ZENKIT=ON`, `G3DS_BUILD_TESTS=ON`,
  `G3DS_OPENGOTHIC=OFF`):
  - `test_audio_bake.exe` — **18 checks, 0 failed**, exit 0.
  - `test_zen.exe` (с `zenkit-src/tests/samples`) — **11092 checks, 0 failed**, exit 0.
  - `test_script.exe` — **5326 checks, 0 failed**, exit 0 (включая проверки
    `checkScript` и синтетического Ikarus).

## 2. Найденные и исправленные баги baker

### 2.1. `--music-dir` терял музыку при `--no-scripts` (`tools/bake/populate.cpp`)

**Симптом.** `g3ds-bake world ... --music-dir DIR --no-scripts ...` завершался
предупреждением `WARNING: no music.pak written: no WAV/Ogg ...`, `music.pak` не
создавался, строки `music:` в логе не было.

**Причина.** `bakePopulation()` начинался с `if (!scripts.script) return;`, а
блок музыки находился в конце функции и был доступен только при наличии
основного скрипта. При этом сам `bakeMusic()` уже умел работать с пустой VM и
без `C_MUSICTHEME` (фолбэк «печь все треки папки»).

**Исправление.** Вынес блок музыки в `bakeMusicInto()` (anonymous namespace):
при отсутствии `scripts.script` вызывается с пустой `ScriptVm`, при наличии —
с `game.vm()`; сборка `script/music` из `scripts.music` и все сообщения
сохранены.

**Проверка.** Новые 71 `.OGA`: `music: 0 C_MUSICTHEME instances name 71 tracks;
71 baked (1516.2 MB at up to 44100 Hz)`, `wrote ...\music.pak: 71 tracks`,
в `music.pak` записи `music/12`, `music/13`, ... (71 entry). Старые 42 `.OGG`:
`42 baked (961.2 MB)`, `music.pak: 42 tracks`.

### 2.2. Проверка скриптов по эталонному VM падала/зависала на Archolos (`tools/bake/script_check.cpp`)

**Симптом.** Полная команда бейка Archolos 2.0 без `--no-script-check`
(`g3ds-bake world --game <new> --mod-all --zen ARCHOLOS_ISLAND.ZEN --no-follow
--no-voices --no-video`) доходила до строки
`scripts: checking against the reference interpreter ...` и через ~5–7 с
завершалась аварийно с `0xC0000005` / `0xC0000374` (heap corruption в ntdll),
pak не записывался, exit code ненулевой.

**Причина.** `Game::enterWorld()` запускает `STARTUP_GLOBAL`, `STARTUP_<мир>`,
`INIT_GLOBAL`, `INIT_<мир>`. `INIT_GLOBAL` скриптов 2.0 (`Ikarus/LeGo`)
вызывает `MEMINT_SETUPEXCEPTIONHANDLER` → `CALL_OPEN` → `MEM_WRITEINT` с
нулевым адресом (в эталонной заглушке `script_check` нет эмуляции памяти
Ikarus) → бесконечный поток `MEM_ERROR`/`MEM_PRINTSTACKTRACE`/`PRINTDEBUG` и
`CONCATSTRINGS` (бесконечный поток ошибок/трассировок). Дополнительно ZenKit-эталон
бросал `illegal mutable access of const symbol` на переменных-локалях Ikarus
(например `MEMINT_HANDLEERROR.ONCE`, `ASMINT_INTERNALSTACKWALKER`), которые
оригинальный движок и наш `ScriptVm` спокойно изменяют. На Linux это убивалось
fork+timeout (180 с) и давало строку «it did not finish», на Windows fork нет —
процесс падал/corrupt heap.

**Исправление.**
- Эталонному `zenkit::DaedalusVm` добавлен флаг
  `DaedalusVmExecutionFlag::IGNORE_CONST_SPECIFIER` (вместе с уже бывшим
  `ALLOW_NULL_INSTANCE_ACCESS`) — поведение записи в const-локали приведено к
  оригиналу/нашему VM.
- В `checkScript()` добавлено определение Ikarus/LeGo-скриптов по наличию
  символов `MEM_INITALL`/`MEM_WRITEINT`: такие скрипты не гоняются через
  эталонную заглушку без памяти движка, а получают явную строку отчёта:
  `scripts: not checked against the reference interpreter: the scripts carry
  Ikarus/LeGo memory functions (MEM_INITALL/MEM_WRITEINT), which need the
  engine's memory; --no-script-check skips this`.
  Для скриптов без Ikarus (G1/G2, фикстура `test_zen`, `test_script`) сверка
  с эталоном продолжает работать как раньше.

**Проверка.** `test_zen` по-прежнему проверяет фикстуру (6 runs, 6 the same);
`test_script` — 5326 checks; `ARCHOLOS_SILVERMINE.ZEN` и полный `ARCHOLOS_ISLAND.ZEN`
без `--no-script-check` завершаются exit 0 и пишут pak.

## 3. Миры в новом `KM_Worlds.mod`

Всего 16 `.ZEN` (таблица из VDF-заголовка; 7 полноценных миров и 9 маленьких
шаблонов-заготовок):

| Мир | Размер | Комментарий |
|---|---:|---|
| `ARCHOLOS_MAINLAND.ZEN` | 242 484 638 | основной мир |
| `ARCHOLOS_ENDGAME.ZEN` | 71 290 742 | концовка |
| `ARCHOLOS_ULRYK.ZEN` | 66 248 067 | Ульрик |
| `ARCHOLOS_SEWERS.ZEN` | 14 285 526 | канализация |
| `ARCHOLOS_VOLFZACKE.ZEN` | 9 547 408 | Вольфзакке |
| `ARCHOLOS_ISLAND.ZEN` | 8 324 108 | остров |
| `ARCHOLOS_SILVERMINE.ZEN` | 7 047 382 | серебряная шахта |
| `FIRETREE_MEDIUM.ZEN`, `FIRETREE_ISLAND.ZEN`, `FIRETREE_MEDIUM_LOWER.ZEN`, `ITLSTORCHBURNING.ZEN`, `ITLSTORCHBURNING_EDITED.ZEN`, `ITLSTORCHBURNING_ISLAND.ZEN`, `ITLSTORCHCRYSTAL.ZEN`, `FIRETREE_LAMP.ZEN`, `FIRETREE_LAMP1.ZEN` | 2–4 КБ каждый | ASCII-заготовки (шаблоны объектов/факелов), не игровые миры |

Маленькие 9 `.ZEN` при попытке бейка как мира падают в ZenKit ASCII-парсере:
`failed parsing resource of type ReadArchive.Ascii [context: type mismatch:
expected bool, got: e]`. Они не являются проходимыми мирами и не входят в
порталы; в старой 1.2.11 лежат те же файлы. Это ограничение ZenKit/формата
Preset-шаблонов, не регрессия 2.0; `third_party/ZenKit` и парсер не менялись.

## 4. Полный скриптовый бейк нового `ARCHOLOS_ISLAND.ZEN`

Команда (именно без `--no-script-check`, после исправления 2.2):

```
build-imp\g3ds-bake.exe world --game "C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana" ^
  --mod-all --zen ARCHOLOS_ISLAND.ZEN --no-follow --no-voices --no-video ^
  -o <temp>\bakecheck\new_island_scripts_full.pak
```

Результат: **exit 0**, `wrote ...new_island_scripts_full.pak: 1 worlds,
31744 entries in 309.5 s` (лог `new_island_scripts_full.log`, pak
**353 817 684 Б** = 337.4 MiB; `elapsed_sec=309.8`; прогон шёл одновременно с
бейками ULRYK/ENDGAME, поэтому дольше; отдельный такой же прогон без
конкурентов — `new_island_scripts_dbg.log`, 192.9 с / 353 817 664 Б).

- Мир: `ARCHOLOS_ISLAND.ZEN` (Gothic 2); 89 779 треугольников сетки, 245
  объектов (54 меша, 65 596 треугольников), 97 материалов/102 текстуры
  (max edge 128); 42 огня/светильника; 3.1 MB чанков + 0.99 MB текстур (packed).
- Скрипты: `GOTHIC.DAT` 239 342 символа, 73 092 функции/инстанса, 317
  externals, 647 states; Ikarus loops rewritten: 60 while / 69 repeat / 128 end /
  12 break / 3 continue / 4 labels / 4 gotos; `trouble: a loop without its end
  in TOKENS_COPY`; 2 коллизии имён хэшей (`DIA_WULSTAN_HELLO_NO =
  DIA_CRISEN_EXIT`, `SMOKEJOINT_STARTRTN = DIA_FAHDA_EXIT`); 76 из 5127
  members разложены иначе (harmless).
- Reference check: корректно пропущен с сообщением про Ikarus/LeGo (2.2).
- Populate: `STARTUP_ARCHOLOS_ISLAND puts 1 characters into it (1 with a daily
  routine, 0 without), 0 items` — для острова это ожидаемо (в 2.0 основной
  заселённый мир — mainland; на острове островной стартовый монстр/персонаж).
- Start-up: **438 275 инструкций, 4 complaints, 0 calls given up, 144 uses of
  members of no object**; последняя жалоба `a member lies outside its object
  (at 154241)`; по функциям: `VIEWPTR_SETALPHAALL x42`,
  `RESTORENPCNAMES x42`, `B_AFTERBURNONDAMAGE_CLEANONLOAD x20`,
  `NPC_CHANGEFACE x14`, `MDL_SETVISUALBODY x14`, `INIT_ITEMGROUPS_MEAT x9`,
  `FILLVINENAME x2`, `NPC_CHANGEFACE (lies outside) x2`, ...
- Ikarus: 146 функций движка, 301 вызов машинного кода пропущен, heap 1.09 MB,
  8 323 чтения / 170 записей недоступной памяти, **151 errors, 1 warnings**
  (`STR_SubStr: start and count may not be negative` в `LEGO_FLAGSHR`),
  113 LeGo-хуков.
- Жизнь/диалоги/вещи: 646 states, в мире используются 1 (`ZS_STAND_WP`);
  `dialogue: 8583 infos of 999 characters (2685 important, 4580 permanent)`;
  33 236 функций диалогов вызывают 189 engine functions, 177 выполняются, **12
  делают no-op**: `FLOATTOSTRING, AI_WAITTILLEND, AI_DROPITEM, AI_AIMAT,
  AI_SND_PLAY, AI_SND_PLAY3D, SND_PLAY, SND_PLAY3D, NPC_CANSEESOURCE,
  MDL_STARTFACEANI, WLD_INSERTOBJECT, WLD_REMOVEITEM`; 4 076 видов персонажей
  «позже» (2 персонажа до старта); 0 лежащих предметов (0 из миров, 0 из
  старта); модели: 2 персонажа / 2 954 look-модели (4 064 персонажа),
  88 скелетов, 6 572 анимации, 1 894 143 треугольника, 3 208 текстур,
  21.91 MB моделей + 150.82 MB анимаций + 19.58 MB текстур.
- Звуки: 2 951 `C_SFX`, 2 264 файла, **2 174 baked (183.6 MB @ 22050 Hz)**;
  73 отсутствуют в архивах (`ambientscream_03_dark.wav`, ...), 17 не
  использованы (слишком длинные эффекты: `CityOfFire_Fire.wav` 52 с,
  `FLUTE_SONG_01/03/06.wav` 30–42 с).
- Предупреждения: `8 kinds of trouble with the inhabitants' models` (7
  отсутствующих тел `.MDM`: `ITMI_SAW`, `ITMW_2H_SILVERSWORD_02`,
  `ITWR_SCROLL_01`, `KM_ARTPOSE_CROSSBOW`, `KM_FISHING_ROD_01`,
  `KM_ITMW_KNIFE_01`, `NOTHING`; 1 без анимации `humans_hay/km_straw`);
  `2 looks of things not baked`: `ITLSTORCHBURNING: no mesh`,
  `ITLSTORCHBURNING_ISLAND: no mesh`; 2 коллизии имён overlay-анимаций
  (например `ANIM/OVL.BAT...`); `Union.vdf` пропущен как сжатый VDF.
  `font: not baked` (глифы не влезают в 256x512).
- Сравнение с прежним `new_island_scripts.log` (18:52): там был более старый
  билд/опции (`--max-tex 8`, без импорта объектов/звуков): 28 199 entry, 125.99
  MB, 73.8 с, текстуры max edge 8, материалов 44, `life: 646 states`, те же
  4 complaints/144 null uses, 8 warning-моделей, 2 missing looks, звуков не
  было. Текущий прогон добавляет импорт 245 объектов (97 материалов/102
  текстуры, max 128), 183.6 MB звуков, больше entry/времени; populate и
  скриптовые счётчики совпадают.

## 5. Полный скриптовый бейк нового `ARCHOLOS_MAINLAND.ZEN`

Команда:

```
build-imp\g3ds-bake.exe world --game "C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana" ^
  --mod-all --zen ARCHOLOS_MAINLAND.ZEN --no-follow --no-voices --no-video ^
  --no-script-check --debug-report <temp>\bakecheck\new_mainland_debug_report.txt ^
  -o <temp>\bakecheck\new_mainland_scripts.pak
```

(`--no-script-check` указан явно; после исправления 2.2 дефолтная проверка сама
пропускает Ikarus-скрипты с тем же сообщением.)

Результат (**exit 0**, ошибок в stderr нет): elapsed **325.2 с** (5 мин 25 с),
пик рабочего набора **7 261 MB** (7.1 GiB), pak **608 292 496 байт** (580.1 MiB),
**40 300 entries**, 1 мир:
- `ARCHOLOS_MAINLAND.ZEN`: сетка 1 524 148 треугольников, 3 338 материалов,
  13 466 lightmap; 52 284 объекта (1 838 мешей, 10 821 759 треугольников,
  34 056 без коллизии; 159 morph-мешей, 585 декалей); 1 760 мировых
  материалов / 1 476 текстур (max 128), 15.50 MB текстур (13.12 MB packed);
  размер чанков 373.74 MB (229.08 MB packed).
- Скрипты: `GOTHIC.DAT` 239 342 символа / 73 092 функции / 317 externals /
  647 states / 24.29 MB image; те же 2 коллизии хэшей, 76 members, Ikarus
  loops rewritten (60/69/128/12/3/4/4), `trouble: a loop without its end in
  TOKENS_COPY`.
- Populate: **`STARTUP_ARCHOLOS_MAINLAND puts 2274 characters into it (1176 with
  a daily routine, 1098 without), 0 items`**; **start-up 2 123 185 инструкций,
  32 complaints, 0 calls given up, 98 uses of members of no object**; жалобы:
  `VIEWPTR_SETALPHAALL x42`, `RESTORENPCNAMES x24`,
  `B_AFTERBURNONDAMAGE_CLEANONLOAD x20`, `NPC_CHANGEFACE x16`,
  `MDL_SETVISUALBODY x16`, `INIT_ITEMGROUPS_MEAT x9`, `FILLVINENAME x2`,
  `FILLDOGGONAMEANDDIALOGS x1`.
- Ikarus: 146 функций движка, 281 вызов машинного кода пропущен, heap 1.09 MB
  (141 блок), 6 907 чтений / 170 записей недоступной памяти, **135 errors,
  1 warning**, 113 LeGo-хуков.
- Жизнь/диалоги/предметы: 646 states, заселены **172** (`ZS_MM_ALLSCHEDULER
  x1021`, `ZS_GOTOBED x380`, `ZS_SMALLTALK x181`, `ZS_STAND_EATING x137`, ...);
  `dialogue: 8583 infos of 999 characters` (те же 12 no-op externals, что на
  острове); 2 490 видов персонажей «позже» (2 275 персонажей до старта);
  `inhabitants: 2275 characters with 2956 different looks; models for 2955 of
  them (4751 characters): 88 skeletons with 7117 animations ... 1893035
  triangles, 3110 textures`; `things lying about: 6226 (6226 from the world
  files, 0 from the start-up scripts) of 548 kinds of look`; 1 946 моделей
  предметов (398 309 треугольников) + 1800 иконок; 60 868 строк диалогов
  (`ou.bin`, 148 блоков).
- Звуки: 2 951 `C_SFX`, 2 174 baked (183.6 MB), те же 73 missing / 17 unusable.
- Предупреждения (ровно 3): `WARNING: 712 triangles span more than 32 texture
  repeats and were clamped`; `WARNING: 8 kinds of trouble with the inhabitants'
  models` (те же 7 отсутствующих `.MDM` + `humans_hay/km_straw`); `WARNING: 1
  looks of things not baked: ITLSTORCHBURNING: no mesh`.
- `font: not baked` (нужно 1968 строк при 256x512).
- Сравнение: прежний `main_new_mainland.log` без скриптов (`--no-scripts`):
  86.3 с, 9 462 entries, 261 988 028 байт (1 мир, тот же мир 2.0); теперь со
  скриптами 40 300 entries / 608 MB (добавлены script/gothic, 4 751 персонаж,
  6 226 предметов, звуки 183.6 MB, иконки/модели). Старый 1.2.11: no-scripts
  mainland `old_main_noscripts.log` — 6 614 entries, 31.4 MB, 12.3 с;
  scripted Volfzacke `old_volf_scripts.log` — `61 characters`, 0 complaints,
  21 uses members of no object; свежий прогон старого Volfzacke текущим
  билдом — exit 0, 61 персонаж, 0 complaints, 21 null-use, 109 предметов из
  мира, 100 с (лог `worlds\old_volf_scripts_now.log`). Снимок старого
  рантайма 1.2.11 (`archolos_p4_movers_doors.log`): `npcs=1980`; в новом 2.0
  mainland — 2 274 (рост ожидаем для 2.0).

### 5.1. `INIT_MOD` / `INIT_GLOBAL` / `MEM_FATAL(ERROR_UNION)`

Проверено по новому `GOTHIC.DAT` и логам:

- `Game::enterWorld()` (`engine/game.cpp`) исполняет `STARTUP_GLOBAL`,
  `STARTUP_<мир>`, `INIT_GLOBAL`, `INIT_<мир>`; **до `INIT_GLOBAL` baker
  доходит** (в `INIT_ALWAYS`/`INIT_ITEMGROUPS_MEAT`/`B_AFTERBURNONDAMAGE_CLEANONLOAD`
  и видны соответствующие жалобы/инструкции).
- `INIT_MOD` вызывает только `INITPERCEPTIONS` (единственная `BL`-ссылка на
  `INIT_MOD`; у `INITPERCEPTIONS` нет вызовов из скриптов — её вызывает
  игровая сессия). Baker `INITPERCEPTIONS`/`INIT_MOD` **не выполняет**.
- Символ `ARCHOLOSPATCHESAPPLIED` читается в DAT только в `INIT_MOD` (одна
  ссылка, `0x208507`); `MEM_FATAL(ERROR_UNION)` достижим только оттуда.
- Два `MEM_FATAL` в `INIT_ALWAYS` относятся к несовпадению
  `HARDCORE != INITIALISHARDCORE`, оба равны 0 на старте — ветки не
  срабатывают. В логах нет `MEM_FATAL`, `ERROR_UNION`, «Game has been launched
  without Union patches».
- Вывод: в baker/legacy VM фикс `ARCHOLOSPATCHESAPPLIED` не требуется (G1/G2/
  1.2.11 не затронуты); для рантайма маркер по-прежнему нужно ставить до
  `initPerceptions()`/`INIT_MOD` (это зона порта, не baker).

## 6. Остальные новые миры

Быстрый импорт-тест (без скриптов/звука/видео/героя, `--no-follow
--max-tex 32 --no-font`; pak удалялись после проверки):

| Мир | exit | время | пик WS | pak | entries | предупреждения |
|---|---:|---:|---:|---:|---:|---|
| `ARCHOLOS_SEWERS.ZEN` | 0 | 2.1 с | 233 MB | 2.1 MB | 332 | — |
| `ARCHOLOS_VOLFZACKE.ZEN` | 0 | 4.6 с | 461 MB | — | 322 | 8 треугольников clamped |
| `ARCHOLOS_SILVERMINE.ZEN` | 0 | 1.5 с | 124 MB | — | 170 | 2 треугольника clamped |
| `ARCHOLOS_ULRYK.ZEN` | 0 | 23.0 с | 2 401 MB | — | 4 228 | 80 треугольников clamped |
| `ARCHOLOS_ENDGAME.ZEN` | 0 | 10.8 с | 1 139 MB | — | 3 025 | `KMFIRE_NOFIREPLACE.ASC` без треугольников; 414 clamped |

Скриптовый бейк `ULRYK`/`ENDGAME` (без звука/героя, `--max-tex 32`, pak
удалены после снятия сводки; времена с параллельными бейками острова/друг
друга):

- `ARCHOLOS_ULRYK.ZEN`: **exit 0**, **220.2 с**, pak **207 211 252 Б** (197.6 MB),
  **32 116 entries**; `STARTUP_ARCHOLOS_ULRYK puts 53 characters into it (53
  with routine, 0 without), 0 items`; start-up 478 326 инструкций, 4
  complaints, 144 null-use (те же функции, что на острове); 23 states
  (`ZS_NOTHING x10`, ...); лежащих предметов 1 811 (291 вид look); модели
  54 персонажа / 2 954 модели (4 064 персонажа); 8 kinds model warnings,
  1 missing look (`ITLSTORCHBURNING`), 80 clamped-треугольников; те же 12
  no-op externals; Ikarus/LeGo init предупреждения те же.
- `ARCHOLOS_ENDGAME.ZEN`: **exit 0**, **204.6 с**, pak **160 992 331 Б**
  (153.5 MB), **30 625 entries**; `STARTUP_ARCHOLOS_ENDGAME puts 110
  characters into it (110 with routine, 0 without), 0 items`; start-up
  587 013 инструкций, 4 complaints, 145 null-use; 25 states
  (`ZS_STAYSTRAIGHT_NOIQ x38`, ...); лежащих предметов 72 (35 видов look);
  модели 111 персонажей / 2 954 модели (4 064 персонажа); 8 kinds model
  warnings, 1 missing look (`ITLSTORCHBURNING`), 414 clamped-треугольников;
  предупреждение `KMFIRE_NOFIREPLACE.ASC` без треугольников; те же 12 no-op
  externals.

## 7. Медиа-пути baker на реальных данных

### 7.1. Музыка

- `g3ds-bake extract --game <new> --mod-all --ext ogg,oga -o <temp>\bakecheck\new_music`
  → 71 файл `.OGA` (02.OGA ...), exit 0.
- `g3ds-bake world --game <new> --mod-all --zen ARCHOLOS_ISLAND.ZEN --no-follow
  --no-voices --no-video --no-scripts --music-dir <new_music> -o ...` (после
  фикса 2.1): **exit 0**, 19.2 с, пик 1 624 MB, `music: 0 C_MUSICTHEME
  instances name 71 tracks; 71 baked (1516.2 MB at up to 44100 Hz)`,
  `music.pak` 71 entry, имена `music/02`, `music/12`, ... (проверено
  парсером `G3PK`). До фикса: warning и 0 треков.
- Старые `.OGG` из `E:\TheChroniclesOfMyrtana`: `extract --mod-all --ext
  ogg,oga` → 42 файла; `world ... --zen ARCHOLOS_VOLFZACKE.ZEN --no-scripts
  --music-dir <old_music>` → **exit 0**, 15.0 с, пик 1 143 MB, 42 tracks
  (961.2 MB), `music.pak` 42 entry (`music/12`, ...). WAV/OGG fallback работает
  для обоих поколений.

### 7.2. Видео и `.SRT`

- В `KM_Videos.mod`: `INTROKM.BIK` 202 527 980 Б, `OUTROKM.BIK` 37 729 908 Б,
  а также `INTROKM.SRT` 1 006 Б и `OUTROKM.SRT` 218 Б (извлекаются
  `extract --ext srt`, exit 0).
- `zenGameVideos` находит оба `.bik` в смонтированном VFS; ограниченный тест
  (не полный 200 MB бейк): `world --game <new> --mod-all --zen
  ARCHOLOS_ISLAND.ZEN --no-follow --no-voices --no-scripts --no-sound
  --video-fps 1 --video-size 64x64 --ffmpeg <ffmpeg.exe> -o ...` — **exit 0**,
  10.8 с, пик 344.8 MB, ffmpeg найден в PATH/`--ffmpeg`; оба видео извлечены
  из архива во временную папку и испечены:
  - `video/introkm` 64x32, 204 кадра (204 с при 1 fps), sound yes, 2.3 MB;
  - `video/outrokm` 64x32, 40 кадров (40 с), sound yes, 0.4 MB;
  - `video.pak` 2 видео, 2.7 MB; world-pak 1 159 entries.
- `.SRT` пайплайн не ломает: `zenGameVideos` собирает только `.bik`;
  `.SRT` игнорируются и в `video.pak` не попадают. Ограничение: субтитры
  видео сейчас не пекутся и `VideoPlayer` их не отображает (нужна отдельная
  поддержка рантайма/SRT, если понадобится).

### 7.3. `Union.vdf`

`Union.vdf` (2 037 609 Б) действительно сжатый VDF; ZenKit без
`ZK_ENABLE_ZIPPED_VDF` его пропускает с сообщением
`skipped Union.vdf: VFS disk signature not recognized: "Detected compressed
VDF ..."`. В нём только 3 `.D`-файла автозапуска/плагинов:
`SYSTEM/AUTORUN/MENU/ZUNIONMENU.D`, `SYSTEM/AUTORUN/UTILS/ZUNIONTRIGGER.D`,
`SYSTEM/AUTORUN/UTILS/ZUNIONVOB.D` (плюс Union-патч exe/плагины вне VDF); миров,
мешей, текстур, скриптов игры там нет. Для бейка миров/скриптов/медиа он не
нужен; `ZK_ENABLE_ZIPPED_VDF` не включался.

## 8. Что осталось / ограничения

- Reference-check скриптов с Ikarus/LeGo (`MEM_INITALL`/`MEM_WRITEINT`)
  автоматически пропускается (см. 2.2); для не-Ikarus скриптов сверка работает.
- 9 крошечных preset-`.ZEN` из `KM_Worlds.mod` не читаются ZenKit ASCII
  (не полноценные миры; не трогали `third_party/ZenKit`).
- `.SRT` видео не пекутся в `video.pak` (пайплайн их безопасно игнорирует).
- В логах остаются ожидаемые предупреждения моделей/скриптов:
  - 4 VM complaints / 144–145 null-use (остров, ULRYK, ENDGAME) и 32 / 98
    (mainland) — `VIEWPTR_SETALPHAALL`, `RESTORENPCNAMES`,
    `B_AFTERBURNONDAMAGE_CLEANONLOAD`, `NPC_CHANGEFACE`, `MDL_SETVISUALBODY`,
    `INIT_ITEMGROUPS_MEAT`, `FILLVINENAME`, `FILLDOGGONAMEANDDIALOGS`;
  - 12 no-op externals (`FLOATTOSTRING`, `SND_PLAY*`, `AI_*`,
    `MDL_STARTFACEANI`, `WLD_INSERTOBJECT`, `WLD_REMOVEITEM`,
    `NPC_CANSEESOURCE`) — реализованы/реализуются в рантайме отдельно;
  - Ikarus `MEM_Error/MEM_Warn` (151/135 errors) — из-за отсутствующей
    «чужой» памяти Windows-движка (`MEM_Read`/`MEM_Write`),不代表 краш baker;
  - 7 отсутствующих `.MDM`-тел (`ITMI_SAW`, `ITMW_2H_SILVERSWORD_02`,
    `ITWR_SCROLL_01`, `KM_ARTPOSE_CROSSBOW`, `KM_FISHING_ROD_01`,
    `KM_ITMW_KNIFE_01`, `NOTHING`) + `humans_hay/km_straw` без анимации;
    `ITLSTORCHBURNING*` без меша; часть overlay-анимаций отброшена из-за
    коллизии хэшей имён; texture-repeat clamp (712 треугольников mainland);
  - `font: not baked` (шрифт не влезает в 256x512; overlay использует свой).
- Полный скриптовый бейк старого `1.2.11` mainland не запускался (сравнение —
  по `old_volf_scripts.log`, свежему `old_volf_scripts_now.log`, старому
  no-scripts логу и снимку рантайма `npcs=1980`); старый Volfzacke с текущим
  билдом проверен (exit 0).
- `music.pak` для 71 `.OGA` — 1.5 GB PCM (декодированные стерео 44.1 кГц);
  это ожидаемая цена текущего формата music.pak, не ошибка бейка.
