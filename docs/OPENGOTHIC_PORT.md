# Переход на логику OpenGothic

> **Статус:** архитектура и каркас нового проекта. Старый `C:\gothic3ds` сохранён как резервная копия и не изменяется.
> Целевой проект: `C:\gothic3ds-opengothic`.

## 1. Цель и главный принцип

Скриптовая и игровая логика (Daedalus, `GameScript`, диалоги, квесты, распорядки, восприятие,
инвентарь, бой, магия, триггеры, сохранения) должна повторять **OpenGothic**, а не быть его
самостоятельным переписыванием. Наш код остаётся на границе платформы и рендера: PICA200
(`platform/3ds`, `engine/gfx*`), стриминг из `data.pak`, бейкер, ввод/вывод 3DS, звук.

Второе требование такое же важное: **обновления OpenGothic должны переноситься быстро и
предсказуемо**. Поэтому исходники OpenGothic не правим в рабочей копии и не копируем
«навсегда» в `engine/`. Они лежат отдельным upstream-деревом, а весь наш слой лежит отдельно
от него.

## 2. Структура нового проекта

```
C:\gothic3ds-opengothic\
  core/ engine/ platform/ tools/ tests/   # наш рендер, платформа, бейкер, тесты (база из старого проекта)
  third_party/OpenGothic/                 # git submodule, READ-ONLY, ветка Try/OpenGothic master
  port/
    opengothic/                           # мост и адаптеры: наш рантайм <-> типы/вызовы OpenGothic
    overlay/                              # файлы, заменяющие файлы OpenGothic с тем же путём при сборке
    patches/                              # только неизбежные минимальные патчи к upstream
  scripts/opengothic_update.sh            # обновление submodule, проверка конфликтов overlay, сборка/тесты
```

`third_party/OpenGothic` — обычный git submodule. Его HEAD и есть закреплённая версия
upstream. Никаких локальных правок внутри submodule нет: `git status` внутри него всегда
чистый.

## 3. Как устроена совместимость с upstream

### 3.1. OpenGothic не меняем: адаптируем порт вокруг него

**Исходники, заголовки и логика OpenGothic остаются нетронутыми.** Нельзя подменять
`npc.h`, `world.h`, `gamescript.cpp`, `game.cpp` и другие файлы логики OpenGothic
«упрощёнными заголовками» или форками: именно это снова превратило бы порт в переписывание
и сломало бы совместимость с обновлениями. Наша задача — подстроить под OpenGothic наш
рендер, платформу, загрузку данных и engine-сервисы.

При сборке исходники OpenGothic копируются в out-of-tree каталог сборки; сам
`third_party/OpenGothic` не меняется. Всё, что не относится к логике OpenGothic
(совместимый слой Tempest/движка, рендер PICA200, ввод, звук, файлы, платформенные
обёртки), живёт в `port/opengothic/`. Каталоги `port/overlay/` и `port/patches/` — только
аварийный механизм для точек, которые физически нельзя обойти снаружи; для файлов игровой
логики OpenGothic они использоваться не должны. Любое пересечение с upstream показывает
`scripts/opengothic_update.sh`.

### 3.2. Границы адаптера

OpenGothic делится на слои:

| Слой OpenGothic | Что берём | Чем заменяем / как связываем |
|---|---|---|
| `common/game/*` (`GameScript`, `GameSession`, `FightAlgo`, `MoveAlgo`, `Inventory`, `DamageCalculator`, `QuestLog`, `Serialize`) | правила игры и скриптовый слой — целиком | наш `Game`/`Npc`/предметы как хранилище состояния через адаптеры; ZenKit `DaedalusVm` (или мост к нашему VM на первом этапе) |
| `common/world/*` (`World`, `Npc`, `Item`, `Interactive`, триггеры, WayNet) | поведение и структуры мира | загрузка геометрии/объектов из нашего `data.pak`; рендер через `port/opengothic` |
| `common/graphics/*` | не берём рендерер Tempest | наш рендерер PICA200; от OpenGothic остаётся только логика визуалов/анимаций, которую подключаем к нашим моделям |
| `common/physics/*` | не берём Bullet3 целиком | наш `collision.*`/`world.*` за тем же интерфейсом; тяжёлые запросы, которые уже есть у нас, сохраняем |
| `common/sound/*`, `common/dmusic/*`, `common/bink/*` | правила звука/музыки/видео | наш `sound.*`, `music.*`, `speech.*`, `video.*` |
| `common/ui/*` | логику диалогов/меню берём из `game` | наш `panel.*`, `inventory.*`, `menu.*`, нижний экран 3DS |
| `common/utils/*` | по возможности | заголовки-совместимости для файлов/строк/сериализации, где нужно |

