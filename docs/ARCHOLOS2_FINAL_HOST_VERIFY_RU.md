# Archolos 2.0: итоговая независимая host-проверка объединённого дерева

Дата: 2026-12-22. Репозиторий: `C:\gothic3ds`.
Режим: только чтение/сборка в отдельном temp-каталоге, коммитов нет, исходники,
`Makefile`/`CMakeLists.txt` и незакоммиченные правки не менялись.
3DS-сборка и Azahar не запускались (их проверяет отдельный поток).

Все артефакты проверки:
`C:\Users\vasya\AppData\Local\Temp\opencode\finalhost\`:
`configure.log`, `build.log`, `build-extra-tests.log`, `build-test_frames.log`,
`ctest.log`, `test_*.log/.err`, `smoke\*`.

## 0. Короткий вывод

- Свежая host-сборка в новом каталоге `finalhost\build` с `-DG3DS_OG_HOST_OVERLAY=ON`
  прошла: **exit 0**, 616 шагов Ninja, 0 ошибок; собраны все 8 запрошенных целей.
- Все профильные тесты прошли с **0 failures**:
  `test_og_script new_GOTHIC.DAT` — **855/0**, `old_GOTHIC.DAT` — **434/0**,
  `test_og_backend` — **2981/0**, `test_og_pica` — **12/0**,
  `test_zen` (с samples) — **11092/0**, `test_script` — **5326/0**,
  `test_audio_bake` — **18/0**, `test_media_bake` — **38/0**;
  `ctest` по этим целям — **7/7 Passed**.
- Известная несвязанная проблема UCRT64 подтверждена: `test_core` не компилируется
  (`fmemopen`, `Sleep` не объявлены); `test_frames` отдельно собирается и проходит
  **11353/0**.
- Host-smoke 2.0 (свежий `g3ds-og-host.exe`):
  `ARCHOLOS_SILVERMINE.ZEN` — exit 0, `npcs=63 hero=yes`;
  `ARCHOLOS_ISLAND.ZEN` — exit 0, `npcs=2 hero=yes`;
  `ARCHOLOS_MAINLAND.ZEN --frames 1` — exit 0, `npcs=2275 hero=yes`.
  Во всех 2.0-логах есть `Archolos 2.0 engine callbacks detected`,
  `Hardcore: Normal`, `Game version: 101`, `Save version: 2`;
  запрещённых строк (`ERROR_UNION`, `MEM_FATAL`, `Game has been launched without
  Union patches!`, `alloc: fail`, `vector::_M_default_append` и др.) — **0**.
  PNG не чёрные (`nonblack` 94084–95840), счётчики NPC совпадают с эталоном.
- Регрессия 1.2.11: `ARCHOLOS_VOLFZACKE.ZEN` — exit 0, `npcs=62`;
  `ARCHOLOS_MAINLAND.ZEN` — exit 0, `npcs=1980`; `Game version: 23`,
  `Save version: 1`, без Union-предупреждения и запрещённых строк.
- `git diff --check` даёт **321** предупреждение `trailing whitespace.` в 12 файлах,
  но все они исчезают при `-c core.whitespace=cr-at-eol` — это CRLF/mixed
  окончания строк в рабочем дереве, а не пробелы в коде. Явных конфликтных
  маркеров (`<<<<<<<`/`>>>>>>>`) в изменённых/новых текстовых файлах — **0**.
- `ArchiveBinary.cc`: 3DS-overlay подключён в `Makefile` (строки 87–88);
  host использует патченный ZenKit из `build-imp/_deps/zenkit-src` с маркером
  `G3DS_ZENKIT_HEADER_NEWLINE_FIX` (подтверждено `build.ninja` и SHA-256 overlay).
- **Блокеров host-сборки/регрессий не найдено.** Ограничения: известный
  `test_core` на UCRT64, CRLF-предупреждения `git diff --check`, а host-сборка
  не исполняет `#ifdef __3DS__`-ветки (collision-кэш/streaming VobTree и
  3DS Legacy-рендер проверяются только на 3DS/Azahar).

