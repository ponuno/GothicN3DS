# Archolos 2.0 / Azahar: зависание после первого кадра при параллельном рендере (core 2)

Дата: 21–22.12.2026. Режим работы: только чтение исходников и артефактов;
исходники, `Makefile` и сборка не менялись, Azahar не запускался.
Новый отчёт: `docs/ARCHOLOS2_RENDER_THREAD_FREEZE_RU.md`.
Временные скрипты разбора тулчейна: `C:\Users\vasya\AppData\Local\Temp\opencode\renderfreeze\`.

## 0. Короткий вывод

- Симптом: Island 2.0 в Azahar стартует, первый кадр мира появляется на верхнем
  экране, затем изображение замирает; два снимка с разницей 45 с побайтно равны,
  в логе последняя сброшенная строка — `render: parallel render thread started
  core=2 prio=0x30 stack=196608`, процесс жив.
- **Гипотеза «сломаны std::mutex/std::condition_variable на devkitARM/3DS» по
  статическому разбору тулчейна маловероятна.** В этом devkitARM
  `libpthread.a` — заглушка (`dummy.o`), но libctru реализует pthread-хуки
  (`__syscall_lock_acquire`, `__syscall_cond_wait`, ...) через `LightLock` /
  `CondVar` / `svcArbitrateAddress`; `std::mutex` и `std::condition_variable`
  действительно используют их. Протокол `renderAsync`/`renderThreadMain`
  корректен (двойная буферизация, проверка предиката под mutex, нет потерянного
  wakeup). Это не доказывает отсутствие проблемы в конкретной сборке/Azahar,
  но делает cv/mutex не первым подозреваемым.
- **Наиболее вероятная зона — сам render thread после первого кадра:** либо
  блокировка внутри `renderFrameNow`/`frameEnd` на втором кадре (в первую
  очередь `C3D_FrameBegin`/`gxCmdQueueWait`/`C3D_FrameSync`/`GSPGPU_FlushDataCache`
  или ожидание GPU-события при вызовах Citro3D с core 2 в Azahar LLE), либо
  зависание/спин в `renderFrameNow`/`legacy->update`/`draw*`/аллокаторе;
  main в это время стоит в ожидании `renderDone >= N`.
  Первый кадр доказывает, что render thread запустился, получил снимок и как
  минимум один раз прошёл `frameBegin → draw → ui.replay → frameEnd` и
  презентацию. Второй кадр отличается тем, что `C3D_FrameBegin(0)` в
  `frameBeginSynced()` теперь ждёт завершения очереди предыдущего кадра
  (`gxCmdQueueWait(-1)`), а main параллельно крутит `tick`/`buildSnapshot`.
- **Нельзя исключить и зависание main thread в кадре 1** (`tick`/`buildSnapshot`)
  или «зависание после `frameEnd` до `renderDone = seq+1`» (например, ожидание
  `renderMutex`/лога/аллокатора). По текущему логу это не разделяется:
  `ogLog3ds` буферизует `run: frame ...`, `legacy frame ...`, `legacy update ...`,
  `runtime.renderprof ...`, а watchdog в OpenGothic-ветке не запускается.
  Это надо разделить синхронными трассами (раздел 4), прежде чем менять
  архитектуру.
- **Практический минимальный патч:** (1) добавить синхронную трассировку и
  watchdog с `hang.txt`; (2) заменить `std::mutex/std::condition_variable` в
  `renderAsync` на `LightLock` + `volatile`/`std::atomic` флаги +
  `svcSleepThread(1000)` (или `LightEvent`) с таймаутом и логом ожидания;
  (3) добавить флаг принудительного синхронного рендера для проверки/fallback;
  (4) при подтверждении, что виснет именно Citro3D/GSP на core 2, — оставить
  GPU/Citro3D на main-потоке (core 2 только для CPU-подготовки) либо по
  умолчанию синхронный рендер с opt-in параллельным после self-test.
- Для 1.2.11/G1/G2 безопасный путь — синхронный рендер (он уже проверен в
  Azahar: `run: frame 120`, ~6 FPS) или флаг по умолчанию выключенного
  параллельного рендера; любые изменения handshake затрагивают все 3DS-сборки
  с Legacy-рендерером, поэтому нужен прогон 1.2.11/G1/G2 и консоли.

---

## 1. Факты из кода, лога и скриншотов

### 1.1. Лог и скриншоты

`C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\run_island_probe\g3og.log`
(26 344 Б, mtime 23:22:11, 303 строки):

- `[44096] render: core probe main=13.57ms worker=13.43ms total=13.57ms parallel=1`
- `[44096] run: runtime.start ok world=ARCHOLOS_ISLAND.ZEN npcs=2 hero=1 ...`
- далее `fixNpcPosition`, `LeGo`, `world obj VobTree/EndMarker`, серия
  `mem_ptrtoinst`/`mem_readint`/`mem_writeint` (это кадр 0 до запуска render
  thread);
- последняя строка: `[44209] render: parallel render thread started core=2
  prio=0x30 stack=196608`.

Скриншоты `shot1_island_probe.png` и `shot2_island_probe.png` (SHA-256
`71BA7046…4ECCD3E8`) побайтно равны: верхний экран — ночной пирс 2.0 с героем
и оверлеем `0 FPS`, нижний — консоль с `[og:E] mem_readint/writeint ...`.
В логе нет `run: frame 120`, нет `run: loop ended`, нет `exception`/`start
failed`/`MEM_FATAL`.

Важное уточнение по нижнему экрану: `Tempest::Log::flush`
(`third_party/OpenGothic/lib/Tempest/Engine/utility/log.cpp:30-75`) **всегда**
пишет строку в `std::cerr`/`std::cout` (то есть в консоль нижнего экрана)
до вызова callback `ogLog3ds`. Поэтому нижний экран с `mem_*` — не признак
того, что `showPanel()` не вызывался: консольный вывод может перезаписывать
панель, а `showPanel()` вызывается только при `updateBottomScreen() == true`.
По нему нельзя судить, жив ли main loop.

Почему лог молчит после старта render thread:

- `ogLog3ds` (`port/opengothic/src/og_runtime.cpp:85-120`) открывает
  `g3og.log` с `_IOFBF`, буфер 16 КБ, и делает `fflush` только для строк,
  начинающихся с `start:`, `render:`, `thread diag:`, `alloc:`, `run:` (кроме
  `run: frame `), либо содержащих `exception`/` failed:`.
- Строки `legacy update N`, `legacy frame N`, `runtime.renderprof`,
  `run: frame N`, `run.perf ...` (обратите внимание: `run.perf` не начинается
  с `run:`) в файл сразу не попадают.
- 16 КБ буфера не заполняются за первые кадры: даже 100 кадров дают порядка
  5–6 КБ таких строк. Поэтому отсутствие новых строк в файле само по себе не
  доказывает, что main loop не прошёл несколько кадров; но два одинаковых
  скриншота и `0 FPS` показывают, что новые кадры не завершаются/не
  презентуются.

### 1.2. Код render thread

`port/opengothic/src/og_runtime.cpp`:

- состояние: `renderFrames[2]`, `renderUi[2]`, `renderThread`, `renderMutex`
  (`std::mutex`), `renderCv` (`std::condition_variable`), `renderReady`,
  `renderPendingIdx/Seq/FrameId`, `renderSeq`, `renderDone`, `renderFailed`,
  `renderLastFrameMs` — строки 900–918;
- `startRenderThread()` — 2123–2169: `threadCreate(..., 0x30000, mainPrio, 2,
  false)`; при неудаче core 2 — `APT_SetAppCpuTimeLimit(50)` и core 1; на core 0
  осознанно остаётся синхронный режим (`renderThreadDisabled = true`);
- `stopRenderThread()` — 2171–2193: `renderQuit = true`, `notify_all`,
  `threadJoin`, сброс состояния;
- `renderThreadMain()` — 2195–2218: ждёт `renderQuit || renderReady` под
  `renderMutex`, копирует `idx/seq/fid`, сбрасывает `renderReady`, вне mutex
  вызывает `renderFrameNow`, затем под mutex ставит `renderDone = seq + 1` и
  `notify_all`;
- `renderFrameNow()` — 2220–2336: берёт `g3::gfx::apiLock()`, вызывает
  `Resources::resetRecycled(fId)`, `g3::gfx::frameBegin`, `legacy->update`,
  `legacy->drawSky/drawOpaque/drawCharacters/drawObjects/drawItemShowcase/
  drawBlended`, `ui.replay()`, `g3::gfx::frameEnd()`, затем `legacy->stats()`,
  `PortEngine::setRenderStats`, `ogDiag("legacy frame ...")`, `frameStats()`,
  под `renderMutex` пишет `renderLastFrameMs`, возвращает `true`;
- `buildSnapshot()` — 2338–2408: на main thread пишет `renderFrames[idx]`
  (`legacy->capture(w, ...)`) и `renderUi[idx]` (`beginDeferred/drawTop/flush`);
- `renderAsync()` — 2410–2454: `N = renderSeq`, `idx = N & 1`,
  `buildSnapshot(idx)`, ждёт `renderDone >= N || renderFailed`, затем
  `renderPendingIdx = idx; renderPendingSeq = N; renderPendingFrameId = frameId;
  renderReady = true; renderSeq = N + 1; notify_all`;
- `render()` — 3666–3671: для активного Legacy вызывает `renderAsync`.

`platform/3ds/main.cpp`:

- главный цикл `runOpenGothic3ds()` — 631–877: `aptMainLoop` → ввод →
  `runtime.tick(...)` → `runtime.render(frameId)` →
  `runtime.updateBottomScreen()`/`showPanel` → `g3::gfx::frameStats()` →
  `ogLog3dsMain("run: frame ...")`/`run.perf`;
- `showPanel()` — 451–471: пишет `Canvas` в `gfxGetFramebuffer(GFX_BOTTOM)` и
  вызывает `GSPGPU_FlushDataCache`;
- watchdog (`watchdogMain`/`watchdogStart`, 306–359) есть только в legacy-ветке
  `main()` (вызов на строке 1056); в `runOpenGothic3ds()` он не запускается,
  а `g3::trace.frame`/`stage` в OpenGothic-цикле не обновляются.

`platform/3ds/gfx_c3d.cpp`:

- `gApiLock`/`ApiGuard`/`apiLock` — 52–60: `LightLock`, рекурсивный по
  `thread_local int gApiDepth`;
- `frameBeginSynced()` — 1348–1373: для `G3DS_OPENGOTHIC_RUNTIME`:
  `blank = C3D_FrameCounter(0); if (blank == previousBlank) C3D_FrameSync();
  C3D_FrameBegin(0); previousBlank = C3D_FrameCounter(0);`
- `frameBegin()` — 1444–1479: в overlapped-режиме не вызывает C3D, а пишет
  команды в собственный буфер `gOwnBuffer[gOwnIndex]`;
- `frameEnd()` — 2683–2741: в overlapped-режиме вызывает
  `frameBeginSynced()` → `C3D_RenderTargetClear` → `C3D_FrameEnd(0)`;
  `C3D_FrameEnd(0)` (citro3d) при `flags=0` дополнительно делает
  `GSPGPU_FlushDataCache` всего linear heap;
- `releaseDestroyed()` — 1029–1042: `C3D_FrameBegin(0)`/`C3D_FrameEnd(...)`.

`port/opengothic/src/og_legacy.cpp`:

- `LegacyScene::update` — 544–562: `impl_->world.update(cam)` (загрузка чанков,
  без worker/background: `c.worker=false`, `c.background=false` в
  `Impl::configure`, строки 402–411);
- `LegacyScene::capture` — 766–857: копирует состояние NPC/объектов из
  OpenGothic `::World` в `LegacyFrameSnapshot`; вызывается на main thread в
  `buildSnapshot`;
- `drawCharacters(const LegacyFrameSnapshot&, ...)` — 859–936 и
  `drawObjects(const LegacyFrameSnapshot&, ...)` — 938–968: рисуют только по
  снимку (позиции/кости/матрицы уже скопированы), но мутируют кэши
  `impl_->charModels/vobModels/looks/texPool/meshPool`.

### 1.3. Тулчейн и примитивы (что реально линкуется)

Проверено на WSL `/home/vasya/devkitpro/devkitARM` (ARM GCC 16.1.0) и в
`build-3ds/gothic3ds.map`:

- `libpthread.a` содержит только `dummy.o`; реальные pthread-функции лежат в
  `libsysbase.a` (`pthread.o`) и libctru (`syscalls.o`).
- `std::mutex` (`bits/std_mutex.h`) → `pthread_mutex_lock/unlock` →
  `__libc_lock_acquire/release` → `__syscall_lock_acquire/release` →
  `LightLock_Lock/Unlock`.
- `std::condition_variable::wait` (`libstdc++.a(condition_variable.o)`) —
  тонкая обёртка `pthread_cond_wait(&_M_cond, mutex)`; `notify_all` →
  `pthread_cond_broadcast`.
- libctru `__syscall_cond_wait` → `CondVar_WaitTimeout`; `CondVar` реализован
  через `svcArbitrateAddress` (`WAIT_IF_LESS_THAN_TIMEOUT`/`SIGNAL`), а
  `CondVar_WaitTimeout` корректно различает «проснулись по сигналу» и «таймаут»
  по знаку слова `cv` (в Azahar `svcArbitrateAddress` с timeout-типом всегда
  возвращает `ResultTimeout`, libctru это компенсирует). `timeout=-1`
  (`pthread_cond_wait`) в Azahar `Thread::WakeAfterDelay` трактуется как
  «ждать вечно» (`if (nanoseconds == -1) return;`).
- `std::recursive_mutex` → `RecursiveLock_*` (libctru, owner tag из
  `TPIDRURO`); `newlib malloc` использует `__libc_lock_acquire_recursive`
  (тот же `RecursiveLock`), то есть heap-аллокатор потокобезопасен.
- `threadCreate` в libctru сам выделяет стек через `memalign`, копирует
  `.tdata`/обнуляет `.tbss` в TLS нового потока, вызывает `initThreadVars`,
  создаёт `_reent` для потока. Наши `__wrap_memalign`/`__wrap_linearAlloc`/
  пулы (`gLinearLock`, `gTinyLock`, `gMidLock`, `gBookLock`) используют
  `LightLock` и защищают `linearAlloc` (см. `og_runtime.cpp:226-650`).
- `port/opengothic/3ds/utils/workers.cpp`: OpenGothic `Workers` на `__3DS__`
  принудительно однопоточны (`Workers::Workers()` сразу `return`,
  `maxThreads()==1`, `execWork()` выполняет работу в вызывающем потоке).
  Значит, до `startRenderThread()` в OpenGothic-рантайме практически нет
  собственных потоков, использующих `std::condition_variable`/`std::mutex`.

### 1.4. Старые синхронные прогоны 1.2.11

`C:\Users\vasya\AppData\Local\Temp\opencode\g3og_before_core2test.log`
(1.2.11 Mainland, синхронно, `core probe threadCreate(core2) failed; staying
synchronous`):

- `run: frame 0 ... tick=15650435 render=93906 bottom=69447 ...`
- `legacy update 0`, `legacy frame 1`, `run: frame 1 ... tick=625751
  render=47184 ...`, далее до frame 7+ без зависания.
- В синхронном режиме `renderFrameNow` вызывается на main thread; там же
  работают `buildSnapshot`, `tick`, `showPanel`. То есть сам Legacy-рендерер,
  снимок, UI deferred, C3D/GSP на main-потоке и `std::mutex` в
  `Resources::recycledSync` проверены.

---

## 2. Разбор гипотез (ранжирование)

### H1. `std::mutex`/`std::condition_variable` на devkitARM/3DS не работают — **низкая вероятность как корень, но их стоит заменить ради диагностируемости**

Доводы за то, чтобы проверить:

- `libpthread.a` — пустышка, реализация неочевидна;
- до render thread в OpenGothic-рантайме почти нет потоков, поэтому
  `std::condition_variable`/`std::mutex` в бою на core 2 фактически не
  проверялись;
- симптом «оба потока ждут друг друга» внешне похож на потерянный wakeup.

Доводы против (из разбора):

- `pthread_*` реально реализованы libctru через `LightLock`/`CondVar`/
  `svcArbitrateAddress`; `std::mutex` и `std::condition_variable` используют
  именно их, а не пустой `libpthread.a`.
- `CondVar_WaitTimeout` и `CondVar_WakeUp` корректно обрабатывают гонку
  «сигнал до входа в ожидание» через слово `cv`: `cv` уменьшается до `-1` под
  lock, waker ставит `0` и сигналит; waiter после пробуждения/раннего выхода
  проверяет знак `cv` и возвращает 0 при сигнале. Протокол `renderAsync`
  дополнительно сериализует все операции `renderMutex`/`renderCv` и проверяет
  предикаты под mutex.
- `std::condition_variable::wait(unique_lock&, pred)` реализован как
  `while (!pred()) wait(lock);`, `pthread_cond_wait` освобождает и
  перезахватывает mutex; потерь mutex в дизассемблере не видно.
- `svcArbitrateAddress` с timeout `-1` в Azahar не таймаутит (проверено по
  `Thread::WakeAfterDelay`), а `svcSleepThread`/`WakeAfterDelay` на core 2
  работают: probe-поток на core 2 крутит цикл со `svcSleepThread(1000)` и
  завершается (`worker=13.43ms`).
- `std::recursive_mutex`/malloc-lock на новых потоках инициализируются нулём
  (`LightLock` поддерживает 0 как unlocked с libctru 2.0), а `threadCreate`
  копирует/обнуляет TLS.

Остаточный риск: ошибка именно в связке libctru/Azahar при `WaitArb` на core 2
или в конкретной сборке — полностью исключить нельзя, но это не первый
подозреваемый. Замена на `LightLock` + флаги/`LightEvent` + `svcSleepThread`
всё равно полезна: убирает зависимость от `CondVar`, даёт таймаут и точку
логирования.

### H2. Ошибка протокола `renderAsync` (lost wakeup, неверный `idx`/`seq`, двойное ожидание) — **низкая вероятность**

Проверен сценарий по шагам:

- кадр 0: `N=renderSeq=0`, `idx=0`; `renderDone=0 >= 0` — ожидания нет;
  выставляются `pendingSeq=0`, `renderReady=true`, `renderSeq=1`; render thread
  получает `idx=0, seq=0`, рендерит, ставит `renderDone=1`;
- кадр 1: `N=1`, `idx=1`; `buildSnapshot(1)` пишет второй буфер, пока render
  thread ещё может рендерить кадр 0 в первом; ожидание `renderDone >= 1`
  корректно ждёт завершения кадра 0; затем `pendingSeq=1`, `renderSeq=2`;
- кадр 2: `N=2`, `idx=0`; `buildSnapshot(0)` пишет буфер 0 только после того,
  как кадр 0 завершён (`renderDone >= 1` было дождано на кадре 1), а render
  thread в это время использует буфер 1; ожидание `renderDone >= 2` ждёт
  кадр 1.

Индексы чередуются 0/1 и не перезаписываются под работающим рендером;
предикаты и флаги меняются под `renderMutex`, `notify_all` вызывается под
тем же mutex; `buildSnapshot`/`renderFrameNow` вне mutex, но над разными
буферами. Гонки именно протокола (не считая общих данных внутри
`LegacyScene`/`g3::gfx`) не найдено.

### H3. Зависание main thread в кадре 1 (`tick`/`buildSnapshot`) — **средняя вероятность, требует разделения**

Факты за:

- CPU процесса ~1 ядро при «замороженном» экране; main thread в кадре 1
  выполняет 2.0-скрипты/`GameSession::tick`, `updateAnimations3ds`,
  `portUi->postTick`, `legacyMusic`, а затем `buildSnapshot`; активный спин
  именно main хорошо объясняет ~1 ядро;
- в лог после `parallel render thread started` ничего не сбрасывается, а
  `run: frame` не флашится — нельзя увидеть, дошёл ли main до `renderAsync(1)`;
- 2.0-скрипты/хуки отличаются от 1.2.11 (много `HookEngineI`, `mem_*`), и
  именно `tick`/`buildSnapshot` впервые выполняются **параллельно** с
  `renderFrameNow` (в синхронном режиме они строго последовательны).

Факты против/ограничения:

- на host smoke `ARCHOLOS_ISLAND.ZEN --frames 2` проходил (хотя host-сборка
  без части 3DS-overlay и с другим рендерером);
- `tick(0)` на Island занял ~113 мс (`[44096]`→`[44209]`), что не указывает на
  тяжёлый скриптовый цикл; 1.2.11 Mainland `tick(0)` занимал 15.6 с и всё
  равно доходил до кадров;
- если бы main завис в `tick`/`buildSnapshot`, render thread после кадра 0
  просто ждал бы `renderReady` (не потребляя CPU); суммарный CPU ~1 ядро
  соответствует активному main.

Что может быть общим у main и render thread в этот момент:

- `ogLog3ds`/`gOgLogLock`, `Tempest::Log::globals().sync` + `std::cerr`;
- `Resources::inst->sync` (main) и `Resources::recycledSync` (render thread,
  `port/opengothic/3ds/resources.cpp:1526-1584`) — это **разные** mutex, но
  оба могут вызывать `g3::gfx`/Tempest-деструкторы;
- `g3::gfx::apiLock` (render thread держит весь кадр; main берёт его, если
  `tick`/`buildSnapshot` создаёт/удаляет gfx-ресурсы — например,
  `loadPakTexPicture`/`uiTextureCreate*`, `releaseDestroyed`, `trimMemory`);
- аллокаторы (`malloc`, пулы, `linearAlloc`), `std::cerr`/stdio;
- `gFrameStats`/`Tempest::g_stats` читаются main без блокировки (гонка данных,
  не должна вешать, но формально UB).

### H4. Зависание render thread после/внутри первого кадра (Citro3D/GSP на core 2, `renderFrameNow`/`frameEnd`, аллокатор) — **наиболее вероятная причина именно «первый кадр и стоп»**

Механизмы, которые укладываются в симптомы:

1. **Ожидание Citro3D/GSP на втором кадре.** Первый кадр в overlapped-режиме
   не ждёт предыдущую очередь GPU: `frameBeginSynced()` видит
   `C3D_FrameCounter(0)` и при необходимости вызывает `C3D_FrameSync()`, но
   `C3D_FrameBegin(0)` на первом кадре проходит без ожидания (очередь пуста).
   На втором кадре `C3D_FrameBegin(0)` → `C3Di_WaitAndClearQueue(-1)` →
   `gxCmdQueueWait(queue, -1)` ждёт завершения очереди предыдущего кадра
   (событие P3D через `gspWaitForAnyEvent`/`gspEventThread`). Если в Azahar LLE
   доставка GPU-прерывания/очереди или пробуждение потока core 2 после
   `gxCmdQueueRun`/`GSPGPU_FlushDataCache` работает иначе, чем для main-потока,
   render thread зависает ровно на втором кадре, уже после презентации первого.
   `C3D_FrameSync()` в медленном (~100–300 мс) кадре часто вообще не
   вызывается (`blank != previousBlank`), поэтому в синхронном 1.2.11 этот путь
   мог ни разу не провериться.
2. **Конкурентные вызовы GSP с двух потоков.** main в `showPanel()` вызывает
   `GSPGPU_FlushDataCache` (нижний экран, только при изменении панели), а
   render thread во время кадра вызывает `GSPGPU_FlushDataCache` на загрузках
   текстур/мешей/UI и в `C3D_FrameEnd(0)` (flush всего linear heap). В Azahar
   HLE-запросы сериализуются HLE-lock, но на реальной консоли/в других
   эмуляторах это потенциально небезопасно; в коде нет общей блокировки
   GSP-вызовов (`showPanel` не берёт `gApiLock`).
3. **Зависание/спин в `renderFrameNow` второго кадра:** загрузка модели/чанка
   в `legacy->update`/`drawCharacters`/`drawObjects` (2.0 `legacy.pak`),
   `Resources::resetRecycled` + уничтожение Tempest-объектов, аллокатор
   (`linearAlloc`/пулы) или `ogLog3ds`. Первый кадр уже доказал, что
   `ogLog3ds`, `linearAlloc` и базовый `legacy->update/draw` работают, но
   второй кадр может впервые загрузить новый ассет/чанк или попасть в
   редкую гонку с main.
4. **Зависание после `frameEnd` до `renderDone = seq+1`:** `legacy->stats()`,
   `ogDiag("legacy frame ...")`, `g3::gfx::frameStats()`, захват `renderMutex`.
   Если бы render thread завис здесь, первый кадр уже был бы презентован
   (презентация асинхронна после `C3D_FrameEnd`), `renderDone` остался бы 0,
   `renderLastFrameMs` — 0 (оверлей `0 FPS`), main на кадре 1 ждал бы
   `renderDone >= 1` вечно. `ogDiag` в кадре 0 уже вызывался в
   `legacy->update`, поэтому маловероятно; остаётся `renderMutex`/локальные
   вызовы.

Против чистого «Citro3D не работает с core 2»: первый кадр полностью
отрисован и презентован, а значит `C3D_FrameBegin/End`, `GSPGPU_FlushDataCache`,
загрузка GPU-ресурсов и `gspSubmitGxCommand` с core 2 как минимум один раз
прошли. Но именно второй кадр впервые требует ожидания завершения предыдущей
очереди/события, поэтому это не опровергает H4.1.

### H5. Гонка/взаимоблокировка по общим данным (`LegacyScene`, `g3::gfx`, `Resources`, лог) — **средняя/низкая вероятность как deadlock, но реальные гонки есть**

Что проверено:

- `buildSnapshot` на main пишет `renderFrames[idx]`/`renderUi[idx]`;
  render thread читает другие индексы (см. H2) — по буферам гонки нет.
- `legacy->capture` на main читает OpenGothic `::World`/`Npc` (main-owned);
  render thread `drawCharacters(const LegacyFrameSnapshot&)` /
  `drawObjects(const LegacyFrameSnapshot&)` читают только снимок, но
  мутируют `impl_->charModels/vobModels/looks/texPool/meshPool`. Пересечения
  по записи между main и render в `LegacyScene` почти нет, кроме
  `legacy->indoor()` (читает флаг заголовка `g3::World`, неизменный после
  `open`) и `impl_->active`. Это гонка формально, но не объясняет deadlock.
- `gApiLock` (`LightLock`) сериализует все `g3::gfx`-вызовы. Render thread
  держит его **весь кадр** (`renderFrameNow`), включая `legacy->update/draw`,
  `ui.replay`, `frameEnd` и `Resources::resetRecycled`. Main thread обычно не
  вызывает `g3::gfx` в `tick`, но может:
  - `PortUi::drawTop`/credits/video → `uiTextureCreate*` (`og_ui.cpp:478-493`);
  - `trimMemory()` → `g3::gfx::releaseDestroyed()` (main loop, после кадра 60
    при нехватке linear) — **без остановки render thread**;
  - `textureCreate/meshCreate` failure paths → `releaseDestroyed()`.
  Если main возьмёт `gApiLock` и вызовет `C3D_FrameBegin/End` в
  `releaseDestroyed()`, это ещё и использование Citro3D с другого потока.
- `Resources::resetRecycled` на render thread берёт `std::mutex recycledSync`
  (`3ds/resources.cpp:1526-1536`) и уничтожает Tempest-объекты; main может
  звать `Resources::recycle` (в текущем Legacy-пути рендерер OpenGothic не
  работает, поэтому обычно пусто). Явного ABBA с `gApiLock`/`g_bufferSync` в
  статике не найдено: render thread не берёт `Resources::sync`/`g_bufferSync`,
  а main не берёт `recycledSync` с последующим ожиданием `gApiLock` в
  штатном пути. Но при появлении любых `recycle`/`releaseDestroyed` из main
  это надо проверить.
- `ogLog3ds`: `gOgLogLock` (`LightLock`), внутри `std::fprintf` на общий
  `FILE*`. `Tempest::Log::flush` держит свой `std::recursive_mutex`, пишет в
  `std::cerr`, затем вызывает `ogLog3ds`. Цикла `Log::sync → gOgLogLock` и
  обратного нет: render thread не использует `Tempest::Log`, а `ogLog3ds` не
  вызывает `Tempest::Log`. `ogLog3ds` может делать `fflush` на SD для
  `render:`/`start:`/`exception`, но в кадре render thread таких строк обычно
  нет (кроме ошибок).
- `ogLog3ds`/`g3::trace`/`gFrameStats`/`Tempest::g_stats`: часть читается
  main без блокировки; это гонки данных, но не deadlock.

### H6. Переполнение стека render thread (192 КБ) — **низкая вероятность**

- `threadCreate(..., 0x30000, ...)` — 192 КБ; main thread имеет 512 КБ
  (`__stacksize__ = 512*1024`, `platform/3ds/main.cpp:115`), но эта величина
  добавлена для **OpenGothic** загрузки/рендера (`commit 82d7653`), а
  Legacy-движок ранее работал на стандартном 32-КБ стеке homebrew (до этого
  `__stacksize__` в `main.cpp` не было).
- Render thread вызывает Legacy-рендерер (не OpenGothic world load/VM), поэтому
  192 КБ с большим запасом покрывают 32 КБ legacy-пути. Только
  `legacy->update`/`draw` с загрузкой моделей из `legacy.pak` могут быть
  глубже, но вряд ли >192 КБ.
- Стек render thread, вероятно, выделяется через `__wrap_memalign` из linear
  heap (при фрагментированной обычной куче); переполнение могло бы тихо
  портить `Thread`/TLS/linear heap и давать зависание, но это не первый
  кандидат. Проверяется увеличением стека до `0x80000` (если хватит linear)
  и/или контролем вершины стека/`sp` в трассе.

### H7. Контент 2.0 / Legacy-ассеты (зависание на загрузке модели/чанка/скрипта) — **низкая/средняя**

- 1.2.11 в синхронном режиме с теми же `LegacyScene::update/capture/draw*`
  доходил до frame 120; host smoke 2.0 Island проходил 2 кадра (но host
  отличается).
- 2.0 Island имеет всего `npcs=2`, `chunks=579`, `loaded=98` после preload;
  первый кадр рисует героя/мир. Второй кадр может впервые загрузить модель
  второго NPC/новый чанк из `legacy.pak`, но загрузчик обычно возвращает
  ошибку/`nullptr`, а не бесконечный цикл.
- Проверяется тем же флагом синхронного рендера: если синхронный 2.0 Island
  тоже виснет на кадре 1, проблема не в render thread, а в контенте/`tick`.

---

## 3. Что уже есть в проекте по асинхронному рендеру

- `renderAsync`/`buildSnapshot`/`renderFrames[2]`/`renderUi[2]`/
  `Ui::beginDeferred/replay`/`gfx::apiLock` — это единственный механизм
  параллельного рендера, появившийся в HEAD-коммите `dae3623` («Continue»);
  других/заброшенных async-веток в `docs/HANDOFF_*`, `docs/PLAN_*` и истории
  `og_runtime.cpp` нет. `docs/PLAN_archolos_2_0_RU.md` лишь фиксирует, что
  Core 2/probe починен и нужен замер полного кадра.
- `platform/3ds/main.cpp` в legacy-ветке уже имеет watchdog на отдельном
  потоке (`watchdogMain`, пишет `hang.txt` по `g3::trace.stage/recent/beats`),
  но в `runOpenGothic3ds()` он не подключён и `g3::trace` не обновляется.
- `platform/3ds/sys_3ds.cpp` содержит готовые простые обёртки
  `sys::Thread/Mutex/Signal` на `LightLock`/`LightEvent`/`svcSleepThread`,
  а `coreProbeThread` в `og_runtime.cpp` уже проверяет `svcSleepThread` и
  volatile-флаги на core 2 в Azahar.
- OpenGothic `Workers` на 3DS намеренно отключены (однопоточный режим),
  поэтому параллельный render thread — единственный новый межпоточный
  контур в OpenGothic-рантайме.

---

## 4. Диагностика (обязательна до/вместе с исправлением)

Цель — за один прогон в Azahar (и затем на консоли) понять, какой поток и на
какой строке стоит. Ниже минимальные изменения, которые можно внести в
рамках будущего патча (сейчас исходники не менялись).

### 4.1. Синхронный лог без буферизации

В `port/opengothic/src/og_runtime.cpp`:

- добавить `static bool gOgLogFlushAll = false;` (включать по слову
  `renderlog` в `debug.txt` или по отдельному флагу/сборке);
- в `ogLog3ds` при `gOgLogFlushAll` делать `std::fflush(gOgLogFile)` после
  **каждой** строки (или хотя бы для новых префиксов `rtrace:`, `main:`,
  `render:`, `thread:`), а также писать дубликат в `stderr`/консоль только для
  отладочных строк (не для игровых `[og:E]`, чтобы не забивать нижний экран);
- в `ogDiag`/`ogDiagMem` не подавлять `runtime.*` при `renderlog`, либо
  использовать отдельную функцию `ogTrace(const char* fmt, ...)` с
  `fflush`.

Пример:

```cpp
static void ogTrace(const char* fmt, ...) {
  char line[512];
  va_list ap; va_start(ap, fmt);
  std::vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  LightLock_Lock(&gOgLogLock);
  if (!gOgLogFile) { /* open as in ogLog3ds */ }
  if (gOgLogT0 == 0) gOgLogT0 = osGetTime();
  std::fprintf(gOgLogFile, "[%lld] %s\n", (long long)(osGetTime() - gOgLogT0), line);
  std::fflush(gOgLogFile);
  LightLock_Unlock(&gOgLogLock);
}
```

(Лучше не дублировать `fopen`/lock, а добавить параметр/флаг в `ogLog3ds`,
чтобы не было двух `FILE*`.)

### 4.2. Трассы main и render thread

В `platform/3ds/main.cpp` (`runOpenGothic3ds`, строки 631–877) логировать с
`ogTrace`/`ogLog3dsMain` + принудительный flush:

- `main: loop frame=%u` (в начале итерации);
- `main: before tick frame=%u` / `main: after tick frame=%u ms=%llu`;
- `main: render enter frame=%u` / `main: render submitted frame=%u N=%llu idx=%d`
  / `main: render returned frame=%u ok=%d`;
- `main: bottom enter/ret=%d` и `showPanel` (w/h, dirty rect, байты);
- `main: wait start N=%llu done=%llu ready=%d failed=%d` и
  `main: wait done waited_ms=%llu` (это уже из `renderAsync`).

В `og_runtime.cpp` (`renderThreadMain`, `renderAsync`, `renderFrameNow`,
`startRenderThread`, `stopRenderThread`):

- `render: thread enter/exit id=%u core=...`;
- `render: wait enter quit=%d ready=%d done=%llu seq=%llu`;
- `render: wait wake idx=%d seq=%llu fid=%u waited_ms=%llu`;
- `render: frame %llu begin idx=%d`;
- внутри `renderFrameNow`: после `apiLock`, после `Resources::resetRecycled`,
  после `frameBegin`, после `legacy->update`, после `drawSky`, после
  `drawOpaque`, после `drawCharacters`, после `drawObjects`, после
  `drawItemShowcase`, после `drawBlended`, после `ui.replay`, до/после
  `frameEnd`, после `legacy->stats`/`setRenderStats`/`ogDiag`, до/после
  `lock(renderMutex)` и записи `renderLastFrameMs`;
- `render: frame %llu end ok=%d done=%llu`; при `!ok` — причина;
- `render: quit`, `render: start failed`.

В `gfx_c3d.cpp` (под `gApiLock`, первые ~5 кадров или при `renderlog`):

- `gfx: frameBegin enter classic=%d inFrame=%d`;
- `gfx: sync blank=%u prev=%u` до/после `C3D_FrameSync`;
- `gfx: C3D_FrameBegin ret=%d inFrame=%d` (внутри `frameBeginSynced` — но
  аккуратно, не менять логику);
- `gfx: frameEnd enter`; `gfx: before C3D_FrameEnd ownIdx=%d`; `gfx: after
  C3D_FrameEnd`; `gfx: frameEnd exit`;
- в `uiDraw`/`meshCreate`/`textureCreate` — только при `renderlog`, чтобы не
  залить лог.

Также в `og_runtime.cpp` полезно логировать `renderAsync` время ожидания:
`t0 = g3::sys::timeMs()` до `wait`, после — `waited = timeMs()-t0`.

### 4.3. Watchdog / `hang.txt`

Адаптировать `watchdogMain` из legacy-ветки `main.cpp` (или создать
аналогичный поток в `runOpenGothic3ds`, например, на core 0 с приоритетом
выше main, stack 8–16 КБ):

- глобальные `volatile const char* gOgMainStage`, `gOgRenderStage`,
  `volatile uint32_t gOgMainBeat`, `gOgRenderBeat`, `gOgMainFrame`,
  `gOgRenderDone`, `gOgRenderSeq`, `gOgRenderReady`, `gOgRenderFailed`;
- main обновляет `gOgMainStage`/`gOgMainBeat` на каждом шаге (до/после
  `tick`, `buildSnapshot`, ожидания, `updateBottomScreen`);
- render thread обновляет `gOgRenderStage`/`gOgRenderBeat` на каждом шаге
  `renderFrameNow`;
- watchdog раз в 250 мс проверяет `gOgRenderDone`/`gOgMainFrame`; если 5 с нет
  прогресса — пишет в `sdmc:/3ds/gothic3ds/hang.txt` строку:
  `main stage=... beat=... frame=...; render stage=... beat=... seq=... done=...
  ready=... failed=...; wait_ms=...; lin_free=...; ticks=...` и раз в 10 с
  дописывает. Это сразу покажет, крутится ли main (beat растёт), стоит ли
  render thread в `wait` или в `C3D_FrameBegin`/`frameEnd`/`update`.
- Дополнительно раз в 1 с писать в `g3og.log` (с flush) строку-пульс:
  `rtrace: hb main_frame=%u main_stage=%s render_done=%llu render_seq=%llu
  render_stage=%s render_last_ms=%.1f lin=%u`. Даже если stdio-буфер не
  заполнится, heartbeat будет виден.

### 4.4. Флаг принудительного синхронного рендера

Добавить (временно/навсегда как аварийный fallback) возможность отключить
параллельный рендер без пересборки:

- в `debug.txt` (читается в `main.cpp:240-302`) добавить слово, например
  `syncrender`, выставляющее `PortEngine::setParallelRenderEnabled(false)`
  (или поле в `OpenGothicConfig`/`g3::Settings`), либо проверять файл
  `sdmc:/3ds/gothic3ds/render_sync.flag` в `OpenGothicRuntime::start`;
- в `Impl::renderAsync` при `!parallelRenderEnabled` идти по существующей
  синхронной ветке:
  ```cpp
  if (renderThreadDisabled || !parallelRenderEnabled) {
    buildSnapshot(0, frameId, g, *w, *cam, *session);
    return renderFrameNow(renderFrames[0], renderUi[0], frameId);
  }
  ```
- также привязать `startRenderThread` к результату `probeParallelCores()`:
  если probe вернул `parallel=0`, не пытаться создавать render thread
  (сейчас probe только логируется, а `startRenderThread` всё равно пробует
  `threadCreate`).

Прогон с `syncrender` в Azahar на Island 2.0:
- если доходит до `run: frame 120` и кадры меняются — проблема именно в
  параллельном контуре (H4/H5/H1), а не в 2.0-контенте/main tick;
- если тоже замирает на первом кадре — копать `tick`/`buildSnapshot`/2.0
  Legacy-ассеты (H3/H7).

---

## 5. Минимальный план исправления

Порядок: сначала диагностика/безопасный fallback, затем замена примитивов
синхронизации, затем устранение конкретной причины по результату трассы.

### Шаг 1. Безопасный fallback и защита от зависания (низкий риск)

1. Флаг `parallelRenderEnabled` (по умолчанию можно оставить `true` для
   консоли/после проверки, но для отладки Azahar — `false`; либо отдельный
   `syncrender` в `debug.txt`).
2. Таймаут ожидания в `renderAsync`: если `renderDone` не меняется дольше
   `kRenderTimeoutMs` (например, 3000 мс; на старте первый кадр может быть
   дольше, поэтому таймаут считать после первого завершённого кадра или 10 с
   для первого), записать `render: timeout N=... done=... ready=... stage=...`
   с `fflush` и не ждать бесконечно. Для production-режима: пометить
   `renderFailed`/`renderThreadDisabled` и завершить/перезапустить кадр
   синхронно **только если render thread не держит `gApiLock`**; надёжнее —
   не входить в параллельный режим без успешного self-test (см. шаг 3).
3. Убедиться, что `trimMemory()`, `applySettings()`, `openMenu()` и любые
   main-вызовы `g3::gfx::*` не выполняются одновременно с render thread:
   - `trimMemory()` и `releaseDestroyed()` — либо останавливать render thread,
     либо выполнять только в main-потоке при `renderDone == renderSeq`
     (рендер-поток спит) под `gApiLock`;
   - `applySettings()` при открытом меню — не трогать `legacy`/`g3::gfx` из
     main, пока render thread активен (передавать настройки в снимок или
     останавливать поток);
   - `showPanel`/`GSPGPU_FlushDataCache` — либо под общей `LightLock`
     `gGspLock` вместе с GSP-вызовами `gfx_c3d`, либо выполнять в конце кадра
     на render thread; это исключит конкурентные GSP-запросы с двух ядер.
4. Не вызывать `Resources::resetRecycled` из render thread, если можно
   перенести его в main `buildSnapshot` (под `gApiLock` или до submit
   снимка), либо оставить, но убедиться, что main не вызывает
   `Resources::recycle`/`unloadAll` в это время. Проверить порядок блокировок
   `gApiLock → recycledSync` и `Resources::sync → gApiLock`: при возможности
   убрать `gApiLock` из-под `Resources::sync` (сначала подготовить ресурсы,
   потом брать gfx-lock).

### Шаг 2. Замена handshake на простые примитивы libctru (устраняет H1 и даёт управляемые таймауты)

Заменить `std::mutex renderMutex` + `std::condition_variable renderCv` в
`og_runtime.cpp` на `LightLock` + `volatile`/`std::atomic` флаги +
`svcSleepThread(1000)` (или `LightEvent`). Вариант с polling-флагами проще
всего проверить: именно `svcSleepThread` + volatile-флаги уже работают в
`coreProbeThread` на core 2 в Azahar.

Псевдокод:

```cpp
#ifdef __3DS__
LightLock renderLock = 1;
volatile bool renderReady = false;
volatile bool renderQuit = false;
volatile bool renderFailed = false;
volatile int  renderPendingIdx = 0;
volatile uint8_t renderPendingFrameId = 0;
volatile uint64_t renderPendingSeq = 0;
volatile uint64_t renderSeq = 0;
volatile uint64_t renderDone = 0;
volatile float renderLastFrameMs = 0.f;
#endif

