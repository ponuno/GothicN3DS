# Archolos 2.0 на 3DS: исправление чтения заголовка BINARY-архивов (`ArchiveBinary.cc`)

Дата: 21.12.2026.

Итог коротко:

- **Причина падения Mainland 2.0 найдена и исправлена на 3DS:** upstream
  `ZenKit/src/archive/ArchiveBinary.cc` применён как 3DS-overlay
  `port/opengothic/3ds/zenkit/ArchiveBinary.cc` с исправлением
  `G3DS_ZENKIT_HEADER_NEWLINE_FIX` (то же, что уже применяется host-сборкой
  через `cmake/PatchZenKit.cmake`).
- **Сборка 3DS прошла:** `make -j8 OPENGOTHIC=1` (EXITCODE=0),
  `gothic3ds.3dsx` 6 428 476 Б, SHA-256
  `A78D5C8A812FB11BE2ACA46D1078FDE0DFCD62B382F4CCDA3136BA555C0E7FC0`.
  В линковку реально попал новый объект
  `build-3ds/og/port/opengothic/3ds/zenkit/ArchiveBinary.o`
  (и старый upstream-объект в `.map` отсутствует).
- **На Azahar Mainland 2.0 больше не падает с `vector::_M_default_append`:**
  ландшафтный меш полностью читается (`mesh vertices n=1110680`,
  `mesh polygons pass1 tri=1524148`, `pass2 idx=4572444 mats=1524148`),
  загрузка доходит до `world obj VobTree pos=170240138`.
- **Но Mainland 2.0 всё ещё не стартует:** после `VobTree` возникает уже другая,
  отдельная проблема — нехватка памяти при разборе всего VobTree без
  collision-кэша (`alloc: fail size=19` внутри `Read::read_line`). Это не
  `_M_default_append` и не ошибка `ArchiveBinary`/`Mesh::load`; подробности в §4.
- **SD восстановлена** из свежей резервной копии, все 13 файлов совпали по
  размеру/mtime/SHA-256, старый кэш 1.2.11 не изменён.

---

## 1. Причина

В `third_party/OpenGothic/lib/ZenKit/src/archive/ArchiveBinary.cc`
`ReadArchiveBinary::read_header()` читал строку `END` через
`read->read_line_then_ignore("\n")`. Этот метод съедает **все** подряд идущие
переводы строк после `END`, включая первый байт следующего за заголовком
бинарного поля.

В Archolos 2.0 вложенный BINARY-архив материалов ландшафтного меша содержит
3338 объектов (`0x00000D0A` little-endian: байты `0A 0D 00 00`). Первый байт
счётчика `0x0A` совпадает с `\n` и съедался, `Mesh::load` получал искажённый
count, `materials.resize(count)` бросал `std::length_error`
(`vector::_M_default_append`), что и давало в логе:

```text
world exception: vector::_M_default_append
[og:E] unable to load landscape mesh
start failed: vector::_M_default_append
```

Host-сборка уже использует исправленный ZenKit из `_deps/zenkit-src` (патч
`cmake/PatchZenKit.cmake`), а 3DS Makefile компилировал upstream-файлы ZenKit
напрямую из `third_party/OpenGothic/lib/ZenKit/src/`, поэтому фикс на 3DS не
попадал.

## 2. Изменения

Изменены только файлы в разрешённой зоне; `port/opengothic/CMakeLists.txt`,
`third_party/OpenGothic`, `port/opengothic/3ds/zenkit/Mesh.cc`,
`og_ui.cpp`, `og_runtime.cpp`, `og_archolos.*`, `3ds/game/*` не менялись.

1. **Новый файл `port/opengothic/3ds/zenkit/ArchiveBinary.cc`**
   - взят исправленный `build-imp/_deps/zenkit-src/src/archive/ArchiveBinary.cc`
     (лицензионный заголовок MIT сохранён, маркер
     `G3DS_ZENKIT_HEADER_NEWLINE_FIX` на месте);
   - изменён только include заголовка реализации под новое расположение:
     `#include "ArchiveBinary.hh"` → `#include "archive/ArchiveBinary.hh"`
     (резолвится через уже существующий `-I$(OG_ZENKIT)/src`);
   - SHA-256 файла:
     `78D78533345CEB08A4C95542E03D70077C0B251D2298EC14749A620ADFF527B3`.
2. **`Makefile` (минимальный diff в двух строках `OG_CCS`, строки 87–88):**
   - в `filter-out` добавлен
     `third_party/OpenGothic/lib/ZenKit/src/archive/ArchiveBinary.cc`;
   - в список 3DS-zenkit overlay добавлен
     `port/opengothic/3ds/zenkit/ArchiveBinary.cc`.
3. **`port/opengothic/3ds/zenkit/Mesh.cc` не изменялся:** после фикса счётчик
   материалов читается корректно, `Mesh::load` на Mainland 2.0 проходит
   целиком; других `std::length_error`/`_M_default_append` на этом пути не
   наблюдается.