Ключевой принцип: **сначала компилируем host-версию (`g3ds-host`) с логикой OpenGothic**, затем
переносим ту же логику на 3DS. Так баги логики ловятся тестами без консоли.

### 3.3. Ограничения 3DS, которые проверить в первую очередь

- Рантайм сейчас собирается с `-fno-exceptions -fno-rtti -fno-stl`. OpenGothic использует
  STL, исключения, `std::string_view`, `std::shared_ptr`, временами `throw`. Решение
  (разрешить C++20/STL/исключения только для модуля логики или адаптировать минимально)
  принимается на этапе M0 по факту сборки host и 3DS.
- Память/скорость: `std::string/std::vector` в горячих циклах NPC и скриптов на 3DS могут
  быть дорогими; узкие места закрываем нашими аллокаторами/аренами, не меняя алгоритмы OG.
- Загрузка мира: OpenGothic читает оригинальные VDF/Zen через ZenKit; наш порт читает
  `data.pak`. Это главный объём адаптера `world`.

## 4. План по этапам

Каждый этап заканчивается рабочим host-билдом и тестами, старую ветку не удаляем до
совпадения поведения.

- **M0. Каркас и сборка upstream рядом.** Submodule `third_party/OpenGothic`, скрипт
  обновления, overlay-механизм, CI-проверка. Цель: понять точный набор файлов, которые
  нужны для `common/game/*` + ZenKit `DaedalusVm`, и завести `port/opengothic` как
  отдельную CMake-цель.
- **M1. Скриптовый слой.** `GameScript` и все внешние функции (`bindExternal`) из
  OpenGothic; `DaedalusVm` ZenKit; `GameSession`-подобная оболочка. Проверка: тот же
  `GOTHIC.DAT`, те же значения переменных/диалогов/квестов, что и в OpenGothic.
- **M2. Мир и NPC.** `World`/`Npc`/`Item`/`Interactive`, WayNet, распорядки, восприятие.
  Переключение источника данных на `data.pak`; рендер через наш `World`.
- **M3. Игрок и интерфейс.** Управление, камера, инвентарь, торговля, диалоги, документы,
  сохранения/загрузка в формате сессий OpenGothic.
- **M4. Бой, магия, триггеры.** `FightAlgo`, `DamageCalculator`, `MoveAlgo`, заклинания,
  эффекты, Bink/Cutscene, глобальные триггеры.
- **M5. Удаление старой логики.** Когда новая логика проходит прохождение и тесты, старые
  `engine/game*.cpp`, `npc_ai.cpp`, `npc_fight.cpp` и т.п. уходят из сборки. До этого они
  остаются как эталон поведения.

## 5. Процесс обновления OpenGothic

```sh
# посмотреть, что вышло в upstream, и нет ли пересечений с нашим overlay
scripts/opengothic_update.sh --check

# подтянуть свежий master в submodule для проверки (рабочая копия переключится на новый commit)
scripts/opengothic_update.sh --accept

# проверить пересечения с overlay и запустить сборку/тесты (когда появится build hook)
scripts/opengothic_update.sh --build
```

Порядок при обновлении:

1. `--check` показывает диапазон `old..new`, список изменённых файлов и файлы из
   `port/overlay/`, которые upstream тоже менял (их надо перенести/убрать первыми).
2. `--accept` переключает submodule на новый commit; overlay-механизм сразу собирает новую
   версию без ручного merge.
3. Сборка host + тесты. Если всё зелёное — `git add third_party/OpenGothic port docs` и
   коммит «upstream: OpenGothic <short sha>».
4. Если upstream изменил API, который использует `port/opengothic/`, правится только наш
   адаптер, а не upstream-файлы.

