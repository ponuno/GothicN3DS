# Archolos 2.0: `KmLib.dll`, скриптовый слой и Union-плагины — спецификация для порта `gothic3ds` (New 3DS)

**Назначение документа.** Зафиксировать результаты статического реверса `KmLib.dll` (new, 2.0), скриптового слоя Archolos 2.0 и четырёх Union-плагинов из `KM_Plugins.mod` в объёме, достаточном для нативной реализации в `gothic3ds` без запуска Windows-DLL. Документ дополняет и уточняет разделы 5–6 файла [`ARCHOLOS2_EXTERNALS_KM_RU.md`](ARCHOLOS2_EXTERNALS_KM_RU.md), опирается на [`ARCHOLOS2_CALLBACKS_RU.md`](ARCHOLOS2_CALLBACKS_RU.md) (12 callback-хуков и `ZARCHOLOS.PATCH`) и [`PLAN_archolos_2_0_RU.md`](PLAN_archolos_2_0_RU.md) (этапы 3, 5, 6, 8).

## 0. Область, источники, обозначения

### 0.1. Источники

**Факт.** Использованы только чтение и статический анализ (без запуска и патча DLL/EXE):

- Установка Archolos 2.0: `C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana\`
  - `system\KmLib.dll` — 123 392 байта, ImageBase `0x10000000`, SizeOfImage `0x21000`, timestamp 2026-12-17; old-версия — 275 968 байт, timestamp 2023-07-05.
  - `system\Gothic2.exe` — 9 038 140 байт (адреса хуков ниже — виртуальные адреса `Gothic2.exe`).
  - `Data\KM_ScriptsEN.mod` → `GOTHIC.DAT` (29 637 894 байта), `MENU.DAT` (243 739 байт); old-DAT — 1.2.11 (`old_GOTHIC.DAT`, 22 160 093 байта).
  - `Data\KM_Credits.mod` → `CREDITS.STXT` (28 832 байта), `CREDITSMODOFTHEDECADE.STXT` (37 233 байта).
  - `Data\KM_Videos.mod` → `INTROKM.BIK`, `INTROKM.SRT` (1 006 байт), `OUTROKM.BIK`, `OUTROKM.SRT` (218 байт).
  - `Data\KM_Plugins.mod` → `ZCREDITS.DLL`, `ZVIDEOSUBTITLES.DLL`, `ZLOCALIZEDLOGENTRIES.DLL`, `GOTHICENGINEIMPROVELOADSPEED.DLL`.
  - `Data\KM_Music.mod` — 71 файл `.OGA` (`02.OGA` … `68.OGA`, `NOSOUND.OGA`).
  - `Data\KM_Patches.mod` → `ZARCHOLOS.PATCH` (26 002 байта, 894 строки).
  - `Data\KM_GamepadConfig.mod`, `Data\KM_GamepadTheme.mod`, `Data\KM_LocalizationEN.mod`.
  - `system\Gothic.ini`, `system\KmSteam.dll`, `system\KmDiscord.dll` (в каталоге `system`; `zGamePad.dll` и `KmGog.dll` отсутствуют).
- Код порта (только чтение): `port/opengothic/3ds/game/compatibility/directmemory.cpp`, `port/opengothic/3ds/game/compatibility/cpu32.cpp`, `port/opengothic/3ds/game/gamescript.cpp`, `port/opengothic/3ds/game/gamesession.cpp`, `port/opengothic/3ds/zenkit/DaedalusVm.cc`, `port/opengothic/src/og_script.cpp`, `port/opengothic/src/og_runtime.cpp`, `engine/game_save.cpp`, `engine/saves.h`, `engine/start_menu.cpp`, `engine/music.cpp`, `engine/music.h`, `engine/video.h`, `engine/app_video.cpp`, `tools/bake/sound_bake.cpp`, `third_party/OpenGothic/common/gothic.cpp`.
- Временные артефакты анализа (вне репозитория): `C:\Users\vasya\AppData\Local\Temp\opencode\` — `audit_full.py`, `new_GOTHIC.DAT`, `old_GOTHIC.DAT`, `new_MENU.DAT`, `ZARCHOLOS.PATCH`, `km_mods_extracted\`, `km_plugins_extracted\`, `km_hooks*.txt`, `zc_methods.txt`, `zvid_*.txt`, `zlog_dis.txt`, `my_*.txt`.

### 0.2. Обозначения

- **RVA** — смещение от базы модуля. Для `KmLib.dll` база `0x10000000`, поэтому RVA `0xd880` = VA `0x1000d880`. Для плагинов база также `0x10000000`.
- **EXE-адрес** — виртуальный адрес в `Gothic2.exe` (например, `0x4e0bb0`).
- **Символ DAT** — запись в `GOTHIC.DAT`/`MENU.DAT`; `i=` — индекс символа, `fi=[файл, строка]` — файл и строка исходного скрипта по данным DAT.
- **Факт** — подтверждено дизассемблером/данными. **Гипотеза** — вывод по косвенным признакам, требует проверки на консоли/в порте.

### 0.3. Исправления к первичному анализу (`ARCHOLOS2_EXTERNALS_KM_RU.md`, §5–6)

| Что было в первичном анализе | Уточнение |
|---|---|
| §5.3: `0x43d620/0x43d7b0/0x43dd80` — «геймпадные проверки Summon/Torch/Crafting» | **Неверно.** Это `oCViewProgressBar::Init/SetText/SetProgress`; хуки KmLib `0xe610/0xe790/0xe850` создают два вспомогательных zCView-подобных объекта и зеркалируют текст/прогресс кастомного прогресс-бара. Проверки Summon/Torch/Crafting — это хуки `0xea40/0xeb10/0xebe0/0xecb0` в **условной ветке `zGamePad.dll`**. |
| §5.3: хуки `0xea40…0xecb0` навешиваются на `0x42b940` | **Уточнение.** Они навешиваются на `zGamePad.dll` (база + смещения `0x16ea0/0x274e0/0x37120/0x47090`, `0x274d0`, `0x172f0/0x27950/0x37570/0x474c0`, `0x37160`), только если `zGamePad.dll` загружена и её PE CheckSum (`[base+e_lfanew+0x58]`) равен `0x9901A`. Иначе `MessageBoxA` «Detected old version of zGamePad plugin!…» и ранний возврат из `0xef20`. В установке 2.0 `zGamePad.dll` отсутствует → эти хуки не ставятся. |
| §5.1/§5.6: `PC_SCOPE` вызывает `KMLIB_GETPROCADDRESS("ChromeTraceEvent")` при ненулевом указателе | **Уточнение.** `PC_SCOPE` (i=45413, тело `134720`) содержит ранний `RSR` на `134732`; ветка `ChromeTraceEvent` (`134733+`) — мёртвый код. `PC_SCOPE` всегда no-op, независимо от значения `_KMLIB_CHROMETRACEEVENT_PTR`. |
| §5.2: `0xb520` → EXE `0x465270` | По дизассемблеру вызов идёт с ключом `"3D"` (`0x10015cb0`/`0x10015ca4`); назначение проверки — **гипотеза** (см. §1.3). |
| §6.2: «неясно, какой STXT читается» | **Выяснено.** `ZCREDITS.DLL` (`0x2180`) копирует `C_MENU.BACKWORLD` (`+0x18` базового `oCMenu`) в поле `+0xccc`; `MENU_CREDITS_BASE` (`BACKWORLD="Credits.stxt"`) → `CREDITS.STXT`, `MENU_CREDITS_MOTD` (`BACKWORLD="CreditsModOfTheDecade.stxt"`) → `CREDITSMODOFTHEDECADE.STXT` (файлы в `KM_Credits.mod` лежат как `CREDITS.STXT` и `CREDITSMODOFTHEDECADE.STXT`). |
| §6.3: «SRT — ключи или текст? проверить» | **Выяснено.** В SRT лежат только ключи `$INTRO_SUBTITLE_N` / `$OUTRO_SUBTITLE_N`; тексты — строковые символы DAT `INTRO_SUBTITLE_1..18` (`fi=[71, 1..18]`) и `OUTRO_SUBTITLE_1..4` (`fi=[72, 1..4]`). `DLG_CONVERSATION.TGA` — шрифт (`SetFont`), не фон. |
| §6.4: «хранит ссылки/имена» | **Уточнено.** Archive ищет строковый символ DAT, чьё содержимое совпадает с описанием (case-insensitive), и пишет его **имя**; если символ не найден — пишет сырой текст. Unarchive читает строку, ищет символ по имени; при отсутствии символа логирует предупреждение и использует сохранённый текст. |

---

## 1. `KmLib.dll` (new, 2.0)

### 1.1. Метаданные, экспорты, импорты

**Факт.** `KmLib.dll` new — 123 392 байта, ImageBase `0x10000000`, SizeOfImage `0x21000`. Экспорты (9):

| Экспорт | RVA | Назначение |
|---|---:|---|
| `InitializeMenu` | `0xb540` | Инициализация меню/музыки/сервисов/хуков (вызывается из `INIT_MOD` → `KMLIB_INITIALIZEMENU`) |
| `InitializeGamestart` | `0xb9a0` | Консоль/патчи/хуки gamestart (вызывается из `INIT_GAMESTART` → `KMLIB_INITIALIZEGAMESTART`) |
| `InitializeAlways` | `0xb9d0` | Фактически no-op (вызывается из `INIT_ALWAYS` → `KMLIB_INITIALIZEALWAYS`) |
| `MusicSystem_OverrideTrack` | `0x4d60` | Принудительное переключение трека по id инстанса `MUSICTRACK` |
| `MusicSystem_DisableTrackOverride` | `0x5140` | Отмена override, возврат к обычной музыке |
| `GameServices_GetStat` | `0x1690` | Получить стат из подключённого сервиса; без сервиса `-1` |
| `GameServices_SetStat` | `0x16b0` | Установить стат; без сервиса no-op |
| `GameServices_IncrementStat` | `0x16d0` | `GetStat + delta` → `SetStat`; без сервиса no-op |
| `GameServices_UnlockAchievement` | `0x1700` | Открыть достижение; без сервиса no-op |

**Импорты (new):** `KERNEL32.dll` (39 функций, в т.ч. `LoadLibraryA`, `GetProcAddress`, `CreateThread`, `Sleep`, `SetProcessWorkingSetSize`, `K32GetProcessMemoryInfo`, `GlobalMemoryStatusEx`, `GetModuleFileNameW`, `VirtualProtect`, `FlushInstructionCache`), `USER32.dll` (`MessageBoxA`, `SystemParametersInfoW`), `MSVCP140.dll`, `VCRUNTIME140.dll`, UCRT (`api-ms-win-crt-*`), `vdfs32g.dll` (ord1/2/3/15/18), `bass.dll` (17 функций: `BASS_Init`, `BASS_StreamCreateFile`, `BASS_ChannelPlay`, `BASS_ChannelSlideAttribute`, `BASS_Pause`, `BASS_Start`, `BASS_ChannelStop`, …), `imagehlp.dll` (`MapFileAndCheckSumW`).

**Факт.** В old-версии были только `KmSteam.dll`/`KmGog.dll`; в new добавлен `KmDiscord.dll` (флаг 1) и новый набор строк/хуков (`MENU_GAMESTART_HARDCORELEVEL`, `MENUITEM_HARDCORE_DIFFICULTY_SLIDER`, `MENUITEM_HARDCORE_LEVEL_START`, `MENU_CREDITS_BASE`, `MENU_CREDITS_MOTD`, `MENU_TEXT_SAVEGAME_NOT_COMPATIBLE`, `zGamePad.dll`, `*_CanPerformGamepadAction`, `noTrimMemoryOnStartup`, `showMemoryUsage`, `WorkingSet/PrivateUsage/AvailVirtual`, `YOU'RE RUNNING LOW ON MEMORY`, `\GOTHIC_ERRORLOG.TXT`, `ME1_DAY_STD`, `ME2_DAY_STD`, `.OGA`, `NOSOUND`, `KmDiscord.dll`).

**Факт.** Строки `KmLib.dll` (new), релевантные порту: `MUSICZONE`, `MUSICTRACK`, `No music zone definition found for `, `\_WORK\DATA\MUSIC\KM`, `Instance is not a music theme! Instance: `, `No symbol found for id `, `Symbol is not an instance! Symbol id `, `No MusicTrack symbol found!`, `MENU_TEXT_SAVEGAME_NOT_COMPATIBLE`, `DOCUMENTSREADSTATES`, `MENU_VERSION`, `MENU_GAMESTART_HARDCORELEVEL`, `MENUITEM_HARDCORE_DIFFICULTY_SLIDER`, `MENUITEM_HARDCORE_LEVEL_START`, `playVideos`, `Summon_CanPerformGamepadAction`, `Torch_CanPerformGamepadAction`, `Crafting_CanPerformGamepadAction`, `MENU_CREDITS_BASE`, `MENU_CREDITS_MOTD`, `zGamePad.dll`, `Detected old version of zGamePad plugin! Patch can't be applied and gamepad functionalities added by The Chronicles of Myrtana: Archolos will not work correctly.`, `ERROR_LAA`, `musicVolume`, `musicEnabled`, `GameServices_GetStat/SetStat/IncrementStat/UnlockAchievement`.

### 1.2. Модель хуков KmLib (`0x12f0`)

**Факт.** Менеджер хуков KmLib (`0x12f0`) создаёт трамплин: копирует 5 байт цели, дописывает `E9` назад; возвращает структуру `[+4]=target`, `[+8]=replacement`, `[+0x10]=saved`, `[+0x14]=trampoline`, `[+0x18]=5`; установщик патчит цель `E9 rel32` на replacement. Каждый хук при входе временно восстанавливает сохранённые байты, вызывает оригинал через трамплин, затем переустанавливает `E9`. Цепочки хуков на одну цель возможны (несколько вызовов `0x12f0` для одной цели).

**Следствие для порта.** На 3DS нет ни `Gothic2.exe`, ни `VirtualProtect`/`FlushInstructionCache`. Все хуки KmLib — это **спецификация эффектов**, а не код для переноса: каждый эффект реализуется в соответствующем месте порта (см. §4).

### 1.3. `InitializeMenu` (new RVA `0xb540`)

**Факт (дизассемблер new).**

1. Читает INI-опцию `[INTERNAL] noTrimMemoryOnStartup` (default 0); если 0 → `SetProcessWorkingSetSize(GetCurrentProcess(), -1, -1)` — обрезка рабочего набора памяти (Windows-специфично; на 3DS не нужно).
2. Вызывает `0xb520` → `Gothic2.exe 0x465270` с ключом `"3D"` (строки `INTERNAL`, `3D`, `ARCHOLOS_MAINLAND.ZEN`, `World`, `SETTINGS`, `gamePath` в `.rdata`). **Гипотеза:** проверка настройки `INTERNAL/3D` (или аналогичной опции запуска). Если результат 0 — пишет script-переменную `SETTINGS.World = "ARCHOLOS_MAINLAND.ZEN"` при `[0x8cd98c] != 0`, иначе `INTERNAL.gamePath = "ARCHOLOS_MAINLAND.ZEN"` (через `0xb4f0` → `Gothic2.exe 0x461fd0`). В `Gothic.ini` 2.0 есть `[INTERNAL] gamePath=ARCHOLOS_MAINLAND.ZEN` — согласуется с веткой `INTERNAL.gamePath`.
3. Проверяет контрольную сумму `Gothic2.exe`: `GetModuleFileNameW` + `MapFileAndCheckSumW` == `0x8A3EA9`; иначе `ERROR_LAA` (лог/сообщение) и продолжает. Привязка к конкретному бинарнику; в порте убрать.
4. Ставит хуки: `0xef20` (см. §1.6.1), `0x8710`, `0x8c20`, `0x12140` (inline-патчи EXE, см. §1.6.7).
5. Загружает сервисные DLL из таблицы `0x100192c8`: `KmSteam.dll`, `KmGog.dll`, `KmDiscord.dll` (у Discord флаг 1); `GetGameService` + регистрация `0x1c40` (список сервисов `0x10019c4c`, см. §1.9).
6. Создаёт поток `0x1600` (цикл `Sleep(100)` + `0x1ac0` — монитор памяти/ошибок; строка `\GOTHIC_ERRORLOG.TXT`, см. `0xd240` в §1.6.4).
7. Музыка: `0x49c0` (`MusicSystem_InitBass`), `0x4b80` (таблица `MUSICZONE`/`MUSICTRACK`), `0x3740` (музыкальный цикл); музыкальные хуки `0x4e9fd0 → 0x5170`, `0x641f90 → 0x51f0`, `0x4e8ab0 → 0x52d0`, `0x4e7230 → 0x53c0` (см. §1.6.5).

**Факт (порядок в `INIT_MOD`).** `KMLIB_INITIALIZEMENU` вызывается после `INIT_KMLIB` и до хардкор-блока (см. §2.2). На 3DS вызовы `InitializeMenu` должны быть заменены нативными действиями (или no-op для Windows-only частей).

### 1.4. `InitializeGamestart` (new RVA `0xb9a0`)

**Факт.** Вызывает:

- `0x10dd0` — регистрация консольных команд (`FUNC`, `PRINT VAR`, `SET VAR`, `FADE OUT`, `FADE IN`, `DIALOG`, `HOLDTIME`, `GIVE EXP`, `GIVE XP`, `GIVE ITEM`) и установка хуков/патчей: `0x7584f0 → 0x10540`, `0x72e410 → 0xd810`, `0x780610 → 0xda00` (`HERO`), `0x705eb0`/`0x706070 → 0xde80` (`DOCUMENTSREADSTATES`), `0x6cc0a0 → 0x10120`, `0x4816c0 → 0xd240` (монитор памяти), `0x70b570 → 0x10a90`, `0x70ade0 → 0x10b10`, `0x6a1490 → 0x10b90`, `0x496ac0 → 0x10c50`, `0x496cf0 → 0x10d30`, `0x70f8f0 → 0x10740`; однократный патч `0x6c3140 → 0xd1b0` (см. §1.6.4).
- `0x1720` — обход списка callback-объектов `0x10019c4c` (через `__RTDynamicCast`); связанная функция `0x1840` читает `STATUSSCREENSHOW_HOOK.PLAYERGUILD` и `KAPITEL` (статус-экран).

**Факт.** В old-версии аналогом был `0x2a60` → `0x5150` + `0x66b0`.

### 1.5. `InitializeAlways` (new RVA `0xb9d0`)

