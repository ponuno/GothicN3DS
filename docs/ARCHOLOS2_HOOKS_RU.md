# Archolos 2.0 / 3DS: реализация HookEngineI (Union/LeGo-хуки)

Дата: 22.12.2026. Репозиторий: `C:\gothic3ds`. Коммиты не делались,
`third_party/OpenGothic` не изменялся.

## Краткий итог

- `HookEngineI(address, oldInstr, function)` больше не является пустой
  заглушкой: вызовы сохраняются в per-session реестре `ArcholosCompat`
  (`og_archolos.h/.cpp`), а события порта вызывают соответствующие
  Daedalus-функции через `archolosInvokeEngineHook`.
- Добавлен универсальный диспетчер:
  - `SELF`/`OTHER`/`VICTIM`/`ITEM` через RAII `InstanceScope`;
  - синтетические регистры `EAX..EDI/EBP/ESP` с чтением результата обратно
    (для `REPLACEHOOK`/`CHECK`-хуков);
  - native-стек `[ESP+4]/[ESP+8]` через временный блок в `Mem32`
    (`DirectMemory::hookStackAlloc/Read/Free`);
  - временная привязка instance-символа для `_^`/`MEM_PTRTOINST`
    (`ScopedSymbolInstance`), включая предметы с общим prototype-символом;
  - защита от реентерабельности и исключений (хук отключается после ошибки).
- Класс `OCITEM` сопоставлен с `IItem` (все поля `C_ITEM`-уровня), поэтому
  хуки предметов читают `OCITEM.MAGIC/FLAGS/NAME/...` без исключений.
- В лог добавлены:
  - `archolos hooks: registered=... handled=... unimplemented=... invoked=... failed=...`
    (после `init_world`);
  - `archolos hook invoked: <имя>` при первом реальном вызове каждого хука.
- На текущей сборке: `registered=112`, `handled=112`, `unimplemented=0`
  (все 112 регистраций HookEngineI обработаны; было 112/0/112, в старом логе
  2.0 было 113 строк `not implemented call [HookEngineI]`).
- Host-тест `test_og_script` на реальном 2.0 DAT: **819 проверок, 0 ошибок**
  (добавлен тест регистрации/вызова хука и записи результата в `ECX`);
  старый 1.2.11 DAT: **423/0**.
- Host-смоук 2.0 Mainland (после всех изменений): exit 0, `npcs=2275 hero=yes`,
  `registered=112 handled=112 unimplemented=0 invoked=0 failed=0`,
  PNG nonblack=94087.

## Реализованные хуки (все 112 регистраций)

