# Archolos 2.0: gameplay/logic секции `ZARCHOLOS.PATCH` — план следующей волны

Дата: 2026-12-21. Рабочая копия: `C:\gothic3ds`.
Статус: только чтение исходников и артефактов; изменён только этот новый документ.

Документ дополняет [`ARCHOLOS2_CALLBACKS_RU.md`](ARCHOLOS2_CALLBACKS_RU.md),
[`ARCHOLOS2_EXTERNALS_KM_RU.md`](ARCHOLOS2_EXTERNALS_KM_RU.md),
[`ARCHOLOS2_KMLIB_PLUGINS_RU.md`](ARCHOLOS2_KMLIB_PLUGINS_RU.md) и
[`PLAN_archolos_2_0_RU.md`](PLAN_archolos_2_0_RU.md).

**Важно о границах волны.** 12 callback-хуков (`KM_PERFRAME`, `GETWORLDNAME`,
`GAME_KEYEVENT`, `C_CAN*`, `C_SHOWFOCUSBAR`, `C_FORCEUNTRANSFORM`,
`C_CANUNTRANSFORM`, `C_CANPARADEBLOCK`, `C_CANPARADEJUMP`) и запись
`ARCHOLOSPATCHESAPPLIED` уже реализуются параллельным субагентом в
`port/opengothic/src/og_archolos.{h,cpp}` и точках `gamescript/gamesession/
og_runtime/og_ui/og_world/worldobjects/npc/directmemory`. Здесь они **не
дублируются**; там, где новая логика должна взаимодействовать с ними, указано,
как встроиться рядом и в каком порядке.

Обозначения:

- **PATCH** — факт из `%TEMP%\ZARCHOLOS.PATCH` (номера строк — по этой копии).
- **DAT** — факт из байткода `new_GOTHIC.DAT` / `old_GOTHIC.DAT` (Daedalus v50).
- **PORT** — факт из текущего `port/opengothic/3ds`, `port/opengothic/src`,
  `third_party/OpenGothic/common` (эталон), `engine/` (старый движок).
- **PE** — факт из дизассемблера `Gothic2.exe` (виртуальные адреса PE;
  переносится семантика, не адреса).
- **Гипотеза** — требует проверки на данных/устройстве.

Актуальные номера строк в `npc.cpp`, `gamescript.cpp`, `directmemory.cpp`,
`og_runtime.cpp` могли сдвинуться из-за параллельной волны callback-хуков;
ориентируйтесь на имена функций/символов и указанные диапазоны с запасом.

---

## 0. Общая база: профиль контента и feature-detect

Несколько секций ниже должны включаться **только для Archolos 2.0** и не менять
G1/G2/1.2.11. Сейчас `ArcholosCompat` (`og_archolos.{h,cpp}`) умеет определять
наличие конкретных callback-символов и писать `ARCHOLOSPATCHESAPPLIED`, но
общего `ContentProfile` нет. Предлагается добавить его в `og_archolos` (или
отдельный `3ds/game/contentprofile.{h,cpp}`), привязанный к `GameScript`/VM,
без хранения указателей на символы между сессиями.

### 0.1. Достоверные признаки в DAT

| Признак | G1/G2 | Archolos 1.2.11 (`old`) | Archolos 2.0 (`new`) |
|---|---|---|---|
| `GAME_VERSION` | зависит от игры | `23` | `101` |
| `GAME_VERSION_NAME` | — | `"v1.2.11"` | `"v2.0"` |
| `ARCHOLOSPATCHESAPPLIED` | нет | нет | есть, const INT = 0 |
| `SAVE_VERSION` (скриптовый) | — | `1` | `2` |
| `SPL_TRFDRAGONSNAPPER` | — | `58` | `58` |
| `SPL_TRFMEATBUG` | — | `59` | `59` |
| `SPL_TRFVOLKERDOG` | — | нет (60 = `SPL_MASTEROFDISASTER`) | `60` |
| `SPELL_LOGIC_TRFDOGGO` | нет | нет | есть (`#75489`) |
| `DOBERMAN_MARVIN` / `MEATBUG_MARVIN` | — | `DOBERMAN_MARVIN` нет; индексы другие | `84294` / `84746` |
| `HARDCORE`, `INITIALISHARDCORE` | нет | нет | есть (`943`, `949`) |

`Gothic::version()` (`common/utils/versioninfo.h`, `common/gothic.cpp:868-884`)
даёт только `game` (1/2) и `patch` из `Gothic.ini [GAME] PATCHVERSION`; это
**не** версия мода. Профиль мода надо определять по VM/символам:

```cpp
enum class ContentProfile : uint8_t { Unknown=0, Gothic1=1, Gothic2=2, Archolos1=3, Archolos2=4 };

ContentProfile detectContentProfile(zenkit::DaedalusVm& vm, const VersionInfo& v) {
  const auto has = [&](const char* n){ return vm.find_symbol_by_name(n)!=nullptr; };
  auto intSym = [&](const char* n, int def)->int {
    auto* s = vm.find_symbol_by_name(n);
    if (s==nullptr || s->count()==0) return def;
    try { return s->get_int(); } catch (...) { return def; }
  };
  if (has("ARCHOLOSPATCHESAPPLIED") || has("SPL_TRFVOLKERDOG") || has("SPELL_LOGIC_TRFDOGGO"))
    return ContentProfile::Archolos2;
  if (has("GAME_VERSION") && (intSym("GAME_VERSION",0)==23 ||
      intSym("GAME_VERSION_NAME",0)==0 /* строку сравнивать отдельно */))
    return ContentProfile::Archolos1;
  if (v.game==1) return ContentProfile::Gothic1;
  return ContentProfile::Gothic2;
}
```

Практичнее проверить `GAME_VERSION_NAME` как строку (`get_string()=="v1.2.11"`), а
для 2.0 достаточно `ARCHOLOSPATCHESAPPLIED && SPL_TRFVOLKERDOG` плюс
`GAME_VERSION==101`. При противоречии (например, есть `ARCHOLOSPATCHESAPPLIED`,
но нет `SPL_TRFVOLKERDOG`) писать предупреждение и не включать 2.0-only
поведение без явного решения.

`Gothic::settingsGetI` (`third_party/OpenGothic/common/gothic.cpp:787-797`)
возвращает `0`, если ключа нет ни в `Gothic.ini`, ни в `Gothic.ini` игры, ни в
`defaults`. Для опции, у которой в оригинале default = 1
(`GAME:StepBackTurnToEnemy`), это ловушка: отсутствие ключа нельзя трактовать
как `0`. Используйте `Gothic::settingsGetS("GAME", name)`: если строка пустая —
default, иначе разбирайте `"0"`/`"1"` (см. §1).

---

## 1. NoStepBackTurnToEnemy (секция 9, `ZARCHOLOS.PATCH:214-240`)

### Оригинал

**PATCH.** Две вставки:

1. `0x427787` (`CGameManager::ApplySomeSettings`): `zCOption::ReadInt(SEC_GAME,
   "StepBackTurnToEnemy", 1)` → глобал `isStepBackTurnToEnemy`. Default = **1**,
   если ключ не задан.
2. `0x69C233` (`oCAIHuman::DoAI`): если `isStepBackTurnToEnemy == 0`, пропустить
   `mov ecx,[esi+0x12c]; call 0x737CD0`, иначе выполнить `orgcode`.

**PE.** `0x737CD0` — вспомогательная функция поворота NPC к врагу:
проверяет виртуальный `IsInFightMode`/состояние, берёт `enemy = [npc+0x498]`,
проверяет доступность/угол (`0x681680`), при необходимости вызывает
`0x61B720` (поворот/`SetRotation`/`TurnTo` -подобная функция с вычисленным
углом). В `DoAI` вызов стоит в ветке боевого поведения человека; выключение
опции убирает доворот к врагу в этой ветке (шаг назад без разворота к цели).
Точное имя `0x737CD0` по PE не подтверждается; семантика — «повернуться к
врагу» по коду и названию опции.

**INI `Initial options` (секция 3, строки 46, 23-62).** При первом запуске
оригинал также пишет `GAME:StepBackTurnToEnemy=1` в INI. Для 3DS-порта это
означает: дефолт поведения = 1, пользовательское значение `0` должно работать
как выключатель.

### Текущее состояние порта и старого `engine/`

- **PORT.** Строк `StepBackTurnToEnemy`/`stepBack` в `port/`, `engine/`,
  `third_party/OpenGothic/common` нет. Опция не читается.
- NPC: `Npc::implTurnToFai` (`npc.cpp:1581-1609`) — доворот к цели в бою;
  `implAttack` (`npc.cpp:1755-2082`) при `MV_JUMPBACK`/`AI_Dodge` запускает
  `setAnim(Anim::MoveBack)` и `implFaiWait` (`npc.cpp:1987-1990`,
  `3459-3466`). На следующих тиках ветка `tickNow<=blockedThrough`
  (`npc.cpp:2931-2934`) делает `implTurnToFai(*currentTarget,dt)` для
  не-игрока. Это и есть ближайший аналог «шаг назад + поворот к врагу».
  `implTurnToFai` также вызывается в других боевых ветках (атака, ожидание,
  sense) — их блокировать нельзя.
- Игрок: `PlayerControl::implMove`
  (`third_party/OpenGothic/common/game/playercontrol.cpp:854-880`) при
  `wantsToMoveBackward()` ставит `Anim::MoveBack`; `processAutoRotate`
  (`:1091-1106`) вызывается только для `actrl[ActGeneric] || MoveL || MoveR ||
  finishingMove` (`:949`), не для чистого `MoveBack`; при `ActGeneric`
  поворачивает к `pl.target()` с `turn_speed`. То есть в текущем порте чистое
  движение назад уже не разворачивает персонажа к цели; ветка с `ActGeneric`
  (и возможный будущий автоповорот) требует учёта опции.
- `engine/npc_ai.cpp`/`npc_fight.cpp` — отдельный legacy-AI; там тоже нет
  опции; менять его не требуется, пока OpenGothic-логика включается на 2.0.

### План правки

1. Добавить в `GameScript`/`ArcholosCompat` (или небольшой helper в
   `3ds/game`) чтение опции **с default=true**:

   ```cpp
   bool stepBackTurnToEnemyEnabled() {
     std::string_view v = Gothic::settingsGetS("GAME", "StepBackTurnToEnemy");
     if (v.empty()) return true;              // ключа нет -> оригинальный default 1
     return v != "0" && v != "false" && v != "FALSE";
   }
   ```

   Не использовать `settingsGetI` без default: отсутствие ключа даст `0`.
   Кэшировать нельзя навсегда, но можно на время кадра/до `onSettingsChanged`;
   вызов `settingsGetS` дешёвый, а опция читается не каждый кадр, а в точках
   решения.

2. В `Npc`: завести флаг/состояние «сейчас проигрывается шаг/прыжок назад»
   (`stepBackAnim`/`stepBackUntil`), выставляемый только при успешном
   `setAnim(Npc::Anim::MoveBack)` в `MV_JUMPBACK` (`npc.cpp:1987-1990`) и
   `AI_Dodge` (`npc.cpp:3459-3466`), и сбрасываемый по окончании анимации /
   `implFaiWait`. В ветке `npc.cpp:2931-2934` и в любом довороте, пока
   `stepBackAnim` активен, проверять `stepBackTurnToEnemyEnabled()`: при
   `false` не вызывать `implTurnToFai`. Обычные `implTurnToFai` при атаке,
   прицеливании, sense и т.д. оставить как есть.

3. Для игрока: если решено сохранить текущую семантику OpenGothic (чистый
   `MoveBack` не доворачивает), ограничиться тем, что при
   `stepBackTurnToEnemyEnabled()==false` не вызывать `processAutoRotate` для
   `ani==MoveBack` (в overlay-копии `playercontrol.cpp` или через новый
   helper/флаг `Npc::suppressTargetAutoTurn` вокруг вызова). Если же нужно
   включить доворот при `MoveBack` по умолчанию (как «оригинальный» вариант
   1), это отдельное изменение поведения OpenGothic: включать только при
   `profile==Archolos2` и с тестом; для G1/G2/1.2.11 не менять.

4. Никакого `Gothic()`-глобала с инициализацией из INI при старте не нужно:
   опция читается из настроек порта/игры. Если в будущем появится 3DS-меню
   опций, добавить пункт `GAME:StepBackTurnToEnemy` (0/1) и писать его в INI
   только по действию пользователя, не перетирая чужие настройки.

### Риски и совместимость

- **G1/G2/1.2.11:** ключа в INI нет → `stepBackTurnToEnemyEnabled()` = `true`
  → поведение не меняется.
- Не блокировать `implTurnToFai` глобально: иначе NPC перестанут поворачиваться
  к врагу в обычном бою/атаке.
- «Шаг назад» у игрока и NPC использует `MoveBack`; не путать с
  `MV_STRAFEL/R` (обычный боевой стрейф) и `PlayerControl` strafe — их не
  затрагивать.
- **Гипотеза:** точное место, где `oCAIHuman::DoAI` вызывает `0x737CD0`,
  соответствует довороту после `implFaiWait` в ветке `blockedThrough`; проверить
  на дуэли с NPC и на игроке при зажатой кнопке назад, в т.ч. при
  `ActGeneric`.

### Тесты

- Host/unit: парсер опции: отсутствие ключа → `true`; `"0"` → `false`;
  `"1"` → `true`.
- Host/логика: NPC в бою на `MV_JUMPBACK`/`AI_Dodge` с целью сбоку/сзади:
  default — после/во время шага разворачивается к цели; при `"0"` — не
  разворачивается, но атака/обычный `MV_TURN` по-прежнему работает.
- Player: шаг назад с целью — при `"0"` нет автоповорота; при `"1"`/отсутствии
  ключа поведение согласно выбранному варианту; обычный стрейф/бег и атака не
  меняются.
- 3DS/Azahar (ручной): дуэль с бандитом/волком, шаг назад, стрейф, блок,
  удар; проверить G1/G2/1.2.11 без ключа.

**Приоритет:** P1 (простая опция, но влияет на ощущение боя; default 1).

---

## 2. EV_Dodge fix (секция 15, `ZARCHOLOS.PATCH:273-277`)

### Оригинал

**PATCH.**

```
HEX 0x006853EB = 'EB'   // Disable left strafe
HEX 0x00685434 = 'EB'   // Disable right strafe
```

**PE.** Обе правки находятся в функции `0x685290` (обработчик события
доджа/уклонения NPC; вызывается из диспетчера событий `0x74BA..` по `call` из
`0x74BB01`/`0x74BBD3`; строка `"T_JUMPB"` лежит по `0x8B0A60`). Логика:

- `0x6853DC`: `call 0x5117D0` (проверка/запрос направления №1, левый
  strafe-вариант); если результат `!=0`, берётся ID анимации из
  `[npc?+0x1030]`, пишется в `[eventObj+0x78]` и вызывается `0x57B070`
  (запуск анимации с ID). Иначе (при `0`) переход на правую ветку.
- `0x685427`: `call 0x511790` (правый вариант); если `!=0`, берётся ID из
  `[..+0x1034]` и тем же `0x57B070` запускается анимация; иначе выход.
- Патч заменяет `je` на `jmp` в `0x6853EB` и `0x685434`, то есть **всегда
  пропускает обе strafe-ветки**. Остаётся путь с `T_JUMPB`, выбираемый
  проверкой `0x511740` (`0x6852E8-0x6852F1`).
- Смысл: при событии dodge (`EV_Dodge`) оригинал при определённых условиях
  подставлял левую/правую strafe-анимацию; в Archolos 2.0 это отключено, чтобы
  уклонение не превращалось в лишний стрейф/дёрганье.

**DAT.** Отдельной функции `EV_DODGE` в `new_GOTHIC.DAT`/`old_GOTHIC.DAT` нет
(поиск по именам: только `AI_DODGE` и `FAI_HUMAN_MAGE_DODGE`). Механика доджа
идёт через AI-очередь/боевые инструкции и анимации моделей (`T_JUMPB` /
`T_*PARADEJUMPB`), а не через скриптовую `EV_Dodge`.

### Текущее состояние порта

- `Npc::implAttack`: `MV_JUMPBACK` (`npc.cpp:1968-1992`) → сначала
  `archolosCanParadeJump` (callback другого субагента), затем
  `setAnim(Anim::MoveBack)`; никаких strafe-анимаций из `EV_Dodge` нет.
- `AI_Dodge` (`npc.cpp:3459-3466`) → `setAnimAngGet(Anim::MoveBack)`.
- `AnimationSolver::MoveBack` (`3ds/graphics/mesh/animationsolver.cpp:245-258`):
  для `WeaponState::Fist` — `T_%sPARADEJUMPB`, иначе `T_%sJUMPB` (или
  `S_SWIMB`/`S_*SNEAKBL` в воде/крадучись); strafe-анимаций `MoveL/MoveR` здесь
  нет.
- Обычный стрейф: NPC `MV_STRAFEL/MV_STRAFER` (`npc.cpp:1932-1958`) использует
  `Anim::MoveL/MoveR`; игрок `PlayerControl::implMove` — `MoveL/MoveR` для
  `wantsToStrafeLeft/Right` (`playercontrol.cpp:857-866`). Это **не** додж.
- `PlayerControl::tick`/`moveFocus` не вызывают `EV_Dodge`-логику; на 3DS
  `OpenGothicRuntime` обрабатывает кнопки/уклонение через обычные действия
  OpenGothic. Исходников с копированием `[+0x1030]/[+0x1034]` в порте нет.

### План правки

1. **Кодовых изменений в текущей архитектуре не требуется:** порт уже не
   выбирает strafe-анимации в `MV_JUMPBACK`/`AI_Dodge`. Зафиксировать это
   регрессионным тестом/комментарием, чтобы будущая реализация доджа не
   добавила `MoveL/MoveR` в `AI_Dodge`.
2. Если будет обнаружен лишний strafe при додже:
   - проверить `Npc::implAttack` ветки `MV_JUMPBACK`, `(act==MV_WAIT && jmp)`,
     `(act==MV_TURN && jmp)` (`npc.cpp:1968-1992`) и `AI_Dodge`
     (`npc.cpp:3459-3466`): там должен быть только `Anim::MoveBack`/jump-back,
     без изменения `runAngle/rotation` через strafe;
   - проверить `AnimationSolver::MoveBack`: не подменять на `MoveL/MoveR` для
     новых моделей Archolos 2.0; если у модели нет `T_%sJUMPB`, fallback
     должен оставаться `T_%sJUMPB`/idle, а не strafe (текущий fallback уже
     `T_%sJUMPB`);
   - не ломать `MV_STRAFEL/MV_STRAFER` NPC и `MoveL/MoveR` игрока: это
     штатный боковой шаг/боевой стрейф;
   - при необходимости (только если проявится на 2.0-анимациях) добавить
     `if (profile==Archolos2 && act==MV_JUMPBACK) prefer jump-back anim` —
     без глобального отключения strafe.

