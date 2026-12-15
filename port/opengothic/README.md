# port/opengothic

Мост между нашей платформой/рендером и исходниками OpenGothic.

Здесь живут только наши файлы:
- адаптеры (`Tempest`-совместимые заголовки, обёртки над нашим `World`, `Npc`, `Model`, `Audio`, `Video`);
- реализация загрузки данных из `data.pak` для объектов OpenGothic;
- собственные заголовки/хуки, подключаемые к out-of-tree копии upstream при сборке.

Не кладите сюда копии файлов OpenGothic: для замены файла upstream используйте
`port/overlay/`, для точечного изменения — `port/patches/`.

Цель — собирать логику OpenGothic (начиная с `common/game/*` и `DaedalusVm`) без правок
`third_party/OpenGothic`, сначала на host, потом на 3DS.

## Текущее состояние (M0/M1)

- Все `.cpp` из `third_party/OpenGothic/common/` (game, world, graphics, physics, sound,
  ui, utils, dmusic, bink, gothic, resources и т.д.) компилируются в статическую
  библиотеку `g3og` **без изменений исходников**; в out-of-tree копии к ним применяется
  только наш `Tempest/Log` shim (граница движка).
- `common/graphics/shaders.cpp` компилируется **без изменений** в составе `g3og`
  (заглушка `og_shaders_stub.cpp` удалена); `compat/shader.h` передаёт имена шейдеров
  через `Tempest::Shader`, чтобы адаптер мог сопоставить pipeline с проходом OpenGothic.
- `test_og_script` грузит настоящий `GOTHIC.DAT` через OpenGothic-совместимый
  `zenkit::DaedalusVm` и проверяет символы, `SvmDefinitions`, `SpellDefinitions` и
  загрузку через оба входа (`loadMemory`/`loadFile`). Результат: 18 проверок, 0 ошибок.

- `g3ds-og-host` — headless host-рантайм: реальные `Gothic`/`Resources`/`GameSession`/
  `GameScript`/`World`/`Npc`/`Shaders`/`Renderer` из `g3og` слинкованы с нашим адаптером
  границы Tempest (`src/tempest_headless.cpp` + `src/tempest_port_backend.cpp` +
  настоящие чистые файлы Tempest: math, IO, handles, Encoder). Запуск на оригинальных
  данных Gothic выполняет `GameSession` и startup-скрипты: на `world.zen` создаётся
  1026 NPC и герой (`world=world.zen npcs=1026 hero=yes`).
- `src/tempest_port_backend.cpp` исполняет draw-поток OpenGothic на CPU-адаптере:
  - CPU-аналоги compute-проходов `copy.comp`, `patch.comp`, `cluster_patch.comp`,
    `cluster_init.comp` и `visibility_pass_hiz.comp` (frustum-culling кластеров,
    заполнение payload и indirect-команд);
  - G-buffer pipeline `main_*_g_*` декодирует OpenGothic meshlets (8-битные индексы,
    VBO `Vertex`/`VertexA`, instance-матрицы, скиннинг по костям из instance SSBO,
    bucket-текстуры, DDS DXT1/3/5) и передаёт мировые треугольники в общий мост
    `g3::gfx::ogBegin`/`ogSetTexture`/`ogTriangle`/`ogEnd` из `engine/gfx.h`.
    На host мост реализован в `platform/host/gfx_soft.cpp` (клиппинг, sub-pixel fill,
    depth-test, alpha-test, выборка текстур), на консоли — в `platform/3ds/gfx_c3d.cpp`
    (батчи в `WorldVertex`, существующий PICA-шейдер мира, RGBA8-текстуры в PICA-tile
    раскладке, отложенное освобождение буферов под overlapped GPU-цикл);
  - на host финальный `tonemapping`-проход копирует кадр `gfx_soft` в result-аттачмент;
    на PICA `ogFramebuffer()` возвращает null и кадр идёт сразу в framebuffer консоли.
  Проверено: `renderer=OpenGothic ... size=400x240 nonblack=95181 distinctColors=108`,
  `raster=soft clusters=19474/25916 draws=1531 instances=41843 tris=1395095 ...
  rasterised=336351 pixelsWritten=148477 fullscreen=1`; PNG `build-og/og_world.png`
  содержит настоящий кадр мира (герой, NPC, рельеф, скалы, лес, небо).
- `src/pak_vfs.cpp` + `src/baked_world.cpp` + `tools/pak_pack.cpp` (`g3ds-og-pack`):
  мост `data.pak` -> OpenGothic `Resources`/`World`. Записи `vfs/...` из G3PK
  материализуются во временное дерево, которое монтируется штатным `zenkit::Vfs`
  OpenGothic. `g3ds-og-host --og-pak data.pak` запускает полный
  `Gothic`/`Resources`/`GameSession`/`World` с корнем из `data.pak`. Проверено на
  `build-og/gothic_vfs.pak` (17 записей `vfs/`, 252 МБ): `data.pak=... vfs_entries=17 ...
  world=world.zen npcs=1026 hero=yes`, кадр побитово совпадает с кадром с оригинальной
  установки (`D311FED2...C0F3`).