| Хук | Где вызывается в порте | Что делает |
|---|---|---|
| `_FF_HOOK` | `DirectMemory::tick` (существующий путь) | кадровые функции LeGo |
| `_AI_FUNCTION_EVENT` | `DirectMemory::eventPlayAni` (CALL-анимации) | `AI_Function` LeGo |
| `_LEGO_CHANGELEVELHOOKBEGIN` | `GameSession::implChangeWorld` до смены мира | флаг LeGo |
| `_LEGO_CHANGELEVELHOOKEND` | `GameSession::implChangeWorld` после загрузки | флаг/счётчик LeGo |
| `OCNPC__DODIE_HOOK` | `Npc::onNoHealth(death=true)` | смерть NPC (лут, флаги, квесты) |
| `OCNPC__DROPUNCONSCIOUS_HOOK` | `Npc::onNoHealth(death=false)` | потеря сознания |
| `ONDAMAGE_HOOK` | `Npc::takeDamage` | синтетический `OSDamageDescriptor` (144 Б) в `Mem32`, `PNPCATTACKER`, `NSPELLID`, `ARYDAMAGE`, `FDAMAGETOTAL`, `BDAMAGEDONTKILL`; результат читается обратно |
| `ONDAMAGESCRIPT_HOOK` | `Npc::takeDamage` после `changeHitpoints` | тот же `OSDamageDescriptor`, пост-эффекты урона (lifesteal/лечение/магические эффекты) |
| `ARROWCOLLISION_HOOK` | `Npc::takeDamage(other, bullet)` | port-native: стрелы не бьют группы `AIVAR[72]=5..10` и членов партии при выстреле игрока |
| `CREATEFALLDAMAGE_HOOK` | `Npc::takeFallDamage` | иммунитет/баффы к урону от падения |
| `EV_FINISHINGMOVE_HOOK` | `Npc::finishingMove` | добой/финишер |
| `OCNPC__CHANGEATTRIBUTE_HOOK` | `Npc::changeAttribute` (HP<0) | запрет смерти important-NPC (через `stackArgs`, меняет `val`) |
| `OCNPC__GETNEXTENEMY_REPLACEHOOK` | `Npc::updateNearestEnemy` (port-native fast path) | не выбирать врагов из своей группы `AIVAR[72]=5..10` и из одной партии `AIVAR[15]` |
| `BREAKLOCKPICKCHANCE_HOOK` | `PortUi::lockPick` | порог поломки отмычки 200/100/50 (кольцо/сетовый бонус вора), вероятность `(100-dex)*200/threshold` |
| `ITEMIMPORTANTFLAG_CHECKSELLINGITEMS` | `PortUi::tradeMove` | запрет продажи важных предметов (`ITEM_IMPORTANT`/`DISABLEGOBALREMOVEITEM`) |
| `_FIXEQUIPBESTWEAPONS` | `Inventory::autoEquipWeapons` | не автоэкипировать оружие для immortal/специального NPC/`AIVAR[30]` |
| `HANDLE_CANOPEN` | `Interactive::checkUseConditions` | автооткрытие замка при `GETPICKLOCKSTRLEN <= 0` и наличии `ITKE_LOCKPICK`/`ITKE_NUGGET` |
| `HANDLE_SETPROPERPICKLOCKSTRLEN` | `Interactive::checkUseConditions`, `PortUi::startContainer` | вычисление/применение сокращённой длины комбинации замка (`GETPICKLOCKSTRLEN`) |
| `OCITEM__INITBYSCRIPT_HOOK` | `GameScript::initializeInstanceItem` | `OCITEM.MAGIC`-функция после инициализации предмета |
| `OCITEM__GETDESCRIPTION_HOOK` | `Item::description` | кастомное описание предмета |
| `OCITEM__GETSTATEEFFECTFUNC_HOOK` | `Inventory::use` | эффект использования/отметка документа |
| `OCNPC__PUTININV_HOOK` | `Npc::addItem` (все перегрузки) | `MAGIC`-функция при попадании предмета в инвентарь NPC |
| `OCNPCINVENTORY__INSERT_HOOK` | `Npc::addItem` | `B_ONITEMTAKEN` для не-игрока (квестовые предметы) |
| `TRADECOUNTALLGOLD_ONTRADEBEGIN_HOOK` | `PortUi::dlgStartTrade` | подсчёт золота героя при начале торговли |
| `APPLYSOMESETTINGS_HOOK` | `GameScript::initSettings` | `APPLYGOTHIC1MODESETTINGS` при смене настроек |
| `APPLYSOMESETTINGSEND_HOOK` | `GameScript::initSettings` | пост-применение настроек 2.0 |
| `OCNPC__EVDROPVOB_HOOK` | `PortUi::dropItemAction` | запрет выброса `ITEM_IMPORTANT`/при `DISABLEGOBALREMOVEITEM` |
| `OCNPC__EV_TAKEVOB_HOOK` | `Npc::takeItem` | уведомление о подборе предмета игроком; `T_WATERTAKEITEM` в воде |
| `OCNPC__OPENDEADNPC_HOOK` | `PortUi::startCorpse` | вызов хука; `C_ISUNLOOTABLE` (`AIVAR[30]/[36]/[15]`) блокирует обыск; `isLootable` учитывает флаг `B_FUCKITEMFLAGS` |
| `DOSHOOTARROW_HOOK` | `Npc::shootBow` | port-native: `HUMANS_CBOWT*_NoReload.MDS` по уровню `HITCHANCE[4]` для арбалетов с `C_ITEM.RANGE > 1` |
| `_HOOK_OCNPC_EV_ATTACKFORWARD_HITCOMBO_NPC` | `Npc::doAttack` / `Pose::continueCombo` | port-native: комбо-цепочка уже ведётся по `defWindow`/`defHitEnd` анимаций |
| `ONZONEMUSICCHANGEDHOOK` | `WorldSound::tickSoundZone` | при смене зоны музыки в `EDX` кладётся `zString*` в `Mem32`, хук обновляет `CURRENTMUSICZONE` и запускает квестовые проверки зоны |
| `OCAIHUMAN__PC_DIVING_HOOK` | `PortUi::wantsFocusAction/handleFocusAction` | подбор предмета с фокуса под водой по Action (2.0) |
| `OCMENU_LOG__SETLOGTOPICS_HOOK` | `PortUi::trackPage` (вход в дневник) | `BESTIARY_SETTOPICS` / `BOUNTYLOG_SETTOPICS` |
| `OCMENU_LOG__SHOW_HOOK` | `PortUi::trackPage` (вход в дневник) | `BESTIARY_REFRESHUNLOCK` / `BOUNTYLOG_REFRESHUNLOCK` |
| `OCMENU_LOG__SCREENINIT` | `PortUi::trackPage` (вход в дневник) | `OCMENU_LOG_AFTER_SCREENINIT = TRUE` |
| `OCMENU_LOG__CLOSE_HOOK` | `PortUi::trackPage` (выход из дневника) | `BESTIARY_CLEARTMP` / `BOUNTYLOG_CLEARTMP` |
| `SPELL_PICKLOCK_FOCUS` | `og_world.cpp` `isValidSpellTargetForPlayer(Npc, Interactive)` | port-native: заклинание `SPL_PICKLOCK` (`TARGET_TYPE_MOB=128`) допускает фокус на запертых `Interactive` с `needToLockpick()` (есть `pickLockStr`, нет ключа у героя) |
| `SPELL_PICKLOCK_PRIO` | `og_world.cpp` `World::findFocus` + `worldobjects.cpp` `findInteractiveLocked` | port-native: при касте `SPL_PICKLOCK` запертый объект ищется в обход `Focus_Magic.MOB_PRIO=-1` и имеет приоритет над NPC/предметами; для скрипта каста `OCNPC.FOCUS_VOB` возвращает синтетический `OCMOBLOCKABLE`-блок (`BITFIELD`/`PICKLOCKSTR`), `HLP_IS_OCMOBLOCKABLE` перехвачен, а снятие бита `LOCKED` в `archolosSyncPicklockSpell` помечает объект взломанным |
| `ZCCSCAMERA__ONTRIGGER_HOOK` | `cscamera.cpp` `CsCamera::onTrigger` | port-native: `CURRENTTRIGGEREDCAMERAPTR`, `ISINCAMERA=1`, `ENABLELOADSAVEGAME(0)`; в финальных мирах снимает оружие/заклинание героя |
| `ZCCSCAMERA__ONUNTRIGGER_HOOK` | `cscamera.cpp` `CsCamera::onUntrigger` | port-native: сброс `CURRENTTRIGGEREDCAMERAPTR`/`ISINCAMERA`, возврат save/load (`SQ420_WATCHINGFIGHT` учитывается) |

