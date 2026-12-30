# Archolos 2.0: фактический host-smoke OpenGothic-рантайма

Дата: 2026-12-21. Репозиторий: `C:\gothic3ds`, режим — только чтение исходников.
Код, `Makefile`, `CMakeLists.txt`, скрипты и `port/opengothic` не менялись, коммитов нет.
Все временные файлы: `C:\Users\vasya\AppData\Local\Temp\opencode\hostsmoke\`.

## 0. Короткий вывод

- Свежий VFS для 2.0 собирается и материализуется: `vfs20.pak` (23 записи, 1292.48 MiB) →
  `vfsmat\g3og-v3-9150cb6437d25cbc`.
- На новом 2.0-контенте **штатно запускаются и рисуют кадр**:
  `ARCHOLOS_SILVERMINE.ZEN` (`npcs=63, hero=yes`, 4/4 прогона exit 0) и
  `ARCHOLOS_MAINLAND.ZEN` (`npcs=2275, hero=yes`, exit 0, 49 с, пик 2.1 ГБ).
- `ARCHOLOS_ISLAND.ZEN` (`npcs=2, hero=yes`) в части прогонов падает на выходе/при завершении
  с `0xC0000005` (4 падения из 12 запусков; PNG при этом уже записан, stdout потерян).
- **Главное ограничение проверки:** используемый `g3ds-og-host.exe` собран без 3DS-overlay
  `gamescript.cpp`, `gamesession.cpp`, `directmemory.cpp`, `cpu32.cpp` и др. Поэтому на хосте
  **не вызывается** `archolosBindSession`/`applyPatchesMarker`, `ARCHOLOSPATCHESAPPLIED` остаётся
  `0`, и в логе по-прежнему есть `Game has been launched without Union patches!`.
  KmLib P0, sentinels, `ArcholosGothOptions`/`MEM_*`, 12 callbacks и safe-default внешние
  функции на этом бинарнике фактически не проверяются.
- Старый 1.2.11 VFS (`E:\TheChroniclesOfMyrtana`) — регрессия чистая:
  `ARCHOLOS_VOLFZACKE.ZEN` (exit 0, `npcs=62`) и `ARCHOLOS_MAINLAND.ZEN`
  (exit 0, `npcs=1980`).

## 1. Использованные бинарники и снимок исходников

| Что | Путь | Размер / SHA256 / время |
|---|---|---|
| host-рантайм | `C:\Users\vasya\AppData\Local\Temp\opencode\build-wave-runtime-host\port\opengothic\g3ds-og-host.exe` | 12 639 965 Б; SHA256 `389FF8B7576F9ED9EFF6DF16F9C2597C1722401B6930F8ACAD8BACE998777E69`; 21.12.2026 22:17:18 |
| baker | `C:\gothic3ds\build-imp\g3ds-bake.exe` | 11 010 278 Б; SHA256 `D385AD6D683C6170C138FBDEB24605F62C29709B5C43818F398A1934EC95CDC4`; 21.12.2026 21:51:45 |

- Для запуска `g3ds-og-host.exe` нужен `C:\msys64\ucrt64\bin` в `PATH`, иначе процесс
  завершается с `-1073741515` (`0xC0000135`, DLL not found).
- Снимок бинарника — 22:17:18. Параллельные агенты уже после сборки меняли
  `port/opengothic/3ds/world/objects/vob.cpp`, `worldsound.*`, `objects/sound.*`
  (22:24–22:25) и `og_archolos.h` (22:29); их правки в этот прогон не входят.
  После их сборки smoke нужно повторить.
- Новая установка: `C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana`
  (`Data\KM_*.mod`, `system\Gothic.ini`, без `TheChroniclesOfMyrtana.ini`).
- Старая установка: `E:\TheChroniclesOfMyrtana`
  (`system\TheChroniclesOfMyrtana.ini`, `World=ARCHOLOS_MAINLAND.ZEN`).

## 2. VFS, материализация и команды

### 2.1. Сборка VFS 2.0

```powershell
$env:Path = 'C:\msys64\ucrt64\bin;' + $env:Path
$hs = 'C:\Users\vasya\AppData\Local\Temp\opencode\hostsmoke'
& 'C:\gothic3ds\build-imp\g3ds-bake.exe' vfs `
  --game 'C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana' `
  -o "$hs\vfs20.pak" *> "$hs\vfs20.log"