### Риски

- Не отключать `MoveBack` у игрока: это обычный шаг назад в бою; патч
  отключал именно левый/правый strafe-выбор в `EV_Dodge`, а не `MoveBack`.
- Не менять `MV_STRAFEL/R` и `PlayerControl` strafe.
- На 3DS `OpenGothicRuntime` управление доджем может отличаться от PC; проверить
  вручную, какая кнопка/комбинация вызывает уклонение.

### Тесты

- Host/лог: `AI_Dodge` и `MV_JUMPBACK` с врагом слева/справа/сзади: стартует
  `T_*JUMPB`/`T_*PARADEJUMPB` (или `BS_PARADE` у кулачного боя), не
  `T_*STRAFEL/R`.
- NPC AI `MV_STRAFEL/R` по-прежнему проигрывает `MoveL/MoveR`.
- Игрок: обычный стрейф L/R, шаг назад, блок; нет лишнего смещения при додже.
- 3DS/Azahar: бой с несколькими врагами, додж/прыжок назад; визуально и по
  траектории нет «лишнего strafe».

**Приоритет:** P2 — семантика уже соблюдена; нужна проверка/регрессия.

---

## 3. Prevent monsters from attacking transformed player (секция 17, `ZARCHOLOS.PATCH:287-303`)

### Оригинал

**PATCH / PE.** В начало функции по адресу `0x68023D` (`orgcode` — продолжение
существующей функции `oCNpc`-логики) вставлено:

```asm
mov edi, [esi+0x498]   ; enemy NPC*
xor ebx, ebx
cmp edi, ebx
jz  return
mov ecx, [edi+0xB8]    ; zCVob::homeWorld
cmp ecx, ebx
jnz return
mov ecx, esi           ; this
push 0
call 0x00734BC0        ; SetEnemy(this, 0)
return:
orgcode
```

Смысл: если у монстра/непися есть `enemy`, но объект-цель не принадлежит
миру (`homeWorld == nullptr`), сбросить врага (`SetEnemy(this, 0)`). В
оригинальном движке при превращении героя старый объект героя/цель может
оказаться вне мира; без этого монстры продолжают «бить» невалидную/скрытую
цель. Патч не трогает обычных врагов в мире (`homeWorld != 0`).

### Текущее состояние порта

- **PORT.** Превращение игрока — **in-place**: `Npc::commitSpell`
  (`npc.cpp:4006-4013`) создаёт `TransformBack`, сохраняет старого `hnpc` в
  `transformSpl`, затем `initializeInstanceNpc(hnpc, spellInfo)` заменяет
  текущие данные того же `Npc`. `aiPolicy`/`isPlayer()` остаются Player
  (`npc.h:121`, `isPlayer()` = `aiPolicy==Player`); `transformSpl != nullptr`
  — признак активной формы; `transformBack()` (`npc.cpp:5225-5235`)
  восстанавливает старые данные и освобождает `transformSpl`.
- Поэтому «объекта вне мира» в порте нет: у монстра `currentTarget` указывает
  на тот же живой `Npc` игрока; после превращения он не сбрасывается.
- Монстры удерживают/выбирают цель:
  - `Npc::implAttack` (`npc.cpp:1755+`): ранний выход при `currentTarget==nullptr`;
    атака/поворот к `*currentTarget`.
  - `Npc::updateNearestEnemy` (`npc.cpp:2378-2405`): перебор `isEnemy(n)` и
    `canSenseNpc`; кэш `nearestEnemy`.
  - `Npc::perceptionProcess` (`npc.cpp:4898+`) и скриптовые перцепции
    `PERC_ASSESSPLAYER`/`PERC_ASSESSENEMY`; `GameScript::npc_settarget`
    (`gamescript.cpp:2989-2994`) может ставить цель из скрипта.
  - `Npc::isEnemy` (`npc.cpp:4859-4861`) = `personAttitude(...)==ATT_HOSTILE`;
    после превращения гильдия героя меняется на гильдию прототипа
    (`MEATBUG_MARVIN`, `DOBERMAN_MARVIN` и т.д.), но старый `currentTarget` и
    `nearestEnemy` могут остаться.
- `Npc::transformBack()` не оповещает монстров; `Npc::tick` для игрока
  обрабатывает только `C_FORCEUNTRANSFORM`/`C_CANUNTRANSFORM` (другой
  субагент).

### План правки

1. Добавить `Npc::isTransformed() const { return transformSpl != nullptr; }`
   (и при необходимости `bool isTransformedPlayer() const { return isPlayer()
   && transformSpl != nullptr; }`).
2. Включить поведение только для Archolos 2.0 (`ContentProfile::Archolos2`),
   чтобы не менять классические G1/G2/1.2.11 (в 1.2.11 превращения тоже есть,
   но патч 2.0 меняет именно эту механику; если решено применять для всех
   трансформаций OpenGothic — оформить отдельным флагом и проверить
   G1/G2/1.2.11):
   - **`Npc::implAttack`**, сразу после `if(currentTarget==nullptr || ...)`
     (до `currentTarget->isDown()`):
     ```cpp
     if(isArcholos2 && !isPlayer() && currentTarget &&
        currentTarget->isTransformedPlayer()) {
       fghAlgo.onClearTarget();
       setTarget(nullptr);          // также очищает go2 для не-игрока
       nearestEnemy = nullptr;
       return false;
     }
     ```
   - **`Npc::updateNearestEnemy`**: в лямбде пропускать
     `n.isTransformedPlayer()` (и сбрасывать `nearestEnemy`, если он стал
     transformed, чтобы не возвращать его из кэша).
   - **`Npc::tick`** ветка `tickNow<=blockedThrough` (`npc.cpp:2931-2934`):
     если цель — transformed player, сбросить цель/не поворачиваться к ней
     (вместо `implTurnToFai`).
   - **Точка превращения:** в `Npc::commitSpell` после успешного
     `initializeInstanceNpc` (строка `4006+`) можно пройти по ближайшим NPC
     (`owner.detectNpcNear`/`wobj`) и у тех, у кого `target()==this`,
     выполнить `setTarget(nullptr)`, `clearNearestEnemy()`,
     `fghAlgo.onClearTarget()`; это убирает лаг в 1 тик. Если такой обход
     дорог/небезопасен в момент скрипта — оставить только `implAttack`/
     `updateNearestEnemy` (они сработают на следующем тике).
   - **`transformBack()`**: не нужно принудительно возвращать монстрам старую
     цель; они переоценят перцепцию сами. Не менять `isEnemy` глобально:
     превращённый игрок может быть враждебен/нейтрален по гильдии, а фильтр
     должен действовать только на удержание/выбор цели монстрами.
3. Не трогать `currentVictim`/`currentOther` без необходимости; основной
   контракт — `currentTarget`/`nearestEnemy` и боевые AI-состояния
   (`fghAlgo.onClearTarget`).
4. Убедиться, что при `transformBack()` игрок снова может быть выбран целью
   (никаких постоянных флагов не ставится; проверка идёт по живому
   `transformSpl`).

### Риски

- **Обычные бои:** проверка только на `target->isTransformedPlayer()` и только
  у не-игрока; нетронутые бои с обычным героем не меняются.
- **Трансформация:** игрок по-прежнему может атаковать монстров (если форма
  это позволяет); монстры не бьют превращённого героя — ожидаемое поведение
  2.0; проверить квесты, где превращение используется, и что после
  `transformBack` монстры снова реагируют.
- Скрипт может повторно вызывать `NPC_SetTarget` каждый тик — тогда
  `implAttack` будет сбрасывать, но цель может дёргаться; при необходимости
  добавить фильтр и в `GameScript::npc_settarget` для 2.0 (не давать ставить
  transformed player целью монстру) — решить после теста.
- `owner.detectNpcNear` при превращении может быть небезопасен внутри
  исполнения скрипта (`SPELL_PROCESSMANA` → `NPC_SETACTIVESPELLINFO` →
  `commitSpell` вызывается из `Npc::tick`, не из VM? `commitSpell` вызывается
  в `tickCast` из `tick`, но `invokeMana` уже вернулся; всё же избегать
  вложенных вызовов VM; `detectNpcNear` только перебирает NPC).

### Тесты

- Host/сценарий: монстр с `currentTarget = hero`; вызвать превращение героя
  (или выставить `transformSpl` в тестовом доступе) → на следующем тике
  `implAttack`/`updateNearestEnemy` очищают цель; `nearestEnemy` не
  возвращает героя; после `transformBack()` герой снова может быть выбран
  целью, обычный бой работает.
- Проверить `AI_Attack`/`ZS_MM_Attack`: после очистки цели состояние
  возвращается в routine/атаку другой цели, нет зависания в `ZS_MM_Attack`.
- Проверить перцепции/скрипты: `PERC_ASSESSENEMY` не делает превращённого
  героя новой целью; `NPC_SetTarget` не приводит к удару.
- 3DS/Azahar (ручной): квест с превращением (мясной жук/собака/дракон-снаппер)
  рядом с монстрами — монстры не атакуют; после возврата в героя — атакуют
  снова; обычный бой без превращения не изменился; G1/G2/1.2.11 не затронуты.

**Приоритет:** P1 (для квестов превращения 2.0; гейт по профилю 2.0).

---

## 4. Mover sound update fix (секция 18) и Water footsteps fix (секция 19)

### 4.1. Mover sound update fix (`ZARCHOLOS.PATCH:304-317`)

#### Оригинал

**PATCH / PE.** Вставка в `0x611DC2` (функция обновления/тика звукового
объекта; поля `+0x190`, `+0x1BC`, `+0x1A4` — позиция/тип/вектор звука):

```asm
push ecx
mov ecx, [0x0099B03C]      ; zsound
mov edx, [ecx]
lea eax, [esi+0x1A4h]      ; позиция звука
push 0
push eax
call [edx+0x40]            ; UpdateSound3D(pos, 0)
pop ecx
orgcode
```

То есть при каждом обновлении движущегося звукового VOB/объекта оригинал
вызывает `UpdateSound3D` с его текущей позицией, чтобы 3D-звук не оставался в
старой точке (и корректно обновлялись затухание/окклюзия/слышимость).

#### Текущее состояние порта

- **PORT.** `WorldSound::WSound` (`third_party/OpenGothic/common/world/
  worldsound.cpp:19-38`) хранит **копию** `pos` на момент загрузки
  (`addSound(const zenkit::VSound&)`: `s.pos = {vob.position...}`,
  `:91-117`); при движении родительского VOB/mover она не обновляется.
  `World::addSound(const zenkit::VirtualObject&)` (`og_world.cpp:1400-1410`)
  только передаёт VOB в `wsound.addSound`.
- `Vob::recalculateTransform()` (`3ds/world/objects/vob.cpp:108-152`) двигает
  `Vob` и детей (`zCVobSound` — тоже `Vob`), но не уведомляет `WorldSound`.
- `Sound::setPosition` (`third_party/OpenGothic/common/world/objects/sound.cpp:
  51-61`) обновляет `val->eff.setPosition(...)` и локальный `Sound::pos`, но
  **не обновляет** `val->pos` (`WorldSound::Effect::pos`), который
  используется `WorldSound::tickSlot` для окклюзии/дистанции
  (`worldsound.cpp:336-357`) и `WorldSound::canSeeSource`.
- `Npc::updateAnimation` (`npc.cpp:5520-5550`) вызывает
  `sfxWeapon.setPosition(x,y,z)` (оружие/факел NPC), но из-за предыдущего
  пункта логическая позиция эффекта в `WorldSound` остаётся старой.
- `MoveTrigger::emitSound()` (`third_party/OpenGothic/common/world/triggers/
  movetrigger.cpp:127-129`) создаёт обычный `T_Regular` звук в текущей позиции
  на каждый вызов; для перемещающегося `zCVobSound` (ребёнок mover/лифта/двери)
  обновления позиции нет.
- **3DS:** `SoundEffect::setPosition` — no-op
  (`port/opengothic/src/tempest_port_backend.cpp:1626-1627`), а
  `SoundEffect::position()` возвращает `Vec3()` (`:1635`). Аудиовыход 3DS —
  канальный 2D (`platform/3ds/audio_3ds.cpp`), поэтому пространственное
  затухание на устройстве не слышно, но **логические** позиция/окклюзия/
  `isInListenerRange`/`canSeeSource` важны для геймплея звука и для будущих
  backend'ов.

#### План правки

1. Сделать overlay-копии `common/world/objects/sound.cpp` и (при
  необходимости) `common/world/worldsound.cpp/h` в
  `port/opengothic/3ds/world/...` и скопировать их в `OG_SRC` в `Makefile`
  (по аналогии с другими override-файлами). Не менять
  `third_party/OpenGothic`.
2. В `Sound::setPosition(x,y,z)`:
   ```cpp
   if (val) { val->eff.setPosition(x,y,z); val->pos = {x,y,z}; }
   pos = {x,y,z};
   ```
   (проверить, что `Sound` не копирует `pos` отдельно от `val->pos` в других
   местах; сейчас `Sound` хранит и `val`, и локальный `pos`). Это чинит
   окклюзию/дистанцию для `sfxWeapon`, `addSoundHandle` и любых движущихся
   звуков.
3. Добавить в `WorldSound` метод обновления позиции VOB-звука по имени
   (VOB `vob_name` уже сохраняется в `WSound::vobName`):
   ```cpp
   void WorldSound::setSoundPosition(std::string_view vobName, const Tempest::Vec3& p) {
     for (auto& w : worldEff) if (w.vobName == vobName) {
       w.pos = p;
       if (!w.current.isEmpty()) w.current.setPosition(p);
     }
   }
   ```
   и прокси `World::updateVobSound(std::string_view name, const Vec3& pos)`.
   Вызывать из `Vob::recalculateTransform()`/`moveEvent()` для
   `zCVobSound`/`zCVobSoundDaytime` (или для всех детей mover'а с
   `vobName`): после `recalculateTransform` передать `position()`. Для
   родителя-`MoveTrigger` дети пересчитываются в `recalculateTransform`
   (`vob.cpp:148-151`), поэтому достаточно обновлять в `Vob`.
   Если несколько VOB имеют одинаковое имя — матчить также по
   `vobObjectID`/указателю; лучше добавить в `WSound` поле `vobName` + опцию
   `objectId`, либо хранить карту `vobName -> indices` при загрузке.
4. `MoveTrigger::emitSound` при необходимости оставить как есть (каждый звук
   уже создаётся в актуальной позиции); если `sfxMoving` должен быть
   непрерывным, это отдельная задача, не путать с `UpdateSound3D`.
5. На 3DS: логика `WorldSound`/`Effect::pos` обновится; `SoundEffect::
   setPosition` можно оставить no-op (2D-микшер), но проверить, что
   `WorldSound::tickSlot` не падает и окклюзия/`isInListenerRange` используют
   новую позицию. Если позже появится 3D-микшер, stub уже будет получать
   корректные координаты.

#### Риски

- Не менять формат `WSound` в сохранении (звуки не сохраняются в сейв);
- `std::string_view vobName` может быть пустым у процедурных звуков — не
  матчить пустые имена;
- не ломать `Npc::sfxWeapon`: обновление `val->pos` только улучшает окклюзию;
- проверка `WorldSound::tickSlot` использует `slot.pos` для `slot.maxDist`;
  после обновления позиции `maxDist`/окклюзия станут актуальными;
- `setSoundPosition` вызывается часто (каждый тик движения mover), линейный
  поиск по `worldEff` (обычно десятки/сотни звуков) может быть заметен на
  3DS; хранить `unordered_map<std::string, std::vector<size_t>>` или
  обновлять только при реальном изменении позиции (сравнение с `w.pos`).

#### Тесты

- Host/unit: `Sound::setPosition(10,20,30)` → `Effect::pos` == (10,20,30) и
  `eff` получил позицию; `WorldSound::setSoundPosition` меняет `WSound::pos`;
  `canSeeSource`/`isInListenerRange` используют новую позицию.
- Host/интеграция: `zCVobSound` как ребёнок `zCMover` (или `Vob::setLocalTransform`):
  после сдвига родителя `WorldSound` видит новую позицию; звук,
  запускаемый вдали/вблизи, корректно проходит `isInListenerRange`.
- 3DS/Azahar: дверь/лифт/mover со звуком; нет ошибок/зависаний, звук не
  пропадает и не повторяется; проверить `sound.txt`/лог.

**Приоритет:** P2 (на 3DS звук 2D, но логическая ошибка `Effect::pos` реальна
и исправляется минимально).

---

### 4.2. Water footsteps fix (`ZARCHOLOS.PATCH:318-332`)

#### Оригинал

**PATCH / PE.** Вставка в `0x57BA69` (выбор материала/поверхности для
шага/звука NPC):

```asm
mov edx, ecx
mov edx, [edx+11Ch]     ; m_poCollisionObject
test edx, edx
jz return
mov edx, [edx+0D4h]     ; m_poWaterPoly
test edx, edx
jz return
mov eax, edx            ; water poly вместо обычного
return:
orgcode                 ; mov edx,[eax+0x18]; mov eax,[edx+0x40] ...
```

Если у объекта коллизии есть водный полигон (`m_poWaterPoly`), звук шага
должен брать материал воды, а не дна/суши.

#### Текущее состояние порта

- **PORT.** `Npc::emitSoundGround` (`npc.cpp:3886-3890`) формирует имя
  `<sound>_<Material::materialName(mvAlgo.groundMaterial())>` и добавляет
  `WorldSound::T_Regular`.
- `MoveAlgo::groundMaterial()` (`3ds/game/movealgo.cpp:1319-1323`) уже
  возвращает `MaterialGroup::WATER`, если `cacheW.wdepth + stepHeight() >
  cache.v.y` (т.е. вода у ног выше опорной поверхности в пределах шага); иначе
  возвращает `cache.mat` (материал земли из `landRay`).
- `MoveAlgo::waterRay` (`movealgo.cpp:1261-1274`) получает водную поверхность
  через `DynamicWorld::waterRay` (`dynamicworld.cpp:2150-2167`); на 3DS
  `WorldCollisionCache::waterSurface` (`og_collision.cpp:2434+`) находит
  `MaterialGroup::WATER`-поверхность и проверяет пещеры.
- `Animation::Sequence::processSfx` (`3ds/graphics/mesh/animation.cpp:678-703`)
  вызывает `npc->emitSoundGround` для событий `gfx` (шаги), а `ev.groundSounds`
  (`animation.cpp:774`) используется для `PERC_ASSESSQUIETSOUND`
  (`npc.cpp:2554`).
- `Material::materialName` (`third_party/OpenGothic/common/graphics/material.cpp:
  106-125`) для `WATER` возвращает `"WATER"`.