Submodule закреплён на проверенном commit, поэтому у пользователей и в CI всегда
воспроизводимая версия. `--accept` нужен только для подготовки следующего обновления.

## 6. Сделано и ближайшие шаги

Сделано (M0/M1, начальная точка):

- `third_party/OpenGothic` поднят как submodule (`3b571ef`, read-only), вложенные
  зависимости (ZenKit, Tempest, Bullet3, dmusic, TinySoundFont, rapidjson) инициализированы
  без правок.
- CMake-цель `g3og` компилирует **все** исходники `third_party/OpenGothic/common/`
  (включая `graphics/shaders.cpp` и `renderer.cpp`) без изменений исходного кода; на
  границе движка подключаются `port/opengothic/compat/Tempest/Log` и
  `port/opengothic/compat/shader.h` (замена сгенерированной таблицы шейдеров; port-рендер
  не использует SPIR-V). Отдельной заглушки `Shaders` (`og_shaders_stub.cpp`) больше нет.
- Реальный `Renderer`/`WorldView`/`Encoder<CommandBuffer>` выполняется на Tempest-адаптере,
  а геометрия мира OpenGothic реально растеризуется через общий мост
  `g3::gfx::ogBegin`/`ogTriangle`/`ogEnd` (`engine/gfx.h`): на host это
  `platform/host/gfx_soft.cpp`, на консоли — `platform/3ds/gfx_c3d.cpp`.
  `g3ds-og-host -g <Gothic>` пишет `og_world.png` 400x240
  (`renderer=OpenGothic ... nonblack=95181 distinctColors=108`,
  `raster=soft clusters=19474/25916 draws=1531 instances=41843 tris=1395095
  rasterised=336351 pixelsWritten=148477`). CPU-адаптер эмулирует compute-проходы
  `copy/patch/cluster_patch/cluster_init/visibility_pass_hiz`, декодирует meshlets,
  instance-матрицы, скининг, DDS DXT1/3/5. На PICA-пути (`test_og_pica`, mock3ds)
  треугольники батчатся в `WorldVertex`, трансформируются существующим PICA-шейдером
  и рисуются через citro3d с отложенным освобождением mesh-буферов под overlapped
  цикл; RGBA8-текстуры раскладываются в PICA-tile. Полный OpenGothic-цикл
  встроен в `platform/3ds/main.cpp` и собирается корневым `Makefile` под devkitARM
  (см. ниже); проверка запуска на самой консоли ещё впереди.
- Библиотеки OpenGothic собраны из их же submodule-исходников без правок: ZenKit,
  Bullet3 (`BulletDynamics`/`BulletCollision`/`LinearMath`), `dmusic` и `miniz`;
  `g3og` линкует их. Остаток неразрешённых символов для полного host-бинаря — это
  граница Tempest (рендер/UI/звук/система), которую реализует наш порт.
- `test_og_script` (CTest `opengothic_script`) проходит на настоящем `GOTHIC.DAT`:
  18 проверок, 0 ошибок; проверяет `zenkit::DaedalusVm`, символы `SELF/OTHER/ITEM/
  VICTIM/HERO`, `SvmDefinitions` и `SpellDefinitions`.
- Добавлен `g3ds-og-host`: реальные `Gothic`/`Resources`/`GameSession`/`GameScript`/
  `World`/`Npc`/`Shaders`/`Renderer` из `g3og` слинкованы с портом границы Tempest
  (`src/tempest_headless.cpp` + `src/tempest_port_backend.cpp` + чистые исходники
  Tempest). На оригинальной установке Gothic запускается `GameSession`, отрабатывают
  startup-скрипты; проверено на `world.zen`: `world=world.zen npcs=1026 hero=yes`
  (exit 0), `Renderer` выдаёт кадр `400x240` (`nonblack=95181 distinctColors=108`,
  `raster=soft ... tris=1395095 rasterised=336351 pixelsWritten=148477`). Без данных
  Gothic тест печатает `SKIP` и завершается с кодом 0.