## 1. Сборка host в отдельном temp-каталоге

```powershell
$env:PATH = 'C:\msys64\ucrt64\bin;' + $env:PATH
$fh = 'C:\Users\vasya\AppData\Local\Temp\opencode\finalhost'
cmake -G Ninja -S C:/gothic3ds -B "$fh\build" `
  -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_C_COMPILER=C:/msys64/ucrt64/bin/gcc.exe `
  -DCMAKE_CXX_COMPILER=C:/msys64/ucrt64/bin/g++.exe `
  -DG3DS_WITH_ZENKIT=ON -DG3DS_OPENGOTHIC=ON -DG3DS_BUILD_TESTS=ON `
  -DG3DS_OG_HOST_OVERLAY=ON `
  -DFETCHCONTENT_SOURCE_DIR_ZENKIT=C:/gothic3ds/build-imp/_deps/zenkit-src

cmake --build "$fh\build" --target `
  g3ds-og-host test_og_script test_og_backend test_og_pica `
  test_zen test_script test_audio_bake test_media_bake -j 8
```

Результат:

| Этап | Результат |
|---|---|
| configure | **exit 0**, 4.1 с (`finalhost\configure.log`); без `ZenKit: patched` (патч уже применён, идемпотентен) |
| build 8 целей | **exit 0**, 616 шагов, 0 ошибок, 1164 warning (в основном upstream/Tempest/ZenKit), `finalhost\build.log` |
| исходники репозитория | не изменены: `git status --short` до и после совпадает; CMake пишет только в `finalhost\build\port\opengothic\upstream` |

Параметры из `finalhost\build\CMakeCache.txt`: `G3DS_OG_HOST_OVERLAY:BOOL=ON`,
`G3DS_WITH_ZENKIT=ON`, `G3DS_OPENGOTHIC=ON`, `G3DS_BUILD_TESTS=ON`,
`CMAKE_BUILD_TYPE=Release`, `FETCHCONTENT_SOURCE_DIR_ZENKIT=C:/gothic3ds/build-imp/_deps/zenkit-src`.

Overlay реально включён в host-ядро: в
`finalhost\build\port\opengothic\upstream\common\game\gamescript.cpp` есть
`g3::og::installSafeDefaultExternal(vm)` и `g3::og::archolosBindSession(*this, dma.get())`,
в `...\common\game\compatibility\directmemory.cpp` — `ArcholosGothOptions`.

### 1.1. Собранные бинарники

| Файл (`finalhost\build\...`) | Размер, Б | SHA-256 |
|---|---:|---|
| `port\opengothic\g3ds-og-host.exe` | 12 894 061 | `A02F67769535B3B6D25B5F821C974AD87D7C3B4F93B29C9999768053230E7F5B` |
| `port\opengothic\test_og_script.exe` | 1 206 866 | `54C8BFFFC250D5D11FD0108215F06CB92F79AE6CADB2CFD61EA120C636B9A087` |
| `port\opengothic\test_og_backend.exe` | 13 303 315 | `1D983DD3532118378633DDD9D264EED774796162C81BDB9897AD20B83D3F8B36` |
| `port\opengothic\test_og_pica.exe` | 806 647 | `8B5D7359A321AE2BCADD58AF17DD238DF9FF9E1FDA0DD7FEE06A3CA3C36D3EC4` |
| `tests\test_zen.exe` | 7 417 591 | `12687E55D6A764B657882BD84560BAC7EB2C82A937E4C82768D6764CE06687A3` |
| `tests\test_script.exe` | 1 792 976 | `C0D90AD5D7DE7762208FC4189133E4323F57D7B125469574C50491CB71BAE913` |
| `tests\test_audio_bake.exe` | 1 116 833 | `C5A34DA6BFCA9F699BA1361C11480D94928F2847628A5E3E57EF44550AF74A80` |
| `tests\test_media_bake.exe` | 4 613 807 | `8E452C7058FCEACBE7089B4BE1BD35F228848DA8E3FFAC4BA54C41FEC81B03A9` |

### 1.2. Дополнительные цели (`test_core`, `test_frames`)

- `cmake --build ... --target test_core test_frames` — **exit 1** на `test_core`:
  ```text
  C:/gothic3ds/tests/test_core.cpp:4817:36: error: 'fmemopen' was not declared in this scope
  C:/gothic3ds/tests/test_core.cpp:11473:17: error: 'Sleep' was not declared in this scope
  ```
  Это известная несвязанная проблема UCRT64; чужой код не правился.
- `cmake --build ... --target test_frames` — **exit 0** (собирает `g3engine`
  с изменёнными `engine/npc_ai.cpp`, `engine/npc_items.cpp`, `engine/npcs.h`).
  Запуск `test_frames.exe <scratch>` — **exit 0**, **11353 checks, 0 failed**
  (включая `classic / overlapped / thread` frame orders).

## 2. Тесты

Все запуски — из `finalhost` (рабочий каталог вне репозитория), `PATH` с UCRT64.
`KM_MEDIA_DIR=C:\Users\vasya\AppData\Local\Temp\opencode\km_mods_extracted`
для `test_og_script` (файлы реальных credits/SRT в каталоге есть).

| Тест | Команда (аргументы) | Exit | Результат | Лог |
|---|---|---:|---|---|
| `test_og_script` (2.0) | `...\new_GOTHIC.DAT` | 0 | **855 checks, 0 failures** | `test_og_script_new.log` |
| `test_og_script` (1.2.11) | `...\old_GOTHIC.DAT` | 0 | **434 checks, 0 failures** | `test_og_script_old.log` |
| `test_og_script` (без DAT, как в ctest) | без аргументов | 0 | **423 checks, 0 failures** | `test_og_script_noarg.log` |
| `test_og_backend` | `<out>/og_backend.png -g <out>/og_pakvfs_root` | 0 | **2981 checks, 0 failures** | `test_og_backend.log` |
| `test_og_pica` | без аргументов | 0 | **12 checks, 0 failures** | `test_og_pica.log` |
| `test_zen` | `<out>/zen_fixture C:/gothic3ds/build-imp/_deps/zenkit-src/tests/samples` | 0 | **11092 checks, 0 failed** | `test_zen.log` |
| `test_script` | `<scratch>` | 0 | **5326 checks, 0 failed** | `test_script.log` |
| `test_audio_bake` | `<scratch>` | 0 | **18 checks, 0 failed** | `test_audio_bake.log` |
| `test_media_bake` | `<scratch>` | 0 | **38 checks, 0 failed** | `test_media_bake.log` |

Примечание: `test_og_script` с `new_GOTHIC.DAT` сам дополнительно прогоняет
`testArcholosOldFallback` по соседнему `old_GOTHIC.DAT`; отдельный запуск старого
DAT даёт 434 проверки. Ожидание задачи (`>=800` / `>=400`, 0 failures) выполнено.

### 2.1. ctest по целям

```powershell
ctest --test-dir "$fh\build" -R '^(opengothic_script|opengothic_backend|opengothic_pica|script|zen_import|audio_bake|media_bake)$' --output-on-failure
```

```text
1/7 Test  #2: audio_bake .......................   Passed    0.01 sec
2/7 Test  #3: media_bake .......................   Passed    0.02 sec
3/7 Test  #4: script ...........................   Passed    0.66 sec
4/7 Test  #5: opengothic_script ................   Passed    0.07 sec
5/7 Test  #7: opengothic_backend ...............   Passed    0.08 sec
6/7 Test  #8: opengothic_pica ..................   Passed    0.01 sec
7/7 Test #11: zen_import .......................   Passed    0.28 sec
100% tests passed, 0 tests failed out of 7
```

## 3. Host-smoke 2.0

Бинарник: `finalhost\build\port\opengothic\g3ds-og-host.exe`.
Материализованный VFS 2.0:
`C:\Users\vasya\AppData\Local\Temp\opencode\hostsmoke\vfsmat\g3og-v3-9150cb6437d25cbc`.

Общая команда (рабочий каталог `finalhost\smoke`):

```powershell
& $host -g $vfs2 -game:Gothic.ini -w <WORLD> --frames 1 --out "<finalhost>\smoke\v2_<tag>.png"
```

| Мир | Exit | Время | `world` / `npcs` / `hero` | PNG | `nonblack` / `distinctColors` |
|---|---:|---:|---|---:|---|
| `ARCHOLOS_SILVERMINE.ZEN` | 0 | 3.32 с | `npcs=63 hero=yes` | 252 831 Б | 95576 / 176 |
| `ARCHOLOS_ISLAND.ZEN` | 0 | 1.29 с | `npcs=2 hero=yes` | 275 408 Б | 95840 / 196 |
| `ARCHOLOS_MAINLAND.ZEN` | 0 | 9.4 с (первый прогон 20.4 с) | `npcs=2275 hero=yes` | 273 113 Б | 94084 / 163 |

Дополнительный прогон Mainland с `G3DS_OG_COLLISION_DIR=C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\collision20`:
exit 0, 8.9 с, `npcs=2275 hero=yes`, `nonblack=94093 distinctColors=160`,
PNG 273 654 Б. На host блок загрузки collision-кэша/streaming обёрнут в
`#ifdef __3DS__` (`port/opengothic/src/og_world.cpp`), поэтому env-переменная
принимается, но сам кэш в host-прогоне фактически не используется — это
дополнительный smoke, а не проверка 3DS collision-кэша.