## Port-native UI / инфраструктурные хуки (no-op с явной причиной)

Эти хуки регистрируются скриптами 2.0 на функциях оригинального движка
(Gothic 2), которые в порте заменены собственными `PortUi`/Legacy UI,
рендерером и системой сохранений. Их логика уже реализована в порте, поэтому
вызовы не дублируются и не тратят время кадра:

- **Инвентарь/меню (`CATINV_*`, 19 имён):** `CATINV_CLAMPCATEGORY`,
  `CATINV_CLOSE`, `CATINV_CONTAINERINSERT`, `CATINV_CONTAINERREMOVE`,
  `CATINV_DEADRESETCATEGORY`, `CATINV_DELAYMOBCAMERA`, `CATINV_DRAWCATEGORY`,
  `CATINV_HANDLEEVENTEBX`, `CATINV_HANDLEEVENTEDI`,
  `CATINV_HANDLEEVENTNPCINVENTORY`, `CATINV_LEFT`,
  `CATINV_MANIPULATECREATELIST`, `CATINV_NPCINVINSERT`,
  `CATINV_NPCINVREMOVE`, `CATINV_NPCINVREMOVEBYPTR`,
  `CATINV_NPCINVREMOVEITEM`, `CATINV_OPEN`, `CATINV_PREVENTCLOSEDEADINV`,
  `CATINV_RIGHT` — порт использует собственные страницы инвентаря/сундуков/
  торговли/взлома.
- **Экран статуса/диалоги/журнал:** `STATUSSCREENSHOW_HOOK`,
  `STATUSSCREENCLOSE_HOOK`, `PLAYERSTATUSCONDITION_HOOK`,
  `PLAYERSTATUSCONDITIONEND_HOOK`, `OCINFORMATIONMANAGER__UPDATE_HOOK`,
  `FIGARO/TICKTACTOE/HOUSECRAFT/VOLFZACKEWARRIOR_INFOMANAGER_UPDATE_HOOK` —
  собственные `PAGE_CHARACTER`/`PAGE_DIALOG`/`PAGE_DIARY`.