**Факт.** Через parser (`0x15f0` → `Gothic2.exe 0x78dec0`, `0x15d0` → `0x7938d0`) обращается к script-символам `CURRENTGAMEVERSION` и `GAME_VERSION`; результаты не используются (old делал то же через `0x1690`/`0x1670`). В new DAT: `GAME_VERSION = 101`, `GAME_VERSION_NAME = "v2.0"`, `CURRENTGAMEVERSION = 0`; в old: `GAME_VERSION = 23`, `GAME_VERSION_NAME = "v1.2.11"`.

**Вывод.** `InitializeAlways` для порта — **no-op**. Вся логика `INIT_ALWAYS`, связанная с версией/хардкором, находится в DAT (см. §1.7, §2.2), а не в DLL.

### 1.6. Полная карта хуков и патчей KmLib

#### 1.6.1. Хуки меню/сохранений/хардкора/прогресса/видео (устанавливаются в `0xef20` из `InitializeMenu`)

**Факт.** `0xef20` читает `GAME_VERSION_NAME` в zSTRING `0x10019c98`, ставит хуки через `0x12f0`, затем проверяет ветку `zGamePad.dll` (см. §1.6.6).

| Цель в `Gothic2.exe` | Replacement (RVA KmLib) | Что делает / символы / строки | Для порта |
|---|---|---|---|
| `0x4e0bb0` | `0xd880` | Совместимость сейвов: по меню-пункту слота (`0xcaf0` → EXE `0x42ff30`, парсит `_SLOT`) и `0xcb10` → EXE `0x4392e0` (save entry). Если `[entry+0xb0] != 0` — берёт `MENU_TEXT_SAVEGAME_NOT_COMPATIBLE` (`0xd0e0` → EXE `0x7a2040` `GetString`) и подменяет текст пункта. `+0xb0` = `m_notCompatible`, ставится патчем `MarkSavesNotCompatible` (`0x438013`): `m_verName.ToInt() != SAVE_VERSION` (new `SAVE_VERSION=2`). Вызывает оригинал. | Показывать несовместимые слоты с пометкой `(incompatible)` (см. §1.8) |
| `0x4e4080` | `0xeda0` | Обработчик выбора пункта меню. Вызывает оригинал; если выбранный пункт — `MENUITEM_HARDCORE_DIFFICULTY_SLIDER`: находит `MENUITEM_HARDCORE_LEVEL_START` (`0xd0b0` → EXE `0x4de5f0`) и, если слайдер (`+0x40c`) == 3 (Custom), копирует `ONSELACTION_S[1]` (`+0x234` = `MENU_GAMESTART_HARDCORE_PAGE1`) в `ONSELACTION_S[0]` (`+0x220`), иначе копирует `ONSELACTION_S[2]` (`+0x248` = `MENU_GAMESTART_CONFIRM`). | Логика Hardcore-меню (см. §1.7) |
| `0x4df790` | `0xe330` | При первом вызове ставит `MENU_VERSION := GAME_VERSION_NAME` (`0x10019c98`, `"v2.0"`) через `0xd100` → EXE `0x7a1e90` `SetString`. | Показывать `v2.0` в меню (сейчас порт выводит свою строку в `engine/start_menu.cpp:343–369`) |
| `0x4dcde0` | `0xe420` | Инициализация меню: если меню `MENU_GAMESTART_HARDCORELEVEL` — работает с `MENUITEM_HARDCORE_DIFFICULTY_SLIDER`/`MENUITEM_HARDCORE_LEVEL_START` (подготовка/синхронизация, см. §1.7). | Hardcore-меню |
| `0x6c5ed0` | `0xdad0` | Waynet-хук; использует parser `SetInstance("SELF",...)`, кэш/валидация путей (`0x115f0/0x11860/0x116d0`). | Внутренний хук загрузки/waynet; в порте не нужен (свой waynet), проверить только если понадобится поведение `SetInstance` |
| `0x7acdb0` | `0xdbd0` | Деструктор `zCWaynet`; кэш/валидация. | Не нужен |
| `0x7b0330` | `0xdac0` | Waynet-хук (jmp `0xd680` + кэш). | Не нужен |
| `0x7b2200` | `0xdce0` | Waynet `Unarchive`/`Archive`: строит map из списка `[ebx+0x30]` (ключ `+0x5c`), кэш/валидация. | Не нужен |
| `0x7af620` | `0xdab0` | Waynet-хук → `ret 1` (заглушка). | Не нужен |
| `0x43d620` | `0xe610` | `oCViewProgressBar::Init`: создаёт/настраивает вспомогательный zCView-подобный объект (`0x10019c28`, ctor `0xccd0`, vtable `0x10015da4`) и зеркалирует прогресс-бар `[0xab0884+0x8c]` (`SetPos(0,0)`, `SetSize(w, 0x2000)`). | Кастомный прогресс-бар; на 3DS — no-op/по желанию (см. §1.12) |
| `0x43d7b0` | `0xe790` | `oCViewProgressBar::SetText`: зеркалирует текст во второй объект (`0x10019c0c`, vtable `0x10015e00`). | То же |
| `0x43dd80` | `0xe850` | `oCViewProgressBar::SetProgress`: зеркалирует прогресс. | То же |
| `0x42b940` | `0xe940` | Читает INI `[GAME] playVideos` (default 1); если != 1 — не вызывает оригинал и возвращает 0; иначе вызывает оригинал. **Гипотеза:** оригинал — проигрывание видео/интро (по строкам и контексту `playVideos`). | Учитывать `playVideos` при показе роликов; на 3DS проверять `Gothic::settingsGetI("GAME","playVideos")` |

#### 1.6.2. Waynet-хуки (детали)

**Факт.** Пять хуков (`0x6c5ed0`, `0x7acdb0`, `0x7b0330`, `0x7b2200`, `0x7af620`) относятся к `zCWaynet`/загрузке мира и работают с кэшем/проверкой путей; `0x7af620` возвращает `1`. `0xdce0` строит `map` из списка `[ebx+0x30]` по ключу `+0x5c`. Точная семантика каждого кэша не расшифровывалась; на порт (собственный `World`/waynet) переносить не требуется.

#### 1.6.3. Инвентарь и документы (`0xde80`, ставится в `InitializeGamestart`)

**Факт.** `0xde80` — хуки `0x705eb0`/`0x706070` (`oInventory`): компаратор сортировки предметов, учитывает массив `DOCUMENTSREADSTATES` (`MAX_DOCUMENTSREADSTATES=800`) и сортирует прочитанные/непрочитанные документы (индикатор непрочитанных документов). В `ZARCHOLOS.PATCH` также включается `[GAME] showUnreadDocsIndicator=1`.

**Для порта.** Если в 2.0 используется индикатор непрочитанных документов (`DOCUMENTSREADSTATES`, i=45374, `fi=[82,6]`), реализовать сортировку/пометку в UI инвентаря/журнала; сам хук EXE не нужен.

#### 1.6.4. Хуки, устанавливаемые в `InitializeGamestart` (`0x10dd0`)

**Факт.**

| Цель в `Gothic2.exe` | Replacement | Что делает / примечание |
|---|---|---|
| `0x7584f0` | `0x10540` | Временно патчит `0x4f9ee0` и `0x4f10f0` (`0x7ca0`), ставит `byte [0x10019ccc]=1`, вызывает оригинал `0x7584f0`, затем восстанавливает (`0x7da0`) и сбрасывает флаг. Точное назначение оригинальной функции не расшифровано (гипотеза: защита/обход проверки при вызове). |
| `0x72e410` | `0xd810` | Условный вызов оригинала: если `0xca60` → EXE `0x738720` возвращает ненулевое, вызывает оригинал `0x72e410`; иначе не вызывает (возвращает сохранённое?). |
| `0x780610` | `0xda00` | Если первый строковый аргумент == `"HERO"` — возвращает `[0xab2684]` (указатель героя), иначе вызывает оригинал. |
| `0x705eb0`, `0x706070` | `0xde80` | Сортировка инвентаря с учётом `DOCUMENTSREADSTATES` (см. §1.6.3). |
| `0x6cc0a0` | `0x10120` | Прозрачная обёртка: вызывает оригинал `0x6cc0a0`; если результат 0 — вызывает `0x0f550`; затем восстанавливает хук. |
| `0x4816c0` | `0xd240` | Монитор памяти: `K32GetProcessMemoryInfo`, `GlobalMemoryStatusEx`, INI `[DEBUG] showMemoryUsage`, строки `WorkingSet: %d MB`, `PrivateUsage: %d MB`, `AvailVirtual: %d MB`, `YOU'RE RUNNING LOW ON MEMORY`, `\GOTHIC_ERRORLOG.TXT`. Поток `0x1600` (`Sleep(100)` + `0x1ac0`) также относится к мониторингу памяти. |
| `0x70b570` | `0x10a90` | Вызывает `0xca00` на `[edi+0xa0]+0x668`, затем оригинал `0x70b570`. |
| `0x70ade0` | `0x10b10` | Аналогично для `0x70ade0`. |
| `0x6a1490` | `0x10b90` | Внутренний хук с проверкой объекта (`0x134e3`, поля `+0x2c4` и т.п.). |
| `0x496ac0` | `0x10c50` | Внутренний хук (проверка `[ebx+0x4ac]`, `0x134e3`). |
| `0x496cf0` | `0x10d30` | Внутренний хук: вызывает оригинал `0x496cf0`, проверяет `[edi+0x148]`, `[edi+0x4ec]`, ставит флаг `[edi+0x55c] |= 0x20` и обнуляет `[edi+0xcc]` при условиях. |
| `0x70f8f0` | `0x10740` | Крупный внутренний хук (331 инструкция; работа со списками/объектами). |
| `0x6c3140` | `0xd1b0` (патч 4 байта, `0x7ca0`) | Однократный патч: `0xd1b0` восстанавливает оригинал `0x6c3140`, вызывает `0xd190`, `0x15b0`, при условиях обнуляет `[esi+0x9ac]`, затем снова ставит патч `0xd1b0`. |

**Гипотеза.** Назначение большинства внутренних хуков (`0x7584f0`, `0x72e410`, `0x70b570`, `0x70ade0`, `0x6a1490`, `0x496ac0`, `0x496cf0`, `0x70f8f0`) — исправления/обходы багов оригинального `Gothic2.exe` (бой/инвентарь/сохранения/статус). В порте они не воспроизводятся буквально; при необходимости их эффект проверяется по игровым сценариям (см. §4.5).

**Факт.** `0x10dd0` также регистрирует консольные команды KmLib: `FUNC`, `PRINT VAR`, `SET VAR`, `FADE OUT`, `FADE IN`, `DIALOG`, `HOLDTIME`, `GIVE EXP`, `GIVE XP`, `GIVE ITEM`.

#### 1.6.5. Музыкальные хуки (устанавливаются в `InitializeMenu`)

**Факт.**

| Цель в `Gothic2.exe` | Replacement | Что делает |
|---|---|---|
| `0x4e9fd0` | `0x5170` | Вызывает оригинал, затем `0x4830` (читает `[SOUND] musicEnabled`/`musicVolume` и применяет к BASS). |
| `0x641f90` | `0x51f0` | Перехватывает имя темы, сохраняет в map/строку `0x100192e0`; при `[0x10019b9c]==0` вызывает `0x4450(theme)` (обычное воспроизведение через BASS). |
| `0x4e8ab0` | `0x52d0` | Аналогично `0x51f0`, особая проверка `ME1_DAY_STD`. |
| `0x4e7230` | `0x53c0` | `BASS_Pause`/`BASS_Start` (пауза/возобновление музыки). |

**Факт.** BASS-инициализация: `0x49c0` (`BASS_Init`), `0x4b80` (таблица `MUSICZONE`/`MUSICTRACK`), `0x3740` (цикл музыки). Путь к файлам: `\_WORK\DATA\MUSIC\KM\<FILENAME>.OGA` (строка `\_WORK\DATA\MUSIC\KM`; в `KM_Music.mod` файлы лежат как `02.OGA` … `68.OGA`, `NOSOUND.OGA`).

**См. §1.10** — `MusicSystem_OverrideTrack`/`DisableTrackOverride` и скриптовые обёртки.

#### 1.6.6. Условная ветка `zGamePad.dll` (в `0xef20`)

**Факт.** `0xef20` проверяет наличие `zGamePad.dll` (загружена ли, и PE CheckSum `[base+e_lfanew+0x58] == 0x9901A`). Если DLL нет/не та версия — `MessageBoxA` с текстом «Detected old version of zGamePad plugin! Patch can't be applied and gamepad functionalities added by The Chronicles of Myrtana: Archolos will not work correctly.» и ранний возврат из `0xef20` (остальные хуки из `0xef20` при этом уже/ещё? — по дизассемблеру проверка идёт после установки основных хуков; ветка zGamePad просто не ставится). Если DLL подходит, ставятся хуки на её смещения:

| Смещение в `zGamePad.dll` (от базы) | Replacement KmLib | Что делает |
|---|---|---|
| `0x16ea0`, `0x274e0`, `0x37120`, `0x47090` | `0xea40` | Вызывает скриптовую функцию `Summon_CanPerformGamepadAction` (через `0xd140`) и возвращает bool. |
| `0x274d0` | `0xeb10` | Вызывает `Torch_CanPerformGamepadAction` и возвращает bool. |
| `0x172f0`, `0x27950`, `0x37570`, `0x474c0` | `0xebe0` | Вызывает `Crafting_CanPerformGamepadAction` и возвращает bool. |
| `0x37160` | `0xecb0` | Возвращает true, если активно/видимо меню `MENU_CREDITS_BASE` или `MENU_CREDITS_MOTD` (`0xcae0` → EXE `0x4db140`, поля `+0xc24`, `+0xc44`). |

**Факт.** В new DAT у `Summon_CanPerformGamepadAction` (i=142245, `fi=[5275,216]`), `Torch_CanPerformGamepadAction` (i=71920, `fi=[381,42]`), `Crafting_CanPerformGamepadAction` (i=150672, `fi=[6614,38]`) **нет ни одного вызова из DAT** — их вызывает только плагин `zGamePad.dll` (через KmLib-хуки).

