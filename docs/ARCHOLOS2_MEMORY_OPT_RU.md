# Archolos 2.0: оптимизация памяти Mainland на 3DS

Дата: 22.12.2026. Репозиторий: `C:\gothic3ds`.
Цель: убрать OOM на `ARCHOLOS_MAINLAND.ZEN` при `STARTUP_KM_PART_12` (1024 NPC), не ломая
G1/G2, Archolos 1.2.11, KmLib/Hardcore/callback/save-логику. Ничего не закоммичено;
`third_party/OpenGothic`, `tools/bake/*`, `platform/3ds/*`, `og_runtime.cpp`, `og_ui.cpp`
не изменялись.

## 1. Профиль до изменений

Лог: `C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\run_mainland_col\g3og_mainland_col.log`.
Байты из `mem`/`fbsite` переведены в десятичные МБ (1 МБ = 1 000 000 байт).

| Этап | 2.0 Mainland | 1.2.11 Mainland (backup log) |
|---|---:|---:|
| session begin | 11.99 МБ used | 11.27 МБ |
| createVm script loaded | **51.95 МБ** (+39.9) | 41.53 МБ (+30.2) |
| world zen loaded | 61.33 МБ | 50.18 МБ |
| world dynamic built | 65.25 МБ | 54.09 МБ |
| world before vobs | 65.07 МБ | 54.03 МБ |
| world vobs streamed | **88.37 МБ** (+23.3) | 71.01 МБ (+16.9) |
| world done | **92.91 МБ** | 74.70 МБ |
| startup_global | 95.56 МБ | 76.83 МБ |
| 1024 NPC | heap 99.80 МБ + linear fallback live 13.38 МБ (linear free 0.88 МБ) | 93.78 МБ (fallback 0) |
| после startup | — (OOM) | 94.67 МБ heap + 10.11 МБ fallback live при 1980 NPC (linear free 5.48 МБ) |

Крупнейшие fallback-сайты при 1024 NPC (`fbsite` + `arm-none-eabi-addr2line` по
`gothic3ds.elf`):

| PC | Источник | live при 1024 NPC |
|---|---|---:|
| `00518ea0` | `WorldObjects::addNpc` (`Npc`) | 1.65 МБ |
| `00297738` | `WorldCollisionCache::loadBlob` | 2.63 МБ |
| `00296630` + `00296314` | `WorldCollisionCache::ensureSubGrid` | 1.60 МБ |
| `004da748` | `Item::Item` (`make_shared<IItem>`, 604 B) | 1.03 МБ |
| `004f43b8` | `Npc::Npc` (`make_shared<INpc>`, 864 B) | 0.86 МБ |
| `00440b10` + `004481dc` + `00445354` | `Animation::AnimData`, `Sequence` | 2.12 МБ |
| `001eba78` + `001eb850` | `Skeleton` узлы/матрицы | 1.27 МБ |
| `0025e6a8` | `btAlignedAllocDefault` (тела NPC/триггеров) | 0.89 МБ |
| `0044403c` + `00444148` + `002da4f0` | `AnimData::loadRoot` (preload root motion) | 0.48 МБ |
| `004017f8` | `Inventory::addItem` | 0.38 МБ |

Декомпозиция роста `createVm` для 2.0 DAT (29.6 МБ, 239 342 символа):
- `_m_symbols`: 239 342 × 32 = 7.66 МБ (не менялось);
- имена: 239 342 объекта `std::string` (24 B) = 5.74 МБ + 124 299 длинных имён (>15)
  с отдельными heap-аллокациями (~5 МБ) ≈ **10.8-11.2 МБ**;
- строковые значения: 123 696 `std::string` (2.97 МБ) + 100 898 длинных значений
  с heap-аллокациями (~4.95 МБ) ≈ **7.9 МБ**;
- open-addressed `_m_nameTable`: 524 288 × 4 = **2.10 МБ**;
- код `_m_code`: 11.15 МБ (не менялся);
- int/float массивы: 33 231 отдельная аллокация ≈ 0.9 МБ (не менялось).