Ключевые строки/счётчики 2.0-логов (`v2_silvermine.err`, `v2_island.err`,
`v2_mainland.err`, `v2_mainland_rerun.err`, `v2_mainland_col.err`):

| Проверка | Silvermine | Island | Mainland (rerun) |
|---|---:|---:|---:|
| всего строк stderr | 207 | 205 | 1548 |
| `Archolos 2.0 engine callbacks detected` | **1** | **1** | **1** |
| `Hardcore: Normal` | **1** | **1** | **1** |
| `Game version:       101` | **1** | **1** | **1** |
| `Save version:       2` | **1** | **1** | **1** |
| `suppress LoadLibrary: KmLib.dll` | 1 | 1 | 1 |
| `Game has been launched without Union patches!` | **0** | **0** | **0** |
| `ERROR_UNION` / `MEM_FATAL` / `no external registered` | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 / 0 |
| `alloc: fail` / `vector::_M_default_append` / `length_error` / `bad_alloc` / `terminate called` | 0 | 0 | 0 |
| `TODO: mem_*` | **0** | **0** | **0** |
| `not implemented call [HookEngineI]` | 112 | 112 | 112 |
| `deref:` / `mem_readint+mem_writeint` | 8 / 30 | 8 / 30 | 8 / 29 |
| `unable to load` | 3 | 1 | 10 |
| `List_ForFS` | 0 | 0 | 444 |
| `insertPlayer: invalid waypoint` | 0 | 1 | 0 |
| `OCNPC__REMOVEEFFECT` | 1 | 1 | 1 |
| `no "Gothic.ini"` | 1 | 0 | 0 |
| сжатый `Union.vdf` пропущен | 1 | 1 | 1 |

