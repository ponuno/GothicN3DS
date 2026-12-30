# Archolos 2.0 Mainland: зависание диалога Йорна и планировщик NPC

Дата проверки: 22.12.2026, 04:28–05:00 (локальное время).
Репозиторий: `C:\gothic3ds`. Коммиты не делались, `third_party/OpenGothic`
не изменялся.

## Краткий итог

- **Причина «зависания» на реплике Йорна** — не deadlock и не нехватка
  памяти. В `WorldObjects::tick` каждый кадр тикали все **2275 NPC** Mainland
  2.0 (и 1980 NPC Mainland 1.2.11). На Azahar это давало `tick` 3–9 с на
  кадр (0.1–0.3 FPS). При этом `dlgCurTime` в `PortUi::dlgTick` уменьшается
  на `dt`, который в runtime ограничен 50 мс, поэтому реплика длительностью
  1.2–4 с требовала десятков кадров и **минут реального времени**. Внешне
  игра застревала на `Jorn / Looks like we're getting close.` с 0 FPS.
- **Исправление**: в `WorldObjects::tick` для миров с `npcArr.size() > 1500`
  добавлена ротация удалённых NPC — окно **8 NPC на тик** для персонажей
  дальше 80 м. Герой, собеседники, партия, цели/атака/диалог и все NPC в
  радиусе 80 м тикают каждый кадр, как раньше; остальные обновляются по
  кругу (полный обход 2275 NPC ≈ 285 тиков ≈ 14 с игрового времени).
- **Mainland 2.0 в Azahar** (`run_jorn2`, 3DSX `71F6B74B...`):
  `runtime.start ok npcs=2275` → `run: frame 120` за **150 431 мс**
  игрового времени, **8.46 FPS**, `avgTick=112.91 мс`, `worst=259 мс`,
  `lin=3 447 040` Б, `alloc: fail`/`bad_alloc` — **0**. Диалог Йорна прошёл
  3 реплики: `DIA_Jorn_Q101_Hello_01_01` → `DIA_Jorn_Q101_Hello_15_02` →
  `DIA_Jorn_Q101_Hello_01_03`; на скриншотах видны именно
  «Looks like we're getting close.» и следующий ответ Марвина
  «How do you know?».
- **Mainland 1.2.11 в Azahar** (`run_1211_jorn2`, тот же 3DSX):
  `runtime.start ok npcs=1980` → `run: frame 120`, **10.29 FPS**,
  `avgTick=92.12 мс`, `worst=225 мс`, `alloc: fail` — **0**. До исправления
  `tick` на 1.2.11 составлял 3.8–7.2 с на кадр.
- **Host-тесты и смоуки** после финальной правки: `ctest` 8/8 Passed,
  `test_og_script` new **811/0**, old **423/0**, host-смоук Mainland 2.0
  `npcs=2275`, 1.2.11 `npcs=1980`.
- **SD восстановлен** из `backup_sd_20261222_memfix_013040`:
  `VERIFY ok=2594 missing=0 mismatches=0 extra=0 total_files=2594`,
  `gothic3ds.3dsx` на SD — старый 1.2.11 (`815E8BB3...`).
- **Финальные артефакты пересобраны**: `gothic3ds.3dsx`,
  `gothic3ds.elf`, `gothic3ds.cia` (exheader проверен: L2/804/core2).

## 1. Что изменено

### `port/opengothic/3ds/world/worldobjects.h`

Добавлен курсор ротации:

```cpp
size_t farCursor = 0;
```

### `port/opengothic/3ds/world/worldobjects.cpp`

В `WorldObjects::tick` под `#ifdef __3DS__`:

```cpp
const bool sliceFar = pl && npcArr.size()>1500;
constexpr size_t farWindow = 8;
const size_t firstFar = farCursor;
const size_t farEnd = (firstFar + farWindow) % npcArr.size();
if(sliceFar)
  farCursor = farEnd;
const bool dialog = sliceFar && owner.isInDialog();
const int partyAivar = (owner.gameSession().version().game == 1) ? 36 : 15;
```

