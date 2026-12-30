# Archolos 2.0: 3DS overlay в host-сборке OpenGothic

Дата: 2026-12-21. Репозиторий: `C:\gothic3ds`.
Коммитов нет; пользовательские и чужие незакоммиченные правки не откатывались.
Временные сборки, логи и скриншоты: `C:\Users\vasya\AppData\Local\Temp\opencode\`.
3DSX/CIA в этом потоке не пересобирались.

## 0. Короткий вывод

- 3DS-game-overlay (`gamescript.cpp`, `gamesession.cpp`, `inventory.cpp`, `movealgo.*`,
  `serialize.cpp`, `dialogindex.h`, `definitions/svmdefinitions.cpp`,
  `compatibility/directmemory.*`, `cpu32.cpp`, `mem32.*`) теперь подключён и в host-ядро
  `g3og`. Для этого добавлен host-совместимый слой ZenKit raw-API и минимальные
  `__3DS__`-ветки/инлайн-хелперы в копии upstream-заголовков внутри build-каталога.
- На новом host-бинарнике (`build-overlay-host`, SHA256 `53A872A8…E1260D`):
  - `Game has been launched without Union patches!` **исчезла** во всех 2.0-логах;
  - появилась строка `[og] Archolos 2.0 engine callbacks detected`, реально
    отрабатывает `suppress LoadLibrary: KmLib.dll`; `ERROR_UNION`, `MEM_FATAL`,
    `no external registered` — **0**;
  - 16 `TODO: mem_gothoptexists/mem_setgothopt` **исчезли** (заменены
    `ArcholosGothOptions` overlay-слоем);
  - `Game version: 101`, `Save version: 2`, `world=… npcs=… hero=yes` остались;
  - `ARCHOLOS_SILVERMINE.ZEN` — exit 0, `npcs=63`; `ARCHOLOS_MAINLAND.ZEN --frames 1` —
    exit 0, `npcs=2275`, ~9.9 с, пик ~2.0 ГиБ; `ARCHOLOS_ISLAND.ZEN` — exit 0,
    `npcs=2` (0 падений в 35 прогонах);
  - старая 1.2.11 (`old_vfsmat`): Volfzacke `npcs=62` (exit 0), Mainland `npcs=1980`
    (exit 0), `Game version: 23`, `Save version: 1`, без Union-предупреждения.
- Падение `ARCHOLOS_ISLAND.ZEN` (`0xC0000005`) воспроизведено на старом бинарнике
  **3/12** и на контрольной сборке текущего дерева **без overlay** **2/18**.
  С overlay — **0/35**. WER: fault address `0x30cce9`, падение после записи PNG,
  последняя строка stderr — `insertPlayer: invalid waypoint, using fallback` (эта же
  строка есть и в успешных прогонах, с падением не связана). После включения overlay
  падение не воспроизводится; отдельный guard для spawn не понадобился.
- `test_og_script`: `new_GOTHIC.DAT` — 663 проверки / 0 ошибок, `old_GOTHIC.DAT` —
  303 / 0 (совпадает с эталонным `build-media-host`; в задаче ожидание 674/176
  относится к более раннему счётчику, регрессии нет).
  `test_og_backend` — 2940/0, `test_og_pica` — 12/0.
- 3DS-совместимость изменённых overlay-файлов проверена отдельной
  `arm-none-eabi-g++ -fsyntax-only` компиляцией с `-D__3DS__` (все три файла — exit 0).
  Полная пересборка 3DSX оставлена следующему потоку.

## 1. Что подключено в host (изменения)

### 1.1. `port/opengothic/CMakeLists.txt`

- Добавлена опция `G3DS_OG_HOST_OVERLAY` (по умолчанию `ON`). При `OFF` CMake ведёт
  себя как раньше (использована для контрольного замера Island crash).
- При `ON` в `build/.../upstream/common/...` копируются все общие файлы из
  `port/opengothic/3ds/game/**`:
  - `game/gamescript.cpp`
  - `game/gamesession.cpp`
  - `game/inventory.cpp`
  - `game/movealgo.h`, `game/movealgo.cpp`
  - `game/serialize.cpp`
  - `game/dialogindex.h`
  - `game/definitions/svmdefinitions.cpp`
  - `game/compatibility/directmemory.h`, `directmemory.cpp`
  - `game/compatibility/cpu32.cpp`
  - `game/compatibility/mem32.h`, `mem32.cpp`
  - плюс необходимый для `gamescript.cpp` (`AiQueue::aiShootAt/aiSndPlay/aiSndPlay3D`)
    overlay `world/aiqueue.h`, `world/aiqueue.cpp`.
- CMake-аналог sed-правок Makefile (строки 261–265) для `asyncspeech.h/.cpp`:
  `#include "dialogindex.h"`, поле `DialogIndex outputUnits;`, использование
  `outputUnits` в `messageByName`/`messageTimeCached`/`messageTime`.
- Инлайн-добавления только в копии upstream-заголовков внутри build-дерева
  (исходники `third_party/OpenGothic` не менялись, layout классов не менялся):
  - `npc.h`: `isTransformed()`, `modelScale()`, `legacyBody/Head/BodyTex/Skin/HeadTex/TeethTex`
    (нужны `gamesession.cpp` и `swapTriaActors` в `directmemory.cpp`);
  - `dynamicworld.h`: `maxWaterY()` (`+inf`, как в non-3DS ветке overlay) и
    `rayBlocked()` (через `ray(from,to).hasCol`);
  - `pose.h`: `hasMoveMotionNow() -> true` (на host консервативно всегда считаем, что
    root motion есть; 3DS-оптимизация пропуска тика не включается).
- В `g3og` добавлены `include`-пути `engine`, `core/include`, а также
  `compat/zenkit/include` (раньше `zenkit`), и исходник `src/og_zenkit_host.cpp`.
- `g3og`/`g3og_port`/`g3ds-og-host`/`test_og_script`/`test_og_backend` теперь видят
  overlay-версии `GameScript`, `GameSession`, `Inventory`, `MoveAlgo`, `Serialize`,
  `DirectMemory`, `Cpu32`, `Mem32`, `SvmDefinitions`, `AiQueue` и host-расширенный
  заголовок ZenKit. Линковка `g3og_port -> g3og` циклов не потребовала.

### 1.2. Host-совместимость ZenKit (`port/opengothic/compat/zenkit/include`, `src/og_zenkit_host.cpp`)

3DS-версия `directmemory.cpp`/`gamescript.cpp` использует расширения ZenKit,
которых нет в закреплённой upstream-ревизии (`ddf27de…`):
`popStringViewFast`/`push_concat_strings`/`push_int_string`, `register_external_raw`,
`override_function_raw(_naked)`, `popIntFast/pushIntFast/popRefFast/...`,
`getIntFast/setIntFast/getFloatFast/setFloatFast`, `get/setInstanceFast`,
`set_int_raw/get_int_raw` и `DaedalusVm::RawOverrideFn`.

Вместо изменения `third_party/OpenGothic` или upstream ZenKit сделано:

- в `port/opengothic/compat/zenkit/include/zenkit/` лежат копии двух заголовков
  закреплённой ревизии `DaedalusScript.hh`/`DaedalusVm.hh` с **методами-обёртками**
  (без изменения состава полей, виртуальных функций и ABI — host линкуется с обычным
  `zenkit` из `build-imp/_deps/zenkit-src`);
- `port/opengothic/src/og_zenkit_host.cpp` реализует не-инлайн методы
  (`register_external_raw`, `override_function_raw(_naked)`, `set_*_raw`, `get_int_raw`)
  поверх штатных `_m_externals`/`_m_function_overrides` и штатных геттеров/сеттеров;
- `FastRef` на host хранит `shared_ptr` контекста (keepalive), чтобы не получить
  висячий указатель при `popRefFast()`.

3DS-сборка эти файлы не использует: `Makefile` подключает свой
`port/opengothic/3ds/zenkit/include` первым и не добавляет
`compat/zenkit/include` в `OG_INCLUDES`.

### 1.3. Минимальные host-ветки в общих overlay-файлах

3DS-ветки сохранены без изменений:

- `port/opengothic/3ds/game/movealgo.cpp`:
  - `WAKE_NPC_TICKET(npc)` — на 3DS `npc.ticket.wake()`, на host `(void)npc`
    (scheduler-ticket есть только в 3DS-overlay `Npc`); заменены 5 вызовов
    `npc.ticket.wake()`.
  - `applyRotation`: на 3DS используются поля `angleSin/angleCos`, на host —
    `std::sin/std::cos(npc.rotationRad())` с той же формулой.
- `port/opengothic/3ds/game/gamescript.cpp`: `ai_waittillend` на 3DS вызывает
  `Npc::aiWaitTillEnd`, на host — эквивалентная постановка fence/wait в `AiQueue`
  через публичные `isAiBusy()/aiPush()` (свой счётчик fence).
- `port/opengothic/3ds/game/compatibility/directmemory.cpp`: `TELEPORTNPCTOWP` на
  3DS вызывает `Npc::teleportToPoint`, на host — упрощённый аналог
  `attachToPoint(nullptr); setPosition(wp->groundPos); updateTransform();`.
- `tests/mock3ds/3ds.h`: добавлены no-op `LightLock`, `LightLock_Lock`,
  `LightLock_Unlock` — без них `test_og_pica` не собирался на текущем
  `platform/3ds/gfx_c3d.cpp` (это не было связано с overlay, но мешало проверке
  `test_og_pica`).

Не копировались в host остальные 3DS-overlay рендера/физики/`npc.cpp`:
`npc.cpp`, `worldobjects.cpp`, `physics/*`, `graphics/*` завязаны на 3DS
Legacy/PICA/собранные collision-кэши и заменяют upstream-путь, не нужный для
проверки KmLib/callback/save. Их отсутствие компенсировано инлайн-хелперами выше.

## 2. Сборка host

```powershell
$env:Path = 'C:\msys64\ucrt64\bin;' + $env:Path
cmake -G Ninja -S C:/gothic3ds -B C:\Users\vasya\AppData\Local\Temp\opencode\build-overlay-host `
  -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_C_COMPILER=C:/msys64/ucrt64/bin/gcc.exe `
  -DCMAKE_CXX_COMPILER=C:/msys64/ucrt64/bin/g++.exe `
  -DG3DS_WITH_ZENKIT=ON -DG3DS_OPENGOTHIC=ON -DG3DS_BUILD_TESTS=ON `
  -DFETCHCONTENT_SOURCE_DIR_ZENKIT=C:/gothic3ds/build-imp/_deps/zenkit-src
cmake --build <build> --target g3ds-og-host test_og_script test_og_backend test_og_pica -j 8
```

Результат: все четыре цели собраны и слинкованы (включая `g3ds-og-host.exe`
12 867 184 Б, SHA256 `53A872A8C67338EBFCCC8459651BF3CAF70B7D5A0B275A7B5BB4EF7F8AE1260D`).

Примечание: полная сборка `all` в этом temp-каталоге упирается в не связанный с
задачей `tests/test_core.cpp` (`fmemopen`/`Sleep` не объявлены под UCRT64). Целевые
таргеты и остальные тесты (`pica_replay`, `test_audio_bake`, `test_media_bake` и т.д.)
собраны успешно.

## 3. Тесты

| Тест | Результат |
|---|---|
| `test_og_script new_GOTHIC.DAT` | **663 checks, 0 failures**, exit 0 (контрольный `build-media-host` — те же 663/0) |
| `test_og_script old_GOTHIC.DAT` | **303 checks, 0 failures**, exit 0 (контрольный `build-media-host` — те же 303/0) |
| `test_og_backend` | **2940 checks, 0 failures**, exit 0 |
| `test_og_pica` | **12 checks, 0 failures**, exit 0 |

Пути к DAT: `C:\Users\vasya\AppData\Local\Temp\opencode\new_GOTHIC.DAT`,
`old_GOTHIC.DAT`. Ожидаемые в задаче `674/176` не совпадают с текущим
`test_og_script.cpp`/данными: 663/303 — это актуальный счётчик последнего эталона
`build-media-host` (до наших правок), регрессии нет.

## 4. Host smoke на Archolos 2.0 и 1.2.11

Использованы готовые VFS-материалы из `hostsmoke`:
- 2.0: `hostsmoke\vfsmat\g3og-v3-9150cb6437d25cbc`
- 1.2.11: `hostsmoke\old_vfsmat\g3og-v3-d5bb8ad944bc8f38`

Логи/PNG: `C:\Users\vasya\AppData\Local\Temp\opencode\overlay-smoke\final_*`.

### 4.1. 2.0: Silvermine / Island / Mainland

| Мир | exit | Время | Результат |
|---|---:|---:|---|
| `ARCHOLOS_SILVERMINE.ZEN --frames 1` | 0 | 1.1 с | `world=ARCHOLOS_SILVERMINE.ZEN npcs=63 hero=yes`, `nonblack=95576 distinctColors=176` |
| `ARCHOLOS_ISLAND.ZEN --frames 1` | 0 | 0.7–1.1 с | `world=ARCHOLOS_ISLAND.ZEN npcs=2 hero=yes`, `nonblack≈95840 distinctColors=195..196`; 35/35 без падений |
| `ARCHOLOS_MAINLAND.ZEN --frames 1` | 0 | 9.9 с (первый прогон 16.5 с) | `world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=yes`, `nonblack=94087..94096 distinctColors=160`; пик ~2.0 ГиБ |

Ключевые строки (Silvermine / Island / Mainland):

| Строка / счётчик | Silvermine | Island | Mainland |
|---|---:|---:|---:|
| всего строк stderr | 204 | 203 | 1546 |
| `Game has been launched without Union patches!` | **0** | **0** | **0** |
| `[og] Archolos 2.0 engine callbacks detected` | **1** | **1** | **1** |
| `suppress LoadLibrary: KmLib.dll` | **1** | **1** | **1** |
| `ERROR_UNION` / `MEM_FATAL` / `no external registered` | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 / 0 |
| `TODO: mem_*` (`mem_gothoptexists/setgothopt`) | **0** | **0** | **0** |
| `Game version:       101` / `Save version:       2` | 1 / 1 | 1 / 1 | 1 / 1 |
| `not implemented call [HookEngineI]` | 112 | 112 | 112 |
| `deref:` / `mem_readint` / `mem_writeint` failure | 8 / 16 / 14 | 8 / 16 / 14 | 8 / 16 / 13 |
| `unable to load` (ассеты/`Union.vdf`) | 3 | 1 | 10 |
| `insertPlayer: invalid waypoint` | 0 | 1 | 0 |
| `List_ForFS: No valid pointer` | 0 | 0 | 444 |
| `[start/end of stacktrace]` | 1 | 1 | 445 |

Что нового дал overlay в логах: реальные `Archolos 2.0 engine callbacks detected`,
`suppress LoadLibrary: KmLib.dll` (и `KERNEL32.DLL` в части прогонов), отсутствие
Union-warning и `TODO: mem_gothopt*`; активировался `DirectMemory`, поэтому часть
PC-адресов теперь читается/пишется (`mem_readint/writeint/deref` — по-прежнему
ожидаемые `address translation failure`, включая новые `0x00495b9a..9f` на Island).
Остаются прежние PC-специфичные заглушки: `HookEngineI`, неразрешённые
LeGo-адреса, `OCNPC__REMOVEEFFECT`, отсутствующие меши/particle-системы,
`List_ForFS` на Mainland, `no "Gothic.ini" file in path` и пропуск сжатого
`Union.vdf` (`Detected compressed VDF`) — не блокируют загрузку/рендер.
Сохранение игры (по F5/меню) смоуком не выполнялось; проверены загрузка
`Save version: 2` и юнит-тесты save-meta в `test_og_script`.

### 4.2. Регрессия 1.2.11

| Мир | exit | Время | Результат |
|---|---:|---:|---|
| `ARCHOLOS_VOLFZACKE.ZEN --frames 1` | 0 | 3.0 с | `world=ARCHOLOS_VOLFZACKE.ZEN npcs=62 hero=yes`, `nonblack=85336 distinctColors=203` |
| `ARCHOLOS_MAINLAND.ZEN --frames 1` | 0 | 22.7 с | `world=ARCHOLOS_MAINLAND.ZEN npcs=1980 hero=yes`, `nonblack=94312 distinctColors=145` |

В старых логах: `Game version: 23`, `Save version: 1`, нет
`Game has been launched without Union patches!`, нет `ERROR_UNION`/`MEM_FATAL`/`no
external registered`; `TODO: mem_*` тоже 0 (DirectMemory overlay обрабатывает
опции через `ArcholosGothOptions`). Остаются ожидаемые 81 `HookEngineI` (Volf),
`TODO`/`deref`/LeGo PC-сообщения.

## 5. Разбор падения `ARCHOLOS_ISLAND.ZEN` (0xC0000005)

### 5.1. Воспроизведение

- **Старый бинарник** `build-wave-runtime-host` (22:17:18, без overlay):
  **3 падения из 12** (`exit=-1073741819` = `0xC0000005`), stdout пуст (буфер не
  сброшен), PNG уже записан, последняя строка stderr —
  `[og:E] insertPlayer: invalid waypoint, using fallback`.
- **Контрольная сборка текущего дерева с `-DG3DS_OG_HOST_OVERLAY=OFF`**
  (`build-overlay-control-off`): **2 падения из 18** (`--frames 0/1/2`), та же
  картина: PNG есть, stdout пуст, последняя строка stderr — `insertPlayer…fallback`,
  в логе остаются `Game has been launched without Union patches!` и 16 `TODO: mem_*`.
- **Новый бинарник с overlay**: **0 падений из 35** (6 начальных + 24 стрессовых
  `--frames 0/1/2` + 5 финальных), во всех прогонах exit 0, PNG 275–277 КБ,
  `world=ARCHOLOS_ISLAND.ZEN npcs=2 hero=yes`.

### 5.2. Что даёт WER для старого падения

В журнале Application (Event ID 1000/1001) для `g3ds-og-host.exe`:
`0xc0000005`, faulting address `0x000000000030cce9` (модуль
`g3ds-og-host.exe`, version `0.0.0.0`); `Report.wer` без дампа, отладчика
`gdb/cdb` в окружении нет. Падение происходит **после** успешного рендера/записи
PNG и после `New game started`/`insertPlayer` — то есть на завершении/деструкторах
(или из-за порчи памяти ранее), а не при загрузке мира/спавне.

### 5.3. Связь с `insertPlayer` и статус

`insertPlayer: invalid waypoint, using fallback` — штатная ветка upstream для
островного/старого мира (имя стартового waypoint из `STARTUP_*` не находится,
используется `startPoint()`). Строка присутствует и в падавших, и в успешных
прогонах (старый/контроль/новый), герой во всех случаях создаётся (`hero=yes`) и
мир рисуется. С падением напрямую не связана; guard/изменение spawn не требовались.

Причина падения локализована как проявляющаяся только без 3DS game-overlay
(в upstream-пути `DirectMemory`/`GameScript`): после подключения overlay (с его
`DirectMemory`, KmLib/callback-ветками, `GameSession`/`GameScript`) падение
перестало воспроизводиться (0/35 против 3/12 и 2/18). Дополнительный бинарный
поиск конкретного overlay-файла не проводился; рискованных правок в upstream-коде
и fallback-spawn не вносилось.

## 6. 3DS-совместимость

- `Makefile` не менялся; новые файлы (`compat/zenkit/include`, `og_zenkit_host.cpp`)
  в 3DS-сборку не попадают; CMake-опция `G3DS_OG_HOST_OVERLAY` — только host.
- Изменения в общих overlay-файлах (`movealgo.cpp`, `gamescript.cpp`,
  `directmemory.cpp`) сохраняют исходные `__3DS__`-ветки; host-варианты закрыты
  `#ifdef __3DS__`/`#else`.
- Проверка компиляции 3DS-веток выполнена отдельно (без линковки/пересборки 3DSX):
  `arm-none-eabi-g++ -fsyntax-only` с флагами `Makefile` (`-D__3DS__`,
  `-march=armv6k`, devkitARM/libctru) для `movealgo.cpp`, `gamescript.cpp`,
  `compatibility/directmemory.cpp` — **exit 0** для всех трёх.
- Полную 3DS-сборку/пересборку `gothic3ds.3dsx` нужно выполнить отдельно после
  этого потока (в текущем `build-3ds/og_src` копии обновятся правилами `Makefile`).

## 7. Артефакты

`C:\Users\vasya\AppData\Local\Temp\opencode\`:
- `build-overlay-host\port\opengothic\{g3ds-og-host,test_og_script,test_og_backend,test_og_pica}.exe`
- `build-overlay-control-off\port\opengothic\g3ds-og-host.exe`
- `overlay-smoke\`:
  - `final_silver.{out,err,png}`, `final_island_{1..5}.{out,err,png}`,
    `final_mainland.{out,err,png}`, `final_old_volf.{out,err,png}`,
    `old_mainland_f1.{out,err,png}`
  - `island_stress_summary.txt` (24 прогона), `old_island_summary.txt` (12),
    `ctl_island_summary.txt` (18), `island_r*.err` (6), `silver_f1.*`
  - `mainland_f1.*` (первый прогон с пиком ~2.0 ГиБ)
- `check3ds.sh` — отдельная syntax-проверка devkitARM.
