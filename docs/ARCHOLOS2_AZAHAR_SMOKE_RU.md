# Archolos 2.0 в Azahar: smoke-запуск текущей 3DS-сборки (21.12.2026)

Проверялась готовая сборка `C:\gothic3ds\gothic3ds.3dsx` (6 438 756 Б,
21.12.2026 22:53:27, SHA-256 `C5D6E04530E963D93C57F47B3572BFB363F662A21DDC5829A17F06FDD347A174`,
собрана после UI/титров/субтитров/музыки/mover sound; исходники и сборка не менялись)
в Azahar `C:\gothic3ds-opengothic\build-og\azahar-g3-bvh\azahar_g3.exe`
(38 274 048 Б, 09.10.2026; New3DS=1, LLE applets, GL 4.3 AMD RX 7900 XTX,
`simulate_3ds_gpu_timings=true`, `pauseWhenInBackground=false`).

SD-каталог Azahar: `C:\gothic3ds-opengothic\build-og\azahar-g3-bvh\user\sdmc\3ds\gothic3ds`
(до теста — старая 1.2.11: `data.pak` 1.56 ГБ (1.45 GiB), `legacy.pak` 348.9 МБ,
`mod.txt=TheChroniclesOfMyrtana.ini`, `world.txt=ARCHOLOS_MAINLAND.ZEN`, `.3dsx` 5 295 936 Б
от 14:51, `collision/` 4 файла, `saves/opengothic/save_slot_0.sav` 74 МБ,
кэш `g3og-v3-1f111d26a46ff7e3`, `g3og.log` 119 411 Б от 20:31:54).

Итог коротко:

- **Island 2.0 (`ARCHOLOS_ISLAND.ZEN`):** старт прошёл до `run: runtime.start ok`
  (`npcs=2 hero=1`), `Game version: 101`, `Save version: 2`, `parallel=1`;
  **первый кадр мира отрисован** (скриншот: ночной пирс, герой, вода, здания, оверлей `0 FPS`),
  но **дальше картинка замирает**: два снимка окна с разницей 45 с побайтно идентичны,
  процесс жив и грузит ~1 ядро CPU, в лог после `render: parallel render thread started core=2`
  ничего не сбрасывается (буферизация stdio, см. §5). До `run: frame 120` не дошло.
- **Mainland 2.0 (`ARCHOLOS_MAINLAND.ZEN`):** старт **падает** при загрузке мира:
  `world exception: vector::_M_default_append`, `[og:E] unable to load landscape mesh`,
  `start failed: vector::_M_default_append`, `run: runtime.start failed: ...`
  (не OOM: `bad_alloc`/`MEM_FATAL`/`alloc: fail` в логе нет).
- **Старое SD-окружение 1.2.11 восстановлено** из резервной копии и проверено по SHA-256,
  размерам и mtime; старый кэш и сохранение не тронуты.

---

## 1. Резервная копия SD