- `src/tempest_port_backend.cpp`: headless-заглушки Tempest заменены адаптером порта —
  CPU-`Device`/`Texture2d`/`Attachment`/`CommandBuffer`, реальный `Pixmap` (DDS-загрузка,
  PNG-запись), `Sound` (WAV 8/16 бит) + `SoundEffect` через `g3::AudioOut`; CPU-эмуляция
  compute-проходов OpenGothic и растеризация G-buffer-геометрии через `gfx_soft`
  (host) или `gfx_c3d` (3DS). В `test_og_backend` — 261 проверка, 0 ошибок; отдельный
  `test_og_pica` — 9 проверок реального PICA draw call через байткод шейдера mock3ds,
  0 ошибок.
- Общий цикл `PortEngine::OpenGothicRuntime` (`src/og_runtime.{h,cpp}`) объединяет
  `CommandLine`/`Resources`/`Shaders`/`Gothic`/`GameMusic`/`GameSession`/`Renderer`
  для host и консоли: `start` монтирует `data.pak` (или готовый VFS-корень, на 3DS —
  с временным деревом на SD), `tick` вызывает `Gothic::tick`/`updateAnimation` и
  обновляет камеру по вводу, `render` выполняет кадр через `gfx::frameBegin`/`og*`
  bridge. `g3ds-og-host` переведён на этот цикл; на `combined_synth_noscript.pak`
  проверен многошаговый прогон `--frames 3` (`world=world.zen npcs=1 hero=yes`,
  `renderer=OpenGothic ... nonblack=96000 distinctColors=26`). В
  `platform/3ds/main.cpp` добавлен вход `runOpenGothic3ds()` (под
  `G3DS_OPENGOTHIC_RUNTIME`): инициализация PICA/OpenDSP, `runtime.start` из
  `sdmc:/3ds/gothic3ds/data.pak`, цикл `aptMainLoop` с `hidCircleRead`/`hidCstickRead`
  -> `tick`/`render`. Корневой `Makefile` собирает `g3og` + `port/opengothic` по
  умолчанию (`OPENGOTHIC=1`; `OPENGOTHIC=0` оставляет старый вход): C++20,
  исключения/RTTI, out-of-tree копия `common` с port-совместимым
  `compat/upstream/utils/string_frm.h` (на 32-битном newlib `size_t` совпадает с
  `unsigned int`), `-D__INT32_TYPE__=int -D__UINT32_TYPE__=unsigned` для совместимости
  шаблонов ZenKit/OpenGothic с `int32_t`/`uint32_t` devkitARM, а также
  `compat/squish_export.h`, `pthread_setname_np`-заглушка и `-include stdexcept`.
  Проверено реальной сборкой devkitARM 16.1 (WSL): 417 объектных файлов OG,
  `built ... gothic3ds.3dsx` (4.4 МБ), в `gothic3ds.elf` есть
  `runOpenGothic3ds()`, `Gothic::Gothic`, `GameSession::GameSession`, `Renderer::Renderer`
  и `PortEngine::OpenGothicRuntime`. Перепейка текущим `g3ds-bake` (Gothic 1,
  `--no-video --no-voices --no-script-check`) дала `build-og/data_rebaked.pak`
  (9236 записей, 5 миров, 1387 моделей, 3717 клипов, 441 meta); в связке с
  `gothic_vfs.pak` (`combined_rebaked.pak` / `data.pak`) `g3ds-og-host --og-pak ... -w oldmine.zen`
  материализует `baked_textures=1193 baked_scripts=5 baked_models=3285 baked_worlds=5`
  и рисует `oldmine.zen` (`nonblack=95975 distinctColors=122`, `instances=1317` против
  820 у старого архива без анимаций).
- `g3ds-og-host --pak data.pak`: загрузка нашего `data.pak` через `g3::Pak`/`g3::App`,
  рендер кадра `gfx_soft` (400x240) и сохранение PNG через `Tempest::Pixmap`. Проверено:
  `data.pak=...synth.pak entries=416 script=yes ... frame=...png size=400x240
  nonblack=96000 distinctColors=16`, PNG 92953 байта.
