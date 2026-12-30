# Archolos 2.0 / 3DS: исправление зависания render thread (Azahar, Island 2.0)

Дата: 22.12.2026. Репозиторий: `C:\gothic3ds`.

Итог коротко:

- **Зависание Island 2.0 после первого кадра устранено.** Причина — handshake
  главного потока и render thread через `std::mutex` +
  `std::condition_variable` (libstdc++ → libctru `CondVar`/`svcArbitrateAddress`)
  в связке с core 2 в Azahar LLE. Handshake заменён на `LightLock` + volatile
  флаги + polling с `svcSleepThread` и таймаутами; заодно сериализованы
  `GSPGPU_FlushDataCache` из `showPanel` и render thread и остановлен render
  thread на время `trimMemory()`.
- **Параллельный режим (core 2) стабильно работает в Azahar:** Island 2.0
  дошёл до `run: frame 120` за ~114 с (из них ~95–100 с — холодный старт
  рантайма, ~4.5 с `osGetTime()` на 120 кадров), внутренний FPS у frame 120:
  `26.69` / `26.70`. В трассе `gfx:` все `frameBeginSynced`/`C3D_FrameBegin`/
  `C3D_FrameEnd` на core 2 проходят, `sync=0` (Citro3D/GSP на core 2 в Azahar
  LLE работоспособны).
- **Синхронный fallback проверен:** с `debug.txt=renderlog syncrender` Island
  2.0 также дошёл до `run: frame 120` (126.6 с, внутренний FPS `25.82`).
- **Режим по умолчанию — параллельный** (`kOgDefaultParallelRender = true`),
  с автоматическим fallback на синхронный при неудачном core probe/старте
  потока; принудительный синхронный режим включается словом `syncrender` в
  `debug.txt`, файлом `render_sync.flag` или env `G3DS_OG_SYNC_RENDER=1`.
- **Сборка 3DS:** `make -j8 OPENGOTHIC=1` (EXITCODE=0), финальный
  `gothic3ds.3dsx` 6 424 628 Б, SHA-256
  `CCDC4C3AC6AE41DEE4BCA00A8075701C4DCE0FCC56CB5CE03A816627B63EFA7C`
  (22.12.2026 00:40:42). Финальный бинарник проверен в Azahar: `frame 120`.
- **Host-сборка и тесты:** `g3ds-og-host`, `test_og_script`, `test_og_backend`,
  `test_frames`, `test_og_pica` пересобраны/проверены; все тесты 0 failures.