Каталог: `C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\backup_sd_20261221_225540\`
(создана 22:55:40, копирование 13.6 с, проверка хешей 17.1 с; манифест —
`azahar20\manifest_old.csv`; копия старого лога — `azahar20\old_g3og_1211.log`).

| Файл | Размер | mtime | SHA-256 |
|---|---:|---|---|
| `data.pak` | 1 559 040 977 | 2026-12-18 02:52:59 | `1A71DC08…485A044` |
| `legacy.pak` | 348 852 221 | 2026-12-21 14:24:10 | `7204AC9C…158C147` |
| `mod.txt` | 28 | 2026-12-18 02:58:42 | `76F206BA…92ED9EB` |
| `world.txt` | 23 | 2026-12-18 02:58:42 | `2E974750…86A8FB` |
| `gothic3ds.3dsx` | 5 295 936 | 2026-12-21 14:51:36 | `815E8BB3…F0091E` |
| `stutterfix.3dsx` | 5 291 128 | 2026-12-21 19:07:24 | `F8C29F48…F2F9A6A` |
| `settings.bin` | 70 | 2011-01-01 05:29:42 | `A775CC62…F4A37` |
| `g3og.log` | 119 411 | 2026-12-21 20:31:54 | `FF37DF89…AFC70EE` |
| `collision/archolos_mainland.col` | 21 083 092 | 2026-12-19 03:10:55 | `2D8C873C…D00DF4` |
| `collision/archolos_mainland.vbs` | 5 394 160 | 2026-12-19 05:09:17 | `863177A4…7293E` |
| `collision/archolos_mainland.wp` | 676 500 | 2026-12-19 00:28:31 | `9DDF2A56…1642A4` |
| `collision/ARCHOLOS_MAINLAND.ZEN` | 22 062 306 | 2026-12-18 16:10:39 | `B1EDB79E…832A2C7` |

Дополнительно скопированы `saves/` (не изменялись) и `g3og.log`.
Кэш старой 1.2.11 `g3og-v3-1f111d26a46ff7e3` (2581 файл, 1 834 894 271 Б) не копировался
и не изменялся — он ключуется от `data.pak`, новая 2.0-материализация идёт в отдельный
каталог `g3og-v3-9150cb6437d25cbc` (тот же fingerprint `v3-9150cb6437d25cbc`, что и в
`hostsmoke\vfsmat`).

Команды (сокращённо):

```powershell
$sd = 'C:\gothic3ds-opengothic\build-og\azahar-g3-bvh\user\sdmc\3ds\gothic3ds'
$root = 'C:\Users\vasya\AppData\Local\Temp\opencode\azahar20'
$bk = "$root\backup_sd_20261221_225540"
# манифест: length, mtime, SHA-256 по каждому файлу; затем Copy-Item data/legacy/... + collision + saves
# и повторная проверка Get-FileHash копий (backup verify ok=True)
```

## 2. Установка 2.0 на SD (временно)

Временные артефакты 2.0 (не менялись):

| Роль | Источник | Размер | SHA-256 |
|---|---|---:|---|
| `gothic3ds.3dsx` | `C:\gothic3ds\gothic3ds.3dsx` | 6 438 756 | `C5D6E045…347A174` |
| `data.pak` | `hostsmoke\vfs20.pak` (23 записи G3PK) | 1 355 265 580 | `311DFC83…179AFBA6` |
| `legacy.pak` (Island) | `bakecheck\new_island_scripts_full.pak` | 353 817 684 | `89A0CAC7…BDF8D5` |
| `legacy.pak` (Mainland) | `bakecheck\new_mainland_scripts.pak` | 608 292 496 | — |
| `mod.txt` | текст `Gothic.ini\r\n` | 12 | — |
| `world.txt` (Island) | текст `ARCHOLOS_ISLAND.ZEN\r\n` | 21 | — |
| `world.txt` (Mainland) | текст `ARCHOLOS_MAINLAND.ZEN\r\n` | 23 | — |

- `collision/` очищена: старые 1.2.11 `archolos_mainland.col/.vbs/.wp` и
  `ARCHOLOS_MAINLAND.ZEN` к 2.0 не подходят; для 2.0 `.col/.vbs/.wp` на SD не было
  (пустой каталог `collision/`).
- `music.pak`, `speech*.pak`, `video.pak` для 2.0 не копировались (их нет; бейк без
  голосов/видео, музыки для 2.0 нет). `GAME.playVideos`/`STARTUP_*` падений из-за
  отсутствия `video.pak` в логе не дали.
- Копирование Island-комплекта заняло 5.9 с (22:56:06→22:56:12).
- `KM_Textures.mod` в `vfs20.pak` отсутствует (ограничение G3PK < 2 ГиБ), текстуры
  идут из `legacy.pak` (см. `ARCHOLOS2_BAKER_LAUNCHER_RU.md`).

Запуск/мониторинг: `Start-Process azahar_g3.exe "<sd>\gothic3ds.3dsx" -PassThru`,
чтение `<sd>\g3og.log` (скрипты `azahar20\run_watch.ps1`, `run_watch2.ps1`, `run_probe.ps1`).

## 3. Прогоны и тайминги

Все времена — локальные (21.12.2026). Тайминги в скобках `[...]` — из самого `g3og.log`
(мс по `osGetTime()`), они не равны настенному времени (в Azahar `osGetTime()` почти
не идёт, пока поток заблокирован на медленном SD-I/O).

| # | Что | Старт | Останов | Результат |
|---|---|---|---|---|
| 1 | Island, **холодный кэш VFS** | 22:56:31.692 | 23:01:32 (300 с) | Лог: `[188] start: vfs dir …/g3og-v3-9150cb6437d25cbc entries=23 (cache)` и всё. Рантайм сам материализовал VFS в кэш на SD со скоростью **~2 МБ/с**: к 23:01:32 записаны `Textures_Addon.vdf` (154 МБ, 22:57:48), `KM_GamepadTheme.mod` (44 МБ), `KM_LocalizationEN.mod`, `KM_Scripts.mod`, `KM_Worlds.mod` 402 653 184 из 419 259 358 Б (обрезан на 23:01:32); `system\Gothic.ini`, `SystemPack.ini`. Полная первичная материализация 1.355 ГБ заняла бы ~11–12 мин. Процесс жив, остановлен. |
| 2 | Island, кэш предзаполнен | 23:03:14.722 | 23:08:14 (220 с; 90 с после `runtime.start ok`) | Дошло до `run: runtime.start ok` за **113.3 с** настенного времени; после `render: parallel render thread started core=2` — тишина; процесс жив; остановлен. |
| 3 | Island, долгое ожидание | 23:07:44.717 | 23:15:08 (443.6 с; 330 с после `runtime.start ok`) | То же; CPU процесса ~16.5 с на 15 с настенных (~1 ядро); новых строк/записей в SD нет; процесс жив; остановлен. |
| 4 | Island, скриншоты окна | 23:20:18.074 | 23:23:52 | Маркер `runtime.start ok`/`parallel render thread started` на 113.1 с (23:22:11). Снимки окна Azahar (PrintWindow) на 154 с и 199.9 с: **верхний экран показывает сцену 2.0** (ночной пирс, герой, вода, постройки, `0 FPS`), нижний — консоль Azahar с повторяющимися `[og:E] mem_readint/writeint: address translation failure`. Файлы снимков идентичны побайтно (`71BA7046…4ECCD3E8`) → картинка застыла на первом кадре. PostMessage-хорда START+SELECT не завершила процесс; остановлен. |
| 5 | **Mainland** | 23:24:35.243 | 23:30:06 (330 с; ошибка в 23:25:30, ~55 с) | **Ошибка загрузки мира**: `world exception: vector::_M_default_append` → `unable to load landscape mesh` → `start failed` → `run: runtime.start failed`. Процесс остался на экране `Press START to exit`; остановлен. |

Перед прогонами 2–5 кэш VFS `g3og-v3-9150cb6437d25cbc` на SD был предзаполнен из
`hostsmoke\vfsmat\g3og-v3-9150cb6437d25cbc` (Data, system, `_work`, `.ok`; без `etc`) —
20.4 с. Это эквивалент того, что рантайм материализует сам (проверено прогоном 1),
сделан только чтобы не ждать ~11 мин первичной записи на каждом прогоне.

### Ключевые строки лога Island (прогон 2/3/4, `azahar20\run_island_probe\g3og.log`, 303 строки, 26 344 Б)

```text
[0] run: begin
[31] run: audio open=1 backend=opendsp result=0x00000000
[49] run: gfx init ok
[103] start: collision dir sdmc:/3ds/gothic3ds/collision
[104] start: pak=sdmc:/3ds/gothic3ds/data.pak vfsRoot=(null) world=ARCHOLOS_ISLAND.ZEN 400x240
[161] start: vfs cache hit sdmc:/3ds/gothic3ds/g3og-v3-9150cb6437d25cbc
[494] start: command line ok
[1093] start: resources ok
[1095] start: shaders ok
[1574] [og:E] no "Gothic.ini" file in path - using default settings
[4457] [og:E] unable to load archive: "sdmc:/3ds/gothic3ds/g3og-v3-9150cb6437d25cbc/Data/Union.vdf", reason: VFS disk signature not recognized: "Detected compressed VDF (build ZenKit with ZK_ENABLE_ZIPPED_VDF=ON to enable support)"
[5527] start: game=2 patch=5 world=ARCHOLOS_ISLAND.ZEN player=PC_HERO dat=GOTHIC.DAT ou=OU
[6564] start: global scripts ok
[6565] start: music ok
[6924] start: Legacy renderer requested (pak=sdmc:/3ds/gothic3ds/legacy.pak)
[6924] start: constructing GameSession(ARCHOLOS_ISLAND.ZEN)
[6926] mem session begin            arena=12881920 used=11538592 free=1343328 heap=100139008 brk=12881920 lin=16334336/20283392 ...
[6928] mem createVm before load     arena=12935168 used=11591696 free=1343472 ...
[15694] mem createVm script loaded   arena=52944896 used=51495352 free=1449544 ...
[15704] mem createVm vm built        arena=52944896 used=51496944 free=1447952 ...
[15704] script symbols=239342 name=4176864 long=124299 symSize=32 text=11154187
[16243] [og:E] mem_readint:  address translation failure: 0x008cd988
[16257] mem session after perc       arena=53997568 used=52992848 free=1004720 ... m32=1/4080
[16284] collision cache unavailable sdmc:/3ds/gothic3ds/collision/archolos_island.col: cannot open collision cache sdmc:/3ds/gothic3ds/collision/archolos_island.col
[16284] mem session after world      arena=70053888 used=64077648 free=5976240 ...
[33182] mem session after dialogs    arena=70053888 used=66721528 free=3332360 ...
[33183] mem script startup_global    arena=70053888 used=66721528 free=3332360 ...
[41935] mem script startup_world     arena=71458816 used=69714352 free=1744464 ...
[41938] [og:D] [zpy]: Game version:       101
[41941] [og:D] [zpy]: Save version:       2
...   (серия [og:E] not implemented call, mem_read/writeint translation failure, runtime.stack)
[42701] [og:D] [zpy]: New game started
[42709] mem script init_global       arena=72417280 used=70960416 free=1456864 ...
[42721] mem script init_world        arena=72417280 used=70973504 free=1443776 ...
[42723] mem session after initScripts arena=72417280 used=70973592 free=1443688 ...
[42709] mem session after player     arena=72417280 used=71043136 free=1374144 ...
[42709] mem session after startup    arena=72417280 used=71044544 free=1372736 ...
[42709] mem session done             arena=72417280 used=71046728 free=1370552 ...
[42907] start: GameSession ok world=ARCHOLOS_ISLAND.ZEN npcs=2 player=yes
[42925] legacy preopen fopen=1 errno=0 lin=16330112
[43245] legacy: opened world/archolos_island chunks=579 mats=97
[43245] legacy preload cam=-8606/240/123 loaded=98 pend=0 res=5268848 bud=6291456 fail=0 allocRej=0 budRej=0 lin=11042432
[44185] start: Legacy world ok world=archolos_island
[44190] start: controls ok
[44238] render: core probe main=13.63ms worker=13.43ms total=13.63ms parallel=1
[44238] run: runtime.start ok world=ARCHOLOS_ISLAND.ZEN npcs=2 hero=1 root=sdmc:/3ds/gothic3ds/g3og-v3-9150cb6437d25cbc
[44245] fixNpcPosition enter id=28000 pos=340.5,242.5,-101.3 hasCol=0 land=0 npc=0 vob=0 ray=1 rayY=192.5 bias=100
[44252] [og:E] LeGo: OCNPC__GETSLOTITEM(ZS_LEFTHAND)
[44282] world obj VobTree pos=184
[44285] world obj EndMarker pos=4130
...   (mem_ptrtoinst / mem_readint / mem_writeint translation failure)
[44350] render: parallel render thread started core=2 prio=0x30 stack=196608
```

(в прогоне 2 `[44238]` — `core probe main=13.63ms`, в прогоне 4 — `44096`; порядок и смысл те же).

### Ключевые строки лога Mainland (прогон 5, `azahar20\run_mainland_probe\g3og.log`, 57 строк, 4 668 Б)

```text
[0] run: begin
[104] start: pak=sdmc:/3ds/gothic3ds/data.pak vfsRoot=(null) world=ARCHOLOS_MAINLAND.ZEN 400x240
[161] start: vfs cache hit sdmc:/3ds/gothic3ds/g3og-v3-9150cb6437d25cbc
[4457] [og:E] unable to load archive: ".../Data/Union.vdf" ... Detected compressed VDF ...
[5526] start: game=2 patch=5 world=ARCHOLOS_MAINLAND.ZEN player=PC_HERO dat=GOTHIC.DAT ou=OU
[6650] start: global scripts ok
[6650] start: music ok
[7094] start: Legacy renderer requested (pak=sdmc:/3ds/gothic3ds/legacy.pak)
[7094] start: constructing GameSession(ARCHOLOS_MAINLAND.ZEN)
[15864] mem createVm script loaded   arena=53395456 used=51947512 free=1447944 ...
[15873] script symbols=239342 name=4176864 long=124299 symSize=32 text=11154187
[16427] mem world begin              arena=54448128 used=53451320 free=996808 ...
[16446] mem world file opened        arena=54448128 used=53451520 free=996608 ...
[16454] collision cache unavailable sdmc:/3ds/gothic3ds/collision/archolos_mainland.col: cannot open collision cache sdmc:/3ds/gothic3ds/collision/archolos_mainland.col
[16461] world obj MeshAndBsp pos=131
[16528] bsp chunk c000 pos=159844078
[16528] bsp chunk c010 pos=159844078
[16541] bsp chunk c040 pos=169022812
[16838] bsp tree parsed nodes=25592 leaves=12781
[20156] bsp mask built bytes=188376 ranges=1
[20170] bsp chunk c045 pos=170059557
[20207] bsp chunk c050 pos=170212935
[20218] bsp chunk c0ff pos=170240114
[20232] world exception: vector::_M_default_append
[20234] [og:E] unable to load landscape mesh
[20524] start failed: vector::_M_default_append
[20524] start fail: OpenGothic runtime: vector::_M_default_append
[20588] run: runtime.start failed: OpenGothic runtime: vector::_M_default_append
```

Часть строк между `constructing GameSession` и `mem createVm script loaded` / `mem world`
в файл не попала из-за буферизации (см. §5), но ключевые вехи и ошибка — есть
(ошибочные строки сбрасываются, т.к. содержат `exception`/`start:`/` failed:`).

## 4. Анализ лога 2.0

### 4.1. Island — что работает

- **Инициализация:** audio (`opendsp`, `audio open=1`), `gfx init ok`, `vfs cache hit`,
  `command line ok`, `resources ok`, `shaders ok`, `start: game=2 patch=5 world=ARCHOLOS_ISLAND.ZEN
  player=PC_HERO dat=GOTHIC.DAT ou=OU` (как и в 1.2.11), `global scripts ok`,
  `music ok`, `Legacy renderer requested` — за ~20 с настенных.
- **GameSession / скрипты 2.0:** VM собрана (`script symbols=239342 name=4176864 long=124299
  text=11154187`), `Game version: 101`, `Save version: 2` (в 1.2.11 было `Game version: 23`,
  `Save version: 1`), `New game started`, `start: GameSession ok world=ARCHOLOS_ISLAND.ZEN
  npcs=2 player=yes`, спавн героя (fallback: `insertPlayer: invalid waypoint, using fallback`,
  `player spawn: marker=-8393.5,78.3,272.5 groundY=-9.6`), `init_global`, `init_world`,
  `initScripts`, `player`, `startup`, `session done` — всё без `bad_alloc`/`MEM_FATAL`.
- **Legacy-мир:** `legacy: opened world/archolos_island chunks=579 mats=97`,
  `legacy preload cam=-8606/240/123 loaded=98 pend=0 res=5268848 bud=6291456 fail=0
  allocRej=0 budRej=0 lin=11042432`, `start: Legacy world ok world=archolos_island`,
  `start: controls ok`, `render: core probe … parallel=1`,
  `run: runtime.start ok world=ARCHOLOS_ISLAND.ZEN npcs=2 hero=1 root=…`.
- **Память (session done / start ok):** `arena=72 417 280`, `brk=72 417 280`, `heap=100 139 008`,
  `lin=16 330 112/20 283 392` (свободно ~1.37 МБ linear на `session done`, 3.95 МБ — сразу
  после `createVm`), `m32=66/269 280`; `MEM_FATAL`/`Union patches`/`ERROR_UNION`/`bad_alloc`
  нет.
- **Первый кадр:** `render: parallel render thread started core=2 prio=0x30 stack=196608`;
  на скриншоте верхний экран уже показывает 3D-сцену 2.0 с героем (модель, земля/пирс,
  вода, освещение/ночь, скайбокс, постройки) и HUD-оверлей `0 FPS` (включён `showFps`
  из `settings.bin`). Значит, минимум один полный кадр (`frameBegin` → отрисовка мира,
  персонажа, UI → `frameEnd`/present) прошёл и GPU-презентация сработала.

### 4.2. Island — что не работает / где остановка

- После `render: parallel render thread started core=2` **картинка замирает на первом
  кадре**: два снимка окна через 45 с побайтно равны, `0 FPS` не меняется, новых файлов
  в кэше/SD нет; процесс жив, ~16–17 с CPU на 15 с настенных (≈1 ядро) на протяжении
  330 с после `runtime.start ok`.
- В `g3og.log` после этой строки ничего не появляется. Причина отсутствия `run: frame ...`
  в файле — **буферизация**: `ogLog3ds` (`port/opengothic/src/og_runtime.cpp:90`) пишет
  через `std::setvbuf(..., _IOFBF, 16384)` и сбрасывает (`fflush`) только строки,
  начинающиеся с `start:`, `render:`, `thread diag:`, `alloc:`, а также `run:` **кроме**
  `run: frame `, либо содержащие `exception`/` failed:`. Поэтому `run: frame N ...`,
  `legacy frame ...`, `run.perf ...`, `[og:E] mem_*` и пр. копятся в буфере и в файл
  не попадают (в старых прогонах 1.2.11 буфер переполнялся за счёт `fbsite`/`runtime.*`).
  То есть по файлу нельзя судить, был ли залогирован `frame 0`; но скриншоты показывают,
  что дальше первого кадра рендер/презентация не продвинулись.
- Отличие от прежних успешных прогонов 1.2.11 в Azahar (логи `temp\opencode\archolos_poolfix_test.log`
  14:58 и `g3og_before_core2test.log` 19:35): там было
  `render: core probe threadCreate(core2) failed (new3ds=1 apt=00000000); staying synchronous`,
  рендер шёл **синхронно в главном потоке** и доходил до `run: frame 120` (~6.05–6.47 FPS).
  В текущей сборке probe даёт `parallel=1` (воркер core=2 в probe отрабатывает:
  `worker=13.43ms`) и `renderAsync` поднимает отдельный render thread на core=2
  (`startRenderThread`), после чего апп замирает после первого кадра. Вероятная зона —
  связка «главный поток (core 0) ↔ render thread (core 2)» в Azahar LLE: ожидание/пробуждение
  `renderCv`/`renderDone`, либо первый `renderFrameNow` воркера на кадре 1 (либо `tick`
  кадра 1 в главном потоке); без сброса буфера лога/отладки на реальной консоли или
  принудительного синхронного режима это не разделить. На реальной New 3DS/в CIA не
  проверялось; в этой задаче 3DSX не пересобирался.
  Отдельно: старый лог SD от 20:31 (1.2.11, `.3dsx` 14:51) тоже заканчивался на
  `run: runtime.start ok` без `run: frame` (возможно, тот прогон останавливали раньше
  или он тоже не дошёл до кадров).

### 4.3. Ошибки/предупреждения Island (сгруппировано)

| Группа | Кол-во | Оценка |
|---|---:|---|
| `[og:E] no "Gothic.ini" file in path - using default settings` | 1 | `mod.txt=Gothic.ini` принят (`-game:Gothic.ini` прошёл), но сам `Gothic.ini` не подхвачен (как и в host smoke §… `ARCHOLOS2_HOST_SMOKE_RU.md`: то же сообщение). Работают дефолтные настройки. |
| `[og:E] unable to load archive: …/Data/Union.vdf … Detected compressed VDF` | 1 | Ожидаемо/задокументировано: `Union.vdf` сжат и не читается ZenKit; для скриптов/миров 2.0 не нужен, загрузка продолжена. |
| `[og:E] mem_readint/mem_writeint: address translation failure` (адреса `0x008cd988`, `0x008b436c`, `0x00495b9a..9f`, `0x005d5028`, `0x0050a049`, `0x0074ff78`, `0x004e1a60`, `0x00000028`, `0x00000020`, `0x00000088`, …), `[og:D] mem_ptrtoinst: address is null` | 38 + 4 (в стартовой части; ещё повторяются в консоли Azahar) | Не фатальны на старте (сессия/скрипты/спавн прошли), но это ошибки трансляции адресов в скриптовой VM/движковых вызовах; часть идёт из `fixNpcPosition`/LeGo/хуков. На 2.0 их заметно больше, чем в 1.2.11. |
| `[og:E] not implemented call [HookEngineI] (… -> NAME)` (~80+ имён: `ONDAMAGESCRIPT_HOOK`, `ARROWCOLLISION_HOOK`, `OCITEM__GETDESCRIPTION_HOOK`, `OCITEM__INITBYSCRIPT_HOOK`, `CATINV_*`, `_BOSSUI_UPDATERESOLUTION`, `_RENDER_INIT`, `PATCHSAVEGAMEVERSION_HOOK`, `PLAYERSTATUSCONDITION*`, …) | ~80+ уникальных | Хуки 2.0-скриптов (Ikarus/LeGo/Union-хуки), которые 3DS-порт не реализует: логируются и пропускаются. В 1.2.11 тоже были (напр. `ZERROR_SETTARGET_HOOK`), но тут их существенно больше; на геймплей не проверялось. |
| `runtime.stack: …` (`MEM_PRINTSTACKTRACE` → `MEM_WARN` → `APPLYHOUSEWALLTEXTURE` → `INIT_FEATURES_ALWAYS` → `INIT_ALWAYS` → `INIT_GLOBAL`, `LeGo: zCTexture__Load: HOUSE_WALL_DEFAULT.TGA`) | 8 строк | Следствие `mem_writeint`/`LeGo` при инициализации; не прервало старт. |
| `insertPlayer: invalid waypoint, using fallback`, `player spawn: marker=-8393.5,78.3,272.5 groundY=-9.6` | 1 + 1 | Fallback-спавн (как и в host smoke для Island); в 2.0-сборке для Island нет waypoint/коллизии. |
| `collision cache unavailable …/collision/archolos_island.col: cannot open collision cache …` | 1 | 2.0 `.col` на SD нет (старые 1.2.11 коллизии удалены). Рантайм продолжил без кэша коллизий; `fixNpcPosition … hasCol=0 land=0`. На геймплей/физику не проверялось. |
| `music.pak` / `speech*.pak` / `video.pak` | — | Для 2.0 не устанавливались; `start: music ok` прошёл, явных ошибок открытия паков и падений из-за видео в логе нет. Музыка/речь/видео в 2.0 не проверялись. |

Фатальных маркеров (`MEM_FATAL`, `ERROR_UNION`, `Union patches`, `bad_alloc`,
`std::bad_alloc`, `out of memory`, `alloc: fail`, `start failed`, `runtime tick exception`,
`runtime render exception`, `loop ended`) на Island **нет**.

### 4.4. Mainland — анализ падения

- Старт идёт так же: `vfs cache hit`, `game=2 patch=5 world=ARCHOLOS_MAINLAND.ZEN`,
  `global scripts ok`, `music ok`, `Legacy renderer requested`, `constructing GameSession`,
  VM `symbols=239342`, `start: GameSession`-часть, `collision cache unavailable
  …/archolos_mainland.col`, `world obj MeshAndBsp pos=131`, BSP: `bsp tree parsed
  nodes=25592 leaves=12781`, `bsp mask built bytes=188376 ranges=1`, `bsp chunk
  c000/c010/c040/c045/c050/c0ff` — и затем
  `world exception: vector::_M_default_append`.
- Это `std::length_error` из `std::vector::_M_default_append` (запрос размера больше
  `max_size()`), а не нехватка памяти: `bad_alloc`/`MEM_FATAL`/`alloc: fail` нет,
  `arena` на `mem world begin` = 54 448 128 Б, linear 16 334 336/20 283 392.
  Ошибка выброшена при загрузке ландшафтного меша (`[og:E] unable to load landscape mesh`)
  из `legacy.pak` (`new_mainland_scripts.pak`, 608 292 496 Б): вероятно, счётчик
  вершин/индексов чанка (последний перед падением — `bsp chunk c0ff pos=170240114`)
  даёт абсурдный размер (переполнение/несовместимость формата 2.0-мира с 3DS-загрузчиком
  или с данным бейком `new_mainland_scripts.pak`). На хосте `ARCHOLOS_MAINLAND.ZEN` через
  материализованный VFS работает (host smoke: 49 с, `npcs=2275`), т.е. проблема
  специфична для 3DS-рантайма/`legacy.pak`.
- `start failed: vector::_M_default_append` → `run: runtime.start failed: OpenGothic
  runtime: vector::_M_default_append`; приложение остаётся на `Press START to exit`.
  **Mainland 2.0 на текущей 3DS-сборке в Azahar не стартует** — это блокер
  (не связан с коллизиями/медиа; воспроизводится с `world.txt=ARCHOLOS_MAINLAND.ZEN`
  и `legacy.pak=new_mainland_scripts.pak`).

## 5. Сравнение с ожидаемым и с 1.2.11

| Признак | 1.2.11 (старый лог 20:31 / 14:58) | 2.0 Island (сейчас) | 2.0 Mainland (сейчас) |
|---|---|---|---|
| `start: game=` | `game=2 patch=5` | `game=2 patch=5` | `game=2 patch=5` |
| `Game version` / `Save version` | `23` / `1` | **`101` / `2`** | не дошло до скриптов мира |
| `Union.vdf` | не ругался (или иной состав) | `unable to load archive … compressed VDF` (ожидаемо) | то же |
| `collision cache unavailable` | нет (`.col` были) | да (`archolos_island.col`) | да (`archolos_mainland.col`) |
| `npcs` / `hero` | `1980` / `yes` (Mainland) | **`2` / `yes`** | — |
| `chunks` / `mats` legacy | `6935` / `2095` | `579` / `97` | BSP разобран, ландшафт — падение |
| `core probe` | `parallel=1` (14:51) или `threadCreate(core2) failed; staying synchronous` (14:58, 19:35) | **`parallel=1`**, `worker=13.43ms` | — |
| `parallel render thread started core=2` | нет (синхронно) | **да** → после первого кадра стоп | — |
| `run: frame 120` | да (в синхронных прогонах 14:58/19:35, ~6.05–6.47 FPS) | **нет** (картинка замирает на 1-м кадре) | — |
| `bad_alloc`/`MEM_FATAL` | нет | нет | нет (но `vector::_M_default_append` = length_error) |

## 6. Восстановление SD

Выполнено 23:31 (после остановки всех процессов Azahar):

- Удалены временные 2.0-файлы; `collision/` пересоздана из backup (4 файла).
- Из `backup_sd_20261221_225540` возвращены `data.pak`, `legacy.pak`, `mod.txt`,
  `world.txt`, `gothic3ds.3dsx`, `stutterfix.3dsx`, `settings.bin`, `g3og.log`.
- Проверка по манифесту: **все 12 файлов совпали по размеру, SHA-256 и mtime** (включая
  `collision/*`); `saves\opengothic\save_slot_0.sav` (77 594 494 Б) на месте и не изменён;
  старый кэш `g3og-v3-1f111d26a46ff7e3` не тронут (2581 файл, 1 834 894 271 Б).
- Новый 2.0-кэш `g3og-v3-9150cb6437d25cbc` вынесен из SD в
  `azahar20\cache_2.0_g3og-v3-9150cb6437d25cbc` (27 файлов, 1 355 264 515 Б); SD снова
  содержит только старое 1.2.11-окружение и старый `g3og.log` (119 411 Б, 20:31:54).
- Итоговое содержимое SD: `collision/` (4 старых файла), `g3og-v3-1f111d26a46ff7e3/`,
  `saves/`, `data.pak` 1 559 040 977, `legacy.pak` 348 852 221, `gothic3ds.3dsx` 5 295 936,
  `stutterfix.3dsx` 5 291 128, `mod.txt` 28 (`TheChroniclesOfMyrtana.ini`), `world.txt` 23
  (`ARCHOLOS_MAINLAND.ZEN`), `settings.bin` 70, `g3og.log` 119 411.

## 7. Ограничения

- Azahar LLE (New3DS, эмуляция) ≠ реальная консоль; CIA/FBI/железо не проверялись.
- 3DSX не пересобирался, исходники не менялись; проверялся артефакт 22:53 как есть.
- Кэш VFS для быстрых прогонов предзаполнялся из `hostsmoke\vfsmat` (эквивалент
  материализации рантайма; холодный прогон 1 показал, что сам рантайм материализует
  корректно, но со скоростью ~2 МБ/с и ~11–12 мин на 1.355 ГБ).
- Нет 2.0 `collision/*.col/.vbs/.wp`: физика/коллизии/waypoint-спавн не проверены
  (`insertPlayer … fallback`).
- Нет 2.0 `music.pak`/`speech*.pak`/`video.pak`; музыка/речь/видео/титры не проверены
  (ошибок из-за их отсутствия не зафиксировано).
- `KM_Textures.mod` не входит в `vfs20.pak` (<2 ГиБ), текстуры — из `legacy.pak`.
- Управление/меню/сохранение/загрузка/ходьба/бой/диалоги не проверялись (ввода в Azahar
  не было; хорда START+SELECT через PostMessage не сработала).
- `run: frame ...` строки не попадают в `g3og.log` немедленно из-за буферизации
  (см. §4.2); вывод о замирании сделан по двум идентичным скриншотам окна (PrintWindow)
  и отсутствию роста лога/файлов кэша.

## 8. Выводы и что требует внимания

1. **Island 2.0:** скрипты/сессия/legacy-мир/спавн героя 2.0 (`Game version 101`,
   `Save version 2`, `npcs=2 hero=1`) в Azahar поднимаются, первый кадр мира рисуется,
   но после `render: parallel render thread started core=2` приложение перестаёт
   обновлять экран/лог (замирает на 1-м кадре, ~1 ядро CPU). Похоже на проблему
   параллельного render thread (core 2) в Azahar LLE / handshake'а `renderAsync` —
   в прежних прогонах 1.2.11 Azahar оставался синхронным (`threadCreate(core2) failed`)
   и доходил до `run: frame 120`. Нужно проверить на реальной New 3DS и/или
   продиагностировать `renderAsync`/`startRenderThread`/`condition_variable` и
   рассмотреть фолбэк на синхронный рендер, если воркер не стартует/не отвечает.
2. **Mainland 2.0:** `world exception: vector::_M_default_append` /
   `unable to load landscape mesh` при разборе ландшафта из `new_mainland_scripts.pak` —
   старт блокирован; нужен разбор загрузчика ландшафта (размеры/счётчики чанков
   `c045/c050/c0ff`) или проверка совместимости бейка `new_mainland_scripts.pak`.
3. **Лог:** `run: frame `, `legacy frame `, `run.perf `, `runtime.*` не сбрасываются
   `fflush` в `ogLog3ds` — smoke/автотесты по логу не видят кадры; стоит добавить
   `run: frame ` (и/или периодический `fflush`/строку `run.perf`) в список сброса.
4. **Мелочи:** `no "Gothic.ini" file in path` при `mod.txt=Gothic.ini` (настройки
   дефолтные — как в host smoke); отсутствие 2.0-коллизий и медиа-паков; масса
   `address translation failure` и нереализованных `HookEngineI`-хуков 2.0.

## 9. Артефакты (в `C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\`)

- `backup_sd_20261221_225540\` — резервная копия старого SD; `manifest_old.csv` — хеши/размеры/mtime.
- `old_g3og_1211.log` — старый лог 1.2.11 (20:31:54).
- `run_island\g3og.log` — прогон 1 (холодный кэш VFS, 300 с, 362 Б).
- `run_island_cached\g3og.log` — прогон 2 (Island с кэшем, 303 строки, 26 346 Б).
- `run_island_long\g3og.log` — прогон 3 (долгий, 303 строки, 26 344 Б).
- `run_island_probe\g3og.log`, `shot1_island_probe.png`, `shot2_island_probe.png`
  (побайтно идентичны; сцена 2.0 Island, `0 FPS`), `shot1_top.png`, `shot1_bottom_zoom.png`,
  `shot*_screen.png` — прогон 4.
- `run_mainland_probe\g3og.log` — прогон 5 (Mainland, 57 строк, 4 668 Б).
- `cache_2.0_g3og-v3-9150cb6437d25cbc\` — 2.0-кэш, вынесенный из SD.
- `run_watch.ps1`, `run_watch2.ps1`, `run_probe.ps1` — использованные PowerShell-скрипты
  запуска/мониторинга/снятия скриншотов (PrintWindow).