- Мост `data.pak` -> OpenGothic `Resources`/`World`: `src/pak_vfs.cpp` материализует
  `vfs/`-записи G3PK в временное дерево, `tools/pak_pack.cpp` (`g3ds-og-pack`) умеет
  упаковать дерево в `data.pak`, а `g3ds-og-host --og-pak data.pak` запускает полный
  `Gothic`/`Resources`/`GameSession`/`World` с корнем из `data.pak`. Проверено на
  `build-og/gothic_vfs.pak` (17 записей `vfs/`, 252 МБ): `world=world.zen npcs=1026
  hero=yes`, кадр побитово совпадает с кадром из оригинальной установки
  (`D311FED2F2C7AB471BFFF4C775EBDECBB63B56FEED9812FBF595356871C4C0F3`).
  Трансляция baked-ассетов `data.pak` в штатные загрузчики OpenGothic:
  `materializeBakedTextures` декодирует `ASSET_TEXTURE` (G3TX ETC1) в DDS в
  `_work/Data/Textures/_compiled/<NAME>.DDS` и кладёт рядом канонические алиасы
  `V0/C0` (их ищет загрузчик материалов до подстановки варианта по облику), а для
  `HUM_TEETH*`/`HUM_MOUTH*` — `.TGA`-алиасы с точным именем `HUM_TEETH_V0.TGA`/
  `HUM_MOUTH_V0.TGA`; `bakedScriptToDat`/`materializeBakedScripts`
  конвертируют `ASSET_SCRIPT` (G3SC, с именами символов, которые текущий `g3ds-bake`
  кладёт в конец строкового пула) обратно в компилированный Daedalus `*.DAT` для
  `zenkit::DaedalusVm`; `materializeBakedModels` (`src/baked_model.cpp`) переводит
  статические `ASSET_MODEL` (`model/item.<visual>` с общим `G3MS` mesh) в
  `<VISUAL>.MRM` для `Resources::loadMesh`, а анимированные `ASSET_MODEL`/`ASSET_CLIP`
  — в `.MDH`/текстовый `.MDS`/`.MAN` (скелет, скрипт анимаций с флагами, переходами,
  боевыми/звуковыми/item-событиями и `.MAN` с корневой дорожкой и корневым движением из
  `CLIPF_MOVES`), `.MDM` (один soft-skin меш, две кости на вершину через `invBind`, палитра
  и материалы) и `.MMB` (головы в локальном пространстве `BIP01 HEAD`, у героя
  голова отделяется от тела). Имена выхода берутся из `meta/looknames`,
  `meta/heronames`, `meta/formnames` и `model/ovl.*`; старые архивы без этих
  побочных ассетов пропускают анимированную трансляцию и не портят оригинальные
  ассеты. Ограничения: слот item-события в G3AN не хранится и для OpenGothic
  приближён `ZS_RIGHTHAND`, а восстановление корневого движения считает
  горизонталь корня в кадре 0 нулевой (так работает текущий бейк). `materializeBakedWorlds`
  (`src/baked_world.cpp`) собирает `ASSET_WORLD` + `ASSET_CHUNK` + G3WN waynet и объекты
  мира (`items` -> `oCItem`, `mobs`/`mobinfo`/`chests` -> интерактивные VOB,
  `triggers` -> `VTriggerWorldStart`/`VTriggerScript`/`VTrigger`/`VTriggerList`/`VMover`/
  `VDoor`) в `_work/Data/Worlds/<NAME>.ZEN`. На реальном `gothic3ds-bake-outdata.pak`
  (`world/oldmine`: 59 чанков, 193365 треугольников, 98 текстур) в связке с базовым
  `vfs/` деревом запущен полный `GameSession`: `baked_textures=98 baked_models=376
  baked_worlds=1`, `world=oldmine.zen npcs=96 hero=yes`,
  `renderer=OpenGothic ... nonblack=95894 distinctColors=130`,
  `raster=soft clusters=612/5873 draws=136 instances=820 tris=35756`. Этот архив
  испечён до появления имён, поэтому из него по-прежнему материализуются только
  статические модели; для анимированных персонажей нужна перепейка текущим
  `g3ds-bake` (имена костей/клипов в `MODELF_NAMES`, `meta/looknames`/`heronames`/
  `formnames`). Свежая синтетическая выпечка `build-og/synth_new.pak` (герой
  16 костей/156 треугольников/91 клип, 3 скелета/113 анимаций, 6 тел, 4 головы,
  оверлей и форма) в связке с базовыми VDF (без минимальных синтетических скриптов,
  которые заменяют настоящий `GOTHIC.DAT`) даёт `baked_models=187`,
  `world=world.zen npcs=1 hero=yes`,
  `renderer=OpenGothic ... nonblack=96000 distinctColors=26`,
  `raster=soft clusters=12/4609 draws=6 instances=23 tris=564`.
