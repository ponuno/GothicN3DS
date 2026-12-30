# Archolos 2.0: production-бейк `legacy.pak` (Mainland + Island, без звуков)

Дата: 22.12.2026. Репозиторий: `C:\gothic3ds`.

Работа выполнена без изменения исходного кода репозитория и без коммитов.
Использовался уже собранный `C:\gothic3ds\build-imp\g3ds-bake.exe` (mtime
21.12.2026 21:51:45). Сборка 3DS, Azahar и `build-3ds\gothic3ds.3dsx` не
запускались и не трогались. Все временные файлы и готовый пак лежат в
`C:\Users\vasya\AppData\Local\Temp\opencode\lod20\`.

## 0. Краткий итог

- **Готовый production-пак:**
  `C:\Users\vasya\AppData\Local\Temp\opencode\lod20\legacy20_prod.pak`
  - размер: **453 714 219 байт (432.70 MiB / 453.71 MB)**;
  - entries: **45 561**;
  - миров: **2** (`world/archolos_mainland`, `world/archolos_island`), старт —
    `archolos_mainland`;
  - звуковых записей `ASSET_SOUND`: **0** (`--no-sound` сработал);
  - время бейка: **417.3 с** (wall 418 с, ~7 мин), пик Working Set:
    **8127.3 МБ**;
  - SHA-256:
    `1354DC47E5501B37B9A2515DA24B17B8909371C5C39466912EA9AD42D95070A3`.
- Бейк завершился успешно с первой попытки: лог заканчивается строкой
  `wrote ...legacy20_prod.pak: 2 worlds, 45561 entries in 417.3 s`,
  `legacy20_prod.err` — 0 байт, фоновый wrapper завершился с кодом 0.
  (В `legacy20_prod.log.summary` поле `exit=` пустое — та же особенность
  PowerShell `Start-Process -PassThru`, что и в прошлом отчёте.)
- По сравнению с тестовым `bakecheck\new_mainland_scripts.pak` (608 292 496 Б,
  580.11 MiB, только Mainland, со звуком) новый пак **меньше на
  154 578 277 Б (147.44 MiB, −25.4 %)** и при этом содержит **оба мира**
  (Mainland + Island). Против `lod20\mainland_lod.pak` (626 523 231 Б,
  597.50 MiB, только Mainland, со звуком) — меньше на **172 809 012 Б
  (164.80 MiB)** за счёт `--no-sound` и отказа от `--lod/--npc-lod/--simplify`.
- Общие ассеты Mainland/Island не задублированы: 45 561 уникальных имён,
  **0 дублей**; моделей 11 066 (= 8 120 baseline Mainland + 2 946
  npc-импосторов), тогда как у Island в отдельном паке было 7 838 моделей,
  т.е. Island не добавил ни одной новой модели; 2 956 looks / 2 955 моделей
  жителей — столько же, сколько у одного Mainland.

## 1. Команда

Запуск: `lod20\run_legacy20_prod.ps1` (фоново, с мониторингом пикового
Working Set, лог в `lod20\legacy20_prod.log`, stderr в
`lod20\legacy20_prod.err`).

```powershell
$env:PATH = "C:\msys64\ucrt64\bin;" + $env:PATH
C:\gothic3ds\build-imp\g3ds-bake.exe world `
  --game "C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana" `
  --mod-all `
  -o "C:\Users\vasya\AppData\Local\Temp\opencode\lod20\legacy20_prod.pak" `
  --no-script-check --no-voices --no-video --no-follow --no-sound `
  --zen "ARCHOLOS_MAINLAND.ZEN" --zen "ARCHOLOS_ISLAND.ZEN" `
  --wind --water-grid 2 --water-clear `
  --impostor --impostor-world --npc-impostor
```

Проверка по `tools/bake/main.cpp` и `windows/launcher.cpp`:
- `--no-follow` только выключает автоматическое добавление миров из порталов
  (`if (follow) ...levels.push_back(...)`); все явно переданные `--zen`
  всё равно обрабатываются в одном запуске (`for levels` → `worlds.push_back`),
  поэтому оба мира попадают в один `legacy.pak`.
- `--no-sound` выставляет `opt.soundRate = 0`; `ASSET_SOUND` не пишутся.
- `--no-voices`/`--no-video` отключают голоса и видео (видео — отдельный
  `video.pak`); `--no-script-check` пропускает только reference-check скриптов,
  сами скрипты собираются.