- **SD восстановлена** из свежего бэкапа `azahar20\backup_sd_20261222_002402`,
  2594 файла совпали по размеру/mtime/SHA-256, старый кэш 1.2.11 не изменён.
  Логи и скриншоты 2.0 оставлены в `azahar20\run_island_fix\`.

---

## 1. Причина и подтверждение

### 1.1. Что было

В исходном `og_runtime.cpp` обмен главного потока и render thread (`core=2`)
работал так:

- `renderAsync()` на main под `std::mutex renderMutex` ждал
  `renderCv.wait(lk, renderDone >= N || renderFailed)`, затем под тем же mutex
  выставлял `renderPendingIdx/Seq/FrameId`, `renderReady=true`,
  `renderSeq=N+1`, `renderCv.notify_all()`;
- `renderThreadMain()` на core 2 ждал `renderCv.wait(lk, renderQuit ||
  renderReady)`, затем рендерил кадр и под mutex выставлял
  `renderDone=seq+1`, `renderCv.notify_all()`.

В диагностическом отчёте `docs/ARCHOLOS2_RENDER_THREAD_FREEZE_RU.md` было
зафиксировано: первый кадр Island 2.0 рисуется, затем картинка замирает,
в `g3og.log` после `render: parallel render thread started core=2` ничего
нет, процесс жив и грузит ~1 ядро CPU. Там же отмечено, что
`std::mutex`/`std::condition_variable` на devkitARM действительно сводятся к
libctru `LightLock`/`CondVar` (`__syscall_lock_*`/`__syscall_cond_wait`), но
именно эта связка ранее в OpenGothic-рантайме на core 2 в бою не проверялась.

### 1.2. Что показал фикс

После замены handshake на `LightLock` + volatile флаги + polling
(`svcSleepThread(100000)` = 0.1 мс) в Azahar:

- render thread на core 2 проходит кадры 0…120+ без единого таймаута;
- в трассе `gfx:` (флаг `renderlog`) на core 2 видны успешные
  `frameBeginSynced` (с `sync=0`, т.е. без `C3D_FrameSync`), `C3D_FrameBegin ok`
  и `C3D_FrameEnd done` на каждом кадре, например:
  `[44623] gfx: frameBeginSynced blank=2667 prev=0 sync=0`,
  `[44623] gfx: C3D_FrameBegin ok blank=2667`,
  `[44624] gfx: frameEnd C3D_FrameEnd done next=1`;
- `main: wait start ...` → `main: wait done ... waited_ms=...` обычно занимает
  0–3 мс, `render: frame N end ok=1 done=N+1` идёт непрерывно;
- синхронный режим (`syncrender`) с тем же рендерером/контентом тоже проходит
  `frame 120`, т.е. проблема была не в контенте Island 2.0 и не в 2.0-скриптах.

Отдельный повтор старого `std::mutex`/`condition_variable`-кода с трассировкой
в этом проходе не делался (бинарник прошлой 2.0-сборки не сохранялся), поэтому
формулировка причины: **зависание устраняется заменой handshake; Citro3D/GSP
на core 2 в Azahar LLE сами по себе рабочие**. Поведение старого кода
(остановка строго после первого кадра, без выхода из ожидания) полностью
согласуется с потерей/зависанием пробуждения в `CondVar`-пути на core 2;
новый polling-протокол от `CondVar` не зависит.

Дополнительно закрыты сопутствующие гонки, которые могли проявиться позже:

- `showPanel()` на main вызывает `GSPGPU_FlushDataCache` параллельно с
  GSP-вызовами render thread — теперь все `GSPGPU_FlushDataCache` в
  `gfx_c3d.cpp` и вызов из `showPanel` идут через общий `LightLock gGspLock`
  (`g3::gfx::gspFlushDataCache`);
- `trimMemory()` на main освобождал `presenter`/physics/`releaseDestroyed()`
  без остановки render thread — теперь он сначала останавливает render thread
  (`stopRenderThread()`), затем освобождает ресурсы; следующий кадр снова
  поднимает поток;
- `stopRenderThread()` теперь имеет таймаут 3 с на `threadJoin`, пишет
  диагностику при таймауте и не освобождает handle/состояние, если поток не
  завершился; вызывающие (`saveSlot`, `loadSlot`, `openLegacyForWorld`, `tick`,
  `render`, `resetObjects`, `start`, `trimMemory`) проверяют результат;
- `renderAsync()` имеет таймаут ожидания кадра (15 с для первого, 8 с для
  последующих) и при таймауте пишет `render: parallel wait TIMEOUT ... stage=...`
  с немедленным сбросом в лог, после чего отключает параллельный режим.

---

## 2. Изменения по файлам

Изменялись только разрешённые файлы; `third_party/OpenGothic`,
`tools/bake/*`, `windows/*`, `engine/*`, `scripts/*`, `docs/*` (кроме этого
нового отчёта), `port/opengothic/3ds/zenkit/*`, `3ds/world/*`, `3ds/game/*`,
`3ds/resources.*`, `og_world.cpp`, `og_legacy.cpp`, `og_collision.cpp`,
`og_archolos.*`, `og_ui.cpp` не затрагивались. Коммитов нет.

### 2.1. `port/opengothic/src/og_runtime.cpp`

1. **Диагностические флаги и трассировка**
   - `ogDiagInitFlags()` читает (один раз, при старте/первом рендере):
     - `debug.txt` слова: `renderlog`/`rendertrace`, `syncrender`,
       `renderparallel`;
     - файлы-маркеры: `sdmc:/3ds/gothic3ds/render_log.flag`,
       `render_sync.flag`, `render_parallel.flag`;
     - env (host/отладка): `G3DS_OG_RENDER_LOG=1`,
       `G3DS_OG_SYNC_RENDER=1`, `G3DS_OG_PARALLEL_RENDER=1`.
   - `ogTrace()` пишет строку в `g3og.log` и сразу `fflush` (только когда
     включён `renderlog`), с префиксами `main:`, `render:`, `rtrace:`.
   - `ogLog3ds()` теперь дополнительно сбрасывает:
     - `run: frame ` для первых 8 кадров, кадра 120 и каждого 480-го;
     - `run.perf`/`run.perf2`;
     - `legacy frame ` и `legacy update ` (они и так пишутся только на первых
       кадрах);
     - при включённом `renderlog` — все строки (`gfx:`, `rtrace:`, `main:` и т.п.).
   - Трассы расставлены по этапам: `main: tick enter/done`, `bottom enter/ret`,
     `renderAsync frameId/N/idx`, `buildSnapshot ... capture_done`,
     `wait start/done`, `submitted`; в render thread — `thread enter`,
     `frame N begin/end`, `quit`; в `renderFrameNow` — `apiLock`,
     `resetRecycled`, `frameBegin`, `update`, `drawSky`, `drawOpaque`,
     `drawCharacters`, `drawObjects`, `drawShowcase`, `drawBlended`, `uiReplay`,
     `frameEnd`, `stats`, `frameDone` (поле `renderStage`, счётчик
     `renderBeat`).
   - `render:` диагностика таймаутов идёт через `ogDiag`/`ogLog3ds` и
     сбрасывается всегда (даже без `renderlog`).
   - Отдельный watchdog-поток не добавлялся: роль лёгкого hang-лога выполняют
     таймауты ожидания кадра/остановки с `stage`/`beat` и принудительным
     `fflush`; в штатном режиме per-frame I/O на SD не пишется (только первые
     кадры/вехи/perf-окно раз в 300 кадров).

2. **Новый handshake render thread**
   - Удалены `std::mutex renderMutex` и `std::condition_variable renderCv`.
   - Введены `LightLock renderLock` и volatile поля `renderReady`,
     `renderQuit`, `renderFailed`, `renderThreadRunning/Disabled/Hung`,
     `renderPendingIdx/Seq/FrameId`, `renderSeq`, `renderDone`,
     `renderLastFrameMs`, `renderStage`, `renderBeat`.
   - `renderThreadMain()`: polling `renderReady` под `LightLock`, сон
     `svcSleepThread(100000)` (0.1 мс), рендер кадра, запись
     `renderDone=seq+1` под `LightLock`. Двойная буферизация
     `renderFrames[2]`/`renderUi[2]` и правило «main пишет в буфер idx только
     после завершения кадра с тем же idx» сохранены.
   - `renderAsync()`:
     - при отключённом/неудачном probe или `syncrender` — синхронный путь в
       `renderFrames[0]`/`renderUi[0]` (как раньше);
     - в параллельном режиме main пишет снимок в `idx=N&1`, ждёт
       `renderDone>=N` polling-циклом с таймаутом (15 с первый кадр, 8 с
       последующие) и логом heartbeat раз в 1 с при `renderlog`, затем
       выставляет `renderReady/pending/seq=N+1`;
     - если `startRenderThread()` не удался — синхронный fallback.
   - `buildSnapshot()` читает `renderLastFrameMs` под `LightLock`.
   - `startRenderThread()` учитывает результат `probeParallelCores()`
     (`parallelProbeOk`, сохраняется в `start()`): при `parallel=0` поток не
     создаётся, сразу синхронный режим. Логика core 2 → core 1 → sync
     сохранена.
   - `stopRenderThread()`: `renderQuit=true` под `LightLock`, `threadJoin` с
     таймаутом 3 с, `threadFree` только после успешного join, полный сброс
     состояния; при таймауте — `render: stop TIMEOUT stage=... beat=... ...`
     и `renderThreadHung/Disabled=true` без освобождения handle.
   - `stopRenderThread()` возвращает `bool`; `saveSlot`/`loadSlot`/
     `openLegacyForWorld`/`tick` (Finalize/FailedLoad/FailedSave)/`render`
     (не-Legacy ветка)/`resetObjects`/`start`/`trimMemory` обрабатывают
     `false` без разрушения состояния, которое ещё использует поток.
   - `trimMemory()` в начале вызывает `stopRenderThread()` (перед
     `presenter.reset()`, `releasePhysicsCaches()`, `releaseDestroyed()`);
     после этого render thread перезапустится на следующем кадре.
   - `applySettings()` не менялся: он только `sanitize()`/`setLanguage()` и не
     трогает `g3::gfx`/`LegacyScene`, поэтому безопасен при активном render
     thread; настройки попадают в снимок через `buildSnapshot()`.
   - `saveSlot`/`loadSlot`/меню/титры/UI/`KmLib`/`Hardcore` не
     переписывались; сохранён существующий порядок остановки потока и
     освобождения ресурсов.

### 2.2. `platform/3ds/gfx_c3d.cpp` / `gfx_c3d.h`

- Добавлен `LightLock gGspLock` и `g3::gfx::gspFlushDataCache(const void*, u32)`,
  который берёт lock вокруг `GSPGPU_FlushDataCache`.
- Все вызовы `GSPGPU_FlushDataCache` в `gfx_c3d.cpp` заменены на
  `gspFlushDataCache` (инициализация UI-индексов, `meshCreate/meshUpdate/
  meshCreateLod`, `og`-меши, `uiDraw`, обновления скинов).
- В `gfx_c3d.h` объявлен `void gspFlushDataCache(const void* addr, u32 size);`.
- Добавлены диагностические `G3DS_GFX_DIAG`-строки (`gfx: frameBeginSynced ...`,
  `gfx: C3D_FrameBegin ok ...`, `gfx: frameEnd ...`,
  `gfx: releaseDestroyed ...`) только под `G3DS_OPENGOTHIC_RUNTIME`, первые
  16 кадров/8 вызовов; логика `frameBeginSynced`, overlapped-буферов,
  `frameEnd`, `C3D_FrameEnd`, reflections не менялась.

### 2.3. `platform/3ds/main.cpp`

- В `showPanel()` вызов `GSPGPU_FlushDataCache(...)` заменён на
  `g3::gfx::gspFlushDataCache(...)` (сериализация с render thread).
- Других изменений в `main.cpp` нет (в частности, не менялись legacy-ветка,
  watchdog, ввод и основной цикл OpenGothic).

---

## 3. Сборка и тесты

### 3.1. 3DS

```bash
export DEVKITPRO=/home/vasya/devkitpro DEVKITARM=/home/vasya/devkitpro/devkitARM
export PATH=/home/vasya/devkitpro/devkitARM/bin:/home/vasya/devkitpro/tools/bin:$PATH
cd /mnt/c/gothic3ds && make -j8 OPENGOTHIC=1
```

Результат: `EXITCODE=0`, `built ... gothic3ds.3dsx`.

| Файл | Результат |
|---|---|
| `C:\gothic3ds\gothic3ds.3dsx` | 6 424 628 Б, 2026-12-22 00:40:42, SHA-256 `CCDC4C3AC6AE41DEE4BCA00A8075701C4DCE0FCC56CB5CE03A816627B63EFA7C` |

### 3.2. Host

Сборка в `C:\Users\vasya\AppData\Local\Temp\opencode\build-hc-log-host`
(`cmake --build ... --target g3ds-og-host test_og_script test_og_backend
test_frames test_og_pica -j 8`), компилятор `C:\msys64\ucrt64\bin\g++.exe`:
цели собраны, `EXITCODE=0`.

| Тест | Результат |
|---|---|
| `port\opengothic\test_og_script.exe` | `OpenGothic script smoke: 423 checks, 0 failures` |
| `port\opengothic\test_og_backend.exe <tmp>\og_backend.png` | `OpenGothic port backend: 2942 checks, 0 failures` |
| `port\opengothic\test_og_pica.exe` | `OpenGothic PICA bridge: 12 checks, 0 failures` |
| `tests\test_frames.exe <tmp>` | `11353 checks, 0 failed` (включая `frame orders` / `overlapped + thread`) |

---

## 4. Проверка в Azahar (Island 2.0)

Окружение: `C:\gothic3ds-opengothic\build-og\azahar-g3-bvh\azahar_g3.exe`
(New3DS=1, LLE), SD-каталог
`...\user\sdmc\3ds\gothic3ds`.

### 4.1. Бэкап и установка

- Свежий бэкап старого SD 1.2.11 (включая `collision/`, `saves/` и старый
  кэш `g3og-v3-1f111d26a46ff7e3`, всего 2594 файла):
  `C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\backup_sd_20261222_002402`;
  манифест (rel, length, mtime, SHA-256):
  `azahar20\manifest_sd_before_renderfix.csv`.
- Временно установлены:
  - `gothic3ds.3dsx` ← `C:\gothic3ds\gothic3ds.3dsx`;
  - `data.pak` ← `...\Temp\opencode\hostsmoke\vfs20.pak`;
  - `legacy.pak` ← `...\Temp\opencode\bakecheck\new_island_scripts_full.pak`;
  - `mod.txt` = `Gothic.ini\r\n` (12 Б), `world.txt` = `ARCHOLOS_ISLAND.ZEN\r\n` (21 Б);
  - `collision/`: `archolos_island.col/.vbs/.wp` и бинарный
    `ARCHOLOS_ISLAND.ZEN` из `azahar20\collision20\`;
  - 2.0-кэш `g3og-v3-9150cb6437d25cbc` из
    `azahar20\cache_2.0_g3og-v3-9150cb6437d25cbc` (27 файлов);
  - `debug.txt` с `renderlog` (параллельный прогон) или
    `renderlog syncrender` (синхронный).

### 4.2. Прогоны

| Режим | 3DSX SHA-256 | `debug.txt` | Результат | Время | `frame 120` FPS (внутр.) |
|---|---|---|---|---:|---:|
| Parallel (по умолчанию) | `18D0B419…F11687C` (6 417 144 Б) | `renderlog` | `frame_120` | 113.9 с | `26.69` |
| Parallel, **финальный** | `CCDC4C3A…63EFA7C` (6 424 628 Б) | `renderlog` | `frame_120` | 126.8 с | `26.70` |
| Sync (`syncrender`) | `18D0B419…F11687C` | `renderlog syncrender` | `frame_120` | 126.6 с | `25.82` |

Во всех прогонах до `run: runtime.start ok ... npcs=2 hero=1` доходит без
ошибок; до frame 120 — без таймаутов, `exception`, `alloc: fail`, `failed:`.
Разброс wall-clock между запусками связан с холодным I/O Azahar; по
`osGetTime()` участок frame 0 → frame 120 занимает ~4.5 с (parallel) против
~4.7 с (sync), т.е. параллельный режим как минимум не медленнее и реально
перекрывает `tick` main с рендером.

Ключевые строки финального параллельного прогона
(`azahar20\run_island_fix\g3og_parallel_final.log`, 177 767 Б):

```text
[44443] render: core probe main=13.63ms worker=13.43ms total=13.63ms parallel=1
[44564] render: parallel render thread started core=2 prio=0x30 stack=196608
[44565] main: renderAsync frameId=0 N=0 idx=0
[44565] main: submitted N=0 idx=0 seq=1 rstage=starting
[44623] gfx: frameBeginSynced blank=2667 prev=0 sync=0
[44623] gfx: C3D_FrameBegin ok blank=2667
[44624] gfx: frameEnd C3D_FrameEnd done next=1
[44625] render: frame 0 end ok=1 done=1
...
[44637] run: frame 0 dt=16 tick=116879 render=1402 bottom=71524 ... avgBottom=71.00 ...
[49141] run: frame 120 dt=36 tick=32338 render=3751 bottom=456 cpu=10 gpu=36 fms=36 cmd=0.12 lin=10457856 meshB=4418712 texB=1054944 clusters=33/579 culled=0 tris=120733 batches=0 vsub=0 draws=0 skip=0 drop=0 n=113 fps=26.70 worst=70 avgTick=20.89 avgRender=15.11 avgBottom=0.06 avgCpu=9.46 avgGpu=37.50
```

Синхронный прогон (`azahar20\run_island_fix\g3og_sync.log`, 150 482 Б):

```text
[35691] render: core probe main=13.57ms worker=13.43ms total=13.57ms parallel=1
[35811] render: synchronous render mode (syncflag=1 probe=1 disabled=0 defaultParallel=1)
[35943] run: frame 0 ... tick=115596 render=60786 bottom=70541 ...
[40661] run: frame 120 dt=44 tick=31620 render=10858 bottom=434 cpu=9 gpu=38 fms=43 ... tris=126527 ... n=113 fps=25.82 worst=83 avgTick=21.12 avgRender=16.13 avgBottom=0.00 avgCpu=8.55 avgGpu=32.02
```

Артефакты прогонов (в `azahar20\run_island_fix\`):

- `g3og_parallel.log`, `shot_parallel.png` — первый параллельный прогон;
- `g3og_parallel_final.log`, `shot_parallel_final.png` — финальный 3DSX;
- `g3og_sync.log`, `shot_sync.png` — синхронный fallback;
- полные каталоги прогонов: `azahar20\run_island_fix_parallel\`,
  `run_island_fix_sync\`, `run_island_fix_final\`.

### 4.3. Восстановление SD

После финального прогона SD восстановлена из
`azahar20\backup_sd_20261222_002402`:

- удалены временные 2.0-файлы (`data.pak`, `legacy.pak`, `gothic3ds.3dsx`
  2.0, `mod.txt`, `world.txt`, `debug.txt`, `collision/`, кэш
  `g3og-v3-9150cb6437d25cbc`);
- возвращены все файлы старого окружения, включая `collision/` (4 файла 1.2.11)
  и `saves/`;
- проверка по `manifest_sd_before_renderfix.csv`: **2594 файла, `missing=0`,
  `mismatches=0`** (размер, mtime, SHA-256); в SD снова ровно 2594 файла;
- старый кэш `g3og-v3-1f111d26a46ff7e3`: 2581 файл, 1 834 894 271 Б, входит в
  проверенный манифест и не изменён.

---

## 5. Что осталось проверить на реальной New 3DS / в CIA

- Проверить параллельный режим на железе (New 3DS, CIA): core 2 + Citro3D/GSP
  в Azahar LLE работает, но реальный планировщик/тайминги GPU и SD отличаются.
  При необходимости временно включить синхронный режим словом `syncrender` в
  `debug.txt` или файлом `render_sync.flag`.
- Проверить `quickSave`/`quickLoad` (R+START / R+SELECT), открытие/закрытие
  меню (START), смену настроек, `trimMemory()` (нехватка linear-памяти,
  условие `measuredFrame > 60 && linFree < 1.5 МиБ`), выход по START+SELECT на
  консоли: в Azahar-прогонах до frame 120 эти пути не вводились (код
  остановки/синхронизации для них добавлен и проверен статически/host-тестами,
  но не интерактивно).
- Регрессия 1.2.11 / G1 / G2 в Azahar и на консоли: handshake/`gApiLock`/GSP
  общие для Legacy-рендерера; синхронный путь — известный baseline, но после
  изменений стоит прогнать хотя бы 1.2.11 Mainland до `frame 120`.
- Mainland 2.0 в рамках этой задачи не перепроверялся: по предыдущим отчётам
  там отдельный блокер памяти на скриптовом старте (не связан с render thread);
  Island-кэши и финальный 3DSX для Mainland не тестировались.
- Проверить поведение аварийных таймаутов (`render: parallel wait TIMEOUT`,
  `render: stop TIMEOUT`) на реальном зависании/медленном кадре > 8 с: в
  Azahar-прогонах они не срабатывали.