Рост мира 2.0 относительно 1.2.11 (+7.8 МБ без скрипта): больше VOB (45 корней,
`oCMob* = 4157`, `oCItem = 6226`, `zCCSCamera = 1506`, keyframes = 4718,
`zCVobSound* = 1047`), больше `ProtoMesh`/`Skeleton` метаданных (508 моделей,
63 MDS в мире) и больше VOB-объектов в потоке. В legacy-режиме (основной на 3DS)
рендерер рисует мир/персонажей/VOB из запечённого `legacy.pak`, но OpenGothic
всё ещё создавал для каждого `Interactive` полный `ObjVisual::Mdl`
(`MdlVisual` 428 B + `Pose` 184 B + heap), а для `MoveTrigger`/`WorldView`
загружал полный `ProtoMesh` и создавал `MeshObjects` (мёртвый груз для Legacy).

## 2. Что изменено

### 2.1. Скрипты/VM (`port/opengothic/3ds/zenkit/DaedalusScript.*`)

Файлы: `port/opengothic/3ds/zenkit/include/zenkit/DaedalusScript.hh`,
`port/opengothic/3ds/zenkit/DaedalusScript.cc`, плюс
`port/opengothic/3ds/game/gamescript.cpp` (только диагностический цикл `createVm`
под `#ifdef __3DS__`, чтобы он не материализовал имена).

- **Компактная арена имён + ленивая материализация.**
  `DaedalusSymbol::_m_name` стал 32-битным handle: ноль = пустое имя, бит 31 = тег
  материализованного `std::string*`, иначе — указатель в NUL-терминированную
  арену (`_m_arenaBlocks`, чанки по 64 КБ). `DaedalusSymbol::name()` по-прежнему
  возвращает `const std::string&`, но создаёт `std::string` только при первом
  обращении. Добавлен `name_view()` для внутренних поисков/диагностики без
  материализации. Арена освобождается в новом `~DaedalusScript()`.
- **Компактные строковые значения + copy-on-write материализация.**
  Не-членские `STRING`-символы загружаются в ту же арену как последовательность
  NUL-терминированных строк; `_m_value` хранит тег (бит 31) для материализованного
  `std::string[]`, иначе — указатель в арену. `get_string()`/`set_string()`/`grow()`
  материализуют массив при первом обращении/записи. `grow()` больше не использует
  глобальные `gGrownStringBlocks`, освобождает старый массив; деструктор скрипта
  освобождает все материализованные имена/массивы.
- **Индекс имён из штатной sort-таблицы DAT.**
  Вместо open-addressed `_m_nameTable` (2.1 МБ) хранится `std::vector<uint32_t>
  _m_nameOrder` (по индексам из DAT, 0.96 МБ). Поиск — бинарный, без создания
  временной `std::string` и без аллокаций, с case-fold сравнением прямо по арене
  (`compareNameFold`). При загрузке проверяется корректность/сортированность
  таблицы, при ошибке строится заново. `add_temporary_strings_symbol()` вставляет
  единственный генерируемый символ в отсортированный индекс.
- `find_locals_for_function` использует `name_view()` (без материализации).

Ожидаемая экономия на 2.0: имена ~6.6-7.0 МБ, строковые значения ~3.9 МБ,
индекс имён ~1.1 МБ — **итого ~11.6-12.0 МБ** (на 1.2.11 ~8.5-9 МБ).
Семантика `get_string/set_string/register_external/overrideFn/DirectMemory`
сохранена; формат `saveVar/loadVar` не менялся.

### 2.2. Legacy-визуалы VOB (`3ds/graphics/objvisual.*`, `3ds/resources.cpp`,
`3ds/graphics/mesh/protomesh.cpp`, `og_world.cpp`)