Host-сборка не затронута: `port/opengothic/CMakeLists.txt` не менялся, host
продолжает использовать FetchContent ZenKit с `PatchZenKit.cmake`.

## 3. Сборка 3DS

Команда (WSL, devkitARM):

```bash
export DEVKITPRO=/home/vasya/devkitpro DEVKITARM=/home/vasya/devkitpro/devkitARM
export PATH=/home/vasya/devkitpro/devkitARM/bin:/home/vasya/devkitpro/tools/bin:$PATH
cd /mnt/c/gothic3ds && make -j8 OPENGOTHIC=1
```

Результат: `EXITCODE=0`, `built ... gothic3ds.3dsx`.

| Проверка | Результат |
|---|---|
| `build-3ds/og/port/opengothic/3ds/zenkit/ArchiveBinary.o` | 617 700 Б, 21.12.2026 23:38:02, присутствует |
| старый `.../third_party/OpenGothic/lib/ZenKit/src/archive/ArchiveBinary.o` | остался с прошлой сборки (14:22:09), в линковку не входит |
| ссылок на старый `.../src/archive/ArchiveBinary` в `build-3ds/gothic3ds.map` | 0 |
| ссылок на `port/opengothic/3ds/zenkit/ArchiveBinary` в `.map` | 217 |
| путь исходника в DWARF `gothic3ds.elf` | `/mnt/c/gothic3ds/port/opengothic/3ds/zenkit/ArchiveBinary.cc` |
| релокации нового объекта на `read_line_then_ignore` | 0 |
| релокации нового объекта на `read_char` | 8 |
| `gothic3ds.3dsx` | 6 428 476 Б, SHA-256 `A78D5C8A812FB11BE2ACA46D1078FDE0DFCD62B382F4CCDA3136BA555C0E7FC0` |

`make -n OPENGOTHIC=1` подтверждает, что компилируется и линкуется именно
`build-3ds/og/port/opengothic/3ds/zenkit/ArchiveBinary.o`, а старый объект в
списке объектных файлов отсутствует. Лог сборки и проверка:
`C:\Users\vasya\AppData\Local\Temp\opencode\zen3dsfix\build.log`,
`...\zen3dsfix\verify.txt`.

## 4. Проверка на Azahar (Mainland 2.0)

### 4.1. Резервная копия и установка