```

Результат: **exit 0**, 2.6 с; лог:

```text
vfs: over the 2 GiB G3PK/Pak limit: omitted 1 archive(s) (KM_Textures.mod, 1156 MB); legacy.pak carries the baked textures the console renders
vfs: 23/23 files, 1292 MB
wrote ...\hostsmoke\vfs20.pak: 23 files, 1292.48 MB (original archives, configs and compiled scripts)
```

- `vfs20.pak`: 1 355 265 580 Б (заголовок G3PK + данные; payload по материализации —
  1 355 264 372 Б).
- `g3ds-bake info vfs20.pak`: **exit 0**, `23 entries`, `blob 23 1292.48 MB raw 1292.48 MB packed`.
  `KM_Textures.mod` и медиа-архивы (`KM_Music/Sound/Speech/Videos`) в VFS не попали.

### 2.2. Материализация

```powershell
& "$host" --materialize-cache "$hs\vfs20.pak" "$hs\vfsmat"
```

Результат: **exit 0**, 0.9 с:

```text
vfs: entries=23 bytes=1355264372
textures/scripts/models/worlds: entries=0
materialized ...\hostsmoke\vfsmat\g3og-v3-9150cb6437d25cbc (vfs_entries=23 fingerprint=v3-9150cb6437d25cbc)
```

В корне `g3og-v3-9150cb6437d25cbc` есть `Data/`, `system/` (`Gothic.ini`,
`SystemPack.ini`), `_work/`, `.ok`. Отпечаток `v3-9150cb6437d25cbc` совпал с указанным
в `docs/ARCHOLOS2_BAKER_LAUNCHER_RU.md`.

### 2.3. Запуск Silvermine / Island / Mainland

Общий вид команды (рабочий каталог — `hostsmoke`):

```powershell
& "$host" -g "$hs\vfsmat\g3og-v3-9150cb6437d25cbc" -game:Gothic.ini `
  -w ARCHOLOS_SILVERMINE.ZEN --frames 2 --out "$hs\silver_f2.png"
```

| Мир | frames | exit | время | Пик WS | Ключевые строки stdout | PNG |
|---|---:|---:|---:|---:|---|---:|
| `ARCHOLOS_SILVERMINE.ZEN` | 0 | 0 | ~1 с | — | `world=ARCHOLOS_SILVERMINE.ZEN npcs=63 hero=yes`; `nonblack=95576 distinctColors=176` | 400x240 |
| `ARCHOLOS_SILVERMINE.ZEN` | 1 | 0 | ~1 с | — | `world=ARCHOLOS_SILVERMINE.ZEN npcs=63 hero=yes`; `nonblack=95576 distinctColors=176` | 400x240 |
| `ARCHOLOS_SILVERMINE.ZEN` | 2 | 0 | ~1 с | — | `world=ARCHOLOS_SILVERMINE.ZEN npcs=63 hero=yes`; `nonblack=95510 distinctColors=184` | 400x240 |
| `ARCHOLOS_ISLAND.ZEN` | 0 | 0 | 0.9–1.1 с | — | `world=ARCHOLOS_ISLAND.ZEN npcs=2 hero=yes`; `nonblack=95832..95844 distinctColors=195..196` | 400x240 |
| `ARCHOLOS_ISLAND.ZEN` | 1 | 0 / `-1073741819` | 1.1 / 2.8–~3 с | — | при успехе: `world=ARCHOLOS_ISLAND.ZEN npcs=2 hero=yes`, `nonblack=95840 distinctColors=196`; при падении stdout пуст (буфер не сброшен) | PNG ~275 КБ уже записан |
| `ARCHOLOS_ISLAND.ZEN` | 2 | 0 | ~1 с | — | `world=ARCHOLOS_ISLAND.ZEN npcs=2 hero=yes`; `nonblack=95837 distinctColors=86` | 400x240 |
| `ARCHOLOS_MAINLAND.ZEN` | 1 | 0 | 49.0 с | 2111 МБ | `world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=yes`; `nonblack=94221 distinctColors=163` | 400x240, 273 312 Б |

