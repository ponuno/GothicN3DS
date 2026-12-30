# Archolos 2.0: генерация collision-кэшей Mainland/Island и проверка Mainland в Azahar

Дата: 22.12.2026. Репозиторий: `C:\gothic3ds`.

Работа выполнена без изменения исходного кода и без коммитов: менялись только
временные файлы в
`C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\collision20\` и
`...\azahar20\run_mainland_col\`, а также создан этот отчёт.
SD-карта Azahar после теста восстановлена из свежего backup и проверена.

## 0. Краткий итог

- **2.0 collision-кэши для Mainland сгенерированы успешно** (`.col`, `.vbs`,
  `.wp` и бинарный raw `ARCHOLOS_MAINLAND.ZEN`), host завершился с кодом 0.
  Все ключевые проверки в логе: `collision bake: ok=1`,
  `collision verify: ok=1`, `vob collision bake result: ok=1`,
  `waypoint ground: ok=1`, `world binary saved`.
- **Для Island 2.0 кэши также сгенерированы успешно** (быстро, 8 с).
- **Azahar Mainland 2.0 с новыми кэшами прошёл дальше, чем раньше:**
  - raw ZEN override и collision-кэши реально используются;
  - `world obj VobTree` пройден;
  - VobTree стримится по корням (`world vob stream 4/45 ... 45/45`,
    `world vobs streamed roots=45`), а не читается целиком в память;
  - `world done` и `mem session after world` достигнуты;
  - скриптовый старт `STARTUP_ARCHOLOS_MAINLAND` дошёл до
    `STARTUP_KM_PART_12` и инициализации 1024 NPC.
- **До `runtime.start ok` Mainland не дошёл.** Новый блокер — нехватка памяти
  (linear/tiny/mid heap) во время скриптового старта:
  `alloc: fail size=46 pc=005d5c08` (`std::string::_M_mutate`) и
  `alloc: fail size=132 pc=005a2790` (`__cxa_allocate_exception`),
  `alloc: new fail size=46`, при
  `lin=651520/20295680 mid=262144/262144 tiny=196608/196608 book=32768/32768`.
  Это уже не collision/VobTree и не `ArchiveBinary`/`Mesh::load`.
- **SD восстановлена:** 13 файлов из backup совпали по размеру, mtime и
  SHA-256 (`mismatches=0`); старый кэш 1.2.11
  `g3og-v3-1f111d26a46ff7e3` не изменён (2581 файл, 1 834 894 271 байт,
  `diffLines=0`); временный 2.0-кэш `g3og-v3-9150cb6437d25cbc` с SD удалён.

## 1. Host-бинарник и временный host-root

Использован свежий host с overlay/KmLib/Hardcore и collision-бейком:

```text
C:\Users\vasya\AppData\Local\Temp\opencode\build-hc-log-host\port\opengothic\g3ds-og-host.exe
размер: 12 892 970 байт
mtime:  2026-12-21 23:40:10
SHA-256: C5CDA90250B7F4CF3BE0B9E5296953ADAC4AAB0D98C7E460DC93283BA934ED39
```

Проверено, что бинарник содержит строки/поддержку
`G3DS_OG_BAKE_COLLISION`, `G3DS_OG_VERIFY_COLLISION`,
`G3DS_OG_BAKE_VOB_COLLISION`, `G3DS_OG_BAKE_WAYPOINTS`,
`G3DS_OG_COLLISION_CACHE`, `G3DS_OG_CONVERT_WORLD_BINARY`,
`collision bake`.

Временный host-root воспроизводил `prepareArcholos2HostRoot()` из
`windows/launcher.cpp`:

- `<root>\system\` — копия всех `*.ini` из
  `C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana\system\`
  (`Gothic.ini`, `SystemPack.ini`);
- `<root>\_work\Data\Scripts\_compiled\`;
- `<root>\_work\Data\Scripts\content\CUTSCENE\`;
- `<root>\Data` — junction (`cmd /c mklink /J`) на
  `C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana\Data`.

Корни создавались в `azahar20\collision20\hostroot_mainland` и
`hostroot_island`; после бейка junction и временные корни удалены (Data
установки не затронута).

Переменные окружения и команда (Mainland; для Island заменяется stem/world):

```powershell
$root = "C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\collision20"
$hr   = Join-Path $root "hostroot_mainland"
$exe  = "C:\Users\vasya\AppData\Local\Temp\opencode\build-hc-log-host\port\opengothic\g3ds-og-host.exe"
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"