**Факт.** В установке 2.0 `zGamePad.dll` в `system\` отсутствует, поэтому в оригинале на Windows эти хуки не ставятся (и `MessageBoxA` не показывается, т.к. проверка, вероятно, только при наличии файла; **гипотеза** — уточнить по дизассемблеру `0xef20`). На 3DS `zGamePad` не нужен; если порт сам обрабатывает геймпад-кнопки, условия `CONTROLS.GAMEPAD.OVERLAY` из `KM_GamepadConfig.mod` нужно реализовать нативно (см. §3.5).

#### 1.6.7. Inline-патчи EXE (`0x8710`, `0x8c20`, `0x12140`; вызовы из `InitializeMenu`)

**Факт.** Три функции KmLib патчат код `Gothic2.exe` через `VirtualProtect`/`FlushInstructionCache` и перенаправляют вызовы на функции KmLib `0x8650`, `0x8680`, `0x86b0`, `0x86e0`, `0x8050`, `0x8060`, `0x8350`, `0x85c0`, `0x85f0`, `0x8620`, `0x85a0`, `0x12070`, `0x120e0`, `0x12110`. Среди эффектов: ускорение/формат сохранений, save ASCII (`0x6c5884`), загрузка мира, waynet, списки.

**Факт.** `0x8060` читает INI `[GAME] forceAsciiScriptsSave` и `forceAsciiWorldSave`, патчит `0x51ae09` (`0x500000`/`0x1900000`) и обрабатывает `SAVEDAT.SAV`.

**Гипотеза.** Точное соответствие каждого из `0x8710/0x8c20/0x12140` и каждой функции `0x8xxx/0x12xxx` конкретному формату сейва не документировано; для порта важны только наблюдаемые эффекты: ASCII-совместимость `SAVEDAT.SAV`/`SAVEDAT.SAV`-подобных файлов и ускорение сохранений/загрузки. В порте свой формат сейвов (`engine/game_save.cpp`, `engine/saves.h`), поэтому патчи не переносятся; при обмене сейвами с ПК-версией учитывать `SAVE_VERSION=2` и ASCII-флаг.

### 1.7. Hardcore-режим (2.0)

#### 1.7.1. Данные `MENU.DAT` (new)

**Факт.**

| Символ | i | fi | Значение/примечание |
|---|---:|---|---|
| `MENU_VERSION` | 593 | `[4,1]` | string, `''`; подменяется хуком `0xe330` на `GAME_VERSION_NAME` (`"v2.0"`) |
| `HARDCORE` (MENU.DAT) | 810 | `[20,95]` | var; используется в `MENUITEM_MAIN_NEWGAME` (выбор `MENU_HARDCORE_WARNING_FIRSTTIME` vs `MENU_GAMESTART_CONFIRM`) и `MENU_STATUS` (`KM_status_back_Hardcore.tga` vs `KM_status_back.tga`) |
| `MENU_GAMESTART_HARDCORELEVEL` | 596 | `[5,7]` | меню, `BACKPIC="menu_ingame.tga"`, 9 items |
| `MENUITEM_HARDCORE_DIFFICULTY_SLIDER` | 599 | `[5,59]` | choicebox (`TYPE=5`), `TEXT="Expert|Master|Madness|Custom"`, `ONCHGSETOPTION="Hardcore_Difficulty"`, `ONCHGSETOPTIONSECTION="HARDCORE"` |
| `MENUITEM_HARDCORE_LEVEL_START` | 606 | `[5,157]` | `TEXT="Next"`, `ONSELACTION=SEL_ACTION_STARTMENU=2`, `ONSELACTION_S[0]="MENU_GAMESTART_CONFIRM"`, `[1]="MENU_GAMESTART_HARDCORE_PAGE1"`, `[2]="MENU_GAMESTART_CONFIRM"` |
| `MENU_GAMESTART_HARDCORE_PAGE1..8` | — | — | страницы Custom-настроек (`MENUITEM_HARDCORE_*`), пишут INI `[HARDCORE]` через `ONCHGSETOPTION` |
| `MENU_GAMESTART_CONFIRM` | 801 | — | `MENUITEM_GAMESTART_CONFIRM_YES` (`ONSELACTION=SEL_ACTION_CLOSE=4`, `ONSELACTION_S="NEW_GAME"`), `_NO` |
| `MENU_TEXT_MAINMENU_HARDCORE_FIRSTTIME_01/02`, `MENU_TEXT_MAINMENU_HARDCORE_NOCHANGE_01`, `MENU_TEXT_HARDCORE_HEADLINE` | — | — | тексты предупреждений/заголовков |

**Факт.** `0xe420`/`0xeda0` (KmLib) работают с `MENU_GAMESTART_HARDCORELEVEL`: при выборе `MENUITEM_HARDCORE_DIFFICULTY_SLIDER` они проверяют индекс слайдера (`+0x40c`) и подменяют `ONSELACTION_S[0]` у `MENUITEM_HARDCORE_LEVEL_START`: для Custom (3) — на `MENU_GAMESTART_HARDCORE_PAGE1`, иначе — на `MENU_GAMESTART_CONFIRM`.

#### 1.7.2. Данные `GOTHIC.DAT` (new)

**Факт.**

| Символ | i | typ/flags | fi | Значение/роль |
|---|---:|---|---|---|
| `HARDCORE` | 943 | INT, const (`flags=1`) | `[1,49]` | Начальное 0. Читается 471 раз (гейтит хардкор-механику). Пишется только `HARDCORETIER0..3COMMAND` (присваиванием значения const-символу в VM). В old DAT отсутствует. |
| `HARDCORE_DIFFICULTY` | 47853 | INT, var | `[141,2]` | Начальное 0; заполняется в `STARTUP_GLOBAL` из INI `[HARDCORE] Hardcore_Difficulty` |
| `INITIALISHARDCORE` | 949 | INT, var | `[1,59]` | Начальное 0; в `INIT_ALWAYS` на новой игре получает `HARDCORE`, при загрузке сравнивается с текущим `HARDCORE` |
| `HARDCORE_*` (27+ переменных) | — | INT, var | — | `HARDCORE_ENEMY_HP_LOW/MID/CRAWLER/MIDHIGH/HIGH/WANTEDPOSTER/BOSS`, `..._DMG_*`, `HARDCORE_HPPERLEVEL`, `HARDCORE_MPPERLEVEL`, `HARDCORE_PNPERLEVEL`, `HARDCORE_EXPFORPARTYMEMBER`, `HARDCORE_BIGGERPMDEBTS`, `HARDCORE_ENEMY_BODYINTERRUPTABLE`, `HARDCORE_ENEMY_ATTACKIMMEDIATELY`, `HARDCORE_IFRAMES`, `HARDCORE_ENEMY_SCALECRITCHANCE`, `HARDCORE_ENEMY_HEALINWATER`, `HARDCORE_FOODBONUS`, `HARDCORE_RANDOMFAI`, `HARDCORE_HARDERBOSSES`, `HARDCORE_DROPFROMMONSTERS`, `HARDCORE_LESSXPFROMAMBIENTNPC`, `HARDCORE_BUFFWEAKHUMANNPC`, `HARDCORE_RANDOMEVENTS`, `HARDCORE_FOLLOWINWATER`, `HARDCORE_HEALING`, `HARDCORE_HARDERBEGINNING`, `HARDCORE_HEALINGONLOAD`, `HARDCORE_TEACHING`, `HARDCORE_WEAKPARTYMEMBER`, `HARDCORE_ENEMY_FELLDOWN_BUFF`, `HARDCORE_REBOUNDDAMAGE`, `HARDCORE_WEAPONBUFF_*` и др. |
| `HARDCORETIER0..3COMMAND` | 105057/105059/105061/105063 | FUNC, `flags=3` | `[4242, 3203..3279]` | Устанавливают `HARDCORE = 0/1/2/3`, сбрасывают `HARDCORE_*` в 0 и вызывают `HARDCORECOMMAND_UPDATESTATS`. Вызываются консольными командами `hardcore tier 0..3` (регистрируются в `INITCONSOLECOMMANDS`, i=105093, `fi=[4242,3621]`; строки `hardcore tier 0..3`). |
| `INITCONSOLECOMMANDS` | 105093 | FUNC | `[4242,3621]` | Регистрирует консольные команды `CC_REGISTER`, в т.ч. `hardcore tier 0..3`. Вызывается из `INIT_FEATURES_GAMESTART` (`11098216`). |

**Факт (`INIT_MOD`, i=71660, тело `2131163`, `fi=[313,6]`).**

1. `ONCE` (повторный вход — возврат).
2. `ISGOTHIC` → если G1 — возврат.
3. `MEM_INITALL`.
4. Если `ARCHOLOSPATCHESAPPLIED == 0` → `MEM_FATAL(ERROR_UNION)` **и `RSR`** (ранний возврат).
5. `INIT_KMLIB`; `KMLIB_INITIALIZEMENU`.
6. Если `HARDCORE != 0` и `MEM_GOTHOPTSECTIONEXISTS("HARDCORE")`: 27 вызовов `MEM_SETGOTHOPT("HARDCORE", ...)`:

| Ключ INI `[HARDCORE]` | Значение |
|---|---|
| `Hardcore_Difficulty` | `"0"` |
| `Hardcore_HPPerLevel` | `"5"` |
| `Hardcore_MPPerLevel` | `"1"` |
| `Hardcore_PNPerLevel` | `"10"` |
| `Hardcore_ExpForPartyMember` | `"2"` |
| `HardCore_BiggerPMDebts` | `"1"` |
| `HardCore_Enemy_BodyInterruptable` | `"0"` |
| `HardCore_Enemy_HP_Low` | `"1"` |
| `HardCore_Enemy_DMG_Low` | `"1"` |
| `HardCore_Enemy_ScaleCritChance` | `"1"` |
| `HardCore_Enemy_FellDown_Buff` | `"0"` |
| `HardCore_Enemy_AttackImmediately` | `"0"` |
| `HardCore_IFrames` | `"0"` |
| `HardCore_Enemy_HealInWater` | `"1"` |
| `HardCore_FoodBonus` | `"1"` |
| `HardCore_RandomFAI` | `"1"` |
| `HardCore_HarderBosses` | `"1"` |
| `HardCore_DropFromMonsters` | `"1"` |
| `HardCore_LessXPFromAmbientNPC` | `"1"` |
| `HardCore_BuffWeakHumanNPC` | `"1"` |
| `HardCore_RandomEvents` | `"1"` |
| `HardCore_FollowInWater` | `"0"` |
| `HardCore_Healing` | `"1"` |
| `HardCore_HarderBeginning` | `"1"` |
| `HardCore_HealingOnLoad` | `"1"` |
| `HardCore_Teaching` | `"1"` |
| `HardCore_WeakPartyMember` | `"1"` |

(Обратить внимание на регистр: `Hardcore_*` для первых пяти, `HardCore_*` для остальных — именно так в DAT и в `MENU.DAT`.)

**Факт (`STARTUP_GLOBAL`, i=150817, тело `11099911`, `fi=[6621,357]`, вызывается из `GameSession::initScripts`/`startup_global`).**

- Если `HARDCORE == 0` → выход (переменные не трогаются).
- Читает `[HARDCORE] Hardcore_Difficulty` через `MEM_GETGOTHOPT` → `STR_TOINT` → `HARDCORE_DIFFICULTY`.
- Ветвление по `HARDCORE_DIFFICULTY`:
  - `0` (Expert): фиксированные значения (HP/DMG множители = 1, HP/level = 10, MP/level = 2, PN/level = 10, ExpForPartyMember = 0, BiggerPMDebts = 0, BodyInterruptable = 0, AttackImmediately = 0, IFrames = 0, ScaleCritChance = 0, HealInWater = 0, FoodBonus = 0, RandomFAI = 0, HarderBosses = 0, DropFromMonsters = 0, LessXP = 0, BuffWeak = 0, RandomEvents = 0, FollowInWater = 0, Healing = 0, HarderBeginning = 1, HealingOnLoad = 0, Teaching = 0, WeakPartyMember = 0, FellDown_Buff = 0).
  - `1` (Master): следующий фиксированный набор (HP/DMG = 2, HP/level = 5, MP/level = 1, PN/level = 9, ExpForPartyMember = 1, BiggerPMDebts = 1, …).
  - `2` (Madness): третий фиксированный набор (HP/DMG = 3, …).
  - иначе (3 = Custom): каждый ключ читается из INI `[HARDCORE]` через `MEM_GETGOTHOPT` + `STR_TOINT` (соответствие ключей — таблица выше).
- В конце пишет `HARDCORE_DIFFICULTY` в `MEM_INFO` (лог).

**Факт (`INIT_ALWAYS`, i=150824, тело `11107941`, `fi=[6621,1245]`).**

- `KMLIB_INITIALIZEALWAYS` (no-op).
- `INIT_FEATURES_ALWAYS`.
- Если `_MOD_LOADED == 0` (новая игра): `INITIALISHARDCORE = HARDCORE` (строка `11108280`).
- Проверка версии: если `CURRENTGAMEVERSION != GAME_VERSION` → `MEM_INFO("Changing version from ...")` + `APPLYRETROFIXES(CURRENTGAMEVERSION, GAME_VERSION)`.
- Если `_MOD_LOADED != 0` (загрузка сейва):
  - `!HARDCORE && INITIALISHARDCORE` → `MEM_FATAL("Trying to launch hardcore savegame on a non-hardcore version of the game!")` и `RSR`.
  - `HARDCORE && !INITIALISHARDCORE` → `MEM_FATAL("Trying to launch non-hardcore savegame on a hardcore version of the game!")` и `RSR`.
- Далее — прочие правки (MDS, `MARVIN_LOADBETTERSNEAK`, `BUFF_MAGICRUNE_TIMER` и т.д.).

**Факт (`INIT_GAMESTART`, i=150822; `INIT_GLOBAL`, i=150830).** `INIT_GAMESTART` вызывает `KMLIB_INITIALIZEGAMESTART`, `INIT_FEATURES_GAMESTART` (внутри — `INITCONSOLECOMMANDS`, `INIT_ACHIEVEMENTS_GAMESTART`, …), и при `TARGET_DEBUG && GAME_RUNTIMECONFIG` — `CALLAFTERWORLDLOADED(150821)`. `INIT_GLOBAL` вызывает `INIT_GAMESTART` (если `_MOD_INIT == 0`), затем `INIT_ALWAYS`, затем ставит `_MOD_INIT=1`, `_MOD_LOADED=1`.

**Открытый вопрос (факт + пробел).** Каким именно путём в штатном меню 2.0 выставляется `HARDCORE=1..3` (консольные команды `hardcore tier N` зарегистрированы, но их вызов из `MENU.DAT` не найден; в `ZARCHOLOS.PATCH` и `KmLib.dll` строк `HARDCORE`/`HARDCORETIER` нет). Возможные варианты: (а) ввод консольной команды пользователем/лаунчером; (б) вызов через консольную команду `FUNC`/`STARTMENU` движка; (в) запись const-символа движком/плагином вне DAT. **Перед реализацией порта проверить на реальном запуске/в логе**; в порте можно явно реализовать включение Hardcore при выборе сложности (запись `HARDCORE` = индекс сложности и вызов `STARTUP_GLOBAL`-логики), не дожидаясь консоли.

### 1.8. Совместимость сохранений

**Факт.**

- `SAVE_VERSION` (new `GOTHIC.DAT`, i=967, `fi=[3,4]`) = **2**; в old = 1. `GAME_VERSION` = 101, `GAME_VERSION_NAME="v2.0"`, `CURRENTGAMEVERSION` = 0 (var).
- `ZARCHOLOS.PATCH`, секция `MarkSavesNotCompatible` (строки 810–828): по адресу `0x438013` (в `oCGame`/загрузке списка сейвов) перед оригинальным кодом:
  ```
  lea ecx, [edi+0x9C]   ; m_verName
  call 0x59D0F0         ; zSTRING::ToInt
  cmp eax, 2            ; SAVE_VERSION
  je compatible
  not_compatible: eax=1; jmp end
  compatible:     eax=0
  end: mov [edi+0xB0], eax   ; m_notCompatible
  ```
- `KmLib.dll` хук `0x4e0bb0 → 0xd880`: для каждого пункта слота (`0xcb10` → `0x4392e0`) проверяет `[entry+0xb0]`; если != 0 — подменяет текст пункта строкой `MENU_TEXT_SAVEGAME_NOT_COMPATIBLE` (в new `MENU.DAT` i=261 = `"(incompatible)"`).
- `ZARCHOLOS.PATCH` также: `DoNotHideSaveInfoWhenNotCompatible` (строки 830–836, NOP в `0x42EB91/0x42EFCF/0x42F04C/0x42F0BE/0x42F0DA`), `DoNotSetSaveNameToXXXWhenNotCompatible` (838–840, NOP в `0x42F698`), `Force save directory` (строки 245–253, каталог `"TheChroniclesOfMyrtana_MotD"`), `SaveSavedatASCII` (`0x6c5875 = 0x01`, строки 876–878), `FixSaveMenuItemLeak` (400–435).
- `INIT_ALWAYS` дополнительно блокирует загрузку сейва при несовпадении `HARDCORE` и `INITIALISHARDCORE` (`MEM_FATAL`, см. §1.7.2).

**Для порта (факты о текущем состоянии).**

- `engine/game_save.cpp:17` — `SAVE_VERSION = 1` (внутренний формат порта); `engine/saves.h:26–27` — `SAVE_MAGIC='G3SV'`, `SAVE_HEADER_VERSION=1`; `engine/game_save.cpp:217` — проверка `in.u32v() != SAVE_VERSION`.
- `port/opengothic/src/og_runtime.cpp` — `saveSlot`/`loadSlot`, файлы `save_slot_N.sav`; `SaveInfo` (title/world/day/time/chapter/playSeconds/savedAt/thumb).
- **Не менять глобально `SAVE_VERSION=1`** (план §5, строки 225–230): хранить версию контента/мода отдельно (например, поле `contentVersion`/`modCompat` в заголовке слота порта), помечать несовместимые слоты (2.0 vs 1.2.11, Hardcore vs non-Hardcore) и показывать причину; проверять заголовок до освобождения сессии.
- Слоты ПК-версии 2.0 имеют `m_verName` = `SAVE_VERSION` (2); в порте при импорте/чтении чужих слотов проверять версию по аналогии с `MarkSavesNotCompatible`.

### 1.9. `GameServices_*`

**Факт (DLL).**

- Экспорты `GameServices_GetStat(int/const char*)` (RVA `0x1690`), `GameServices_SetStat` (`0x16b0`), `GameServices_IncrementStat` (`0x16d0`), `GameServices_UnlockAchievement` (`0x1700`) делегируют объекту из `0x1bb0` (первый `IGameService` в списке `0x10019c4c`, через `__RTDynamicCast`).
- При отсутствии сервиса: `GetStat` возвращает `-1`; `SetStat`/`IncrementStat`/`UnlockAchievement` — no-op. `IncrementStat` = `GetStat + delta` → `SetStat` (при отсутствии сервиса `GetStat=-1` и `SetStat` no-op).
- Сервисные DLL загружаются в `InitializeMenu` из таблицы `0x100192c8`: `KmSteam.dll` (`0x100153cc`), `KmGog.dll` (`0x100153d8`), `KmDiscord.dll` (`0x100153e4`, флаг 1). В установке 2.0 присутствуют `KmSteam.dll` и `KmDiscord.dll`, `KmGog.dll` отсутствует.
- `KmSteam.dll` — Steam API stats/achievements + Rich Presence (`#Status_InMenu`, `#Status_InGame`, `GETPLAYERGUILDRICHPRESENCEID`); `KmDiscord.dll` — Discord IPC. На 3DS не используются.

**Факт (DAT new, `fi=[114,...]`).**

- `INIT_ACHIEVEMENTS_GAMESTART` (i=46609, `fi=[114,71]`): через `KMLIB_GETPROCADDRESS` получает 3 указателя:
  - `GameServices_UnlockAchievement` → `_KMLIB_GAMESERVICES_UNLOCKACHIEVEMENT_PTR` (i=46606)
  - `GameServices_GetStat` → `_KMLIB_GAMESERVICES_GETSTAT_PTR` (i=46607)
  - `GameServices_IncrementStat` → `_KMLIB_GAMESERVICES_INCREMENTSTAT_PTR` (i=46608)
  затем `FF_APPLYONCEEXT(150812, 10000, 1)` (отложенная инициализация). Вызывается из `INIT_FEATURES_GAMESTART` (`11098396`).
- `GAMESERVICES_UNLOCKACHIEVEMENT(ACHIEVEMENT)` (i=46610, `fi=[114,80]`): `PRINTD`; если `HLP_STRCMP(ACHIEVEMENT, "")` → возврат; иначе `CALL_CSTRINGPTRPARAM(ACHIEVEMENT)` + `CALL__CDECL(_PTR)`. Вызовов в new DAT: **66** (в old: 52). Примеры имён: `"ACHIEVEMENT_1".."ACHIEVEMENT_51"` и др.
- `GAMESERVICES_GETSTAT(STAT)` (i=46612, `fi=[114,93]`, `flags=3`): `PRINTD`, `CALL_CSTRINGPTRPARAM(STAT)`, `CALL__CDECL(_PTR)`, `CALL_RETVALASINT`. Вызовов: **1** (внутри `GAMESERVICES_INCREMENTSTATANDCHECKACHIEVEMENT`).
- `GAMESERVICES_INCREMENTSTAT(STAT, VALUE)` (i=46614, `fi=[114,101]`): `PRINTD`; если `HLP_STRCMP(STAT, "")` → возврат; `CALL_INTPARAM(VALUE)`, `CALL_CSTRINGPTRPARAM(STAT)`, `CALL__CDECL(_PTR)`. Вызовов: **1** (внутри `INCREMENTSTATANDCHECKACHIEVEMENT`).
- `GAMESERVICES_INCREMENTSTATANDCHECKACHIEVEMENT(STAT, VALUE, ACHIEVEMENT, REQUIREDVALUE)` (i=46617, `fi=[114,115]`): `PRINTD`; если `HLP_STRCMP(ACHIEVEMENT, "")` → возврат; `STATVALUE = GAMESERVICES_GETSTAT(STAT)`; если `STATVALUE == -1` (`PUSHI 1; NEGATE; EQ`) → возврат; `PRINTD`; `GAMESERVICES_INCREMENTSTAT(STAT, VALUE)`; если `STATVALUE + VALUE >= REQUIREDVALUE` → `GAMESERVICES_UNLOCKACHIEVEMENT(ACHIEVEMENT)`. Вызовов: **40** (в old: 30).
- `GameServices_SetStat` в new/old DAT **не обёрнут** (символа `GAMESERVICES_SETSTAT` нет), хотя экспорт в DLL есть.