Все успешные запуски печатают `renderer=port ... size=400x240`,
`raster=soft clusters=... tris=...`. `--frames 0` и `--frames 1` рендерят один кадр;
`--frames 2` дополнительно делает один tick.

### 2.4. Island: нестабильное падение

- Итого по `ARCHOLOS_ISLAND.ZEN`: **4 падения с `-1073741819` (`0xC0000005`, access violation)
  из 12 запусков** (0/1/2 frames, разные обёртки запуска; успешные прогоны тоже были).
- Картина падения одинакова: PNG уже создан (~275 КБ), stdout-файл пустой (0 байт — буфер
  stdout не сброшен), последняя строка stderr во всех логах:

```text
[og:E] insertPlayer: invalid waypoint, using fallback
```

- Сразу перед этим — штатные строки `New game started`, `mem_writeint: address translation
  failure: 0x004b20f0`. Никакого `ERROR_UNION`/`MEM_FATAL`/exception в логе скрипта нет.
  Похоже на падение при завершении/деструкторах после успешного рендера (или порчу памяти
  ранее), а не на отказ загрузки мира; нужен отдельный разбор под отладчиком.

### 2.5. Регрессия старого 1.2.11

```powershell
& 'C:\gothic3ds\build-imp\g3ds-bake.exe' vfs --game 'E:\TheChroniclesOfMyrtana' -o "$hs\old_vfs.pak"
& "$host" --materialize-cache "$hs\old_vfs.pak" "$hs\old_vfsmat"
```

- `old_vfs.pak`: exit 0, **38 файлов**, 1397.74 MiB (1 465 632 315 Б);
  материализация: `entries=38 bytes=1465630103`, корень
  `old_vfsmat\g3og-v3-d5bb8ad944bc8f38`.
- `ARCHOLOS_VOLFZACKE.ZEN` (`-game:TheChroniclesOfMyrtana.ini --frames 1`):
  **exit 0**, 15.8 с, пик 406 МБ, `world=ARCHOLOS_VOLFZACKE.ZEN npcs=62 hero=yes`,
  `nonblack=85315 distinctColors=204`, PNG 268 749 Б.
  В логе `Game version: 23`, `Save version: 1`, `Ikarus v10202`,
  `suppress LoadLibrary: KmLib.dll`, строки Union-предупреждения нет.
- `ARCHOLOS_MAINLAND.ZEN` (`--frames 1`): **exit 0**, 106.9 с, пик 2257 МБ,
  `world=ARCHOLOS_MAINLAND.ZEN npcs=1980 hero=yes`,
  `nonblack=94428 distinctColors=151`, PNG 272 578 Б, лог 188 строк.
- В старом логе есть `TODO: mem_setgothopt(INTERNAL, gamePath, ARCHOLOS_MAINLAND.ZEN)`
  (6 TODO-строк всего), 81 `HookEngineI`, 12 `deref`, 0 `unable_load` — ожидаемые
  сообщения старого пути/PC-хуков.

## 3. Сравнение логов Silvermine до/после

База: `C:\Users\vasya\AppData\Local\Temp\opencode\launchercheck\host_mat_silver2.log.err`
(241 строка, до KmLib P0). Новые чистые логи: `hostsmoke\silver_f0.err` (241 строка,
`--frames 0`/1) и `hostsmoke\silver_f2.err` (245 строк, `--frames 2`).

| Категория | База (`host_mat_silver2`) | Новый Silvermine frames 0/1 | Новый Silvermine frames 2 | Mainland frames 1 |
|---|---:|---:|---:|---:|
| всего строк stderr | 241 | 241 | 245 | 1582 |
| `Game has been launched without Union patches!` | 1 | **1** | **1** | **1** |
| `ERROR_UNION` / `MEM_FATAL` | 0 / 0 | **0 / 0** | **0 / 0** | **0 / 0** |
| `no external registered` | 0 | 0 | 0 | 0 |
| `unable to load ... GOTHIC.DAT` | 0 | 0 | 0 | 0 |
| `not implemented call [HookEngineI]` | 112 | 112 | 112 | 112 |
| `TODO: mem_*` | 16 | 16 | 16 | 16 |
| `deref:` | 10 | 10 | 10 | 10 |
| `mem_readint/mem_writeint` | 29 | 29 | 29 | 28 |
| `unable to load` (ассеты/архивы) | 3 | 3 | 3 | 10 |
| `unknown external` (`OCNPC__REMOVEEFFECT`) | 1 | 1 | 1 | 1 |
| прочие `[og:E]` (LeGo/UI/stacktrace и т.п.) | 7 | 7 | 7 | 898* |
| `List_ForFS: No valid pointer` (`[og:D] [zpy]`) | 0 | 0 | 0 | 444 |