- **Оригинальные меню/рендер/ввод:** `CRAFTINGVIEW_RESET/UPDATE`,
  `ZCMENUITEMLIST__DRAWFRONT_HOOK`, `ZCMENUITEMTEXT__HANDLEEVENT_HOOK`,
  `ZCMENUITEM__UPDATEFX_REPLACEFUNC`, `ZCVIEWDIALOGCHOICE__HANDLEEVENT_HOOK`,
  `ZCVIEW__DIALOGMESSAGECXY_HOOK`, `MENUITEM_SHOW/HIDE_HOOK`,
  `OCITEMCONTAINER__DRAW_HOOK/DRAWITEMINFO_HOOK`,
  `OCITEM__RENDERITEM_HOOK`, `INVTRANSPARENCYHACK_HOOK`,
  `STATUSBAROVERLAY_KEEPONTOP/SETSHOW/UPDATE`,
  `_BAR_UPDATERESOLUTION`, `_BOSSUI_UPDATERESOLUTION`, `_SPRITE_DORENDER`,
  `_RENDER_HOOK`, `UPDATELOADINGTEXTURE`,
  `HANDLERESULTSTRING_GODMODE/MARVINMODE_REPLACEHOOK`,
  `CGAMEMANAGER__MENUENABLED_HOOK/REPLACECHECKINGGLOBALCUTSCENE`,
  `OCAIHUMAN__MOVING_REPLACECHECKINGGLOBALCUTSCENE`,
  `OCGAME__UPDATEPLAYERSTATUS_REPLACECHECKINGGLOBALCUTSCENE`,
  `OCNPCSTATES_CHANGEROUTINE_HOOK`, `_CC_HOOK` (консоль отсутствует).
- **Сохранение/телеметрия/упаковка/факелы/quiver:**
  `_BW_SAVEGAME`, `_BR_SETSELECTEDSLOT`,
  `PATCHSAVEGAMEVERSION_HOOK/NAME_HOOK` — собственная система сохранений;
  `TELEMETRY_ONTRADELEFT/RIGHTHOOK` — пустые заглушки 2.0;
  `OCNPCINVENTORY__UNPACKITEMSINCATEGORY_START/END_HOOK` — в порте нет
  движкового unpack-пути; `TORCHLOADFIX_CHECKTORCH` — собственный учёт факела;
  `_EVT_QUIVER_EQUIP/UNEQUIP` — косметические модели колчана (P2).

## Проверки в Azahar

### Прогон `hooks3` (13 handled, до `OCNPCINVENTORY__INSERT_HOOK`/`GETNEXT`/`CREATEFALL`/`APPLYSETTINGS`)

`azahar20\run_hooks3\g3og.log`:

```text
[111480] [og:I] archolos hooks: registered=112 handled=13 unimplemented=99 invoked=0 failed=0
[111831] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[136452] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[141361] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[142614] [og:I] archolos hook invoked: OCNPC__DODIE_HOOK
[144500] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[150136] run: frame 120 ... fps=8.54 ... avgTick=111.91 ... lin=3373568
```

`alloc: fail`/`bad_alloc` — 0; диалог Йорна прошёл 3 реплики;
`OCNPC__DODIE_HOOK` реально вызвался.

### Прогон `hooks4` (15 handled, + `OCNPCINVENTORY__INSERT_HOOK`, `GETNEXT` fast path)

`azahar20\run_hooks4\g3og.log`:

```text
[117385] [og:I] archolos hooks: registered=112 handled=15 unimplemented=97 invoked=0 failed=0
[117737] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[143076] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[147875] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[149197] [og:I] archolos hook invoked: OCNPC__DODIE_HOOK
[151118] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[156812] run: frame 120 ... fps=8.47 ... avgTick=112.93 ... lin=3435776
```

`alloc: fail`/`bad_alloc` — 0.

### Прогон `hooks5` (18 handled, + `CREATEFALLDAMAGE_HOOK`, `APPLYSOMESETTINGS*`)

`azahar20\run_hooks5\g3og.log`:

```text
[117385] [og:I] archolos hooks: registered=112 handled=18 unimplemented=94 invoked=0 failed=0
[117737] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[143090] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[147887] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[149170] [og:I] archolos hook invoked: OCNPC__DODIE_HOOK
[151089] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[156783] run: frame 120 ... fps=8.50 ... avgTick=112.58 ... lin=3426816
```

`alloc: fail`/`bad_alloc` — 0.

