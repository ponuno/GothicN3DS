# Archolos 2.0: 12 callback-хуков, `ARCHOLOSPATCHESAPPLIED` и все 53 секции `ZARCHOLOS.PATCH`

Дата: 2026-12-21. Рабочая копия: `C:\gothic3ds`.
Статус: только статический анализ и план интеграции; исходники `engine/`, `port/` и `third_party/` не изменялись.

Обозначения:

- **Подтверждено (DAT)** — прочитано из байткода `new_GOTHIC.DAT` / `old_GOTHIC.DAT` скриптовым парсером (Daedalus v50).
- **Подтверждено (PATCH)** — взято из `%TEMP%\ZARCHOLOS.PATCH` и дизассемблера `Gothic2.exe` (Capstone, адреса — виртуальные адреса PE).
- **Подтверждено (PORT)** — прочитано в исходниках `port/opengothic` / `third_party/OpenGothic`.
- **Гипотеза / требует проверки** — явно помечено; не выдаётся за факт.

Исходные артефакты анализа (в `C:\Users\vasya\AppData\Local\Temp\opencode`):
`new_GOTHIC.DAT`, `old_GOTHIC.DAT`, `ZARCHOLOS.PATCH`, `archdat2.py`, `q_*.py`,
`startup_dump.txt`, `keyblock.txt`, `globals_new.txt`, `aivar_hits.txt`, `orig_patch*.txt`.

---

## 1. Методика и проверка

- `new_GOTHIC.DAT` (Archolos 2.0): 239 342 символа, 11 154 187 байт кода, 317 externals.
- `old_GOTHIC.DAT` (Archolos 1.2.11): 206 712 символов, 6 728 173 байт кода.
- Все 12 хуков + `GAME_KEYEVENT_BLOCK` / `GAME_KEYEVENTINIT` / `GAME_KEYEVENT_` проверены по таблице символов и байткоду.
- Ни один из 12 хуков не имеет прямых script-вызовов в `new_GOTHIC.DAT`: их вызывает только движок через `CallFunc` из `ZARCHOLOS.PATCH`. Это подтверждает, что имена являются именно engine callback API, а не обычными скриптовыми функциями.
- Оригинальный `Gothic2.exe` использован для привязки адресов ассемблерных вставок и HEX-патчей к инструкциям. Адреса PE на 3DS не существуют; переносится семантика и точки принятия решения в порту.

### 1.1. Сводная таблица 12 хуков

| # | Символ (new DAT) | Индекс | Адрес кода | Тип / flags | Что делает (кратко) | Секция патча |
|---|---|---:|---:|---|---|---|
| 1 | `KM_PERFRAME` | 150886 | `0xAA32B9` | `VOID()` / 1 | Раз в кадр запускает `QUESTSEVENTSMANAGER` и `RANDOMEVENTSMANAGER` при валидном HERO и отсутствии паузы/меню/загрузки | `PerFrame callback` (436–447) |
| 2 | `GETWORLDNAME` | 46192 | `0x25C3B` | `STRING()` / 3 | Возвращает локализованное имя мира/зоны для меню сохранения | `SetSaveWorldName` (448–462) |
| 3 | `GAME_KEYEVENT` | 150783 | `0xA93BA4` | `VOID(INT KEY)` / 1 | Сохраняет `KEY` и, если нет блокировки ввода, раздаёт его 7 обработчикам | `OnInput callback` (754–770) |
| 4 | `C_CANOPENINVENTORY` | 55743 | `0x72F11` | `INT()` / 3 | Разрешает открыть инвентарь | `CanOpenInventory` (463–478) |
| 5 | `C_CANSHOWMANABAR` | 46272 | `0x275B3` | `INT()` / 3 | Разрешает показ мана-бара | `CanShowManaBar` (479–494) |
| 6 | `C_CANPROGRESSTIME` | 46276 | `0x27648` | `INT()` / 3 | Разрешает ход времени (если `ISINCAMERA == FALSE`) | `CanProgressTime` (495–514) |
| 7 | `C_CANFOCUSNPC` | 46110 | `0x25243` | `INT()` / 3 | Разрешает фокус/выбор NPC в качестве цели | `CanFocusNpc` (546–648) |
| 8 | `C_SHOWFOCUSBAR` | 46111 | `0x25306` | `INT()` / 3 | Разрешает показ полосы/информации фокуса для NPC | `ShowFocusBar` (649–669) |
| 9 | `C_FORCEUNTRANSFORM` | 46294 | `0x2784C` | `INT()` / 3 | Одноразовый запрос принудительного превращения обратно в героя | `ForceUntransform callback` (670–684) |
| 10 | `C_CANUNTRANSFORM` | 46529 | `0x2B77B` | `INT()` / 3 | Разрешает автоматическое превращение обратно | `CanUntransform callback` (685–702) |
| 11 | `C_CANPARADEBLOCK` | 46297 | `0x2787F` | `INT()` / 3 | Разрешает блок/парирование в бою | `CanParade callback` (703–753) |
| 12 | `C_CANPARADEJUMP` | 46298 | `0x27907` | `INT()` / 3 | Разрешает прыжок/отскок в парировании | `CanParade callback` (703–753) |
| — | `ARCHOLOSPATCHESAPPLIED` | 939 | const INT = 0 | const, count 1 | Маркер «патчи Union/Archolos применены»; проверяется `INIT_MOD` | `<unnamed>` (880–893) |

Дополнительные символы, важные для этих хуков (new DAT):

- `GAME_KEYEVENT_BLOCK` — mutable INT, начальное значение `0`; сбрасывается в `FALSE` в `INIT_ALWAYS` (индекс 150824, `0xA97E65`).
- `GAME_KEYEVENT.KEY` — параметр/глобал `KEY` функции `GAME_KEYEVENT`.
- `ISINCAMERA` — mutable INT, начальное `0`, индекс 46275; читается `C_CANPROGRESSTIME` и `TORCH_KEYEVENT`.
- `ALWAYSSHOWMANABAR`, `PLAYERFISTFIGHT`, `PLAYERLOCKINVENTORY`, `SHOULDUNTRANSFORMFROMMONSTERBACKTOHERO`, `BLOCKUNTRANSFORMFROMMONSTERBACKTOHERO`, `BOXINGBELTEQUIPPED`, `MG102_PENTAGRAMTIME`, `HARDCORE`, `HARDCORE_IFRAMES` — игровые глобалы, используемые хуками.
- `INIT_MOD` (индекс 71660, `0x2084DB`): проверяет `ARCHOLOSPATCHESAPPLIED`; при `0` вызывает `MEM_FATAL(ERROR_UNION)` (символ 14931). Вызывается через `INITPERCEPTIONS` при создании сессии.
- `QUESTSEVENTSMANAGER` (150595, `0xA811CC`) и `RANDOMEVENTSMANAGER` (150599, `0xA81273`) — вызываются только из `KM_PERFRAME`.

---

## 2. Подробная семантика 12 хуков и `ARCHOLOSPATCHESAPPLIED`

### 2.1. `KM_PERFRAME` — `VOID()` (секция 26, строки 436–447)

**Подтверждено (PATCH).** Вставка по адресу `0x6C8A71` перед оригинальной инструкцией (`orgcode`):
`mov ecx, 0xAB40C0` (parser), `push "KM_PERFRAME"`, `call 0x7929D0` (`CallFunc`), затем `orgcode`.
Оригинальный вызов в этом месте — `call 0x4816C0` (по дизассемблеру места).

**Подтверждено (DAT), байткод `0xAA32B9`:**

1. `PUSHVI HERO; HLP_ISVALIDNPC; NOT; BZ` — если `HERO` невалиден, выйти.
2. `MEM_GAME.OCGAME.SINGLESTEP != 0` → выйти.
3. `SAVE_SCREEN | LOAD_SCREEN | PAUSE_SCREEN != 0` → выйти.
4. Вызвать `QUESTSEVENTSMANAGER()`, затем `RANDOMEVENTSMANAGER()`.

**Смысл.** Хук — «тик мира/событий раз в кадр», но только в нормальном игровом состоянии, когда герой уже создан и не открыты сохранение/загрузка/меню/пошаговый режим.

**Точки порта.** `GameSession::tick` (`port/opengothic/3ds/game/gamesession.cpp:349-355`, 389) — вызывать после `vm->tick(dt)`/`wrld->tick(dt)` (или в конце `GameSession::tick`), но только при активной сессии, `!Gothic::inst().isPause()`, `loadState == Idle` и без открытого меню. В порту `memGame` (`port/opengothic/3ds/game/compatibility/directmemory.cpp:614-641`) не синхронизируется с паузой/меню/загрузкой, поэтому до вызова нужно либо обновлять поля `oCGame.SINGLESTEP/SAVE_SCREEN/LOAD_SCREEN/PAUSE_SCREEN` (новый метод `DirectMemory::syncGameState`), либо дополнительно проверять состояние в C++. Лучше и то и другое: скриптовая проверка остаётся контрактом, C++ guard защищает от вызова в неподходящем состоянии.

### 2.2. `GETWORLDNAME` — `STRING()` (секция 27, строки 448–462)

**Подтверждено (PATCH).** Вставка по адресу `0x42A544`: `orgcode`, затем `CallFunc("GETWORLDNAME")` и `PopString` (`0x791940`). Это место формирования имени мира в меню сохранения (`SetSaveWorldName`); оригинальный вызов рядом — `0x42A6B0`.

**Подтверждено (DAT), байткод `0x25C3B`:**