\* В mainland 898 «прочих `[og:E]`» — это 445 пар `[start of stacktrace]`/`[end of stacktrace]`
(890 строк) плюс те же 7 обычных строк и `invalid particle system` (3)/`unable...` и т.п.

Проверка ключевых строк:

- `Game version:       101` — 1× во всех 2.0-логах (Silvermine, Island, Mainland).
  `Build version: 179375`, `Save version: 2` — по 1×.
- `Ikarus v10203`, `LeGo 2.7.0` — есть (`DMA mod detected`); `LeGo 2.7.0 ... initialisiert`.
- `KmLib` — **0 упоминаний** в новых 2.0-логах (в старом 1.2.11 есть
  `suppress LoadLibrary: KmLib.dll`).
- `INIT_MOD`, `INITPERCEPTIONS`, `STARTUP_ARCHOLOS_SILVERMINE` как отдельные строки лога
  **не печатаются** (скрипты не логируют их имена). Косвенно `INIT_MOD` достигается:
  именно из него выводится сообщение про Union; `STARTUP_*` подтверждается populated NPC
  (`npcs=63/2/2275`), совпадающим с bake-отчётами.
- `world=ARCHOLOS_SILVERMINE.ZEN npcs=63 hero=yes`,
  `renderer=port frame=... size=400x240 nonblack=95576 distinctColors=176` (frames 0/1);
  для frames 2 — `nonblack=95510 distinctColors=184`.
- В `silver_f2.err` после первого tick появились две новые строки относительно frames 0/1:

```text
[og:E] Ikarus: unable to map symbol ("PC_HERO") to virtual memory
[og:E] LeGo: OCNPC__GETSLOTITEM()
```

  В `frames 0/1`, а также в старом логе их нет (появляются только при tick).

## 4. Почему Union-предупреждение и ошибки остались прежними (причина)

Это **не** подтверждение поломки KmLib-патчей на 3DS, а прежде всего разрыв в host-сборке:

1. `port/opengothic/CMakeLists.txt` для host-цели `g3og` копирует в
   `build-wave-runtime-host\port\opengothic\upstream\common` **только upstream**
   `third_party/OpenGothic/common` и `port/overlay` (там только README), плюс точечные
   overlay-файлы `3ds/world/world*.h`, `worldsound.*`, `objects/sound.*`, `objects/vob.cpp`.
2. Файлы 3DS-слоя `port/opengothic/3ds/game/gamescript.cpp`, `gamesession.cpp`,
   `compatibility/directmemory.cpp`, `cpu32.cpp` в host-бинарник **не попадают**.
   В host-копии `upstream/common/game/gamescript.cpp:90–104` конструктор `GameScript`
   не содержит вызова `g3::og::archolosBindSession`/`installSafeDefaultExternal`
   (в 3DS-overlay `port/opengothic/3ds/game/gamescript.cpp:263,269` они есть).
3. `ARCHOLOSPATCHESAPPLIED` выставляется только в `ArcholosCompat::applyPatchesMarker()`
   (`port/opengothic/src/og_archolos.cpp:433–464`), вызываемом из `archolosBindSession`
   (`:669–680`). В host-прогоне сессия не привязана, маркер остаётся `0`, поэтому `INIT_MOD`
   идёт в ветку `MEM_FATAL(ERROR_UNION)`/раннего возврата — в логе `[zpy]: Game has been
   launched without Union patches!`, а `INIT_KMLIB`/`KMLIB_INITIALIZEMENU` не выполняются.