$env:G3DS_OG_BAKE_COLLISION      = Join-Path $root "archolos_mainland.col"
$env:G3DS_OG_VERIFY_COLLISION    = "1"
$env:G3DS_OG_BAKE_VOB_COLLISION  = Join-Path $root "archolos_mainland.vbs"
$env:G3DS_OG_BAKE_WAYPOINTS      = Join-Path $root "archolos_mainland.wp"
$env:G3DS_OG_COLLISION_CACHE     = Join-Path $root "archolos_mainland.col"
$env:G3DS_OG_CONVERT_WORLD_BINARY= Join-Path $root "ARCHOLOS_MAINLAND.ZEN"

& $exe -g "$hr" -game:Gothic.ini -w "ARCHOLOS_MAINLAND.ZEN" `
  --frames 1 --out (Join-Path $root "_host_mainland.png") *> (Join-Path $root "bake_mainland.log")
```

Для Island: `hostroot_island`, `archolos_island.*`, `ARCHOLOS_ISLAND.ZEN`,
`_host_island.png`, `bake_island.log`, `-w "ARCHOLOS_ISLAND.ZEN"`.

## 2. Сгенерированные кэши

### 2.1. Mainland

Время работы host: **166.1 с**, exit code **0** (файлы кэшей записаны в первые
~12 с, остальное — проход `--frames 1`).

| Файл | Размер, байт | mtime | SHA-256 |
|---|---:|---|---|
| `archolos_mainland.col` | 24 177 768 | 2026-12-22 00:01:07 | `5DC32376BE69AD88D8952B226B9B2CB0B8C3DB10DC6493BF24DF2A2C2654DE03` |
| `archolos_mainland.vbs` | 6 706 352 | 2026-12-22 00:01:10 | `32215444A064ED15EF744D82C5BA08A7E3D4272C7FE12F6B13BA428EF5D2E2CE` |
| `archolos_mainland.wp` | 780 244 | 2026-12-22 00:01:11 | `2DF277D599037C24CEFCADED5F7DE9C940BCEDEA2FC362A500288E7E05475AE8` |
| `ARCHOLOS_MAINLAND.ZEN` (raw binary) | 26 714 994 | 2026-12-22 00:01:06 | `221FE8CDE934E20140199C78184F16A1892D0D4422F06D155DDC1F907F09F244` |
| `_host_mainland.png` | 273 356 | 2026-12-22 00:03:45 | — |
| `bake_mainland.log` | 123 100 | 2026-12-22 00:03:46 | — |

Ключевые строки `bake_mainland.log`:

```text
world binary saved: C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\collision20\ARCHOLOS_MAINLAND.ZEN
collision bake: ok=1 chunks=10647 parts=10647 tris=1235415 water=68675 verts=860265 mats=2666 coarsened=1133 maxErr=0.2
collision verify: tested=50 water=12 mismatches=0 hits=2 misses=144 cached=984396
collision verify: ok=1
vob collision bake: ok=1 kinds=1057 instances=18228 dynamic=851 tris=385625 verts=216609 grid=81x71 items=23787 bytes=6<LF>706352
vob collision bake result: ok=1 kinds=1057 instances=18228 tris=385625 verts=216609 bytes=6706352
waypoint ground bake: way=18159 free=6198 start=25 hits=24122 misses=260 bytes=780244
waypoint ground: ok=1 count=24382
```

(В строке `vob collision bake` лог-вывод перемешан с `\n` внутри числа
`bytes=6706352`; итоговая строка `vob collision bake result` и размер файла
подтверждают 6 706 352 байта.)

### 2.2. Island

Время работы host: **8 с**, exit code **0**.

| Файл | Размер, байт | mtime | SHA-256 |
|---|---:|---|---|
| `archolos_island.col` | 2 148 328 | 2026-12-22 00:03:58 | `ADE9DA6BCED6830ADF241D1DA1B7E7864A7F28CA49D6BE824838D3A2B1D325A9` |
| `archolos_island.vbs` | 138 772 | 2026-12-22 00:03:58 | `6915838574559AFA3601639866329F70332503184FA1DAAF8D90ED254743F24A` |
| `archolos_island.wp` | 1 172 | 2026-12-22 00:03:58 | `1C2745203282D16B6F85B343B954AC6A2E1582C7D1AE8C9A37A32D98575EAC6F` |
| `ARCHOLOS_ISLAND.ZEN` (raw binary) | 556 142 | 2026-12-22 00:03:58 | `C26221ABDD6EFB48365AA0FC869ADADF60F8F8A7E5F8009CA5F38480F5D13138` |
| `_host_island.png` | 275 324 | 2026-12-22 00:04:05 | — |
| `bake_island.log` | 31 158 | 2026-12-22 00:04:05 | — |