Host-рендер после оптимизаций легаси-визуалов не сломан: у всех 2.0-миров
`nonblack > 0` и сохранён корректный populated мир (`npcs=63/2/2275`), значения
совпадают с эталоном `ARCHOLOS2_HOST_OVERLAY_RU.md` (отличия `nonblack` в пределах
1–10 пикселей/разброса `distinctColors`).

## 4. Host-smoke 1.2.11 (регрессия)

Материализованный VFS 1.2.11:
`C:\Users\vasya\AppData\Local\Temp\opencode\hostsmoke\old_vfsmat\g3og-v3-d5bb8ad944bc8f38`.

```powershell
& $host -g $vfsOld -game:TheChroniclesOfMyrtana.ini -w <WORLD> --frames 1 --out "<finalhost>\smoke\old_<tag>.png"
```

| Мир | Exit | Время | `world` / `npcs` / `hero` | PNG | `nonblack` / `distinctColors` |
|---|---:|---:|---|---:|---|
| `ARCHOLOS_VOLFZACKE.ZEN` | 0 | 2.0 с | `npcs=62 hero=yes` | 268 755 Б | 85315 / 204 |
| `ARCHOLOS_MAINLAND.ZEN` | 0 | 11.0 с | `npcs=1980 hero=yes` | 272 422 Б | 94311 / 145 |