4. Host использует upstream-версию `common/game/compatibility/directmemory.cpp`
   (64 904 Б), где `MEM_*` — заглушки `TODO: mem_gothoptexists/mem_setgothopt`, а не
   3DS-overlay `port/opengothic/3ds/game/compatibility/directmemory.cpp` (78 513 Б)
   с KmLib sentinels (`:1682+`), `ArcholosGothOptions` и диспетчером callbacks.
   Поэтому 16 `TODO: mem_*` в host-логе — ожидаемое следствие старого DirectMemory,
   а не результат новых 3DS-правок. `og_archolos.cpp` в бинарнике есть (строки/символы
   присутствуют), но его session map пуст: `archolosCanFocusNpc`/`archolosGetWorldName`/
   `archolosSyncInCamera` и т.п. возвращают fallback, а `og_world.cpp`/`npc.cpp` используют
   собственную symbol-detection по `ARCHOLOSPATCHESAPPLIED`/`SPL_TRFVOLKERDOG`/`SPELL_LOGIC_TRFDOGGO`.
5. Safe default external в host всё же есть со стороны upstream (`gothic.cpp:941`
   регистрирует `register_default_external`), поэтому `be: no external registered` нет,
   но это не `installSafeDefaultExternal` 3DS-слоя.

**Следствие:** текущий host-бинарник проверяет загрузку 2.0-данных, upstream-VM,
`og_runtime`/`og_world`/рендер и часть 2.0-гейтов по именам символов, но **не проверяет**
KmLib P0, sentinels, `ArcholosGothOptions`, 12 callbacks, `applyPatchesMarker`,
safe-default-политику и сохранения/метаданные 3DS-слоя. Для валидации этих правок на хосте
нужно либо включить 3DS overlay в host-сборку, либо добавить вызов привязки сессии в host-путь
(без правок в этом прогоне).

## 5. Оставшиеся ошибки/предупреждения и их оценка

### 5.1. Блокеры / высокий приоритет

| # | Наблюдение | Где | Оценка |
|---|---|---|---|
| 1 | Host-бинарник не исполняет 3DS `ArcholosCompat`/KmLib-слой: `ARCHOLOSPATCHESAPPLIED` не выставляется, `INIT_MOD` выходит с `Game has been launched without Union patches!`; KmLib P0 не проверен | все 2.0-логи, 1×; причина — §4 | **P1 (блокер приёмки на хосте)**; на 3DS-сборке требует отдельной проверки после overlay-сборки |
| 2 | `ARCHOLOS_ISLAND.ZEN`: периодический `0xC0000005` (`-1073741819`) после рендера/при завершении, 4/12 запусков; PNG записан, stdout потерян; последняя строка stderr `insertPlayer: invalid waypoint, using fallback` | Island, frames 0/1/2 | **P1 (стабильность)**; возможна порча памяти/баг деструкторов; нужен разбор под отладчиком/ASAN |
| 3 | `insertPlayer: invalid waypoint, using fallback` (запасная точка спавна игрока) | Island, старый Volfzacke/Mainland? (Island и Volfzacke точно; в Silvermine/Mainland не встретилось) | **P2**; проверить имя стартового waypoint из `STARTUP_*` и фактическую позицию спавна |

### 5.2. PC-специфичные заглушки и память (не блокируют загрузку/рендер)

| Категория | Кол-во (2.0 Silvermine / Mainland) | Комментарий |
|---|---:|---|
| `not implemented call [HookEngineI] (...)` | 112 / 112 (107 уникальных целей в Silvermine) | Хуки Windows-`Gothic2.exe` (UI инвентаря/меню, damage/AI, LeGo и др.) — заглушки; загрузке не мешают, но соответствующая игровая логика/UI на хосте не исполняется. В старом Volfzacke — 81. |
| `TODO: mem_gothoptexists/mem_setgothopt` | 16 / 16 (8 опций ×2) | `GAME: invCatChangeOnLast, invCatG1Mode, showSummonUI, showEnableVomit, showUnreadDocsIndicator`; `KEYS: keyTorch, keyKillSummon, keyPassiveSummon, keyAttackSummon, keyAmbientVobs, keyAcrobatic`. На host это upstream-заглушка DirectMemory; в 3DS overlay должна идти через `ArcholosGothOptions` — проверить после host-фикса. |
| `deref: address translation failure` | 10 / 10 | Адреса `0x00000001`, `0x00000000`, `0x008b436c`, `0x004b20f0` и др.; PC-адреса не транслируются. Не блокер, но могут скрывать логику скриптов. |
| `mem_readint/mem_writeint: address translation failure` | 29 / 28 | `0x008b436c`, `0x004b20f0`, `0x0050a049`, `0x0074ff78`, `0x004e1a60`, `0x00000020/28/88` и др.; `mem_ptrtoinst: address is null`. Ожидаемо для эмуляции PC-памяти; следить за новыми адресами после правок. |
| `suppress LoadLibrary/GetProcAddress`, `ASMINT_OP_call ...` | много debug-строк | Шум Ikarus/LeGo-хуков/заглушек WinAPI; не ошибки. |