### Прогон `hooks6` (20 handled registrations, + `BREAKLOCKPICKCHANCE_HOOK`)

`azahar20\run_hooks6\g3og.log`:

```text
[117374] [og:I] archolos hooks: registered=112 handled=20 unimplemented=92 invoked=0 failed=0
[117725] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[143064] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[147862] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[149184] [og:I] archolos hook invoked: OCNPC__DODIE_HOOK
[151105] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[156799] run: frame 120 ... fps=8.47 ... avgTick=112.92 ... lin=3433984
```

`alloc: fail`/`bad_alloc` — 0; `OCNPC__DODIE_HOOK` реально вызван.
Сборка `gothic3ds.3dsx` 22.12 07:08 (6 056 700 Б).

### Прогон `hooks7` (22 handled registrations, + `ITEMIMPORTANTFLAG_CHECKSELLINGITEMS`, `_FIXEQUIPBESTWEAPONS`)

`azahar20\run_hooks7\g3og.log`:

```text
[117384] [og:I] archolos hooks: registered=112 handled=22 unimplemented=90 invoked=0 failed=0
[117736] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[142951] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[147873] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[149202] [og:I] archolos hook invoked: OCNPC__DODIE_HOOK
[151183] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[157000] run: frame 120 ... fps=8.26 ... avgTick=115.45 ... lin=3304704
```

`alloc: fail`/`bad_alloc` — 0; `OCNPC__DODIE_HOOK` реально вызван.
Сборка `gothic3ds.3dsx` 22.12 07:21 (6 057 812 Б,
SHA-256 `5288AB9EB73AE4D4354CC63A271F29E21AA74370A7B5EFEAE13110DE2485282A`).

### Прогон `hooks8` (23 handled registrations, + `ONDAMAGE_HOOK`)

`azahar20\run_hooks8\g3og.log`:

```text
[117379] [og:I] archolos hooks: registered=112 handled=23 unimplemented=89 invoked=0 failed=0
[117730] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[142946] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[147854] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[149183] [og:I] archolos hook invoked: OCNPC__DODIE_HOOK
[151174] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[156986] run: frame 120 ... fps=8.26 ... avgTick=115.40 ... lin=3297920
```

`alloc: fail`/`bad_alloc` — 0; `OCNPC__DODIE_HOOK` реально вызван.
Сборка `gothic3ds.3dsx` 22.12 07:35 (6 059 968 Б,
SHA-256 `00DA9D4DC83BDC084B06250219987F4D1FDE247886A2F4C82E9316EE8D5DA195`).
`ONDAMAGE_HOOK` в этом сценарии не вызывался (в кадре не было урона);
требуется отдельная проверка в бою.

### Прогон `hooks9` (24 handled registrations, + `ONDAMAGESCRIPT_HOOK`)

`azahar20\run_hooks9\g3og.log`:

```text
[117376] [og:I] archolos hooks: registered=112 handled=24 unimplemented=88 invoked=0 failed=0
[117727] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[142944] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[147865] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[149194] [og:I] archolos hook invoked: OCNPC__DODIE_HOOK
[151173] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[156990] run: frame 120 ... fps=8.26 ... avgTick=115.45 ... lin=3306880
```

`alloc: fail`/`bad_alloc` — 0; `OCNPC__DODIE_HOOK` реально вызван.
Сборка `gothic3ds.3dsx` 22.12 07:46 (6 060 336 Б,
SHA-256 `508D7D9600EAADDA66BD42CF3EF70C175034DE62CC88DE2440EC9A3CD5FB2472`).
`ONDAMAGE_HOOK`/`ONDAMAGESCRIPT_HOOK` в этом сценарии не вызывались
(в кадре не было урона); требуется отдельная проверка в бою.

### Прогон `hooks10` (26 handled registrations, + `HANDLE_CANOPEN`, `HANDLE_SETPROPERPICKLOCKSTRLEN`)

`azahar20\run_hooks10\g3og.log`:

```text
[117379] [og:I] archolos hooks: registered=112 handled=26 unimplemented=86 invoked=0 failed=0
[117730] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[142760] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[147561] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[148839] [og:I] archolos hook invoked: OCNPC__DODIE_HOOK
[150748] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[156516] run: frame 120 ... fps=8.42 ... avgTick=113.42 ... lin=3275648
```

`alloc: fail`/`bad_alloc` — 0; `OCNPC__DODIE_HOOK` реально вызван.
Сборка `gothic3ds.3dsx` 22.12 07:57 (6 063 376 Б,
SHA-256 `CAE5636477EA64BECA3FEACE4AFC6068D8BAD9AE5CCB77B21A6660A70BB804FE`).