- `test_og_backend` (CTest `opengothic_backend`): 261 проверка, 0 ошибок (включая
  синтетический OpenGothic material draw через `gfx_soft`, материализацию `vfs/` из
  G3PK, чтение файла/baked-текстуры через немодифицированный `Resources` OpenGothic,
  трансляцию `ASSET_SCRIPT` в DAT с запуском VM/external, `ASSET_MODEL` -> `.MRM` ->
  `Resources::loadMesh`, `ASSET_WORLD`/`ASSET_CHUNK`/waynet/items/mobs/chests/triggers
  в `.ZEN` с загрузкой через `zenkit::World`, а также синтетический анимированный
  архив: `.MDH`/`.MDS`/`.MAN`/`.MDM`/`.MMB`, общий skinned-меш, разделение героя на
  тело и голову, оверлей, форму, look/hero/form-имена и `V0/C0`/teeth-алиасы текстур
  с загрузкой через `zenkit::ModelHierarchy`/`ModelAnimation`/`ModelMesh`/`MorphMesh`
  и OpenGothic `Resources`/`Skeleton`/`Animation`/`Pose`/`ProtoMesh`).
- `test_og_pica` (CTest `opengothic_pica`): тот же Tempest-адаптер и material draw,
  слинкованный с `platform/3ds/gfx_c3d.cpp` + `tests/mock3ds`; проверяет PICA draw call,
  `WorldVertex`-упаковку, матрицу `mvp` с Y-flip, цвет/UV через байткод PICA-шейдера,
  tiling RGBA8-текстуры и правила памяти GPU: 9 проверок, 0 ошибок.
- `scripts/opengothic_build.sh` собирает `g3og` + `test_og_script` + `test_og_backend` +
  `test_og_pica` + `g3ds-og-host` + `g3ds-og-pack`, проверяет чистоту submodule и
  запускает smoke-тесты; обновление — `scripts/opengothic_update.sh --build`.

Следующие шаги:

1. Проверить `gothic3ds.3dsx` из `OPENGOTHIC=1` на реальной консоли/Azahar (в WSL
   сборка проходит, запуск на железе ещё не проверялся); расширить рендер OpenGothic
   (тени, прозрачность, вода, небо) и управление героем поверх `gfx_soft`/PICA.
2. Сравнить внешние функции OpenGothic с нашим `engine/game*.cpp` (уже есть ~200
   `bindExternal`) и составить таблицу «совпадает / расходится / отсутствует» как
   контроль для миграции.
3. Собрать финальный `data.pak` для консоли, включающий `vfs/`-дерево базовых VDF
   вместе с перепейканными baked-ассетами (`combined_rebaked.pak` уже проверен на
   host); добавить оставшиеся VOB (NPC-spawn идёт из скриптов OpenGothic).
4. После M1 — переносить NPC/диалоги/бой по одному модулю, сверяя поведение на
   `g3ds-host` и OpenGothic.

## 7. ??????? ????????? ?????????? ??????? ? ????????

- ?????? ????? OpenGothic ??????? ? `port/opengothic/src/og_presenter.{h,cpp}`:
  ?? ?????? CPU-?????? Tempest-???????? (????????, ???????, meshlets),
  ?????????? ???????????/????????????? ????? ? ?????, ?????? CPU-???????? ?
  ????????? ?? `WorldView::mainLight()/ambientLight()` ? ?????? ????? PICA-????
  ????? (`gfx::ogBegin/ogSetTexture/ogSetMaterial/ogMesh/ogEnd`). ?????????
  ?????? `Shaders` ???????? ?????? ??? ???????? ????; `Renderer` OpenGothic ??
  ????????? ? ?? ??????????.
- `platform/3ds/gfx_c3d.cpp` ????????? ????????? ????? ????? PICA-?????? ?
  ?????????????????? ???????? ????? ????? ??????? (??????? ??????????? ???
  overlapped-?????), ?????? ??????? ? ????? ????? (`ogMeshBegin/ogMeshCommit`)
  ? ??????? ????????? ? `WorldVertex`; ???????? OpenGothic ?????????????? ?
  ETC1/ETC1A4 ? ?????????? ?????.