- Если `CURRENTMUSICZONE` начинается с одного из префиксов (`STR_STARTSWITH`, функция #31011, `0x9F04`), вернуть строку:

| Префикс `CURRENTMUSICZONE` | Результат |
|---|---|
| `CRH_`, `HAR_`, `CIT_`, `CMD_` | `City` |
| `VIL_` | `Silbach` |
| `MIN_`, `WLF_` | `Wolf's Den` |
| `MON_` | `Monastery` |
| `HAV_` | `Haven` |
| `VIN_` | `Valerio's Vineyard` |
| `SWP_` | `Swamps` |

- Иначе, если `CURRENTLEVEL` равен `5 / 9 / 10 / 11 / 12`, вернуть соответственно:
  `ARCHOLOS_ZEN` → `Archolos`; `9` → `Archolos`; `10` → `Mine`; `11` → `Tomb`; `12` → `Sewers` (по константам/строкам DAT; соответствие номеров — из анализа bytecode).
- Иначе вернуть `OWORLD.WORLDNAME` (через `GMOVI MEM_WORLD`, т.е. имя текущего мира загруженного мира).

**Отличие old 1.2.11.** В старом DAT та же логика префиксов/уровней, но fallback возвращал пустую строку `''`, а не `OWORLD.WORLDNAME` (подтверждено сравнением `old`/`new`). В старом DAT `GETWORLDNAME` вызывался старым `PATCHSAVEGAMEWORLD_HOOK`; в новом — напрямую патчем `SetSaveWorldName`.

**Точка порта.** Не заменять `SaveGameHeader::world` в `GameSession::save` (`gamesession.cpp:194-209`) на локализованную строку: `hdr.world` используется при загрузке/`legacyPossible` как техническое имя мира. Хук применять там, где нужен текст для меню/списка сохранений (например, `OpenGothicRuntime::refreshWorldInfo` / отображение слота в `PortUi`/меню), с fallback `wrld->name()` при отсутствии символа. Проверить, где именно порт показывает имя мира в сохранении; если отдельного поля нет — использовать результат только для отображения слота.

### 2.3. `GAME_KEYEVENT` — `VOID(INT KEY)` (секция 37, строки 754–770)

**Подтверждено (PATCH).** По адресу `0x6FD434` заменены 6 байт оригинальной инструкции `cmp dword ptr [ebp+0xB0], ebx`:
`GetIndex("GAME_KEYEVENT")` (`0x793470`), затем `CallFunc(index, esi)` (`0x7929F0`), затем `orgcode`.
То есть в параметре `KEY` передаётся значение из `esi` — код клавиши оригинального движка (формат DirectInput-сканкода, см. ниже).

**Подтверждено (DAT), байткод `0xA93BA4`:**

- `GAME_KEYEVENT.KEY = KEY`.
- Если `GAME_KEYEVENT_BLOCK == FALSE`, последовательно вызвать с `KEY`:
  1. `TORCH_KEYEVENT(KEY)`
  2. `SUMMONKILL_KEYEVENT(KEY)`
  3. `SUMMONPASSIVE_KEYEVENT(KEY)`
  4. `SUMMONATTACK_KEYEVENT(KEY)`
  5. `AMBIENTVOBS_KEYEVENT(KEY)`
  6. `ACROBATICONOFF_KEYEVENT(KEY)`
  7. `CRAFTINGVIEW_TABSWITCHER(KEY)`
- Иначе вызвать `PRINTD("NOPE")` (строка `$96972`).

`GAME_KEYEVENT_BLOCK`:

- Изначально `0`; `INIT_ALWAYS` (150824, `0xA97E65`) сбрасывает его в `FALSE`.
- Устанавливается `TRUE`/`FALSE` вокруг диалогов ввода текста/имени: `DIA_GUMBERT_SQ127_FINISH_*`, `DIA_DOGGO_NAME_*`, `DIA_GRAVETAKER_*`.

**Как обработчики проверяют `KEY`.** Они сравнивают аргумент с `MEM_GETKEY("key...")` и/или `MEM_GETSECONDARYKEY("key...")` из секции `[KEYS]`:

- `keyTorch` — `TORCH_KEYEVENT`;
- `keyKillSummon`, `keyPassiveSummon`, `keyAttackSummon`, `keyAmbientVobs`, `keyAcrobatic` — соответствующие `*_KEYEVENT`;
- `keyLeft`, `keyRight`, `keyStrafeLeft`, `keyStrafeRight` — `CRAFTINGVIEW_TABSWITCHER` (переключение вкладок крафта).

`MEM_GETKEY` — скриптовая функция (#10937, `0x693E`): читает `MEM_GETGOTHOPT("KEYS", name)`, разбирает hex-строку через `MEMINT_KEYSTRINGTOKEY`; если строка пустая/короче 4 символов — `MEM_WARN` и возврат `0`.

**Отличия old 1.2.11.** В старом DAT:

- `GAME_KEYEVENT` вызывал только `TORCH_KEYEVENT` и `CRAFTINGVIEW_TABSWITCHER` (без `GAME_KEYEVENT_BLOCK` и без остальных 5 обработчиков);
- `GAME_KEYEVENT` вызывался через `GAME_KEYEVENT_`, а установку движкового хука делал `GAME_KEYEVENTINIT` (#94817, отсутствует в new DAT) через `HOOKENGINEF(OCGAME__HANDLEEVENT_DFLTCASE, 6, GAME_KEYEVENT_)` из `INIT_INPUT`;
- В новом DAT `GAME_KEYEVENTINIT`/`GAME_KEYEVENT_`/`INIT_INPUT` удалены; движок вызывает `GAME_KEYEVENT` напрямую из `OnInput` (секция 37).

**Точка порта.** `OpenGothicRuntime::tick` (`port/opengothic/src/og_runtime.cpp:2427-2531`) уже вычисляет `changed = cur ^ prevButtons` и разбирает кнопки. Нужно на **нажатие** (edge press, `changed & cur & bit`) вызывать `GAME_KEYEVENT(KEY)` один раз с ненулевым кодом, соответствующим `KEYS`/действию. На отпускание не вызывать (иначе `TORCH_KEYEVENT` переключит факел дважды: нажатие и отпускание). Не вызывать при `menuOpen`, загрузке и когда сессия неактивна; сбросить `prevButtons` при смене мира/загрузке/открытии меню, чтобы не было ложных front-ов.

**Важно про `KEY == 0`:** если `MEM_GETKEY` не нашёл настройку, он возвращает `0`. Если порт вызовет `GAME_KEYEVENT(0)`, `TORCH_KEYEVENT`/другие обработчики могут сравнять `KEY` с `0` и ложно сработать. Вызывать хук только при `KEY != 0`; если для действия нет валидной привязки — не вызывать (или использовать только явно заданную 3DS-привязку, отличную от 0).

**Отображение кнопок 3DS → код клавиши (подтверждено (PORT), требует решения по дизайну):**

- В `KeyCodec` (`third_party/OpenGothic/common/utils/keycodec.cpp:6-72`, `472-490`) коды имеют вид `0xSS00` (например, `T` = `0x1400`, `Left` = `0xCB00`, `Right` = `0xCD00`, `Up` = `0xC800`, `Down` = `0xD000`, `Tab` = `0x0F00`). Порт хранит пользовательские привязки в `KEYS`.
- Для действий, которые уже есть в `KeyCodec`, можно брать первый/основной код привязки действия из `KEYS` (или из `OpenGothicInput` action). Для дополнительных Archolos-клавиш (`keyTorch`, `keyKillSummon`, …) нужно либо читать `Gothic::settingsGetS("KEYS", name)` и использовать этот код как синтетический `KEY`, либо добавить отдельные 3DS-сочетания и сохранять их как совместимые key-коды. Главное — код, переданный в `GAME_KEYEVENT`, должен совпадать с тем, что вернёт `MEM_GETKEY`/`MEM_GETSECONDARYKEY` в скрипте; это не обязательно должно быть физическое нажатие клавиатуры.
- `MEM_GetGothOpt` в порту уже переопределён (`directmemory.cpp:1841-1843`) на `Gothic::inst().settingsGetS(sec,opt)`. Проверить, что в настройках порта/дефолтах есть нужные `KEYS`-имена; иначе `MEM_GETKEY` вернёт `0` после `MEM_WARN` (лог). Не подменять отсутствующий ключ нулём в `GAME_KEYEVENT`.

### 2.4. `C_CANOPENINVENTORY` — `INT()` (секция 28, строки 463–478)

**Подтверждено (PATCH).** `0x76228A`, оригинал — `je 0x7623EE` (6 байт). После `orgcode` вызывается `CallFunc("C_CANOPENINVENTORY")`; если результат `0` — переход `0x7623EE` (пропуск открытия инвентаря). Ненулевой результат оставляет оригинальное поведение.

**Подтверждено (DAT), байткод `0x72F11`:**

```
if (PLAYERFISTFIGHT == TRUE) return FALSE;
if (PLAYERLOCKINVENTORY == TRUE) return FALSE;
return TRUE;
```

То есть инвентарь нельзя открыть, если герой в режиме кулачного боя (`PLAYERFISTFIGHT`) или инвентарь заблокирован скриптом (`PLAYERLOCKINVENTORY`). `PLAYERFISTFIGHT` пишется в `ZS_UNCONSCIOUS_LOOP` и др.; `PLAYERLOCKINVENTORY` — в `SQ230_*`, `QM302_*`, `SQ420_*`, `RECRUIT01_FIGHT_EQUIPWPN`, `DIA_WINSTAN_*`, `STORYHELPER_*` и др.

**Точка порта.** `PortUi::Impl::preTick` (`port/opengothic/src/og_ui.cpp:1838-1840`): перед `panel.openPage(PAGE_INVENTORY)` проверять callback (через `gh->script()`/сессию). Если `0` — не открывать страницу (оставить `PAGE_PLAY`). При отсутствии символа — fallback `true` (старое поведение). Если в порту будет использоваться upstream `InventoryMenu::open(Npc&)` (`third_party/OpenGothic/common/ui/inventorymenu.cpp:113`), добавить аналогичную проверку и там (через переопределённый `playercontrol.cpp`/обёртку или отключение этого пути на 3DS, поскольку `PortUi` владеет нижним экраном).

### 2.5. `C_CANSHOWMANABAR` — `INT()` (секция 29, строки 479–494)

**Подтверждено (PATCH).** `0x6C33F4`: оригинал — `call 0x738C40` (`GetWeaponMode`), далее сравнение с `7`/переход `0x6C34AD`. Патч вызывает `C_CANSHOWMANABAR`; ненулевой результат → `0x6C3402` (показывать бар), нулевой → `0x6C34AD` (скрыть).

**Подтверждено (DAT), байткод `0x275B3`:**

```
if (HERO.IsInFightMode(FMODE_MAGIC)) return TRUE;
if (ALWAYSSHOWMANABAR) return TRUE;
return FALSE;
```

`FMODE_MAGIC = 7`; `SETALWAYSSHOWMANABAR(VALUE)` пишет глобал `ALWAYSSHOWMANABAR` (вызывается у книжных стендов MG103/FORCEMANABARCOMMAND).

**Точка порта.** `PortUi::Impl::drawTop` (`port/opengothic/src/og_ui.cpp:1917-1918`): текущее условие
`!items && hero->weaponState()==WeaponState::Mage && view.manaMax>0`.
Заменить условие показа на `!items && view.manaMax>0 && archolosCanShowManaBar()`; при отсутствии символа вернуть `hero->weaponState()==WeaponState::Mage` (прежний вид). При наличии символа callback сам учитывает `ALWAYSSHOWMANABAR` и `FMODE_MAGIC`, поэтому проверка `weaponState()==Mage` не должна дублироваться (иначе никогда не сработает `ALWAYSSHOWMANABAR` вне магического режима).

### 2.6. `C_CANPROGRESSTIME` — `INT()` (секция 30, строки 495–514)

**Подтверждено (PATCH).** `0x6C879A`: оригинал — `mov ecx,[ebp+0x114]; call 0x780D80`. Патч сохраняет `eax`, вызывает `C_CANPROGRESSTIME`, тестирует результат; если `0` — переход `0x6C87A5` (пропуск оригинала), если ненулевой — восстанавливает `eax` и выполняет `orgcode`.

**Подтверждено (DAT), байткод `0x27648`:**

```
return (ISINCAMERA == FALSE); // 1 если ISINCAMERA == 0, иначе 0
```

**Точка порта.** `GameSession::tick` (`gamesession.cpp:349-365`) — перед накоплением `wrldTime`/`wrld->scaleTime` (или перед той частью, которая соответствует игровому времени; не путать с анимационным dt). Если callback вернул `0` — не продвигать игровое время/`wrldTime`. Дополнительно нужно поддерживать `ISINCAMERA` в актуальном состоянии: в порту эта переменная, судя по коду, не обновляется, поэтому без синхронизации callback всегда будет возвращать `1`. Синхронизировать её из состояния камеры/катсцены (`World::isCutsceneLock()`, диалоговая камера/режим обзора) перед вызовом callback, либо в C++ дополнительно проверять `world()->isCutsceneLock()` при принятии решения о прогрессе времени. При отсутствии символа — `true`.

### 2.7. `C_CANFOCUSNPC` — `INT()` (секция 32, строки 546–648)

**Подтверждено (PATCH).** Пять точек внедрения в оригинальном движке:

| Адрес | Оригинал / смысл | Переход при `false` |
|---|---|---|
| `0x733E44` | `CollectFocusVob` (melee-ветка), после проверки «NPC мёртв» | `0x734069` |
| `0x733EB7` | `CollectFocusVob` (non-melee), оригинал `mov eax,[ebp+0x1B8]` | `0x733EBD` |
| `0x73466A` | `GetNearestValidVob`, оригинал `cmp [edi+0x1B8],ebp` | `0x7347CE` |
| `0x733837` | `ToggleFocusVob`/смена фокуса, оригинал `mov eax,[edi+0x1B8]` | `0x7339E5` |
| `0x733AB6` | «unlock when unwanted NPC is currently locked», оригинал `cmp [edi+0x1B8],ebx` | `0x733B1F` |

Во всех случаях `SELF` устанавливается в проверяемого NPC (регистр `ebp`/`edi`), затем вызывается `C_CANFOCUSNPC`; `true` — продолжить оригинальную логику, `false` — перейти на ветку отказа/пропуска.

**Подтверждено (DAT), байткод `0x25243`:**

```
if (!HERO.IsInFightMode(FMODE_NONE) && SELF.AIVAR[15]) return FALSE;
if (SELF.AIVAR[72] == 5) return FALSE;
if (SELF.AIVAR[72] in {6,7,8,9,10} && !HERO.IsInFightMode(FMODE_MAGIC)) return FALSE;
return TRUE;
```

Где `FMODE_NONE = 0`, `FMODE_MAGIC = 7`; `!HERO.IsInFightMode(FMODE_NONE)` означает, что герой не с пустыми руками (в каком-либо боевом режиме). `AIVAR[15]` массово выставляется NPC (около 1220 функций), иногда сбрасывается (например, doggo); `AIVAR[72]` принимает значения 2..10 в разных NPC-рутинах (3 — wisps/mannequins/doggo и т.д.; 5 встречается редко).

**Точка порта.** Нужно фильтровать NPC-кандидатов фокуса и снимать фокус, если callback стал `false`:

- `port/opengothic/3ds/world/worldobjects.cpp:1608` `WorldObjects::testObj` — для `T=Npc` и режима `TARGET_COLLECT_FOCUS` добавить проверку `C_CANFOCUSNPC`; это покрывает `findNpcNear` (`:1276`), `findObj` (`:1582`), `testFocusNpc` (`:1248`) и `World::findFocus` (`og_world.cpp:979`).
- `port/opengothic/src/og_world.cpp:970` `World::validateFocus` — если `ret.npc` больше не проходит `C_CANFOCUSNPC`, обнулить `ret.npc`.
- `port/opengothic/src/og_runtime.cpp:1018` `pickTarget`, `:1047` `switchTarget` — это ручные циклы по `npcById`, они не идут через `WorldObjects::testObj`; добавить ту же проверку в циклы.
- `port/opengothic/src/og_runtime.cpp:1096` `updateTargetLock` — при проверке `valid` для `lockedTarget` добавить `C_CANFOCUSNPC`; если `false`, снять lock (`lockedTarget = nullptr`).
- `port/opengothic/src/og_runtime.cpp:1075` `toggleTargetLock` fallback через `playerControl->focus()` уже получит отфильтрованный `Focus`, но проверить `canFocusNpc` и здесь для безопасности.
- Для вызова `SELF` = проверяемый NPC, `ScopeVar self(*vm.global_self(), npc->handlePtr())`; `HERO` уже установлен в сессии.

### 2.8. `C_SHOWFOCUSBAR` — `INT()` (секция 33, строки 649–669)

**Подтверждено (PATCH).** `0x6C3707`: оригинал — `mov edx,[esi+0x98]`. Устанавливает `SELF=edi` (NPC), вызывает `C_SHOWFOCUSBAR`; если результат `0` — переход `0x6C3756` (не показывать focus bar), иначе выполняется `orgcode`.

**Подтверждено (DAT), байткод `0x25306`:**

```
return !(SELF.AIVAR[72] > 1); // TRUE если AIVAR[72] <= 1, FALSE если > 1
```

**Точка порта.** `PortUi::Impl::drawTop` (`port/opengothic/src/og_ui.cpp:1897`): блок цели/фокуса `hudTarget` (`:1920-1937`) и, возможно, подсказка фокуса для NPC (`:1939-1968`). Для NPC вызывать callback с `SELF=npc`; если `false` — не рисовать полосу/имя цели и (для `hudFocus.npc`) не показывать focus-подсказку. Для item/interactive callback неприменим — оставить без изменений. При отсутствии символа — `true`. Не путать с `C_CANFOCUSNPC`: первый управляет отображением, второй — возможностью выбрать/удерживать NPC.

### 2.9. `C_FORCEUNTRANSFORM` — `INT()` (секция 34, строки 670–684)

**Подтверждено (PATCH).** `0x472117` (функция `oCAIHuman::CheckActiveSpells`, судя по соседним патчам 0x472141 и циклу по `0x2F..0x3A`/`0x3C`): патч вызывает `C_FORCEUNTRANSFORM`; если результат ненулевой — переход `0x472128` (сразу к циклу проверки активных transform-спеллов), иначе выполняется `orgcode` (`mov ecx,[0x8D1650]...`).

**Подтверждено (DAT), байткод `0x2784C`:**

```
if (SHOULDUNTRANSFORMFROMMONSTERBACKTOHERO != 0) {
    SHOULDUNTRANSFORMFROMMONSTERBACKTOHERO = FALSE;
    return TRUE;
}
return FALSE;
```

`FORCEUNTRANSFORMFROMMONSTERBACKTOHERO()` (#46295, `0x27873`) ставит флаг `TRUE`; вызывается из `SQ424_TURNTOHUMANBACK` (`0x57D0B3`). То есть это **одноразовый запрос**, который потребляется первым же вызовом callback.

**Точка порта.** В `Npc::tick` (`port/opengothic/3ds/world/objects/npc.cpp:3935-3962`, обработка `spellInfo`/`transformSpl`) для игрока (только `isPlayer()`), до обработки/завершения transform-состояния: если `transformSpl != nullptr` (или игрок в превращённой форме), вызвать `C_FORCEUNTRANSFORM()`; при `true` выполнить `transformBack()`. Вызывать не чаще одного раза за тик и не для каждого NPC. При отсутствии символа — `false`. Учитывать, что callback имеет побочный эффект (сбрасывает флаг), поэтому не вызывать его «для проверки» в UI/отрисовке.

### 2.10. `C_CANUNTRANSFORM` — `INT()` (секция 35, строки 685–702)

**Подтверждено (PATCH).** `0x47214D` (там же, где `CheckActiveSpells`): оригинал — `call 0x486E10` (`EndTimedEffect`/окончание эффекта). Патч сохраняет `ebp` (this), вызывает `C_CANUNTRANSFORM`; если `0` — переход `0x472152` (пропустить вызов и вернуть `1`), иначе восстанавливает `ecx=ebp` и выполняет `orgcode` (вызов оригинала).

**Подтверждено (DAT), байткод `0x2B77B`:**

```
if (BLOCKUNTRANSFORMFROMMONSTERBACKTOHERO != 0) return FALSE;
return TRUE;
```

Флаг `BLOCKUNTRANSFORMFROMMONSTERBACKTOHERO` ставится/сбрасывается в `SQ424_*`, `EVT_MG104_MEATBUG*`, `STORYHELPER_SIDESTORYLINE_CHAPTER4_37` и др. (в частности, `SQ424_TURNTOHUMANBACK` сбрасывает его в `FALSE`).

**Точка порта.** Автоматическое завершение превращения (таймер/`SpellInfo`/окончание активного спелла) в `Npc::tick`/`Npc::transformBack` (только игрок): перед автоматическим `transformBack()` проверять `C_CANUNTRANSFORM()`; при `false` не возвращать форму (оставить превращение). Ручное действие игрока `K_ENTER` в upstream `PlayerControl` (`third_party/OpenGothic/common/game/playercontrol.cpp:723-725`) в оригинале не проходило через этот хук `CheckActiveSpells`; не блокировать его этим callback без отдельного решения. При отсутствии символа — `true`.

### 2.11. `C_CANPARADEBLOCK` — `INT()` (секция 36, строки 703–753)

**Подтверждено (PATCH).** `CanParade callback`: `MemSet(0x6B165B, '90', 32)` (NOP-зачистка 32 байт), затем две вставки:

- `0x6B1693`: `SELF = [ebp+0x12C]` (this NPC), `OTHER = edi` (враг), вызвать `C_CANPARADEBLOCK`; если `0` → `0x6B15FE` (ветка отказа/пропуска парирования).
- `0x6B16BB`: `orgcode`; снова установить `SELF`/`OTHER` и вызвать `C_CANPARADEJUMP`; если `0` → `0x6B15FE`; если ненулевой → `jmp 0x6B16DF`.

**Подтверждено (DAT), байткод `0x2787F`:**

```
if (SELF.IsPlayer()) {
    if (BOXINGBELTEQUIPPED && SELF.IsInFightMode(FMODE_FIST)) return TRUE;
    if (MG102_PENTAGRAMTIME == 1) return FALSE;
}
if (OTHER.IsInFightMode(FMODE_FIST)
    && OTHER.GUILD > GIL_SEPERATOR_HUM
    && SELF.GUILD < GIL_SEPERATOR_HUM)
    return FALSE;
return TRUE;
```

`GIL_SEPERATOR_HUM = 16`; `FMODE_FIST = 1`; `MG102_PENTAGRAMTIME` — глобал. Обратить внимание: ветка `SELF.IsPlayer()` не возвращает `TRUE` безусловно при снятом боксёрском поясе/не в кулачном режиме — после неё выполняется общая проверка гильдий; если `SELF` не игрок, сразу идёт общая проверка.

**Точка порта.** Обернуть принятие решения о блоке/парировании:

- `Npc::blockFist()` (`port/opengothic/3ds/world/objects/npc.cpp:4506-4512`) и `Npc::blockSword()` (`:4548-4554`) — перед `setAnim`/`doAttack(Anim::AttackBlock, BS_PARADE)` вызывать callback с `SELF=*this`, `OTHER=currentTarget` (если null — пустая ссылка); при `false` возвращать `false`.
- Также проверить `Npc::implAttack` ветку `MV_BLOCK` (`npc.cpp:1811-1833`) — она уже вызывает `blockFist`/`blockSword`, поэтому обёртка покрывает AI.
- Для игрока `PlayerControl::tick` вызывает `pl.blockFist()`/`pl.blockSword()` (`third_party/OpenGothic/common/game/playercontrol.cpp:822-837`), поэтому обёртки в `Npc` покрывают и игрока без правки upstream `playercontrol.cpp`.
- При отсутствии символа — `true` (текущее поведение).

### 2.12. `C_CANPARADEJUMP` — `INT()` (секция 36, строки 703–753)

**Подтверждено (PATCH).** Вторая вставка в `CanParade callback` (`0x6B16BB`, см. выше): при `C_CANPARADEJUMP != 0` переход `0x6B16DF`, при `0` — `0x6B15FE`.

**Подтверждено (DAT), байткод `0x27907`:**

```
if (SELF.IsPlayer()) {
    if (BOXINGBELTEQUIPPED && SELF.IsInFightMode(FMODE_FIST)) return TRUE;
    if (MG102_PENTAGRAMTIME == 1) return FALSE;
    if (HARDCORE_IFRAMES == TRUE && HARDCORE != 0) return FALSE;
}
if (!SELF.IsInFightMode(FMODE_MELEE)) return FALSE;
return TRUE;
```

`FMODE_MELEE = 2`; `HARDCORE` в базовом DAT — const 0 (включение проверок сложности идёт через настройки/скрипты), `HARDCORE_IFRAMES` — mutable 0. В отличие от `C_CANPARADEBLOCK`, общая ветка требует у `SELF` именно `FMODE_MELEE` (а не просто «не Fist»).

**Точка порта.** В `Npc::implAttack` (`npc.cpp:1966-1973`) ветка `MV_JUMPBACK` / `jmp` (и, вероятно, `MV_WAIT`/`MV_TURN` с `jmp`) перед выполнением jump-back/уклонения; условие: `C_CANPARADEJUMP(SELF=*this, OTHER=currentTarget) != 0`. Связано с `C_CANPARADEBLOCK`: в оригинале обе проверки в одной функции парирования; на порту `blockSword/blockFist` и jump-back — разные места, поэтому проверку `C_CANPARADEJUMP` ставить именно в ветку jump-back, чтобы не блокировать обычный блок. При отсутствии символа — `true`.

### 2.13. `ARCHOLOSPATCHESAPPLIED` (секция 52, строки 880–893)

**Подтверждено (DAT).** Символ #939, `INT`, count 1, const, начальное значение `0`. В `new_GOTHIC.DAT` читается в `INIT_MOD` (индекс 71660, `0x2084DB`): если `ARCHOLOSPATCHESAPPLIED == 0`, вызывается `MEM_FATAL(ERROR_UNION)` (#14931, строка «Game has been launched without Union patches!...»). В old DAT (1.2.11) и в G1/G2 этих символов нет.

**Подтверждено (PATCH).** Секция 52 (`ZARCHOLOS.PATCH:880-893`) по адресу `0x6C12BC` перед оригинальным `call 0x75E4D0`: получает символ `ARCHOLOSPATCHESAPPLIED` через `zCParser::GetSymbol` и пишет `[eax+0x18] = 1` (поле `content` символа).

**Что делать порту.** До первого вызова `initPerceptions()` (он вызывает `INIT_PERCEPTIONS` → `INIT_MOD`) установить значение символа в `1`. `GameSession::GameSession` (`gamesession.cpp:70-81`) создаёт `GameScript`, затем сразу вызывает `initPerceptions()`; `GameSession` загрузки (`gamesession.cpp:150-175`) создаёт `GameScript` и вызывает `initPerceptions()` в ветке `game/perc`. Значит, запись должна происходить при инициализации `GameScript` (в конструкторе после загрузки VM/привязки externals, до возврата в `GameSession`) либо в `GameScript::initCommon` до `DirectMemory`/первого вызова скрипта. Если символ отсутствует (old/G1/G2) — ничего не делать. Символ const, поэтому в C++ нужен `const_cast<zenkit::DaedalusSymbol*>(sym)->set_int(1)` (проверить, что `set_int` не проверяет const-флаг; иначе писать через разрешённый VM-сеттер/прямую память по образцу `DirectMemory`).

Важно: установка маркера означает «порт принял на себя совместимость с Archolos-патчами», а не то, что все 53 патча (включая Windows-only) реально эмулируются. Не устанавливать маркер, если решено запускать новый DAT без поддержки Archolos-патчей — тогда `MEM_FATAL` должен сработать штатно.

---

## 3. Все 53 секции `ZARCHOLOS.PATCH`

Файл `ZARCHOLOS.PATCH` — 896 строк. Номера строк ниже — из этой копии (совпадают с `q_sections.py`). Категории:

- **P0 logic** — влияет на игровую логику/скрипты/3DS-геймплей; проверять/адаптировать.
- **UI** — меню/интерфейс/сохранения; на 3DS большей частью заменяется собственным UI, проверять только отображаемые данные/флоу.
- **PC-only** — привязано к Windows/DirectDraw/GDI/PC-потокам/шейдерам Без форсированного переноса не нужно.
- **Windows leaks/handles** — исправления утечек/хэндлов WinAPI; на 3DS неприменимо.
- **optional** — необязательно/смысл не установлен/низкий приоритет.

| № | Строки | Секция | Категория | Адреса/суть | Что проверить/адаптировать в порту |
|---:|---|---|---|---|---|
| 1 | 2–5 | `<unnamed>` (PrintScreen) | PC-only | `PrintScreen("Archolos Union patches will be applied now")` | Нет аналога; ничего не делать. |
| 2 | 6–21 | `KmLib` | PC-only | `LoadLibrary("System\KmLib.dll")`, `ImportSymbol` для `InitializeMenu`/`InitializeGamestart`/`InitializeAlways`, MessageBox при ошибке | DLL только Windows; 3DS-порт не грузит KmLib.dll. Проверить, что new DAT не вызывает `KM_*` externals, отсутствующих в порту (см. `ARCHOLOS2_EXTERNALS_KM_RU.md`). |
| 3 | 22–71 | `Initial options` | UI + PC-only | При первом запуске пишет в INI: субтитры, видео, громкости, `StepBackTurnToEnemy=1`, `OptimizeVB=0`, `SHW32.bShowMsgBox`, mouse overlay, `BorderlessWindow`, `InteractionCollision=0`, `FPS_Limit=61`, `HideTitle=1`, `playLogoVideos=0` | Проверить только реально используемые портом опции: субтитры/громкость/`StepBackTurnToEnemy`, возможно звук. Windows-флаги (`SHW32`, borderless, Debug/SteamOverlay, FPS Limit) не переносить. |
| 4 | 72–119 | `GD3D11 options` | PC-only | `WritePrivateProfileStringA` в `GD3D11\UserSettings.ini`: `RainEffects=0`, `AtmosphericScattering=0`; `GetCurrentDirectoryA`/`strcat` | Рендерер D3D11 отсутствует; на 3DS не применять. |
| 5 | 120–181 | `GD3D11 RainFogDensity` | PC-only | Вставка `0x4267D0`: `GetModuleHandleA("ddraw.dll")`, `GetProcAddress` `GDX_SetRainFogDensity`/`GDX_Module`, вызов с `0.00005` | Только PC-хук ddraw/GDX; не переносить. |
| 6 | 182–202 | `Set new progress bar` | UI | `0x43D2B9`: `zCView::SetPos(2048,7000)`, `SetSize(4096,500)` перед `orgcode` | Порт имеет собственный HUD/прогресс-бар (`PortUi`, `drawTop`); координаты zCView 3DS не применять. Проверить только наличие индикатора загрузки/прогресса, если он есть в `PortUi`. |
| 7 | 203–209 | `Separate menu for ingame` | UI | Подменяет строку `text_ingame_MENU_MAIN_address` на `MENU_GAME` | Собственное меню порта; проверить, разделены ли главное меню и меню в игре, если это используется в UI. |
| 8 | 210–213 | `NoUpperMenu` | UI | `HEX 0x42EBE3 = 90*5`: NOP вызова `0x46AC10` (верхнее меню) | В порту нет `zCMenu`; ничего не делать. |
| 9 | 214–240 | `NoStepBackTurnToEnemy` | P0 logic (опционально) | `0x427787`: читает INI `GAME:StepBackTurnToEnemy` в глобал; `0x69C233` в `oCAIHuman::DoAI`: если глобал `0` — пропустить `call 0x737CD0` (поворот/шаг назад к врагу), иначе `orgcode` | Если в AI порта есть шаг назад/поворот к врагу при бое, проверить настройку `Gothic::settingsGetI("GAME","StepBackTurnToEnemy")` и отключать ветку при `0`; при отсутствии настройки не менять поведение. |
| 10 | 241–244 | `StripB42B` | optional | `JMP(0x43437D, 0x4343F7)`: в цикле списка `0x43437D` заменён безусловный переход на выход `0x4343F7` | Точный смысл «B42B» по патчу не подтверждён; похоже на обход проверки/цикла списка в PC-коде. Не воспроизводить без доказанной необходимости. |
| 11 | 245–253 | `Force save directory` | PC-only | `0x4647B3`: `orgcode; mov eax, "TheChroniclesOfMyrtana_MotD"` — фиксированный каталог сохранений | В порту свой `saveSlot`/`saveDir` (`og_runtime.cpp:1310-1316`, 1368+); не хардкодить путь. |
| 12 | 254–257 | `Force no res thread` | PC-only | `HEX 0x558D39 = 90`: NOP `inc eax` (параметр числа потоков ресурсов) | Собственная загрузка/потоки 3DS; не переносить. |
| 13 | 258–268 | `Force no critical sections for VDFS` | PC-only | `0x44AF98`: `mov ecx,0; mov [0x8C34C8],ecx` — обнуление критической секции VDFS | VDFS/Windows-потоки отсутствуют; не переносить. |
| 14 | 269–272 | `Replace 16 BPP with 32 BPP` | PC-only | `HEX 0x42741D`: байт `0x10 → 0x20` в `push 0x10` (16→32 bpp) | 3DS-рендерер уже 32-битный/собственный; ничего не делать. |
| 15 | 273–277 | `EV_Dodge fix` | P0 logic | `HEX 0x6853EB = EB`, `0x685434 = EB`: `je` → `jmp` в двух ветках уклонения; по дизассемблеру рядом ветки `call 0x5117D0`/`0x511790` (левое/правое strafe-движение) | Проверить dodge/уклонение в бою порта (`AI_Dodge`, `Npc::implAttack`, `tryJump`/movealgo) на предмет лишнего strafe/дёрганья; при необходимости повторить семантику пропуска strafe-веток. |
| 16 | 278–286 | `Increase particles limit` | optional / PC-only | Запись `250000` в `0x5ACB85`, `0x5ACBA2`, `0x5ACBCF`, `0x5ADA72`, `0x5ADA89` | Лимиты частиц ПК-рендерера; на 3DS не увеличивать (память/производительность ограничены). |
| 17 | 287–303 | `Prevent monsters from attacking transformed player` | P0 logic | `0x68023D`: если `[esi+0x498]` (enemy) != 0 и `[enemy+0xB8]` (homeWorld) == 0 → `SetEnemy(this, 0)` (`0x734BC0`), затем `orgcode` | В порту превращение игрока — `Npc::transformSpl` (`npc.cpp:166`, 3955, 5173), а не отдельный `oCGame enemy`. Проверить, может ли монстр продолжать атаковать превращённого игрока/цель без валидного привязки к миру; в логике выбора/удержания врага (`Npc::implAttack`/`tick`) очищать цель, если цель — превращённый игрок и связь с миром потеряна. Нужен отдельный тест. |
| 18 | 304–317 | `Mover sound update fix` | P0 logic / audio | `0x611DC2`: перед `orgcode` вставляет `UpdateSound3D([edx+0x40], 0, [esi+0x1A4])` через `[0x99B03C]` (zsound) | Проверить обновление позиции 3D-звуков движущихся объектов (`Interactive`/mover) в `og_world.cpp`/`World::tick`. На 3DS 3D-звук фактически сводится к 2D/no-op (см. `ARCHOLOS2_EXTERNALS_KM_RU.md`), поэтому приоритет низкий, но позиция для `SND_PLAY3D`/`WorldSound` должна обновляться. |
| 19 | 318–332 | `Water footsteps fix` | P0 logic / audio | `0x57BA69`: `ecx->m_poCollisionObject(+0x11C) -> +0xD4 (m_poWaterPoly)`; если найден — `eax = waterPoly` перед `orgcode` (`mov edx,[eax+0x18]; mov eax,[edx+0x40]`) | Проверить выбор материала/звука шага в воде. В порту есть `WorldCollisionCache::waterSurface`, `Npc::isInWater`, `Animation::EvCount.groundSounds` (`npc.cpp:2548`); убедиться, что при шаге в воде используется водная поверхность/звук, а не материал дна. |
| 20 | 333–336 | `NoNutritionValueForPreviewBar` | UI (optional) | `HEX 0x6C321D = 90*10`: NOP чтения nutrition-значения для preview bar | В `PortUi` нет такого preview bar (проверить, если появится); иначе no-op. |
| 21 | 337–340 | `DisableWaynetCorrectHeight` | P0 logic / optional | `HEX 0x6C9458 = 90*5`: NOP `call 0x7AD7B0` (коррекция высоты waynet) | Проверить `port/opengothic/3ds/world/waymatrix.cpp` (`adjustWaypoints`, ground/height коррекции): если порт делает аналогичную коррекцию высот, для Archolos-миров её нужно отключить/согласовать, иначе NPC могут «проваливаться»/висеть. |
| 22 | 341–354 | `DirClearFindCloseFix` | Windows leaks/handles | `0x4487AE`: если `esi != -1`, вызвать `0x7D269B` (`FindClose`) перед `orgcode` | Windows file handles; не переносить. |
| 23 | 355–368 | `DirCopyFindCloseFix` | Windows leaks/handles | `0x448A15`: если `ebp != -1`, вызвать `FindClose` перед `orgcode` | Windows file handles; не переносить. |
| 24 | 369–399 | `oCInfoManagerUnarchiveInfoLeakFix` | Windows leaks/handles | `0x70329B`: обход `zCListSort`, для каждого `data` вызов `oCInfo::~oCInfo()` (`0x703420`) и `operator delete` (`0x565F60`) перед `orgcode` | Утечка PC-объектов; в порту `IInfo`/ZenKit управляются иначе; не переносить. |
| 25 | 400–435 | `FixSaveMenuItemLeak` | UI / Windows leaks/handles | `0x42FE5E`: после `orgcode` освобождает `zCMenuItem` по смещениям `+0xCD8/+0xCDC/+0xCE0/+0xCE4` (`PlayTime`, `DateTime`, `WorldName`, `GameTime`) вызовом `0x47D620` | Собственное меню/сохранения порта; не переносить. |
| 26 | 436–447 | `PerFrame callback` | P0 logic | `0x6C8A71`: `CallFunc("KM_PERFRAME")` перед `orgcode` | Реализовать в `GameSession::tick` с guard-ами; см. §2.1, §5. |
| 27 | 448–462 | `SetSaveWorldName` | P0 logic / UI | `0x42A544`: `orgcode`, затем `CallFunc("GETWORLDNAME")`, `PopString` | Использовать `GETWORLDNAME` для отображаемого имени мира в меню сохранения, не ломая `SaveGameHeader::world`; см. §2.2. |
| 28 | 463–478 | `CanOpenInventory` | P0 logic | `0x76228A`: `orgcode`, `CallFunc("C_CANOPENINVENTORY")`, `test edx`; 0 → `0x7623EE` | Гейт открытия инвентаря в `PortUi::preTick` (`og_ui.cpp:1838`); см. §2.4. |
| 29 | 479–494 | `CanShowManaBar` | P0 logic / UI | `0x6C33F4`: `CallFunc("C_CANSHOWMANABAR")`; 0 → `0x6C34AD`, иначе `0x6C3402` | Гейт мана-бара в `drawTop` (`og_ui.cpp:1917`); см. §2.5. |
| 30 | 495–514 | `CanProgressTime` | P0 logic | `0x6C879A`: `CallFunc("C_CANPROGRESSTIME")`; 0 → `0x6C87A5`, иначе `orgcode` | Гейт хода игрового времени в `GameSession::tick`; синхронизировать `ISINCAMERA`; см. §2.6. |
| 31 | 515–545 | `MagicFocusSwitchFix` | P0 logic | `0x733742`: если `GetWeaponMode()==7` (магия), получить `GetSpellBook`, `GetSelectedSpell`, `oCSpell::IsValidTarget(vob)`; если невалидно — `0x7339E5`; иначе `orgcode` | В порту при смене фокуса/цели в магическом режиме проверять, что выбранный спелл может целиться в кандидата (через `isTargetableBySpell`/`canNpcCollideWithSpell`/`C_CanNpcCollideWithSpell` и типы цели спелла). Встраивать в фильтрацию `World::findFocus`/`WorldObjects::testObj` и ручные `pickTarget`/`switchTarget` (`og_runtime.cpp`), чтобы не тащить `playerControl.cpp` в overlay. |
| 32 | 546–648 | `CanFocusNpc` | P0 logic | Пять вставок `0x733837`, `0x733AB6`, `0x733E44`, `0x733EB7`, `0x73466A`: `SetInstance SELF`, `CallFunc("C_CANFOCUSNPC")`; 0 → пропуск/снятие фокуса | Фильтр NPC в `WorldObjects::testObj`/`World::validateFocus`/`pickTarget`/`switchTarget`/`updateTargetLock`; см. §2.7. |
| 33 | 649–669 | `ShowFocusBar` | P0 logic / UI | `0x6C3707`: `SELF=edi`, `CallFunc("C_SHOWFOCUSBAR")`; 0 → `0x6C3756`, иначе `orgcode` | Гейт отображения focus/target HUD для NPC в `PortUi::drawTop`; см. §2.8. |
| 34 | 670–684 | `ForceUntransform callback` | P0 logic | `0x472117`: `CallFunc("C_FORCEUNTRANSFORM")`; ненулевой → `0x472128`, иначе `orgcode` | Вызов в `Npc::tick` для игрока с превращением; одноразовый флаг; см. §2.9. |
| 35 | 685–702 | `CanUntransform callback` | P0 logic | `0x47214D`: `CallFunc("C_CANUNTRANSFORM")`; 0 → `0x472152` (пропуск `EndTimedEffect`), иначе `orgcode` | Проверка перед автоматическим `transformBack`; см. §2.10. |
| 36 | 703–753 | `CanParade callback` | P0 logic | `MemSet(0x6B165B, 0x90, 32)`; `0x6B1693` `C_CANPARADEBLOCK` → 0: `0x6B15FE`; `0x6B16BB` `C_CANPARADEJUMP` → 0: `0x6B15FE`, иначе `0x6B16DF` | Обёртки `Npc::blockFist`/`blockSword` и ветка `MV_JUMPBACK` в `implAttack`; см. §2.11–2.12. |
| 37 | 754–770 | `OnInput callback` | P0 logic | `0x6FD434`: `GetIndex("GAME_KEYEVENT")`, `CallFunc(index, key=esi)`, затем `orgcode` | Вызов `GAME_KEYEVENT` на press-edge кнопок 3DS с валидным key-кодом; см. §2.3. |
| 38 | 771–774 | `CanDeadNpcBeRemovedNoDragonCheck` | P0 logic | `HEX 0x779279 = EB`: `je` → `jmp`, пропуск раннего `return 0` при проверке типа объекта (в дизассемблере — `call 0x730750`, сравнение с `0x2F`) | Проверить логику удаления мёртвых NPC/трупов в `WorldObjects`/`Npc`: не отбрасывать объект с типом 0x2F (по контексту — дракон/особый тип) до общей проверки. Сверить с портом `removeNpc`/`isDead`. |
| 39 | 775–783 | `Fix PlayAni no ani - don't set body state` | P0 logic | `0x757C35`: `orgcode; mov ecx,[esi+0x7C]; cmp ecx,-1; je 0x757C46` — при `anim == -1` пропустить установку body state | В `Npc::playAnimByName`/`setAnim`/`MdlVisual` при отсутствии анимации не выставлять/не менять body state; проверить `npc.cpp:1181-1215` и `mdlvisual.cpp`. |
| 40 | 784–788 | `Vardhal m_bDarkSky fix` | P0 visual (опционально) | `HEX 0x5E8F3F = 90*6`, `0x5E8F67 = 90*6`: NOP записи `0` в `[edi+0x568]`/`[edi+0x570]` после проверок строк `DRAGONISLAND`/`OLDWORLD` | Проверить тёмное небо Вардхала/архипелага в рендере порта; если порт сбрасывает sky-флаг по имени мира, не сбрасывать для Archolos. Низкий приоритет, если 3DS-рендер не использует этот флаг. |
| 41 | 789–809 | `Add new transformation spells support` | P0 logic | `0x486A39`, `0x43BE81`, `0x472141`, `0x486EE1`, `0x487328`: cmp immediate `0x3A → 0x3C` (58→60); новые константы DAT `SPL_TRFDRAGONSNAPPER=58`, `SPL_TRFMEATBUG=59`, `SPL_TRFVOLKERDOG=60`; логика `SPELL_LOGIC_TRFMEATBUG`/`SPELL_LOGIC_TRFDOGGO` (#75489) вызывается из `SPELL_PROCESSMANA`; `NPC_SETACTIVESPELLINFO` получает prototype ids (например, 84294/84746/84303) | Проверить поддержку всех трёх новых спеллов превращения в `Npc::tick`/`setActiveSpellInfo`/`transformBack` (`npc.cpp:3955-3961`, 4727, 5173), `GameScript::invokeMana`/`invokeSpell`; `initializeInstanceNpc(hnpc, spellInfo)` уже используется. |
| 42 | 810–829 | `MarkSavesNotCompatible` | UI / save compatibility | `0x438013`: `zSTRING::ToInt([edi+0x9C])` (версия сохранения) сравнить с `2`; результат (`1` если не 2) записать в `[edi+0xB0]` (`m_notCompatible`), `jmp 0x438422` | Проверить версионирование сохранений порта: старые/несовместимые сохранения не должны молча грузиться как Archolos 2.0. `SaveGameHeader`/`Serialize::Version` (`gamesession.cpp:194-209`) — отдельно от `SAVE_VERSION` скриптов; при необходимости добавить поле/проверку. |
| 43 | 830–837 | `DoNotHideSaveInfoWhenNotCompatible` | UI | `MemSet` 10 байт в `0x42EB91`, `0x42EFCF`, `0x42F04C`, `0x42F0BE`, `0x42F0DA` | PC-меню сохранений; порт-UI не скрывает — проверить только отображение несовместимых слотов, если такое есть. |
| 44 | 838–841 | `DoNotSetSaveNameToXXXWhenNotCompatible` | UI | `MemSet(0x42F698, 0x90, 10)` | PC-меню; не переносить. |
| 45 | 842–848 | `ChangeAppName` | PC-only / UI | `0x89D9AC = CreateMemString("The Chronicles of Myrtana: Archolos")+8` | Заголовок окна Windows; 3DS заголовка нет. |
| 46 | 849–859 | `ChangeAppIcon` | PC-only / UI | `0x5030E1`: `LoadIconA(KmLibModule, MAKEINTRESOURCEA(101))` | Windows-иконка; не переносить. |
| 47 | 860–863 | `DisableMenuShowOriginalVersion` | UI | `HEX 0x4DD4DB = EB`: `je` → `jmp`, скрыть отображение оригинальной версии в меню | В меню порта нет — проверить, не показывается ли версия; иначе no-op. |
| 48 | 864–867 | `NoMenuArgumentNotExitGameOnOpeningMenuIngame` | UI | `MemSet(0x4295EF, 0x90, 12)` | PC-меню; проверить, что открытие меню в игре в порту не завершает игру (обычно ведёт себя иначе); иначе no-op. |
| 49 | 868–871 | `DisableSplashScreenOnStartup` | UI / PC-only | `HEX 0x426660 = C3` (ret) | Собственный старт 3DS; не переносить. |
| 50 | 872–875 | `LowerPrecachingTime` | optional / PC-only | `HEX 0x6C873F = 7C 15 83 00`: меняет адрес операнда `fcomp [0x8399F8]` на `0x83157C` | Тайминг предзагрузки PC-рендера; на 3DS проверить только агрессивность/задержку предзагрузки, если есть аналогичный параметр. |
| 51 | 876–879 | `SaveSavedatASCII` | PC-only / save format | `HEX 0x6C5875 = 01`: `push 3` → `push 1` в настройке архива сохранения (`0x6C5874`, рядом `call 0x51AF20`) | Формат архива PC-сохранений; у порта свой `Serialize`; не переносить. |
| 52 | 880–893 | `<unnamed>` | P0 logic / compatibility | `0x6C12BC`: `GetSymbol("ARCHOLOSPATCHESAPPLIED")`, `[eax+0x18] = 1`, затем `orgcode` | Установить маркер в `1` per-session до `initPerceptions()`/`INIT_MOD`; см. §2.13. |
| 53 | 894–896 | `<unnamed>` | PC-only | `PrintScreen("Archolos patches have been applied")` | Диагностика; ничего не делать. |

---

## 4. Различия old/legacy и OpenGothic-порта

| Аспект | Old Archolos 1.2.11 (`old_GOTHIC.DAT`) | New Archolos 2.0 (`new_GOTHIC.DAT`) | Legacy `engine/` | OpenGothic port (`port/opengothic`) |
|---|---|---|---|---|
| `GETWORLDNAME` | Есть; вызывается старым `PATCHSAVEGAMEWORLD_HOOK`; fallback пустая строка | Есть; вызывается новым `SetSaveWorldName`; fallback `OWORLD.WORLDNAME` | Нет реализации хука | Нужно вызывать из UI/меню; `hdr.world` не подменять |
| `GAME_KEYEVENT` | Есть; вызывает только `TORCH_KEYEVENT` + `CRAFTINGVIEW_TABSWITCHER`; движковый хук ставил `GAME_KEYEVENTINIT`/`GAME_KEYEVENT_` через `INIT_INPUT` | Есть; 7 обработчиков, `GAME_KEYEVENT_BLOCK`; движок вызывает напрямую из `OnInput`; `GAME_KEYEVENTINIT`/`GAME_KEYEVENT_`/`INIT_INPUT` отсутствуют | Нет | Нужно вызывать на press-edge; не вызывать `GAME_KEYEVENTINIT` |
| `KM_PERFRAME`, `C_CAN*`, `C_SHOWFOCUSBAR`, `C_FORCE/CANUNTRANSFORM`, `C_CANPARADE*` | Отсутствуют (по новой проверке old DAT) | Есть все 12 | Нет | Feature-detect по символам; fallback для G1/G2/старых DAT |
| `ARCHOLOSPATCHESAPPLIED` | Отсутствует | Есть, const INT=0; проверяется `INIT_MOD` | Отсутствует | Записать 1 per-session, если поддерживается Archolos 2.0 |
| `NPC_ISINFIGHTMODE` | — | Используется всеми `C_CAN*`, `C_CANPARADEBLOCK/JUMP` | `engine/game.cpp:641-657` — по `npc->weapon` | `gamescript.cpp:2889-2914` — по `npc->weaponState()`; семантика совпадает (FMODE_NONE/FIST/MELEE/FAR/MAGIC) |
| `NPC_ISPLAYER`, `HLP_ISVALIDNPC` | — | — | `engine/game.cpp:264`, `:256`, `:1419` | `gamescript.cpp:332`, `:256`, `:2747`, `:3798`; `ScopeVar` — `gamescript.cpp:78-115` |
| Ikarus/LeGo/DirectMemory | — | В DAT есть `Ikarus_Version`, `LeGo_Version`, `MEM_*`, `_@`, `_^` | Нет | `GameScript::initCommon` создаёт `DirectMemory` (`gamescript.cpp:717`), `directmemory.cpp`; `isRequired` — `directmemory.cpp:336-344` |
| UI | Оригинальные zCView/zCMenu | Оригинальные zCView/zCMenu | Свой 3DS UI | `PortUi` (`og_ui.cpp`) владеет HUD/инвентарём/диалогами; upstream `InventoryMenu`/`DialogMenu` создаются, но не показываются |
| Время/пауза | `oCGame` поля | `KM_PERFRAME` читает `OCGAME.SINGLESTEP/SAVE_SCREEN/LOAD_SCREEN/PAUSE_SCREEN` | Нет | `DirectMemory::memGame` выделен, но поля не синхронизируются с `Gothic::isPause()`/load/menu |

---

## 5. План интеграции в порт

### 5.1. Per-session helper `ArcholosCompat`

Добавить в `port/opengothic/3ds/game/` новые файлы `archolos_compat.h/.cpp` (overlay), не меняя `third_party/OpenGothic`.

Ответственность:

- Владеть **per-session** кэшем `zenkit::DaedalusVm*` и указателей на `zenkit::DaedalusSymbol*` для 12 хуков + `ARCHOLOSPATCHESAPPLIED`, `GAME_KEYEVENT_BLOCK`, `ISINCAMERA` и, при необходимости, `ALWAYSSHOWMANABAR`.
- Не использовать статические/глобальные указатели на символы между сессиями: `GameSession`/`GameScript` пересоздаются при загрузке и смене мира; указатели действительны только в пределах текущего `DaedalusVm` (проверить время жизни в `DaedalusVm`/`ZenKit`). Достаточно `std::unordered_map<const GameScript*, std::unique_ptr<ArcholosCompat>>` с регистрацией в `GameScript::GameScript` и удалением в `~GameScript` (или эквивалент через `GameSession`/`PortEngine`), чтобы не менять upstream-заголовок `GameScript`. Если добавление поля в overlay-заголовок допустимо — можно хранить `std::unique_ptr<ArcholosCompat>` напрямую; главное — очистка при destruction/`clearGame`.
- API-обёртки (все `bool`/`int` возвращают fallback при отсутствии символа или ошибке):

```cpp
bool     kmPerFrame();                 // no-op / void
std::string getWorldName();            // fallback: world.name()
void     gameKeyEvent(int key);        // только key != 0, press-edge
bool     canOpenInventory();           // fallback true
bool     canShowManaBar();             // fallback: hero weaponState == Mage
bool     canProgressTime();            // fallback true
bool     canFocusNpc(Npc& npc);        // SELF=npc; fallback true
bool     showFocusBar(Npc& npc);       // SELF=npc; fallback true
bool     forceUntransform();           // one-shot; fallback false
bool     canUntransform();             // fallback true
bool     canParadeBlock(Npc& self, Npc* other);
bool     canParadeJump (Npc& self, Npc* other); // fallback true
```

- Кэш искать лениво при первом обращении или один раз в `bind(GameSession/GameScript&)`; проверять не только наличие имени, но и совместимый тип (`INT`/`FLOAT`/`STRING`/instance), чтобы не вызывать символ с неверной сигнатурой.
- Для `ARCHOLOSPATCHESAPPLIED`: отдельный `applyPatchesMarker(GameScript&)` до `initPerceptions` (см. §2.13), только при наличии символа. Не считать это доказательством переноса всех 53 секций.

### 5.2. Точки встраивания по файлам

| Компонент/хук | Файл и строки (текущие) | Действие |
|---|---|---|
| Создание/уничтожение VM, маркер | `port/opengothic/3ds/game/gamescript.cpp:216-246`, `:249-252`, `:1862-1885`, `:717` | Зарегистрировать `ArcholosCompat`; определить символы; записать `ARCHOLOSPATCHESAPPLIED=1` после загрузки VM/до `GameSession::initPerceptions()`; в `~GameScript` очистить кэш. |
| `initPerceptions`/`INIT_MOD` | `port/opengothic/3ds/game/gamesession.cpp:569-573`, вызовы `:80-81`, `:135-175` | Убедиться, что маркер уже установлен до вызова `initPerceptions()` в обоих конструкторах (новая игра/загрузка). |
| `KM_PERFRAME` | `gamesession.cpp:349-355`, `:389`; `DirectMemory` (`directmemory.cpp:359-364`, `614-641`) | В конце/середине `GameSession::tick` при активной игре, не на паузе/загрузке/в меню; синхронизировать `oCGame` флаги через новый метод `DirectMemory::syncGameState(...)`. |
| `GETWORLDNAME` | `port/opengothic/src/og_runtime.cpp` (отображение сохранений/`refreshWorldInfo`), `gamesession.cpp:194-209` | Использовать callback для display-name; `SaveGameHeader::world` оставить техническим именем. |
| `GAME_KEYEVENT` | `og_runtime.cpp:2427-2531` (`changed`, `cur`, `input.buttons`), `:2371-2375` | На press-edge кнопок игры вызывать callback с валидным `KEY`; не вызывать в меню/загрузке/на release; сбросить edge state при смене мира. |
| `C_CANOPENINVENTORY` | `port/opengothic/src/og_ui.cpp:1838-1840` (`preTick`) | Проверять перед `panel.openPage(PAGE_INVENTORY)`. |
| `C_CANSHOWMANABAR` | `og_ui.cpp:1917-1918` (`drawTop`) | Заменить условие мана-бара; fallback для отсутствующего символа. |
| `C_CANPROGRESSTIME` | `gamesession.cpp:349-365`; синхронизация `ISINCAMERA` | Не продвигать игровое время/`wrldTime` при `false`; обновлять `ISINCAMERA` из катсцены/камеры. |
| `C_CANFOCUSNPC` | `port/opengothic/3ds/world/worldobjects.cpp:1608` (`testObj`), `og_world.cpp:970-1030` (`validateFocus`, `findFocus`), `og_runtime.cpp:1018-1122` (`pickTarget/switchTarget/toggleTargetLock/updateTargetLock`) | Фильтрация NPC-кандидатов и снятие lock; `SELF=candidate`. |
| `C_SHOWFOCUSBAR` | `og_ui.cpp:1920-1968` (`drawTop`, `hudTarget`/`hudFocus`) | Скрывать полосу/имя цели и focus-подсказку NPC при `false`; не трогать item/interactive. |
| `MagicFocusSwitchFix` | `og_world.cpp:970-1030`, `worldobjects.cpp:1608`, `og_runtime.cpp:1018-1122` | Для мага проверять `IsValidTarget` выбранного спелла (типы цели/`canNpcCollideWithSpell`); не менять upstream `playercontrol.cpp`. |
| `C_FORCEUNTRANSFORM` / `C_CANUNTRANSFORM` | `port/opengothic/3ds/world/objects/npc.cpp:3935-3962`, `:5173-5182`, `:4727` | Для игрока: one-shot force → `transformBack()`; автоматическое завершение — только при `canUntransform()`. |
| `C_CANPARADEBLOCK` / `C_CANPARADEJUMP` | `npc.cpp:4506-4512` (`blockFist`), `:4548-4554` (`blockSword`), `:1966-1973` (jump-back) | `SELF=*this`, `OTHER=currentTarget`; ложный результат → не выполнять действие. |
| `ARCHOLOSPATCHESAPPLIED` | `gamescript.cpp` конструктор/`initCommon` | `const_cast<DaedalusSymbol*>(sym)->set_int(1)` до `initPerceptions`. |
| `ISINCAMERA`/`oCGame` флаги | `directmemory.h/.cpp` (`memGame`, `tick`/`setUiSize`) | Добавить методы синхронизации без правки upstream `mem32instances.h`; при отсутствии `dma` хуки не должны падать. |

### 5.3. Безопасность `SELF`/`OTHER` и отсутствующих функций

Использовать существующий RAII `ScopeVar` (`gamescript.cpp:78-115`) для каждого вызова, читающего `SELF`/`OTHER`:

```cpp
auto& vm = script.getVm();
ScopeVar self (*vm.global_self(),  npc ? npc->handlePtr() : emptyNpcRef);
ScopeVar other(*vm.global_other(), other ? other->handlePtr() : emptyNpcRef);
return vm.call_function<int>(fn);
```

- `emptyNpcRef` — пустой `std::shared_ptr<zenkit::INpc>` (не `nullptr` в `handlePtr()`); проверить, что `Npc::handlePtr()` не возвращает временный/умирающий указатель: `ScopeVar` хранит `prev` и восстанавливает его, но не должен удерживать удалённый объект дольше вызова.
- Не вызывать хуки изнутри выполняющейся скриптовой функции (вложенный `call_function` может испортить VM stack). Все перечисленные точки — верхнеуровневые: `GameSession::tick`, `OpenGothicRuntime::tick`, `PortUi::drawTop/preTick`, `World::findFocus`, `Npc::tick/block*` вне скриптового вызова — это соблюдается.
- Для функций без `SELF` (`KM_PERFRAME`, `GETWORLDNAME`, `C_CANOPENINVENTORY`, `C_CANSHOWMANABAR`, `C_CANPROGRESSTIME`, `C_FORCEUNTRANSFORM`, `C_CANUNTRANSFORM`, `GAME_KEYEVENT`) `SELF`/`OTHER` можно не менять (но не полагаться на их случайное значение).
- Feature detection: если символа нет (G1, G2, old Archolos без нужного символа) — возвращать указанный fallback; `ARCHOLOSPATCHESAPPLIED` не трогать. Если символ есть, но вызов бросил исключение/неверный тип — один раз залогировать и отключить этот символ на сессию, вернуть безопасный fallback; не падать.
- Не вызывать `GAME_KEYEVENT`/`C_FORCEUNTRANSFORM` дважды за один кадр/событие; для one-shot флага `C_FORCEUNTRANSFORM` вызывать только в одном месте (`Npc::tick` для игрока).

### 5.4. DirectMemory/`oCGame` и `MEM_GetGothOpt`

- `memGame` (`oCGame`) в `directmemory.cpp:614-641` уже выделен, поля `SINGLESTEP`, `LOAD_SCREEN`, `SAVE_SCREEN`, `PAUSE_SCREEN` присутствуют в `third_party/OpenGothic/common/game/compatibility/mem32instances.h:139+` (смещения совпадают с DAT: `SINGLESTEP=284`, `LOAD_SCREEN=128`, `SAVE_SCREEN=132`, `PAUSE_SCREEN=136`). Добавить `DirectMemory::syncGameState(bool pause, bool loading, bool saving, bool singleStep)` и вызывать из `OpenGothicRuntime::tick` до `g.tick`/`KM_PERFRAME`; при загрузке/сохранении/открытом меню — соответствующие `1`, иначе `0`. Если `dma == nullptr` — no-op.
- `MEM_GetGothOpt` уже читает `Gothic::inst().settingsGetS(sec,opt)` (`directmemory.cpp:1841-1843`). Убедиться, что `KEYS` содержит нужные Archolos-имена (`keyTorch`, `keyKillSummon`, `keyPassiveSummon`, `keyAttackSummon`, `keyAmbientVobs`, `keyAcrobatic`, `keyLeft`, `keyRight`, `keyStrafeLeft`, `keyStrafeRight`) или что порт корректно задаёт их дефолты. `MEM_SETGOTHOPT` сейчас только логирует `TODO` (`:1868-1870`); если скрипты меняют настройки через него, проверить, не требуется ли перенаправление в `settingsSetS` (отдельное решение; для данных хуков важнее чтение ключей).
- Синхронизировать `ISINCAMERA` (и при необходимости `GAME_KEYEVENT_BLOCK`/`ALWAYSSHOWMANABAR`) только если символ существует; для `GAME_KEYEVENT_BLOCK` не перезаписывать значение, которое выставляют диалоги ввода текста.

### 5.5. 3DS-ввод для `GAME_KEYEVENT`

Рекомендуемая схема:

1. В `OpenGothicRuntime::tick` до/после `preTick` вычислить `pressMask = changed & cur`.
2. Для каждого `OGButton_*` из `pressMask` получить `gothicKeyCode`: для стандартных действий — из `KEYS`/`KeyCodec` (первичная привязка действия); для Archolos-специфичных клавиш — из `Gothic::settingsGetS("KEYS", name)` по фиксированной таблице 3DS-сочетаний (минимум: `keyTorch`, `keyKillSummon`, `keyPassiveSummon`, `keyAttackSummon`, `keyAmbientVobs`, `keyAcrobatic`, `keyLeft/keyRight/keyStrafeLeft/keyStrafeRight` для вкладок крафта). Если код `0` или пустой — пропустить.
3. Вызвать `g.gameSession()->script().archolos().gameKeyEvent(code)` один раз на код; не дублировать для одного и того же физического нажатия (edge).
4. Не вызывать при `menuOpen`, `g.checkLoading()!=Idle`, отсутствии сессии или `g.isPause()` (проверить, нужно ли вызывать при открытом диалоге: `GAME_KEYEVENT_BLOCK` сам блокирует текстовый ввод; для UI-кнопок `uiCapture` можно не генерировать события, если они не являются игровыми клавишами). Сбросить `prevButtons` при загрузке/смене мира, чтобы не получить ложный press-edge.

### 5.6. Сохранения и `GETWORLDNAME`

- `GameSession::save` (`gamesession.cpp:194-209`) пишет `hdr.world = wrld->name()` — оставить это техническим именем для `loadSlot`/`LegacyScene::probe`/`openLegacyForWorld` (`og_runtime.cpp:1459-1500`).
- Для пользовательского отображения слота (заголовок сохранения в меню/`refreshWorldInfo`) использовать строку `GETWORLDNAME` (с fallback `wrld->name()`); не записывать локализованное имя в `hdr.world`.
- Секция 42 (`MarkSavesNotCompatible`) — отдельный слой совместимости: проверить, как порт различает save-версии/моды; не выдавать старые сохранения за Archolos 2.0 без явной проверки. Это не часть callback API, но важно для тестов сохранения/загрузки.

### 5.7. Производительность и частоты вызовов

- `KM_PERFRAME` — раз в `GameSession::tick`, а не в `GameScript::tick` чаще; не вызывать при паузе/меню/загрузке. Если `QUESTSEVENTSMANAGER`/`RANDOMEVENTSMANAGER` тяжёлые, профилировать на 3DS (`G3DS_OG_PROFILE` / `PortEngine::ogDiag`).
- `C_CANSHOWMANABAR`, `C_SHOWFOCUSBAR` — раз в кадр при отрисовке HUD; при необходимости кэшировать на кадр, но не кэшировать между кадрами (скрипт может менять `AIVAR`/режим).
- `C_CANFOCUSNPC` — в горячем поиске фокуса (потенциально десятки NPC на кадр); вызов скрипта на каждого кандидата может быть заметен на 3DS. Рассмотреть ранний C++-фильтр по тем же условиям или кэш на один проход фокуса с инвалидацией по тику/изменению состояния героя; при этом сохранить семантику скрипта (AIVAR[15]/AIVAR[72]). Не кэшировать навсегда.
- `GAME_KEYEVENT` — только по нажатиям, не на каждую кнопку каждый кадр.

---

## 6. Тесты

### 6.1. Host unit-тесты (без запуска игры)

Добавить в `tests/CMakeLists.txt` / отдельный `tests/test_archolos_callbacks.cpp` (или расширить `tests/test_script.cpp`) проверки на синтетическом `DaedalusVm`/fake-сессии или на реальном новом DAT, если он доступен в тестовом окружении:

1. **Feature detection/fallback**: фиктивный VM без символов — все обёртки возвращают fallback, `ARCHOLOSPATCHESAPPLIED` не создаётся/не пишется, `KM_PERFRAME` no-op, `C_CAN*` true, `C_FORCEUNTRANSFORM` false, `C_CANSHOWMANABAR` (fallback) = `Mage`, `GETWORLDNAME` = `world.name()`.
2. **Маркер патчей**: VM с `ARCHOLOSPATCHESAPPLIED` (const 0) + `initPerceptions`, вызывающий `INIT_MOD`-подобную проверку: до вызова маркера ветка `MEM_FATAL` достижима; после `applyPatchesMarker` символ читается как 1 через VM, `initPerceptions` проходит без fatal. Проверить, что на old/G1/G2-подобной VM без символа ничего не ломается.
3. **ScopeVar**: до вызова `C_CANFOCUSNPC`/`C_SHOWFOCUSBAR` установить `SELF` в другого NPC/`nullptr`; после вызова (включая исключение) `SELF`/`OTHER` восстановлены; `C_CANPARADEBLOCK` получает правильные `SELF`/`OTHER` (включая `OTHER=nullptr`).
4. **Семантика по таблицам значений** (на реальном new DAT, если доступен, или через модульные проверки скриптовых условий):
   - `C_CANOPENINVENTORY`: `PLAYERFISTFIGHT=1` → 0; `PLAYERLOCKINVENTORY=1` → 0; оба 0 → 1.
   - `C_CANSHOWMANABAR`: герой не в магии, `ALWAYSSHOWMANABAR=0` → 0; `ALWAYSSHOWMANABAR=1` → 1; режим магии → 1.
   - `C_CANPROGRESSTIME`: `ISINCAMERA=0` → 1; `1` → 0.
   - `C_CANFOCUSNPC`: матрица `HERO` режим (NoWeapon/Magic/Melee) × `AIVAR[15]` × `AIVAR[72]` (0/1/5/6/10) — проверить ожидания из байткода; отдельно `AIVAR[72]=5` всегда 0.
   - `C_SHOWFOCUSBAR`: `AIVAR[72]` 0/1 → 1; 2..10 → 0.
   - `C_FORCEUNTRANSFORM`: флаг 0 → 0 и флаг остаётся 0; флаг 1 → 1 и флаг сбрасывается в 0; повторный вызов → 0.
   - `C_CANUNTRANSFORM`: `BLOCK...=0` → 1; `=1` → 0.
   - `C_CANPARADEBLOCK`: игрок с `BOXINGBELTEQUIPPED=1` в `FMODE_FIST` → 1; игрок `MG102_PENTAGRAMTIME=1` → 0; общая проверка гильдий (`OTHER` fist, `OTHER.GUILD>16`, `SELF.GUILD<16`) → 0; иначе 1.
   - `C_CANPARADEJUMP`: игрок boxing/ pentagram/ hardcore-ветки; не-игрок и `SELF` не в `FMODE_MELEE` → 0; в `FMODE_MELEE` → 1.
   - `GAME_KEYEVENT`: `GAME_KEYEVENT_BLOCK=0` — каждый из 7 обработчиков получает KEY (можно проверить счётчиками/подменёнными обработчиками); `BLOCK=1` — обработчики не вызываются, `PRINTD("NOPE")`; `KEY=0` порт не передаёт (интеграционный тест).
5. **`GETWORLDNAME`**: проверить все префиксы (`CRH_`, `HAR_`, `CIT_`, `CMD_`, `VIL_`, `MIN_`, `WLF_`, `MON_`, `HAV_`, `VIN_`, `SWP_`), уровни 5/9/10/11/12 и fallback `OWORLD.WORLDNAME`; для old DAT/эмуляции — fallback `""`.
6. **Интеграция с `GameScript::tick`/Состоянием**: с фиктивным `GameSession`/`PortUi` проверить, что при `isPause` `KM_PERFRAME` не вызывается; `C_CANOPENINVENTORY=0` не открывает `PAGE_INVENTORY`; `C_CANSHOWMANABAR` управляет мана-баром; `C_CANFOCUSNPC=0` исключает NPC из `findNpcNear`/`pickTarget`/`switchTarget`; `updateTargetLock` снимает lock при `false`; `C_SHOWFOCUSBAR=0` скрывает HUD-цель.
7. **`DirectMemory::syncGameState`**: при `dma != nullptr` поля `memGame.PAUSE_SCREEN`/`LOAD_SCREEN`/`SAVE_SCREEN`/`SINGLESTEP` соответствуют переданному состоянию; при `dma == nullptr` вызов безопасен.
8. **Сохранение**: `GameSession::save` не меняет `hdr.world` при наличии `GETWORLDNAME`, а UI-подпись использует результат callback; загрузка сохранения с `GETWORLDNAME`-именем не ломает `legacyPossible`/`openLegacyForWorld`.

### 6.2. Ручные тесты на 3DS/эмуляторе

- Новая игра Archolos 2.0: нет `MEM_FATAL(ERROR_UNION)` в логе; `QUESTSEVENTSMANAGER`/`RANDOMEVENTSMANAGER` срабатывают раз в кадр, не срабатывают в меню/паузе/загрузке.
- Инвентарь: в кулачном бою/при `PLAYERLOCKINVENTORY` не открывается; после сброса — открывается.
- Мана-бар: у мага и при `ALWAYSSHOWMANABAR` виден; вне магии скрыт.
- Катсцена/камера: время не идёт при `ISINCAMERA`; после выхода — идёт.
- Фокус/цель: NPC с `AIVAR[72]=5` не фокусируется; NPC с `AIVAR[15]` не фокусируется с оружием; переключение цели и lock снимаются при изменении состояния; `C_SHOWFOCUSBAR` скрывает HUD для NPC с `AIVAR[72]>1`.
- Превращение (SQ424 / новые спеллы): после `FORCEUNTRANSFORMFROMMONSTERBACKTOHERO` игрок возвращается в героя; при `BLOCKUNTRANSFORMFROMMONSTERBACKTOHERO` автоматический возврат не происходит; ручной возврат не ломается.
- Бой: блок/парирование и jump-back у игрока/NPC с boxing belt/pentagram/hardcore-флагами; NPC-парирование не ломается при `OTHER=nullptr`.
- Ввод: нажатие кнопки с назначенной `KEYS`-привязкой вызывает ровно один `GAME_KEYEVENT`; в диалоге ввода имени/текста `GAME_KEYEVENT_BLOCK` блокирует обработчики; отпускание кнопки не вызывает хук; отсутствующий ключ не вызывает ложное срабатывание с `0`.
- Сохранение/загрузка: отображаемое имя мира соответствует зоне/уровню; загрузка сохранения и legacy-мира работает как раньше.
- Патчи 38/39/41: труп/объект типа 0x2F не удаляется преждевременно; `PlayAni` с `-1` не меняет body state; новые спеллы превращения (58/59/60) инициализируют NPC и возвращают форму.

---

## 7. Ограничения и открытые вопросы

1. **Смысл секции 10 `StripB42B`** не расшифрован по строке патча; изменение `JMP 0x43437D → 0x4343F7` находится в цикле списка `0x43437D..0x4343F7`. Не переносить без проверки.
2. **Точные имена оригинальных функций** для части адресов (например, `0x6C8A71`, `0x6C879A`, `0x6C3707`) в документе не утверждаются как RTTI/символы PE; используются адреса и наблюдаемые инструкции. Для `0x472117`/`0x47214D` контекст `oCAIHuman::CheckActiveSpells` подтверждается соседним патчем `0x472141` и циклом transform-спеллов, но это вывод по дизассемблеру.
3. **`ISINCAMERA`** в DAT — mutable INT с начальным 0; кто именно выставляет его в оригинальном движке, по имеющемуся анализу не локализовано. Для порта требуется явная синхронизация из состояния камеры/катсцены (см. §2.6/§5.4).
4. **3DS-привязки клавиш**: порт не имеет физической клавиатуры; итоговая таблица 3DS-кнопок/сочетаний для `keyTorch`, `keyKillSummon`, `keyPassiveSummon`, `keyAttackSummon`, `keyAmbientVobs`, `keyAcrobatic` — проектное решение, не выводимое из DAT. Обязательное условие — код, передаваемый в `GAME_KEYEVENT`, должен совпадать с `KEYS`-значением, которое читает скрипт, и быть ненулевым.
5. **`oCInfoManagerUnarchiveInfoLeakFix`/`FixSaveMenuItemLeak`/`Dir*FindCloseFix`** — явные Windows/PC-утечки; в порту нет соответствующих объектов, их перенос не требуется.
6. **`MEM_FATAL`**: в new DAT это скриптовая функция (#11188, `0x842C`), а не external; порт не обязан иметь `MEM_Fatal` внешним. При правильной установке `ARCHOLOSPATCHESAPPLIED=1` ветка `MEM_FATAL(ERROR_UNION)` в `INIT_MOD` не достигается; тест на отсутствие маркера должен проверять именно это.
7. **Порядок вызовов хуков** относительно `GameSession::tick`/`OpenGothicRuntime::tick` и `g.tick`: в оригинале `KM_PERFRAME` стоит в `0x6C8A71` (до оригинального вызова кадра), `OnInput` — в обработчике ввода. В порту допустимо вызывать `GAME_KEYEVENT` до `g.tick` (на press-edge), а `KM_PERFRAME` — в конце `GameSession::tick`; важно не вызывать их из скриптового стека и сохранять семантику «раз в кадр/на нажатие». Точный порядок относительно обновления мира проверить профилированием и тестами событий.

---

## 8. Быстрые ссылки на исходники

- `port/opengothic/3ds/game/gamescript.cpp` — `GameScript` ctor/dtor, `initCommon`/`initSettings`, `ScopeVar` (78–115), `DirectMemory` создание (717), `invokeMana`/`invokeSpell` (1500–1560), `npc_isinfightmode` (2889–2914), `npc_isplayer` (2747), `hlp_isvalidnpc` (3798), `createVm` (1862–1885), `resetVarPointers` (986).
- `port/opengothic/3ds/game/gamesession.cpp` — ctor (70–81), load ctor (135–175), `save` (194–209), `tick` (349–405), `initPerceptions` (569–573), `initScripts` (575–610).
- `port/opengothic/src/og_runtime.cpp` — `tick` (2371–2740), input (2427–2531), target lock/pick (1018–1122), `saveSlot`/`loadSlot` (1368–1515), `refreshWorldInfo` (район 1750/2300).
- `port/opengothic/src/og_ui.cpp` — `preTick` (1817–1847), `drawTop` (1897–1975), `setHudState` (2319), `wantsFocusAction`/`handleFocusAction` (2349–2370).
- `port/opengothic/src/og_world.cpp` — `validateFocus` (970), `findFocus` (979–1037), `testFocusNpc` (1039–1047), `searchPolicy` (1449).
- `port/opengothic/3ds/world/worldobjects.cpp` — `testFocusNpc` (1248), `findNpcNear` (1276), `findObj` (1582), `testObj` (1608).
- `port/opengothic/3ds/world/objects/npc.cpp` — `TransformBack` (166–205), `implAttack` (1753–2050), `implSetFightMode` (2130), `tick`/transform (3935–3962), `blockFist` (4506), `blockSword` (4548), `setActiveSpellInfo` (4727), `transformBack` (5173), `tryJump` (5071).
- `port/opengothic/3ds/game/compatibility/directmemory.cpp` / `.h` — `memGame` (614–641), `tick`/`setUiSize` (359–364), `setupInitFileFunctions`/`MEM_GetGothOpt`/`MEM_SetGothOpt` (1840–1871), `isRequired` (336–344); upstream `third_party/OpenGothic/common/game/compatibility/mem32instances.h:92-139` (`oGame`).
- `third_party/OpenGothic/common/game/playercontrol.cpp` — `onKeyPressed` (48–170), `tickFocus` (272), `moveFocus` (372), `findFocus` (505), `tick`/transform back (723–725), block (822–837), jump (903–913); `third_party/OpenGothic/common/ui/inventorymenu.cpp:113`.
- `engine/game.cpp:256,264,309,641-657` — legacy externals/`NPC_ISINFIGHTMODE` (для сравнения; хуки там отсутствуют).
- `tests/CMakeLists.txt`, `tests/test_script.cpp` — miejsce для host-тестов.