### Прогон `hooks11` (27 handled registrations, + `ARROWCOLLISION_HOOK`)

`azahar20\run_hooks11\g3og.log`:

```text
[117379] [og:I] archolos hooks: registered=112 handled=27 unimplemented=85 invoked=0 failed=0
[117730] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[142760] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[147560] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[148838] [og:I] archolos hook invoked: OCNPC__DODIE_HOOK
[150748] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[156505] run: frame 120 ... fps=8.43 ... avgTick=113.35 ... lin=3277312
```

`alloc: fail`/`bad_alloc` — 0; `OCNPC__DODIE_HOOK` реально вызван.
Сборка `gothic3ds.3dsx` 22.12 08:09 (6 063 416 Б,
SHA-256 `DB7CA75DB2D3BF5587F7963A260515A97FAD1660963BE215480CDE054FA1A644`).
`gothic3ds.cia` пересобрана 22.12 08:18 (3 640 768 Б,
SHA-256 `5E9A35BD8D14C845C6D3532B561AB62A95FAC2CC5497B58291E8C5558F34758C`,
exheader L2/804/core2 проверен).

### Прогон `hooks12` (31 handled registrations, + `OCNPC__EVDROPVOB_HOOK`, `OCNPC__EV_TAKEVOB_HOOK`, `OCNPC__OPENDEADNPC_HOOK`, `DOSHOOTARROW_HOOK`)

`azahar20\run_hooks12\g3og.log`:

```text
[117367] [og:I] archolos hooks: registered=112 handled=31 unimplemented=81 invoked=0 failed=0
[117718] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[142748] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[147547] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[148825] [og:I] archolos hook invoked: OCNPC__DODIE_HOOK
[150735] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[156505] run: frame 120 ... fps=8.42 ... avgTick=113.42 ... lin=3271808
```

`alloc: fail`/`bad_alloc` — 0; `OCNPC__DODIE_HOOK` реально вызван.
Сборка `gothic3ds.3dsx` 22.12 08:46 (6 066 228 Б,
SHA-256 `05463BBCF46A103E1591C5F7B92C18BDC0291AD03B18C889D144849212DC6DC8`).
`gothic3ds.cia` пересобрана 22.12 08:54 (3 642 816 Б,
SHA-256 `E733C4AD60A5313C21CEA07AF1BE722FC13D1017B14D35D81A913C0001E881D1`,
exheader L2/804/core2 проверен).
Новые хуки `EVDROPVOB`/`EV_TAKEVOB`/`OPENDEADNPC`/`DOSHOOTARROW` в
диалоговой сцене не вызывались (нет выброса/подбора/трупа/выстрела);
нужна отдельная игровая проверка.

### Прогон `hooks13` (107 handled registrations, + combo/music/diving/UI/INFOMANAGER/CATINV/save)

`azahar20\run_hooks13\g3og.log`:

```text
[117101] [og:I] archolos hooks: registered=112 handled=107 unimplemented=5 invoked=0 failed=0
[117452] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[139479] [og:I] archolos hook invoked: ONZONEMUSICCHANGEDHOOK
[142724] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[147633] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[148987] [og:I] archolos hook invoked: OCNPC__DODIE_HOOK
[150953] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[156777] run: frame 120 ... fps=8.26 ... avgTick=115.60 ... lin=3313280
```

`ONZONEMUSICCHANGEDHOOK` реально вызван (первый запуск хука в Azahar),
ошибок/`EngineHook failed`/`alloc: fail` — 0.

### Прогон `hooks14` (108 handled registrations, + `ZCMENUITEM__UPDATEFX_REPLACEFUNC`)

`azahar20\run_hooks14\g3og.log`:

```text
[117103] [og:I] archolos hooks: registered=112 handled=108 unimplemented=4 invoked=0 failed=0
[117454] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[139482] [og:I] archolos hook invoked: ONZONEMUSICCHANGEDHOOK
[142728] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[147650] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[148979] [og:I] archolos hook invoked: OCNPC__DODIE_HOOK
[150958] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[156773] run: frame 120 ... fps=8.26 ... avgTick=115.50 ... lin=3299840
```