- ??????????? ????????? ????? (`g3::Settings`, `settings.bin`) ??????????? ?
  OpenGothic-????????: ????????? ?????????/?????/??????? ?????????, ?????????
  ???????? ? NPC, FPS-???????, ????, ? ????? ?????????, ????????? ???????????
  gfx (???????????, ???????????, ??????? ?????, ??????). ???? ????? ? ????????
  ???????? `g3::Ui`/`g3::Menu` ?????? ????? (START ?????????/?????????, D-pad ?
  ???? ? ?????????, A ? ?????, B ? ?????, ?????/?????? ? ????????? ????????),
  ????????? ????? ??????? ? `settings.bin`.
- ? Tempest-???????? ?????????? ???????? `SoundProducer` ?
  `SoundDevice::load(unique_ptr<SoundProducer>&&)` (?????? `GameMusic` ???????
  ??????? ????????? ????? ???????? ?????????? ? ??? ????????? ? ????? heap ?
  ??????? `PC=0` ? `createVideoBuffer`), ? ?????? ? CPU-??????? ?? ????????
  ?????? ???????? `InstanceStorage` ???????????????.
- ????????? ?? Azahar (`oldmine.zen`): ?????????? ???????? ????, ?????? ~630
  ????????? / ~30 ???. ?????????????, >600 ?????? ??? ?????????? ? ????? heap,
  ???????? ???? ? ????????? ????????; ?? ?? ???????? `test_og_pica` (9/0),
  `test_og_backend` (220/0), `test_og_script` (18/0), ?????? `oldmine.zen` ?
  ???? (??????? `--settings`).

## 8. Legacy UI на 3DS (OpenGothic runtime)

- `port/opengothic/src/og_ui.{h,cpp}`: `PortEngine::PortUi` — мост между OpenGothic
  (`Gothic`/`World`/`Npc`/`Item`/`GameScript`/`QuestLog`) и готовыми Legacy-модулями
  `g3::InventoryPanel`, `g3::Canvas`, `g3::ItemPictures`, `g3::PanelSkin`, `g3::Ui`.
  Ассеты `pic/*`, `icon/<visual>`, `font/ui` читаются из `uiPakPath` (по умолчанию
  `data.pak`); при их отсутствии остаётся fallback на встроенные иконки, цвета и шрифт.
- Нижний экран: все страницы `InventoryPanel` — play (HP/мана, 10 быстрых слотов,
  кнопки инвентаря/дневника/персонажа), inventory, diary, character, chest (сундук,
  труп, торговля), lock (взлом), dialog (реплики), doc (страницы документов/карта).
  Команды `PanelInput`/`PanelCommand` обрабатываются в `PortUi::preTick`, вывод — в
  `PortUi::postTick`/`drawBottom` с dirty-контролем версии `view`.
- Верхний экран (`drawTop`): субтитры диалога, info-box выбранного предмета, страницы
  дневника и документов, карта с маркером героя, карточка главы, toast сообщения.
- Диалоги: собственный `PortUi::Impl::DialogPipe` (логика upstream `DialogMenu`:
  `dialogChoices`/`updateDialog`/`dialogExec`, выбор, пропуск, торговля по `isTrade`),
  плюс `applyDialogCamera` и режим `Camera::Dialog` в `OpenGothicRuntime::tick`.
- Контейнеры/трупы/торговля: `PANEL_CHEST_MOVE/ALL/CLOSE`; покупка/продажа проверяет
  цену, количество и кошельки героя и торговца; замки повторяют правила
  OpenGothic `processPickLock` (`pickLockCode`, ломание отмычек, `G_PickLock`).
- Ввод 3DS (`platform/3ds/main.cpp`): `hidTouchRead` для нижнего экрана, D-pad/C-stick
  для навигации, A/B/X/L/R, SELECT (инвентарь/назад), Y (отпускание — выбросить один,
  удержание — всю стопку). Пока UI открыт, ввод героя подавляется (`uiCapture`),
  A на контейнер/замок/труп маршрутизируется в `PortUi::wantsFocusAction/handleFocusAction`.