### 5.3. Ассеты, скрипты, внешние функции, опции

| Наблюдение | Частота | Отнесение / приоритет |
|---|---|---|
| `unable to load archive .../Data/Union.vdf`: `Detected compressed VDF` | 1× во всех 2.0-мирах и старых | Штатный пропуск сжатого `Union.vdf` ZenKit без `ZK_ENABLE_ZIPPED_VDF`; не блокер (известно из bake-отчёта). |
| `unable to load mesh "ITLSTORCHBURNING_EDITED.ZEN"`, `"CRAWLER_ACROBATIC.MDS"` | 1× каждый в Silvermine/Island/Mainland | Отсутствующие/неподдерживаемые ассеты; не блокер загрузки; проверить покрытие baker/импортёров. **P2/P3**. |
| Mainland: `unable to load mesh`: `NW_HARBOUR_CRATE_01.3DS ` (с пробелом в конце), `NW_NATURE_BUSH_300P.3DSM`, `KM_VOB_FLOWERS_08.3DSM`, `NW_NATURE_BUSH_01.3DSM`, `FIRE_MEDIUM.pfx`, `KM_SQ514_HAND.3DS`, `NW_HARBOUR_CRATEBROKEN_01.3DSM`, `OC_KITCHENSTUFF_V01.3DSM`, `BLOODFLYRUNE_ACROBATIC.MDS` | 9 мешей/pfx (+Union.vdf = 10 `unable_load`) | Отсутствующие/неподдерживаемые объекты/эффекты mainland; не блокируют загрузку; **P2/P3**, проверить имена с пробелом/`.3DS` и `.pfx`. |
| `invalid particle system: "FIRE_HOT_SMOKE"`, `"SPELLFX_SLOWDOWN_ORIGIN"`, `"="` | 1× каждый только в Mainland | Неизвестные/некорректные particle-системы из мира; **P2/P3** (визуал/эффекты). |
| `unable to recognize mobsi{, }`, `{MOBNAME_KM_SIGN_COLLAPSED_MINE_DO_NOT_PASS, }` | 2× Mainland/old mainland | Неизвестный/пустой mobsi; **P3**, не блокер. |
| `ASMINT_OP_call: unknown external function: "OCNPC__REMOVEEFFECT"` | 1× во всех 2.0-мирах (и в старом) | Отсутствующий external в Ikarus ASM-диспетчере; **P2** (игровая логика снятия эффекта), не блокер загрузки. |
| `LeGo: zCView__zCView/zCView__InsertBack/zCView__Open - unable to resolve address`, `LeGo: zCTexture__Load:` + пустой stacktrace | по 1× набор во всех мирах (и старом) | Неразрешённые PC-адреса/UI-хелперы LeGo; стабильно воспроизводится; **P2/P3**, не блокер рендера. |
| `Ikarus: unable to map symbol ("PC_HERO") to virtual memory`, `LeGo: OCNPC__GETSLOTITEM()` | по 1× только при `--frames 2` (первый tick); в `frames 0/1` отсутствуют | Новые ошибки относительно базы; PC_HERO не смаплен в виртуальную память, слот-хук не реализован; **P2**, проверить после исправления host-привязки/памяти. |
| Mainland: `[og:D] [zpy]: List_ForFS: No valid pointer` ×444 + `[og:E] [start/end of stacktrace]` ×445 | 890 строк из 1582 | Массовый debug-шум и `No valid pointer` из скриптов/LeGo на mainland; не фатал, но указывает на невалидный указатель/незавершённую реализацию; **P2/P3**, разобрать источник `List_ForFS` и убрать/исправить. |
| `no "Gothic.ini" file in path - using default settings` | 1× (и в старой базе; в старом VFS также `no "SystemPack.ini"`) | При этом `vfsmat\...\system\Gothic.ini` существует; OpenGothic не подхватил его (в логе `settings=(defaults)`). Мир задан `-w`, поэтому загрузка проходит; **P3** — проверить путь/раскладку settings, иначе тест идёт на дефолтных настройках. |
| `Game has been launched without Union patches!` | 1× в каждом 2.0-логе | См. §4 — не новая ошибка данных, а следствие того, что host не привязал `ArcholosCompat`; **P1** для валидности smoke и проверки KmLib P0. |