Ключевые строки `bake_island.log`:

```text
world binary saved: C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\collision20\ARCHOLOS_ISLAND.ZEN
collision bake: ok=1 chunks=699 parts=699 tris=89779 water=1702 verts=65012 mats=25 coarsened=202 maxErr=0.250 bytes=21<LF>48328
collision verify: tested=51 water=12 mismatches=0 hits=100 misses=84 cached=1028950
collision verify: ok=1
vob collision bake: ok=1 kinds=30 instances=136 dynamic=1 tris=9649 verts=5759 grid=10x5 items=165 bytes=138772
vob collision bake result: ok=1 kinds=30 instances=136 tris=9649 verts=5759 bytes=138772
waypoint ground bake: way=35 free=0 start=1 hits=36 misses=0 bytes=1172
waypoint ground: ok=1 count=36
```

(Аналогичный разрыв строки в логе: `bytes=21<LF>48328` = 2 148 328 байт.)

## 3. Подготовка Azahar и backup SD

Свежий backup SD (до любых изменений):

```text
C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\backup_sd_20261222_000431\
  manifest.csv           — 13 файлов: name,length,mtime,sha256
  manifest_oldcache.txt  — 2581 файл старого кэша g3og-v3-1f111d26a46ff7e3
  data.pak, legacy.pak, gothic3ds.3dsx, mod.txt, world.txt,
  settings.bin, stutterfix.3dsx, g3og.log, collision/* (4), saves/...
```

Старый кэш `g3og-v3-1f111d26a46ff7e3` (2581 файл, 1 834 894 271 байт) не
копировался в backup и не изменялся; его состояние снято в
`manifest_oldcache.txt` и сверено после теста.

Для теста Mainland 2.0 на SD было установлено:

- `gothic3ds.3dsx` ← `C:\gothic3ds\gothic3ds.3dsx`
  (6 428 476 байт, mtime 2026-12-21 23:40:00,
  SHA-256 `A78D5C8A812FB11BE2ACA46D1078FDE0DFCD62B382F4CCDA3136BA555C0E7FC0`);
- `data.pak` ← `hostsmoke\vfs20.pak`
  (1 355 265 580 байт, SHA-256 `311DFC8333C2E632AADC1DB8025B6E6A85873DF99AB0196D8AF5B50C179AFBA6`);
- `legacy.pak` ← `bakecheck\new_mainland_scripts.pak`
  (608 292 496 байт, SHA-256 `2E1AA91170D4C966A8C390BB154405141EB26E06885BDE0009DA231B807887B9`);
- `mod.txt` = `Gothic.ini\r\n` (12 байт);
- `world.txt` = `ARCHOLOS_MAINLAND.ZEN\r\n` (23 байта);
- `collision/` очищен от старых 1.2.11 файлов и заполнен только 4 новыми
  2.0-файлами Mainland из `collision20\`;
- 2.0-кэш `g3og-v3-9150cb6437d25cbc` скопирован из
  `azahar20\cache_2.0_g3og-v3-9150cb6437d25cbc` (27 файлов, 1 355 264 515 байт),
  старый `g3og-v3-1f111d26a46ff7e3` оставлен на месте;
- старый `g3og.log` удалён перед запуском.

Запуск: `C:\gothic3ds-opengothic\build-og\azahar-g3-bvh\azahar_g3.exe`
с аргументом `...\3ds\gothic3ds\gothic3ds.3dsx`; лог `g3og.log` снимался
скриптом `run_mainland_col\run_col.ps1`.

## 4. Результаты Azahar

### 4.1. До новых кэшей (для сравнения)

По `azahar20\run_mainland_fix\g3og_attempt2.log`: после фикса
`ArchiveBinary.cc` меш Mainland 2.0 разбирался успешно
(`mesh vertices n=1110680`, `pass1 tri=1524148`, `pass2 idx=4572444`), но
`collision/archolos_mainland.col` отсутствовал, `streamVobs` был ложным, и на
`world obj VobTree pos=170240138` возникал
`alloc: fail size=19` (`HostFileRead::read_line_then_ignore` / `Read::read_line`).

### 4.2. После генерации кэшей

Артефакты прогона:

```text
C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\run_mainland_col\
  g3og_mainland_col.log      95 480 байт
  monitor_mainland_col.txt   87 071 байт
  shot_mainland_col.png     179 580 байт
  azahar_stdout_mainland_col.log / azahar_stderr_mainland_col.log — пустые
  run_col.ps1