- `port/opengothic/src/og_instancestorage.cpp` — порт-копия upstream `graphics/instancestorage.cpp`:
  Tempest-адаптер порта исполняет compute-пассы синхронно, поэтому фоновый
  upload-поток и busy-wait `InstanceStorage::join()` заменены на прямую загрузку
  `patchGpu[fId].update(patchCpu)` на main-потоке до `cmd.dispatch(patch.comp.sprv)`.
  Оригинальный `graphics/instancestorage.cpp` исключён из сборки в `Makefile` и
  `port/opengothic/CMakeLists.txt`.
- Исправлена утечка в `Tempest::SoundEffect::operator=(SoundEffect&&)` (и повторное
  проигрывание): старый `Impl` теперь останавливает канал и освобождает linear-heap
  блок; без этого linear heap на 3DS исчерпывался за несколько секунд игры.
- Проверки: host `test_og_pica` 9/0, `test_og_script` 18/0, `test_og_backend` 220/0;
  host-стенд (`--ui-select/--ui-confirm/--ui-dialog/--ui-container/--ui-lockauto/
  --ui-trade-test/--ui-chest-roundtrip/--bottom`) проверяет все страницы, диалог,
  сундук (74→0→1), замок, покупку/продажу (5000→4999→5000) и рисует PNG;
  на Azahar `oldmine.zen` после синхронного `og_instancestorage.cpp` работает
  стабильно: кадры 120/240/360, `fms=17` (~60 fps), `tick=3-5 ms`, `render=12-14 ms`,
  linear heap без утечки, верхний и нижний экран видны на скриншоте.﻿
## 9. Запуск `world.zen` (Gothic 1) на 3DS

- `World` для 3DS вынесен в `port/opengothic/src/og_world.cpp`: последовательная
  загрузка без `std::async`, освобождение визуальных массивов до Bullet, ленивый
  прокси-`WorldView`, освобождение `way_net`/файлового буфера.
- Рельеф загружается в компактный `PortEngine::Terrain` (`og_terrain.{h,cpp}`):
  14-байтные вершины (uint16-позиции в локальной системе чанка, half-UV,
  int8-нормали), uint16-индексы, сортировка по материалу; рендер в
  `og_presenter.cpp` с frustum/дистанционным отсечением чанков.
- Bullet для 3DS использует `MAX_NUM_PARTS_IN_BITS=12` (квантованное BVH вместо
  16-частного лимита): экономия ~10 МБ на столкновениях ландшафта.
- Буферы моделей (vertex/index) выгружаются в последовательный SD-файл
  `.mesh.tmp` и читаются в scratch при первом декодировании Presenter'ом;
  текстуры ETC1 читаются с диска лениво, DDS декодируется напрямую в ETC1 без
  промежуточных копий `Pixmap`.
- Убраны постоянные резервы памяти: неиспользуемый `ddsBuf` (8 МБ), GPU-patch
  `InstanceStorage` (4 МБ); `InstanceStorage::dataCpu` читается Presenter'ом
  напрямую без дублирующего SSBO.
- Уменьшены объекты: `ObjVisual` хранит только указатель на активный тип,
  `Pose` использует динамические массивы и откладывает `base/prev` до анимации,
  `Animation` парсит только заголовки MAN и грузит сэмплы по первому запуску,
  `VisualObjects::Object` вынес `morphAnim[4]` из массива объектов.
- Проверено в Azahar:
  `start: GameSession ok world=world.zen npcs=1026 player=yes`,
  `run: frame 0 ... clusters=134/20755 culled=20413 tris=15157 batches=59`,
  кадры 0–3 стабильно рисуются (ландшафт, объекты, персонаж, Legacy UI на
  нижнем экране). Host-тесты: `test_og_pica` 9/0, `test_og_script` 18/0,
  `test_og_backend` 220/0; `g3ds-og-host -w world.zen` даёт
  `world=world.zen npcs=1026 hero=yes`.
- Следующие задачи: убрать текст `not implemented call` (`NPC_SETKNOWPLAYER`) с
  игрового экрана, проверить управление/взаимодействия/сохранение, затем
  перейти к Gothic 2 и Archolos.
