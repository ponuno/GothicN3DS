# Handoff: новая версия Baker с 2D LOD (объекты, world mesh, NPC)

Дата: 21.12.2026  
Репозиторий: `C:\Users\vasya\Desktop\git\gothic3ds`  
Цель: новая версия Baker с оптимизированными и красивыми 2D LOD для объектов, world mesh и NPC; сохранить логику игры, сейвы, G1, FarSleep/AI Bubble.

---

## 1. Что уже сделано

### 2D LOD в Baker
Добавлены режимы:

- `--impostor` — 2D биллборды для крупных статических VOB (деревья, кусты, корабли и т.п.).
- `--impostor-world` — экспериментальный 2D LOD для building-like ячеек world mesh (города, дома, стены, крыши).
- `--npc-impostor` — 2D биллборды для NPC (per-look, из позы стояния `S_RUN`/`S_FISTRUN`/`S_WALK`, если есть `S_STAND` — он).
- `--impostor-tile N`, `--npc-impostor-tile N` (по умолчанию NPC tile = 32 px на вид).
- В Windows-лаунчер добавлены галочки:
  - `2D far objects: trees, bushes, ships (--impostor)`
  - `2D far characters (--npc-impostor)`

Ключевые файлы Baker:
- `tools/bake/impostor.h`, `tools/bake/impostor.cpp` — рендер двухвидового атласа, `buildWorldImpostors`, `npcImpostorModelBlob`, `npcStandSkin`.
- `tools/bake/import_zen.cpp` — создание impostor-квадов и разметка `BatchLod` для VOB.
- `tools/bake/populate.cpp` — NPC-импосторы, `meta/npclod`, `model/npc.impN`, `tex/npcimp_N.tga`.
- `tools/bake/chunker.cpp` — проброс `SrcTriangle::lod` в `ChunkBatch::detail`.
- `tools/bake/bake.cpp` — `scene.images`, `keepCoverage`, `WORLDF_LOD`, отчёт.
- `tools/bake/main.cpp`, `tools/bake/bake.h`, `tools/bake/importers.h`, `tools/bake/scene.h`.
- `core/include/g3ds/game.h` — `NPCLOD_MAGIC`, `NpcLodHeader`, `NpcLodEntry`.
- `port/opengothic/src/og_legacy.cpp` — runtime-путь NPC-билбордов: дальше 20 м NPC (кроме игрока) рисуется через `Model::drawSkinned` с identity-скелетом, откат на 3D при ошибке/незагруженной модели.
- `windows/launcher.cpp`, `CMakeLists.txt`, `tests/test_core.cpp`.

Важно: в `tools/bake/populate.cpp` восстановлена строка `if (n.hero) continue;` (в рабочем дереве она была ранее кем-то удалена; из-за этого падали тесты `inhabitants`).

### FarSleep и предыдущие оптимизации
FarSleep и AI Bubble уже были в рабочем дереве до этой сессии:
- `port/opengothic/src/og_npc_schedule.h`
- `port/opengothic/3ds/world/objects/npc.h/.cpp`
- `port/opengothic/3ds/world/worldobjects.h/.cpp`
- и др. незакоммиченные изменения в `port/opengothic/3ds/...`, `engine/...`, `platform/3ds/...`.

---

## 2. Проверка и результаты

### Тесты host/WSL
Команды:
```bash
cd /mnt/c/Users/vasya/Desktop/git/gothic3ds
cmake --build build-wsl --target test_core g3ds-host -j 8
mkdir -p /tmp/g3test
./build-wsl/tests/test_core /tmp/g3test impostors
./build-wsl/tests/test_core /tmp/g3test lod
./build-wsl/tests/test_core /tmp/g3test inhabitants
```
Результаты:
- `impostors` — OK (включая проверку загрузки `meta/npclod` и 6 NPC-импостор-моделей через `Model::loadEntry`);
- `lod` — **209 854 checks, 0 failed**;
- `inhabitants` — **2240 checks, 0 failed**;
- `og_legacy.cpp` с `-D__3DS__` проходит синтаксическую проверку host g++ (без ошибок; только warning в заголовке zenkit).

### Чистая LTO-сборка 3DS
Команда (на старом ПК; devkitPro был в WSL `/home/vasya/dkp-root/opt/devkitpro`):
```bash
cd /mnt/c/Users/vasya/Desktop/git/gothic3ds
export DEVKITPRO=/home/vasya/dkp-root/opt/devkitpro
export DEVKITARM=$DEVKITPRO/devkitARM
export PATH=$DEVKITARM/bin:$DEVKITPRO/tools/bin:$PATH
make clean
make -j8 OPENGOTHIC=1 LTO=1
```
Результат:
- `gothic3ds.3dsx` 5 296 132 байта;
- `gothic3ds.elf` 313 092 624 байта;
- `build-og-60/3ds-build-lto-farsleep.log` — успешно, `built ... gothic3ds.3dsx`;
- в ELF присутствуют строки FarSleep (`runtime.schedule`, `schedule barrier=`) и NPC-билбордов (`npc billboards`, `drawn 2d`).