- То есть исправление «шаг в воде» **уже реализовано** в
  `MoveAlgo::groundMaterial()` в OpenGothic-логике (аналогично upstream
  OpenGothic). Проверить нужно не код выбора материала, а корректность
  `cacheW`/`cache.v` в конкретных ситуациях Archolos 2.0:
  - мелководье/лодка/пирс: `stepHeight()` может считать водой поверхность в
    пределах шага над твёрдой землёй; на пирсе/мосту условие должно быть
    ложным (вода ниже `cache.v.y - step`);
  - если `cacheW.wdepth` не обновлён (`-inf` или устарел после смены
    поверхности), `groundMaterial()` вернёт материал дна; проверить порядок
    `tickAnimationTags` (`npc.cpp` вызывает `mvAlgo.tick` в том же `tick` до
    анимаций? В `Npc::tick` `tickAnimationTags` вызывается раньше
    `mvAlgo.tick` (`npc.cpp:2900-2940`), т.е. звук шага использует кэш
    предыдущего тика — на границе вода/суша возможен один шаг со старым
    материалом; проверить и при необходимости обновлять `cacheW`/`cache`
    перед `emitSoundGround` или использовать `groundMaterial` по текущей
    позиции);
  - проверить реальные имена звуков: `emitSoundGround` добавляет
    `_WATER` к имени события `gfx`; убедиться, что в 2.0-моделях/скриптах
    это имя существует (например, `S_STEP_..._WATER`) и бэкается в
    `sound.pak`; если в 2.0 имена шагов другие — исправить формирование
    суффикса, не трогая обычные материалы.

#### План правки

1. Кодовое изменение `groundMaterial` не требуется — оно уже эквивалентно
   патчу. Добавить регрессионный тест/проверку имени звука.
2. При обнаружении задержки на границе воды (шаг по старому кэшу) —
   в `Npc::tickAnimationTags`/`emitSoundGround` для игрока/близких NPC при
   `isPlayer() && ev.groundSounds>0` вызвать `mvAlgo.updateWaterCache()` /
   пересчитать `waterRay` перед `emitSoundGround` (осторожно с
   производительностью: только на событии шага, не каждый кадр). Можно
   также в `emitSoundGround` использовать `mvAlgo.isInWater()` или
   `groundMaterial()` после принудительного `rayMain`/`waterRay` для
   текущей позиции.
3. Не менять `Material::materialName` и обычные материалы `STONE/WOOD/...`.

#### Риски

- `cacheW` в `MoveAlgo` — `mutable`, обновляется в `tick`; ручное обновление
  из `emitSoundGround` должно обновлять `cacheW.x/y/z` и `npc.ticket.wake()`,
  иначе можно нарушить планировщик/кэш. Проще проверить, достаточно ли
  текущего поведения, и не трогать без воспроизведения.
- На 3DS звук 2D, поэтому проверить по имени/логу `sound.txt`/`WorldSound`,
  а не на слух-3D.

#### Тесты

- Host/unit: `MoveAlgo::groundMaterial()`:
  - стоим на земле, воды нет/глубже шага → `cache.mat` (STONE/EARTH/...);
  - стоим в воде (вода выше `ground + step`? или в пределах `stepHeight`) →
    `WATER`;
  - на мосту/пирсе над водой → не `WATER` (проверить с текущим `stepHeight`).
- Host: `Npc::emitSoundGround("S_STEP")` в воде → запрошенное имя
  `S_STEP_WATER` (и существует в ресурсах 2.0).
- 3DS/Azahar: ходьба по мелководью, вход/выход из воды, пирс/лодка; нет
  шагов дна в воде и «водных» шагов на суше.

**Приоритет:** P2 (логика уже есть; проверить имена/границы).

---

## 5. DisableWaynetCorrectHeight (секция 21, `ZARCHOLOS.PATCH:337-340`)

### Оригинал

**PATCH / PE.** `HEX 0x006C9458 = '90 90 90 90 90'` — NOP на `call 0x7AD7B0`
в `0x6C9452-0x6C9458` (после загрузки мира/инициализации: `eax = [world+
0x90]` — waynet, `ecx = [eax...]`; вызов сразу после загрузки свойств мира).
`0x7AD7B0` (**PE**) перебирает список waypoint'ов (`[ecx+0x30]`), для каждого
делает вертикальный луч/поиск земли (`0x621FA0`) от позиции waypoint'а и при
попадании копирует точку попадания с небольшим смещением в координаты
waypoint'а (`[point+0x44..]`). То есть **модифицирует `pos` waypoint'ов по
земле**. Патч полностью отключает эту коррекцию для Archolos 2.0: авторские
высоты из ZEN сохраняются (важно для многоуровневых/интерьерных/подводных
точек и кастомных миров).

### Текущее состояние порта

- **PORT.** `WayMatrix::buildIndex` (`waymatrix.cpp:128-230`) вызывает
  `adjustWaypoints(wayPoints/freePoints/startPoints)` (`:461-505`).
  `adjustWaypoints` **не меняет `w.pos`**: она делает `landRay(w.position())` и
  пишет результат только в `w.groundPos` (если луча нет — `groundPos = pos`).
  `WayPoint::position()` (`third_party/OpenGothic/common/world/waypoint.cpp:
  62-64`) возвращает `pos`, а не `groundPos`.
- `groundPos` используется в `WorldObjects::insertPlayer` (спавн игрока,
  `worldobjects.cpp:767`), в логах (`waymatrix.cpp:204-206`,
  `npc.cpp:536`) и в `teleportToPoint` только для логов (`npc.cpp:536`);
  телепорт NPC берёт `point.position()` и сам делает `landRay` с проверками
  воды/VOB (`npc.cpp:519-537`).
- Для 3DS есть оптимизация: `G3WP v2` кэш `groundPos` (`waymatrix.cpp:
  132-185`), а `startPoints` всегда пересчитываются (`:192`) — важно для
  Archolos-корабля/VOB-пола.
- Итог: **эквивалентной коррекции `pos` в порте нет** — порт уже сохраняет
  авторские высоты waypoint'ов. Патч в основном no-op для `pos`; отличие
  только в `groundPos` (для спавна/телепорта), который может оказаться
  неверным в интерьерах/подводных точках Archolos 2.0.

### План правки

1. Обязательных изменений нет. Зафиксировать инвариант: `WayPoint::pos` не
   перезаписывается по земле (не добавлять `w.pos = ray.v`!).
2. Опционально (только после проверки на Archolos 2.0): для профиля
   `Archolos2` не запускать `adjustWaypoints`/`G3WP`-коррекцию `groundPos` для
   `wayPoints`/`freePoints` (или использовать `groundPos = pos` там, где
   `underWater`/интерьер/ Harlan), чтобы спавн/телепорт не «прилипал» к
   неверной поверхности. Но `startPoints` и `VOB-floor` (корабль) оставить:
   без них NPC/игрок проваливаются под палубу. Если отключать — только под
   feature-флагом `profile==Archolos2` и с тестами G1/G2/1.2.11.
3. Проверить конкретные Archolos 2.0 миры: `ARCHOLOS_MAINLAND.ZEN`,
   `ARCHOLOS_ISLAND.ZEN`, интерьеры/пещеры/шахты/порт; сравнить `pos.y` и
   `groundPos.y` у ключевых waypoint'ов (стартовые, корабль, лестницы,
   интерьеры) и поведение NPC после `resetPositionToTA`/телепорта.

### Риски

- Отключение `groundPos` может ухудшить спавн NPC/игрока там, где авторский
  `pos.y` выше/ниже пола; поэтому не отключать глобально.
- `G3WP`/`adjustWaypoints` нужен для оптимизации загрузки на 3DS; не удалять
  кэш без альтернативы (иначе снова тысячи чтений коллизий на старте).
- G1/G2/1.2.11 используют текущую коррекцию `groundPos` — не менять.

### Тесты

- Host: для синтетических waypoint'ов (земля, вода, VOB-пол) проверить, что
  `pos` не меняется, `groundPos` заполняется; после изменения логики 2.0 —
  `startPoints`/VOB-floor всё ещё на полу.
- 3DS/Azahar: старт на корабле/острове, телепорт/рутина NPC в интерьере,
  пещерах, шахтах; NPC не висят/не проваливаются; G1/G2/1.2.11 регрессия.

**Приоритет:** P2 (`pos` уже не меняется; проверить `groundPos` на 2.0-мирах).

---

## 6. MagicFocusSwitchFix (секция 31, `ZARCHOLOS.PATCH:515-545`)

### Оригинал

**PATCH / PE.** Вставка в `0x733742` (`ToggleFocusVob`/смена фокуса):

- `GetWeaponMode()` (`0x738C40`) == `7` (`FMODE_MAGIC`), иначе `return`
  (обычная логика);
- `GetSpellBook` (`0x73EA00`) != null;
- `oCMag_Book::GetSelectedSpell` (`0x477780`) != null;
- `oCSpell::IsValidTarget(vob)` (`0x4861D0`) для кандидата `edi`; если
  невалидно → `0x7339E5` (не переключать фокус/пропустить), иначе `orgcode`.
- Комментарий патча: такой код уже есть в `CollectFocusVob`, но его не было в
  `ToggleFocusVob`; патч выравнивает ручное переключение фокуса влево/вправо в
  магическом режиме.

**PE `oCSpell::IsValidTarget` (`0x4861D0`)** (частично; строка лога
`C: SPL: IsValidTarget:` по `0x896BB0`): проверяет флаг/тип цели спелла
(`[spell+0x9C]`, `[spell+0xA0..0xAC]` — target type/range/radius), особые
случаи (`target==caster`, `target==nullptr`), вызывает проверку типа/класса
vob (`0x5A9CD0`), дистанцию/угол/видимость (`0x681680`, `0x7418E0`),
`0x485FC0` (проверка допустимости типа vob для спелла). Для порта важны
инварианты: в магическом режиме фокус/цель можно ставить/переключать только на
объект, допустимый для **выбранного** спелла (тип цели + особые запреты
скрипта + дистанция/видимость, как в обычном поиске фокуса).

### Текущее состояние порта

- Фокус игрока:
  - `World::findFocus` (`og_world.cpp:982-1034`) и `searchPolicy`
    (`og_world.cpp:1452-1481`): для `WeaponState::Mage` берёт
    `pl.inventory().activeWeapon()` → `spellDesc(spellId)` и выставляет
    `collAlgo = spl.target_collect_algo`, `collType = spl.target_collect_type`;
    `WorldObjects::testObj` (`worldobjects.cpp:1608-1647`) проверяет
    `checkTargetType(npc, opt.collectType)` → `Npc::isTargetableBySpell`
    (`npc.cpp:3918-3941`) для NPC; для `Item`/`Interactive` шаблон
    `checkTargetType` всегда `true`.
  - `World::validateFocus` (`og_world.cpp:971-980`): валидирует указатели и
    вызывает `archolosCanFocusNpc` (callback другого субагента), но **не**
    проверяет допустимость цели для текущего спелла.
  - `PlayerControl::moveFocus` (`third_party/OpenGothic/common/game/
    playercontrol.cpp:372-410`) перебирает только NPC и фильтрует через
    `World::testFocusNpc` (`og_world.cpp:1042-1050`), который использует
    `searchPolicy` → для NPC `collType` уже учитывается `isTargetableBySpell`.
    Но при отсутствии активного заклинания/книги `collType==TARGET_TYPE_ALL`;
    `World::testFocusNpc` не проверяет `IsValidTarget` целиком (тип vob,
    особые `C_CanNpcCollideWithSpell`-условия, дистанцию/угол как в
    `CollectFocusVob`).
  - `3DS` ручной lock/переключение: `OpenGothicRuntime::Impl::pickTarget`
    (`og_runtime.cpp:1085-1122`), `switchTarget` (`:1124-1154`),
    `toggleTargetLock` (`:1156-1174`), `updateTargetLock` (`:1176-1204`)
    перебирают `npcById` вручную и проверяют только `archolosCanFocusNpc`;
    **не проверяют** магическую допустимость цели (`isTargetableBySpell`,
    `canNpcCollideWithSpell`).
- `Npc::isTargetableBySpell` (`npc.cpp:3918-3941`) поддерживает
  `TARGET_TYPE_ALL|NPCS`, `HUMANS`, `ORCS`, `UNDEAD`; `Item::isSpellShoot`
  (`item.cpp:268-283`) использует `target_collect_algo`.
- `GameScript::canNpcCollideWithSpell` (`gamescript.cpp:1628-1643`): для G1
  сам проверяет `isTargetableBySpell`; для G2 вызывает скриптовую
  `C_CanNpcCollideWithSpell` (`new DAT #74590`, `0x2716AE`), возвращает
  `CollideMask` (`COLL_DONOTHING=0`, `COLL_DOEVERYTHING=1`, ...). В скрипте
  есть правила: `SELF.AIVAR[15]` и `OTHER` игрок → `COLL_DONOTHING`; каменный
  страж против каменного стража → `COLL_DONOTHING`; `SPL_MIND` на
  immortal/`AIVAR[97]` → `COLL_DONOTHING`; специальные руны/гильдии и т.д.
  Это **не** то же самое, что `IsValidTarget`, но полезный дополнительный
  фильтр для NPC (например, нельзя фокусировать цель, которую заклинание
  вообще не может задеть).
- `Npc::takeDamage`/`implAttack` используют `canNpcCollideWithSpell` при
  попадании (`npc.cpp:2272-2273`), т.е. метод уже безопасен и возвращает
  `COLL_DONOTHING` при отсутствии функции? В `GameScript` для G2 при
  отсутствии `C_CanNpcCollideWithSpell` возвращает `COLL_DOEVERYTHING`.

### План правки

1. Добавить в `World`/`Npc` helper проверки «цель допустима для выбранного
   заклинания игрока» (`bool World::isValidSpellTargetForPlayer(const Npc&
   candidate) const` и для `Item`/`Interactive`):
   ```cpp
   const Item* w = pl.inventory().activeWeapon();
   if (pl.weaponState()!=WeaponState::Mage || w==nullptr || !w->isSpellOrRune())
     return true;                                  // не магия -> без фильтра
   const int splId = w->spellId();
   const auto& spl = script().spellDesc(splId);
   const TargetType t = TargetType(spl.target_collect_type);
   // 1) C++-фильтр типа цели (дешёвый, без VM)
   if (!candidate.isTargetableBySpell(t)) return false;
   // 2) для 2.0/скриптовых запретов: C_CanNpcCollideWithSpell
   if (profile==Archolos2) {
     CollideMask m = script().canNpcCollideWithSpell(const_cast<Npc&>(candidate),
                                                     const_cast<Npc*>(&pl), splId);
     if (m == COLL_DONOTHING) return false;
   }
   return true;
   ```
   Для `Item`: если в `TARGET_TYPE` нет `TARGET_TYPE_ITEMS` и нет `ALL` —
   отклонить; для `Interactive` (двери/контейнеры/факелы): проверить
   `TARGET_TYPE_ALL`/особые случаи; не ломать обычный фокус на сундуки/двери,
   когда игрок не в магическом режиме.
   - **Порядок относительно `C_CANFOCUSNPC`:** сначала дешёвый C++-фильтр
     `isTargetableBySpell` (и только затем, при необходимости,
     `canNpcCollideWithSpell`/`archolosCanFocusNpc`). В `WorldObjects::testObj`
     (где уже стоит `archolosCanFocusNpc`, строки `~1641-1643`) вызывать
     spell-фильтр **до** скриптового callback, чтобы не делать лишние вызовы
     VM для заведомо невалидных целей. Оба фильтра должны быть
     логическим `AND`: `spellTargetOk && archolosCanFocusNpc`.
     `canNpcCollideWithSpell` тоже вызывает VM (через `ScopeVar`); на 3DS
     кэшировать результат на один проход фокуса/тик по `(splId, npc)` и не
     вызывать для каждого кандидата без нужды (или вызывать только в магии и
     только после `isTargetableBySpell`).
2. Встроить фильтр в:
   - `WorldObjects::testObj` (`worldobjects.cpp:1608-1647`) для `Npc` (и
     специализации `Item`/`Interactive`, если нужно) — покрывает
     `findNpcNear`/`findItem`/`findInteractive`/`findFocus`/`testFocusNpc`;
   - `World::validateFocus` (`og_world.cpp:971-980`): если текущий фокус
     перестал быть допустимым для выбранного спелла (например, сменили
     заклинание/книгу), обнулить `ret.npc`/`ret.item`/`ret.interactive`
     (аналогично `archolosCanFocusNpc`);
   - `PlayerControl::moveFocus` (`playercontrol.cpp:372-410`): он уже ходит
     через `w->testFocusNpc`, поэтому после правки `testFocusNpc`/`testObj`
     покрыт; отдельно проверить, что при смене заклинания текущий фокус не
     остаётся на невалидном NPC;
   - ручные циклы 3DS: `pickTarget`, `switchTarget`, `toggleTargetLock`,
     `updateTargetLock` (`og_runtime.cpp:1085-1204`) — добавить
     `isValidSpellTargetForPlayer(*n)` рядом с `archolosCanFocusNpc`; в
     `updateTargetLock` при невалидности снять `lockedTarget`.
   - Если `PlayerControl::tickFocus`/`findFocus` вызывают
     `World::findFocus` с `def` (предыдущий фокус), `findNpcNear` сначала
     проверяет `def` через `testObj`; после `validateFocus`/`testObj`
     невалидный фокус не удержится.
3. `C_CANFOCUSNPC`: **не дублировать** его реализацию; вызов
   `archolosCanFocusNpc` оставить в `WorldObjects::testObj` (или в тех же
   точках, куда его поставил другой субагент). Если он будет перенесён в
   `World::validateFocus`/`filter`, добавить spell-фильтр в тот же слой, но
   сохранить оба вызова с правильным порядком. При отсутствии символов
   `canNpcCollideWithSpell`/`C_CanNpcCollideWithSpell` fallback
   `COLL_DOEVERYTHING` (не отбрасывать цели).
4. **Feature-detect:** `MagicFocusSwitchFix` — патч 2.0; минимально
   включать `canNpcCollideWithSpell`-фильтр только при `profile==Archolos2`
   (или как минимум при наличии `ARCHOLOSPATCHESAPPLIED`); C++
   `isTargetableBySpell` уже используется `searchPolicy` для всех версий в
   текущем OpenGothic, поэтому не менять его поведение для G1/G2/1.2.11 без
   причины. Если решено включить полный фильтр для всех версий, проверить
   регрессию фокуса G1/G2 (там `target_collect_type` может быть `0`/`ALL`).

### Риски

- **Производительность 3DS:** `C_CanNpcCollideWithSpell` — вызов скрипта;
  вместе с `C_CANFOCUSNPC` на каждого NPC в радиусе это может стоить
  миллисекунды. Сначала C++-фильтр, затем кэш на кадр/проход, не кэшировать
  между кадрами (AIVAR/режим меняются).