- **`ObjVisual::M_Legacy`.** В legacy-режиме для `MESH/MULTI_RESOLUTION_MESH` и
  `MODEL/MORPH_MESH` `Interactive` больше не создаёт `new Mdl` (PhysicMesh +
  MdlVisual с Pose) и не запускает анимации; хранится только указатель на
  метаданный `ProtoMesh` (`scheme`, `ZS_POS`-вложения, skeleton для дверей).
  `bone()` для `Interactive` заменён на `Interactive::legacyBone()` (rest-pose
  `skeleton->tr` с тем же вычитанием корневого сдвига, что делал `Pose`).
  Экономия: ~4157 интерактивных объектов × (~650-690 Б) ≈ **2.7-3.0 МБ**.
- **`Resources::loadMesh` в legacy возвращает метаданные.**
  Для `MDS/MDL/ASC` — `loadLegacyModel` (skeleton/attachments/scheme без
  геометрии), для остальных форматов — `loadLegacyMesh` с нулевым bbox
  (плейсхолдер). Это убирает полные `ProtoMesh` (вершины/индексы/материалы/
  `PackedMesh`) для `MoveTrigger` (1173 шт.) и прочих legacy-вызовов, а также
  `MeshObjects`/`VisualObjects`-объекты. Дополнительно `World::addView/
  addStaticView/addAtachView` в legacy сразу возвращают пустой `Mesh`. Оценка:
  **~3-6 МБ** (зависит от числа уникальных визуалов муверов).
- **Метаданные без дублирования.** `ProtoMesh::initLegacyMeta()` больше не
  копирует `nodes` (дублирование скелета ~84 Б/узел); MDS-метаданные ищут
  одноимённый `.MDH/.MDL` напрямую, без удержания `Animation` из MDS и без
  копии `Skeleton` (fallback на `loadSkeleton` сохранён). Оценка: **~0.8-1.5 МБ**
  в мире + меньше transient при загрузке.
- **Прунинг VOB в legacy (`3ds/world/objects/vob.cpp`).**
  Пропускаются leaf `zCVobLevelCompo` и дочерние `zCCamTrj_KeyFrame` (4718 шт.;
  `CsCamera` берёт траектории из данных zenkit, а не из дочерних Vob). Оценка:
  **~0.8-1.0 МБ**.
- **Вырожденные BBox триггеров/камер (`3ds/physics/dynamicworld.cpp`).**
  `DynamicWorld::bboxObj` не создаёт `btBoxShape`+`btRigidBody`, если bbox имеет
  нулевой объём/радиус (у большинства `CsCamera`/триггеров бокс пустой).
  Оценка: до **~0.6-0.8 МБ** (сколько камер имеют нулевой bbox — проверить по
  факту).

### 2.3. Коллизионные кэши (`src/og_collision.cpp`, `src/og_world.cpp`)

- `WorldCollisionCache` budget в `og_world.cpp`: `7 МБ -> 4 МБ` (ограничивает
  live blob-кэш; при нехватке linear по-прежнему срабатывает ранняя эвикция до
  3 МБ).
- `kColSubGridCap`: `6 МБ -> 3 МБ`; при достижении лимита вместо постоянного
  отключения ускорения (`subQueries = 0x80000000`) вытесняется LRU-subgrid по
  `subLastUse` (с пересчётом `gColSubGridBytes`/`gOgColSubBytes`). Это сохраняет
  ускорение горячих чанков и ограничивает память.
- Ожидаемая экономия на 2275 NPC: **~1-3 МБ** (на 1024 NPC почти не влияет, там
  занято ~4.2 МБ из 13 МБ; на пике 2275 старый бюджет мог дорасти до 7+6 МБ).

### 2.4. Мелкие trim-операции

- `WayMatrix::buildIndex` (3DS): `shrink_to_fit` для `wayPoints/freePoints/
  startPoints` до построения указателей и для `indexPoints/fpInd/fpIndex` после.
- `WorldSound::shrinkToFit()` для `worldEff/zones`; вызов из `og_world.cpp`
  после VOB-стриминга (вместе с `movers.shrink_to_fit()`).

## 3. Ожидаемый профиль после изменений

Консервативная оценка (без изменения логики игры и без отключения NPC):