В цикле по NPC удалённые персонажи пропускаются, если они не связаны
(`linked`), не в диалоге/атаке/цели, не в партии и не входят в текущее
окно:

```cpp
if(sliceFar && pl!=&npc && plD2>8000.f*8000.f && !linked &&
   !npc.isTalk() && !npc.isAttack() && !npc.target() &&
   !(partyAivar < zenkit::INpc::aivar_count && npc.handle().aivar[partyAivar] != 0) &&
   !(dialog && Gothic::inst().isNpcInDialog(npc)) &&
   !(farEnd > firstFar ? (i>=firstFar && i<farEnd) : (i>=firstFar || i<farEnd))) {
  ++skipped;
  continue;
  }
```

Почему так:

- порог 80 м с запасом перекрывает дальность отрисовки NPC в Legacy-рендере
  (~33 м), поэтому видимые и ближайшие персонажи не замирают;
- партия проверяется по правильному `aivar` для версии игры: 36 для
  G1/1.2.11 (`game == 1`) и 15 для 2.0 (`game == 2`);
- окно 8 на тик — компромисс: `farWindow=16` давал 5.07 FPS
  (`avgTick=191 мс`), `farWindow=8` — 8.46 FPS (`avgTick=113 мс`);
- условие `npcArr.size() > 1500` не затрагивает Gothic 1/2 и малые миры
  (Silvermine/Island/ULFZACKE), но включает Mainland 2.0 и Mainland 1.2.11;
- логика `bubble`/`dormant` не удалялась; ротация работает до неё и
  использует тот же счётчик `skipped`.

### `port/opengothic/src/og_ui.cpp`

В `PortUi::Impl::dlgOutput` добавлена диагностика для проверки, что реплики
действительно сменяются:

```cpp
ogDiag("dialog: output npc=%d key=%.*s duration=%u", int(npc.handle().id),
       int(msg.size()), msg.data(), unsigned(dur));
```

## 2. Результаты в Azahar

### 2.0 Mainland, production-пак и collision 2.0