- **Обычный фокус:** вне магического режима (`NoWeapon`/melee/bow)
  `isValidSpellTargetForPlayer` возвращает `true`, поведение не меняется;
  для `Interactive`/`Item` не отсекать сундуки/двери без проверки.
- **`TARGET_TYPE_ALL`/`TARGET_TYPE_NPCS`:** `isTargetableBySpell` уже
  возвращает `true` для всех NPC; `C_CanNpcCollideWithSpell` может вернуть
  `COLL_DONOTHING` для союзников/иммунных — это дополнительный фильтр
  Archolos 2.0, не менять для G2/1.2.11.
- **Вложенный VM-вызов:** `testObj` вызывается из `PlayerControl` в основном
  вне VM; но если скрипт запросит `World::findFocus`/`Npc_GetNearest...` из
  VM, вызов `canNpcCollideWithSpell`/`archolosCanFocusNpc` будет вложенным.
  Использовать reentrant guard/`ScopeVar`; проверить, что `World::
  findFocus` не вызывается из скриптовой `call_function` в 2.0. При
  необходимости `canNpcCollideWithSpell` вычислять только в `tickFocus`/
  `validateFocus` (вне VM), а в `testObj` — только C++ тип.
- **`C_CanNpcCollideWithSpell` возвращает битовую маску**, а не bool:
  проверять `!= COLL_DONOTHING` (не `== COLL_DOEVERYTHING`), иначе
  `COLL_APPLYDAMAGE`/`COLL_APPLYVICTIMSTATE` будут ошибочно отвергнуты.

### Тесты

- Host/unit: `isTargetableBySpell` матрица: `TARGET_TYPE_HUMANS`/`ORCS`/
  `UNDEAD`/`NPCS`/`ITEMS`/`ALL`; для G1/G2/2.0-гильдий; проверить
  `SPL_MIND`/immortal/каменные стражи через `canNpcCollideWithSpell` (2.0).
- Host/интеграция: игрок в `WeaponState::Mage` с заклинанием
  `TARGET_TYPE_HUMANS` не фокусирует животное/нежить через
  `World::findFocus`, `testFocusNpc`, `moveFocus`; при смене спелла на
  `TARGET_TYPE_ALL` снова фокусирует; в melee/NoWeapon фильтр не действует;
  `pickTarget`/`switchTarget`/`updateTargetLock` на 3DS-логике не выбирают
  невалидную цель и снимают lock при смене спелла.
- Взаимодействие с `C_CANFOCUSNPC`: NPC, запрещённый callback'ом, отвергается
  независимо от магии; валидный для callback, но невалидный для спелла —
  отвергается; валидный для обоих — выбирается; проверить, что
  `SELF`/`OTHER` восстанавливаются после вызовов, и что callback не вызывается
  для заведомо невалидных по типу целей (или вызывается в допустимом порядке).
- 3DS/Azahar (ручной): огненный шар по животному/человеку/нежити, лечение по
  союзнику, mind-спелл по immortal; переключение фокуса влево/вправо;
  сравнить с ПК-эталоном 2.0; G1/G2/1.2.11 — фокус не изменился.

**Приоритет:** P0/P1 (магия Archolos 2.0; фильтр уже частично есть, но ручные
3DS-циклы и `validateFocus` его не имеют; зависит от callback-субагента).

---

## 7. CanDeadNpcBeRemovedNoDragonCheck (секция 38, `ZARCHOLOS.PATCH:771-774`)

### Оригинал

**PATCH / PE.** `HEX 0x00779279 = 'EB'` заменяет `jne` на `jmp` в функции
`0x779260`:

```
0x779260 CanDeadNpcBeRemoved(oCNpc* esi):
  if (esi == nullptr) return 0;
  eax = [esi+0x230];          // 0x730750 -> GetGuild()
  if (eax == 0x2F) return 0;  // GIL_DRAGON (47); патч: jne -> jmp => проверка пропущена
  ... учитывает настройку/наличие mission items/счётчики и решает, можно ли удалить труп
```

`0x2F` = `GIL_DRAGON` (в DAT `GIL_DRAGON=47`; в порте
`third_party/OpenGothic/common/game/constants.h`, `npc.cpp:683` уже использует
`GIL_DRAGON`). Оригинал особо не давал удалять мёртвых драконов; патч 2.0
снимает это исключение, чтобы мёртвые драконы тоже могли удаляться по общим
правилам (если разрешено настройкой/скриптом/нет mission items).

### Текущее состояние порта

- **PORT.** Отдельной функции `CanDeadNpcBeRemoved` в порте нет. Удаление NPC:
  - скриптовое `WLD_RemoveNpc(instance)` → `GameScript::wld_removenpc`
    (`gamescript.cpp:2526-2532`) → `World::removeNpc` →
    `WorldObjects::removeNpc` (`worldobjects.cpp:788-798`): **без проверки
    гильдии/дракона**, переносит NPC в `npcRemoved` и точку `deadPoint`.
  - `Npc::resetPositionToTA` (`npc.cpp:681-733`): `isDragon = (g2 &&
    guild()==GIL_DRAGON)`; если `isDead && !invent.hasMissionItems() &&
    !isDragon` → `return false` (NPC уходит в `npcInvalid` в
    `WorldObjects::resetPositionToTA`, `worldobjects.cpp:1486-1524`); для
    мёртвого дракона `isDragon` оставляет его в мире (и даже возвращает к
    `currentTaPoint`). Это единственное место с «dragon check» в порте.
  - `Npc::onNoHealth`/`ZS_Dead` (`npc.cpp:750+`) не удаляет трупы; NPC с
    mission items/лутом остаются в мире; `wld_removenpc` может удалить любого
    NPC по вызову скрипта (ответственность скрипта/квеста).
- То есть автоматического удаления трупов по таймеру/настройке в порте нет;
  исключение дракона в `resetPositionToTA` — не то же самое, что
  `CanDeadNpcBeRemoved`, и менять его blindly нельзя: иначе труп дракона может
  быть вынесен из мира/потерян до квестового использования.

### План правки

1. **Основное:** кодовых изменений не требуется — серверная логика
   удаления NPC в порте не имеет dragon-фильтра; `WLD_RemoveNpc` уже работает
   для драконов.
2. Проверить сценарии Archolos 2.0:
   - мёртвый дракон/босс после боя: должен остаться доступным для лута/квеста,
     если скрипт не вызвал `WLD_RemoveNpc`; проверить, что
     `resetPositionToTA` не перемещает его неожиданно (сейчас для мёртвого
     дракона возвращает `true` и делает `setPosition(at->position())`,
     `setDirection`, `fixNpcPosition`; это может быть нежелательно — но это
     отдельное поведение OpenGothic, не секция 38). Если воспроизведётся
     перемещение трупа дракона при смене дня/загрузке, обсудить с сохранением
     его позиции/`isDead` отдельно, не отключая защиту mission items.
   - обычный мёртвый NPC без mission items: `resetPositionToTA` уводит его в
     `npcInvalid`/deadPoint — проверить, что лут уже выдан/не теряется
     (в оригинале NPC с лутом/миссиями не удаляется; в порте
     `invent.hasMissionItems()` проверяется, но обычный лут — нет; если
     Archolos 2.0 ожидает сохранение трупов с лутом, это отдельный риск
     OpenGothic, не данный патч).
3. Если в будущем будет добавлено автоматическое удаление трупов по
   настройке (`RemoveDeadNPCs`), реализовать общую функцию
   `canDeadNpcBeRemoved(const Npc&)` без специального `GIL_DRAGON`-исключения
   для `profile==Archolos2`, сохранив проверку mission items/лута и опции.
   Для G1/G2/1.2.11 при необходимости оставить дракона защищённым.

### Риски

- Не удалять `isDragon`-проверку в `resetPositionToTA` без анализа: она может
  защищать квестовые трупы драконов.
- Не менять `WLD_RemoveNpc` насильно (скрипты 2.0 могут сами управлять
  удалением; добавление скрытой проверки гильдии сломает квесты).
- Потеря лута/квестовых тел — главный риск; тестировать сохранение/загрузку и
  смену дня после убийства.

### Тесты

- Host/логика: `WLD_RemoveNpc` для обычного NPC и NPC с `GIL_DRAGON` — оба
  удаляются/перемещаются в `npcRemoved`; NPC с mission items не теряет
  предметы (проверить инвентарь до/после `resetPositionToTA`/`removeNpc`).
- 3DS/Azahar (ручной): убить дракона/босса, обычного NPC, проверить лут,
  смену дня/сохранение/загрузку; труп не исчезает преждевременно и не
  телепортируется странно.

**Приоритет:** P2 (в порте фактически no-op; проверить поведение
`resetPositionToTA` для трупов/драконов).

---

## 8. Fix PlayAni no ani — don't set body state (секция 39, `ZARCHOLOS.PATCH:775-783`)

### Оригинал

**PATCH / PE.** Вставка в `0x757C35` (`oCNpc::PlayAni`/запуск анимации по
имени):

```asm
orgcode                    ; mov eax,[esi+0x8C]; and eax,0x7F; push eax
mov ecx, [esi+0x7C]        ; текущий/найденный ID анимации
cmp ecx, -1
je  757C46h                ; анимация не найдена -> пропустить установку body state
; иначе: mov ecx,ebp; call 0x75E920 (SetBodyState)
```

`[esi+0x7C] == -1` означает «анимация не найдена». Оригинал всё равно
вызывал установку body state из поля `[esi+0x8C]&0x7F`; патч при `-1`
пропускает её, чтобы неудачный `PlayAni` не сбрасывал/не менял body state
NPC.

### Текущее состояние порта

- **PORT.** `Npc::playAnimByName(name, bs)` (`npc.cpp:1183-1185`) →
  `visual.startAnimAndGet(*this, name, calcAniComb(), bs)`.
  `MdlVisual::startAnimAndGet(Npc&, std::string_view name, uint8_t comb,
  BodyState bs)` (`3ds/graphics/mdlvisual.cpp:637-642`):
  ```cpp
  const Animation::Sequence* sq = solver.solveFrm(name);
  if (skInst->startAnim(solver, sq, comb, bs, Pose::NoHint, world.tickCount()))
    return sq;
  return nullptr;
  ```
  `Pose::startAnim` (`3ds/graphics/mesh/pose.cpp:296-354`) первой строкой
  проверяет `if(sq==nullptr) return false;` и не меняет слои/`i.bs`. При
  успешном поиске `sq` и невозможности прервать/завершить текущий слой
  возвращает `false` без изменения `i.bs` (кроме уже идущего того же
  `sq`/`comb` и незавершённой анимации: `i.bs=bs; return true`). Если
  анимации нет (`sq==nullptr`), `startAnim` -> false, `startAnimAndGet` ->
  `nullptr`, **body state не меняется**.
- `Npc::setAnim(Anim a)` (`npc.cpp:1187-1200`) → `MdlVisual::startAnimAndGet`
  (для `AnimationSolver::Anim`) — при `sq==nullptr` возвращает `nullptr` до
  `Pose::startAnim` (`mdlvisual.cpp:670-672`), т.е. тоже не меняет state.
- `GameScript::npc_playani` (`gamescript.cpp:3273-3277`) вызывает
  `playAnimByName(name, BS_NONE)`; `AI_PlayAnim` (`npc.cpp:3251-3258`) делает
  `playAnimByName(act.s0, BS_NONE)` и при `nullptr` проверяет
  `visual.hasAnim(act.s0)` (тот же `solver.solveFrm`, поэтому для
  отсутствующей анимации false; `implFaiWait` не ставится). `AI_PlayAnimBs`
  (`npc.cpp:3265-3279`) при отсутствии анимации в `else` вызывает
  `setAnim(Anim::Idle)` — это намеренный fallback OpenGothic (например,
  `T_STAND_2_SLEEP`), не путать с `NPC_PlayAni`; при проверке 2.0 убедиться,
  что этот fallback нужен и не портит body state в кейсах Archolos.
- Face-анимации: `MdlVisual::startFaceAnim` (`mdlvisual.cpp:988-994`) и
  `Npc::startFaceAnim` (`npc.cpp:1224-1226`) используют отдельный
  `head.view.startMMAnim(...)`, не `skInst->lay`; `Pose::startAnim` body state
  не трогает `head.view`. `GameScript::mdl_startfaceani`
  (`gamescript.cpp:2475-2488`) отдельно обрабатывает `time<0` как
  `uint64_t(-1)` (недавний фикс MDL_STARTFACEANI) и не вызывает body-анимации.
  Взаимодействие безопасно: отсутствие body-анимации не должно сбрасывать
  face-анимацию; запуск face-анимации не должен менять body state.

### План правки

1. **Кодовое изменение не требуется** для отсутствующей анимации — семантика
   уже соответствует патчу. Для явности/защиты от будущих рефакторингов
   можно добавить в `MdlVisual::startAnimAndGet(Npc&, string_view name, ...)`
   и в `startAnimAndGet(string_view name, ...)` ранний `if (sq==nullptr)
   return nullptr;` до `skInst->startAnim(...)`. Это не меняет поведение, но
   документирует контракт (аналогично `Pose::startAnim`).
2. Проверить особый случай `playAnimByName(name, BS_NONE)` при **уже
   играющей** той же анимации: `Pose::startAnim` ветка `i.seq==sq && i.comb==comb`
   делает `i.bs = bs`; при `bs=BS_NONE` это может обнулить body state слоя.
   Нужно решить, соответствует ли это `NPC_PlayAni` в оригинале (там
   `PlayAni` без body state, вероятно, не должен менять body state, а не
   выставлять 0). Если тест покажет, что `npc_getbodystate`/`bodyStateMasked`
   становится `BS_NONE` после повторного `NPC_PlayAni` текущей анимации,
   исправить: в ветке `i.seq==sq && !finished` не присваивать `i.bs = bs`,
   если `bs==BS_NONE` (или не вызывать `startAnim` для `BS_NONE` при том же
   слое); сохранить поведение `AI_PlayAnimBs` с явным `bs`.
3. Не менять `AI_PlayAnimBs` fallback `setAnim(Anim::Idle)` без проверки
   2.0-квестов; если в 2.0 он ломает body state, гейтить по профилю/сценарию.
4. Face-анимации: не трогать `MdlVisual::startFaceAnim` /
   `mdl_startfaceani`; добавить тест, что `NPC_PlayAni` с несуществующей
   анимацией не сбрасывает `head.view` (`VISEME`) и body state, а
   `MDL_STARTFACEANI` с `time=-1` остаётся до замены (`duration=uint64_t(-1)`).

### Риски

- Не «исправлять» `setAnim`/`Pose::startAnim` так, чтобы `BS_NONE` всегда
  игнорировался: `NPC_PlayAni`/`AI_PlayAnim` используют его намеренно для
  анимаций без смены body state; ломать `AI_PlayAnimBs` с явным `BS_SLEEP` и
  т.д. нельзя.
- `mdl_startfaceani` недавно исправлен (отрицательная длительность) — не
  откатывать; `head.view` отдельный от body pose.

### Тесты

- Host/unit: NPC в `BS_STAND`/`BS_HIT`; вызвать `playAnimByName("NO_SUCH_ANIM",
  BS_HIT)` → возвращает `nullptr`, `bodyStateMasked()` не изменился,
  `visual.pose().hasAnim()` не изменился; существующая анимация `T_...`
  запускается и `bodyState` меняется согласно `bs`.
- `NPC_PlayAni` с существующей анимацией и `BS_NONE`: проверить body state
  (не превращается в `BS_NONE` неожиданно).
- Face: запустить `MDL_STARTFACEANI("VISEME", 1, -1)` затем `NPC_PlayAni`
  с отсутствующей анимацией → face-анимация не сброшена; `duration=-1`
  сохраняется.
- 3DS/Azahar: NPC в разговоре/эмоции с отсутствующей анимацией не застывает
  в неверном body state; мимика не пропадает.

**Приоритет:** P2 (в текущем порте уже корректно для missing/null; проверить
edge case `BS_NONE` и face).

---

## 9. Vardhal m_bDarkSky fix (секция 40, `ZARCHOLOS.PATCH:784-788`)

### Оригинал

**PATCH / PE.** Две вставки NOP по 6 байт:

- `0x5E8F3F = '90 90 90 90 90 90'`
- `0x5E8F67 = '90 90 90 90 90 90'`

Контекст `0x5E8F1D-0x5E8F6D`:

```asm
call [..] ; чтение/сравнение строки мира
push "DRAGONISLAND"
...
cmp eax, -1
je 0x5E8F3F
mov [edi+0x568], 1
jmp ...
0x5E8F3F:
mov [edi+0x568], 0        ; <-- NOP
...
push "OLDWORLD"
cmp eax, -1
je 0x5E8F67
mov [edi+0x570], 1
jmp ...
0x5E8F67:
mov [edi+0x570], 0        ; <-- NOP
```

Строки `"DRAGONISLAND"` (`0x895D80`) и `"OLDWORLD"` (`0x8A6254`) подтверждены
чтением PE. Поля `[edi+0x568]`/`[+0x570]` при отсутствии совпадения имени
мира сбрасывались в `0`; NOP оставляет их без изменения (тёмное небо
сохраняется для Vardhal/архипелага). Название патча — «Vardhal m_bDarkSky
fix»: в оригинале сброс флагов ломал тёмное небо Вардхала.

### Текущее состояние порта

- **PORT.** В `og_runtime.cpp`/`og_legacy.cpp` небо рисуется процедурно по
  времени суток: `g3::skyColorsAt(hour)` (`og_legacy.cpp:564-574`,
  `og_runtime.cpp:3044-3048`), indoor — по флагу Legacy-мира
  `engine/world.h:309` (`WORLDF_INDOOR`); `LegacyScene::drawSky` не имеет
  `m_bDarkSky`/аналога флага и не проверяет имя мира на
  `DRAGONISLAND`/`OLDWORLD`.
- `port/opengothic/3ds/zenkit/World.cc:186-187, 327-344` читает `SkyCtrl`
  (`SkyController`: `master_time`, `rain_*`, `day_ctr` и G1-поля), но
  `og_runtime`/`og_legacy` его не используют; отдельного `m_bDarkSky` в
  ZenKit `World`/`SkyController` нет.
- В `og_world.cpp:1084` есть отдельный обход известной проблемы
  `dragonisland.zen` по триггерам — с небом не связан.
- Старый `engine/` (`engine/world.*`, `engine/app.cpp`) также не содержит
  логики `m_bDarkSky`/`DRAGONISLAND`; sky основан на `skyColorsAt`.

### План правки

1. **Кодовых изменений не делать до визуальной проверки:** в порте нет
   `m_bDarkSky`-флага, который можно было бы «не сбрасывать»; перенос NOP
   бессмысленен.