Ключевые строки/счётчики (`old_volfzacke.err`, `old_mainland.err`):

- `Game version:       23` — 1×, `Save version:       1` — 1×; `Ikarus v10202`,
  `LeGo 2.7.0`, `suppress LoadLibrary: KmLib.dll`.
- `Game has been launched without Union patches!` — **0**;
  `ERROR_UNION` / `MEM_FATAL` / `no external registered` — **0/0/0**;
  `alloc: fail` / `vector::_M_default_append` / `length_error` / `bad_alloc` —
  **0**; `TODO: mem_*` — **0**.
- Ожидаемый старый шум: `HookEngineI` — 81/81, `deref` — 8/8,
  `mem_readint+writeint` — 0/0, `insertPlayer: invalid waypoint` — 1/0,
  `unable to load` — 0/5; строки 2.0-callback/Hardcore отсутствуют.

Регрессия 1.2.11 чистая, `npcs=1980` на Mainland подтверждён.

## 5. Проверки дерева и ArchiveBinary

### 5.1. `git diff --check` и `git status --short`

- `git diff --check` (как есть): **exit 2**, **321** предупреждение
  `trailing whitespace.` в 12 файлах:
  `port/opengothic/3ds/game/gamescript.cpp` (169),
  `graphics/objvisual.cpp` (40), `world/objects/interactive.cpp` (36),
  `world/aiqueue.cpp` (22), `world/worldobjects.cpp` (16),
  `world/aiqueue.h` (10), `world/waymatrix.cpp` (8),
  `graphics/mdlvisual.cpp` (7), `graphics/mesh/pose.cpp` (4),
  `graphics/mesh/protomesh.cpp` (3), `graphics/objvisual.h` (3),
  `src/og_vob_collision.cpp` (3).
- `git config core.autocrlf` = `false`; `git ls-files --eol` показывает у этих
  файлов `i/crlf`/`i/mixed` и `w/crlf`/`w/mixed`. Проверка
  `git -c core.whitespace=cr-at-eol diff --check` — **exit 0, 0 строк**, т.е.
  предупреждения вызваны CRLF-окончаниями строк (CR воспринимается как
  trailing whitespace), а не пробелами в коде. Ничего не нормализовалось.
- `git status --short` до и после работы идентичен: многочисленные `M`/`??`
  из других потоков не трогались, новых изменённых файлов кроме этого отчёта нет,
  коммитов нет.
- Явные конфликтные маркеры (`<<<<<<<` / `>>>>>>>`) проверены по 111
  изменённым/новым текстовым файлам рабочего дерева — **0 вхождений**.

### 5.2. `ArchiveBinary.cc`

- 3DS: в `Makefile` строки 87–88 — upstream
  `third_party/OpenGothic/lib/ZenKit/src/archive/ArchiveBinary.cc` исключён из
  `OG_CCS`, добавлен `port/opengothic/3ds/zenkit/ArchiveBinary.cc`.
  SHA-256 overlay-файла:
  `78D78533345CEB08A4C95542E03D70077C0B251D2298EC14749A620ADFF527B3`
  (совпадает с `ARCHOLOS2_3DS_ARCHIVEBINARY_FIX_RU.md`).