`alloc: fail`/`bad_alloc` — 0; `EngineHook ... failed` — 0.
Сборка `gothic3ds.3dsx` 22.12 09:19 (6 070 500 Б,
SHA-256 `39DC887B45CAC6D857AB57DA27127EAA53C560EC656E8D51D2BAD94570D61990`).
`gothic3ds.cia` пересобрана 22.12 09:27 (3 645 376 Б,
SHA-256 `96ECBF3BDD78D5058A3795EC9AEDFE8E6C6C30E0B327613AEA8B963FE8C75AD3`,
exheader L2/804/core2 проверен).

### Прогон `hooks15` (112 handled registrations, unimplemented=0, + SPELL_PICKLOCK, ZCCSCAMERA)

`azahar20\run_hooks15\g3og.log`:

```text
[117092] [og:I] archolos hooks: registered=112 handled=112 unimplemented=0 invoked=0 failed=0
[117443] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1
[139471] [og:I] archolos hook invoked: ONZONEMUSICCHANGEDHOOK
[142717] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_01 duration=1705
[147625] dialog: output npc=0 key=DIA_Jorn_Q101_Hello_15_02 duration=1200
[148955] [og:I] archolos hook invoked: OCNPC__DODIE_HOOK
[150947] dialog: output npc=1 key=DIA_Jorn_Q101_Hello_01_03 duration=4125
[156760] run: frame 120 ... fps=8.26 ... avgTick=115.40 ... lin=3291136
```

`alloc: fail`/`bad_alloc` — 0; `EngineHook ... failed` — 0.
Сборка `gothic3ds.3dsx` 22.12 09:35 (6 072 952 Б,
SHA-256 `B5D4A8316A8D99E68C6FFC0C6DB5E518F358E72D02A1710CF6E0C15763633704`).
`gothic3ds.cia` пересобрана 22.12 09:44 (3 646 912 Б,
SHA-256 `1069AFFBC2D998AB2E9684BA30DAEDB4A54006591748652526800E74334A4C51`,
exheader L2/804/core2 проверен).

## Все 112 регистраций обработаны

Нереализованных (`unimplemented`) регистраций HookEngineI больше нет.
Игровые сценарии в Azahar подтверждены отдельным временным сценарием
(ниже); остаётся проверка поведения и управления на реальной New 3DS.

## Игровые сценарии в Azahar (hooktest9, временный self-test)

Для проверки port-native обработчиков в реальном 2.0-мире использовался
временный сценарий (`sdmc:/3ds/gothic3ds/hooktest` + `hooktest_cast`),
который через игровые API выполнял шаги; после проверки весь временный код
удалён из production-сборки. Лог `azahar20\run_hooktest9\g3og.log`:

```text
[141732] [og:I] archolos hook invoked: ONDAMAGE_HOOK
[141734] [og:I] archolos hook invoked: OCNPC__CHANGEATTRIBUTE_HOOK
[141740] [og:I] archolos hook invoked: ONDAMAGESCRIPT_HOOK
[141740] hooktest: damage target=3 hp=42->37
[146229] hooktest: crossbow draw drew=1
[149670] hooktest: crossbow aim ws=5 mun=60829 ammo=10 aim=1
[152807] archolos hook: DOSHOOTARROW range=0 tier=0
[152874] hooktest: crossbow shoot ws=5 shot=1
[155678] archolos hook: EV_TAKEVOB pickup
[155678] hooktest: pickup item=60323 got=1
[159014] archolos hook: EVDROPVOB refused symbol=60323
[159014] archolos hook: EV_DROPVOB dropped symbol=60323 count=1
[159014] hooktest: drop before=1 refused=1 dropped=0
[161530] hooktest: kill victim=10024 monster=1 downNatural=0 down=1
[163871] hooktest: corpse victim=10024 down=1 dead=1
[163874] [og:I] archolos hook invoked: OCNPC__OPENDEADNPC_HOOK
[163874] archolos hook: OPENDEADNPC unlootable=0
[163874] hooktest: corpse opened page=4 chest=2
[170139] hooktest: picklock drawSpell=1 spell=103
[172592] archolos hook: SPELL_PICKLOCK_FOCUS accepted mob=Chest
[172592] archolos hook: SPELL_PICKLOCK_PRIO locked mob focus mob=Chest
[172592] hooktest: picklock ws=6 spell=103 okFocus=1 returnedMob=1 mob=Chest
[178409] archolos hook: ZCCSCAMERA trigger HOOKTEST_CAM
[178409] hooktest: camera trigger active=1 incam=1 ptr=813102992 saveBlocked=1 loadBlocked=1
[178417] archolos hook: ZCCSCAMERA untrigger HOOKTEST_CAM
[178417] hooktest: camera untrigger active=0 incam=0 ptr=0 saveBlocked=0 loadBlocked=0
[179736] archolos hook: PC_DIVING pickup
[179737] archolos hook: EV_TAKEVOB pickup
[179737] hooktest: diving wants=1 before=0 after=1
[180748] archolos hook: OCMENU_LOG open
[180793] archolos hook: OCMENU_LOG close
[180796] hooktest: diary transitions done
[181574] hooktest: cast begin=3 ws=6 spell=103 focusMob=1 locked=1 bs=0/0/98304 ok=0/1 cast0=0
[184510] [og:I] archolos hook: SPELL_PICKLOCK unlocked Chest
[185076] hooktest: cast t4 casting=1 cracked=1 mana=99
```