2. Проверить на 3DS/Azahar Archolos 2.0 мир Вардхала (и `ARCHOLOS_MAINLAND`/
   интерьеры):
   - как выглядит небо/туман/освещение в Legacy-рендере (`drawSky`,
     `skyColorsAt`, `indoor`, `fogColor` из мира/зоны);
   - есть ли в Legacy-пакете/мире 2.0 данные тёмного неба (заголовок мира,
     `SkyCtrl`, зона/фог, `m_bDarkSky` в ZEN), которые сейчас игнорируются.
3. Если Вардхал действительно должен быть тёмным и это подтверждено на
   эталоне ПК, реализовать **явный** признак в профиле мира (например,
   поле/флаг `darkSky` в `World`/`LegacyScene`, вычисляемый из данных мира
   или из имени мира/архипелага для 2.0), и использовать его в
   `drawSky`/`fogColor`/`dayLight` только после подтверждения. Не менять
   рендер для G1/G2/1.2.11. Не копировать NOP-логику из PE.
4. `SkyCtrl`/`World` 2.0 можно использовать как источник параметров, если
   будет найден соответствующий флаг в данных (проверить `new` ZEN
   `VARDHAL`/`DRAGONISLAND` парсером ZenKit/скриптом вне репозитория).

### Риски

- Любое изменение неба/освещения — визуальный регресс для всех миров; не
  трогать без эталонного скриншота/данных.
- На 3DS частота кадров и энергопотребление: новый расчёт неба не должен
  добавлять тяжёлые проходы.
- `DRAGONISLAND`/`OLDWORLD` относятся и к G2; не включать для G2 без
  проверки.

### Тесты

- Визуально: Вардхал/архипелаг 2.0, открытые/интерьерные локации, день/ночь;
  сравнить с ПК-эталоном; G1/G2/1.2.11 небо не изменилось.
- Если добавлен флаг: host/unit проверка выбора `darkSky` по данным мира;
  проверить отсутствие влияния на другие миры.

**Приоритет:** P2 (visual/optional; только после подтверждения).

---

## 10. Add new transformation spells support (секция 41, `ZARCHOLOS.PATCH:789-809`)

### Оригинал

**PATCH / PE.** Пять правок `cmp imm` `0x3A → 0x3C` (расширение диапазона
трансформационных спеллов с `0x2F..0x3A`, т.е. 47..58, до `0x2F..0x3C`,
47..60):

| Адрес | Функция | Что проверяет |
|---|---|---|
| `0x00486A39` | `oCSpell::CastSpecificSpell` | спелл ID в диапазоне transform |
| `0x0043BE81` | `oCTriggerChangeLevel::TriggerTarget` | активный transform-спелл героя при смене уровня |
| `0x00472141` | `oCAIHuman::CheckActiveSpells` | активный transform-спелл (цикл `0x2F..0x3C`, `EndTimedEffect`) |
| `0x00486EE1` | `oCSpell::EndTimedEffect` | завершение transform-эффекта |
| `0x00487328` | `oCSpell::DeleteCaster` | удаление кастера/эффекта transform |

**DAT (`new_GOTHIC.DAT`):**

- Константы: `SPL_TRFDRAGONSNAPPER = 58` (была и в old), `SPL_TRFMEATBUG = 59`
  (была в old), **новая** `SPL_TRFVOLKERDOG = 60`. В old DAT ID 60 —
  `SPL_MASTEROFDISASTER`; `SPL_TRFVOLKERDOG`/`SPELL_LOGIC_TRFDOGGO`/`ITSC_TRFDOBERMAN`
  отсутствуют (проверено по таблице символов). В new DAT `SPL_MASTEROFDISASTER`
  = `126`.
- `SPELL_PROCESSMANA` (`#98757`, `0x4BA30D`) вызывает:
  - `SPELL_LOGIC_TRFSHEEP`..`SPELL_LOGIC_TRFDRAGONSNAPPER` (старые 12),
  - `SPELL_LOGIC_TRFMEATBUG` (`#75486`, `0x281E4E`) по `SPL_TRFMEATBUG=59`,
  - `SPELL_LOGIC_TRFDOGGO` (`#75489`, `0x281EDF`) по `SPL_TRFVOLKERDOG=60`.
- `SPELL_LOGIC_TRFMEATBUG`: проверяет `SPL_COST_TRFMEATBUG`/`SPL_COST_SCROLL`
  и `NPC_GETACTIVESPELLISSCROLL(SELF)`, списывает ману,
  `SPELL_TRANSFORM_BRINGBACKMANA()`, `FF_APPLYONCEEXTGT(72763, 2000, -1)`
  (`TRANSFORMHPREGEN`), затем `NPC_SETACTIVESPELLINFO(SELF, 84746)` —
  **`MEATBUG_MARVIN`** (prototype index 84746 в new DAT), возвращает
  `SPL_SENDCAST`.
- `SPELL_LOGIC_TRFDOGGO`: аналогично `SPL_COST_TRFDOGGO`, prototype
  `NPC_SETACTIVESPELLINFO(SELF, 84294)` — **`DOBERMAN_MARVIN`** (84294).
- `SPELL_LOGIC_TRFDRAGONSNAPPER` (`#75322`, `0x27DF32`): для игрока
  `NPC_SETACTIVESPELLINFO(SELF, 84303)` — **`DRAGONSNAPPER_MARVIN`** (84303);
  для не-игрока (ветка `!NPC_ISPLAYER`) — `SPL_SENDCAST` без смены
  `spellInfo` (скриптовая ветка квеста/банта).
- `ITSC_TRFDRAGONSNAPPER`, `ITSC_TRFMEATBUG`, `ITSC_TRFDOBERMAN` —
  scroll-предметы (`isSpell()`/`ITM_MULTI`); `VALUE_SC_*`/цены.
- `Spell_Cast_*`/transform-скрипты ищутся в DAT без учёта регистра
  (`DaedalusScript::find_symbol_by_name` приводит к верхнему регистру);
  `SPELL_CAST_TRANSFORM` в new DAT отсутствует — трансформация выполняется
  через `SPELL_PROCESSMANA` → `NPC_SETACTIVESPELLINFO` и `Npc::commitSpell`
  порта, а не через `Spell_Cast_*`.

### Текущее состояние порта

- **PORT.** Трансформация полностью generic:
  - `GameScript::npc_setactivespellinfo` (`gamescript.cpp:3391-3396`) →
    `Npc::setActiveSpellInfo` (`npc.cpp:4761-4763`): просто пишет
    `spellInfo = info`.
  - `Npc::commitSpell` (`npc.cpp:3943-4013`): после каста/`invokeSpell`
    (если G2) и обработки свитка/руны, если `spellInfo!=0 && transformSpl==nullptr`:
    создаёт `TransformBack` (сохраняет `hnpc`, инвентарь, таланты,
    внешность, скелет), `initializeInstanceNpc(hnpc, size_t(spellInfo))`,
    `spellInfo=0`, переносит `hnpc->level`. Прототип берётся по индексу
    символа из VM, поэтому `84746/84294/84303` в new DAT работают без
    жёстких ID.
  - `Npc::tickCast` (`npc.cpp:4667-4766`) вызывает `invokeMana` →
    `Spell_ProcessMana` → `SPELL_PROCESSMANA` → `SPELL_LOGIC_TRF*` →
    `NPC_SETACTIVESPELLINFO`; в `CS_Emit_*`/`CS_Finalize` — `commitSpell`,
    затем `spellInfo=0`.
  - `Npc::transformBack` (`npc.cpp:5225-5235`) восстанавливает `hnpc`,
    визуал/body, закрывает оружие, обновляет инвентарь.
  - `Npc::save/load` (`npc.cpp:294-410`) сохраняет `spellInfo` и
    `transformSpl` (`saveTrState`/`loadTrState`, `npc.cpp:465-486`).
  - `Item::isSpellShoot` (`item.cpp:268-283`) — единственный жёсткий ID:
    `SPL_STORMFIST=47` только для G1; для transform-спеллов используется
    `target_collect_algo` (CASTER), поэтому они не считаются projectile.
  - `SpellDefinitions`/`spellDesc` берут описание по
    `spellFxInstanceNames[spellId]`; в new DAT массив вырос с 107 до 155
    записей, индексы 47..60 = `"Transform"`; `Spell_Cast_Transform` не
    требуется, а `Spell_ProcessMana` вызывает `SPELL_LOGIC_*`.
  - `Npc::isTargetableBySpell`/`C_CanNpcCollideWithSpell` к transform-спеллам
    не привязаны.
- **Потенциальные проблемы порта:**
  1. **`spellInfo` может остаться «залипшим» при отмене каста.** Он
     сбрасывается в `Npc::tickCast` после `commitSpell` (`npc.cpp:4708`) и в
     `commitSpell` (`4011`), но не сбрасывается в `Npc::closeWeapon`
     (`~4380-4410`), при `SPL_SENDSTOP`/`SPL_DONTINVEST` в `tickCast` (ветка
     `endCastSpell` -> `CS_Finalize`, затем `spellInfo=0` только при
     финализации; проверить все early return), `drawSpell`/смене оружия,
     смерти/оглушении. Если трансформационный `SPELL_LOGIC_TRF*` записал
     `spellInfo`, а каст был прерван до `commitSpell`, следующий обычный
     `commitSpell` (или другой спелл) может неожиданно превратить героя.
     Нужно проверить и при необходимости сбрасывать `spellInfo=0` в ветках
     отмены/прерывания каста, **не** сбрасывая его между `invokeMana` и
     `commitSpell` успешного каста.
  2. **Смена уровня/мира.** `GameSession::implChangeWorld` (`gamesession.cpp:
     454-519`) сохраняет героя через `HeroStorage::save` (`Npc::save`,
     включая `transformSpl`) и переносит его в мир, **не завершая
     трансформацию**. Оригинальный `TriggerTarget` (секция 41, `0x43BE81`)
     при смене уровня находит активный transform-спелл 47..60 и вызывает
     `EndTimedEffect`; новый диапазон 0x3C нужен, чтобы VolkerDog тоже
     завершался при переходе. В порте это не реализовано: герой может
     остаться в форме существа в новом мире (и `Npc::load`/визуал могут
     подтянуть трансформированный скелет). Нужно добавить завершение
     трансформации перед `hdata.save`/переносом (см. план).
  3. **`Npc::commitSpell` вызывается для любого спелла, если `spellInfo`
     ненулевой** (в т.ч. от старого/другого спелла); проверка «это
     transform-спелл» отсутствует — она делегирована скрипту
     `NPC_SETACTIVESPELLINFO`. Это нормально для new DAT, но требует
     чистоты `spellInfo`.
  4. **`SPELL_TRANSFORM_BRINGBACKMANA`/`FF_APPLYONCEEXTGT`** — скриптовые
     функции; убедиться, что порт корректно исполняет
     `FF_APPLYONCEEXTGT` (LeGo/DirectMemory) и `TRANSFORMHPREGEN`; если
     `FF_APPLYONCEEXTGT` не реализован/не вызывает цель, это отдельный
     риск (см. `ARCHOLOS2_EXTERNALS_KM_RU.md`), не блокирующий сам
     `NPC_SETACTIVESPELLINFO`.
  5. **Prototype ids:** `initializeInstanceNpc` ищет `vm.find_symbol_by_index(
     uint32_t(instance))` (`gamescript.cpp:843-864`); `84746/84294/84303` —
     валидные instance-символы new DAT; в old DAT индексы другие/некоторые
     отсутствуют, но old-скрипты передают свои индексы, поэтому generic-код
     корректен. Не вводить константы 84746/84294/84303 в C++ — это
     data-driven.

### План правки

1. **Обеспечить чистоту `spellInfo`:**
   - инвариант: `spellInfo` — временный запрос скрипта на превращение
     *текущего каста*; он живёт от `invokeMana` до `commitSpell`/отмены;
   - добавить helper `Npc::clearPendingTransform()` (`spellInfo=0`) и
     вызывать в:
     - `Npc::closeWeapon` при сбросе `currentSpellCast`/`castLevel`;
     - `Npc::drawSpell`/`drawMage` при смене активного заклинания (если
       `castLevel==CS_NoCast` или прерываем каст);
     - `Npc::tickCast` в ветках `SPL_SENDSTOP`/`SPL_DONTINVEST`/ошибки/`
       active==nullptr`/`isDown()` (после `endCastSpell`, когда каст точно
       не будет `commitSpell`);
     - `Npc::onNoHealth`/смерть/`transformBack` (по необходимости; не
       мешать `commitSpell`, если превращение уже произошло);
     - `Npc::load`/`Npc::save` не обнулять сохранённый `spellInfo` до
       `loadTrState` (иначе потеряется ожидание превращения при
       сохранении во время каста — проверить, допустимо ли; `Npc::save`
       пишет `spellInfo`; при загрузке `commitSpell` не вызывается
       автоматически, см. п.2).
   - Не сбрасывать `spellInfo` в `setActiveSpellInfo` (это и есть запись
     скрипта) и между `invokeMana` и `commitSpell` в успешном касте.
   - Проверить `tickCast` после `CS_Emit`: `commitSpell()` вызывается
     условно `if(castLevel!=CS_Finalize)` (строка `4705-4706`); при
     `CS_Finalize` (отмена?) `spellInfo` обнуляется без превращения — это
     правильно для отмены, но убедиться, что `SPL_SENDCAST` всегда ведёт в
     `CS_Cast_*`, а не `CS_Finalize`.
2. **Завершение трансформации при смене мира/уровня (аналог
   `TriggerTarget`):**
   - в `GameSession::implChangeWorld` (`gamesession.cpp:454-480`) до
     `hdata.save(*hero)`:
     ```cpp
     if (auto* pl = wrld->player()) {
       if (pl->isTransformed()) {
         // Archolos 2.0 и классические G2: движок завершает активный
         // transform-спелл при смене уровня (TriggerTarget 0x43BE81).
         // Для 2.0 диапазон 47..60; в порте проверяем наличие transformSpl.
         pl->transformBack();
         // C_CANUNTRANSFORM здесь не должен блокировать смену мира:
         // оригинальный TriggerTarget вызывает EndTimedEffect напрямую;
         // если нужна строгая семантика — уточнить отдельным тестом.
       }
       hdata.save(*pl);
     }
     ```
     Это гарантирует, что сохранение/перенос героя — обычный герой, а в
     новом мире скрипты не увидят форму существа; учитывать, что
     `transformBack()` вызывает `closeWeapon(true)`/обновление инвентаря —
     делать до `hdata.save`. Если для каких-то квестов Archolos 2.0
     превращение должно сохраняться между мирами (проверить скрипты
     `SQ424`/`Q602`/смену уровня), гейтить по `profile==Archolos2` и
     конкретному миру/скрипту; пока факт патча 0x43BE81 говорит о
     завершении.
   - Проверить подобный путь для `GameSession::changeWorld`/`startLoad`
     loading save в форме: при загрузке старого сейва с `transformSpl !=
     nullptr` герой остаётся в форме до ручного `K_ENTER`/callback
     `C_FORCEUNTRANSFORM`/`C_CANUNTRANSFORM`; это ожидаемо (сохранение
     посреди формы). Не вызывать `transformBack` в конструкторе загрузки
     без проверки.
3. **`CastSpecificSpell`/`EndTimedEffect`/`DeleteCaster`:** в порте нет
   аналогичных диапазонов; поэтому не добавлять жёстких `47..60` в C++.
   Если появятся места, где нужно отличить transform-спелл по ID (например,
   логирование/смена уровня/удаление), использовать `Npc::transformSpl !=
   nullptr` или скриптовые константы из VM (`SPL_TRFSHEEP` ..
   `SPL_TRFVOLKERDOG`, с проверкой наличия; для G1/G2/old — свои значения),
   а не литерал 60.
4. **Проверить `Npc::load` для сохранения, сделанного во время каста:**
   `spellInfo` может быть ненулевым; после загрузки `commitSpell` не
   вызывается (каст сброшен), поэтому при необходимости при загрузке
   сбрасывать `spellInfo` (иначе залипнет до следующего спелла). Сейчас
   `Npc::load` читает `spellInfo`; `tickCast`/cast state не сохраняется
   полностью (`currentSpellCast` читается, `castLevel` читается); проверить
   сценарий save/load во время каста трансформации и решить: либо
   завершать/отменять каст при save (сброс `spellInfo`), либо сохранять
   `castLevel` корректно и продолжить. Минимально безопасно: при
   `Npc::load`, если `castLevel==CS_NoCast`/`currentSpellCast==-1`, сбросить
   `spellInfo=0`.
5. **3DS-тесты для каждого спелла:**
   - `SPL_TRFDRAGONSNAPPER` (58, prototype `DRAGONSNAPPER_MARVIN` 84303):
     свиток/руна у игрока; `SPELL_PROCESSMANA` → `spellInfo=84303` →
     `Npc::commitSpell` → `transformSpl`, `hnpc` = дракон-снаппер; вернуть
     форму (ручной `K_ENTER`, `C_FORCEUNTRANSFORM`, окончание эффекта с
     `C_CANUNTRANSFORM`); NPC-каст (не игрок) — не должен превращать
     кастера (ветка `SPL_SENDCAST` без `setActiveSpellInfo`).
   - `SPL_TRFMEATBUG` (59, `MEATBUG_MARVIN` 84746): тот же сценарий; проверить
     `SPELL_LOGIC_TRFMEATBUG` (списание маны/свитка, `FF_APPLYONCEEXTGT`,
     `NPC_SETACTIVESPELLINFO(84746)`, `SPL_SENDCAST`).
   - `SPL_TRFVOLKERDOG` (60, `DOBERMAN_MARVIN` 84294): убедиться, что new DAT
     `SPELL_PROCESSMANA` вызывает `SPELL_LOGIC_TRFDOGGO` (в old DAT ID 60 —
     `SPL_MASTEROFDISASTER`, не transform); проверить, что на old/G2 этот
     ID не трактуется как transform в C++.
   - Для каждого: отмена каста до `commitSpell` не оставляет `spellInfo`;
     повторный каст после отмены не превращает; сохранение/загрузка в форме;
     смена мира; смерть/оглушение; возврат экипировки/инвентаря/уровня
     (`TransformBack::undo`).
   - Host/unit: фиктивный/реальный new DAT: проверить наличие символов
     `SPL_TRF*`, `SPELL_LOGIC_TRFMEATBUG/DOGGO`, prototype indices
     `MEATBUG_MARVIN`/`DOBERMAN_MARVIN`/`DRAGONSNAPPER_MARVIN`; вызов
     `Npc::setActiveSpellInfo` → `commitSpell` на тестовом NPC (если
     возможно) и `transformBack`.
   - 3DS/Azahar (ручной): квесты с новыми свитками (мясной жук, собака
     Волкера, дракон-снаппер), превращение/возврат, переход между локациями,
     сохранение/загрузка.