**Для порта.** Достаточно перехватить `KMLIB_GETPROCADDRESS` (возвращать ненулевой sentinel) и/или перехватить `GAMESERVICES_*` на уровне VM:
- `GAMESERVICES_GETSTAT` → `-1` (нет сервиса) или локальный счётчик (0), если решено эмулировать;
- `GAMESERVICES_UNLOCKACHIEVEMENT`/`INCREMENTSTAT` → no-op или локальный лог/счётчик;
- `GAMESERVICES_INCREMENTSTATANDCHECKACHIEVEMENT` можно оставить скриптовым (он сам корректно выйдет при `GetStat == -1`), либо перехватить целиком.
- **Не допускать** вызова `CALL__CDECL` с нулевым указателем (см. §2.3).

### 1.10. `MusicSystem_OverrideTrack` / `MusicSystem_DisableTrackOverride`

**Факт (DLL).**

- `MusicSystem_OverrideTrack(int trackId)` (RVA `0x4d60`):
  - Проверяет символ `MUSICTRACK`; находит символ по `trackId` и проверяет, что это инстанс, чей parent-chain включает `MUSICTRACK`. Ошибки (строки DLL): `No MusicTrack symbol found!`, `No symbol found for id `, `Symbol is not an instance! Symbol id `, `Instance is not a music theme! Instance: `.
  - Ставит флаг `[0x10019b9c] = 1`.
  - Заполняет структуру трека через `0x22a0` → EXE `0x792fa0`, вызывает `0x4220` (`MusicSystem_PlayTrack`): BASS играет `\_WORK\DATA\MUSIC\KM\<FILENAME>.OGA`.
- `MusicSystem_DisableTrackOverride()` (RVA `0x5140`):
  - `[0x10019b9c] = 0`.
  - Если `[0x100192f0] != 0` — вызывает `0x4450` с сохранённой строкой темы (возобновление обычной зоны/трека).

**Факт (DAT new, `fi=[133,...]`).**

- `MUSIC_OVERRIDETRACK(TRACK)` (i=47327, `fi=[133,1058]`): `KMLIB_GETPROCADDRESS("MusicSystem_OverrideTrack")` **без проверки на 0** → `CALL__CDECL(TRACK)`; перед вызовом: `MUSIC_CURRENTOVERRIDE = TRACK`, `PRINTD("Music override: " + _PM_INSTNAME(TRACK))`. Вызовов: **133** (в old: 52).
- `MUSIC_DISABLEOVERRIDE()` (i=47330, `fi=[133,1072]`): `KMLIB_GETPROCADDRESS("MusicSystem_DisableTrackOverride")` → `PRINTD("Music override disabled")` → `MUSIC_CURRENTOVERRIDE = 0` → `CALL__CDECL`. Вызовов: **91** (в old: 33).
- `INIT_MUSICSYSTEM_ALWAYS` (i=47332, `fi=[133,1083]`, вызывается из `INIT_FEATURES_ALWAYS`): если `MUSIC_CURRENTOVERRIDE != 0` → `MUSIC_OVERRIDETRACK(MUSIC_CURRENTOVERRIDE)`, иначе `MUSIC_DISABLEOVERRIDE()`.
- `MUSIC_CURRENTOVERRIDE` (i=47326, `fi=[133,1054]`) — var INT, начальное 0.

**Факт (музыкальные данные 2.0).**

- В new DAT **нет** `C_MUSICTHEME`/`MUSICTHEME` (в old тоже? в new точно отсутствуют; в `KM_Music.mod` — 71 `.OGA`, в старом моде — 42 `.OGG`).
- `MUSICTRACK` (i=47180, `fi=[133,1]`): класс, 13 полей: `FILENAME` (string), `LOOPOFFSETDURATION`, `LOOPFADEOUTSLIDEDURATION`, `LOOPFADEINSLIDEDURATION`, `LOOPSTARTINGPOSITION`, `FADEOUTSLIDEDURATION`, `FADEINSLIDEDURATION`, `STARTINGPOSITIONS` (int[10]), `STARTNEXTTRACKFROMSTARTINGPOSITION`, `RESERVED1..4`. В old — 8 полей (без `LOOPFADEOUTSLIDEDURATION`, `LOOPFADEINSLIDEDURATION`, `LOOPSTARTINGPOSITION`, `STARTINGPOSITIONS`, `STARTNEXTTRACKFROMSTARTINGPOSITION`).
- `MUSICZONE` (i=47274, `fi=[133,681]`): класс, 10 полей: `DAY`, `NIGHT`, `DAYTHREAT`, `NIGHTTHREAT`, `DAYFIGHT`, `NIGHTFIGHT`, `RESERVED1..4` (в old 8 полей, без `DAYTHREAT`/`NIGHTTHREAT`).
- 40 инстансов `MUSICZONE` (цепочка `DEFAULTMUSIC`→`MUSICZONE`): `ME1`, `ME2`, `DEF`, `VIL`, `WLF`, `VAL`, `INX`, `MON`, `SHR`, `HAV`, `CIT`, `HAR`, `CRH`, `CMD`, `VAR`, `FVA`, `VOL`, `VOI`, `MIN`, `SEW`, `SWP`, `TEM`, `AMB`, `FIS`, `FOR`, `BUR`, `VIN`, `REN`, `DAR`, `ORC`, `TAV`, `PAL`, `KAR`, `CR1`, `CR2`, `CR3`, `TEA`, `VUL`, `COL` и др.; поля хранят индексы инстансов `MUSICTRACK`.
- 79 инстансов `MUSICTRACK` (напр. `CREDITS.FILENAME="43"`, `CREDITS_MYRTANYBRZAK.FILENAME="34A"`, `CREDITS_GOTHICPIANO.FILENAME="42"`, `MENU_02.FILENAME="02"`, `TAVERN_*_48..51`, `DANGER_41` и др.). `CREDITS` (i=47261, `fi=[133,652]`), `CREDITS_MYRTANYBRZAK` (47262), `CREDITS_GOTHICPIANO` (47263) — parent `DEFAULTTRACK` → `MUSICTRACK`.
- В `KM_Music.mod`: `02.OGA` … `68.OGA`, `NOSOUND.OGA` (71 файл).
- Вызовы `MUSIC_OVERRIDETRACK` встречаются в `MUSICIAN_PLAYNUTE_START`, `EVENTSMANAGER_Q306`, `FINALBOARDS`, `EVENTSMANAGER_SQ225`, `SQ420_RANDOMMUSIC` и др.

**Для порта.**

- В `engine/music.cpp`/`engine/music.h` сейчас музыка завязана на `C_MUSICTHEME` (`engine/music.cpp:35–38`) и `music.pak`; `tools/bake/sound_bake.cpp:452–453, 492` уже учитывает отсутствие `C_MUSICTHEME` и бейкает треки как `music/<stem>` (lowercase).
- Нужно: (1) читать `MUSICZONE`/`MUSICTRACK` из DAT (поля выше), (2) выбирать трек по зоне/времени/угрозе/бою (как KmLib `0x4b80/0x3740` — точный алгоритм не реверсился, **гипотеза**: выбор по `CURRENTMUSICZONE`/времени/бою), (3) `MUSIC_OVERRIDETRACK(trackId)` → включить override по инстансу `MUSICTRACK` и играть `music/<FILENAME lowercase>`, (4) `MUSIC_DISABLEOVERRIDE` → снять override и вернуться к зоне, (5) `INIT_MUSICSYSTEM_ALWAYS` — восстановление после загрузки, (6) громкость/пауза из `[SOUND] musicVolume/musicEnabled`.
- `INIT_MUSICSYSTEM_ALWAYS` вызывается из `INIT_FEATURES_ALWAYS` при каждом `INIT_ALWAYS`, т.е. в т.ч. после загрузки сейва; `MUSIC_CURRENTOVERRIDE` сохраняется как script var в сейве.

### 1.11. `ZARCHOLOS.PATCH` — что важно для порта

**Факт.** `ZARCHOLOS.PATCH` (894 строки) — Windows-специфичный патч `Gothic2.exe` через Ikarus/память. Секции и строки:

| Секция/строки | Суть | Для порта |
|---|---|---|
| `[KmLib]`, 6–20 | `LoadLibrary("System\KmLib.dll")`, `ImportSymbol` для `InitializeMenu`/`InitializeGamestart`/`InitializeAlways`, `MessageBox` при ошибке | DLL не грузится; вызовы заменить/заглушить |
| `[Initial options]`, 22–70 | При первом запуске (`INTERNAL.initializedMotd != 1`): `GAME.subTitles=1`, `subTitlesNoise/Player/Ambient=1`, `GAME.playVideos=1`, `showUnreadDocsIndicator=1`, `scaleVideos=1`, `animatedWindows=0`, `zHighLightScale=1`, `SOUND.soundVolume/speechVolume=0.5`, `musicVolume=0.25`, `soundSampleRateIndex=1`, `zShowWeaponTrails=0`, `StepBackTurnToEnemy=1`, `DEBUG.OptimizeVB=0`, `SteamOverlayFix=0`, `SHW32.bShowMsgBox=1`, `MOUSE.GameOverlayTakeControl=1`, `DEBUG.BorderlessWindow=1`, `PARAMETERS.InteractionCollision=0`, `FPS_Limit=61`, `initializedMotd=1`; всегда `SPLASH.HideTitle=1`, `GAME.playLogoVideos=0` | Дефолты настроек порта (не перезаписывать пользовательские) |
| `[Set new progress bar]`, 182–202 | Прогресс-бар (связан с `oCViewProgressBar`-хуками) | no-op/по желанию |
| `[Separate menu for ingame]`, 203–209 | `MENU_GAME` | Поддержать отдельное ingame-меню (в порте `engine/start_menu.cpp` читает только `MENU_MAIN` — `start_menu.cpp:155`) |
| `[NoUpperMenu]`, 210–213 | — | UI-опция |
| `[Force save directory]`, 245–253 | Каталог `"TheChroniclesOfMyrtana_MotD"` | Каталог сейвов порта/профиль |
| `[PerFrame callback]`, 436–447 | `KM_PERFRAME` | Уже есть в `ARCHOLOS2_CALLBACKS_RU.md` |
| `[SetSaveWorldName]`, 448–462 | `GETWORLDNAME` | См. `ARCHOLOS2_CALLBACKS_RU.md` |
| `[CanOpenInventory]`…`[CanParade]`, 463–753 | `C_CAN*`, `GAME_KEYEVENT`, `GAME_KEYEVENT_BLOCK` | См. `ARCHOLOS2_CALLBACKS_RU.md` |
| `[MarkSavesNotCompatible]`, 810–828 | `m_notCompatible` при `m_verName.ToInt() != 2` | См. §1.8 |
| `[DoNotHideSaveInfoWhenNotCompatible]`, `[DoNotSetSaveNameToXXXWhenNotCompatible]`, 830–840 | Не скрывать инфо/имя несовместимого слота | UI слотов |
| `[ChangeAppName]`, `[ChangeAppIcon]`, 842–859 | Имя/иконка окна (`LoadIconA` из KmLib) | Windows-only |
| `[DisableMenuShowOriginalVersion]`, 860–863 | `0x4DD4DB = EB` | Версия в меню: показывать `v2.0` |
| `[DisableSplashScreenOnStartup]`, 868–871 | `0x426660 = C3` | Пропуск сплэша |
| `[LowerPrecachingTime]`, 872–875 | `0x6C873F` | Время предзагрузки |
| `[SaveSavedatASCII]`, 876–878 | `0x6C5875 = 01` | ASCII-совместимость сейвов (если нужна) |
| `ARCHOLOSPATCHESAPPLIED = 1`, 880–893 | `0x6C12BC`: `GetSymbol("ARCHOLOSPATCHESAPPLIED")` → `[eax+0x18]=1` | Обязательно выставить до `INIT_MOD` (см. §2.3) |

Остальные секции (`EV_Dodge fix`, `Water footsteps fix`, `DisableWaynetCorrectHeight`, `Add new transformation spells support` и др.) относятся к механике/миру и разобраны в `ARCHOLOS2_CALLBACKS_RU.md` и `ARCHOLOS2_EXTERNALS_KM_RU.md`.

### 1.12. Сводка: что из KmLib нужно порту

| Компонент KmLib | Приоритет | Реализация в порте |
|---|---|---|
| `INIT_KMLIB`/`KMLIB_GETPROCADDRESS`/`KMLIB_INITIALIZE*` | P0 | Перехват/заглушки, чтобы не было `MEM_FATAL` и вызовов по адресу 0/0x1 (см. §2) |
| `MEM_GothOptSectionExists`/`MEM_GetGothOpt`/`MEM_SetGothOpt` | P0 (для Hardcore/настроек) | Реализовать чтение INI/дефолтов; см. §2.4 |
| `MENU_VERSION` = `GAME_VERSION_NAME` | P1 | Показывать `v2.0` в меню |
| Совместимость сейвов (`SAVE_VERSION=2`, пометка несовместимых) | P0 | Заголовок слота/метка контента, UI-пометка (см. §1.8) |
| Hardcore-меню/переменные/`STARTUP_GLOBAL`/`INIT_MOD` | P1 | Поддержать меню/переменные/INI `[HARDCORE]`; иначе Hardcore-контент не работает |
| `GameServices_*` | P2 (P0 — не падать) | no-op/локальные счётчики; перехват `GAMESERVICES_*` или sentinel в `KMLIB_GETPROCADDRESS` |
| `MusicSystem_OverrideTrack`/`DisableTrackOverride` | P1 | Реализовать через `MUSICTRACK`/`MUSICZONE` и `music.pak` |
| `playVideos` | P1 | Учитывать в видеоплеере |
| `DOCUMENTSREADSTATES` | P2 | Индикатор непрочитанных документов/сортировка |
| Прогресс-бар `0xe610/0xe790/0xe850` | P2/no-op | Не критично |
| Waynet-хуки, внутренние хуки `0x10dd0`, inline-патчи | no-op | Свой загрузчик/сейвы/waynet |
| `KmSteam/KmGog/KmDiscord`, `SetProcessWorkingSetSize`, `MapFileAndCheckSumW`, `MessageBoxA`, поток памяти | no-op | Windows-only |
| Условные `zGamePad`-хуки | P2 (если свой gamepad-UI) | Реализовать условия `*_CanPerformGamepadAction` нативно при необходимости |

---

## 2. Скриптовый слой Archolos 2.0

### 2.1. Как устроены вызовы: DAT-функции, externals и Ikarus-примитивы

**Факт.** KmLib/Union-функции (`INIT_KMLIB`, `KMLIB_GETPROCADDRESS`, `KMLIB_INITIALIZE*`, `GAMESERVICES_*`, `MUSIC_OVERRIDETRACK`, `MUSIC_DISABLEOVERRIDE`, `PC_SCOPE`, `INIT_MOD`, `INIT_GAMESTART`, `INIT_ALWAYS`, `STARTMENUS`, `STARTCREDITS` и т.п.) — это **обычные функции Daedalus в `GOTHIC.DAT`**, а не externals. Они вызываются через `BL`/`BE` внутри DAT и не требуют записи в таблице externals ZenKit VM.

**Факт.** Внутри они опираются на Ikarus/Union-примитивы, которые тоже являются **скриптовыми функциями DAT** (`typ=5`), а не externals:

| Функция DAT | i | Назначение | Как сейчас в порте (`directmemory.cpp`/`cpu32.cpp`) |
|---|---:|---|---|
| `LOADLIBRARY` | 10285 | Загрузка DLL (через фиксированный слот `0x82E184` = 8577604) | `setupWinapiFunctions` подменяет слот стабом, возвращает `0x1` (`directmemory.cpp:1642–1666`) |
| `GETPROCADDRESS` | 10290 | Получение адреса (слот `0x82E198` = 8577688) | Стаб возвращает `0x1` (`:1661–1666`) |
| `CALL__CDECL` | 10216 | Вызов функции по адресу (cdecl) | `cpu32.cpp::callFunction`: при `func==0x1` пишет `ASMINT_OP_call: won't invoke function obtained by GetProcAddress` и возвращает (`cpu32.cpp:232–236`) |
| `CALL__STDCALL` | 10214 | Вызов stdcall | Аналогично `cpu32` |
| `CALL__THISCALL` | 10218 | Вызов thiscall | Аналогично `cpu32` |
| `CALL_INTPARAM`, `CALL_CSTRINGPTRPARAM`, `CALL_RETVALASINT`, `CALL_RETVALASPTR` | 10168, 10191, 10204, 10206 | Маршалинг аргументов/возврата Ikarus | Работают через `cpu32`/стек |
| `WIN_GETLASTERROR` | 31121 | `GetLastError` | Заглушка/не критично |
| `MEM_FATAL` | 11188 | Фатальная ошибка | В порте это **скриптовая функция** (`#11188`, `0x842C`), не external; пишет в лог через `MEM_SendToSpy` и не останавливает выполнение |
| `MEM_INFO` | 9867 | Лог | `MEM_SendToSpy` (лог) |
| `MEM_INITALL` | — | Инициализация Ikarus-памяти | `DirectMemory` |
| `MEM_GetGothOpt` | 10901 | Чтение INI `[sec] opt` | `override_function`: `Gothic::inst().settingsGetS(sec,opt)` (`directmemory.cpp:1841–1843`) |
| `MEM_GothOptSectionExists` | 10904 | Есть ли секция INI | `override_function`: **всегда `false`** + лог `TODO` (`:1848–1851`) |
| `MEM_GothOptExists` | — | Есть ли опция | `override_function`: `true` только для `INTERNAL/UnionActivated`, иначе `false` (`:1852–1859`) |
| `MEM_SetGothOpt` | 10918 | Запись INI | `override_function`: только лог `TODO` (`:1868–1870`) |
| `MEM_GetModOpt`/`MEM_ModOpt*` | — | Mod-опции | `false`/`""` + лог (`:1844–1847, 1860–1867`) |
| `ZCOPTION__PARM` | 45399 | Параметр запуска/опция (`DEBUGLIB`) | Реализована в DAT; `INIT_KMLIB` использует её для выбора `KmLib_Debug.dll` |
| `CC_REGISTER` | — | Регистрация консольной команды | Скриптовая; `INITCONSOLECOMMANDS` регистрирует `hardcore tier 0..3` |
| `FF_APPLYONCEEXT` | — | Отложенный вызов | Скриптовая (LeGo/FF) |
| `_PM_INSTNAME`, `STR_TOINT`, `HLP_STRCMP`, `PRINTD`, `CS2/CS4`, `I2S` | — | Вспомогательные | Реализованы в DAT/порте |