Лог: `azahar20\run_jorn2\g3og.log`
(`C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\run_jorn2\`).

Ключевые строки:

```text
[111835] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[134894] run: frame 1 ... tick=579292 ... fps=0.04 avgTick=579.00
[136116] legacy frame 5 chunks=25/7094 drawn=15 draws=136 tris=47276 ... res=2591058 fail=0
[136607] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[141505] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[144703] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[150431] run: frame 120 dt=67 tick=46136 render=3986 ... fps=8.46 worst=259 avgTick=112.91
         lin=3447040 meshB=1707944 texB=1475136 clusters=11/7094 tris=30356
```

Память и стабильность:

- `mem legacy after tick 1`: `lin=6 749 184/16 871 424`, `used=98 252 096`,
  `free=1 886 912`, `live=5 594 183`;
- в процессе до frame 120 `lin` держится ~3.4–4.9 МБ, `alloc: fail` и
  `bad_alloc` отсутствуют;
- Legacy загружает 25 чанков из 7094, рисует 15; `fail=0`, `res=2 591 058`.

Сравнение окон ротации (оба прогона с одинаковым 3DSX-кодом, отличается
только `farWindow`):

| Прогон | `farWindow` | `avgTick` | FPS | `run: frame 120` |
|---|---:|---:|---:|---:|
| `run_jorn1` | 16 | 191.23 мс | 5.07 | да |
| `run_jorn2` | 8 | 112.91 мс | 8.46 | да |

Скриншоты сцены диалога:
- `azahar20\run_jorn1\shot_d1.png` — Jorn, «Looks like we're getting close.»;
- `azahar20\run_jorn1\shot_d2.png` — Marvin, «How do you know?»;
- `azahar20\run_jorn2\shot_d1.png`, `shot_d2.png` — те же реплики на
  финальной сборке.

### 1.2.11 Mainland, регрессия

Лог: `azahar20\run_1211_jorn2\g3og_regress1211e.log`
(монитор: `monitor_regress1211e.txt`).

```text
[86445]  run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=1980 hero=1
[103703] run: frame 1 ... tick=180952 ... avgTick=180.00
[115748] run: frame 120 dt=143 tick=138756 render=3710 ... fps=10.29 worst=225 avgTick=92.12
         lin=7181824 meshB=3036342 texB=2278656 clusters=35/6935 tris=21714
```

Монитор: `result=frames_ok elapsed=290.7s maxFrame=120`, `alloc: fail` — 0.
Для сравнения, до включения ротации для 1.2.11 кадры 2–3 имели
`tick=7 254 850` и `tick=1 453 401` мкс (0.14–0.26 FPS).

## 3. Host-проверки после финальной правки

Сборка/тесты в `finalhost` (`jorn.ps1`, лог `finalhost\jorn_run_final2.log`):

| Проверка | Результат |
|---|---|
| `ctest` (audio_bake, media_bake, script, opengothic_script, opengothic_backend, opengothic_pica, zen_import, frames) | **8/8 Passed** |
| `test_og_script` new `arch_dat/GOTHIC.DAT` | **811 checks, 0 failures** |
| `test_og_script` old `arch_dat_old/GOTHIC.DAT` | **423 checks, 0 failures** |
| host-смоук 2.0 Mainland | exit 0, `npcs=2275 hero=yes`, PNG nonblack=94141 |
| host-смоук 1.2.11 Mainland | exit 0, `npcs=1980 hero=yes`, PNG nonblack=94481 |

## 4. SD и финальные артефакты

Восстановление SD (`restore_sd_prod.ps1`):

```text
backup=C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\backup_sd_20261222_memfix_013040
VERIFY ok=2594 missing=0 mismatches=0 extra=0 total_files=2594
gothic3ds.3dsx на SD: 5 295 936 Б, SHA-256 815E8BB3768532259DEFF5EC8BC57B6F1E7097FD81A9EC71682EE41DE0F0091E
```

Финальная сборка (`C:\gothic3ds`):

| Файл | Размер, Б | SHA-256 |
|---|---:|---|
| `gothic3ds.3dsx` | 6 026 992 | `71F6B74BB2F7A393D206F60D907F5FF37089E0D164B62E3DDEE77DE4C8EAF8F8` |
| `gothic3ds.elf` | 345 692 692 | `84878EADD97162604E7E17823131058B08982DC60006B28DA5B1D16A07457851` |
| `gothic3ds.cia` | 3 620 288 | `A17B42AA9FC5F9602E443A7E1839FA6AA37D31A60EDFFDA721C4BDFC212F6568` |

`make cia` подтвердил exheader:

```text
CIA exheader ACI: L2=1 804MHz=1 core2=1 sysmodeExt=2 prio=0x30
CIA exheader AccessDesc: L2=1 804MHz=1 core2=1 sysmodeExt=2 prio=0x18
```

## 5. Ограничения

- Удалённые NPC дальше 80 м обновляются по кругу, а не каждый кадр; полный
  обход 2275 NPC занимает ≈285 тиков (≈14 с игрового времени при `dt=50 мс`).
  Для фоновых NPC вне зоны отрисовки это приемлемо; при необходимости
  `farWindow` можно поднять до 12–16 ценой FPS.
- Проверка выполнена в Azahar (эмулятор) на production-паках и collision
  кэшах 2.0; на реальной New 3DS/CIA финальная сборка ещё не запускалась.
- Host-сборка не исполняет `#ifdef __3DS__`-ветки планировщика; поведение
  ротации проверено только в Azahar-прогонах.