Отсутствуют (проверено поиском по всем новым и старым логам):
`ERROR_UNION`, `MEM_FATAL`, `no external registered`, `unable to load ... GOTHIC.DAT`,
а также какие-либо исключения/краши кроме описанного `0xC0000005` на Island.

## 6. Рекомендации следующему потоку

1. **Сделать host-сборку репрезентативной для 3DS-правок:** включить в неё
   `3ds/game/gamescript.cpp`, `gamesession.cpp`, `3ds/game/compatibility/directmemory.cpp`
   и `cpu32.cpp` (или эквивалентно вызывать `archolosBindSession`/`applyPatchesMarker` в host
   `GameScript`/сессии). После пересборки повторить Silvermine/Island/Mainland и убедиться, что:
   исчезло `Game has been launched without Union patches!`, нет `ERROR_UNION`/`MEM_FATAL`,
   `Archolos 2.0 engine callbacks detected`/KmLib-ветки реально исполняются, 16
   `TODO: mem_gothopt*` ушли, а `Game version: 101`/`Save version: 2`/NPC остались.
   При этом проверить, не появились ли новые `be: no external registered`/`MEM_*`.
2. **Разобрать флейки `ARCHOLOS_ISLAND.ZEN` `0xC0000005`:** запустить под отладчиком
   (или собрать с ASAN/логами деструкторов), проверить, всегда ли падение происходит после
   `frame.save`/в деструкторе `OpenGothicRuntime`/`Gothic`/`GameSession`, нет ли порчи кучи
   в DirectMemory/LeGo-хуках; проверить также, не связано ли с `insertPlayer` fallback.
3. **Проверить spawn:** найти ожидаемое имя waypoint для Island (и старых миров) из
   `STARTUP_ARCHOLOS_ISLAND` / `WorldObjects::insertPlayer`, убедиться, что оно присутствует
   в мире/waynet; иначе игрок стартует в fallback-точке.
4. **Доделать 2.0-мелочи:** `OCNPC__REMOVEEFFECT` external, `PC_HERO`/`OCNPC__GETSLOTITEM`
   (появляются на первом tick), missing meshes/pfx/mobsi/particle-системы mainland, шум
   `List_ForFS`; отдельно проверить `HookEngineI` для 2.0-инвентаря/UI/диалогов.
5. **Повторить smoke после сборки параллельных правок** (звук/vob/world/`og_archolos.h`),
   фиксируя SHA и время бинарника; текущий прогон относится к бинарнику 22:17:18.
6. Для старого 1.2.11 регрессия уже подтверждена: оба мира (Volfzacke и Mainland) дают
   exit 0 и корректный populated NPC; старый лог сохраняет только ожидаемые
   `TODO: mem_setgothopt(INTERNAL, gamePath, ...)`, LeGo/PC-предупреждения.

## 7. Артефакты

`C:\Users\vasya\AppData\Local\Temp\opencode\hostsmoke\`:

- `vfs20.pak`, `vfs20.log`, `vfs20_info.log`, `vfsmat\g3og-v3-9150cb6437d25cbc\`
- `materialize.log`, `smoke_silver*.log(.err)`, `silver_f0.{out,err,png}`,
  `silver_f2.{out,err,png}`, `silver_cmd.{out,err,png}`
- `smoke_island*.log(.err)`, `island_f0_rep.*`, `island_f1_rep.*`, `island_f2_rep.*`,
  `island_stress*.err`
- `smoke_mainland.{out,err}.log`, `mainland.png`
- `old_vfs.pak`, `old_vfs.log`, `old_vfsmat\g3og-v3-d5bb8ad944bc8f38\`,
  `smoke_old_volf.*`, `old_mainland.*`
- вспомогательные разборы: `analysis2.txt`, `full_analysis.txt`, `mainland_analysis.txt`