bool startRenderThread() {
  LightLock_Lock(&renderLock);
  if (renderThreadRunning) { LightLock_Unlock(&renderLock); return true; }
  if (renderThreadDisabled) { LightLock_Unlock(&renderLock); return false; }
  renderQuit = renderReady = renderFailed = false;
  renderSeq = renderDone = 0;
  // ... threadCreate core2 / core1 fallback ...
  if (ok) { renderThreadRunning = true; LightLock_Unlock(&renderLock); return true; }
  LightLock_Unlock(&renderLock);
  return false;
}

void renderThreadMain() {
  ogTrace("render: thread enter");
  for (;;) {
    int idx = 0; uint64_t seq = 0; uint8_t fid = 0;
    for (;;) {
      LightLock_Lock(&renderLock);
      if (renderQuit) { LightLock_Unlock(&renderLock); ogTrace("render: quit"); return; }
      if (renderReady) {
        idx = renderPendingIdx; seq = renderPendingSeq; fid = renderPendingFrameId;
        renderReady = false;
        LightLock_Unlock(&renderLock);
        break;
      }
      LightLock_Unlock(&renderLock);
      svcSleepThread(1000); // 1 us; проверено на core 2 в probe
    }
    ogTrace("render: frame %llu begin idx=%d", (unsigned long long)seq, idx);
    const bool ok = renderFrameNow(renderFrames[idx], renderUi[idx], fid);
    LightLock_Lock(&renderLock);
    if (!ok) renderFailed = true;
    renderDone = seq + 1;
    LightLock_Unlock(&renderLock);
    ogTrace("render: frame %llu end ok=%d done=%llu",
            (unsigned long long)seq, int(ok), (unsigned long long)(seq + 1));
    if (!ok) return;
  }
}