### Риски

- **Старый DAT/G1/G2:** не хардкодить `SPL_TRFVOLKERDOG`/60 как transform;
  old DAT ID 60 = `SPL_MASTEROFDISASTER`. Generic-путь через
  `NPC_SETACTIVESPELLINFO` безопасен; любые новые проверки — только по
  `transformSpl` или по символам VM.
- **Не сломать существующие 12 трансформаций:** не менять `TransformBack`/
  `undo`, `initializeInstanceNpc`; не сбрасывать `spellInfo` слишком рано
  (до `commitSpell`) и не блокировать `C_FORCEUNTRANSFORM`/`C_CANUNTRANSFORM`
  (callbacks другого субагента).
- **Смена мира:** принудительный `transformBack` может расходиться с
  OpenGothic-поведением для G1/G2; выполнять по профилю/только для
  Archolos 2.0 (или проверить, что в G2 это тоже требовалось оригиналом —
  диапазон 0x2F..0x3A был и в G2), не ломать квесты, где форма должна
  сохраняться при переходе (проверить скрипты).
- **`FF_APPLYONCEEXTGT`/`TRANSFORMHPREGEN`** могут быть no-op в port overlay;
  это не блокирует `setActiveSpellInfo`, но влияет на HP-регенерацию формы;
  проверить логи/поведение.

**Приоритет:** P0/P1 (новые спеллы — часть кампании 2.0; основа уже есть,
критичны `spellInfo`-cleanup и смена мира).

---

## 11. MarkSavesNotCompatible / `SAVE_VERSION=2` / Hardcore save compatibility (секция 42-44, 50-51; `ZARCHOLOS.PATCH:810-841, 876-879`)

### Оригинал и данные

**PATCH.**

- Секция 42 `MarkSavesNotCompatible` (`0x438013`): `m_verName.ToInt()`
  сравнивается с `2` (новый `SAVE_VERSION`); результат `1` при
  несовпадении пишется в `[entry+0xB0]` (`m_notCompatible`), переход
  `0x438422` (пропуск остальной обработки несовместимого слота).
- Секция 43 `DoNotHideSaveInfoWhenNotCompatible`: NOP 10 байт в 5 местах
  (`0x42EB91`, `0x42EFCF`, `0x42F04C`, `0x42F0BE`, `0x42F0DA`) — не скрывать
  информацию о несовместимом слоте.
- Секция 44 `DoNotSetSaveNameToXXXWhenNotCompatible`: NOP 10 байт
  `0x42F698` — не подменять имя слота на `XXX` при несовместимости.
- Секция 51 `SaveSavedatASCII`: `0x6C5875 = 01` — формат архива PC-сохранений;
  у порта свой `Serialize`, не переносить.
- Секция 50 `LowerPrecachingTime` — PC-тайминг предзагрузки, см. §13.
- `KmLib.dll` хук `0x4e0bb0 → 0xd880` (`KMLIB §1.8`): по меню-пункту слота
  (`0x4392E0`) проверяет `m_notCompatible` и подменяет текст слота строкой
  `MENU_TEXT_SAVEGAME_NOT_COMPATIBLE` = `"(incompatible)"` (MENU.DAT i=261).

**DAT.** `new_GOTHIC.DAT`: `SAVE_VERSION = 2` (`#967`, i=967),
`GAME_VERSION = 101`, `GAME_VERSION_NAME = "v2.0"`, `HARDCORE = 0` (const,
`#943`), `INITIALISHARDCORE = 0` (var, `#949`), `INIT_ALWAYS` (`#150824`)
сравнивает `HARDCORE` и `INITIALISHARDCORE` при загрузке и вызывает
`MEM_FATAL`/`RSR` при несовпадении (см. `ARCHOLOS2_KMLIB_PLUGINS_RU.md`
§1.7.2/§1.8). `old_GOTHIC.DAT`: `SAVE_VERSION = 1`, `GAME_VERSION = 23`,
`GAME_VERSION_NAME = "v1.2.11"`, `HARDCORE`/`INITIALISHARDCORE` нет.
**Скриптовый `SAVE_VERSION` (2/1) — это не версия формата файла порта и не
`SaveGameHeader::version` OpenGothic (сейчас 55, `Serialize::Version::
Current`).** Аналогично:
- `engine/game_save.cpp:17` `SAVE_VERSION = 1` — формат legacy-сохранений
  (`state.bin`/`app_saves`), `Game::save` пишет `u32 SAVE_VERSION`, `Game::
  restore` проверяет `in.u32v() != SAVE_VERSION` (`:217`); **не менять** этот
  `SAVE_VERSION` глобально (сломает G1/G2/1.2.11/старые сейвы legacy).
- `engine/saves.h:26-27`: `SAVE_MAGIC = 'G3SV'`, `SAVE_HEADER_VERSION = 1`,
  `SaveHeader` 124 байта + опциональный thumbnail RGB565 160×96
  (`engine/saves.cpp`); это заголовок legacy-слотов (`saves/slotNN.sav`) и
  `state.bin`; не путать с OpenGothic `save_slot_N.sav` (ZIP-архив
  `Serialize`).
- `port/opengothic/3ds/game/gamesession.cpp:133-209`: OpenGothic save/load
  использует `SaveGameHeader` (`third_party/OpenGothic/common/game/
  savegameheader.h`): `version`, `name`, `world`, `pcTime`, `wrldTime`,
  `playTime`, `isGothic2`; `hdr.version = Serialize::Version::Current` (55),
  `hdr.isGothic2 = Gothic::version().game` (1 или 2). Нет полей профиля
  контента/Hardcore.
- `port/opengothic/src/og_runtime.cpp`: `saveSlot` (`1451-1515`) пишет `.tmp`
  и `rename`; `loadSlot` (`1517-1599`) **уже** читает и валидирует
  `SaveGameHeader` до `gothic->clearGame()`/`old.reset()` (`1525-1542`) —
  это хорошая основа; `refreshWorldInfo` (`1376-1394`) кэширует только
  технический/отображаемый мир, не слоты; `menu.draw(..., nullptr)`
  (`1881`, `3154`) **не передаёт `SaveMenuView`/`SaveInfo`** — экраны
  сохранения/загрузки OpenGothic-меню сейчас не показывают слоты;
  `menuInput` (`2406-2463`) маппит слоты 0/1..10 на `save_slot_0.sav`/
  `save_slot_N.sav`.

### План правки (без изменения `SAVE_VERSION=1` legacy)

#### 11.1. Метаданные профиля в OpenGothic-сейве