**Факт.** В порте `port/opengothic/3ds/game/gamescript.cpp:239` вызывается `Gothic::inst().setupVmCommonApi(vm)`, который в upstream (`third_party/OpenGothic/common/gothic.cpp:940–941`) регистрирует `register_default_external` (заглушку для неразрешённых externals). В 3DS overlay `gamescript.cpp` `register_default_external` **не вызывается**; при `BE` на external без регистрации ZenKit VM бросает `be: no external registered for NAME` (`port/opengothic/3ds/zenkit/DaedalusVm.cc:667–675`). Для скриптовых функций DAT это не относится (они не externals), но для 76 отсутствующих externals (см. `ARCHOLOS2_EXTERNALS_KM_RU.md`) это критично.

**Факт.** `DirectMemory` создаётся в `gamescript.cpp:759–760` при `DirectMemory::isRequired(vm)` и переопределяет `MEM_SendToSpy`, `MEM_GetGothOpt` и др. (`directmemory.cpp:248, 1840–1871`). Есть также `safeOverrideFunction`/`dummyfy` для скриптовых функций по имени (`:258–333`): уже заглушены/переопределены `_RENDER_INIT`, `PRINT_FIXPS`, `TELEPORTNPCTOWP`, `LOG_MOVETOTOP`, `WRITENOP`, `MEM_SETKEYS`, `INIT_QUIVERS_ALWAYS` и др.

### 2.2. Полная таблица скриптовых функций и символов 2.0

Ниже — все символы, относящиеся к KmLib/Union/плагинам/хардкору/музыке/титрам/субтитрам. «Где реализовать» — рекомендуемая точка в порте.

| Символ (i, файл/строка) | Сигнатура | Что делает (факт) | Вызовы | При отсутствии/сейчас в порте | Где реализовать |
|---|---|---|---|---|---|
| `ARCHOLOSPATCHESAPPLIED` (939, `[0,2]`, const INT=0) | — | Маркер применённых патчей; проверяется в `INIT_MOD` | чтение в `INIT_MOD` | В порте const 0 → `INIT_MOD` вызывает `MEM_FATAL(ERROR_UNION)` и делает `RSR` → `INIT_KMLIB`/Hardcore не выполняются | Выставить `1` per-session до `initPerceptions()` (см. `ARCHOLOS2_CALLBACKS_RU.md` §2.13, §5) |
| `INIT_MOD` (71660, `[313,6]`, тело `2131163`) | `void` | `ONCE`; `ISGOTHIC`→return; `MEM_INITALL`; проверка `ARCHOLOSPATCHESAPPLIED`; `INIT_KMLIB`; `KMLIB_INITIALIZEMENU`; Hardcore-`MEM_SETGOTHOPT` (27 шт.) | из `INITPERCEPTIONS` (`2131806`) | Сейчас выходит на `ARCHOLOSPATCHESAPPLIED==0`; при выставленном маркере дойдёт до `INIT_KMLIB`/`KMLIB_INITIALIZEMENU`/`MEM_GOTHOPTSECTIONEXISTS` (последний всегда false → Hardcore-блок пропустится) | Оставить скриптовым; исправить `MEM_GothOptSectionExists`/`MEM_SetGothOpt`/`MEM_GetGothOpt`; маркер выставить в `GameScript` |
| `INIT_KMLIB` (45401, `[84,25]`, тело `134441`) | `void` | Если `ZCOPTION__PARM("DEBUGLIB")` → `LOADLIBRARY("KmLib_Debug.dll")`, иначе `LOADLIBRARY("KmLib.dll")` → `_KMLIBHNDL`; если 0: `WIN_GETLASTERROR` → `MEM_FATAL(ERROR_KMLIB_2/126/OTHER)` | из `INIT_MOD` | `LOADLIBRARY` возвращает `0x1` → `_KMLIBHNDL=1` (не 0), `MEM_FATAL` не срабатывает | Можно оставить скриптовым (WinAPI-стаб даёт 0x1) либо перехватить и сделать no-op |
| `KMLIB_GETPROCADDRESS` (45395, `[84,3]`, тело `134302`, `flags=3`) | `INT(string)` | `GETPROCADDRESS(_KMLIBHNDL, name)` → `ADR`; если 0 → `WIN_GETLASTERROR` + `MEM_FATAL(ERROR_KMLIB_GETPROCADDRESS)` + `RSR` | из `KMLIB_INITIALIZE*`, `INIT_ACHIEVEMENTS_GAMESTART`, `MUSIC_*`, `PC_SCOPE` | `GETPROCADDRESS` возвращает `0x1` → `ADR=1`, `MEM_FATAL` не срабатывает; `CALL__CDECL(1)` — no-op в `cpu32` | Оставить (возвращает `1`) или перехватить, вернуть ненулевой sentinel; **не возвращать 0** |
| `KMLIB_INITIALIZEMENU` (45404, `[84,56]`, `134639`) | `void` | `KMLIB_GETPROCADDRESS("InitializeMenu")` → `CALL__CDECL` | из `INIT_MOD` | `CALL__CDECL(1)` no-op | Заменить нативный вызов `InitializeMenu`-эффектов (версия/сейвы/музыка/меню) |
| `KMLIB_INITIALIZEGAMESTART` (45406, `[84,62]`, `134666`) | `void` | `...("InitializeGamestart")` → `CALL__CDECL` | из `INIT_GAMESTART` | no-op | Нативные эффекты gamestart (или no-op) |
| `KMLIB_INITIALIZEALWAYS` (45408, `[84,68]`, `134693`) | `void` | `...("InitializeAlways")` → `CALL__CDECL` | из `INIT_ALWAYS` | no-op | no-op (DLL-функция тоже no-op) |
| `INIT_GAMESTART` (150822, `[6621,1147]`, `11107300`) | `void` | `KMLIB_INITIALIZEGAMESTART`; `INIT_FEATURES_GAMESTART`; при debug — `CALLAFTERWORLDLOADED(150821)` | из `INIT_GLOBAL` (при `_MOD_INIT==0`) | Скриптовый, выполняется | Оставить; `INIT_FEATURES_GAMESTART` содержит `INITCONSOLECOMMANDS`, `INIT_ACHIEVEMENTS_GAMESTART` и др. |
| `INIT_ALWAYS` (150824, `[6621,1245]`, `11107941`) | `void` | `KMLIB_INITIALIZEALWAYS`; `INIT_FEATURES_ALWAYS`; `INITIALISHARDCORE = HARDCORE` (новая игра); проверка `CURRENTGAMEVERSION != GAME_VERSION` → `APPLYRETROFIXES`; при загрузке — `MEM_FATAL` при несовпадении `HARDCORE`/`INITIALISHARDCORE`; прочие правки | из `INIT_GLOBAL` | Выполняется; `MEM_FATAL` не останавливает порт (только лог) — но сейв-проверка должна быть нативной | Оставить; проверку Hardcore-сейва продублировать в порте (см. §1.8) |
| `INIT_GLOBAL` (150830, `[6621,1844]`, `11113001`) | `void` | `MEMINT_SETUPEXCEPTIONHANDLER`; лог версий; `LEGO_INIT`; если `_MOD_INIT==0` → `INIT_GAMESTART`; `INIT_ALWAYS`; `_MOD_INIT=1`, `_MOD_LOADED=1` | — | Выполняется | Оставить |
| `STARTUP_GLOBAL` (150817, `[6621,357]`, `11099911`) | `void` | Если `HARDCORE` — читает `[HARDCORE] Hardcore_Difficulty` и раскладывает `HARDCORE_*` по профилю Expert/Master/Madness/Custom (INI) | `GameSession::initScripts` (`startup_global`) | `MEM_GetGothOpt` работает через `settingsGetS`; `MEM_GothOptSectionExists` не участвует; если `HARDCORE=0` — no-op | Оставить; обеспечить INI-ключи `[HARDCORE]` (дефолты/запись из меню) и установку `HARDCORE` |
| `HARDCORE` (943, `[1,49]`, const INT=0) | — | Гейт хардкор-механики (471 чтение) | — | const 0; пишется только `HARDCORETIER*COMMAND` | Выставлять при выборе Hardcore (или консольной командой `hardcore tier N`) |
| `HARDCORE_DIFFICULTY` (47853, `[141,2]`, var INT=0) | — | Индекс сложности 0..3 | `STARTUP_GLOBAL` | var | Заполняется `STARTUP_GLOBAL`; читать в порте при необходимости |
| `INITIALISHARDCORE` (949, `[1,59]`, var INT=0) | — | Флаг хардкора на старте игры (сохраняется в сейв) | `INIT_ALWAYS` | var | Сохранять/проверять в слотах |
| `HARDCORETIER0..3COMMAND` (105057/59/61/63, `[4242,3203..3279]`) | `string` | Устанавливают `HARDCORE=0..3`, сбрасывают `HARDCORE_*`, `HARDCORECOMMAND_UPDATESTATS` | консольные команды `hardcore tier 0..3` (`INITCONSOLECOMMANDS`, `fi=[4242,3621]`) | Скриптовые; вызываются через `CC_REGISTER` | Поддержать консоль/прямой вызов при выборе сложности |
| `INITCONSOLECOMMANDS` (105093, `[4242,3621]`) | `void` | Регистрирует консольные команды (`hardcore tier 0..3`, `iframes enable/disable` и др.) | из `INIT_FEATURES_GAMESTART` (`11098216`) | Выполняется (если `CC_REGISTER` работает в порте) | Проверить `CC_REGISTER` в порте; иначе реализовать команды нативно |
| `GAMESERVICES_UNLOCKACHIEVEMENT` (46610, `[114,80]`, `178432`) | `void(string)` | Если строка пустая — return; `CALL_CSTRINGPTRPARAM` + `CALL__CDECL(_PTR)` | 66 | `CALL__CDECL(1)` no-op | no-op/локальный счётчик; перехват по желанию |
| `GAMESERVICES_GETSTAT` (46612, `[114,93]`, `178500`, `flags=3`) | `int(string)` | `CALL_CSTRINGPTRPARAM` + `CALL__CDECL(_PTR)` + `CALL_RETVALASINT` | 1 | `CALL__CDECL(1)` возвращает 0 → `GetStat` = 0 (не `-1`!) | Перехватить и вернуть `-1` (нет сервиса) либо оставить 0 (тогда `INCREMENTSTATANDCHECKACHIEVEMENT` пойдёт дальше, но `IncrementStat`/`UnlockAchievement` no-op) |
| `GAMESERVICES_INCREMENTSTAT` (46614, `[114,101]`, `178553`) | `void(string,int)` | Если строка пустая — return; `CALL_INTPARAM(VALUE)` + `CALL_CSTRINGPTRPARAM(STAT)` + `CALL__CDECL(_PTR)` | 1 | no-op | no-op/локальный счётчик |
| `GAMESERVICES_INCREMENTSTATANDCHECKACHIEVEMENT` (46617, `[114,115]`, `178637`) | `void(string,int,string,int)` | Если achievement пуст — return; `STATVALUE=GETSTAT(STAT)`; если `== -1` — return; `INCREMENTSTAT`; если `STATVALUE+VALUE >= REQUIREDVALUE` — `UNLOCKACHIEVEMENT` | 40 | Работает; при `GetStat=0` дойдёт до `IncrementStat`/`UnlockAchievement` (no-op) | Оставить скриптовым или перехватить целиком |
| `INIT_ACHIEVEMENTS_GAMESTART` (46609, `[114,71]`, `178362`) | `void` | `KMLIB_GETPROCADDRESS` для 3 функций → `_KMLIB_GAMESERVICES_*_PTR`; `FF_APPLYONCEEXT(150812,10000,1)` | из `INIT_FEATURES_GAMESTART` (`11098396`) | Выполняется; указатели = 1 | Оставить; при перехвате `GAMESERVICES_*` указатели не важны |
| `MUSIC_OVERRIDETRACK` (47327, `[133,1058]`, `209136`) | `void(int trackId)` | `MUSIC_CURRENTOVERRIDE = TRACK`; `KMLIB_GETPROCADDRESS("MusicSystem_OverrideTrack")` → `CALL__CDECL(TRACK)`; `PRINTD` | 133 | `CALL__CDECL(1)` no-op → override не работает | Перехватить (или дать `KMLIB_GETPROCADDRESS` sentinel и обработать `CALL__CDECL`) → включить трек `MUSICTRACK` |
| `MUSIC_DISABLEOVERRIDE` (47330, `[133,1072]`, `209215`) | `void()` | `KMLIB_GETPROCADDRESS("MusicSystem_DisableTrackOverride")` → `PRINTD`; `MUSIC_CURRENTOVERRIDE=0`; `CALL__CDECL` | 91 | no-op | Перехватить → снять override |
| `INIT_MUSICSYSTEM_ALWAYS` (47332, `[133,1083]`, `209263`) | `void` | Если `MUSIC_CURRENTOVERRIDE != 0` → `MUSIC_OVERRIDETRACK(MUSIC_CURRENTOVERRIDE)`, иначе `MUSIC_DISABLEOVERRIDE()` | из `INIT_FEATURES_ALWAYS` | no-op | Оставить; после перехвата `MUSIC_*` восстановит override после загрузки |
| `MUSIC_CURRENTOVERRIDE` (47326, `[133,1054]`, var INT=0) | — | Текущий override-id | — | var | Сохраняется в сейве как script var |
| `PC_SCOPE` (45413, `[85,6]`, `134720`) | `void(string,int)` | Тело: сохраняет параметры, `RSR` на `134732`; ветка `ChromeTraceEvent` (`134733+`) мертва | 0 в new (в old — 6) | no-op | **no-op**, не перехватывать |
| `Summon_CanPerformGamepadAction` (142245, `[5275,216]`, `9840933`) | `int` | Условие доступности действия Summon для геймпада | 0 в DAT (вызывает только zGamePad-хук KmLib `0xea40`) | Скриптовая, не вызывается | Если порт реализует геймпад-условия — вызывать/перехватить |
| `Torch_CanPerformGamepadAction` (71920, `[381,42]`, `2208015`) | `int` | Условие Torch | 0 в DAT (хук `0xeb10`) | не вызывается | То же |
| `Crafting_CanPerformGamepadAction` (150672, `[6614,38]`, `11017067`) | `int` | Условие Crafting | 0 в DAT (хук `0xebe0`) | не вызывается | То же |
| `DOCUMENTSREADSTATES` (45374, `[82,6]`, var) | массив | Состояние прочитанности документов (`MAX_DOCUMENTSREADSTATES=800`) | хук `0xde80` / скрипты | var | Реализовать индикатор непрочитанных документов |
| `STARTMENUS` (148990, `[6072,2795]`, `10651009`) | `void(string)` | `MEM_INSTTOPTR`; если `OGAMEPTR` — `CALL_INTPARAM(1)` + `CALL__THISCALL(OCGAME__PAUSE_ADDR=7113424)`; `MEM_WRITEINT(ZCEVENTMANAGER__DISABLEEVENTMANAGERS_ADDR=11221448, 1)`; `CALL_ZSTRINGPTRPARAM(MENU)` + `CALL__CDECL(ZCMENU__CREATE_ADDR=5090272)` → `MENUPTR`; если `MENUPTR` — `CALL__THISCALL(ZCMENU__RUN_ADDR=5093792)`, `CALL__THISCALL(ZCMENU__RELEASE_ADDR=5090176)`, `MENUPTR=0`; `DISABLEEVENTMANAGERS=0`; если `OGAMEPTR` — `UNPAUSE_ADDR=7114064` | 2 (из `STARTCREDITS`) | Адреса `ZCMENU__CREATE/RUN/RELEASE` (5090272/5093792/5090176) в порте не существуют; `CALL__CDECL`/`CALL__THISCALL` по ним — no-op/неизвестные функции → меню не открывается | Перехватить `STARTMENUS` (или `STARTCREDITS`) и реализовать нативно открытие меню/экрана титров; `MENU_CREDITS_*` — см. §3.1 |
| `STARTCREDITS` (148994, `[6072,2830]`, `10651204`) | `void` | `STARTMENUS("MENU_CREDITS_MOTD")`; `STARTMENUS("MENU_CREDITS_BASE")`; при `TARGET_DEBUG && GAME_RUNTIMECONFIG` — `EXITSESSION` | из `STARTFINALBOARDSCREDITS` | `STARTMENUS` не работает → титры не показываются | Реализовать показ `CREDITSMODOFTHEDECADE.STXT` → `CREDITS.STXT` |
| `STARTFINALBOARDSCREDITS` (148995, `[6072,2841]`, `10651246`) | `void` | Закрывает финальный борд, `ENABLESAVEGAME(1)`, `ISINFINALBOARDS=0`; ветки финала; при `OUTROKMBIK` (`OutroKm.bik`) — `PLAYVIDEO` → `STARTCREDITS`; иначе `STARTCREDITS` | 0 (вызывается движком) | Выполняется; `PLAYVIDEO` и `STARTCREDITS` нужно поддержать | Оставить; проверить `PLAYVIDEO` + `STARTCREDITS` |
| `MENU_VERSION` (MENU.DAT 593) | string | Версия в меню; подменяется хуком `0xe330` на `GAME_VERSION_NAME` | 2 (items `MENUITEM_VERSION/2`) | `start_menu.cpp` показывает свою строку; можно показывать `v2.0` | `engine/start_menu.cpp` |
| `MENU_TEXT_SAVEGAME_NOT_COMPATIBLE` (MENU.DAT 261) | string `"(incompatible)"` | Пометка несовместимого слота | 0 в DAT (использует KmLib `0xd880`) | Не используется | `engine/start_menu.cpp`/слоты |
| `NEW_GAME` (строка `NEW_GAME_STR`, i=15031; MENU.DAT `NEW_GAME_STR` 43) | — | `ONSELACTION_S` кнопки `Yes` в `MENU_GAMESTART_CONFIRM` | — | `start_menu.cpp` понимает `NEW_GAME`/`NEWGAME` (`:43, 217`) | Оставить/расширить для Hardcore |
| `KM_PERFRAME` (150886, `[6622,26]`) | `void` | Вызывает `QUESTSEVENTSMANAGER`, `RANDOMEVENTSMANAGER` | — | Разобрано в `ARCHOLOS2_CALLBACKS_RU.md` | См. `ARCHOLOS2_CALLBACKS_RU.md` |
| `GETWORLDNAME` (46192, `[100,1377]`) | `string` | Имя мира по `CURRENTMUSICZONE`/`CURRENTLEVEL` | — | См. `ARCHOLOS2_CALLBACKS_RU.md` | Там же |
| `GAME_KEYEVENT` (150783, `[6615,15]`) | `int(int)` | Обработка ввода | — | См. `ARCHOLOS2_CALLBACKS_RU.md` | Там же |
| `C_CANOPENINVENTORY`, `C_CANSHOWMANABAR`, `C_CANPROGRESSTIME`, `C_CANFOCUSNPC`, `C_SHOWFOCUSBAR`, `C_FORCEUNTRANSFORM`, `C_CANUNTRANSFORM`, `C_CANPARADEBLOCK`, `C_CANPARADEJUMP` | `int(...)` | Callback-условия/действия | — | См. `ARCHOLOS2_CALLBACKS_RU.md` | Там же |