CIA/CXI:
- `scripts/make_cia.sh` в рабочем дереве имеет CRLF; в WSL его надо запускать через копию без CR:
  ```bash
  python3 build-og-60/strip_cr.py scripts/make_cia.sh build-og-60/make_cia_tmp.sh
  ```
  либо собрать `makerom.exe`/`bannertool.exe` из Windows (`C:\msys64\opt\devkitpro\tools\bin`).
- Готовый CIA: `build-og-60/gothic3ds-lto-farsleep.cia`;
- CXI: `build-og-60/gothic3ds-lto-farsleep.cxi` (3 244 032 байта, SHA-256 `6E2C3561256E0B963903318123D85A26BD8B721741B5DDBA0DAD5E4A5FC9A494`).

### Перепёк Archolos
Команда:
```powershell
$env:PATH="C:\msys64\ucrt64\bin;"+$env:PATH
build-imp\g3ds-bake.exe world --game "C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana" `
  --mod TheChroniclesOfMyrtana --zen ARCHOLOS_MAINLAND.ZEN `
  --impostor --impostor-world --npc-impostor --wind `
  --no-follow --no-hero --no-font --no-voices --no-video --no-sound --no-weather-sfx `
  --water-grid 0 --no-fog-zones --no-script-check `
  -o build-og-60\imp_arch4.pak