- Host: `finalhost\build\build.ninja` компилирует
  `C:/gothic3ds/build-imp/_deps/zenkit-src/src/archive/ArchiveBinary.cc`;
  в этом файле присутствует маркер `G3DS_ZENKIT_HEADER_NEWLINE_FIX` и чтение
  через `read_char` вместо `read_line_then_ignore`. `cmake/PatchZenKit.cmake`
  при configure не переписывал файл (маркер найден, `ZenKit: patched` в логе
  отсутствует). Новый `g3ds-og-host.exe` слинкован с этим патченным ZenKit.

## 6. Найденные проблемы и ограничения

| # | Наблюдение | Оценка |
|---|---|---|
| 1 | `test_core` не собирается под UCRT64: `fmemopen` (`tests/test_core.cpp:4817`) и `Sleep` (`:11473`) не объявлены | известная несвязанная проблема окружения; не блокирует профильные цели; не чинилось |
| 2 | `git diff --check` даёт 321 CRLF-предупреждение в 12 файлах (см. §5.1); с `cr-at-eol` — 0 | косметика/окончания строк; перед коммитом, возможно, потребуется нормализация EOL, но в этой задаче файлы не менялись |
| 3 | Host собирает 3DS game-overlay (`gamescript/gamesession/directmemory/...`), но не `#ifdef __3DS__`-ветки collision-кэша/streaming VobTree, 3DS Legacy-рендера и 3DS-специфичных `graphics/objvisual*`, `npc.cpp`, `physics/*` | на host проверен upstream-путь OpenGothic + host-совместимый overlay; 3DS-ветки остаются на проверку 3DS/Azahar (вне зоны этого прогона) |
| 4 | В 2.0-логах остаётся PC-специфичный шум: 112 `HookEngineI`, `deref`/`mem_*` address translation failure, пропуск сжатого `Union.vdf`, `no "Gothic.ini"`, `List_ForFS` ×444 на Mainland, `insertPlayer` fallback на Island, `OCNPC__REMOVEEFFECT`, отсутствующие меши/particles | ожидаемые известные ограничения эмуляции PC-скриптов/ассетов, не блокеры загрузки и рендера; не регрессии |
| 5 | Smoke выполнен только с `--frames 1`; интерактивные сохранение/загрузка/UI-меню/диалоги в host-smoke не запускались | покрыто юнит-тестами `test_og_script` (save-meta/ContentProfile/streaming/media) и `test_og_backend`; для 3DS-интерактива нужен отдельный прогон |
| 6 | 3DS-сборка и Azahar в этом потоке не запускались (по условию задачи); текущий `gothic3ds.3dsx`/CIA не пересобирались | вне зоны проверки; host-сборка ничего в 3DS-артефактах не меняла |

## 7. Итоговая оценка готовности

**Host-часть объединённого дерева готова и регрессий не имеет:**
- все 8 целевых целей собираются в чистом temp-каталоге с `G3DS_OG_HOST_OVERLAY=ON`;
- все профильные тесты и `ctest` (7/7) проходят с 0 failures, включая возросшие
  счётчики `test_og_script` (855/434), `test_og_backend` (2981), `test_zen` (11092);
- 2.0 host-smoke Silvermine/Island/Mainland и регрессия 1.2.11 Volfzacke/Mainland
  дают exit 0, корректные `world/npcs/hero`, ненулевой рендер и ожидаемые ключевые
  строки overlay (`Archolos 2.0 engine callbacks detected`, `Hardcore: Normal`,
  `Game version: 101`, `Save version: 2`) при отсутствии фатальных ошибок;
- `ArchiveBinary`-фикс присутствует и в host (через патченный ZenKit), и в 3DS
  `Makefile` (через overlay).

Единственные зафиксированные минусы — известный несвязанный `test_core` на UCRT64
и CRLF-предупреждения `git diff --check`; они не влияют на работоспособность
host-рантайма и не являются блокерами приёмки host-проверки. Для полной приёмки
остаётся независимая проверка 3DSX/Azahar (включая 2.0 collision-кэш/streaming
на консоли/эмуляторе), которая выполняется другим потоком.