| Статья | Экономия 2.0 |
|---|---:|
| DaedalusScript: имена + строковые значения + индекс | **11.6-12.0 МБ** |
| Legacy Interactive (`ObjVisual::M_Legacy`) | **2.7-3.0 МБ** |
| `Resources::loadMesh` legacy-метаданные (муверы и пр.) | **3-6 МБ** |
| Метаданные `ProtoMesh`/MDS без копий | **0.8-1.5 МБ** |
| Прунинг keyframes/LevelCompo | **0.8-1.0 МБ** |
| Вырожденные BBox тел | **0-0.8 МБ** |
| Коллизионные кэши (бюджет/LRU subgrid) | **1-3 МБ** |
| Мелкие shrink_to_fit | **0.2-0.3 МБ** |
| **Итого** | **~20-27 МБ** |

Ожидаемые ключевые строки в `g3og.log` (замеры нужны на Azahar):
- `mem createVm script loaded`: ~**39.7-40.5 МБ** (было 51.95 МБ);
- `mem world done`: ~**78-84 МБ** вместо 92.91 МБ (с учётом экономии мира
  6-11 МБ и скрипта ~12 МБ);
- при 1024 NPC: `used` заметно ниже 100 МБ, `fb` live единицы МБ (или 0),
  `lin` free > 5 МБ;
- прохождение `STARTUP_KM_PART_12` → 1536/2048/2275 NPC → `GameSession ok` →
  `runtime.start ok`.

После экономии ~20 МБ расчётный live при 2275 NPC ≈ 105-112 МБ (heap+fallback)
против ~105 МБ у успешной 1.2.11 при 1980 NPC; при экономии ближе к 27 МБ
остаётся ~5-9 МБ запаса в linear/heap. Если на Azahar всё же останется нехватка,
приоритетные следующие шаги (не делались, чтобы не рисковать):
1. ленивая загрузка `Animation` (MDS) для 192 скелетов NPC и/или отключение
   preload root motion (`manS=2658`, ~9 с старта, ~0.5-1 МБ);
2. ленивая инициализация `IItem` для 6226 мировых предметов (~4 МБ, но требует
   аккуратного lazy `handle()` / copy-on-write и проверки `WLD_REMOVEITEM`);
3. flatten статических `zCVobLevelCompo` (ещё ~0.5-1 МБ);
4. арена для int/float массивов символов (~0.7 МБ) и сжатие таблицы инстансов
   `StaticVobCollision`.

## 4. Риски и что проверить

- **Скрипты.** `name()`/`get_string()` теперь могут аллоцировать при первом
  обращении; это ожидаемо и покрывается mid/tiny/linear fallback. Проверить на
  Azahar: отсутствие `alloc: fail`, корректность `saveVar/loadVar`, KmLib/LeGo,
  `ARCHOLOS` callbacks, диалоги/журнал. При нехватке памяти в момент первой
  материализации большого числа строк можно вернуть раннюю материализацию
  строковых значений или ограничить её только `is_const()`.
- **Legacy-визуалы.** Для `Interactive` в legacy не создаётся OpenGothic
  `MdlVisual/Pose`, а `MoveTrigger` получает метаданный `ProtoMesh`; Legacy
  рисует их из `legacy.pak`, двери/муверы используют `legacyDoorMatrix`/
  `setDynamicVobTransform` и компактный VOB-collision. Проверить в игре: двери,
  рычаги, сундуки, кровати, лестницы, костры, движущиеся платформы/ворота,
  анимации взаимодействия NPC, сохранение/загрузка (в т.ч. сохранение дерева
  `mobsi` без leaf-LevelCompo/keyframes), а также Silvermine/Island и 1.2.11.
  Не-legacy режим (OpenGothic presenter) не затронут (`legacyWorldEnabled()`).
- **Коллизии.** Уменьшение бюджета blob-кэша и LRU-эвикция subgrid могут
  увеличить число чтений с SD в плотных зонах. Проверить `runtime.colstat`
  (`reads/evict/hit/miss`) и частоту кадров; при просадках поднять budget до
  5 МБ или `kColSubGridCap` до 4 МБ.
- **BBox.** Триггеры/камеры с нулевым bbox больше не попадают в `bboxList`;
  нулевой объём не может дать попадание луча, поведение эквивалентно.
