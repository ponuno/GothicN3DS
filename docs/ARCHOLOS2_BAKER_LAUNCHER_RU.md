# Archolos 2.0: проверка VFS-пакета (`g3ds-bake vfs`) и Windows-лаунчера

Дата: 2026-12-21. Репозиторий: `C:\gothic3ds`.

Установки:

- новая 2.0: `C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana`
  (`Data\KM_*.mod`, `system\Gothic.ini` с `[INTERNAL] gamePath=ARCHOLOS_MAINLAND.ZEN`,
  `system\SystemPack.ini`; нет `TheChroniclesOfMyrtana.ini`, нет `_work`, `Union.vdf`
  сжатый);
- старая 1.2.11: `E:\TheChroniclesOfMyrtana` (`system\TheChroniclesOfMyrtana.ini`
  с `[SETTINGS] World=ARCHOLOS_MAINLAND.ZEN`, `_work` есть).

Временные файлы, `bake.log`/логи и логи фейковых прогонов:
`C:\Users\vasya\AppData\Local\Temp\opencode\launchercheck\`.
Коммитов нет; `port/opengothic/*`, `platform/3ds/*`, `engine/*`, `Makefile`,
`scripts/*`, `CMakeLists.txt`, `third_party/OpenGothic` не менялись.
`tools/bake/import_zen.cpp` в этой задаче не менялся (см. §1.3).

## 1. `g3ds-bake vfs` (`tools/bake/vfs_pack.cpp/.h`)

### 1.1. Найденные проблемы на 2.0

1. **Видеоархив попадал в VFS.** `Data\KM_Videos.mod` (240 259 968 Б:
   `INTROKM.BIK`/`OUTROKM.BIK` + `.SRT`) — видео печётся `world` в `video.pak`;
   в `vfs/` он не нужен. Исключались только `sound`/`speech`/`music`.
2. **Нет каталогов `_work`.** В 2.0 нет loose `_work`. OpenGothic
   `CommandLine::validateGothicPath()` требует существования
   `_work/Data/Scripts/_compiled`, `_work/Data` и `Data` на диске после
   материализации VFS. `materializeDataPakVfs` создаёт только родительские
   каталоги файлов, а в 2.0 под `_work` файлов нет — материализованный корень
   не проходил проверку (`gothic not found!`).
3. **Архив больше 2 ГиБ.** Исходный `vfs` на 2.0 собирал 2 807 225 703 Б
   (23 записи, включая `KM_Videos.mod`). После исключения видео и добавления
   заглушек `_work` было 2 566 964 563 Б (24 записи). `g3::Pak` и
   `materializeDataPakVfs` используют `fseek(long)`; на 3DS и в Windows MinGW
   `long` 32-битный (`core/src/pak.cpp::seekTo`: `offset > 0x7FFFFFFF` →
   отказ). Поэтому такой `data.pak` не открывался (`g3ds-bake info`:
   `cannot open ... as a G3PK archive`, `g3ds-og-host --materialize-cache`:
   `data.pak has no OpenGothic vfs/ tree`). Формат G3PK рассчитан на `< 2 ГиБ`
   на консоли (комментарий в `core/src/pak.cpp`); менять `core/` вне зоны
   задачи нельзя.
4. **Пустые loose-файлы в 1.2.11** (`_work/Data/Scripts/_compiled/*.DAT` и
   `Data/ModVDF/*.mod` нулевого размера) уже попадали в VFS и раньше; оставлены
   как есть для совместимости (OpenGothic пропускает нулевые архивы).

`openZenGame` (`import_zen.cpp`) уже корректно работает с 2.0: при отсутствии
`--mod` он включает `opts.all = true`, монтирует все `Data/*.mod` с
`VfsOverwriteBehavior::ALL` поверх `.vdf`, отсортированных по пути; `.vdf`
монтируются первыми, сжатый `Union.vdf` ловится и пропускается с note
(`skipped Union.vdf: ...`), loose `_work` ищется только как fallback после
архивов. Скрипты/миры/`OU.BIN` находятся в `KM_Scripts*.mod`/`KM_Worlds.mod`,
`_work` не требуется. Поэтому правок в `import_zen.cpp` не потребовалось.

### 1.2. Внесённые изменения (`vfs_pack.cpp/.h`)

- `bakedMediaArchive()` теперь исключает и `video*` (`KM_Videos.mod`):
  остаются только исходные `.vdf`/`.mod` ресурсов (без `KM_Music.mod`,
  `KM_Sound.mod`, `KM_Speech*PL.mod`, `KM_Videos.mod` и старых `*Sound*`/
  `*Speech*`/`*Music*` VDF).
- Если под `_work/Data/Scripts/_compiled` или `_work/Data/Scripts/content/CUTSCENE`
  нет реальных файлов (2.0), добавляются нулевые записи-заглушки
  `vfs/_work/Data/Scripts/_compiled/.keep` и
  `vfs/_work/Data/Scripts/content/CUTSCENE/.keep`. При материализации
  `materializeDataPakVfs` создаёт по ним каталоги; `validateGothicPath()`
  проходит. В 1.2.11 реальные файлы `_work` уже есть — заглушки не
  добавляются.
- Введён предел `0x7FFFFFFF` (2 ГиБ) с проверкой итогового размера файла.
  Если VFS больше лимита:
  - сначала опускается `Data\KM_Textures.mod` (1 211 700 191 Б ≈ 1156 MiB) —
    в 2.0 этого достаточно: итог **1 355 264 372 Б (1292.48 MiB)**.
    На 3DS `LegacyScene` рисует мир/персонажей/VOB из `legacy.pak`, где лежат
    запечённые текстуры; в `data.pak` остаются базовые `Textures.vdf` /
    `Textures_Addon.vdf` как fallback. В stdout печатается строка:
    `vfs: over the 2 GiB G3PK/Pak limit: omitted 1 archive(s) (KM_Textures.mod, 1156 MB); legacy.pak carries the baked textures the console renders`;
  - если после этого всё ещё больше лимита — опускаются базовые
    `Textures.vdf`/`Textures_Addon.vdf`; если и этого мало — ошибка
    `vfs: archive would exceed the 2 GiB G3PK/Pak seek limit`.
- Проверка смещений в цикле записи изменена с 4 ГБ на 2 ГиБ; перед записью
  проверяется и конец таблицы/имён.
- Формат G3PK (`vfs/...`, `PAK_RAW`, `ASSET_BLOB`) сохранён без изменений.

### 1.3. Результаты на реальных установках

| Установка | Команда | exit | Размер `data.pak` | `vfs/` записей | `g3ds-bake info` |
|---|---|---:|---:|---:|---|
| 2.0 (до правок) | `vfs --game <new> -o <temp>\new_vfs_baseline.pak` | 0 | 2 807 225 703 Б (2677 MiB) | 23 | нельзя открыть (>2 ГиБ) |
| 2.0 (после) | `vfs --game <new> -o <temp>\new_vfs.pak` | 0 | **1 355 264 372 Б (1292.48 MiB)** | **23** | exit 0, 23 blob |
| 1.2.11 | `vfs --game E:\TheChroniclesOfMyrtana -o <temp>\old_vfs.pak` | 0 | **1 465 630 103 Б (1397.73 MiB)** | **38** | exit 0, 38 blob |

Содержимое финального `new_vfs.pak`:

- `vfs/system/Gothic.ini` (19 377 Б), `vfs/system/SystemPack.ini` (246 Б);
- заглушки `vfs/_work/Data/Scripts/_compiled/.keep`,
  `vfs/_work/Data/Scripts/content/CUTSCENE/.keep`;
- `vfs/Data/`: `KM_Worlds.mod` (419 259 358), `KM_Anims.mod` (229 486 611),
  `KM_Meshes.mod` (58 632 759), `KM_ScriptsEN.mod` (48 761 669),
  `KM_GamepadTheme.mod` (44 308 312), `KM_LocalizationEN.mod` (7 304 404),
  `KM_Scripts.mod` (1 207 095), `KM_Plugins.mod` (1 182 472), `KM_Credits.mod`
  (66 681), `KM_Presets.mod` (35 826), `KM_Patches.mod` (26 538),
  `KM_GamepadConfig.mod` (3 864), `Union.vdf` (2 037 609, сжатый, ZenKit его
  пропускает при монтировании), базовые `Anims.vdf` (37 559 130),
  `Anims_Addon.vdf` (12 587 040), `Meshes.vdf` (15 251 140),
  `Meshes_Addon.vdf` (4 825 724), `Textures.vdf` (318 907 760),
  `Textures_Addon.vdf` (153 800 757);
- **нет** `KM_Music.mod`, `KM_Sound.mod`, `KM_Speech1..6PL.mod`,
  `KM_Videos.mod`, `KM_Textures.mod`.

Старый `old_vfs.pak` (1.2.11) побайтово по составу совпадает с прежним
поведением: 38 записей, включая `system\TheChroniclesOfMyrtana.ini`,
`KM_Textures.mod`, `KM_Anims.mod`, `KM_Meshes.mod`, `KM_Worlds.mod`,
`KM_Scripts*.mod`, пустые файлы `_work/Data/Scripts/_compiled/*.DAT`,
`content/CUTSCENE/*` и `Data/ModVDF/*.mod`; заглушки `.keep` не добавлялись.

Проверка материализации и запуска OpenGothic из финального `new_vfs.pak`:

```powershell
g3ds-og-host.exe --materialize-cache new_vfs.pak <temp>\vfsmat
# vfs: entries=23 bytes=1355264372
# textures/scripts/models/worlds: entries=0 (data.pak только VFS)
g3ds-og-host.exe -g <temp>\vfsmat\g3og-v3-9150cb6437d25cbc `
  -game:Gothic.ini -w ARCHOLOS_SILVERMINE.ZEN --frames 1 --out <temp>\mat_silver2.png
```

Результат: `materialize-cache` exit 0; в корне появились `Data/`, `system/`,
`_work/Data/Scripts/_compiled/.keep`; запуск exit 0,
`world=ARCHOLOS_SILVERMINE.ZEN npcs=63 hero=yes`,
`renderer=port frame=... nonblack=95576 distinctColors=176`,
`raster=soft clusters=334/2028 batches=35 tris=36599`. Строка про
`Union.vdf` в stderr — штатный пропуск сжатого VDF ZenKit.

Сравнение кандидатов на исключение (хост `g3ds-og-host`, тот же
`ARCHOLOS_SILVERMINE.ZEN`, полный VFS без речи/звука/музыки/видео):

- без базовых `Textures.vdf`/`Textures_Addon.vdf`: `nonblack=71777`
  `distinctColors=217` (потеряны базовые текстуры Gothic II);
- без `KM_Textures.mod`: `nonblack=95576` `distinctColors=176` (геометрия та же,
  базовые текстуры на месте). Поэтому при превышении 2 ГиБ опускается именно
  `KM_Textures.mod`.

## 2. Windows-лаунчер (`windows/launcher.cpp`)

### 2.1. Найденные проблемы на 2.0

1. `startPressed()` требовал `system\TheChroniclesOfMyrtana.ini`, которого в
   2.0 нет, — кнопка «Bake everything» не запускалась.
2. `pipeline()` всегда передавал для Archolos `--mod TheChroniclesOfMyrtana` в
   `extract` и `world`; `openZenGame` падал с `mod .ini ... not found`.
3. Мир и коллизии были жёстко зашиты как `ARCHOLOS_MAINLAND.ZEN`/
   `archolos_mainland`, мир не читался из `Gothic.ini`.
4. `g3ds-og-host` запускался на папке игры с `-game:TheChroniclesOfMyrtana.ini`;
   для 2.0 нет ни этого ini, ни `_work`, поэтому `CommandLine::validateGothicPath`
   не проходил.
5. `mod.txt` для Archolos всегда писался как `TheChroniclesOfMyrtana.ini`; в 2.0
   `og_runtime.cpp` отклоняет отсутствующий INI (`missing mod INI in System`), а
   без `-game:` OpenGothic не монтирует `.mod` (modFilter отсекает их).
6. `deployToSd` копировал только `speech.pak`..`speech4.pak` и статические
   `archolos_mainland.col/.vbs/.wp`/`ARCHOLOS_MAINLAND.ZEN`.

### 2.2. Внесённые изменения

- Новые помощники: чтение `[SECTION] KEY=value` из INI (UTF-8/BOM, `;`/`#`/`//`),
  нормализация мира в `UPPER.ZEN`, `worldStem()` (нижний регистр без `.ZEN`),
  `collectSpeechPaks()` по маске `speech*.pak` (`speech.pak`, `speech2..N.pak`),
  `runQuiet()` и подготовка временного корня для `g3ds-og-host`.
- `isArcholos2(game)`: нет `system\TheChroniclesOfMyrtana.ini` и есть
  `Data\KM_*.mod`. Старая 1.2.11 с ini определяется как 1.2.11; G1/G2 не
  затронуты.
- `archolosWorld(game)`: для 1.2.11 — `[SETTINGS] World` из
  `TheChroniclesOfMyrtana.ini`; для 2.0 — `[INTERNAL] gamePath` из
  `system\Gothic.ini` (фактически `ARCHOLOS_MAINLAND.ZEN`), затем
  `[SETTINGS] World` того же `Gothic.ini`, иначе `ARCHOLOS_MAINLAND.ZEN`.
  Мир используется в `--zen`, `-w`, `world.txt` и именах коллизий.
- Валидация в `startPressed()`: Archolos принимается, если есть
  `TheChroniclesOfMyrtana.ini` **или** `Data\KM_*.mod`; текст ошибки обновлён.
  Подписи/подсказки про папку игры больше не требуют `_work` у всех игр.
- Аргументы `g3ds-bake`:
  - 2.0: `extract`/`world` получают `--mod-all`; `world` дополнительно получает
    `--zen "<мир>"`. `extract` по-прежнему делает `--ext ogg,oga` и `dmrender`,
    музыка `.OGA`/`.OGG` обрабатывается как раньше; `--no-script-check` остаётся;
  - 1.2.11: как раньше `--mod TheChroniclesOfMyrtana` (без `--mod-all`/`--zen`);
  - G1/G2: без `--mod*`.
- Коллизии:
  - 2.0: `prepareArcholos2HostRoot()` создаёт временный корень
    `%TEMP%\Gothic3DS-host-<pid>`: `system\*.ini` копируются из игры,
    создаются пустые `_work\Data\Scripts\_compiled` и
    `_work\Data\Scripts\content\CUTSCENE`, `Data` — junction (`cmd /c mklink /J`)
    на `Data` установки. `g3ds-og-host` запускается с
    `-g <tempRoot> -game:Gothic.ini -w "<мир>"`; после прогона junction
    удаляется через `RemoveDirectoryW` (без рекурсии в цель), затем
    `system`/`_work` и сам корень. Переменные `G3DS_OG_*` выставляются и
    сбрасываются как раньше.
  - 1.2.11: прежний прямой запуск `-g <game> -game:TheChroniclesOfMyrtana.ini`.
- `mod.txt` / `world.txt`:
  - 2.0: `mod.txt` = `Gothic.ini` (в нём нет `[FILES] VDF`, поэтому
    OpenGothic монтирует все `Data\*.mod`; проверка `og_runtime` `-game:`
    проходит, так как файл существует в `system`), `world.txt` = выбранный мир;
  - 1.2.11: `mod.txt` = `TheChroniclesOfMyrtana.ini`, `world.txt` = мир из ini;
  - G1/G2: удаляются.
- `deployToSd`: копирует `data.pak`, `legacy.pak`, `music.pak`, `video.pak`,
  `bake.log`, `mod.txt`, `world.txt`, **все** найденные `speech*.pak`
  (включая `speech5.pak`/`speech6.pak` и т.п.), затем динамические
  `collision\<stem>.col/.vbs/.wp` и `collision\<world>`. Для G1/G2
  `mod.txt`/`world.txt` удаляются. Список «Created» в логе также собирает все
  `speech*.pak` по маске.

### 2.3. Сборка и проверки

Сборка (MSYS2 UCRT64):

```powershell
$env:Path = 'C:\msys64\ucrt64\bin;' + $env:Path
cmake --build build-imp --target g3ds-bake -j 8
cmake --build build-imp --target Gothic3DS-Baker -j 8
```

- `g3ds-bake` — exit 0; предупреждение только в существовавшем
  `tools/bake/main.cpp:568` (`missing initializer ... LookSource::overlayFiles`).
- `Gothic3DS-Baker` — exit 0 (`windows/launcher.cpp` RC-объект + линковка,
  `Gothic3DS-Baker.exe` 27 874 311 Б). Отдельно `g++ -std=c++17 -Wall -Wextra
  -c windows/launcher.cpp` — без предупреждений/ошибок в коде лаунчера.
  В `build-imp` настроен `G3DS_OG_HOST_EXE=build-og-win/port/opengothic/g3ds-og-host.exe`,
  поэтому известная RC-строка `# no collision cache host embedded` не
  срабатывала; `CMakeLists.txt` не менялся.
- Реальный `g3ds-bake vfs` на 2.0/1.2.11 и реальный `g3ds-og-host` на
  материализованном `new_vfs.pak` — см. §1.3.

Проверка логики лаунчера без долгого полного бейка: собирался `build-imp\Gothic3DS-Baker.exe`,
распаковывался `--unpack-tools` в отдельный `LOCALAPPDATA`, после чего
`g3ds-bake.exe` и `g3ds-og-host.exe` в этом временном кэше заменялись
пэддированными заглушками того же размера (сам репозиторий/настоящий
`%LOCALAPPDATA%` не затронуты; `dmrender.exe` оставался настоящим). Заглушки
логировали аргументы/окружение и создавали ожидаемые файлы. Прогоны
`--bake-cli`:

- **2.0** (`Data\KM_Worlds.mod`, `system\Gothic.ini` с
  `[INTERNAL] gamePath=ARCHOLOS_TEST.ZEN`, без `_work`):
  - `vfs --game ... -o ...\data.pak`;
  - `world --game ... --mod-all -o ...\legacy.pak --no-script-check --zen "ARCHOLOS_TEST.ZEN" --wind --no-sound --no-video --no-voices`;
  - `g3ds-og-host -g "<temp>\Gothic3DS-host-<pid>" -game:Gothic.ini -w "ARCHOLOS_TEST.ZEN" --frames 1 --out ...\collision\_host.png`;
    диагностика заглушки хоста: `work=1 gothicIni=1 data=1`;
  - `mod.txt` = `Gothic.ini`, `world.txt` = `ARCHOLOS_TEST.ZEN`, файлы
    `collision\archolos_test.col/.vbs/.wp` + `ARCHOLOS_TEST.ZEN`;
  - в выходной папке `speech.pak` и `speech2..6.pak` — лаунчер не падает на
    числе частей >4 (список/копирование идут по маске).
- **1.2.11** (`system\TheChroniclesOfMyrtana.ini` с
  `World=ARCHOLOS_OLDWORLD.ZEN`, есть `_work`):
  - `extract --mod TheChroniclesOfMyrtana` (оба вызова, включая `--ext ogg,oga`),
    `vfs`, `world --mod TheChroniclesOfMyrtana` с `--music-dir` и прежними
    опциями; `--mod-all`/`--zen` не добавляются;
  - `g3ds-og-host -g <game> -game:TheChroniclesOfMyrtana.ini -w "ARCHOLOS_OLDWORLD.ZEN"`;
  - `mod.txt` = `TheChroniclesOfMyrtana.ini`, `world.txt` =
    `ARCHOLOS_OLDWORLD.ZEN`, коллизии `archolos_oldworld.*` +
    `ARCHOLOS_OLDWORLD.ZEN`.
- **Gothic 1** (`kind=0`): без `--mod*`, без `mod.txt`/`world.txt`, коллизии не
  пекутся.

## 3. Документация

- `windows/README.md`: в выборе игры указано, что 2.0 не имеет `.ini` и `_work`
  (`Data\KM_*.mod` + `system\Gothic.ini`); в разделе ручного копирования
  описаны `mod.txt`=`Gothic.ini` и `world.txt` из `gamePath` для 2.0; текст про
  папку игры и troubleshooting больше не требует `_work` для всех игр.
- `windows/README.txt`: короткая строка про 2.0 в шагах выбора папки (EN/RU).

## 4. Ограничения и что осталось

- **GUI-запуск окна и кнопка «Copy finished files to SD card» не
  автоматизировались.** Проверены сборка/линковка лаунчера, `--bake-cli` на
  заглушках (аргументы/файлы/коллизии/`mod.txt`/`world.txt`), реальный
  `vfs`/`materialize`/`g3ds-og-host`. Логика `deployToSd` и `collectSpeechPaks`
  проверена чтением кода и совместима с `speech5/6.pak`, но реальное копирование
  на SD в GUI не запускалось.
- **`data.pak` для 2.0 не содержит `KM_Textures.mod`** (1.21 ГБ) из-за жёсткого
  предела `< 2 ГиБ` в `core/src/pak.cpp` (`seekTo` с 32-битным `long`).
  На 3DS Legacy-рендер берёт текстуры из `legacy.pak`; в чистом
  OpenGothic/host-режиме без `legacy.pak` остаются базовые текстуры Gothic II
  (проверено на `ARCHOLOS_SILVERMINE.ZEN`: мир/скрипты/модели работают, рендер
  `nonblack=95576`, но 2.0-специфичные текстуры из `KM_Textures.mod`
  отсутствуют). Если в будущем `Pak`/материализация научатся читать >2 ГиБ или
  VFS разделят на несколько архивов, ограничение можно снять (это вне зоны
  этой задачи).
- **`mod.txt` = `Gothic.ini` для 2.0** — рабочий обход отсутствия mod INI для
  текущего OpenGothic: `Gothic.ini` не содержит `[FILES] VDF`, поэтому
  `GameModDescriptor` не фильтрует `.mod`. Если в порту появится явная
  поддержка 2.0 без mod INI (например, авто-монтирование `KM_*.mod`), лаунчер
  можно будет перевести на отсутствие `mod.txt`; сейчас такой вариант даёт
  ошибку `missing mod INI`/не монтирует `.mod`.
- **Сжатый `Union.vdf`** по-прежнему кладётся в VFS как есть (2 МБ); ZenKit
  пишет в лог `unable to load archive ... Detected compressed VDF` и продолжает
  без него. Для скриптов/миров 2.0 он не нужен (см. bake report).
- **`KM_GamepadTheme.mod` (44 МБ)** и `KM_Plugins.mod`/`KM_Patches.mod`/
  `KM_Credits.mod`/`KM_Presets.mod` оставлены в VFS (не входят в «гигабайты
  речи/музыки/видео»; могут понадобиться UI/медиа-данным). Если понадобится
  ещё уменьшить `data.pak`/кэш на SD, их можно исключить отдельно.
- **Полный реальный бейк `Gothic3DS-Baker.exe --bake-cli ... 2`** (музыка,
  голоса, видео, все опции) в рамках этой проверки не запускался: реально
  проверены `g3ds-bake vfs`, материализация `data.pak` и `g3ds-og-host` на
  хосте, полные бейки миров/скриптов — в `docs/ARCHOLOS2_BAKE_REPORT.md`;
  лаунчерский конвейер — на заглушках. 3DS-сборка и Azahar не запускались.
- Изменённые/новые файлы этой задачи: `tools/bake/vfs_pack.cpp`,
  `tools/bake/vfs_pack.h`, `windows/launcher.cpp`, `windows/README.md`,
  `windows/README.txt`, `docs/ARCHOLOS2_BAKER_LAUNCHER_RU.md`.