**Факт.** В new DAT также есть строки/символы `ERROR_UNION` (i=14931, `fi=[36,13]`): «Game has been launched without Union patches! If you installed the game via Steam…» — аргумент `MEM_FATAL` в `INIT_MOD`.

**Факт.** `MUSICZONE`/`MUSICTRACK`/`MUSIC_CURRENTOVERRIDE`/`INIT_MUSICSYSTEM_ALWAYS` — см. §1.10. `HARDCORE_*` переменные и `HARDCORE_DIFFICULTY` — см. §1.7.2.

### 2.3. Поведение при отсутствии/некорректной реализации

**Факт (сценарии).**

1. **`ARCHOLOSPATCHESAPPLIED == 0`.** `INIT_MOD` вызывает `MEM_FATAL(ERROR_UNION)` и делает `RSR` → `INIT_KMLIB`, `KMLIB_INITIALIZEMENU` и Hardcore-блок **не выполняются**. В порте `MEM_FATAL` — скриптовая функция (лог), поэтому выполнение продолжится после неё? **Важно:** в DAT после `MEM_FATAL` стоит `RSR`, поэтому `INIT_MOD` всё равно вернётся до `INIT_KMLIB`. То есть без маркера KmLib-инициализация и Hardcore-настройки пропускаются. Нужно выставить `ARCHOLOSPATCHESAPPLIED=1` до `initPerceptions()` (см. `ARCHOLOS2_CALLBACKS_RU.md`).
2. **`INIT_KMLIB` и `LOADLIBRARY`/`GETPROCADDRESS`.** В порте `LOADLIBRARY` возвращает `0x1` (не 0), поэтому `_KMLIBHNDL=1` и `MEM_FATAL` в `INIT_KMLIB` не достигается. `KMLIB_GETPROCADDRESS` получает `0x1` (не 0) → `MEM_FATAL(ERROR_KMLIB_GETPROCADDRESS)` не достигается. `CALL__CDECL(1)` обрабатывается в `cpu32.cpp:232–236` как no-op. **Условие:** не менять эти заглушки на возврат `0`; иначе `MEM_FATAL` (в порте — лог) и `CALL__CDECL(0)` (неизвестная функция в `cpu32`, без выполнения, но с логом).
3. **`MEM_GothOptSectionExists`.** Сейчас всегда `false` (`directmemory.cpp:1848–1851`) → Hardcore-блок `INIT_MOD` не выполнится даже при `HARDCORE=1`. Нужно вернуть `Gothic::settingsHasSection(sec)` или проверять наличие секции `[HARDCORE]` в INI/дефолтах.
4. **`MEM_SetGothOpt`.** Сейчас только лог (`:1868–1870`). Для Hardcore-блока (27 ключей) нужно либо писать в INI/настройки, либо сохранять в памяти и отдавать через `MEM_GetGothOpt`; иначе `STARTUP_GLOBAL` прочитает пустые/дефолтные значения.
5. **`MEM_GetGothOpt`.** Читает `settingsGetS(sec,opt)` (`:1841–1843`). В `Gothic.ini` 2.0 есть `[GAME]`, `[SOUND]`, `[INTERNAL]`; секции `[HARDCORE]` в поставляемом `Gothic.ini` нет — нужны дефолты/создание секции при выборе Hardcore (в оригинале `ONCHGSETOPTION`/`MEM_SETGOTHOPT` пишут в INI).
6. **`STARTMENUS`.** Использует захардкоженные адреса `ZCMENU__CREATE_ADDR=5090272`, `ZCMENU__RUN_ADDR=5093792`, `ZCMENU__RELEASE_ADDR=5090176`, `OCGAME__PAUSE_ADDR=7113424`, `OCGAME__UNPAUSE_ADDR=7114064`, `ZCEVENTMANAGER__DISABLEEVENTMANAGERS_ADDR=11221448`; в порте их нет → `STARTCREDITS` не показывает титры. Нужна нативная реализация.
7. **`PLAYVIDEO`.** `STARTFINALBOARDSCREDITS` вызывает `PLAYVIDEO("OutroKm.bik")`; в порте `engine/video.*`/`app_video.cpp` уже есть проигрывание `video.pak` (см. `engine/video.h:1–28`, `engine/app_video.cpp:1–17`); проверить, что `OutroKm.bik`/`IntroKm.bik` запечены и `PLAYVIDEO` связан.
8. **Отсутствующие externals.** 76 из 317 externals не связаны в 3DS overlay (`gamescript.cpp`); при `BE` на такой external ZenKit VM бросит `be: no external registered for NAME`, если не зарегистрирован `register_default_external`. KmLib/Union-функции — не externals, но если скрипт вызывает неизвестный external (например, `MEM_Fatal`? — нет, это скриптовая), падение возможно. Рекомендуется зарегистрировать `register_default_external` (лог + возврат 0/безопасное значение) в 3DS overlay `GameScript`, как в upstream `gothic.cpp:940–941`, и/или закрыть 76 отсутствующих externals.
9. **`GAMESERVICES_GETSTAT`.** В порте `CALL__CDECL(1)` возвращает 0 (не `-1`), поэтому `INCREMENTSTATANDCHECKACHIEVEMENT` не выйдет на проверке `== -1`, а вызовет `INCREMENTSTAT` (no-op) и, если `0 + VALUE >= REQUIREDVALUE`, `UNLOCKACHIEVEMENT` (no-op). Это безопасно, но если нужен точный контракт — перехватить `GAMESERVICES_GETSTAT` и вернуть `-1`.
10. **`PC_SCOPE`.** Всегда no-op (ранний `RSR`), перехватывать не нужно.
11. **`HARDCORE`-сейвы.** `INIT_ALWAYS` при несовпадении `HARDCORE`/`INITIALISHARDCORE` вызывает `MEM_FATAL` и `RSR` — в порте `MEM_FATAL` не прерывает, поэтому без нативной проверки можно загрузить Hardcore-сейв в non-Hardcore режим (и наоборот) с неопределённым поведением. Нужна нативная проверка в слотах.

### 2.4. Что и где перехватывать (рекомендации)

**Для 3DS overlay (`port/opengothic/3ds/...`):**

- В `GameScript` (конструктор `gamescript.cpp:216–246`, после загрузки VM/до `initPerceptions`): записать `ARCHOLOSPATCHESAPPLIED = 1` (если символ есть; см. `ARCHOLOS2_CALLBACKS_RU.md` §5, `applyPatchesMarker`).
- `DirectMemory::setupInitFileFunctions` (`directmemory.cpp:1840–1871`):
  - `MEM_GothOptSectionExists` → `Gothic::inst().settingsHasSection(sec)` (или проверка дефолтов/`[HARDCORE]`).
  - `MEM_SetGothOpt` → `Gothic::inst().settingsSetS(sec, opt, v)` (или внутренний стор + лог).
  - `MEM_GetGothOpt` → оставить `settingsGetS`; при необходимости — дефолты для `[HARDCORE]`.
  - `MEM_GothOptExists` → проверять `settingsHasSection`/наличие опции (не только `INTERNAL/UnionActivated`).
- Через `vm.override_function` (или `safeOverrideFunction`/`DirectMemory`):
  - `MUSIC_OVERRIDETRACK(int)` → `MusicSystem::overrideTrack(trackId)` (см. §1.10).
  - `MUSIC_DISABLEOVERRIDE()` → `MusicSystem::disableOverride()`.
  - `GAMESERVICES_GETSTAT(string)` → `-1` (или локальный стат).
  - `GAMESERVICES_UNLOCKACHIEVEMENT`/`GAMESERVICES_INCREMENTSTAT` → no-op/локальный счётчик.
  - `KMLIB_GETPROCADDRESS(string)` → можно оставить (WinAPI-стаб даёт `1`) либо вернуть уникальный ненулевой sentinel; **не 0**.
  - `STARTMENUS(string)` → нативный показ меню (`MENU_CREDITS_MOTD` → `CREDITSMODOFTHEDECADE.STXT`, `MENU_CREDITS_BASE` → `CREDITS.STXT`).
  - `PC_SCOPE` — не трогать (no-op).
  - `GAMESERVICES_INCREMENTSTATANDCHECKACHIEVEMENT` — оставить скриптовым (с `GetStat=-1` выйдет) или перехватить.
- `CPU32::callFunction` (`cpu32.cpp:232–251`): для `func==0x1` уже no-op; при введении sentinel-адресов KmLib (`0x10000001` и т.п.) зарегистрировать их через `cpu.register_stdcall`/`register_thiscall` или перехватывать `CALL__CDECL` на уровне скриптовых обёрток. Не допускать `func==0`.
- `gamescript.cpp`: зарегистрировать `register_default_external` (лог) для защиты от отсутствующих externals (или добавить недостающие).

**Для Legacy-пути (`engine/`):**

- `engine/start_menu.cpp`: поддержка `MENU_GAME`, `MENU_VERSION` = `GAME_VERSION_NAME` (`v2.0`), `MENU_CREDITS_*`, Hardcore-меню (`MENU_GAMESTART_HARDCORELEVEL`/слайдер/`MENU_GAMESTART_HARDCORE_PAGE1..8`), пометка несовместимых слотов `(incompatible)`.
- `engine/game_save.cpp`/`engine/saves.h`: метка версии контента/мода и Hardcore; не менять глобально `SAVE_VERSION=1`.
- `engine/music.cpp`/`engine/music.h`: `MUSICZONE`/`MUSICTRACK`, override, `[SOUND] musicVolume/musicEnabled`, `music.pak` (`music/<stem>`).
- `engine/video.h`/`engine/video.cpp`/`engine/app_video.cpp`: `GAME.playVideos`, SRT-субтитры, `GAME.subTitles`.
- `engine/start_menu.cpp`/новый экран титров: STXT-парсер и прокрутка.
- `engine/game_doc.cpp`/`app_doc.cpp`/журнал: `DOCUMENTSREADSTATES`, локализованные описания записей журнала (см. §3.3).

---

## 3. Плагины `KM_Plugins.mod`

**Общее (факт).** Все 4 плагина — 32-битные PE (machine `0x14c`), собраны MSVC (импорт `VCRUNTIME140`/`api-ms-win-crt-*`), Union-плагины (импортируют `Shw32.dll`: `UnionCore`, `FindEngineAddress`, `SetCallPatch`, `RemoveCallPatch`, `GetReturnAddress`, `DefineCRTVersion`, `CStringA`, `CCmd`). Экспорт `RTDynamicCast_MT` есть у `ZCREDITS.DLL`, `ZVIDEOSUBTITLES.DLL`, `ZLOCALIZEDLOGENTRIES.DLL`; у `GOTHICENGINEIMPROVELOADSPEED.DLL` экспортов нет. На 3DS не запускаются; функциональность воспроизводится нативно.

### 3.1. `ZCREDITS.DLL` (343 552 байта) — титры STXT

#### 3.1.1. Хуки и выбор файла

**Факт.**

- Экспорт `RTDynamicCast_MT` (RVA `0x2e890`); ImageBase `0x10000000`, SizeOfImage `0x58000`.
- Хук `&CGameManager::Run` (replacement RVA `0x1f70`): создаёт два объекта меню (ctor `0x2180`, размер `0xd2c`, базовый ctor `oCMenu` `0x4da610`) с именами `MENU_CREDITS_MOTD` и `MENU_CREDITS_BASE`.
- `0x2180` копирует `C_MENU.BACKWORLD` (`+0x18` базового `oCMenu`) в своё поле `+0xccc`; если пусто — `"Credits.stxt"`.
- **Итог:** `MENU_CREDITS_BASE` (`MENU.DAT` i=1124, `fi=[34,61]`, `BACKWORLD="Credits.stxt"`) → `CREDITS.STXT`; `MENU_CREDITS_MOTD` (`MENU.DAT` i=1125, `fi=[34,74]`, `BACKWORLD="CreditsModOfTheDecade.stxt"`) → `CREDITSMODOFTHEDECADE.STXT`. Оба файла лежат в `KM_Credits.mod` как `CREDITS.STXT` (28 832 байта) и `CREDITSMODOFTHEDECADE.STXT` (37 233 байта).
- Класс титров: vtable `0x10027558`; методы: `0x24f0` (открытие/старт), `0x27c0` (закрытие), `0x2810` (тик/отрисовка), `0x23f0` (деструктор).
- `0x24f0`: читает `[SOUND] musicVolume` (default `0.8` = `0x3f4ccccd`), сохраняет/меняет громкость, читает файл через VFS (`0x8d8df0` vtable+0x14), парсит STXT (`0x3ca0`), запускает музыку; инициализирует `+0xc14/+0xc18/+0xc40 = -1`.
- `0x27c0`: останавливает музыку (`0x8d1f14` vtable+0x44), вызывает `0x1f00(1)` (восстановление/сброс), восстанавливает громкость `[esi+0xd20]` через `0x20c0`.
- `0x2810` (тик): опрашивает клавиши `0x2a` (LSHIFT), `0x36` (RSHIFT), `0xc8` (Up), `0xd0` (Down), `0xcb` (Left), `0xcd` (Right), `0x39` (Space). Если нажата любая из Shift/стрелок — множитель скорости `0x100275c4` = `6.0`, иначе `0x100275b0` = `1.0`; Space переключает паузу `[esi+0xce0]`; смещение `[esi+0xcf8]` накапливает `speed * dt * [esi+0xcc4]`; при достижении конца (`[esi+0xd04] >= [esi+0xd00]`) и истечении задержки `[esi+0xcc8]` ставит флаг завершения `[esi+0xc24] = 1`.
- Константы в `.rdata` (`0x100275a0..0x100275d0`): `0.0`, `0.001953125` (`1/512`), `0.01`, `0.5`, `1.0`, `-0.0`, `1.8775`, `2.0`, `6.0`, `12.0`, `80.0`, `255.0`.
- Выход/назад: в `KM_GamepadConfig.mod` есть маппинг `CreditsBack` (JOY_B → `KEY_ESCAPE`), `CreditsSpeedUp` (JOY_Y → `KEY_LSHIFT`), `CreditsPause` (JOY_A → `KEY_SPACE`) — т.е. Escape/назад обрабатывается на уровне меню/движка; на 3DS нужен свой обработчик B/Start.

#### 3.1.2. Формат STXT (факт по заголовку файлов и парсеру `0x3b00–0x4e00`)

**Факт.** Оба файла — UTF-8 без BOM, CRLF. В первых 13 строках — комментарий-справка:

```
/* available tags
/* format:	[format=left]text text text[format\]
/*		[format=center]text text text[format\]
/*
/* columns:	[columns=3]text[columns\]
/* static slide:	[card=4096]text[card\]
/* font:	[font=fnt_blubb.tga]text text text[font\]
/* color:	[color=FFFFFFFF]text text text[color\]	( ARGB hex value )
/* image:	[image=img_blubb.tga]			( no close tag needed )
/* dynamic background:	[background=loading.tga]	( no close tag needed, SPECIAL: background=clear removes the current background ... )
/* hor. space:	[space=123]				( no close tag needed, SPECIAL: space=page inserts control's height as value )
/* audio:	[music=blubb]text text text[music\]
/*		[track=dialog.wav]			( no close tag needed )
```

**Синтаксис и семантика тегов:**

| Тег | Закрывающий | Значение |
|---|---|---|
| `/* ...` | до конца строки | комментарий (строки, начинающиеся с `/*`) |
| `[format=left]` / `[format=center]` | `[format\]` | выравнивание текста блока |
| `[columns=N]` | `[columns\]` | разбивка текста на N колонок |
| `[card=NNNN]` | `[card\]` | «статичный слайд»/отступ/высота карточки (в единицах 8192×8192; в файлах `4096`, `4032`, `3520`, `2560`) |
| `[font=NAME.TGA]` | `[font\]` | шрифт (имя текстуры шрифта); по умолчанию `FONT_CREDITS_DEFAULT.TGA` |
| `[color=FFFFFFFF]` | `[color\]` | цвет текста ARGB (в файлах `FFFFFFFF`) |
| `[image=NAME.TGA]` | нет | вставить изображение; проверяется наличие текстуры (`Texture not found `) |
| `[background=NAME.TGA]` | нет | динамический фон; `[background=clear]` сбрасывает фон |
| `[space=N]` | нет | горизонтальный отступ N единиц; `[space=page]` добавляет высоту экрана (`0x2000` = 8192) |
| `[music=NAME]` | `[music\]` | музыка на время блока (имя темы/трека) |
| `[track=FILE.WAV]` | нет | звуковой трек/событие |

**Факт.** Парсер проверяет баланс `[` и `]`; при ошибках строки `ValidateTextLine failed -> too many open tags found ( '[' ).` / `... close tags found ( ']' ).`; при отсутствии шрифта — `Font <...> is missing!`; отсутствии текстуры — `Texture not found <...>`.

**Факт (статистика файлов).**