- Свежая резервная копия текущего SD (1.2.11):
  `C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\backup_sd_20261221_234357\`
  (13 файлов, включая `collision/*` и `saves/`), манифест —
  `azahar20\manifest_sd_before_fixtest.csv`.
- Старый кэш `g3og-v3-1f111d26a46ff7e3` не копировался и не менялся:
  2581 файл, 1 834 894 271 Б.
- Временно установлено на SD:
  - `gothic3ds.3dsx` — новая сборка `C:\gothic3ds\gothic3ds.3dsx` (SHA-256 `A78D5C8A…FC0`);
  - `data.pak` — `hostsmoke\vfs20.pak` (1 355 265 580 Б);
  - `legacy.pak` — `bakecheck\new_mainland_scripts.pak` (608 292 496 Б);
  - `mod.txt` = `Gothic.ini\r\n`, `world.txt` = `ARCHOLOS_MAINLAND.ZEN\r\n`;
  - `collision/` очищена;
  - кэш 2.0 `g3og-v3-9150cb6437d25cbc` (27 файлов, 1 355 264 515 Б) скопирован
    из `azahar20\cache_2.0_g3og-v3-9150cb6437d25cbc`.

Запуск: Azahar `azahar_g3.exe` с SD-сборкой, лог `g3og.log`.

### 4.2. Результат: `_M_default_append` устранён

Лог прогона (полностью в `azahar20\run_mainland_fix\g3og.log`):

```text
[16454] collision cache unavailable sdmc:/3ds/gothic3ds/collision/archolos_mainland.col: ...
[16461] world obj MeshAndBsp pos=131
[16528] bsp chunk c000 pos=159844078
[16528] bsp chunk c010 pos=159844090
[16541] bsp chunk c040 pos=169022812
[16838] bsp tree parsed nodes=25592 leaves=12781
[20156] bsp mask built bytes=188376 ranges=1
[20169] bsp chunk c045 pos=170059557
[20206] bsp chunk c050 pos=170212935
[20218] bsp chunk c0ff pos=170240114
[20852] mesh vertices n=1110680
[24450] mesh polygons begin pos=87303382
[49685] mesh polygons pass1 tri=1524148 end=159844066
[73593] mesh polygons pass2 idx=4572444 mats=1524148
[73607] world obj VobTree pos=170240138
[82529] alloc: fail size=19 pc=002e9f5c lin=16243584 mid=262144/262144 tiny=196608/196608 book=32768/32768 m32=1/4080
[82530] alloc: new fail size=19 lin=16243584 mid=262144/262144 book=32768/32768
```

Сравнение с прежним логом (`docs/ARCHOLOS2_AZAHAR_SMOKE_RU.md`, §3/§4.4):
раньше падение происходило сразу после `bsp chunk c0ff` с
`vector::_M_default_append`. Теперь заголовок вложенного архива материалов
читается корректно, меш (1 110 680 вершин, 1 524 148 треугольников после
полигонов) загружается, и парсер переходит к `VobTree`. **Исправление
`ArchiveBinary.cc` на Mainland 2.0 подтверждено на Azahar.**

### 4.3. Новый отдельный блокер: память при разборе VobTree

После `world obj VobTree pos=170240138` возникает `alloc: fail size=19`
(и следом `alloc: new fail size=19`). `addr2line` по `pc=002e9f5c`:

```text
zenkit::Read::read_line(bool) [clone .constprop.1]
  <- zenkit::HostFileRead::read_line_then_ignore(...)
     /mnt/c/gothic3ds/port/opengothic/src/zenkit_vfs_3ds.cpp:225
  <- zenkit::Read::read_line(bool)
     /mnt/c/gothic3ds/third_party/OpenGothic/lib/ZenKit/src/Stream.cc:92
```

То есть не удалось выделить 19 байт под `std::string` при чтении строки из
ASCII-логе/архива. Причина — исчерпание обычного heap: к моменту `VobTree`
в heap уже находятся VM скриптов (~54 МБ) и разобранный меш мира
(~1.11 млн вершин + 4.57 млн индексов), а `collision/archolos_mainland.col`
для 2.0 отсутствует. Из-за этого в `og_world.cpp` `streamVobs` = false
(условие `collisionCache && legacyWorldEnabled()`), и `World::load()` пытается
разобрать весь огромный VobTree в память вместо streaming. Фолбэк аллокатора
в linear heap не срабатывает: `mid`/`tiny`/`book` пулы заполнены
(`book=32768/32768`), а `linearAlloc` не может выделить служебный узел.
`Read::read_line` объявлен `noexcept`, поэтому `std::bad_alloc` приводит к
`std::terminate`/зависанию: в логе нет `start failed:`/`world exception:`,
процесс остаётся жив до принудительной остановки.

Это задача следующего этапа (2.0 collision-кэш и/или streaming VobTree без
`.col`, память в `og_world.cpp`/`og_runtime.cpp` — вне зоны данной правки), а
не регрессия `ArchiveBinary`/`Mesh.cc`.

Прогоны:

- `run_mainland_fix\g3og_attempt1.log`, `run_info_attempt1.txt` — первый прогон,
  остановлен сразу после появления `alloc: fail` (224.7 с настенного времени).
- `run_mainland_fix\g3og.log`, `g3og_attempt2.log`, `run_info.txt` — второй
  прогон с ожиданием 330 с: `_M_default_append`/`length_error`/`bad_alloc` в
  логе нет, `sawAllocFail=True`, процесс жив до остановки скриптом.

### 4.4. Восстановление SD

После тестов SD восстановлена из
`azahar20\backup_sd_20261221_234357`:

- удалены временные 2.0-файлы и кэш `g3og-v3-9150cb6437d25cbc`;
- возвращены `data.pak`, `legacy.pak`, `gothic3ds.3dsx`, `mod.txt`,
  `world.txt`, `stutterfix.3dsx`, `settings.bin`, `g3og.log`, `collision/*`
  (4 файла), `saves/`;
- сверка с `manifest_sd_before_fixtest.csv`: `saved_files=13 mismatches=0`
  (размер, mtime, SHA-256);
- старый кэш `g3og-v3-1f111d26a46ff7e3`: 2581 файл, 1 834 894 271 Б (без
  изменений), новый кэш 2.0 на SD отсутствует.

## 5. Риски и ограничения

- Overlay дублирует upstream-файл ZenKit; при обновлении сабмодуля
  `third_party/OpenGothic` нужно синхронизировать `ArchiveBinary.cc` (ориентир —
  маркер `G3DS_ZENKIT_HEADER_NEWLINE_FIX` и `cmake/PatchZenKit.cmake`).
- Проверка выполнена в Azahar LLE (эмуляция New 3DS), не на реальной консоли и
  не в CIA; `make cia` не запускался.
- Mainland 2.0 в Azahar по-прежнему не доходит до `runtime.start ok` из-за
  отдельного блокера с памятью VobTree (§4.3). Для его снятия нужны 2.0
  collision-кэш (`.col`/`.vbs`/`.wp`) или streaming VobTree без кэша.
- Regression-прогон Island 2.0 в этом тесте не выполнялся; изменение затрагивает
  только чтение заголовка BINARY-архивов и не должно влиять на уже работавший
  путь Island (тот же патч уже используется host-сборкой).
- `Mesh.cc` намеренно не менялся: на пути Mainland 2.0 после фикса
  `Mesh::load` проходит без ошибок и без дополнительных рисков.