```

Лог `g3og_mainland_col.log`, ключевые строки:

```text
[104]  start: collision dir sdmc:/3ds/gothic3ds/collision
[163]  start: vfs cache hit sdmc:/3ds/gothic3ds/g3og-v3-9150cb6437d25cbc
[7147] start: constructing GameSession(ARCHOLOS_MAINLAND.ZEN)
[16483] world raw vfs override /_work/ARCHOLOS_MAINLAND.ZEN
[16671] collision cache opened sdmc:/3ds/gothic3ds/collision/archolos_mainland.col chunks=10647
[17070] vob collision opened sdmc:/3ds/gothic3ds/collision/archolos_mainland.vbs kinds=1057 instances=18228
[17077] world obj MeshAndBsp pos=152
[17456] world obj VobTree pos=10396501
[18256] world parsed verts=0 idx=0 mats=0 vobs=0 ms=1774
[18258] world terrain skipped: Legacy g3::World active
[18444] world vbt source=zen checkMs=9
[20319] world vob stream 4/45
[39018] world vob stream 45/45
[39020] world vobs streamed roots=45 ms=20585
[42335] world waypoint ground file=sdmc:/3ds/gothic3ds/collision/archolos_mainland.wp ok=1 way=1 free=1 start=live objectFloors=429
[45372] world waynet ms=6340 total=28890
[45372] res[world done] tex=40/159(269ms) ...
[45374] mem world done               arena=94359552 used=92913496 free=1446056 heap=100139008 brk=94359552 lin=16342400/20295680 ...
[45375] mem session after world      arena=94359552 used=92913496 free=1446056 ...
[53320] mem session after dialogs    arena=96993280 used=95557648 free=1435632 ...
[53321] mem script startup_global    arena=96993280 used=95557648 free=1435632 ...
[69685] scr[npc] npcInit=512/11483ms routine=103/19ms add=511/16361ms vis=518/9005ms body=512/2ms itemInit=7687/353ms itemAdd=0 inv=0
[75924] scr[npc] npcInit=1024/13252ms routine=336/55ms add=1023/22598ms vis=1030/9263ms body=1024/4ms itemInit=8791/420ms itemAdd=0 inv=0
[75925] mem npc                      arena=100139008 used=99801312 free=337696 heap=100139008 brk=100139008 lin=877056/20295680 ord=21105 fb=47627/38218281/69632/42078/4559/990 live=13383643 tiny=196608/0/196608 mid=262144/0/262144 m32=2/8160
[76210] alloc: fail size=46 pc=005d5c08 lin=651520 mid=262144/262144 tiny=196608/196608 book=32768/32768 m32=2/8160
[76210] alloc: new fail size=46 lin=651520 mid=262144/262144 book=32768/32768
[76211] alloc: fail size=132 pc=005a2790 lin=651520 mid=262144/262144 tiny=196608/196608 book=32768/32768 m32=2/8160
```

Что это подтверждает:

- **Новые 2.0-кэши используются:** открыты
  `collision/archolos_mainland.col` (`chunks=10647`),
  `archolos_mainland.vbs` (`kinds=1057 instances=18228`) и
  `archolos_mainland.wp` (`ok=1`, `way=1 free=1 start=live`);
  сработал raw override `/_work/ARCHOLOS_MAINLAND.ZEN`.
- **VobTree больше не читается целиком в память:** `world vbt source=zen`
  (checkMs=9), затем потоковый проход `world vob stream 4/45 ... 45/45` и
  `world vobs streamed roots=45 ms=20585`. Пик памяти на `world vobs streamed`
  — `arena=92479488 used=88371424 free=4108064`; `world done` —
  `arena=94359552 used=92913496 free=1446056`.
- **World-загрузка завершена:** `world done` достигнут, `mem session after
  world` = 92 913 496 использовано.
- **Скриптовый старт пошёл дальше:** после `mem script startup_global`
  начался `STARTUP_ARCHOLOS_MAINLAND`; в логе 81 повтор
  `MEM_ERROR`/`List_ForFS: No valid pointer` из цепочки
  `B_UNFUCKITEMFLAGS` → `B_REFRESHATINSERT` → `WLD_INSERTNPC` →
  `STARTUP_KM_PART_*` → `STARTUP_ARCHOLOS_MAINLAND`, а также 108 записей
  `fixNpcPosition` (`hasCol=1`/`snapCol=1`). К моменту падения успели
  инициализироваться 1024 NPC (`scr[npc] npcInit=1024`, `itemInit=8791`).
- **Фатальный этап:** `alloc: fail size=46` в `std::string::_M_mutate`
  (`pc=005d5c08`), затем попытка бросить исключение через
  `__cxa_allocate_exception` (`pc=005a2790`, размер 132) тоже не смогла
  выделить память (`alloc: fail size=132`). К этому моменту
  `tiny=196608/196608`, `mid=262144/262144`, `book=32768/32768` заполнены,
  свободный linear-остаток упал до ~651 КБ (`lin=651520`).

`runtime.start ok`, `GameSession ok`, `Legacy world ok`, `npcs=...` и
`parallel=1` в логе отсутствуют. Процесс Azahar на момент `alloc: fail` ещё
был жив; после фиксации маркера ошибки (через 3 с) он был остановлен, скриншот
`shot_mainland_col.png` снят.

Время: запуск в 00:06:21.8, маркер `alloc: fail` зафиксирован монитором на
196.8 с, остановка — на 200 с. В логе приложения `world done` имеет отметку
`[45372]` мс, `alloc: fail` — `[76210]` мс.

### 4.3. Восстановление SD

SD восстановлена из
`azahar20\backup_sd_20261222_000431`:

- удалён временный 2.0-кэш `g3og-v3-9150cb6437d25cbc`;
- возвращены все 13 файлов (`data.pak`, `legacy.pak`, `gothic3ds.3dsx`,
  `mod.txt`, `world.txt`, `settings.bin`, `stutterfix.3dsx`, `g3og.log`,
  `collision/*` — 4 старых 1.2.11 файла, `saves/opengothic/save_slot_0.sav`);
- сверка с `backup_sd_20261222_000431\manifest.csv`:
  **13 файлов, `mismatches=0`** (размер, mtime, SHA-256);
- старый кэш `g3og-v3-1f111d26a46ff7e3`: 2581 файл, 1 834 894 271 байт,
  `diffLines=0` относительно `manifest_oldcache.txt`;
- в `...\3ds\gothic3ds\` нет лишних 2.0-каталогов/файлов; остались исходные
  `collision`, `g3og-v3-1f111d26a46ff7e3`, `saves`, `data.pak`, `g3og.log`,
  `gothic3ds.3dsx`, `legacy.pak`, `mod.txt`, `settings.bin`,
  `stutterfix.3dsx`, `world.txt`.

## 5. Оставшиеся блокеры и ограничения

1. **Главный оставшийся блокер Mainland 2.0 в Azahar — нехватка памяти на
   скриптовом старте**, а не collision-кэши/VobTree:
   `STARTUP_ARCHOLOS_MAINLAND` → `STARTUP_KM_PART_12` после 1024 NPC,
   `arena=100139008 used=99801312 free=337696`, `tiny/mid/book` заполнены,
   `lin=877056` (до попытки исключения) → `lin=651520`,
   `alloc: fail size=46` / `alloc: fail size=132`.
   Нужен отдельный фикс памяти/старта (например, снизить footprint VM/мира/
   NPC, освобождать ресурсы до старта скриптов, увеличить linear heap/arena или
   отложить инициализацию части NPC); в рамках этой задачи код не менялся.
2. **`runtime.start ok` не достигнут**, поэтому `npcs=...`/`parallel=1` и
   проверка рендер-потока не выполнялись. Известное зависание render thread
   остаётся отдельным багом и на этом прогоне не проверялось.
3. **Island 2.0 в Azahar не запускался** — для него только сгенерированы и
   проверены host-бейком 4 файла кэшей. При необходимости тест Island можно
   повторить с `bakecheck\new_island_scripts_full.pak` (353 817 684 байта) и
   `archolos_island.*` из `collision20\`.
4. `world vbt source=zen` (не `binary`): raw override `ARCHOLOS_MAINLAND.ZEN`
   используется, но VobTree читается из ZEN-потока; это штатное поведение для
   данного прогона, стриминг по 45 корням работает.
5. В `g3og_mainland_col.log` во время `WLD_INSERTNPC`/`STARTUP_KM_PART_*`
   многократно встречаются `MEM_ERROR`/`List_ForFS: No valid pointer`
   (`81` раз) и `fixNpcPosition fallback` — это скриптовые/диагностические
   сообщения этапа старта; они не мешали пройти `world done` и не являются
   ошибкой collision-кэша.
6. Временные артефакты оставлены в `azahar20\collision20\` и
   `azahar20\run_mainland_col\`; host-root с junction после бейка удалены.