- `CREDITS.STXT` — 28 832 байта, 1 324 строки. Теги: `font` 132 (`FONT_CREDITS_HEADING2.TGA` 108, `FONT_CREDITS_HEADING.TGA` 21, `FONT_CREDITS_SMALL.TGA` 2), `background` 43 (`FinalBoard_*`, `Loa_*`, `LOADING_*`, `loading.tga`, `clear`), `image` 20 (`credits_logo_01..14`, `credits_logo_crowdin`, `img_blubb`), `card` 7 (`4096`×2, `2560`×3, `4032`, `3520`), `columns=3` 1 (`[columns=3]` на строке 970, `[columns\]` на 1284), `format=left` 1 (строка 51), `format=center` 1, `color=FFFFFFFF` 1, `space=page` 1 (строка 1324), `space=123` в комментарии; `music` (`CR1_DAY_STD`, `CR2_DAY_STD`, `CR3_DAY_STD`, `blubb` в комментарии), `track=dialog.wav` в комментарии. Ключевые строки: `[music=CR1_DAY_STD]` (15), `[music=CR2_DAY_STD]` (268), `[music=CR3_DAY_STD]` (554), `[columns=3]` (970), `[background=clear]` (1248), `[music\]` (1323), `[space=page]` (1324).
- `CREDITSMODOFTHEDECADE.STXT` — 37 233 байта, 2 006 строк. `font` 63 (`HEADING2` 44, `HEADING` 16, `SMALL` 2), `background` 29, `image` 11, `card` 7 (`4032`×3, `2560`×2, `4096`, `3520`), `columns=3` 1 (строка 349, `[columns\]` 1974), `format=left` 1 (49), `color=FFFFFFFF` 1, `space`: `page` (2000), `1692` (2002), `4096` (2005); `music` (`CR1/CR2/CR3_DAY_STD`), `track`: `AMBIENTTONE_03_DARK.WAV` (2001), `dialog.wav` в комментарии. В тексте есть `MOD OF THE DECADE EDITION`, упоминания Union/zGamePad/GothicEngineImproveLoadSpeed/ZenGin Patches (строки 1993–1997), финальная фраза `THE SUN SETS ON ARCHOLOS, BUT A STORM IS GATHERING BEYOND THE HORIZON...` (2004).

**Факт (ассеты).** Все реально используемые текстуры/шрифты есть в `KM_Textures.mod`: `CREDITS_LOGO_01..15-C.TEX`, `DLG_CONVERSATION-C.TEX`, `FONT_CREDITS_DEFAULT/HEADING/HEADING2/SMALL` (`.FNT` + `-C.TEX`), `FINALBOARDS_*`, `LOA_*`; `loading.tga` — проверить в архивах/`Textures.vdf`. `fnt_blubb.tga`/`img_blubb.tga` встречаются только в комментариях-примерах; их отсутствие не критично.

#### 3.1.3. Минимальная спецификация для порта

1. **Запуск:** `STARTCREDITS` вызывает `STARTMENUS("MENU_CREDITS_MOTD")`, затем `STARTMENUS("MENU_CREDITS_BASE")`; `STARTFINALBOARDSCREDITS` при `OUTROKMBIK` (`OutroKm.bik`) — `PLAYVIDEO`, затем `STARTCREDITS`. В порте перехватить `STARTMENUS`/`STARTCREDITS` и показать экран титров; `MENU_CREDITS_MOTD` → `CREDITSMODOFTHEDECADE.STXT`, `MENU_CREDITS_BASE` → `CREDITS.STXT`.
2. **Данные:** извлечь оба `.STXT` из `KM_Credits.mod` (при бейке — в `data.pak` или читать из VFS); парсер: строки, комментарии `/*`, теги по таблице выше, проверка баланса скобок (ошибки — лог, не падать), фон (`background`, `clear`), картинки (`image`), шрифты (`FONT_CREDITS_*`, fallback — системный шрифт порта), цвет (`FFFFFFFF`), `format`/`columns`/`card`/`space`/`space=page`, `music`/`track` (музыка: `CR1_DAY_STD`/`CR2_DAY_STD`/`CR3_DAY_STD` соответствуют `MUSICZONE` `CR1`/`CR2`/`CR3` → `MUSICTRACK` с `FILENAME` `43`/`34A`/`42`? — **гипотеза:** имена `CR1_DAY_STD` — это старые имена тем, KmLib `0x52d0` специально обрабатывает `ME1_DAY_STD`; в 2.0 музыка титров — `CREDITS`/`CREDITS_MYRTANYBRZAK`/`CREDITS_GOTHICPIANO` (`43`/`34A`/`42`), см. §1.10. Проверить соответствие `CR1_DAY_STD` → трек `43` и т.д. по `MUSICZONE`/`MUSICTRACK`).
3. **Отрисовка:** прокрутка вверх; координаты/размеры — в виртуальной сетке 8192×8192 (как Gothic) с масштабированием на 400×240; для 3DS уменьшить/адаптировать шрифты (читаемость!), фон/картинки — из `data.pak`/текстур (ETC1); при отсутствии ресурса — пропуск с логом.
4. **Управление:** Space/кнопка — пауза; Shift/стрелки/удержание — ускорение (в оригинале множитель `6.0`; константа `12.0` также присутствует в логике плагина); B/Escape/Start — выход; по достижении конца и задержки — завершение (`+0xc24`).
5. **Звук:** на входе сохранить `[SOUND] musicVolume`, играть музыку титров; на выходе остановить/восстановить громкость.
6. **Порядок:** MOTD → BASE; после завершения вернуться в меню/финал.

### 3.2. `ZVIDEOSUBTITLES.DLL` (308 224 байта) — субтитры SRT

#### 3.2.1. Хуки и логика

**Факт.**

- Экспорт `RTDynamicCast_MT` (`0x26890`); ImageBase `0x10000000`, SizeOfImage `0x50000`.
- Хук `&oCBinkPlayer::OpenVideo` (replacement `0x1990`): берёт имя видео, отрезает расширение (последняя `.`), добавляет `.SRT`, парсит SRT (`0x2190`), затем вызывает оригинал через `GetReturnAddress`.
- Хук `&zCRnd_D3D::Vid_Blit` (replacement `0x1b30`): если открыт видео-плеер `[0x10027668]` и активен (vtable+0x24), вычисляет текущее время видео в мс по полям `[esi+0xc/0x14/0x18]` и вызывает `0x2740(t_ms)`, затем оригинал.
- Ленивая инициализация вида: читает INI `[GAME] subTitles` (default 1; `0x1950` → EXE `0x462390`); если != 0 создаёт zCView (0x100 байт, ctor `0x1660` → EXE `0x7a5700` с `(0,0,100,100,2)`), ставит шрифт `DLG_CONVERSATION.TGA` (`0x1680` → `0x7a6130`), цвет — через указатель `0xab1e90` (глобальная zCOLOR в `Gothic2.exe`; конкретное ARGB-значение проверить), сохраняет view в `[0x10027684]`.
- Тексты: SRT-строка — ключ `$...`; `$TOKEN` резолвится через строковый символ DAT (`0x1970` → EXE `0x7938d0`, тип `0x3000`; берётся `[sym+0x18]`); если символ не найден/не строка — fallback через игровой менеджер/локализацию (`[0xab0884]` vtable+0x40/0x50/0x28…); иначе используется исходный текст SRT. (Детали fallback-цепочки не полностью реверсированы — **гипотеза**; для 2.0 достаточно: искать символ по имени без `$` в DAT, при отсутствии — использовать текст строки SRT.)
- Отрисовка `0x2740`: выбирает запись по `start <= t <= end`; измеряет ширину строк (`0x1700` → EXE `0x7a9a10`); ширина вида = `maxWidth + 2*lineHeight`, высота = `(max(3, lines)+1)*lineHeight`; `X = (0x2000 - width)/2`, `Y = 0x1d00 - (height - lineHeight)/2` (виртуальные 8192×8192); строки центрируются по вертикали; печать `0x1720` → EXE `0x7a9e50`, показ `0x1740` → EXE `0x7aa140`; фоновая картинка не используется (только шрифт `DLG_CONVERSATION.TGA`).

#### 3.2.2. Файлы SRT (факт)

- `KM_Videos.mod`: `INTROKM.BIK` (202 527 980 байт), `INTROKM.SRT` (1 006 байт), `OUTROKM.BIK` (37 729 908 байт), `OUTROKM.SRT` (218 байт).
- Формат — SubRip (нумерация, `HH:MM:SS,mmm --> HH:MM:SS,mmm`, текст, пустая строка), CRLF, ASCII (без BOM, без не-ASCII байт).
- `INTROKM.SRT`: 18 реплик (`$INTRO_SUBTITLE_1..18`), тайминги от `00:00:11,557` до `00:02:28,638`; `OUTROKM.SRT`: 4 реплики (`$OUTRO_SUBTITLE_1..4`), от `00:00:01,295` до `00:00:16,501`. Текст в SRT — только ключи `$...`.
- В new `GOTHIC.DAT`: строковые символы `INTRO_SUBTITLE_1..18` (i=33891..33908, `fi=[71,1..18]`) и `OUTRO_SUBTITLE_1..4` (i=33909..33912, `fi=[72,1..4]`) с английскими текстами (напр. `INTRO_SUBTITLE_1 = "The Kingdom of Myrtana, united by King Rhobar II."`, `OUTRO_SUBTITLE_1 = "And that’s how I ended up here."`). В old DAT этих символов нет.
- `KM_GamepadConfig.mod` содержит маппинг `SkipDialogue` (JOY_B → `KEY_ESCAPE`, условие `Cond_IsPlayerTalking`), а также условия `Cond_VideoIsOpen` для Summon/Torch — т.е. геймпад-плагин умеет учитывать открытое видео.

#### 3.2.3. Минимальная спецификация для порта

1. **Данные:** при бейке видео извлечь `INTROKM.SRT`/`OUTROKM.SRT` (из `KM_Videos.mod`, с учётом языка/перекрытий архивов; сейчас `tools/bake/video_bake.h`/`video.pak` SRT не бейкают) либо читать из VFS рядом с видео. Парсер SubRip: CRLF/LF, BOM, тайминги `HH:MM:SS,mmm`, многострочный текст.
2. **Условие показа:** `Gothic::settingsGetI("GAME","subTitles") != 0` (в `Gothic.ini` 2.0 `[GAME] subTitles=1`; дефолт плагина — 1). Также учитывать `subTitlesPlayer/Ambient/Noise` для игровых реплик (в 2.0 есть `subTitlesNoise/Player/Ambient`, но видеоплагин читает только `subTitles` — **факт** по строкам DLL; для видео достаточно `subTitles`).
3. **Текст:** если строка начинается с `$` — искать символ `NAME` (без `$`) в DAT; если это string-символ — взять его значение; иначе — использовать строку как есть (fallback). Поддержать локализацию: в `KM_LocalizationEN.mod`/`KM_ScriptsEN.mod` DAT для языка; для других языков — соответствующие DAT.
4. **Отрисовка:** поверх видео, в виртуальных координатах 8192×8192 (масштаб на 400×240): шрифт `DLG_CONVERSATION.TGA` (есть в `KM_Textures.mod` и `Textures.vdf`: `DLG_CONVERSATION.TGA` 1 068 байт + `-C.TEX`); цвет — по zCOLOR из `0xab1e90` (проверить фактический ARGB на 3DS); ширина = `maxWidth + 2*lineHeight`, высота = `(max(3,lines)+1)*lineHeight`, `X=(8192-width)/2`, `Y=7424-(height-lineHeight)/2`; центрирование по вертикали; без фона. На 3DS из-за малого экрана (400×240) шрифт/размеры, вероятно, придётся адаптировать (уменьшить/перенести строки) — проверить читаемость.
5. **Синхронизация:** по текущему времени видео в мс; при пропуске/остановке/закрытии видео скрывать субтитр (не показывать поверх следующей сцены); при `t` вне интервалов — ничего.
6. **Интеграция:** `engine/video.h`/`engine/video.cpp`/`engine/app_video.cpp` (там уже проигрывается `video.pak`, `PlayVideo`); добавить загрузку SRT и вызов отрисовки субтитров в кадре видео; проверить `OutroKm.bik`/`IntroKm.bik` и имена файлов (регистр).

### 3.3. `ZLOCALIZEDLOGENTRIES.DLL` (302 592 байта) — локализованный журнал

**Факт.**

- Экспорт `RTDynamicCast_MT` (`0x25880`); ImageBase `0x10000000`, SizeOfImage `0x4f000`.
- Строки: `&oCLogTopic::Archive`, `TOPICDESCRIPTION`, `The symbol containing the description "`, `" was not found in the symbol table!`, `TOPICSECTION`, `TOPICSTATUS`, `LOGTOPICENTRYCOUNT`, `LOGMANAGERENTRYCOUNT`, `&oCLogTopic::Unarchive`, `The symbol "`, `&oCLogEntry::Archive`, `ENTRYDESCRIPTION`, `&oCLogEntry::Unarchive`.
- Хуки: `&oCLogTopic::Archive` → `0x15e0`, `&oCLogTopic::Unarchive` → `0x17b0`, `&oCLogEntry::Archive` → `0x19b0`, `&oCLogEntry::Unarchive` → `0x1a70`.
- **Archive (тема):** ищет строковый символ DAT, чьё содержимое совпадает с описанием (`0x14c0`, case-insensitive `CompareI`); если найден — пишет в архив его **имя** под ключом `TOPICDESCRIPTION`, иначе сырой текст; пишет `TOPICSECTION`, `TOPICSTATUS`, `LOGTOPICENTRYCOUNT`, `LOGMANAGERENTRYCOUNT`; для каждой записи — `ENTRYDESCRIPTION` (аналогично).
- **Unarchive (тема, `0x17b0`):** читает `TOPICDESCRIPTION`; пытается `parser->GetSymbol(name)` (`0x14a0` → EXE `0x7938d0`); если символ найден — берёт его текст (`0x1440` → EXE `0x7a2040`), иначе логирует через `CCmd` (`The symbol "<name>" was not found in the symbol table!`) и использует сохранённый текст (`0x1360`); читает `TOPICSECTION` → `[edi+0x14]`, `TOPICSTATUS` → `[edi+0x18]`, `LOGTOPICENTRYCOUNT` → счётчик; создаёт объекты записей (`0x14` байт, ctor `0x100222dc`) и вызывает `oCLogEntry::Unarchive` (`0x1a70`) для каждой; аналогично для `ENTRYDESCRIPTION` (`0x1a70`: `ENTRYDESCRIPTION` → символ или сохранённый текст).
- **Старые сейвы (1.2.11):** в них нет полей `TOPICDESCRIPTION`/`TOPICSECTION`/`TOPICSTATUS`/`LOGTOPICENTRYCOUNT`/`LOGMANAGERENTRYCOUNT`/`ENTRYDESCRIPTION` (в old DAT таких символов нет, плагин — только 2.0). При чтении старых сейвов `zCArchiver` вернёт 0/пусто; логика плагина не предусматривает явной миграции → **риск потери/пустых описаний/счётчиков**; в порте не полагаться на это.

**Для порта.**

- В `engine/game_save.cpp` (`SAVE_VERSION=1`, строки 149–157, 281–289) сейчас сохраняется сырой текст (`_logTopics[i].name`, `_logEntries[i].text`). Для 2.0: хранить в сейве **и** ссылку (имя строкового символа DAT / ключ локализации), **и** резервный текст; при загрузке: если символ найден и это string — взять его (локализованный) текст, иначе — сохранённый текст; отсутствие полей в старых слотах обрабатывать как «нет локализованной ссылки» (использовать текст).
- При смене языка (если порт поддерживает) журнал должен перечитывать описания по символам.
- В `engine/game.h` (`GameLogEntry`, строки 176, 464–467, 888–890) при необходимости добавить поле `symName`/`localizationKey`.
- Проверить, какие символы в new DAT формируют описания тем/записей (`OCLOGTOPIC.M_STRDESCRIPTION`, `M_ENUSECTION`, `M_ENUSTATUS`; функции `LOG_*`) и что их имена совпадают с текстами (поиск case-insensitive). `TOPICDESCRIPTION` и др. — это ключи архива, а не символы DAT.

### 3.4. `GOTHICENGINEIMPROVELOADSPEED.DLL` (227 328 байт)

**Факт.** Union-плагин без экспортов; патчит `&oCWorld::InsertInLists`, `&oCWorld::Unarchive`, `&oCAniCtrl_Human::InitAllAnis`, `&oCAniCtrl_Human::InitAnimations`; использует `npcCount` и имена анимаций (`S_DIVE`, `S_SWIM`, `T_JUMP...`, `RUNL/RUNR`, `SNEAK`, `WALK...`, `T_WARN`, `CBOW`, `FIST`).

**Вывод.** Только ускорение загрузки оригинального движка (предзагрузка/инициализация анимаций/списков VOB); игровой логики не добавляет. На 3DS не нужен: у порта свой загрузчик/запечённые данные; не портировать.

### 3.5. Контекст: Gamepad, Theme, DLC, локализация

**Факт.**