- Трансляция baked-ассетов `data.pak` в штатные загрузчики OpenGothic:
  - `materializeBakedTextures` — `ASSET_TEXTURE` (G3TX ETC1) -> `_work/Data/Textures/
    _compiled/<NAME>.DDS` для `Resources::loadTexture`;
  - `bakedScriptToDat` / `materializeBakedScripts` — `ASSET_SCRIPT` (G3SC) обратно в
    компилированный Daedalus `*.DAT` для `zenkit::DaedalusVm`. Бейкер теперь кладёт
    имена символов в конец строкового пула G3SC (`ScriptHeader::reserved[0..1]`);
    старый рантайм эти байты игнорирует, а конвертер восстанавливает таблицу символов,
    значения, строки, external-функции и байткод (проверено запуском `TESTCALL`/`EXTCALL`
    в `g3::og::Script` на сконвертированном `GOTHIC.DAT`);
  - `materializeBakedModels` (`src/baked_model.cpp`) — статические `ASSET_MODEL`
    (`model/item.<visual>`, общий `G3MS`-mesh) -> `<VISUAL>.MRM` в
    `_work/Data/Meshes/_compiled/`, который OpenGothic читает для предметов и
    движущихся объектов (`<visual>.3DS` -> `.MRM`); материалы ссылаются на
    baked DDS-текстуры;
  - `materializeBakedWorlds` — `ASSET_WORLD` + `ASSET_CHUNK` + G3WN waynet ->
    `_work/Data/Worlds/<NAME>.ZEN` (ZenKit `World`: mesh/vertex features/normals,
    материалы с DDS-именами, BSP-лист, waypoints/edges/free points). Туда же
    транслируются объекты мира: `items` -> `oCItem`, `mobs`/`mobinfo`/`chests` ->
    интерактивные VOB (`VBed`/`VFire`/`VSwitch`/`VWheel`/`VContainer`/`VDoor`/
    `VInteractiveObject`, имена/владельцы/содержимое), `triggers` ->
    `VTriggerWorldStart`/`VTriggerScript`/`VTrigger`/`VTriggerList`/`VMover`/`VDoor`
    (ключи, флаги, визуал). Имена script-хэшей (`items`, ключи сундуков, vobName)
    берутся из таблицы имён G3SC `script/gothic` (нужна перебейка текущим `g3ds-bake`).
    На реальном `gothic3ds-bake-outdata.pak` (`world/oldmine`, 59 чанков, 193365
    треугольников, 98 текстур) в связке с базовым `vfs/` деревом получено:
    `baked_textures=98 baked_models=376 baked_worlds=1`, `world=oldmine.zen npcs=96
    hero=yes`, `renderer=OpenGothic ... nonblack=95894 distinctColors=130`,
    `raster=soft clusters=612/5873 draws=136 instances=820 tris=35756 ...`. Пока не
    транслируются `ASSET_CLIP`/анимированные модели персонажей (look-таблица и имена
    костей) и часть VOB (NPC-spawn идёт из скриптов OpenGothic).

- `g3ds-og-host --pak data.pak [--world N] [--frames N] [--out frame.png]` по-прежнему
  грузит наш `data.pak` через `g3::Pak`/`g3::App` и рендерит синтетический мир нашим
  `gfx_soft` (400x240).
- `test_og_pica` (CTest `opengothic_pica`): тот же Tempest-адаптер и OpenGothic-style
  material draw, но слинкованный с `platform/3ds/gfx_c3d.cpp` и `tests/mock3ds` вместо
  `gfx_soft`. Проверяет реальный PICA draw call, упаковку `WorldVertex`, матрицу
  `mvp`/Y-flip, цвета/UV через байткод PICA-шейдера (`mock3ds::shadeVertex`), tiling
  RGBA8-текстуры и правила памяти GPU: 9 проверок, 0 ошибок.
- `test_og_backend` (CTest `opengothic_backend`): 151 проверка, 0 ошибок, включая
  синтетический OpenGothic material draw (named shaders + storage buffers -> visibility
  payload -> `gfx_soft` треугольник -> tonemap result), материализацию `vfs/` из G3PK,
  чтение файла через немодифицированный `Resources` OpenGothic, трансляцию
  `ASSET_TEXTURE` -> DDS -> `Resources::loadTexture`, `ASSET_SCRIPT` -> DAT ->
  `g3::og::Script` (с вызовом функций и external), `ASSET_MODEL` -> `.MRM` ->
  `zenkit::MultiResolutionMesh`/`Resources::loadMesh`, а также
  `ASSET_WORLD`/`ASSET_CHUNK`/waynet/items/mobs/chests/triggers -> `.ZEN` ->
  `zenkit::World` (проверяются предметы, кровати-«двери», сундуки с ключом/содержимым,
  script/mover/door триггеры).

Дальше (M1+): встроить OpenGothic-цикл в `platform/3ds/main.cpp` (сборка `g3og` под
devkitARM ещё впереди), добавить тени/прозрачность/освещение OpenGothic в адаптер, затем
перевести оставшиеся baked-ассеты `data.pak` (`ASSET_CLIP`/анимированные модели
персонажей и их look-таблицу) на загрузчики OpenGothic и перейти к сверке логики
NPC/диалогов/боя. Для `ASSET_SCRIPT` и имён объектов мира нужен `data.pak`, перебейканный
текущим `g3ds-bake` (с именами символов в G3SC).