- Не включались: `--lod`, `--simplify`, `--npc-lod`, `--far-lod`, `--vis`,
  `--grass`, `--lights`, `--sun-shadow`, `--ao`, `--max-tex 256`.
  `--max-tex` остался дефолтным (128), как в baseline/старом 1.2.11.
- `--wind --water-grid 2 --water-clear` включены, как в рекомендуемой команде
  `docs/ARCHOLOS2_LEGACY_BAKE_OPTIONS_RU.md` (паритет со старым 1.2.11 по
  `--wind`; сетка воды 2 и прозрачная вода — штатные Recommended-опции).
- `--no-sound` добавлен к рекомендованной команде, как требует задача:
  на 3DS OpenGothic эффекты читаются через VFS `data.pak`, голоса — из
  `speech*.pak`, музыка — из `music.pak`, а `ASSET_SOUND` в `legacy.pak` нужен
  только старому собственному движку.

## 2. Результаты бейка

Файлы в `lod20\`:
- `legacy20_prod.pak` — 453 714 219 Б (432.70 MiB);
- `legacy20_prod.log` — 185 644 Б;
- `legacy20_prod.err` — 0 Б;
- `legacy20_prod.log.summary` — `exit= elapsed_sec=418 peak_working_set_mb=8127.3`;
- `prod_report.txt` — вывод `g3ds-bake info legacy20_prod.pak` (exit 0);
- `validate_prod.py` — проверка таблицы/имён пака.

Ключевые строки лога:

```text
water fx (archolos_mainland): 844 shore tiles; ...
water fx (archolos_island): 80 shore tiles; ...
2D world impostors (--impostor-world, archolos_mainland): 395 of 2257 cells, 270188 -> 3160 triangles (1.2%), 395 textures
2D world impostors (--impostor-world, archolos_island): 32 of 57 cells, 30400 -> 256 triangles (0.8%), 32 textures
2D impostors (--impostor): 13804 objects, 583 textures, 2317757 full triangles -> 113592 billboard triangles (4.9%), drawn as the far LOD
2D character impostors (--npc-impostor): 2948 looks, 2946 billboard models, 2946 textures (from 3870301 triangles of the standing pose)
inhabitants: 2276 characters with 2956 different looks; models for 2955 of them (4751 characters): 88 skeletons with 7123 animations, 827 bodies, 2640 heads; 1894143 triangles, 3110 textures, 22.96 MB of models, 155.05 MB of animations and 26.16 MB of textures
wind: 9537457 corners sway, 222 world materials marked
wind: 14604 corners sway, 5 world materials marked
textures: 2072 baked (828 cut-out), max edge 128, 6.0% of the source texels kept, 0 missing
size: chunks 405.29 MB (254.01 MB packed), textures 21.93 MB (16.26 MB packed)
wrote C:\Users\vasya\AppData\Local\Temp\opencode\lod20\legacy20_prod.pak: 2 worlds, 45561 entries in 417.3 s
```

`g3ds-bake info` (exit 0) — фактические секции:

| Тип | entries | raw, MiB | packed, MiB |
|---|---:|---:|---:|
| chunk | 7 861 | 405.29 | 254.01 |
| clip | 15 820 | 167.58 | 80.71 |
| texture | 8 773 | 60.60 | 46.88 |
| model | 11 066 | 31.82 | 24.71 |
| meta | 1 877 | 36.66 | 12.55 |
| script | 5 | 25.34 | 8.86 |
| blob (прочее) | 157 | 3.99 | 2.46 |
| world (`ASSET_WORLD`) | 2 | 0.35 | 0.23 |
| **sound (`ASSET_SOUND`)** | **0** | **0** | **0** |
| **итого** | **45 561** | — | **453.71 MB (432.70 MiB)** |

(`g3ds-bake info` печатает `ASSET_SOUND` внутри `blob`, поэтому звук проверен
отдельно разбором `PakEntry.type`: записей типа 8 нет.)

## 3. Проверки содержимого

1. **Оба мира в паке.** Записи `ASSET_WORLD`: `world/archolos_mainland`
   (338 002 Б raw / 220 315 Б packed) и `world/archolos_island`
   (34 163 Б raw / 19 149 Б packed). `info` печатает
   `start world: archolos_mainland` и секции `== world 'archolos_mainland'`,
   `== world 'archolos_island'`. Чанков 7 861 = 7 094 (Mainland) + 767 (Island);
   чанки обеих карт (`world/archolos_mainland/*`, `world/archolos_island/*`)
   присутствуют.
2. **Звука нет.** `pakinspect.py`: тип `sound` отсутствует (n=0); префикса
   `sfx/` нет. `--no-sound` сработал, в отличие от baseline/`mainland_lod`, где
   2 179 записей `ASSET_SOUND` занимали 185.81 MiB.
3. **Модели/жители/UI/скрипты на месте.**
   - модели: `model/` 8 968 + `mesh/` 2 098 = 11 066 записей (24.71 MiB packed);
   - жители: 2 276 персонажей, 2 956 looks / 2 955 моделей, 88 скелетов,
     7 123 анимации; 2 948 looks / 2 946 npc-импосторов (`model/npc.impN`,
     `tex/npcimp_*`, `meta/npclod`);
   - клипы: 15 820 записей (`anim/`, 80.71 MiB packed);
   - скрипты: 5 записей `ASSET_SCRIPT` (`script/gothic`, `script/sfx`,
     `script/menu`, `script/particlefx`, `script/visualfx`, 8.86 MiB packed) +
     `meta/forms`, `meta/formnames`; есть `meta/report`, `meta/looks`,
     `meta/hero`, `meta/start`;
   - UI/иконки/картинки: `icon/` 1 800, `pic/` 34, `dialog/` 149, `card/` 8,
     `font/` 4, `credits/` 2 (всего 1 997 записей — столько же, сколько в
     baseline Mainland);
   - `video/`: только 2 крошечных субтитра `video/srt/introkm` (1 006 Б raw)
     и `video/srt/outrokm` (218 Б raw), самих видео нет (`--no-video`).
4. **Дублей нет, общие ассеты не задублированы.** В таблице пака 45 561
   уникальное имя, дубликатов имён — 0. Моделей 11 066 = 8 120 (baseline
   Mainland) + 2 946 (npc-импосторы); Island (у которого в отдельном паке было
   7 838 моделей) не добавил новых моделей. Число looks/моделей жителей
   совпадает с Mainland-only (2 956/2 955), а не суммируется с Island.
   По сравнению с двумя отдельными пакетами без звука (Mainland 413 456 878 Б
   + Island без звука) объединённый пак экономит общие клипы/модели/мету.

## 4. Сравнение с тестовыми паками

| Показатель | old legacy.pak 1.2.11 | baseline 2.0 `new_mainland_scripts.pak` | `mainland_lod.pak` | **`legacy20_prod.pak`** |
|---|---:|---:|---:|---:|
| миры | 4 (Mainland, sewers, silvermine, volfzacke) | 1 (Mainland) | 1 (Mainland) | **2 (Mainland + Island)** |
| размер файла | 348 852 221 Б (332.69 MiB) | 608 292 496 Б (580.11 MiB) | 626 523 231 Б (597.50 MiB) | **453 714 219 Б (432.70 MiB)** |
| entries | 34 485 | 40 300 | 48 044 | **45 561** |
| звук `ASSET_SOUND` | 0 | 2 179 / 185.81 MiB | 2 179 / 185.81 MiB | **0** |
| время бейка | — | 324.4 с | 413.7 с | **417.3 с (wall 418 с)** |
| пик WS | — | 7 261 МБ | 6 221.6 МБ | **8 127.3 МБ** |
| chunk, packed MiB | 202.95 | 229.08 | 229.04 | **254.01** |
| clip, packed MiB | 51.63 | 80.68 | 80.68 | **80.71** |
| texture, packed MiB | 32.64 | 34.36 | 46.66 | **46.88** |
| model, packed MiB | 23.75 | 24.13 | 28.86 | **24.71** |
| meta, packed MiB | 10.75 | 12.51 | 12.54 | **12.55** |
| script, packed MiB | 6.82 | 8.86 | 8.86 | **8.86** |
| blob (без звука), packed MiB | 2.07 | 2.42 | 2.46 | **2.46** |
| world, packed MiB | 0.21 | 0.20 | 0.21 | **0.23** |

Разницы:
- `legacy20_prod.pak` − `new_mainland_scripts.pak`:
  **−154 578 277 Б (−147.44 MiB, −25.4 %)**; entries +5 261.
  Убрано 185.81 MiB звука, добавлены Island (767 чанков, 6 клипов,
  18 текстур, world/meta), `--wind` (9 537 457 + 14 604 качающихся углов),
  `--water-grid 2/--water-clear` (+72 чанка Mainland: 7 094 против 7 022),
  `--impostor-world/--impostor/--npc-impostor` (+3 616 текстур, +2 946 моделей
  и атласы).
- `legacy20_prod.pak` − `mainland_lod.pak`:
  **−172 809 012 Б (−164.80 MiB, −27.6 %)**; entries −2 483.
  В `mainland_lod` были звук (185.81 MiB), `--lod` (дубли геометрии),
  `--npc-lod` (832 coarse body + mesh, ~4.15 MiB packed, на 3DS не читаются),
  `--simplify`; `legacy20_prod` легче по texture+model (46.88+24.71 против
  46.66+28.86 при +18 текстурах Island) и chunk (254.01 против 229.04 — Island
  и water-grid), но без 185.81 MiB звука.
- `legacy20_prod.pak` − old 1.2.11: **+104 861 998 Б (+100.00 MiB)** — рост
  контента 2.0 (клипы, чанки, скрипты, мета) и Island; звуков нет в обоих.
- Против `bakecheck\new_island_scripts_full.pak` (31 744 entries,
  353 817 684 Б = 337.43 MiB, только Island, со звуком) новый пак больше на
  99 896 535 Б (95.27 MiB), т.к. включает оба мира; при этом общие ассеты
  (модели, клипы, звук) не суммировались.

## 5. Ограничения и примечания для финального теста

- **Нет звуков, голосов, музыки, видео** в `legacy20_prod.pak`:
  `--no-sound --no-voices --no-video` (и без `--music-dir`). Это штатно для
  3DS OpenGothic: эффекты — из `data.pak` VFS, голоса — `speech*.pak`, музыка —
  `music.pak`, видео — `video.pak`. Для старого собственного движка
  (`OPENGOTHIC=0`) звука в этом паке не будет.
- **Нет LOD/Simplify-опций:** `--lod`, `--simplify`, `--simplify-ratio-large`,
  `--npc-lod`, `--far-lod`, `--vis`, `--grass`, `--lights`, `--sun-shadow`,
  `--ao` не включались. `--max-tex` — дефолт 128. 2D-импосторы включены:
  `--impostor`, `--impostor-world`, `--npc-impostor` (используются в 3DS
  OpenGothic). `--wind` и `--water-grid 2 --water-clear` включены по
  рекомендованной команде.
- **Старт:** мир по умолчанию — `archolos_mainland`; `archolos_island` лежит в
  том же паке. Порталы в sewer/silvermine/volfzacke не добавлялись
  (`--no-follow`, явно перечислены только Mainland и Island).
- **Collision-кэши** (`.col/.vbs/.wp`, raw ZEN) `g3ds-bake world` не делает —
  их нужно брать из готовых `azahar20\collision20\` (см.
  `docs/ARCHOLOS2_COLLISION_MAINLAND_RU.md`) или генерировать отдельно
  `g3ds-og-host.exe`; этот отчёт их не менял.
- **Пиковая память бейка 8127 МБ** выше оценки 5–6 ГБ (при 6.9 ГБ свободной
  физической RAM на старте) — бейк всё равно завершился успешно, вероятно, с
  участием pagefile. Для повторного бейка стоит закрыть лишние процессы.
- **Не проверялось:** запуск в Azahar и `g3ds-og-host --pak` (по условию
  задачи); проверены `g3ds-bake info` (exit 0), разбор структуры пака Python
  (`pakinspect.py`, `validate_prod.py`) и отсутствие ошибок в stderr.
- **Использование оркестратором:** скопировать/подложить
  `C:\Users\vasya\AppData\Local\Temp\opencode\lod20\legacy20_prod.pak` как
  `legacy.pak` вместо тестового `bakecheck\new_mainland_scripts.pak`. Размер
  ~432.7 MiB (меньше тестового на ~147 MiB), оба мира внутри, звуков нет.
- Исходный код репозитория и CMake-конфиг `build-imp` не изменялись; изменён
  только добавлен этот отчёт. Коммиты не делались.

## 6. Артефакты в `C:\Users\vasya\AppData\Local\Temp\opencode\lod20\`

- `legacy20_prod.pak` — готовый пак (453 714 219 Б);
- `legacy20_prod.log`, `legacy20_prod.err`, `legacy20_prod.log.summary`;
- `run_legacy20_prod.ps1` — скрипт запуска и мониторинга;
- `prod_report.txt` — `g3ds-bake info legacy20_prod.pak`;
- `validate_prod.py` — проверка миров/звука/дублей/префиксов;
- `mainland_lod.pak`, `mainland_lod.log`, `mainland_lod.err`,
  `run_mainland_lod.ps1`, `*_report.txt` — от предыдущего отчёта.