Что подтверждено: урон/бой (`ONDAMAGE`/`ONDAMAGESCRIPT`/
`CHANGEATTRIBUTE`, HP 42→37), арбалет (`DOSHOOTARROW`, реальный выстрел
`shot=1`), подбор (`EV_TAKEVOB`), выброс (отказ для `ITEM_IMPORTANT` и
успешный выброс), смерть/обыск трупа (`OCNPC__DODIE_HOOK`,
`OCNPC__OPENDEADNPC_HOOK`, `unlootable=0`, открытие контейнера), фокус
заклинания взлома (`SPELL_PICKLOCK_FOCUS`/`PRIO`, `returnedMob=1`), каст
`SPL_PICKLOCK` (инвестирование маны, `SPELL_PICKLOCK unlocked Chest`,
`cracked=1`), катсцена (`ZCCSCAMERA` trigger/untrigger,
`ISINCAMERA`/`CURRENTTRIGGEREDCAMERAPTR`/`DISABLESAVEMENU`/`DISABLEMENU`
1→0), подводный подбор (`PC_DIVING`, предмет получен) и дневник
(`OCMENU_LOG open/close`). На кадре 120: ~7.75 FPS, `alloc: fail`/
`bad_alloc`/`EngineHook ... failed` — 0.

Временный сценарий использовал отладочный форс позы/смерти для
детерминированного прохождения шагов (в production-сборке удалён).
Production-код заклинания взлома: `World::findFocus` +
`WorldObjects::findInteractiveLocked`, `OCNPC.FOCUS_VOB` →
синтетический `OCMOBLOCKABLE`-блок, перехват `HLP_IS_OCMOBLOCKABLE`,
`S_CAST` fallback анимации каста и `archolosSyncPicklockSpell`.

Финальные артефакты production-сборки (22.12.2026, после возврата
Legacy-меню и интро):
`gothic3ds.3dsx` 20:44, 6 112 676 Б, SHA-256
`8EA490ABBB2E72AB46F7AE9D289599EAE78FE5AD92992ABCBCEE04E59DD3745E`;
`gothic3ds.cia` 20:45, 3 668 416 Б, SHA-256
`A9AA0766A6F610D3E0AA525A22CB6051FB3B4F64F977A662F92CC4856ED6E053`,
exheader L2/804/core2 проверен. Legacy-меню (`MENU_MAIN` из `script/menu`,
`New Game/Load Game/Options/Intro/Credits/Quit Game`, `v2.0`) и ролик
`IntroKm.bik` из `video.pak` возвращены; отчёт —
[`ARCHOLOS2_LEGACY_MENU_INTRO_RU.md`](ARCHOLOS2_LEGACY_MENU_INTRO_RU.md).
В Azahar `run_startmenu` меню отрисовано (`items=9 script=1`), в
`run_introonly` — `video start: IntroKm.bik` и субтитры. Аудит неизвестных
внешних вызовов и нативные обработчики описаны в
[`ARCHOLOS2_UNKNOWN_EXTERNALS_RU.md`](ARCHOLOS2_UNKNOWN_EXTERNALS_RU.md):
в Azahar `run_exttest2` — 0 строк `unknown external`, 3 реплики Йорна,
`run: frame 120` — **8.67 FPS**, `alloc: fail`/`bad_alloc`/`EngineHook
failed` — 0. Host: `test_og_script` 2.0 — 819/0, 1.2.11 — 423/0,
`test_og_backend` — 2940/0; host-смоук Mainland 2.0 — exit 0, `npcs=2275`,
hooks 112/112, `nonblack=94087`; host-меню 2.0 — `nonblack=96000`,
`--start-menu-confirm` → `result=1 active=0`.