```
Результат (`build-og-60/imp_arch4_bake.log`, `imp_arch4.pak` 321 300 804 байта):
- `2D impostors`: 9 996 объектов, 1 572 403 → 79 968 треугольников;
- `2D world impostors`: 324 ячейки, 228 665 → 2 592 треугольника, 324 текстуры;
- `2D character impostors`: 2 228 looks / 2 228 моделей / 2 228 текстур (2 854 564 треугольника позы стояния).

### Legacy-совместимый pak
Так как `imp_arch4.pak` содержит только mainland и без звука, он был слит со старым `legacy.pak`:
```bash
python3 build-og-60/merge_pak.py build-og-60/imp_arch4.pak <old legacy.pak> build-og-60/legacy_imp.pak
```
Итог:
- `build-og-60/legacy_imp.pak` — 517 428 021 байт, 35 053 записи, SHA-256 `471993CB0D3759E2BF0110745EAA52277165BF1F9425559D0C999C17C701E311`;
- проверен host-запуском (`g3ds-host`), открывается и работает.

**Внимание:** файлы `legacy.pak` в `build-og-60/azahar-load178`, `azahar-g3-bvh`, `azahar-ship178` были жёсткими ссылками (hardlink). При замене `azahar-load178/.../legacy.pak` через `Copy-Item` содержимое перезаписалось во всех трёх каталогах. Старый исходный `legacy.pak` (506 МБ) в этих каталогах больше не лежит; сейчас там `legacy_imp.pak` (517 МБ). При необходимости старый baseline можно перепечь заново.

### Изолированный Azahar (`build-og-60/azahar-load178`)
Конфигурация: New 3DS, CPU 100%, GPU timings on, HLE audio (`audio_emulation=0`), OpenGL; `settings.bin` имеет `farGeometry=2` (40 м), `npcDistance=1`, `drawMetres=120`.

Скрипты:
- `build-og-60/run-azahar-load178.ps1` — запуск/ожидание perf-строки/скриншот/остановка;
- `build-og-60/run-azahar-load178-city.ps1` — то же + отправка клавиш для quickLoad.

Результат основного прогона (новый CXI + `legacy_imp.pak`, старт на корабле):
- `legacy: npc billboards=2228`;
- `frames=1200..1499`: **52.81 FPS**, tick **11.95 ms**, render **6.73 ms**, GPU **12.89 ms**;
- сравнение с `opt13` (`opt13-test.log`): 47.28 FPS, tick 12.74 ms, render 7.91 ms, GPU 13.95 ms;
- новых ошибок нет; 2300 предупреждений `mobsi` и `char miss GIANT` совпадают с baseline;
- скриншот корабля/каюты сохранён: `build-og-60/azahar-load178-shots/ship.png` (попытка Save в первом скрипте падала из-за GDI+; в `run-azahar-load178-city.ps1` путь передаётся абсолютным — сохранение работает).

### Визуальная проверка world-impostors
Host-рендер (`build-wsl/g3ds-host`) городской сцены:
- `--cam -97849,2500,-96000,180,-15 --lod 0` → `build-og-60/city0.png`;
- `--lod 30` → `build-og-60/city30.png`;
- на 400×240 визуально без заметных артефактов; world-impostors включаются.

### Что не удалось визуально проверить в Azahar
Попытка получить городской скриншот в Azahar через патченный сейв:
- быстрый load в Azahar работает (`run: quickLoad ok`), но:
  - герой в сейве — это `worlds/ARCHOLOS_MAINLAND.ZEN/npc/0/data`;
  - его позиция хранится в двух местах: `x,y,z` на смещении **734** и `phyPos` на **1379**;
  - `angle` на смещении **746** (в градусах);
  - камера — `game/camera`: `range` 0, `spin` Vec3 4, `target` 16, `inter.target` 28, `inter.rotOffset` 40, `origin` 52, `angles` 64, `veloTrans` 76, `userRange` 88.
- Точки из `world/archolos_mainland/waynet` в районе `-97849,-105679` (House Albert) в основном **внутри дома**: `PARTM5_HOUSE_ALBERT_*`.
- Герой оказывался внутри дома или в воздухе; нормальный уличный скриншот NPC/world-impostors в Azahar пока не получен.

**Найденная уличная точка для следующей попытки:**
- `PARTM5_PATH_104`: `(-97743.6, 618.9, -104845.9)`, yaw `3.02` rad (~173°);
- ещё варианты: `PARTM5_PATH_25A` `(-98581.0, 624.7, -105184.8)`, yaw `-0.21`; `PARTM5_PATH_CLOWN_01` `(-98035.7, 622.6, -104745.4)`, yaw `-0.31`.

Скрипты для сейва:
- `build-og-60/patch_save_city.py` — патч `npc/0/data` + сдвиг камеры на дельту;
- `build-og-60/patch_save_view.py` — патч `npc/0/data` + камеры под произвольный вид;
- `build-og-60/save_slot_0.orig.sav` — исходный сейв (с корабля), `city_save*.sav` — эксперименты.
- В `azahar-load178/.../saves/opengothic/save_slot_0.sav` сейчас восстановлен исходный сейв; `legacy.pak` — `legacy_imp.pak`, `gothic3ds.cxi` — новый LTO CXI.

---

## 3. Артефакты

- Baker:
  - `build-imp/g3ds-bake.exe`, `build-imp/Gothic3DS-Baker.exe` (свежие, скопированы также в `build-win/`);
  - `build-og-60/g3ds-bake-impostor.exe`.
- 3DS:
  - `gothic3ds.elf`, `gothic3ds.3dsx`, `gothic3ds.smdh`;
  - `build-og-60/gothic3ds-lto-farsleep.cia`;
  - `build-og-60/gothic3ds-lto-farsleep.cxi`.
- Pak:
  - `build-og-60/imp_arch4.pak` (только mainland, с новыми 2D LOD, tile 32 для NPC);
  - `build-og-60/legacy_imp.pak` (legacy-совместимый, 517 МБ);
  - `build-og-60/city_imp.pak` (вариант с патченным spawnPos, spawnPos в legacy-рантайме не используется для старта игрока).
- Логи:
  - `build-og-60/3ds-build-lto-farsleep.log`, `3ds-clean-lto-farsleep.log`;
  - `build-og-60/imp_arch4_bake.log`;
  - `build-og-60/azahar-load178-ship.log`, `azahar-load178-cityload.log`.
- Скриншоты:
  - `build-og-60/city0.png`, `city30.png` (host, world impostors);
  - `build-og-60/azahar-load178-shots/ship.png`, `cityload.png`.

---

## 4. Следующие шаги

1. **Городской скриншот в Azahar**:
   - сначала проверить host-рендер уличной точки `PARTM5_PATH_104`:
     ```bash
     ./build-wsl/g3ds-host --pak build-og-60/legacy_imp.pak --still \
       --cam -97743.6,779,-104845.9,173,-3 --frames 3 --shots 1 --lod 30 \
       --out /tmp/street1
     ```
   - если вид уличный — пропатчить сейв: герой в `(-97743.6, 618.9, -104845.9)`, `angle` = 173° (или подобрать), камера с `state.spin` / `origin` / `target` под этот вид; загрузить через `run-azahar-load178-city.ps1` и снять скриншот.
   - проверить в кадре NPC на дистанции >20 м (билборды) и здания >40 м (world impostors) на артефакты/ popping.
2. **Реальный New 3DS**:
   - установить новый CXI/CIA и `legacy_imp.pak` на консоль (или собрать/установить CIA);
   - проверить 60 FPS, стабильность, отсутствие артефактов, сейвы/загрузку, двери/кровати, компаньонов/эскорт, `bubble failed=0`;
   - проверить, что New 3DS видит 178 МБ.
3. **Донастройка при необходимости**:
   - порог NPC-билбордов (сейчас 20 м) и `farGeometry` (25/40/60 м);
   - `TexturePool` (192 слота) — при большом числе уникальных look'ов часть импосторов откатывается на 3D;
   - при желании — octahedral impostor runtime (vertex shader + атлас) как следующий уровень качества.

---

## 5. Блокеры / ограничения

- **Реальный New 3DS отсутствует** — 60 FPS на железе не подтверждено; подтверждение только за пользователем.
- Полноценный городской визуальный тест NPC-билбордов/world-impostors **в Azahar** пока не завершён (нужен корректный уличный сейв).
- Временные файлы/эксперименты лежат в `build-og-60/`; рабочее дерево не закоммичено.