- `zGamePad.dll` в установке 2.0 отсутствует (`system\` содержит `KmLib.dll`, `KmSteam.dll`, `KmDiscord.dll`, `bass.dll`, `Shw32.dll` и др.; `zGamePad.dll`, `KmGog.dll` — нет). Поэтому условная ветка KmLib-хуков (§1.6.6) не активна, а `MessageBoxA` «Detected old version…» в штатной установке не появляется (если DLL отсутствует — проверка не срабатывает; **гипотеза**, уточнить по `0xef20`).
- `KM_GamepadConfig.mod` (2 файла: `CONTROLS.GAMEPAD.OVERLAY`, `STRINGS.GAMEPAD.OVERLAY`) содержит маппинги кнопок геймпада: `Torch` (JOY_RSTICK → `KEY_T`, условия `!Cond_InterfaceIsOpen, !Cond_FightMode, !Cond_InventoryIsOpen, Cond_CanQuickPotionDrink`), `SummonP/O/A` (JOY_LB+JOY_Y/B/A → `KEY_P/KEY_O/KEY_GRAVE`, условия `Cond_VideoIsOpen`, `Cond_HasFocusNpc`), `CraftingHelp/Left/Right` (`Cond_IsDialogTop, Cond_IsOnTrade`), `SkipDialogue` (`Cond_IsPlayerTalking`), `InventoryCategoryHelp` (`Cond_InventoryIsOpen`), `CreditsSpeedUp/Pause/Back` (`Cond_G1`), `KeyDisable Controls.ArrowLeftG1/ArrowRightG1/InventoryConfirmTrade`. Условия `Cond_VideoIsOpen`, `Cond_HasFocusNpc`, `Cond_IsOnTrade`, `Cond_IsDialogTop`, `Cond_InterfaceIsOpen`, `Cond_InventoryIsOpen`, `Cond_FightMode`, `Cond_CanQuickPotionDrink` — это и есть точки, где `zGamePad` вызывает скриптовые `Summon_/Torch_/Crafting_CanPerformGamepadAction` (через KmLib-хуки). На 3DS при собственном управлении кнопками/нижним экраном нужно реализовать аналогичные проверки нативно (или вызывать эти скриптовые функции из порта).
- `KM_GamepadTheme.mod` — 44 текстуры (`QUICKSLOT_*`, `SPELLBOOK_*`, `QUICKMENU_*`) для геймпад-UI (2.0). Не обязательны для базового запуска; можно использовать для нижнего экрана 3DS при желании.
- `KM_LocalizationEN.mod` — 6 ресурсов (`SPLASH.BMP`, `KM_CARD_DECK_01-C.TEX`, `MAP_ARCHOLOS_02-C.TEX`, `MAP_ARCHOLOS_ARAXOS_02-C.TEX`, `MENU_KM_ARCHOLOS-C.TEX`, `SAVING-C.TEX`); `KM_ScriptsEN.mod` — `OU.BIN`, `GOTHIC.DAT`, `MENU.DAT`. `Gothic.ini` 2.0: `[GAME] subTitles=1`, `subTitlesAmbient/Player/Noise=1`, `[SOUND] musicVolume=0.5`, `[INTERNAL] gamePath=ARCHOLOS_MAINLAND.ZEN`, `gameStarts=0`.
- DLC/доп. контент: в new DAT есть `HARDCORE`-контент, `MENU_CREDITS_MOTD`, `KM_Credits.mod` с `CREDITSMODOFTHEDECADE.STXT`; базовая кампания должна запускаться без DLC (план §8). Плагин `GOTHICENGINEIMPROVELOADSPEED` в списке благодарностей `CREDITSMODOFTHEDECADE.STXT` (строка 1995) — только упоминание.

---

## 4. Итоговый план внедрения для `gothic3ds`

### 4.1. P0 — без этого 2.0 не стартует/ломается

1. **`ARCHOLOSPATCHESAPPLIED = 1`** до первого `initPerceptions()`/`INIT_MOD` (для VM с символом; в `GameScript` конструктор/`initCommon`; см. `ARCHOLOS2_CALLBACKS_RU.md` §2.13, §5). Иначе `INIT_MOD` делает `RSR` после `MEM_FATAL(ERROR_UNION)` и `INIT_KMLIB`/`KMLIB_INITIALIZEMENU`/Hardcore не выполняются.
2. **Не ломать WinAPI-заглушки:** `LOADLIBRARY`/`GETPROCADDRESS` должны возвращать ненулевое (`0x1`), чтобы `INIT_KMLIB`/`KMLIB_GETPROCADDRESS` не доходили до `MEM_FATAL`; `CALL__CDECL` при `func==0x1` — no-op (`cpu32.cpp:232–236`). Не допускать `CALL__CDECL(0)`.
3. **`MEM_*` для настроек:** `MEM_GothOptSectionExists` → реальная проверка секции (иначе Hardcore-блок `INIT_MOD` не сработает), `MEM_SetGothOpt` → запись/стор, `MEM_GetGothOpt` → чтение с дефолтами (в т.ч. `[HARDCORE]`, `[GAME] playVideos/subTitles`, `[SOUND] musicVolume/musicEnabled`).
4. **Защита от отсутствующих externals:** зарегистрировать `register_default_external` в 3DS overlay `GameScript` (лог + безопасный возврат) или закрыть 76 отсутствующих externals; иначе ZenKit VM бросает `be: no external registered for NAME` (`DaedalusVm.cc:667–675`).
5. **Сохранения:** не менять глобально `SAVE_VERSION=1`; добавить в заголовок слота порта метку версии контента (2.0/1.2.11) и Hardcore; помечать несовместимые слоты `(incompatible)`; проверять заголовок до освобождения сессии; нативная проверка `HARDCORE` vs `INITIALISHARDCORE` (вместо `MEM_FATAL`).
6. **Меню/версия/слоты:** `MENU_VERSION` = `GAME_VERSION_NAME` (`v2.0`); поддержать `MENU_GAME` (ingame-меню), пункты `MENU_CREDITS_*`, `MENU_MAIN`/`MENU_GAMESTART_CONFIRM`; `start_menu.cpp` сейчас читает только `MENU_MAIN` (`:155`) и не знает Hardcore/credits.
7. **Музыка:** поддержать `MUSICZONE`/`MUSICTRACK` и `MUSIC_OVERRIDETRACK`/`MUSIC_DISABLEOVERRIDE` (иначе 133+91 вызовов — no-op, сцены без музыки); проверить `music.pak` имена (`music/<stem>` lowercase, `sound_bake.cpp:452–453, 492`).
8. **Видео/субтитры:** `PLAYVIDEO` + `GAME.playVideos` + SRT-субтитры (`GAME.subTitles`, `DLG_CONVERSATION.TGA`, `$INTRO_SUBTITLE_*`/`$OUTRO_SUBTITLE_*`); проверить `video.pak`/`engine/app_video.cpp`.
9. **Титры:** `STARTMENUS`/`STARTCREDITS`/`STARTFINALBOARDSCREDITS` + STXT-парсер (`CREDITSMODOFTHEDECADE.STXT` → `CREDITS.STXT`).

### 4.2. P1 — функциональность 2.0

- Hardcore: меню `MENU_GAMESTART_HARDCORELEVEL` (слайдер Expert/Master/Madness/Custom, `MENU_GAMESTART_HARDCORE_PAGE1..8`, `MENU_GAMESTART_CONFIRM`), INI `[HARDCORE]` (27 ключей), `HARDCORE`/`HARDCORE_DIFFICULTY`/`INITIALISHARDCORE`, `STARTUP_GLOBAL`, консольные команды `hardcore tier 0..3`; выяснить/реализовать штатный путь включения `HARDCORE`.
- `GameServices_*`: перехват/заглушки (P0 — не падать; P1 — локальные счётчики/ачивки, если нужно).
- `GAME_KEYEVENT`/`C_CAN*`/`KM_PERFRAME`/`GETWORLDNAME` и остальные callback-хуки — см. `ARCHOLOS2_CALLBACKS_RU.md` (P0/P1 по плану §3).
- `DOCUMENTSREADSTATES` (индикатор непрочитанных документов, сортировка в инвентаре/журнале).
- `zLocalizedLogEntries`: хранение/восстановление ссылки на символ + текста; локализация журнала после смены языка.
- `PLAYVIDEO`/`OutroKm.bik`/`IntroKm.bik`, `STARTFINALBOARDSCREDITS`.
- `INIT_MUSICSYSTEM_ALWAYS` после загрузки сейва.

### 4.3. P2 / no-op

- **No-op:** `InitializeAlways` (DLL), `PC_SCOPE`, waynet-хуки KmLib, внутренние хуки `0x10dd0`, inline-патчи EXE, `SetProcessWorkingSetSize`, `MapFileAndCheckSumW`, `MessageBoxA`, поток памяти (`0x1600`/`0x1ac0`/`0xd240`), `KmSteam/KmGog/KmDiscord`, `GOTHICENGINEIMPROVELOADSPEED`, прогресс-бар `0xe610/0xe790/0xe850`, zGamePad-хуки (если порт не реализует gamepad-условия), `ChromeTraceEvent`.
- **P2:** кастомный прогресс-бар, `GamepadTheme` для нижнего экрана, локальные ачивки/статы.

### 4.4. Файлы и точки интеграции (без изменения кода в этом документе)

| Файл/модуль | Что делать |
|---|---|
| `port/opengothic/3ds/game/gamescript.cpp` (`:216–246`, `:759–760`) | В `GameScript`: маркер `ARCHOLOSPATCHESAPPLIED`; `register_default_external`; `override_function` для `MUSIC_OVERRIDETRACK`, `MUSIC_DISABLEOVERRIDE`, `GAMESERVICES_*`, `STARTMENUS` (или нативный хук); кэш символов |
| `port/opengothic/3ds/game/compatibility/directmemory.cpp` (`:1642–1666`, `:1840–1871`) | `MEM_GothOptSectionExists`/`MEM_GothOptExists`/`MEM_SetGothOpt`; сохранить WinAPI-заглушки `0x1`; при необходимости `safeOverrideFunction`/`dummyfy` для KmLib-обёрток |
| `port/opengothic/3ds/game/compatibility/cpu32.cpp` (`:232–251`) | Оставить no-op для `0x1`; при sentinel-адресах — `register_stdcall`/`register_thiscall`; не допускать `func==0` |
| `port/opengothic/3ds/zenkit/DaedalusVm.cc` (`:667–675`) | `register_default_external` (если не в `setupVmCommonApi` overlay) |
| `port/opengothic/src/og_runtime.cpp` (`saveSlot`/`loadSlot`) | Метка версии контента/мода, Hardcore, несовместимые слоты; проверка до освобождения сессии |
| `engine/game_save.cpp`, `engine/saves.h` | Формат сейва порта: ссылка на символ журнала + текст; не менять глобально `SAVE_VERSION=1` |
| `engine/start_menu.cpp` | `MENU_VERSION` (`v2.0`), `MENU_GAME`, Hardcore-меню, `MENU_CREDITS_*`, пометка `(incompatible)`, `NEW_GAME` для Hardcore |
| `engine/music.cpp`, `engine/music.h` | `MUSICZONE`/`MUSICTRACK`, override/disable, `[SOUND]`, `music.pak`; `C_MUSICTHEME` fallback для старых модов/G1/G2 |
| `engine/video.h`, `engine/video.cpp`, `engine/app_video.cpp` | `GAME.playVideos`, SRT-субтитры, `GAME.subTitles`, шрифт `DLG_CONVERSATION.TGA`, скрытие при пропуске |
| `engine/game_doc.cpp`, `engine/app_doc.cpp`, журнал | `DOCUMENTSREADSTATES`, локализованные описания |
| `engine/game.h` (`GameLogEntry`, `:176, 464–467, 888–890`) | Поле для имени символа/ключа локализации |
| `tools/bake/sound_bake.cpp` (`:452–453, 492`) | Уже бейкает `music/<stem>` без `C_MUSICTHEME`; проверить 71 `.OGA`/`NOSOUND` |
| `tools/bake/video_bake.h` / бейкер видео | Добавить извлечение `.SRT` (INTROKM/OUTROKM) в пакет/рядом с видео |
| `tools/bake` (VFS/пак) | Добавить `.STXT` (`CREDITS.STXT`, `CREDITSMODOFTHEDECADE.STXT`) в `data.pak` или читать из `KM_Credits.mod` |
| `engine/start_menu.cpp` / новый экран титров | STXT-парсер, прокрутка, фон/картинки/шрифты, музыка, управление |

### 4.5. Тестовые сценарии

1. **Старт 2.0 без `MEM_FATAL`:** в логе нет `ERROR_UNION`/`ERROR_KMLIB*`/`ERROR_KMLIB_GETPROCADDRESS`; `INIT_MOD` проходит, `KMLIB_INITIALIZEMENU` вызывается; `INIT_GAMESTART`/`INIT_ALWAYS` выполняются; нет `be: no external registered`.
2. **Главное меню:** `MENU_MAIN`, версия `v2.0`, пункт «Credits»; `MENU_GAME` в игре; загрузка списка слотов с пометкой `(incompatible)` для старых/несовместимых.
3. **Новая игра:** `NEW_GAME` → `STARTUP_GLOBAL` (если Hardcore) → `INIT_GAMESTART` → `INIT_ALWAYS`; `STARTMENUS`/титры не ломают запуск.
4. **Hardcore:** выбор Expert/Master/Madness/Custom в меню; проверка INI `[HARDCORE]` и значений `HARDCORE_*`; `HARDCORE`/`INITIALISHARDCORE`; сохранение → загрузка (совпадение флага) и попытка загрузки несовместимого сейва (пометка/отказ); консольные команды `hardcore tier 0..3`.
5. **Сохранение/загрузка:** 10 циклов; `SAVE_VERSION` порта не сломан; слоты 1.2.11 не перезаписываются/помечаются; `MUSIC_CURRENTOVERRIDE`/`INIT_MUSICSYSTEM_ALWAYS` восстанавливает override; `INITIALISHARDCORE` сохраняется.
6. **Музыка:** зона → бой → `MUSIC_OVERRIDETRACK` (музыкант/сцена) → `MUSIC_DISABLEOVERRIDE` → возврат к зоне; `CREDITS`/`CREDITS_MYRTANYBRZAK`/`CREDITS_GOTHICPIANO` (`43`/`34A`/`42`); пауза/громкость.
7. **Титры:** `STARTCREDITS` (MOTD → BASE), прокрутка, Space-пауза, ускорение Shift/стрелки, фон/картинки/шрифты, музыка `CR1/CR2/CR3_DAY_STD` (или `CREDITS*`), выход/возврат; `STARTFINALBOARDSCREDITS` с `OutroKm.bik`.
8. **Субтитры:** `INTROKM.BIK`/`OUTROKM.BIK` с `GAME.subTitles=1` и `0`; ключи `$INTRO_SUBTITLE_1..18`, `$OUTRO_SUBTITLE_1..4` → тексты DAT; тайминги; пропуск ролика/закрытие — субтитр исчезает; читаемость на 400×240; отсутствие `DLG_CONVERSATION.TGA` не роняет.
9. **Журнал:** записи с описаниями-символами; сохранение → загрузка → смена языка (если поддерживается) → текст локализован/восстановлен; старый слот без новых полей не теряет записи.
10. **Gamepad-условия (если реализуются):** `Torch`/`Summon`/`Crafting` условия в меню/бою/торговле/видео; `CreditsSpeedUp/Pause/Back`; отсутствие `zGamePad.dll` не вызывает ошибок/MessageBox.
11. **Регрессии:** G1/G2 и Archolos 1.2.11 — старые сейвы, музыка `C_MUSICTHEME`, видео без SRT, меню без Hardcore/credits; отсутствие символов 2.0 не ломает.

### 4.6. Спорные места и что проверить на консоли/в оригинале

- **Механизм включения `HARDCORE`:** кто вызывает `hardcore tier 0..3`/`HARDCORETIER*COMMAND` при штатном выборе Hardcore в меню (см. §1.7.2). Проверить на реальном запуске (лог/консоль/отладчик) и решить, как порт выставляет `HARDCORE`.
- **`0xef20` и отсутствие `zGamePad.dll`:** точное условие показа `MessageBoxA` (проверяется ли наличие файла до `MessageBoxA` или только версия). На 3DS не критично, но важно для понимания оригинального поведения.
- **Музыкальный алгоритм KmLib `0x4b80`/`0x3740`/`0x51f0`/`0x52d0`:** точный выбор трека по `MUSICZONE` (день/ночь/угроза/бой), соответствие старых имён `CR1_DAY_STD`/`ME1_DAY_STD` новым `MUSICTRACK` (`43`/`34A`/`42`), поведение при `NOSOUND`/отсутствии файла. Требует проверки на слух/в логе.
- **`playVideos`/видео:** `0x42b940` — какая именно функция (интро/ролик) и как `playVideos` влияет на `INTROKM.BIK`/`OUTROKM.BIK`; проверить `OutroKm.bik` в `video.pak`.
- **STXT:** точная геометрия прокрутки/раскладки `card`/`columns`/`format`/`space=page` и поведение `[track=...]` (WAV) в 2.0; на 3DS можно упростить, но сохранить читаемость и порядок блоков.
- **`CREDITSMODOFTHEDECADE.STXT`:** `[track=AMBIENTTONE_03_DARK.WAV]` — есть ли файл в `KM_Sound.mod`/`Sounds.vdf`; `[image=credits_logo_14.tga]` и др. — проверить наличие всех реально используемых (не только в комментариях) ресурсов.
- **SRT fallback `$TOKEN`:** точная цепочка fallback в `ZVIDEOSUBTITLES.DLL` (`0x2032–0x2126`) и обработка `$`/неизвестного ключа; для 2.0 достаточно lookup символа без `$` и raw-text fallback.
- **zLocalizedLogEntries и старые сейвы:** поведение `zCArchiver` при отсутствии ключей (пустая строка/0) — проверить на старом слоне 1.2.11; в порте явно обрабатывать отсутствие.
- **Внутренние хуки `0x10dd0` и inline-патчи `0x8710/0x8c20/0x12140`:** полное назначение не реверсировано; если в 2.0 проявятся баги боя/инвентаря/сохранений, вернуться к ним.
- **`GAMESERVICES_GETSTAT` = 0 vs -1:** в порте `CALL__CDECL(1)` возвращает 0, а не `-1`; если важна точная семантика (не инкрементить/не открывать ачивки при отсутствии сервиса), перехватить и вернуть `-1`.
- **3DS-адаптация UI:** размеры/шрифты титров и субтитров на 400×240, производительность прокрутки/рендера, память на текстуры `FINALBOARDS_*`/`FONT_CREDITS_*` (крупные: `FONT_CREDITS_HEADING-C.TEX` 2 097 188 байт, `FINALBOARD_CITY_THINK-C.TEX` 1 048 612 байт — учесть downscale/кэш).

---

## Приложение. Временные артефакты анализа (вне репозитория)

Каталог: `C:\Users\vasya\AppData\Local\Temp\opencode\`

- `new_GOTHIC.DAT`, `old_GOTHIC.DAT`, `new_MENU.DAT`, `audit_full.py`, `my_*.py`/`my_*.txt` — разбор DAT (символы, вызовы, дизассемблер функций, хардкор, музыка, GameServices, меню).
- `km_hooks_new.txt`, `km_hooks2..5.txt`, `km_hookpairs.txt`, `km_misc_dis.txt`, `km_new_strings.txt`, `km_old_strings.txt`, `km_strings_all.txt`, `km_initmenu_new.txt`, `km_music.txt` — дизассемблер и строки `KmLib.dll`.
- `km_mods_extracted\` — `KM_Credits___WORK_DATA_CREDITS.STXT`, `KM_Credits___WORK_DATA_CREDITSMODOFTHEDECADE.STXT`, `INTROKM.SRT`, `OUTROKM.SRT`, `ZARCHOLOS.PATCH`, распакованные `.D`/текстуры.
- `km_plugins_extracted\` — `ZCREDITS.DLL`, `ZVIDEOSUBTITLES.DLL`, `ZLOCALIZEDLOGENTRIES.DLL`, `GOTHICENGINEIMPROVELOADSPEED.DLL`.
- `zc_methods.txt`, `zc_dis1.txt`, `zc_dis2.txt`, `zc_vtable.py` — `ZCREDITS.DLL`; `zvid_core.txt`, `zvid_draw.txt`, `zvid_more.txt`, `zvid_init.txt`, `zvid_dis.txt` — `ZVIDEOSUBTITLES.DLL`; `zlog_dis.txt`, `zlog_help.txt` — `ZLOCALIZEDLOGENTRIES.DLL`.
- `check_credit_assets.py`, `analyze_stxt.py`, `stxt_stats.py`, `vdf_find.py`, `extract_km_mods.py` — проверка ресурсов и статистика STXT.