- **Baker (не менялся; рекомендации на будущее):** дедупликация одинаковых
  строковых констант в DAT/скриптах (122 916 строковых символов в 2.0),
  сокращение числа уникальных MDS-анимаций/клипов для NPC, ETC1-текстуры уже
  применяются; можно отдельно проверить, не раздувают ли `.vbs` kind-кэш
  4 МБ на старте. Код `tools/bake/*` не трогался.

## 5. Проверки

Host-сборка в отдельном temp-каталоге
`C:\Users\vasya\AppData\Local\Temp\opencode\build-memopt-host`
(`-DG3DS_OG_HOST_OVERLAY=ON -DG3DS_WITH_ZENKIT=ON -DG3DS_OPENGOTHIC=ON
-DG3DS_BUILD_TESTS=ON -DFETCHCONTENT_SOURCE_DIR_ZENKIT=C:/gothic3ds/build-imp/_deps/zenkit-src`):

| Проверка | Результат |
|---|---|
| `test_og_script` new `arch_dat/GOTHIC.DAT` | exit 0, **811 checks, 0 failures** (столько же у эталонной сборки `build-hc-log-host` на этом же DAT; в `docs` ранее фигурировало 844 — другой снимок скриптов) |
| `test_og_script` old `arch_dat_old/GOTHIC.DAT` | exit 0, **423 checks, 0 failures** |
| `test_og_backend` | exit 0, **2940 checks, 0 failures** |
| `test_og_pica` | exit 0, **12 checks, 0 failures** |
| host smoke 2.0 `ARCHOLOS_SILVERMINE.ZEN` | exit 0, `npcs=63` |
| host smoke 2.0 `ARCHOLOS_MAINLAND.ZEN` | exit 0, `npcs=2275` |
| host smoke 1.2.11 (`old_vfsmat`) Mainland | exit 0, `npcs=1980` |
| standalone host-harness для `3ds/zenkit/DaedalusScript.cc` (new/old DAT) | new: 239 342 символа, sample mismatch 0; old: 206 712, mismatch 0; `set_string/get_string` работают; загрузка+деструктор без ошибок |
| 3DS syntax-only (`devkitARM arm-none-eabi-g++ -fsyntax-only -D__3DS__`, тот же набор флагов/инклудов, что и в Makefile) | exit 0 для всех изменённых 3DS-файлов (`DaedalusScript.cc`, `gamescript.cpp`, `objvisual.cpp`, `protomesh.cpp`, `interactive.cpp`, `vob.cpp`, `resources.cpp`, `dynamicworld.cpp`, `waymatrix.cpp`, `worldsound.cpp`, `og_collision.cpp`, `og_world.cpp`); 3DSX/ELF не пересобирались |

## 6. Изменённые файлы (наша часть)

- `port/opengothic/3ds/zenkit/include/zenkit/DaedalusScript.hh`
- `port/opengothic/3ds/zenkit/DaedalusScript.cc`
- `port/opengothic/3ds/game/gamescript.cpp` (только `name_view()` в диагностике `createVm` под `#ifdef __3DS__`)
- `port/opengothic/3ds/graphics/objvisual.h/.cpp`
- `port/opengothic/3ds/graphics/mesh/protomesh.cpp`
- `port/opengothic/3ds/resources.cpp`
- `port/opengothic/3ds/world/objects/interactive.h/.cpp`
- `port/opengothic/3ds/world/objects/vob.cpp`
- `port/opengothic/3ds/physics/dynamicworld.cpp`
- `port/opengothic/3ds/world/waymatrix.cpp`
- `port/opengothic/3ds/world/worldsound.h/.cpp`
- `port/opengothic/src/og_collision.cpp`
- `port/opengothic/src/og_world.cpp`
- `docs/ARCHOLOS2_MEMORY_OPT_RU.md` (этот отчёт)

Изменения других субагентов в `og_runtime.cpp`, `og_ui.cpp`, `platform/3ds/*` и
`third_party/*` не затрагивались и не откатывались.