bool renderAsync(uint8_t frameId) {
  // ... active/loading/world checks ...
  if (!renderThreadRunning) {
    if (renderThreadDisabled || !parallelRenderEnabled) {
      buildSnapshot(0, frameId, g, *w, *cam, *session);
      return renderFrameNow(renderFrames[0], renderUi[0], frameId);
    }
    if (!startRenderThread()) {
      buildSnapshot(0, frameId, g, *w, *cam, *session);
      return renderFrameNow(renderFrames[0], renderUi[0], frameId);
    }
  }
  uint64_t N;
  LightLock_Lock(&renderLock);
  if (renderFailed) { LightLock_Unlock(&renderLock); return false; }
  N = renderSeq;
  LightLock_Unlock(&renderLock);

  const int idx = int(N & 1);
  buildSnapshot(idx, frameId, g, *w, *cam, *session);

  const uint64_t t0 = g3::sys::timeMs();
  for (;;) {
    bool done = false, failed = false;
    LightLock_Lock(&renderLock);
    done = renderDone >= N;
    failed = renderFailed;
    LightLock_Unlock(&renderLock);
    if (done || failed) break;
    const uint64_t waited = g3::sys::timeMs() - t0;
    if (waited > kRenderWaitTimeoutMs) {
      ogTrace("render: TIMEOUT N=%llu done=%llu ready=%d stage=%s",
              (unsigned long long)N, (unsigned long long)renderDone,
              int(renderReady), gOgRenderStage);
      // fallback/exit policy; не делать threadJoin, если поток мог зависнуть
      return false; // или остановить игру с диагностикой
    }
    svcSleepThread(1000);
  }
  LightLock_Lock(&renderLock);
  if (renderFailed) { LightLock_Unlock(&renderLock); return false; }
  renderPendingIdx = idx;
  renderPendingSeq = N;
  renderPendingFrameId = frameId;
  renderReady = true;
  renderSeq = N + 1;
  LightLock_Unlock(&renderLock);
  return true;
}
```

Замечания:

- `buildSnapshot` больше не должен брать `renderMutex` для чтения
  `renderLastFrameMs` (использовать `LightLock` или `std::atomic<float>`);
- `stopRenderThread`: под `LightLock` ставить `renderQuit = true`, затем
  `threadJoin` (если поток не завис; в аварийном случае не join-ить
  заблокированный поток, а писать диагностику);
- при желании вместо `svcSleepThread(1000)` использовать `LightEvent`
  (`renderWake`/`renderDoneEvent`, `RESET_ONESHOT`) — но polling-вариант
  проще и не требует проверки поведения событий на core 2;
- если `std::mutex`/cv окажутся исправны, замена всё равно не ухудшит
  поведение (латентность 1 мкс на кадр ~0.001% при 16 мс).

### Шаг 3. Если трасса покажет, что виснет Citro3D/GSP на core 2

Признаки: `render: frame N begin` есть, после него нет `gfx: frameBegin
enter`/`gfx: C3D_FrameBegin ret` или нет `gfx: after C3D_FrameEnd`; при этом
main стоит в `render: wait start`/`main: render submitted`, а на синхронном
режиме всё работает.

Тогда:

1. Проверить, что `C3D_FrameBegin(0)`/`C3D_FrameEnd(0)` и
   `GSPGPU_FlushDataCache` вообще можно вызывать с core 2 в Azahar LLE (и на
   реальной New 3DS): добавить лог до/после каждого вызова C3D/GSP и
   self-test на старте:
   - после `probeParallelCores()` запустить на core 2 короткий поток, который
     вызывает `C3D_FrameBegin(0)`/`C3D_FrameEnd(GX_CMDLIST_FLUSH)` (или
     `g3::gfx` пустой кадр) и сигналит флаг; main ждёт с таймаутом 1–2 с.
   - Если self-test не проходит — `parallelRenderEnabled = false` навсегда
     для этой платформы/эмулятора, без попыток использовать core 2 для
     Citro3D.
2. Если self-test проходит, а зависает только второй кадр, проверить
   `frameBeginSynced()`: временно всегда вызывать `C3D_FrameSync()` (или
   наоборот, не вызывать `C3D_FrameBegin(0)` с ожиданием, использовать
   `C3D_FRAME_NONBLOCK` + отдельный `C3D_FrameSync`/таймаут) и логировать
   `C3D_FrameCounter(0/1)`, `gxCmdQueue` состояние; проверить, не теряется ли
   событие P3D/VBlank из-за конкуренции с main/GSP.
3. Проверить сериализацию GSP-вызовов: ввести `LightLock gGspLock` и брать
   его вокруг `GSPGPU_FlushDataCache` в `showPanel` и вокруг GSP/C3D-вызовов
   в `gfx_c3d` (или временно не вызывать `showPanel`/`GSPGPU_FlushDataCache`
   из main во время активного render thread).
4. Если проблема подтверждена как «Citro3D/GSP нельзя вызывать с core 2»:
   - **Безопасный fallback (минимальный):** по умолчанию синхронный рендер
     (`renderThreadDisabled = true`/`parallelRenderEnabled=false`), как в
     проверенном 1.2.11; параллельный режим — только явным флагом после
     self-test на конкретной платформе/консоли.
   - **Правильная параллельная архитектура (больше работы):** оставить все
     вызовы Citro3D/GSP/`g3::gfx` на main-потоке, а на core 2 вынести только
     CPU-часть: `legacy->capture`/подготовку снимка, расчёт матриц скининга,
     предзагрузку чанков/моделей без GPU-вызовов (или чтение `legacy.pak`),
     с явной передачей результата через двойной буфер и `LightLock`-флаги.
     Это сохранит выигрыш, если узкое место — CPU-загрузка/подготовка, и
     исключит Citro3D с core 2.
   - Проверить также fallback на core 1 (`APT_SetAppCpuTimeLimit(50)`):
     если на core 1 Citro3D работает, а на core 2 нет — это укажет на
     особенность эмуляции/планировщика core 2, а не на Citro3D вообще.

---

## 6. Что и как проверять

### В Azahar (после сборки патча, не в этой задаче)

1. **Синхронный контроль:** `debug.txt` с `syncrender` (или флаг) + Island
   2.0 с предзаполненным кэшем VFS. Ожидание: `run: frame 0…120`, меняющиеся
   скриншоты, `run.perf` с FPS ~как у 1.2.11. Это отделяет проблему
   render thread от контента/`tick`.
2. **Параллельный режим с `renderlog`:** смотреть `g3og.log` (с flush) и
   `hang.txt`:
   - `main: before/after tick` — растёт ли `mainBeat` при зависании;
   - `render: wait enter/wake` и `render: frame N begin/end` — доходит ли
     render thread до кадра 1, 2, 120;
   - `gfx: C3D_FrameBegin ret`, `gfx: after C3D_FrameEnd` — если стоит до
     `ret`/после `before C3D_FrameEnd`, это H4.1 (Citro3D/GSP/core 2);
   - `render: frame N begin` без `gfx: frameBegin enter` — зависание в
     `apiLock`/`Resources::resetRecycled`/`legacy->update`;
   - `main: wait start` без `main: wait done` и `render: frame N end` —
     ожидание завершения кадра.
3. **После исправления handshake:** убедиться, что `renderDone`/`renderSeq`
   идут 1,2,3… без таймаутов, `run: frame 120` есть, скриншоты различаются,
   `0 FPS` сменяется на реальный FPS.
4. **Регрессии:** 1.2.11 (Mainland), G1/G2 (если есть сборки/данные) в
   Azahar с `syncrender` и с параллельным режимом; проверить
   `quickSave`/`quickLoad`, открытие/закрытие меню (`START`), смену настроек
   в меню, `trimMemory` (много кадров, нехватка linear), выход по
   `START+SELECT`.
5. **Замер выигрыша:** сравнить `run.perf`/`run.perf2` для sync vs parallel:
   `tick`, `render`, `bottom`, `interval`, `fps`, `gpu`; в параллельном
   режиме `interval` должен быть ближе к `max(tick, render)`, а не к
   `tick + render`; проверить, что нет пропусков/дропов кадров и
   `renderFrameNow` реально перекрывается с `tick` (по временным меткам
   `rtrace`/`legacy update`/`main tick`). Если выигрыша нет или появляются
   пропуски — оставить синхронный режим.

### На реальной New 3DS / в CIA

- Повторить тот же прогон с `renderlog` (логи на SD, не в Azahar);
- проверить, что `core 2` + Citro3D/GSP не дают зависания на железе (если на
  железе работает, а в Azahar нет — это особенность Azahar LLE/планировщика,
  для эмулятора можно оставить синхронный fallback или диагностировать
  конкретный SVC/GSP-вызов);
- проверить память: при стеке `0x30000`/`0x80000` и linear heap после
  загрузки Island 2.0 (`lin=11 042 432` после preload) запас ~10 МБ; если
  увеличивать стек, следить за `lin`/`alloc: fail`.

---

## 7. Риски и совместимость

- **1.2.11 / G1 / G2:** все они используют тот же `renderAsync` при активном
  Legacy-рендерере. Любая замена handshake или `gApiLock`/GSP-сериализации
  затрагивает их напрямую. Синхронный путь — известный рабочий baseline
  (`run: frame 120` в Azahar), поэтому безопасный дефолт для 1.2.11/G1/G2 —
  синхронный рендер; параллельный режим включать только после проверки на
  конкретной платформе/консоли и с таймаутом/fallback.
- **OpenGothic `Workers`:** на 3DS они отключены; не включать их заодно с
  render thread без отдельной проверки (комментарий в `workers.cpp`
  фиксирует прошлые падения из-за гонок с VM/коллизиями/аллокатором).
- **`trimMemory()`/`releaseDestroyed()`/`applySettings()`:** сейчас есть
  потенциальные гонки с render thread; их надо закрыть до включения
  параллельного режима по умолчанию (остановка render thread или выполнение
  в безопасной точке под `gApiLock`).
- **`C3D_FrameEnd(0)`** в overlapped-пути делает `GSPGPU_FlushDataCache` всего
  linear heap на каждом кадре (это особенность citro3d при `flags=0`); на
  реальной консоли это может быть дорого, в Azahar — проверка диапазона.
  Не путать с причиной зависания, но при профилировании учитывать.
- **Отсутствие flush в `ogLog3ds`:** после исправления стоит либо добавить
  `run: frame ` в список сброса (или периодический flush по времени/счётчику),
  либо в тестовых сборках писать `run.perf`/`run: frame` без буферизации —
  иначе smoke-тесты по логу снова будут «слепыми».

---

## 8. Ссылки на ключевые места кода

- `port/opengothic/src/og_runtime.cpp`: `ogLog3ds` 85–120; состояние render
  thread 900–918; `coreProbeThread`/`probeParallelCores` 923–974;
  `startRenderThread` 2123–2169; `stopRenderThread` 2171–2193;
  `renderThreadMain` 2195–2218; `renderFrameNow` 2220–2336;
  `buildSnapshot` 2338–2408; `renderAsync` 2410–2454; `updateBottomScreen`
  2864–2878; `tick` 3089+.
- `platform/3ds/main.cpp`: `showPanel` 451–471; `runOpenGothic3ds` 536–887
  (главный цикл 631–877); `watchdogMain`/`watchdogStart` 306–359 (только
  legacy-ветка).
- `platform/3ds/gfx_c3d.cpp`: `gApiLock`/`ApiGuard` 52–60; `releaseDestroyed`
  1029–1042; `frameBeginSynced` 1348–1373; `frameBegin` 1444–1479;
  `uiDraw` 2600–2655; `frameEnd` 2683–2741.
- `port/opengothic/src/og_legacy.cpp`: `Impl::configure` 402–411;
  `LegacyScene::update` 544–562; `LegacyScene::capture` 766–857;
  `drawCharacters(snapshot)` 859–936; `drawObjects(snapshot)` 938–968.
- `port/opengothic/3ds/resources.cpp`: `resetRecycled`/`recycle` 1526–1584;
  `port/opengothic/3ds/utils/workers.cpp`: однопоточный режим 74–115, 167–213.
- `third_party/OpenGothic/lib/Tempest/Engine/utility/log.cpp`: `Log::flush`
  30–75 (вывод в `std::cerr` до callback).
- `platform/3ds/sys_3ds.cpp`: `LightLock`/`LightEvent`/`threadCreate` на core 2
  1–99.
- Тулчейн: `/home/vasya/devkitpro/devkitARM/arm-none-eabi/lib/armv6k/fpu/
  libsysbase.a` (`pthread.o`, `syscall_support.o`), `libctru.a`
  (`syscalls.o`, `synchronization.o`, `thread.o`, `gspgpu.o`, `gxqueue.o`),
  `libstdc++.a` (`condition_variable.o`); `build-3ds/gothic3ds.map`
  (TLS/`__aeabi_read_tp`, `__syscall_*`).
