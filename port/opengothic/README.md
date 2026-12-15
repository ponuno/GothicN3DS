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
- `src/og_runtime.{h,cpp}` — общий цикл `OpenGothicRuntime` для host-харнесса и
  консольного входа: материалзация `data.pak` в VFS-корень (на 3DS с родителем
  `sdmc:/3ds/gothic3ds`), `CommandLine`/`Resources`/`Shaders`/`Gothic`/`GameMusic`/
  `GameSession`/`Renderer`, `tick(dt, input)` (`Gothic::tick`, `updateAnimation`,
  камера, `frameBegin`/`frameEnd` вокруг кадра) и `render(frameId)`. `g3ds-og-host`
  переведён на этот цикл; `--frames 3` на `combined_synth_noscript.pak` даёт
  `world=world.zen npcs=1 hero=yes`, `nonblack=96000 distinctColors=26`. В
  `platform/3ds/main.cpp` добавлен `runOpenGothic3ds()` под
  `G3DS_OPENGOTHIC_RUNTIME` (PICA + OpenDSP + `aptMainLoop`/ввод 3DS). Корневой
  `Makefile` собирает `g3og`/`port/opengothic` по умолчанию (`OPENGOTHIC=1`,
  `OPENGOTHIC=0` — старый вход): C++20, исключения/RTTI, out-of-tree копия
  `common` с port-совместимым `compat/upstream/utils/string_frm.h`,
  `INT32_FLAGS` (`int32_t`/`uint32_t` как `int`/`unsigned` на devkitARM),
  `compat/squish_export.h`, `compat/og_3ds_compat.h` и заглушка
  `pthread_setname_np`. Проверено в WSL devkitARM 16.1: `built ... gothic3ds.3dsx`
  (4.4 МБ, 417 OG-объектов), в `gothic3ds.elf` присутствуют `runOpenGothic3ds()`,
  `Gothic::Gothic`, `GameSession::GameSession`, `Renderer::Renderer`.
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
    _compiled/<NAME>.DDS` для `Resources::loadTexture`, плюс канонические алиасы
    `V0/C0` (до подстановки варианта по облику) и `.TGA`-алиасы для
    `HUM_TEETH*`/`HUM_MOUTH*` с точным `HUM_TEETH_V0.TGA`/`HUM_MOUTH_V0.TGA`;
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
    baked DDS-текстуры; анимированные `ASSET_MODEL`/`ASSET_CLIP` -> `.MDH`, текстовый
    `.MDS` (флаги, переходы, боевые/звуковые/item-события), `.MAN` (корневая дорожка
    первой, корневое движение из `CLIPF_MOVES`, кватернионы в конвенции ZenGin),
    `.MDM` (soft-skin меш с двумя костями на вершину и палитрой) и `.MMB` (головы в
    локальном пространстве `BIP01 HEAD`, у героя голова отделяется от тела). Имена
    выхода берутся из `meta/looknames`/`meta/heronames`/`meta/formnames` и
    `model/ovl.*`; старые архивы без этих побочных ассетов оставляют оригинальные
    ассеты нетронутыми. Слот item-события в G3AN не хранится и приближён
    `ZS_RIGHTHAND`; восстановление корневого движения считает горизонталь корня кадра
    0 нулевой;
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
    `raster=soft clusters=612/5873 draws=136 instances=820 tris=35756 ...`. Архив
    испечён до появления имён, поэтому из него материализуются только статические
    модели; для анимированных персонажей нужна перепейка текущим `g3ds-bake` (имена
    костей/клипов в `MODELF_NAMES`, `meta/looknames`/`heronames`/`formnames`).
    Свежая синтетическая выпечка `build-og/synth_new.pak` (герой 16 костей/156
    треугольников/91 клип, 3 скелета/113 анимаций, 6 тел, 4 головы, оверлей и форма)
    в связке с базовыми VDF даёт `baked_models=187`, `world=world.zen npcs=1 hero=yes`,
    `renderer=OpenGothic ... nonblack=96000 distinctColors=26`,
    `raster=soft clusters=12/4609 draws=6 instances=23 tris=564`.
    Перепейка настоящей Gothic 1 текущим `g3ds-bake` (`data_rebaked.pak`: 9236
    записей, 5 миров, 1387 моделей, 3717 клипов, 441 meta) в связке с `gothic_vfs.pak`
    (`combined_rebaked.pak` / `data.pak`) на `oldmine.zen` даёт `baked_models=3285
    baked_scripts=5 baked_worlds=5`, `nonblack=95975 distinctColors=122`,
    `instances=1317` (вместо 820 у архива без имён анимаций).

- `g3ds-og-host --pak data.pak [--world N] [--frames N] [--out frame.png]` по-прежнему
  грузит наш `data.pak` через `g3::Pak`/`g3::App` и рендерит синтетический мир нашим
  `gfx_soft` (400x240).
- `test_og_pica` (CTest `opengothic_pica`): тот же Tempest-адаптер и OpenGothic-style
  material draw, но слинкованный с `platform/3ds/gfx_c3d.cpp` и `tests/mock3ds` вместо
  `gfx_soft`. Проверяет реальный PICA draw call, упаковку `WorldVertex`, матрицу
  `mvp`/Y-flip, цвета/UV через байткод PICA-шейдера (`mock3ds::shadeVertex`), tiling
  RGBA8-текстуры и правила памяти GPU: 9 проверок, 0 ошибок.
- `test_og_backend` (CTest `opengothic_backend`): 261 проверка, 0 ошибок, включая
  синтетический OpenGothic material draw (named shaders + storage buffers -> visibility
  payload -> `gfx_soft` треугольник -> tonemap result), материализацию `vfs/` из G3PK,
  чтение файла через немодифицированный `Resources` OpenGothic, трансляцию
  `ASSET_TEXTURE` -> DDS -> `Resources::loadTexture` (включая `V0/C0` и teeth-алиасы),
  `ASSET_SCRIPT` -> DAT -> `g3::og::Script` (с вызовом функций и external),
  `ASSET_MODEL` -> `.MRM` -> `zenkit::MultiResolutionMesh`/`Resources::loadMesh`,
  `ASSET_WORLD`/`ASSET_CHUNK`/waynet/items/mobs/chests/triggers -> `.ZEN` ->
  `zenkit::World` (предметы, кровати-«двери», сундуки с ключом/содержимым,
  script/mover/door триггеры), а также синтетический анимированный архив:
  `.MDH`/`.MDS`/`.MAN`/`.MDM`/`.MMB`, общий skinned-меш, разделение героя на тело и
  голову, оверлей, форму, sidecar-имена и загрузку через `zenkit::ModelHierarchy`/
  `ModelAnimation`/`ModelMesh`/`MorphMesh` и OpenGothic `Resources`/`Skeleton`/
  `Animation`/`Pose`/`ProtoMesh`.

Дальше (M1+): проверить сборку `gothic3ds.3dsx` на реальной консоли/Azahar,
добавить тени/прозрачность/освещение OpenGothic и управление героем в адаптер, собрать
финальный `data.pak` с `vfs/`-деревом базовых VDF вместе с перепейканными ассетами и
перейти к сверке логики NPC/диалогов/боя.