1. Добавить структуру метаданных (например, в `og_archolos.h` или новый
   `3ds/game/savecompat.h`):
   ```cpp
   struct SaveContentMeta {
     uint32_t magic = 0x4D434733; // 'G3CM'
     uint16_t version = 1;
     uint8_t  profile = 0;        // ContentProfile
     uint8_t  hardcore = 0;       // HARDCORE != 0
     uint8_t  initialHardcore = 0;// INITIALISHARDCORE != 0
     uint16_t gameVersion = 0;    // GAME_VERSION
     uint32_t symbolCount = 0;    // vm.symbols().size()
     uint32_t scriptFingerprint = 0; // опционально: FNV имён/версии
     char     displayWorld[48] = {}; // GETWORLDNAME на момент сохранения
   };
   ```
   Писать как **отдельную запись** ZIP после `header`:
   ```cpp
   fout.setEntry("meta/content");
   fout.write(meta.magic); fout.write(meta.version); ...
   ```
   Это не меняет `SaveGameHeader`/`Serialize::Version` и совместимо со
   старыми читателями OpenGothic (они просто игнорируют лишнюю запись) и со
   старыми сейвами (новый читатель проверяет `fin.setEntry("meta/content")`:
   если записи нет — `hasMeta=false`). Не bump'ать `Serialize::Version::
   Current` без необходимости; `hdr.version` = формат архива, не
   `SAVE_VERSION`.
2. В `GameSession::save` (`gamesession.cpp:195-263`) перед/после header
   заполнять `SaveContentMeta`:
   - `profile` — `detectContentProfile(vm, Gothic::inst().version())`;
   - `gameVersion` — прочитать символ `GAME_VERSION` из VM (fallback 0);
   - `hardcore`/`initialHardcore` — прочитать `HARDCORE` и
     `INITIALISHARDCORE` (если символов нет — 0); для 2.0 `HARDCORE` —
     const, читать через `get_int()`, не писать;
   - `symbolCount` — `vm.symbols().size()`;
   - `displayWorld` — результат `GETWORLDNAME` (если доступен) или
     `wrld->name()`/`cachedWorldDisplay`, чтобы UI слота не зависел от
     текущего состояния `CURRENTMUSICZONE` в момент просмотра списка.
     **Важно:** `GETWORLDNAME` зависит от *текущей* сессии; сохранять
     отображаемое имя в метаданные в момент сохранения, а не вызывать для
     чужого слота позже.
   - `meta` писать после header; `hdr.world` оставить техническим именем
     (`wrld->name()`), как и в callback-документе.
3. При загрузке:
   - `loadSlot` (`og_runtime.cpp:1517-1542`) после чтения `SaveGameHeader`
     прочитать `meta/content` (новая функция `readSaveMeta(path, meta,
     hdr)`; открывать `Tempest::RFile` + `Serialize`, `cs.setEntry("meta/
     content")`; отсутствие/ошибка → `hasMeta=false`);
   - вызывать `checkSaveCompatibility(hdr, hasMeta, meta, currentProfile,
     currentHardcore)` **до** `stopRenderThread`/`presenter.reset`/`clearGame`
     (то есть до освобождения текущей сессии). Если несовместимо — записать
     причину в `menuMessage`/`lastLoadError`, вернуть `false`; текущая игра
     остаётся нетронутой.
   - таблица правил:
     | Условие | Решение |
     |---|---|
     | `!hasMeta` | Если `currentProfile==Archolos2`: `(incompatible: old save without profile)` — отклонять (или только по явному override); если `currentProfile` = Archolos1/G1/G2: legacy-сейв, разрешить при совпадении `hdr.isGothic2` с `currentProfile` (1/2), hardcore не проверять; показывать предупреждение/пометку. |
     | `meta.profile != currentProfile` | `(incompatible: profile 2.0/1.2.11/G1/G2)` — отклонять (например, сейв 1.2.11 в 2.0, 2.0 в 1.2.11, G1↔G2). |
     | `hdr.isGothic2` не соответствует `currentProfile` (1 vs 2) | отклонять. |
     | `currentProfile==Archolos2` и `meta.hardcore != currentHardcore` (или `meta.initialHardcore` vs `currentHardcore`) | `(incompatible: Hardcore)` — отклонять; причина: `INIT_ALWAYS` всё равно `MEM_FATAL`, но мы не должны терять текущую сессию. |
     | `meta.gameVersion != currentGameVersion` при одном профиле | для 2.0: `(incompatible: content version 101 != ...)` или предупреждение (решить политику; для 2.0 разных patch-версий — отклонять/показывать причину, чтобы не загрузить несовместимый скриптовый образ). |
     | `meta.displayWorld`/`hdr.world` отсутствует/пуст | fallback `wrld->name()`/`worldTitle`. |
   - Для Hardcore: `currentHardcore` читать из активного VM (`HARDCORE!=0`), если сессия есть; в `OpenGothicRuntime` сессия создаётся в `start()`, поэтому при показе меню она есть. Если в будущем появится загрузка до сессии — использовать сохранённый/выбранный профиль Hardcore из настроек/меню, не считать «0» заведомо совместимым с Hardcore-сейвом.
   - В legacy-пути (`engine/game_save.cpp`/`engine/saves.*`) `SAVE_VERSION=1`
     **не трогать**. Если нужна метка профиля и для legacy-слотов: добавить
     отдельный trailing-блок/новую версию `SaveHeader` с обратной
     совместимостью (старый reader не должен ломаться), либо хранить
     отдельный sidecar-файл; `SaveHeader::version`/`SAVE_VERSION` не
     менять глобально. Для OpenGothic-слотов достаточно `meta/content`.

#### 11.2. Показ слотов и `(incompatible)` в UI

1. В `OpenGothicRuntime`:
   - добавить `refreshSaveSlots()`: для `slot=0..SAVE_SLOTS` (0 = quick
     `save_slot_0.sav`, 1..10 = `save_slot_N.sav`; `SAVE_AUTO` в
     OpenGothic-меню не поддерживается — пустой/`used=false`) заполнять
     `std::array<g3::SaveInfo, g3::SAVE_ALL> slots`.
   - Для каждого файла: если нет — `used=false`; если есть — прочитать
     `SaveGameHeader` через `RFile`/`Serialize` (без создания
     `GameSession`) и `meta/content`; заполнить `title`, `world` (технический
     мир или display — см. ниже), `day`/`timeOfDay` (из `wrldTime`),
     `chapter` (если есть в `SaveHeader`? сейчас `SaveGameHeader` не содержит
     chapter/playSeconds/thumbnail — в OpenGothic `SaveGameHeader` только
     `playTime`/`wrldTime`/`pcTime`/`isGothic2`; для UI можно использовать
     `playTime`, `wrldTime`, `pcTime`; если нужны chapter/thumb — добавить в
     `meta` или оставить пустыми, не ломая формат), `playSeconds` = `playTime`,
     `savedAt` = mktime(`pcTime`), `readable=true`.
   - Добавить в `g3::SaveInfo` (`engine/saves.h`, только добавлять поля с
     дефолтами, чтобы legacy не сломался) например
     `bool compatible = true; char incompatibleReason[48] = ""; char
     worldDisplay[48] = "";` (или отдельную структуру в port UI, чтобы не
     менять legacy; но `Menu::drawSaves` использует `SaveInfo` — проще
     расширить с дефолтами). `WorldDisplay` можно заполнять из `meta.
     displayWorld`, fallback `worldTitle(technical)`; для старых слотов
     `worldTitle(hdr.world)`.
   - `OpenGothicRuntime::menu.open`/`menuInput`/`render` строить
     `g3::SaveMenuView view{slots.data(), thumb?, false, now}` и передавать в
     `menu.draw(..., &view)` вместо `nullptr` (`og_runtime.cpp:1881, 3154`).
     При выборе слота в `menuInput` для `MENU_LOAD_SLOT`/`MENU_LOAD`:
     проверить `slots[slot].compatible`; если `false` — не вызывать
     `loadSlot`, показать причину (`(incompatible)`/текст) и оставить
     текущую сессию; можно разрешить только по явному подтверждению
     (отдельная кнопка/диалог, если решено). Для `MENU_SAVE_SLOT` —
     `saveSlot` запишет новый `meta`, слот станет совместимым.
   - `Menu::drawSaves` (`engine/menu.cpp:420-530`): для `!info->compatible`
     показывать строку слота красным с `(incompatible)` (или
     локализованным текстом) и причину в панели справа; `DoNotHideSaveInfo`
     из патча 43 — как раз про это: информация о слоте остаётся видимой,
     даже если загрузить нельзя. Не скрывать имя/мир/время.
2. `saveSlot`/`loadSlot`:
   - сохранить существующую валидацию `SaveGameHeader` до `clearGame`
     (`loadSlot:1525-1542`) и добавить в неё `readSaveMeta` +
     `checkSaveCompatibility` **до** любых деструктивных действий;
   - **атомарная запись:** сейчас `saveSlot` делает
     `remove(path); rename(tmp,path)` (`og_runtime.cpp:1489-1496`); если
     `rename` не удался (FAT/3DS), старый рабочий слот уже удалён. Сделать:
     писать `path.tmp`; если `exists(path)` — `rename(path, path.bak)`
     (или копию/резерв), затем `rename(tmp, path)`; при успехе удалить
     `path.bak`; при неудаче восстановить `path.bak -> path` и удалить
     `tmp`; в лог писать причину. Проверить поведение `std::filesystem::
     rename` на `sdmc:`/FAT (не перезаписывает существующий файл).
   - `f.flush()` внутри блока до разрушения `Serialize` не пишет
     central directory; оставить/перенести flush после destructor'а
     `Serialize` (например, использовать `{ Serialize s(f); ... } f.flush();`
     или полагаться на `s` destructor; проверить, что ошибка flush ловится).
   - `refreshWorldInfo`/`loadSlot` не должны вызывать `GETWORLDNAME` для
     чужих слотов; только `meta.displayWorld`/технический мир.
3. `SaveInfo`/`Menu` для legacy-слотов (`engine/app_saves.cpp` +
   `engine/menu.cpp`) остаются совместимыми: новые поля по умолчанию
   `compatible=true`, `worldDisplay=""`; legacy не обязан заполнять
   `meta`/hardcore. Если нужно показывать `(incompatible)` и в legacy-меню,
   использовать те же поля, не меняя `SAVE_VERSION=1`.

### Риски

- Не менять `engine/game_save.cpp` `SAVE_VERSION=1` и `engine/saves.h`
  `SAVE_HEADER_VERSION=1`/`SaveHeader` layout (только добавлять поля в
  `SaveInfo`/отдельные структуры; `SaveHeader` на диске не менять).
- Не менять `SaveGameHeader` поля по порядку/типу для старых слотов; мета —
  отдельная ZIP-запись, игнорируемая старыми читателями.
- Не отвергать старые сейвы в их родном профиле (1.2.11/G1/G2): отсутствие
  `meta` не должно ломать загрузку в старом окружении; в 2.0 —
  консервативно отклонять без явного подтверждения.
- Hardcore: `HARDCORE` — const INT в DAT; читать `get_int()`, писать только
  в `meta` (не пытаться записать const-символ); сравнение `HARDCORE`/
  `INITIALISHARDCORE` дублирует скриптовую проверку `INIT_ALWAYS`, которая
  в порте не прерывает выполнение (`MEM_FATAL` — лог), поэтому нативная
  проверка обязательна.
- `SaveInfo`/`Menu` общие с legacy-движком; добавлять поля и отображение
  так, чтобы legacy-меню не показывало ложное `(incompatible)`.

### Тесты

- Host/unit:
  - записать сейв 2.0 → прочитать `meta/content`: профиль=Archolos2,
    hardcore/initialHardcore, gameVersion=101, symbolCount, displayWorld;
  - старый сейв без `meta` (сгенерировать `GameSession::save` без записи
    meta или удалить запись из ZIP): в профиле 2.0 `checkSaveCompatibility`
    возвращает `false` с причиной; в профиле 1.2.11/G2 — `true` (при
    совпадении `isGothic2`);
  - подмена `meta.profile` (1.2.11/G1/G2) → отказ с причиной; Hardcore 1 vs
    0 → отказ; `hdr.isGothic2` mismatch → отказ;
  - `loadSlot` при несовместимом слоте возвращает `false` **до**
    `clearGame`: проверить, что текущий `GameSession*`/мир/инвентарь не
    изменились;
  - atomic rename: инъекция ошибки `rename(tmp,path)` (mock/readonly/занятый
    файл) → старый `path` восстановлен/не потерян, `tmp` удалён; на
    успешном сохранении старый файл заменён.
  - legacy: `SAVE_VERSION`/`SaveHeader` не изменены; старые `G3SV` файлы
    читаются; `SaveInfo` с новыми полями по умолчанию `compatible=true`.
- 3DS/Azahar (ручной):
  - 2.0: сохранить, выйти/загрузить, увидеть имя мира/время/слот; старый
    слот 1.2.11/2.0-без-меты помечен `(incompatible)` и не загружается
    (или загружается только с явным подтверждением); текущая игра не
    сбрасывается при попытке загрузки несовместимого слота;
  - Hardcore/non-Hardcore: перекрёстная загрузка отклоняется с причиной;
  - 10 циклов save/load, полная SD/ошибка rename, повреждённый заголовок;
  - 1.2.11/G1/G2: старые слоты читаются/перезаписываются, UI не показывает
    ложную несовместимость.

**Приоритет:** P0 (сохранность данных/совместимость; срочно после/вместе с
callback-волной).

---

## 12. Save bad_alloc / память сохранения на 3DS

### Наблюдения и текущее состояние

- **Исторический симптом:** на 3DS/Azahar `quickSave`
  (`save_slot_0.sav`) ранее падал `std::bad_alloc`/ошибкой записи. В
  логах `%TEMP%\savetest-save-*.log`:
  - память перед сохранением: `arena=100139008 used=98512016 free=1626992`,
    `lin≈3.2-3.9 МБ` свободно (примерно 2.5 МБ heap-запаса);
  - `alloc: new fail size=2096354 lin=6061440` → `std::bad_alloc`;
  - `zip linear fail size=2097152 lin=6904704`, `save stream fail
    name=worlds/ARCHOLOS_MAINLAND.ZEN/mobsi/20398/visual size=11651 err=16`
    → `unable to write entry in game archive`.
  Это было до/во время появления текущего облегчённого 3DS-writer'а; в
  `docs/OPENGOTHIC_PORT.md` §10 (`466-479`) отмечено, что на `world.zen`
  `quickSave ok` и загрузка работают с текущим `serialize.cpp`.
- **Текущий `port/opengothic/3ds/game/serialize.cpp`:**
  - на 3DS запись идёт **stored-ZIP** без сжатия: `ZipOut`/`EntryChunks`
    (`20-140`), `Serialize(ODevice&)` (`190-205`) не использует miniz;
  - каждая запись копится в `gEntryChunks` кусками по `32 КБ`
    (`kEntryChunk`, `appendChunk`/`writeBytes`, `20-56, 416-434`), затем
    `closeEntry` считает CRC и пишет local header + данные в `Tempest::
    WFile` (`297-325`); заглавная directory строка (`outFileList`) и
    `ZipOut::cdChunks` копят центральный каталог;
  - `mz3dsAlloc` (`90-120`) при нехватке стандартной кучи пытается
    `linearAlloc` (для чтения miniz), с заголовком-маркером; для записи
    miniz не используется;
  - `Serialize(IDevice&)` (`205-225`) читает архив через miniz
    (`mz_zip_reader_init`), `implSetEntry` (`431-470`) извлекает запись в
    **один непрерывный `std::vector<uint8_t> entryBuf`** размером всей
    записи (`entryBuf.resize(stat.m_uncomp_size)`) — при больших записях
    (`/items`, `/mobsi`, `game/daedalus`) это снова непрерывное
    выделение;
  - `implWrite(Pixmap)` (`550-560`) на 3DS `tmp.reserve(64*1024)`,
    `MemWriter` + `p.save(w, "jpg")`;
  - `GameSession::save` (`gamesession.cpp:195-263`) пишет header, preview,
    session, camera, visited worlds, `wrld->save` (NPCs + items + mobsi +
    triggers + routines), затем `savePerc/saveQuests/saveVar`;
  - `WorldObjects::save` (`worldobjects.cpp:157-200`) сохраняет ~`npcArr`
    NPC; каждый `Npc::save` пишет `/data`, `/visual`, `/inventory`;
    `Pose::save` (`3ds/graphics/mesh/pose.cpp:175-197`) пишет
    фиксированные массивы на `Resources::MAX_NUM_SKELETAL_NODES = 96`:
    `hasSamples` (96 байт) + `base`/`prev` (`AnimationSample` ≈ 28 байт ×
    96 × 2) + `tr` (`Matrix4x4` 64 байта × 96) ≈ **11.6 КБ на каждый
    NPC/Interactive visual** (в логе `size=11651`); для ~2000 NPC это
    ~23 МБ только visual-записей (несмотря на то что у человека ~30
    костей); плюс items/mobsi/скрипты;
  - `GameScript::saveVar` (`gamescript.cpp:911-917, 1045+`) перебирает
    **все** символы (`dat.size()`, в new DAT 239 342, в old 206 712) и для
    каждого пишет тип, имя, count и элементы по одному `write()`; в 2.0
    символов на ~16% больше;
  - `saveSlot` (`og_runtime.cpp:1451-1515`) перед записью: `presenter.
    reset()`, `g3::gfx::releaseDestroyed()`, `legacy->close()` (если
    Legacy), `physic()->releasePhysicsCaches()`; но `Resources` кэши
    (модели/текстуры/анимации) не освобождаются (нельзя звать
    `Resources::unloadAll()` при живой сессии: `Npc::visual` держит
    указатели на `Skeleton`/`ProtoMesh` из кэша);
  - `saveSlot`/`loadSlot` вызываются синхронно из `OpenGothicRuntime`
    (в т.ч. `onSaveGameSignal`/`onLoadGameSignal` привязаны напрямую к
    `Impl`, `og_runtime.cpp:1601-1606, 1976-1977, 2193-2194`); если
    скрипт/сигнал вызван во время исполнения VM, сериализация/уничтожение
    сессии происходит внутри скриптового вызова (реентерабельность/риск
    повреждения состояния). Штатный `quickSave` из main-потока — вне VM,
    но `onSaveGame`/`onLoadGame` стоит развязать в любом случае.
- **Legacy `engine/game_save.cpp`:** `Game::save` использует `ByteSink`
  (`out.u32v(SAVE_VERSION)`, `globals`, `r`/`o` на каждого NPC, `block()`
  копирует/вкладывает), `Game::restore` читает в память; если проблема
  `bad_alloc` воспроизводится и на legacy-пути (state.bin), там тоже есть
  пики/копии и `growTo`/`realloc`. `engine/saves.cpp` пишет header+thumb
  через `FILE*`.

### План правки (минимальные шаги, сначала измерения)

1. **Развязать save/load с VM-тиком и сделать безопасный порядок:**
   - `OpenGothicRuntime::Impl` хранит `pendingSaveSlot/Name` и
     `pendingLoadSlot`; `onSaveGameSignal`/`onLoadGameSignal` только
     записывают запрос (и, если нужно, флаг в `Gothic`/меню); обработка — в
     `OpenGothicRuntime::tick` в начале/конце кадра, когда VM/world/UI не
     исполняют `call_function`, либо через существующий `Gothic::startLoad`
     (но на 3DS учитывать поток и память: текущий синхронный путь
     экономит пиковую память, поэтому кооперативная отложенная обработка
     предпочтительнее фонового потока). `menuInput`/`quickSave` тоже
     переводить на этот путь или оставлять синхронными вне тика.
   - `loadSlot`: проверка совместимости (`§11`) **до** освобождения
     сессии; при любой ошибке текущая сессия остаётся.
   - `saveSlot`: не вызывать из `Npc`/`World` телеметрии внутри скрипта;
     рекурсивный `Serialize` не должен пересекаться с `tick`.
2. **Уменьшить пики записи `Serialize` (3DS):**
   - Добавить небольшой буфер пакетной записи (например, 4-8 КБ) перед
     `appendChunk`: `writeBytes` копит байты в `writeBuf`, сбрасывает в
     `gEntryChunks` при заполнении; это сокращает число мелких `insert`
     вызовов (важно для `saveVar` с сотнями тысяч `write` по 4 байта) и
     фрагментацию.
   - Переиспользовать буферы между сохранениями (static `SaveScratch` с
     `chunks`, `cdChunks`, `writeBuf`, `clear()` без освобождения
     capacity, чтобы не дробить heap повторно), либо пул 32 КБ блоков;
     обязательно очищать в `catch`/деструкторе.
   - **Убрать накопление целой записи** для больших entry: на 3DS writer
     пишет stored-ZIP; можно писать local header с placeholder CRC/размеров,
     затем потоково писать данные в `fout` (CRC32 инкрементально), после
     чего либо `fseek` назад и патчить header, либо использовать ZIP
     data descriptor (general purpose bit 3) и записать реальные размеры в
     central directory. Для этого `Tempest::WFile` на 3DS нужен `seek`
     (`FILE*` уже внутри; добавить метод или отдельный `SaveFileDevice`).
     Тогда `gEntryChunks` не нужен вовсе (или порог: маленькие записи в
     буфер, большие — потоково), пик памяти = 4-32 КБ + central
     directory. Проверить, что полученный ZIP читается miniz (3DS `loadSlot`
     и host `unzip`/OpenGothic).
   - `outFileList`/`cdChunks`: для центрального каталога можно не хранить
     все `cd` строки в памяти? Их объём ~число записей × ~80 байт (для
     2000 NPC × 3 = 6000 записей ~0.5 МБ) — приемлемо, но хранить в одном
     пуле/`std::vector<char>` вместо `vector<vector<uint8_t>>` или писать
     центральный каталог по мере закрытия записей во временный файл/буфер;
     на 3DS это дополнительный резерв.
   - `Pixmap` preview: сейчас `preview` пустой, но `implWrite(Pixmap)` всё
     равно создаёт `tmp` + `MemWriter` + jpeg-энкодер; на 3DS либо писать
     пустую/короткую заглушку без энкодера, либо не писывать preview-запись
     вовсе (UI слотов OpenGothic пока не имеет миниатюр; если понадобятся —
     снимать RGB565 `gfx::captureFrame` и писать raw, без JPEG).
   - `saveVar`: кроме буфера, рано пропускать `generated`/`const`/`member`/
     пустые символы до формирования имени; в `saveSym` для массивов писать
     блоком (`writeBytes` на массив `int/float`), а не поэлементно; на
     2.0 это ускорит и уменьшит число вызовов. Не менять семантику/формат
     (порядок/типы должны совпадать с `loadVar`).
   - **Размер `Pose::save`:** 11.6 КБ на NPC — крупная часть сейва;
     можно уменьшить только с изменением формата (писать реальное
     `numBones`, а не 96, и/или только ненулевые `lay`/bones) и версией
     формата, читаемой портом (не ломая старые сейвы и, желательно, PC
     OpenGothic). Это отдельная оптимизация после потоковой записи; на
     первом шаге не менять ради совместимости. Замерить итоговый размер
     и время на SD для 2.0.
3. **Уменьшить пики загрузки:**
   - `Serialize::implSetEntry` сейчас `entryBuf.resize(stat.m_uncomp_size)`
     — один непрерывный буфер на запись. Для 3DS читать запись потоково:
     - для stored-ZIP (свои сейвы) — читать напрямую из `IDevice`/
       `Tempest::RFile` кусками, `readBytes` отдавать из буфера/файла;
     - для сжатых PC-сейвов — `mz_zip_reader_extract_iter_new`/`read`
       (`MZ_ZIP_FLAG_*`) с фиксированным буфером (например, 64 КБ);
       либо сохранить fallback с `entryBuf` только на host, на 3DS —
       потоковый reader.
     Это уберёт `bad_alloc` на загрузке больших `/items`, `/mobsi`,
     `/game/daedalus` и снизит пик.
   - `implDirectorySize` вызывается для `/npc/` и `/npc_invalid/` и
     перебирает все записи; не аллоцировать `std::vector<char>` на каждую
     запись — переиспользовать буфер имени; в 2.0 записей больше.
   - `loadSlot` уже освобождает старую сессию/ресурсы и `Resources::
     unloadAll()` до создания новой (`og_runtime.cpp:1544-1585`); сохранить
     этот порядок; проверить, что `Resources::unloadAll` вызывается после
     `old.reset()` и до `GameSession(fin)` (сейчас так).
4. **Освобождение кэшей перед сохранением без порчи живой сессии:**
   - Уже делается: `presenter.reset` (кэши презентера), `legacy->close`
     (Legacy мир/текстуры/модели), `gfx::releaseDestroyed`, `releasePhysics
     Caches` (`collisionCache->releaseLoaded`, `vobCollision->releaseKinds`).
   - Дополнительно измерить, сколько занимает `Resources` кэш и что можно
     безопасно освободить: например, `Present`/deferred GPU ресурсы уже;
     `Resources::unloadAll()` **нельзя** звать при живых `Npc::visual`
     (указатели на скелеты/меши). Если нужно, добавить `Resources::
     releaseTransientCaches()` для кэшей, не удерживаемых текущим миром
     (например, звуковые/эффектные/текстурные записи без ссылок), но
     только после аудита владения указателями. На первом шаге достаточно
     потоковой записи и повторного использования буферов.
   - Освободить временные кэши `PortEngine`/`NpcSchedule`/звуковых
     `AsyncSoundFx` (`clearLocalSounds`, `drainWaveCache`) перед save?
     `AsyncSoundFx` кэш WAV ограничен 8 МБ, может занимать heap; проверить
     `sound.sndFxCache`/`sndWavCache` — если 8 МБ живут в heap, перед save
     можно очистить `sndWavCache` (или временно `drainWaveCache(8MB)`),
     но звук после save перезагрузится; измерить. Это не должно ломать
     текущий звук (эффекты загружаются по требованию).
5. **Legacy-сохранение `engine/game_save.cpp` (если тоже актуально):**
   - `ByteSink`/`Game::save` копирует `globals`, на каждого NPC создаёт
     `ByteSink r`, `o`; `ByteSink::block`/`growTo` могут давать пик ~2×.
     Не менять `SAVE_VERSION=1`; если нужно, оптимизировать `ByteSink`
     (резерв по оценке, `realloc` с запасом, переиспользование scratch) и
     не держать одновременно `o`/`r` дольше нужного; вынести временные
     буферы из стека/кучи в переиспользуемые. Проверить, что
     `engine/saves.cpp` header/thumb пишутся атомарно `.tmp`→rename (как в
     OpenGothic).
6. **Инструментарий измерений:** перед/после каждого этапа
   `PortEngine::ogDiagMem` (уже есть в `saveSlot`/`GameSession::save`) +
   `mallinfo`/`linearSpaceFree`, лог размера каждой записи и числа чанков;
   на host — `valgrind`/ASAN/счётчики пиков `Serialize`; на 3DS/Azahar —
   `savetest-save`/`savetest-load` на копии слота и реальная консоль.

### Риски

- Не потерять старые сейвы/совместимость при потоковом ZIP: проверить
  чтение новым/старым OpenGothic и `unzip -t`; при data descriptor
  убедиться, что miniz и стандартные ZIP-ридеры его принимают; при
  `fseek`-патче убедиться, что файл на SD поддерживает seek/перезапись
  (FAT — да, но проверить, что `WFile`/`FILE*` открыт в подходящем
  режиме; `"wb"` поддерживает `fseek`/`fwrite`).
- Не освобождать живые ресурсы (`Resources::unloadAll`/скелеты) до
  конца сохранения; не менять глобальный `SAVE_VERSION` legacy.
- Не делать save/load вложенным в VM-вызов; не запускать фоновый поток
  сохранения без учёта того, что VM/мир продолжают меняться (для 3DS
  предпочтительна кооперативная пауза/очередь, а не гонка с `tick`).
- Память heap/newlib фрагментирована: новые мелкие аллокации могут не
  помочь; предпочтительны переиспользуемые буферы фиксированного размера
  и меньше одновременных копий.

### Тесты

- Host/unit:
  - синтетический сейв с большим числом NPC/предметов/символов (или
    масштабированный тест `Serialize`): проверить, что `gEntryChunks`/peak
    ограничен при потоковой записи, ZIP читается `Serialize` и `unzip`;
  - fail-injection: обрыв записи/ошибка `write`/`fseek` → `saveSlot`
    возвращает false, старый слот цел, `.tmp` удалён;
  - load: извлечение большой записи не требует непрерывного `entryBuf`
    (проверить пик через кастомный аллокатор/лимит), данные совпадают;
  - `GameSession::save` не вызывает сериализацию из середины VM-тика
    (отложенный сигнал).
- 3DS/Azahar:
  - `quickSave`/`quickLoad` на Archolos 2.0 mainland (и island/interior),
    замер `ogDiagMem` до/после, отсутствие `bad_alloc`/`save failed`;
  - 10 циклов save/load, SD full/readonly/rename failure, повреждённый
    слот;
  - при активном Legacy: закрытие/повторное открытие Legacy после save,
    память не растёт от цикла к циклу;
  - сравнить размер сейва/время записи 2.0 vs 1.2.11; проверить, что
    сохранение в форме/во время каста не ломает `spellInfo`/`transformSpl`.

**Приоритет:** P0 (стабильность сохранения на 3DS 2.0; минимальные шаги —
потоковость/буферы + загрузка без больших `entryBuf` + отложенный вызов).

---

## 13. Прочие секции P0/P1 и что не требует логики

### 13.1. `Initial options` (секция 3, строки 22-70)

**Оригинал:** при первом запуске (`@GAME:INTERNAL:initializedMotd != 1`)
пишет дефолты: `subTitles*=1`, `playVideos=1`, `showUnreadDocsIndicator=1`,
`scaleVideos=1`, `animatedWindows=0`, `zHighLightScale=1`,
`soundVolume=0.5`, `speechVolume=0.5`, `musicVolume=0.25`,
`soundSampleRateIndex=1`, `zShowWeaponTrails=0`, `StepBackTurnToEnemy=1`,
`initializedMotd=1`, `HideTitle=1`, `playLogoVideos=0`, а также PC-only
(`OptimizeVB`, `SteamOverlayFix`, `SHW32`, mouse overlay, borderless,
`InteractionCollision`, `FPS_Limit=61` — последний также ограничивается
сверху до 61).

**Порт:** `Gothic` defaults (`gothic.cpp:184-253`) уже задают
`subTitles=1`, `subTitlesPlayer=1`, `scaleVideos=1`, `animatedWindows=1`,
громкости `musicVolume/soundVolume=0.5`, `enableMouse`, `useGothic1Controls`
и т.д. Нет дефолтов `playVideos`, `subTitlesNoise`, `subTitlesAmbient`,
`showUnreadDocsIndicator`, `zShowWeaponTrails`, `StepBackTurnToEnemy`,
`playLogoVideos`, `HideTitle`, `speechVolume`, `musicVolume=0.25`,
`soundSampleRateIndex`. `settingsGetI` для отсутствующих = 0, поэтому
например `playVideos` может читаться как 0 там, где KmLib/видео ожидает 1;
`GETWORLDNAME`/UI и видео-пайплайн 2.0 стоит проверить.

**План:** не копировать Windows-флаги. Для 3DS добавить портовые дефолты
(через настройки порта/overlay `Gothic` defaults или проверку в местах
чтения): `playVideos=1` (если поддержано видео), `speechVolume=0.5`,
`musicVolume=0.25`, `subTitlesNoise/Ambient=1`,
`showUnreadDocsIndicator=1` (если UI журнала/инвентаря 2.0 реализует),
`zShowWeaponTrails=0` (если презентер использует trails),
`StepBackTurnToEnemy=1`, `playLogoVideos=0`, `HideTitle=1`. Не записывать
их в пользовательский INI принудительно; first-run флаг
`initializedMotd` можно эмулировать в настройках порта, но не перетирать
существующие значения. Проверить `playVideos`/субтитры/громкости в
2.0-меню/видео. **Приоритет:** P1/P2 (UI/настройки; см. также
`ARCHOLOS2_KMLIB_PLUGINS_RU.md` §1.7/2.4).

### 13.2. `Separate menu for ingame` / `MENU_GAME`, `NoUpperMenu`,
`NoMenuArgumentNotExitGameOnOpeningMenuIngame` (секции 7, 8, 48; строки
203-213, 864-867)

**PATCH:** `MENU_GAME` подменяет строку ingame-меню; `NoUpperMenu` NOP;
`NoMenuArgumentNotExitGameOnOpeningMenuIngame` NOP 12 байт.
**PORT:** собственное меню `g3::Menu` (`engine/menu.cpp`) с `PAGE_MAIN`/
`PAGE_SAVE`/`PAGE_LOAD`/настройками; `OpenGothicRuntime::openMenu`
(`og_runtime.cpp:2392-2403`) открывает меню и не завершает игру;
`menuInput` закрывает/возвращает в игру. Верхнего меню `zCMenu` нет.
Проверить, что открытие ingame-меню не вызывает `exitSession`/выход из
игры и что главное/ingame меню разделены (если нужно — просто не
показывать пункты старта новой игры в ingame-меню; сейчас `Menu::PAGE_MAIN`
один и тот же, при открытии из игры `openMenu()` — проверьте, нет ли
пункта `New game`, который мог бы перезапустить/выйти). **Приоритет:** P2
(UI; логика выхода уже безопасна).

### 13.3. `LowerPrecachingTime` (секция 50, строки 872-875)

**PATCH:** `0x6C873F = '7C 15 83 00'` меняет операнд `fcomp [0x8399F8]` на
`0x83157C` — тайминг предзагрузки PC-рендера (`LowerPrecachingTime`).
**PORT:** аналогичной константы/таймера в `og_runtime`/`og_legacy` нет;
`LegacyScene::preload` (`og_legacy.cpp:532-542`) вызывает
`World::preload` с бюджетом чанков из `engine/world`/`Settings`;
`main.cpp` настраивает `memoryBudget`/`memoryReserve` (`1017-1019`).
**План:** не переносить PC-константу; при медленной загрузке 2.0
настроить `preload`/бюджет/`detailScale` отдельно и замерить (см.
`PLAN_archolos_runtime_RU.md`). **Приоритет:** P2/no-op.

### 13.4. `Set new progress bar` (секция 6), `NoNutritionValueForPreviewBar`
(секция 20), `ChangeAppName`/`ChangeAppIcon` (45/46),
`DisableMenuShowOriginalVersion` (47), `DisableSplashScreenOnStartup` (49)

UI/PC-only; в 3DS-порте нет `zCView`/`oCViewProgressBar`/preview bar/
Windows-окна/иконки/сплэша. При необходимости отдельно проверить
отображение версии `v2.0` (`GAME_VERSION_NAME`), прогресса загрузки
(`PortUi`/`Gothic::setLoadingProgress`) и заставок; логику `ZARCHOLOS.PATCH`
не переносить. **Приоритет:** P2/no-op.

### 13.5. `Force save directory` (11), `Force no res thread` (12), `Force no
critical sections for VDFS` (13), `Replace 16 BPP with 32 BPP` (14), PC-only
утечки/лимиты частиц (22-25, 16), `SaveSavedatASCII` (51)

PC-only/Windows/VDFS/D3D/GDI. В порте свои VFS/потоки/рендер/формат
сохранений; не переносить. `SaveSavedatASCII` относится к PC-архиву
`SAVEDAT.SAV`, не к ZIP-сейву порта. **Приоритет:** no-op.

### 13.6. `StripB42B` (секция 10, строки 241-244)

**PATCH:** `JMP(0x43437D, 0x4343F7)`; **PE** контекст — цикл по связанному
списку (`zCListSort::next`/`data`) и вызовы `0x7D0A3A`, `0x6CBF60`,
`0x57DC30` в `oCGameManager`-подобном коде загрузки/инициализации. Точный
смысл (обход инициализации/списка) не доказан; в порте другого кода нет.
**План:** не переносить без воспроизведения проблемы; **P2/optional**.

### 13.7. Порядок работ и зависимости

1. **После завершения callback-субагента (не мешать ему):**
   - **P0/P1 сразу:** §11 (meta-профиль/Hardcore + отказ до `clearGame` +
     список слотов/пункт `(incompatible)` + атомарный rename), §12
     (отложенный save/load вне VM, потоковая запись/чтение ZIP, буферы,
     замеры), §10 (cleanup `spellInfo`, завершение трансформации при смене
     мира, тесты новых 59/60).
   - **P0/P1 затем:** §6 (MagicFocusSwitchFix: фильтр в `testObj`/
     `validateFocus`/ручных циклах 3DS, аккуратно вторым фильтром к
     `C_CANFOCUSNPC`), §3 (трансформированный игрок — фильтр цели
     монстров, гейт 2.0), §1 (NoStepBackTurnToEnemy, default 1 из INI).
   - **P2/проверка:** §2 (EV_Dodge уже эквивалентен), §4 (mover sound —
     минимальный фикс `Sound::setPosition`/обновление VOB-звука; water —
     проверить имена/кэш), §5 (waynet — не менять `pos`, проверить
     `groundPos`), §7 (dead NPC — проверить `resetPositionToTA`), §8
     (PlayAni — проверить edge case `BS_NONE`/face), §9 (Vardhal sky —
     только после визуального подтверждения), §13 (дефолты/UI/no-op).
2. **Взаимодействие с callback-волной:**
   - `WorldObjects::testObj`/`World::validateFocus`/`og_runtime.cpp`
     `pickTarget/switchTarget/updateTargetLock` уже получают вызов
     `archolosCanFocusNpc`; встраивать `isValidSpellTargetForPlayer`
     **рядом** с ним (до/после по производительности, оба true), не
     удаляя и не дублируя проверку `C_CANFOCUSNPC`;
   - `Npc::tick` для игрока уже вызывает `C_CANUNTRANSFORM`/
     `C_FORCEUNTRANSFORM`; добавлять `transformBack` при смене мира/
     cleanup `spellInfo` так, чтобы не конфликтовать с этими вызовами и
     не вызывать callback повторно;
   - `ArcholosCompat`/`ContentProfile`: расширять `og_archolos` или
     добавить отдельный helper, но не хранить указатели на символы вне
     сессии; все новые 2.0-only проверки использовать через
     feature-detect/профиль.

---

## 14. Сводка приоритетов и рисков

| Тема | Секция | Приоритет | Основной риск/зависимость |
|---|---:|---|---|
| Save meta/profile/Hardcore + отказ до `clearGame` + UI + atomic rename | 42-44, 50-51 (§11) | **P0** | потеря слота/загрузка несовместимого сейва; shared `engine` UI/saves; зависит от `GETWORLDNAME` (callback) |
| Save bad_alloc/память/потоковость | §12 | **P0** | `std::bad_alloc`/write fail на 3DS; ZIP-совместимость; VM-реентерабельность |
| MagicFocusSwitchFix | 31 (§6) | **P0/P1** | фильтр спелла + `C_CANFOCUSNPC`, производительность VM, 3DS ручные циклы |
| Новые transform-спеллы 58/59/60, смена мира, cleanup | 41 (§10) | **P0/P1** | `spellInfo`/старый DAT ID 60; `TriggerTarget`; зависит от callback-untransform |
| Монстры не атакуют превращённого игрока | 17 (§3) | **P1** | квесты превращения; не задеть обычные бои; гейт 2.0 |
| NoStepBackTurnToEnemy | 9 (§1) | **P1** | default INI=1; не блокировать обычный бой; игрок vs NPC |
| `Initial options` / меню / `MENU_GAME` | 3, 7, 8, 48 (§13) | **P1/P2** | только портовые настройки/UI; не трогать Windows-флаги |
| EV_Dodge | 15 (§2) | P2 | уже эквивалентно; не сломать обычный strafe |
| Mover sound / water footsteps | 18-19 (§4) | P2 | `Sound::setPosition`/VOB-звук; water-кэш/имена звуков; 3DS 2D |
| DisableWaynetCorrectHeight | 21 (§5) | P2 | `pos` уже не меняется; проверить `groundPos`/старт на корабле |
| Dead NPC dragon check | 38 (§7) | P2 | проверить `resetPositionToTA`, не удалять квестовые трупы |
| PlayAni no anim / face | 39 (§8) | P2 | уже корректно; проверить `BS_NONE` и face-анимацию |
| Vardhal dark sky | 40 (§9) | P2 | нет `m_bDarkSky` в порте; только после визуального подтверждения |
| LowerPrecachingTime / прочие PC-only | 50, 16, 22-25, 51, 10 и др. | P2/NO-OP | не переносить без доказанной необходимости |

### Топ-5 самых важных/рискованных пунктов

1. **Совместимость/сохранность сейвов (§11):** отдельная `meta/content`-запись,
   профиль 2.0/1.2.11/G1/G2, Hardcore-флаг, проверка до освобождения сессии,
   атомарная замена слота. Ошибка здесь = потеря сейвов/загрузка чужого мира.
2. **Память сохранения/загрузки на 3DS (§12):** большие `entryBuf` и
   накопление записей/`saveVar` на 239k символов; нужны потоковый stored-ZIP
   writer/reader, переиспользуемые буферы, отложенный save/load и замеры
   после каждого шага.
3. **MagicFocusSwitchFix + `C_CANFOCUSNPC` (§6):** два фильтра (тип/валидность
   спелла и скриптовый callback) в горячем поиске фокуса; легко сломать
   обычный фокус/лук/меню или получить просадку VM на 3DS.
4. **Transform-спеллы 58/59/60 (§10):** generic-механика уже есть, но
   «залипший» `spellInfo` при отмене каста и отсутствие завершения формы при
   смене мира могут ломать квесты; old DAT ID 60 — другой спелл.
5. **Монстры vs превращённый игрок (§3) + NoStepBack/EV_Dodge (§1-2):**
   изменения боевого AI/поворота требуют аккуратного гейта по профилю 2.0,
   чтобы не задеть G1/G2/1.2.11 и обычные бои.

### Что можно реализовать сразу после завершения callback-субагента

1. `ContentProfile`/`SaveContentMeta` + запись/чтение `meta/content` +
   `checkSaveCompatibility` в `loadSlot` до `clearGame`; `SaveInfo`/`Menu`
   отображение `(incompatible)`/причины; список слотов в
   `OpenGothicRuntime` (`SaveMenuView` вместо `nullptr`); атомарный rename
   (без ожидания других тем).
2. Минимальные правки памяти: отложенные `pendingSave/pendingLoad` вместо
   прямого вызова из сигнала, пакетный буфер в `Serialize::writeBytes`,
   переиспользование `EntryChunks`/`ZipOut`, потоковое чтение больших
   записей (stored ZIP) и отказ от `entryBuf` для больших entry; затем
   замеры на Azahar/3DS.
3. `MagicFocusSwitchFix`: `isValidSpellTargetForPlayer` (C++
   `isTargetableBySpell` + `canNpcCollideWithSpell` под профилем 2.0) в
   `testObj`/`validateFocus`/`pickTarget`/`switchTarget`/`updateTargetLock`
   рядом с `archolosCanFocusNpc`.
4. `PlayAni no ani` (проверочный тест + опциональный ранний guard) и
   `Water footsteps` (тест/проверка имён звуков) — почти без кода.
5. `NoStepBackTurnToEnemy` (парсер INI с default 1 + гейт доворота при
   `MoveBack`) — небольшой изолированный патч после callback-волны.

---

## 15. Быстрые ссылки на исходники (только чтение)

- `docs/ARCHOLOS2_CALLBACKS_RU.md` — §2.7 `C_CANFOCUSNPC`, §2.8
  `C_SHOWFOCUSBAR`, §2.9/2.10 transform callbacks, §2.13
  `ARCHOLOSPATCHESAPPLIED`, §3 таблица 53 секций, §5 интеграция.
- `docs/ARCHOLOS2_KMLIB_PLUGINS_RU.md` — §1.7 Hardcore, §1.8 save
  compatibility (`SAVE_VERSION`, `MarkSavesNotCompatible`, KmLib hook
  `(incompatible)`), §2.4 `MEM_*`/`STARTUP_GLOBAL`.
- `port/opengothic/src/og_archolos.{h,cpp}` — `ArcholosCompat`, session
  map, callbacks (расширять профилем/метаданными по согласованию).
- `port/opengothic/src/og_runtime.cpp` — `refreshWorldInfo` (1376-1394),
  `slotPath` (1396-1408), `openLegacyForWorld` (1417-1449), `saveSlot`
  (1451-1515), `loadSlot` (1517-1599), `onSave/onLoadGameSignal`
  (1601-1606), `pickTarget/switchTarget/toggleTargetLock/updateTargetLock`
  (1085-1204), menu draw (1881/3154), `menuInput` (2406-2463), start
  session (2239-2247).
- `port/opengothic/3ds/game/gamesession.cpp` — ctors/load (133-190),
  `save` (195-263), `tick` (349-405), `implChangeWorld` (454-519).
- `port/opengothic/3ds/game/gamescript.cpp` — ctor/dtor (216-252),
  `saveQuests/saveVar/savePerc` (889-1020), `saveSym` (1045+), `invokeMana/
  invokeSpell` (1557-1601), `canNpcCollideWithSpell` (1628-1643),
  `mdl_startfaceani` (2475-2488), `npc_setactivespellinfo` (3391-3396),
  `npc_playani` (3273-3277).
- `port/opengothic/3ds/game/serialize.cpp` — 3DS stored-ZIP writer
  (20-140, 190-330, 416-434), reader/implSetEntry (205-225, 431-470),
  Pixmap (550-560).
- `port/opengothic/3ds/world/objects/npc.cpp` — `TransformBack` (167-250),
  save/load (294-410), `resetPositionToTA` (681-733), `playAnimByName`/
  `setAnim` (1183-1200), `implTurnToFai` (1581-1609), `implAttack`
  (1755-2082), `updateNearestEnemy` (2378-2405), `tick` (2775-3000,
  2931-2934), `AI_Dodge` (3459-3466), `emitSoundGround` (3886-3890),
  `isTargetableBySpell` (3918-3941), `commitSpell` (3943-4013), `tickCast`
  (4667-4766), `setActiveSpellInfo` (4761-4763), `transformBack`
  (5225-5235).
- `port/opengothic/3ds/world/objects/interactive.cpp` — `save/load/tick/
  emitSoundEffect`; `vob.cpp` — `recalculateTransform` (108-152);
  `waymatrix.cpp` — `buildIndex` (128-230), `adjustWaypoints` (461-505).
- `port/opengothic/3ds/graphics/mdlvisual.cpp` — `startAnimAndGet`
  (626-642), `MoveBack` mapping (685-787), `startFaceAnim` (988-994);
  `3ds/graphics/mesh/pose.cpp` — `startAnim` (296-354), `save/load`
  (175-248); `3ds/graphics/mesh/animation.cpp` — `processSfx` (678-703),
  `groundSounds` (774).
- `port/opengothic/3ds/game/movealgo.cpp` — `waterRay` (1261-1274),
  `groundMaterial` (1319-1323); `3ds/physics/dynamicworld.cpp` —
  `waterRay` (2150-2167); `src/og_collision.cpp` — `waterSurface`
  (2434+).
- `port/opengothic/3ds/world/worldobjects.cpp` — load/save (99-200),
  `removeNpc` (788-798), `insertPlayer` (750-790), `resetPositionToTA`
  (1486-1524), `testObj` (1608-1647).
- `port/opengothic/src/og_world.cpp` — `validateFocus` (971-980),
  `findFocus` (982-1034), `testFocusNpc` (1042-1050), `searchPolicy`
  (1452-1481), `addSound` (1400-1445).
- `port/opengothic/3ds/world/worldobjects.h`; `3ds/world/waymatrix.h`;
  `third_party/OpenGothic/common/world/waypoint.cpp`; `common/world/
  worldsound.{h,cpp}`; `common/world/objects/sound.{h,cpp}`; `common/world/
  triggers/movetrigger.{h,cpp}`; `common/graphics/material.cpp`;
  `common/game/playercontrol.cpp` (moveFocus 372-410, tickMove 560-960,
  processAutoRotate 1091-1106, K_ENTER 723-725); `common/game/fightalgo.*`;
  `common/world/world.cpp` (`findFocus` 430-500, `searchPolicy` 900-930).
- `third_party/OpenGothic/common/game/serialize.h` (`Version::Current=55`,
  `MinVersion=36`), `savegameheader.{h,cpp}`, `gothic.cpp` (settings 787-835,
  save/load 630-636, defaults 184-253).
- `engine/game_save.cpp` (`SAVE_VERSION=1` 17, save 61, restore 217);
  `engine/saves.h`/`saves.cpp` (`SaveHeader`, `SAVE_HEADER_VERSION=1`);
  `engine/menu.{h,cpp}` (`SaveMenuView`, `drawSaves` 450-530);
  `engine/app_saves.cpp`; `engine/world.h` (`indoor()` 309, `preload`
  223); `engine/world.cpp` (`preload` 1561+).
- `port/opengothic/src/og_legacy.cpp` — `preload` (532-542), `drawSky`
  (564-574); `src/tempest_port_backend.cpp` — `SoundEffect::setPosition`
  (1626-1627); `platform/3ds/audio_3ds.cpp` (2D-микшер).
- `docs/OPENGOTHIC_PORT.md` §10 (466-488); `docs/HANDOFF_saves_fix188.md`;
  `%TEMP%\ZARCHOLOS.PATCH`, `new_GOTHIC.DAT`, `old_GOTHIC.DAT`,
  `savetest-save-*.log`, `savetest-load-*.log`.
