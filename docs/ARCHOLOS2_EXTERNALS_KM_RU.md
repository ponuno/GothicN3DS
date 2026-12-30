# Archolos 2.0: аудит 13 внешних функций движка и статический анализ KmLib / плагинов

Дата: 2026-12-21. Рабочая копия: `C:\gothic3ds` (без изменений кода и данных; документ — единственный новый файл репозитория).

## 0. Область, источники и методика

**Цель.** Понять, что именно изменилось в скриптовом слое Archolos 2.0 относительно старой версии по 13 выбранным внешним функциям движка, как они сейчас обрабатываются в порте (`port/opengothic`), в старом движке (`engine/`) и в бейкере (`tools/bake`), а также что делает `KmLib.dll` и плагины из `KM_Plugins.mod`, чтобы спланировать портирование на New 3DS.

**Что проанализировано (только чтение):**

- `GOTHIC.DAT` новой версии (`...\TheChroniclesOfMyrtana\...` — распакован в temp как `new_GOTHIC.DAT`) и старой (`E:\TheChroniclesOfMyrtana` → `old_GOTHIC.DAT`).
- `KmLib.dll` новой версии (`C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana\system\KmLib.dll`, 123 392 байта, sha256 `a54c55211606c1dd405e894039c2122f64087f21420600e696695c376aa36eb3`, timestamp 2026-12-17T23:48:43Z) и старой (`E:\TheChroniclesOfMyrtana\system\KmLib.dll`, 275 968 байт, sha256 `85f2…`, timestamp 2023-07-05T…Z).
- `KM_Plugins.mod` (`SYSTEM/AUTORUN/*.dll`: `GOTHICENGINEIMPROVELOADSPEED.DLL`, `ZCREDITS.DLL`, `ZLOCALIZEDLOGENTRIES.DLL`, `ZVIDEOSUBTITLES.DLL`), `KM_Credits.mod` (`CREDITS.STXT`, `CREDITSMODOFTHEDECADE.STXT`), `KM_Videos.mod` (`INTROKM.BIK/SRT`, `OUTROKM.BIK/SRT`), `Union.vdf` (распакованные `.D`-исходники).
- Код порта: `port/opengothic/3ds/game/gamescript.cpp`, `port/opengothic/src/og_script.cpp`, `port/opengothic/3ds/world/objects/npc.cpp`, `port/opengothic/3ds/graphics/mdlvisual.cpp`, `port/opengothic/3ds/world/worldobjects.cpp`, `port/opengothic/src/tempest_port_backend.cpp`, `port/opengothic/3ds/game/compatibility/*`.
- Старый движок: `engine/npc_extra.cpp`, `engine/npc_ai.cpp`, `engine/npc_items.cpp`, `engine/sound.cpp`, `engine/app.cpp`, `engine/game.cpp`, `engine/npc_fight.cpp`, `engine/ikarus.cpp`.
- Эталон: `third_party/OpenGothic` (не изменялся), бейкер: `tools/bake/populate.cpp`, `tools/bake/script_check.cpp`, `tools/bake/synth_script.cpp`.
- `ZARCHOLOS.PATCH` (772 строки, копия в temp).

**Методика.** DAT разобран собственным Python-парсером в temp (`audit_full.py`): Daedalus v50; в новом DAT 239 342 символа, 317 externals, 11 154 187 байт кода; в старом — 206 712 символов, 317 externals, 6 728 173 байт кода. Сигнатуры и индексы externals совпадают. Частоты вызовов считаются по инструкции `OP_BE` (вызов по индексу external), а не по `OP_PUSHI` (литералы не являются ссылками на символы). Ссылки на значения символов (`PUSHV`/`VI`/`VV`/`GMOVI`) для всех 13 функций = 0: они вызываются только как функции, не как значения. `KmLib.dll` и плагины разбирались статически (`pefile` + `capstone`: экспорты, импорты, строки `.rdata/.data`, xrefs, дизассемблирование). **DLL не запускались.**

Обозначения: **Факт** — подтверждено чтением кода/данных/дизассемблера; **Гипотеза** — вывод по косвенным признакам, требует проверки.

---

## 1. Сводная матрица 13 функций

| Функция | Сигнатура (old = new) | Вызовов new / old | Различных вызывающих (new) | Статус в порте (`port/opengothic`) | Статус в старом `engine/` | Бейкер (`tools/bake`) |
|---|---|---|---|---|---|---|
| `FLOATTOSTRING` | `STRING(FLOAT)` | 2 / 2 | 2 (`TOSTRINGF`, `SBFLT`) | `og_script.cpp:145` — `std::to_string` (6 знаков после точки) | `npc_extra.cpp:66–69` — `snprintf("%g")` | не реализована |
| `SND_PLAY` | `VOID(STRING)` | 772 / 564 | 605 | `gamescript.cpp:3847` → `emitGlobalSound`, отсечка при `aiProcessPolicy >= AiFar2` | `sound.cpp:909` → `Sound::play(name, nullptr)` | не реализована |
| `SND_PLAY3D` | `VOID(INST, STRING)` | 55 / 19 | 29 | `gamescript.cpp:3853` → `WorldSound::T_3D` по `centerPosition()`, но в 3DS-бэкенде позиционирование — no-op | `sound.cpp:913` + `App::soundLocate` (`app.cpp:2570`) | не реализована |
| `AI_WAITTILLEND` | `VOID(INST, INST)` | 3128 / 1577 | 1192 | `gamescript.cpp:554–560` → `Npc::aiWaitTillEnd` (`npc.cpp:4087–4098`) — fence+wait в AI-очереди | `npc_ai.cpp:1702` + `NPC_ACT_WAIT_END` | не реализована |
| `AI_AIMAT` | `VOID(INST, INST)` | 25 / 10 | 19 | `gamescript.cpp:569–575` — только `npc->setTarget(other)`, без очереди и поворота | `npc_ai.cpp:1676` — ставит `NPC_ACT_TURN_NPC` в очередь | не реализована |
| `AI_SHOOTAT` | `VOID(INST, INST)` | 18 / 10 | 15 | `gamescript.cpp:578–586` — синхронно `setTarget` + `shootBow(nullptr)` | `npc_ai.cpp:1688` — очередь `NPC_ACT_TURN_NPC` + `NPC_ACT_SHOOT` | не реализована |
| `AI_DROPITEM` | `VOID(INST, INT)` | 7 / 3 | 6 | `gamescript.cpp:561–566` → `Npc::dropItem(itemId, 1)` (`npc.cpp:4206–4233`) | `npc_extra.cpp:99` — inert (ничего не делает) | не реализована |
| `AI_SND_PLAY` | `VOID(INST, STRING)` | 22 / 5 | 16 | отсутствует | отсутствует | не реализована |
| `AI_SND_PLAY3D` | `VOID(INST, INST, STRING)` | 12 / 0 | 8 | отсутствует | отсутствует | не реализована |
| `MDL_STARTFACEANI` | `VOID(INST, STRING, FLOAT, FLOAT)` | 116 / 65 | 71 | `gamescript.cpp:2419–2423` → `startFaceAnim`; `-1.0` превращается в огромный `uint64_t` | `npc_extra.cpp:95` — inert | не реализована |
| `WLD_INSERTOBJECT` | `VOID(STRING, STRING)` | 2 / 2 | 2 (только Ikarus) | не зарегистрирована | `npc_extra.cpp:106` — inert | не реализована |
| `WLD_REMOVEITEM` | `INT(INST)` | 212 / 12 | 65 | `gamescript.cpp:593–600` → `findItem` (assert `user_ptr`), `world().removeItem(*itm)`, возврат 1 | `npc_items.cpp:446–450` — только `_heldLoot`, возврат 1/0 | не реализована |
| `NPC_CANSEESOURCE` | `INT(INST)` | 1 / 1 | 1 (`B_ASSESSQUIETSOUND`) | `gamescript.cpp:3254–3259` → `Npc::canSeeSource()` (`npc.cpp:5304–5312`) | `npc_extra.cpp:59–62` — по `actor->other` и `sees(*a, other, true)` | не реализована |

**Ключевой факт по бейкеру.** Ни одна из 13 функций не реализована в `tools/bake`: имён нет ни в `populate.cpp`, ни в `script_check.cpp`. `tools/bake/populate.cpp` запускает скрипты через legacy-VM и печатает несвязанные externals в отчётах `life:` (ок. строк 925–934) и `dialogue:` (ок. строк 1020–1023), а также в `start-up` (ок. строк 718–775, «engine functions … do nothing yet»). Несвязанный external в VM возвращает 0 / пустую строку. `tools/bake/script_check.cpp` (строки 252–291) реализует для сверки с ZenKit лишь часть externals: `WLD_INSERTNPC`, `HLP_GETNPC`, `HLP_GETINSTANCEID`, `HLP_ISVALIDNPC`, `HLP_ISVALIDITEM`, `NPC_ISPLAYER`, `HLP_RANDOM`, `HLP_STRCMP`, `CONCATSTRINGS`, `INTTOSTRING`, `INTTOFLOAT`, `FLOATTOINT`. В `tools/bake/synth_script.cpp` (строки 408–409, 1269, 1273) есть только синтетические заглушки `Snd_Play`/`Snd_Play3D` для генерации тестовых данных — это не реализация.

**Важное следствие для бейкера.** Если бейкер исполняет `INIT_MOD`/`INIT_GLOBAL`/`INIT_ALWAYS`, то вызовы `INIT_KMLIB`, `KMLIB_INITIALIZEMENU`, `GAMESERVICES_*`, `MUSIC_OVERRIDETRACK` и т. п. там также не связаны и молча деградируют до 0. Проверить, доходит ли legacy-VM бейкера до этих функций и не падает ли на `ARCHOLOSPATCHESAPPLIED == 0` → `MEM_FATAL(ERROR_UNION)` (см. § 6.6).

---

## 2. Детальный разбор 13 функций

### 2.1. `FLOATTOSTRING` — `STRING(FLOAT)`

- **Факт (DAT).** new 2 вызова / old 2; 2 вызывающих в обоих: `TOSTRINGF` (fi[1] стр. 387) и `SBFLT` (стр. 202). Сами обёртки вызываются редко: new 3/0, old 2/0.
- **Факт (порт).** `port/opengothic/src/og_script.cpp:145` регистрирует `floattostring` как `std::to_string(f)` (фиксированные 6 знаков после точки, локаль C). В эталоне `third_party/OpenGothic/common/gothic.cpp:950, 1001–1003` — то же самое (`std::to_string`).
- **Факт (старый движок).** `engine/npc_extra.cpp:66–69` — `snprintf(buf, 32, "%g", double(f))` (кратчайшая запись, без хвостовых нулей).
- **Риск.** Семантика форматирования различается: `1.0` → `"1.000000"` в порте против `"1"` в старом движке; для больших/малых чисел `%g` может дать экспоненту, `std::to_string` — фиксированную запись. Если результат где-то сравнивается со строкой или используется для парсинга/логов, возможны расхождения. Рекомендация: для совместимости со старым движком/оригиналом (Gothic использует `%g`-подобное форматирование) реализовать `%g`; для эталона OpenGothic — оставить `std::to_string`. Проверить, где `TOSTRINGF`/`SBFLT` используются в новом DAT (в т. ч. в Ikarus/логах).

### 2.2. `SND_PLAY` — `VOID(STRING)`

- **Факт (DAT).** new 772 / old 564, 605 вызывающих. Примеры: `AI_GIVEPLAYERXP` (стр. 118) — `"LEVELUP"`; `ARAXOS_FASTTRAVEL` (стр. 399) — `"ARAXOS_CART"`; `BESTIARY_LOGENTRY` (стр. 20) — `"LogEntry"`.
- **Факт (порт).** `gamescript.cpp:3847–3851`: при `aiProcessPolicy >= NpcProcessPolicy::AiFar2` — возврат; иначе `Gothic::inst().emitGlobalSound(file)`.
- **Факт (старый движок).** `engine/sound.cpp:909–912`: `gScript.sound->play(name, nullptr)` — 2D-звук без позиции.
- **Факт (3DS-бэкенд).** В `tempest_port_backend.cpp` звук идёт на DSP-каналах; 2D-вызовы не зависят от `setPosition`/listener (которые no-op, см. 2.3).
- **Риск.** Отсечка `AiFar2`: если в 3DS-порте `aiProcessPolicy` достигает `AiFar2` раньше/чаще, чем в оригинале, часть звуков пропадёт. Нужно проверить, когда порт выставляет этот режим (вероятно, при выгрузке дальних NPC). Также проверить, что `emitGlobalSound` корректно маппит имена без расширения (`.wav`/`.ogg`) и находит ресурсы из `new`-архивов.

### 2.3. `SND_PLAY3D` — `VOID(INST, STRING)`

- **Факт (DAT).** new 55 / old 19, 29 вызывающих. Примеры: `BREAKLEG_FARMER_01` (стр. 99) — `(BAU_4105…, "BREAKLEG")`; `B_DEFLECTDAMAGE` (стр. 141) — `(SLF, "KM_DAMAGEREBOUND")`; `Q503_BOSSFIGHT_*` — `"ZOM_Hurt"`.
- **Факт (порт).** `gamescript.cpp:3853–3864`: отсечка `AiFar2`; `findNpc`; имя приводится к верхнему регистру (`std::toupper`); `owner.world()->addSound(WorldSound::T_3D, file, npc->centerPosition(), 0.f, false)`.
- **Факт (старый движок).** `engine/sound.cpp:913–922` + `App::soundLocate` (`engine/app.cpp:2570`) — позиция берётся от NPC/инстанса, звук играется через `Sound::play(name, &pos)`.
- **Факт (3DS).** В `tempest_port_backend.cpp:1626–1627` `SoundEffect::setPosition(...)` — пустые функции; `SoundDevice::setListenerPosition/setListenerDirection` (`1655–1658`) — тоже no-op. Проверка `isInListenerRange` в `WorldSound` есть, но фактического панорамирования/затухания по расстоянию на 3DS нет.
- **Риск.** `SND_PLAY3D` на 3DS звучит как 2D, но при этом участвует в `WorldSound`/`effect3d` (см. 2.13 `NPC_CANSEESOURCE`). Если порт использует `effect3d` для восприятия звука NPC, поведение может отличаться от оригинала. Также `addSound(..., range = 0.f)` — при нулевом радиусе проверить, что `isInListenerRange` трактует 0 как «без ограничения», а не как «никогда».

### 2.4. `AI_WAITTILLEND` — `VOID(INST, INST)`

- **Факт (DAT).** new 3128 / old 1577, 1192 вызывающих (рост +1551 — 14-й по абсолютному росту среди всех externals). Примеры: `B_LENA_EQUIPWEAPON` (стр. 528) — `AI_WAITTILLEND(OTHER, SELF)` затем `AI_EQUIPBESTMELEEWEAPON(SELF)`; `CQ003_BEERTEST_WAIT` (стр. 7) — `(HERO, SLD_14600_ARAXOS)`.
- **Факт (порт).** `gamescript.cpp:554–560`: `self->aiWaitTillEnd(*other)` при `self != nullptr && other != nullptr && self != other`. `npc.cpp:4087–4098`: если `other` не занят AI (`!other.isAiBusy()`), возврат; иначе в очередь `other` кладётся fence, а в очередь `self` — wait с тем же `i0`; `wait.i1 = 1`, `wait.target = &other`. Комментарий: «Later commands (including a reciprocal wait) must not extend this wait».
- **Факт (старый движок).** `engine/npc_ai.cpp:1702–1720`: для героя — `queueHeroWait(other)`; иначе `NPC_ACT_WAIT_END` (обработка в `NPC_ACT_WAIT_END`, `npc_ai.cpp:1209–1225`) с `order = _speechNext`, `f = 30.0f`.
- **Риск.** Это самая массовая из 13 функций и одна из самых выросших. Нужно проверить, что `aiWaitTillEnd` в порте действительно разблокирует очередь при завершении `other` (fence), корректно обрабатывает взаимные ожидания (`A` ждёт `B`, `B` ждёт `A`) и случай, когда `other` освобождается до постановки wait (условие `isAiBusy()` проверяется в момент вызова — гонка/порядок). Если `other` не busy, оригинал, вероятно, тоже ничего не делает (это подтверждается комментарием порта), но стоит сверить с GMC-документацией.

### 2.5. `AI_AIMAT` — `VOID(INST, INST)`

- **Факт (DAT).** new 25 / old 10, 19 вызывающих. Примеры: `DIA_THIAGO_HEYYOU_INFO` (стр. 61) — `(PIR_6322_GHOST, HERO)` после `AI_TURNTONPC`; `ZS_CROSSBOWTILL_LOOP` (стр. 26) — `(SELF, HERO)` каждый цикл после `AI_READYRANGEDWEAPON`; `Q515_ESCAPERIORDIAN_DELAY_01_APPLY` (стр. 36).
- **Факт (порт).** `gamescript.cpp:569–575`: только `npc->setTarget(other)`. **Не** ставит действие в AI-очередь и **не** поворачивает NPC.
- **Факт (старый движок).** `engine/npc_ai.cpp:1676–1686`: выставляет `target` и ставит `NPC_ACT_TURN_NPC` в очередь.
- **Факт (GMC-документация).** `AI_AimAt` описан как «Aims at target (queued)».
- **Риск.** Расхождение с оригиналом: в порте `AI_AIMAT` срабатывает мгновенно (меняет `target`), но не поворачивает и не занимает очередь. В сценах, где `AI_AIMAT` идёт перед `AI_WAIT`/`AI_SHOOTAT` или используется для анимации прицеливания, поведение NPC/героя будет отличаться. Рекомендация: добавить действие `TURN_NPC`/`AIM_AT` в `AiQueue` (или как минимум поворот к цели), согласованное с `AI_SHOOTAT`.

### 2.6. `AI_SHOOTAT` — `VOID(INST, INST)`

- **Факт (DAT).** new 18 / old 10, 15 вызывающих. Примеры: `Q406_CROSSBOW_FIRST_APPLY` (стр. 42); `Q515_ESCAPERIORDIAN_DELAY_01_APPLY` (стр. 36) — `AI_AIMAT`, `AI_WAIT`, `AI_SHOOTAT`; `GHOSTPREPARETOSHOOT_KNOCKOUT_APPLY` (стр. 7) — `(PIR_6322_GHOST, HERO)`.
- **Факт (порт).** `gamescript.cpp:578–586`: синхронно `npc->setTarget(other); npc->shootBow(nullptr);` — обходит AI-очередь. `Npc::shootBow` (`npc.cpp:4754+`) требует активного оружия/боеприпасов/состояния тела и, судя по коду, обрабатывает только лук (не заклинания/арбалет? — проверить).
- **Факт (старый движок).** `engine/npc_ai.cpp:1688–1700`: ставит в очередь `NPC_ACT_TURN_NPC` + `NPC_ACT_SHOOT`; обработчик `NPC_ACT_SHOOT` (`npc_ai.cpp:1230–1236`) поддерживает лук и магию через `rangedWeapon`/`startShot`.
- **Риск.** Синхронный выстрел ломает сценарии с `AI_WAIT` перед `AI_SHOOTAT` (выстрел происходит сразу, до паузы), не учитывает занятость очереди, не поддерживает магию/арбалет при их наличии, может не проиграть анимацию прицеливания/выстрела. Рекомендация: поставить `AI_SHOOTAT` в очередь после `TURN_NPC`, поддержать `rangedWeapon`/`startShot` (как в старом движке), а не только `shootBow`.

### 2.7. `AI_DROPITEM` — `VOID(INST, INT)`

- **Факт (DAT).** new 7 / old 3, 6 вызывающих. Примеры: `DEPRESIONBANDIT_DROPARMOR` (стр. 78) — `(NONE_90070…, 62649)`; `Q603_ENTERINGOLF_START` (стр. 19) — `(NPC_MONASTERY_DROPITEM, 66608)`; `SQ304_FINISHCUTSCENE_START` (стр. 7) — `(PIR_1324_MORITZ, 66164)`.
- **Факт (порт).** `gamescript.cpp:561–566`: `findNpc`, `itemId >= 0` → `npc->dropItem(size_t(itemId), 1)`. `Npc::dropItem` (`npc.cpp:4206–4233`): проверяет `itemCount`, наличие скелета, кость `ZS_RIGHTHAND`, запускает анимацию `Anim::ItmDrop`; при неудаче тихо выходит (не в очереди).
- **Факт (старый движок).** `engine/npc_extra.cpp:99` — в списке inert-функций, т. е. не делает ничего.
- **Факт (GMC).** «works only in dialogs».
- **Риск.** Порт уже делает больше старого движка. Проверить: (1) предмет действительно удаляется из инвентаря и создаётся в мире (`addItemDyn`, `invent.delItem`), (2) работает ли вне диалогов/в сценах, (3) `setAnim(Anim::ItmDrop)` может не сработать, если NPC занят (нет проверки очереди). Для 3DS: нужна ли анимация `ItmDrop`/bones (`ZS_RIGHTHAND`) — проверить наличие в анимациях/скелетах.

### 2.8. `AI_SND_PLAY` — `VOID(INST, STRING)`

- **Факт (DAT).** new 22 / old 5, 16 вызывающих. Примеры: `LOG_SETSTATUS` (стр. 6) — `(SELF, "LogEntry")`; `B_GIVEINVITEMS` — `(GIVER/TAKER, "Geldbeutel")`; `DIA_DOGGO_FEED_INFO` (стр. 634) — `(SELF, "LEVELUP")`.
- **Факт (порт).** Отсутствует в `gamescript.cpp` (grep `ai_snd` — 0).
- **Факт (старый движок).** Отсутствует полностью (`engine/*` — grep `AI_SND` — 0).
- **Факт (GMC).** «Plays a sound (queued)»; имя — `C_SFX`, звук привязан к NPC (вероятно, 3D-источник у NPC).
- **Риск.** В VM без регистрации вызов — no-op (или ошибка unbound). Сейчас 22 вызова в new (рост с 5) не дают звука. Рекомендация: зарегистрировать `AI_SND_PLAY`; реализовать как постановку в AI-очередь (или хотя бы немедленное воспроизведение звука у NPC); учесть, что звук может быть привязан к NPC (3D) — на 3DS будет 2D, как и `SND_PLAY3D`.

### 2.9. `AI_SND_PLAY3D` — `VOID(INST, INST, STRING)`

- **Факт (DAT).** new 12 / old 0, 8 вызывающих — **новый external в 2.0**. Все примеры: `self == origin`: `B_USEFAKECHEST` (стр. 1814) — `(SELF, SELF, "PICKLOCK_SUCCESS")`; `QA401_TRAPCUTSCENE_APPLY` (стр. 89) — `(BDT_13561_SMUGGLER, BDT_13561_SMUGGLER, "GATE_STOP")`; `ZS_FERMIN_LOOP` (стр. 14) — `(SELF, SELF, "VOLFZACK_MAN_HORROR")`; `FINALBOARD_THATSIT_04` (стр. 40) — `(HERO, HERO, "DRAWSOUND_ME")`.
- **Факт (порт/старый движок).** Отсутствует и там, и там.
- **Факт (GMC).** `AI_Snd_Play3D(npc, origin, sndName)` — «Plays a sound at the position of origin (queued)».
- **Риск.** 12 вызовов не звучат. В new все вызовы передают один и тот же инстанс как `npc` и `origin`; но сигнатуру нужно поддерживать полностью (позиция от `origin`). Рекомендация: зарегистрировать `ai_snd_play3d`, ставить в очередь, звук — `WorldSound::T_3D` в позиции `origin` (с учётом no-op позиционирования на 3DS).

### 2.10. `MDL_STARTFACEANI` — `VOID(INST, STRING, FLOAT, FLOAT)`

- **Факт (DAT).** new 116 / old 65, 71 вызывающий. Примеры: `BROTHELHAVEN_CHANGECAMERA_DISABLE` (стр. 294) — `(HERO, "S_NEUTRAL", 1.0, -1.0)`; `CQ003_BEERTEST_CAMERA_03` (стр. 109) — `(SLD_5000_LORENZO, "S_SMUG", 1.0, -1.0)`; `DIA_GASPAR_SQ514_PREACH_FINISH` (стр. 1486). В байткоде `1.0 = 0x3f800000`, `-1.0 = 0xc0000000` (в старом коде встречается `3212836864` = `0xc0000000` как int-литерал — видимо, та же `-1.0`).
- **Факт (порт).** `gamescript.cpp:2419–2423`: `if(npcRef != nullptr) findNpc(npcRef.get())->startFaceAnim(ani, intensity, uint64_t(time * 1000.f));` — нет проверки результата `findNpc` на nullptr (потенциальный null-deref). `Npc::startFaceAnim` (`npc.cpp:1222–1223`) → `MdlVisual::startFaceAnim` (`mdlvisual.cpp:986–990`): `if(duration != uint64_t(-1) && duration != 0) duration += tickCount(); head.view.startMMAnim(anim, intensity, duration);`.
- **Факт (проблема с `-1.0`).** `uint64_t(-1.0f * 1000.f)` — это UB (отрицательный float → unsigned); на практике получится огромное значение (`~1.8e19` или `0xFFFF...FC18`), которое **не равно** `uint64_t(-1)`, поэтому условие «бесконечная анимация» не сработает и анимация получит гигантский срок. В старом движке `MDL_STARTFACEANI` — inert (`npc_extra.cpp:95`).
- **Риск.** (1) `findNpc` без null-check — краш при невалидном инстансе; (2) неверная обработка `-1.0` (нужно трактовать `time < 0` как `uint64_t(-1)` или бесконечность; в оригинале `-1` — вероятно, «до смены/бесконечно»); (3) зависит от поддержки face/head-анимаций в 3DS-рендере (`head.view.startMMAnim`); проверить, что head-модель/анимации лица загружены и `S_*`-анимации существуют в архивах 2.0. `DIA_*`-вызовы часто идут в диалогах — если face-анимации не работают, диалоги будут статичными.

### 2.11. `WLD_INSERTOBJECT` — `VOID(STRING, STRING)`

- **Факт (DAT).** new 2 / old 2, 2 вызывающих: только Ikarus-функции `MEM_INSERTVOB` (стр. 3968) — `("","")` и `MEMINT_VERSIONERROR` (стр. 5264) — `("","TOT")`. Игровых вызовов нет.
- **Факт (порт).** Не зарегистрирована.
- **Факт (старый движок).** `npc_extra.cpp:106` — inert.
- **Риск.** Низкий: оба вызова — служебные/ошибочные ветки Ikarus. Достаточно зарегистрировать no-op, чтобы не было unbound-предупреждений; поведение `MEM_INSERTVOB` в 2.0, вероятно, не используется (нужно проверить, вызывается ли `MEM_INSERTVOB` вообще в new DAT — 2 вызова `WLD_INSERTOBJECT` находятся внутри её тела и `MEMINT_VERSIONERROR`).

### 2.12. `WLD_REMOVEITEM` — `INT(INST)`

- **Факт (DAT).** new 212 / old 12, 65 вызывающих (рост +200 — 13-й по росту). Примеры: `B_ASSESSTALK_READDOC` (стр. 77) — `ITWR_SQ424_DOCS`; `DIA_HARDWORKINGFISHERMAN_REMOVEFISH` (стр. 142) — `ITCI_FISH_NS80_01`, затем `NS80_02`; `DIA_BASTIAN_SQ101_FINISH_INFO` (стр. 404) — `ITMIS_WOODPACK` дважды; `DIA_ARWID_MARVINWON_INFO` (стр. 439) — `ITMW_1H_MIL_SWORD_02_ARWID`.
- **Факт (порт).** `gamescript.cpp:593–600`: `findItem(itemRef.get())`; `findItem` (`gamescript.cpp:1983–1987`) делает `assert(itData.user_ptr); // engine bug, if null`; если `itm == nullptr` → 0; иначе `world().removeItem(*itm); return 1;`. `WorldObjects::removeItem` → `takeItem` (`worldobjects.cpp:1110–1127`) удаляет конкретный runtime-`Item` из `itemArr` и вызывает `onItemRemoved`/`onWldItemRemoved`.
- **Факт (старый движок).** `engine/npc_items.cpp:446–450`: `lootOf` → `_heldLoot->take(index)`; возвращает 1, если предмет был в `_heldLoot`, иначе 0. Т. е. старый движок искал только среди «взятого лута», а не среди всех мировых предметов.
- **Риск.** (1) `findItem` с `assert(user_ptr)` — при передаче definition-символа или «мёртвого» инстанса возможен assert/краш в debug; в release — неопределённое поведение. (2) В new DAT `WLD_REMOVEITEM` вызывается 212 раз, в т. ч. с предметами, которые могут быть не в `world().items`, а в инвентаре/сундуке/на NPC. Нужно проверить, что `findItem` находит именно тот экземпляр (а не первый по `symbol_index`), и что удаление корректно для нескольких экземпляров (`ITMIS_WOODPACK` дважды). (3) Возврат 1 даже если предмет не был в мире (если `findItem` вернул ненулевой `Item`) — сверить с ожиданиями скриптов. (4) `onWldItemRemoved` должен сбрасывать `instance` у NPC/сундуков, если предмет был там.

### 2.13. `NPC_CANSEESOURCE` — `INT(INST)`

- **Факт (DAT).** new 1 / old 1, 1 вызывающий: `B_ASSESSQUIETSOUND` (стр. 9) — `(SELF)`.
- **Факт (порт).** `gamescript.cpp:3254–3259` → `Npc::canSeeSource()` (`npc.cpp:5304–5312`): `owner.canSeeSoundSource(head)` (в `WorldSound::canSeeSource` проверяются последние `effect3d` — `world sound.cpp:385–393`), иначе если `currentLookAtNpc != nullptr` — `canSeeNpc(*currentLookAtNpc, false)`, иначе `false`.
- **Факт (старый движок).** `engine/npc_extra.cpp:59–62`: `actor->other` (источник восприятия NPC) + `self.sees(*a, u32(a->other), true)` (LOS/дистанция).
- **Факт (3DS).** `SND_PLAY3D` добавляет `effect3d` в `WorldSound`, но 3D-позиционирование звука — no-op (см. 2.3).
- **Риск.** Семантика и источник различаются: старый движок проверяет видимость NPC-источника (`other`), порт — видимость источника звука (последний `effect3d`) или `currentLookAtNpc`. Если звук не создал `effect3d` (например, 2D-звук, или `SND_PLAY3D` отсечён `AiFar2`, или NPC ещё не «услышал»), результат будет `false` даже когда в оригинале `true`. Единственный вызов — `B_ASSESSQUIETSOUND` — проверить сценарий (кража/тихий звук) на 3DS.

---

## 3. Частотный профиль DAT: old → new

**Факт.** Внешние сигнатуры и индексы в new и old совпадают (317 externals). Новые externals в new: `AI_SND_PLAY3D` (12 вызовов) и `WLD_REMOVENPC` (4 вызова; в old 0). Пропал из вызовов `NPC_HASRANGEDWEAPONWITHAMMO` (old 1, new 0). 99 externals не вызываются ни в old, ни в new. `value_refs` (ссылки на символ как значение) для всех 13 = 0.

**Топ роста частот (old → new):**

| External | old | new | Δ |
|---|---:|---:|---:|
| `NPC_HASITEMS` | 4975 | 12181 | +7206 |
| `AI_OUTPUT` | 33144 | 39764 | +6620 |
| `CREATEINVITEMS` | 9089 | 11835 | +2746 |
| `HLP_GETINSTANCEID` | 2046 | 4480 | +2434 |
| `NPC_ISDEAD` | 2053 | 4401 | +2348 |
| `INFO_ADDCHOICE` | 7644 | 9985 | +2341 |
| `NPC_REMOVEINVITEMS` | 1476 | 3584 | +2108 |
| `NPC_KNOWSINFO` | 3109 | 5020 | +1911 |
| `WLD_SENDUNTRIGGER` | 1334 | 3132 | +1798 |
| `WLD_SENDTRIGGER` | 2464 | 4260 | +1796 |
| `NPC_GETDISTTOWP` | 2079 | 3786 | +1707 |
| `NPC_ISINSTATE` | 1142 | 2740 | +1598 |
| `MDL_APPLYOVERLAYMDS` | 3180 | 4731 | +1551 |
| `AI_WAITTILLEND` | 1577 | 3128 | +1551 |
| `INFO_CLEARCHOICES` | 5406 | 6931 | +1525 |
| `WLD_INSERTNPC` | 4928 | 6407 | +1479 |
| `HLP_GETNPC` | 360 | 1571 | +1211 |
| `HLP_STRCMP` | 850 | 2031 | +1181 |
| `AI_STOPPROCESSINFOS` | 3323 | 4435 | +1112 |
| `NPC_EXCHANGEROUTINE` | 1754 | 2612 | +858 |
| `AI_TURNTONPC` | 995 | 1839 | +844 |
| `MDL_SETVISUALBODY` | 536 | 1240 | +704 |
| `NPC_GETDISTTONPC` | 607 | 1306 | +699 |
| `AI_PLAYANI` | 1791 | 2413 | +622 |
| `NPC_CLEARAIQUEUE` | 685 | 1278 | +593 |
| `MDL_REMOVEOVERLAYMDS` | 170 | 735 | +565 |
| `AI_WAIT` | 903 | 1401 | +498 |
| `NPC_PERCENABLE` | 613 | 1093 | +480 |
| `NPC_GETTALENTSKILL` | 899 | 1352 | +453 |
| `AI_SETWALKMODE` | 585 | 975 | +390 |
| `HLP_RANDOM` | 484 | 848 | +364 |
| `NPC_SETTOFISTMODE` | 538 | 887 | +349 |
| `EQUIPITEM` | 663 | 1009 | +346 |
| `MDL_SETVISUAL` | 524 | 867 | +343 |
| `HLP_ISITEM` | 163 | 503 | +340 |
| `HLP_ISVALIDNPC` | 924 | 1253 | +329 |
| `NPC_REMOVEINVITEM` | 209 | 522 | +313 |
| `NPC_CHANGEATTRIBUTE` | 655 | 962 | +307 |
| `INTTOSTRING` | 550 | 844 | +294 |
| `AI_STANDUP` | 427 | 685 | +258 |

**Сопутствующие гэпы/риски порта по топу (факты из чтения кода порта):**

- `AI_STOPAIM`: в порте пустая лямбда (`gamescript.cpp:576–577`), в старом движке — `xNoAction` (`engine/npc_fight.cpp:93`). Нужно проверить, что «стоп прицела» реально сбрасывает `target`/анимацию.
- `MDL_APPLYOVERLAYMDS` / `MDL_REMOVEOVERLAYMDS`: порт вызывает `Resources::loadSkeleton` без проверки на nullptr (проверить строки в `gamescript.cpp`) — риск краша при отсутствующей модели.
- `HLP_STRCMP`: `fastHlpStrCmp` (`gamescript.cpp:61–65`) и upstream `Gothic::hlp_strcmp` (`gothic.cpp:1018–1020`) сравнивают точным `a == b`; в старом движке `engine/game.cpp:1378` — case-insensitive. В new DAT `HLP_STRCMP` используется в `STR_SPLIT`, `MEM_CALLBYSTRING`, `MEM_GETMENU...`, `_AI_FUNCTION_EVENT`, `OCNPC_HASOVERLAY`, `WLD_GETWAYPOINTBYNAME`, `NPC_APPLYTURNSPEEDMODIFIER` — риск регрессии регистра. Проверить, зависят ли эти функции от регистронезависимости.
- `AI_SETWALKMODE`: в порте TODO по weapon flags (`& ~0x80`, только 0..3).
- `NPC_ISDEAD`: порт считает `npc == nullptr || hp <= 0` (null → «мёртв»).
- `NPC_REMOVEINVITEM(S)`: возвращают 0.
- `NPC_HASITEMS`: возвращает count.
- `CREATEINVITEMS`: вызывает `storeItem(itm)` (меняет глобальный ITEM) — проверить соответствие оригиналу.
- `AI_OUTPUT`: порт использует `aiPush` с `aiOutOrderId`; старый `engine/npc_dialog.cpp` различает talk/world line.
- `WLD_INSERTNPC`: порт добавляет `fixNpcPosition(..., 0, 150)` и `loadStats`.
- `WLD_REMOVENPC`: есть в порте (`gamescript.cpp:2459`), в старом движке — `engine/game_extra.cpp:205`.
- `AI_WAITTILLEND`/`AI_AIMAT`/`AI_SHOOTAT`/`AI_DROPITEM`/`AI_SND_PLAY*`: см. § 2 — очередь/поворот/анимация реализованы не полностью.

---

## 4. Бейкер и VM: как сейчас обрабатываются externals

- **Факт.** `tools/bake/populate.cpp` запускает `life`/`dialogue`/`start-up` через legacy-VM (`Game`), которая связывает только реализованные externals; всё остальное возвращает 0/пустую строку и попадает в списки `missing`/`pending`. Строки отчёта: `start-up ran ...`, `life: the states call ... engine functions, ... of which the engine carries out; the others do nothing yet`, `dialogue: ...`.
- **Факт.** `tools/bake/script_check.cpp` (строки 210–291) — эталонный стенд сверки с ZenKit; реализует только 12 externals (см. § 1). Значит, для проверки 13 функций (и KmLib-обёрток) в бейкере нужны либо отдельные заглушки, либо прогон в порте.
- **Факт.** `tools/bake/synth_script.cpp` содержит только синтетические `Snd_Play`/`Snd_Play3D` (408–409, 1269, 1273) для генерации тестовых скриптов.
- **Гипотеза/риск.** Если `populate.cpp` при бейке Archolos 2.0 доходит до `INIT_GLOBAL`/`INIT_MOD`, то `MEM_FATAL(ERROR_UNION)` при `ARCHOLOSPATCHESAPPLIED == 0` может стать ошибкой/предупреждением бейкера. Нужно проверить, какие функции исполняет `start-up` бейкера и как обрабатывается `MEM_FATAL` (в бейкере это, вероятно, unbound → no-op; в порте — надо проверить).

---

## 5. KmLib.dll: статический анализ new vs old

### 5.1. Метаданные и экспорты

**Факт.**

| | old | new |
|---|---|---|
| Размер | 275 968 байт | 123 392 байта |
| Timestamp | 2023-07-05 | 2026-12-17 |
| Экспорты (9) | `GameServices_GetStat`, `GameServices_SetStat`, `GameServices_IncrementStat`, `GameServices_UnlockAchievement`, `InitializeAlways`, `InitializeGamestart`, `InitializeMenu`, `MusicSystem_DisableTrackOverride`, `MusicSystem_OverrideTrack` | те же 9 (идентичны) |
| Импорты | `KERNEL32` (106), `imagehlp`, `vdfs32g` (5), `bass` (17), статический CRT/Concurrency | `KERNEL32` (39), `USER32` (`MessageBoxA`, `SystemParametersInfoW`), `MSVCP140`, `VCRUNTIME140`, `api-ms-win-crt-*`, `vdfs32g` (5), `bass` (17), `imagehlp` |
| CRT | статический | динамический (`MSVCP140`/`VCRUNTIME140`/UCRT) |

Экспорт `ChromeTraceEvent` отсутствует в new (и в old). При этом в new DAT функция `PC_SCOPE` проверяет `PC_SCOPE._KMLIB_CHROMETRACEEVENT_PTR`; эта переменная нигде в DAT не присваивается (refs только внутри `PC_SCOPE`: чтение, проверка `BZ`, чтение для вызова), поэтому ветка `KMLIB_GETPROCADDRESS("ChromeTraceEvent")` недостижима и `MEM_FATAL` не срабатывает. Если порт/патч когда-либо выставит этот указатель, `KMLIB_GETPROCADDRESS` вызовет `MEM_FATAL(ERROR_KMLIB_GETPROCADDRESS)` при отсутствии экспорта. **Вывод:** в порте `PC_SCOPE` должен быть no-op; `ChromeTraceEvent` не нужен.

### 5.2. `InitializeMenu` (new RVA `0xb540`)

**Факт (дизассемблер new).**

1. Читает INI-опцию `INTERNAL.noTrimMemoryOnStartup`; если 0 → `SetProcessWorkingSetSize(GetCurrentProcess(), -1, -1)` (обрезка рабочего набора памяти). Это Windows-специфично; на 3DS не нужно.
2. Вызывает `0xb520` (тонкий thunk на `Gothic2.exe 0x465270`) со строкой по адресу `0x10015cb0`; рядом в `.rdata` лежат строки `INTERNAL`, `3D`, `ARCHOLOS_MAINLAND.ZEN`, `World`, `SETTINGS`, `gamePath`. По дизассемблеру `0x465270` (Gothic2.exe) принимает `ecx`/строку и что-то проверяет в INI/настройках. **Гипотеза:** проверяется наличие секции/опции `INTERNAL`/`3D` (или `gameStartsKm`-аналог); точное назначение не подтверждено. Если результат 0 — пишет script-переменную `SETTINGS.World = "ARCHOLOS_MAINLAND.ZEN"` при `[0x8cd98c] != 0`, иначе `INTERNAL.gamePath = "ARCHOLOS_MAINLAND.ZEN"` (через `0xb4f0` → `Gothic2.exe 0x461fd0`). В `Gothic.ini` новой версии есть `gamePath=ARCHOLOS_MAINLAND.ZEN` (строка 498) — согласуется с веткой `INTERNAL.gamePath`.
3. Проверяет контрольную сумму `Gothic2.exe` через `GetModuleFileNameW` + `MapFileAndCheckSumW` == `0x8a3ea9`; иначе `ERROR_LAA` + `0xb480`/`0xb4d0` (EXE `0x7928d0`/`0x44dab0`). **Вывод:** привязка к конкретному бинарнику Gothic2.exe; в порте проверку нужно убрать/заменить.
4. Устанавливает хуки: `0xef20` (см. 5.3), `0x8710`, `0x8c20`, `0x12140` (патчи через `VirtualProtect`/`FlushInstructionCache`).
5. Загружает сервисные DLL из таблицы `0x100192c8` (3 записи): `KmSteam.dll`, `KmGog.dll`, `KmDiscord.dll` (у Discord флаг 1); `GetGameService` + регистрация `0x1c40`. В old были только `KmSteam.dll`/`KmGog.dll` (без Discord).
6. Создаёт поток `0x10001600` (цикл `Sleep(100)` + `0x1ac0` — **гипотеза:** монитор памяти/ошибок; в new есть строки `showMemoryUsage`, `WorkingSet/PrivateUsage/AvailVirtual`, `YOU'RE RUNNING LOW ON MEMORY`, `\GOTHIC_ERRORLOG.TXT`).
7. Музыка: `0x49c0` (`MusicSystem_InitBass`), `0x4b80`, `0x3740` (BASS loop); хуки `0x12f0`: `0x4e9fd0 -> 0x10005170` (обёртка + `0x4830` — обновление `SOUND.musicVolume`/`musicEnabled`), `0x641f90 -> 0x100051f0` (муз. трек; set строк + `0x4450`), `0x4e8ab0 -> 0x100052d0` (муз. трек + проверка `ME1_DAY_STD`), `0x4e7230 -> 0x100053c0` (pause/start BASS).

### 5.3. Хуки `0xef20` (new) и совместимость

**Факт (таблица хуков new):**

- `0x4e0bb0 -> 0xd880` — совместимость сейвов: `MENU_TEXT_SAVEGAME_NOT_COMPATIBLE`, вызывает оригинал `0x4e0bb0`.
- `0x4e4080 -> 0xeda0`.
- `0x4df790 -> 0xe330` (`MENU_VERSION`).
- `0x4dcde0 -> 0xe420` — Hardcore-меню: `MENU_GAMESTART_HARDCORELEVEL`, `MENUITEM_HARDCORE_DIFFICULTY_SLIDER`, `MENUITEM_HARDCORE_LEVEL_START`.
- `0x6c5ed0 -> 0xdad0`, `0x7acdb0 -> 0xdbd0`, `0x7b0330 -> 0xdac0`, `0x7b2200 -> 0xdce0`, `0x7af620 -> 0xdab0` (назначение отдельных хуков не расшифровано; **гипотеза:** меню/сохранения/интерфейс — требует проверки при необходимости).
- `0x43d620 -> 0xe610`, `0x43d7b0 -> 0xe790`, `0x43dd80 -> 0xe850` — геймпадные проверки Summon/Torch/Crafting; читают script-символы `Summon_CanPerformGamepadAction`, `Torch_CanPerformGamepadAction`, `Crafting_CanPerformGamepadAction`.
- `0x42b940 -> 0xe940` и др. (`0xea40`, `0xeb10`, `0xebe0`, `0xecb0`); `0xecb0` проверяет видимость `MENU_CREDITS_BASE`/`MENU_CREDITS_MOTD`.
- `0xef20` также читает `GAME_VERSION_NAME`, проверяет `zGamePad.dll` и показывает `MessageBoxA` «Detected old version of zGamePad plugin!…».

**Факт (new-only строки/фичи):** `MENU_GAMESTART_HARDCORELEVEL`, `MENUITEM_HARDCORE_DIFFICULTY_SLIDER`, `MENUITEM_HARDCORE_LEVEL_START`, `MENU_CREDITS_BASE`, `MENU_CREDITS_MOTD`, `MENU_TEXT_SAVEGAME_NOT_COMPATIBLE`, `zGamePad.dll` + `*_CanPerformGamepadAction`, `noTrimMemoryOnStartup`, `showMemoryUsage`, `WorkingSet/PrivateUsage/AvailVirtual`, `YOU'RE RUNNING LOW ON MEMORY`, `\GOTHIC_ERRORLOG.TXT`, `ME1_DAY_STD`, `ME2_DAY_STD`, `.OGA`, `NOSOUND`, `KmDiscord.dll`.

**Факт (old-only):** `ERROR_SAVE_NOTCOMPATIBLE`, `SAVE_VERSION`, `MENUITEM_VERSION`, `Crash report file: `, `System\KmCrashHandler\GothicCrashHandler.exe`, `.OGG`, `KmSteam.dll`, `KmGog.dll`, `Steam`, `Unknown`, `Music error: `, `Unknown music error!`.

### 5.4. `InitializeGamestart` (new `0xb9a0`)

**Факт.** Вызывает `0x10dd0` (регистрирует консольные команды/патчи: `FUNC`, `PRINT VAR`, `SET VAR`, `FADE OUT`, `FADE IN`, `DIALOG`, `HOLDTIME`, `GIVE EXP`, `GIVE XP`, `GIVE ITEM`; хуки `0x7584f0 -> 0x10540`, `0x72e410 -> 0xd810`, `0x780610 -> 0xda00` (`HERO`), `0x705eb0`/`0x706070 -> 0xde80` (`DOCUMENTSREADSTATES`)) и `0x1720` (хуки `STATUSSCREENSHOW_HOOK.PLAYERGUILD`, `KAPITEL`). Старый аналог: `0x2a60` → `0x5150` + `0x66b0`.

### 5.5. `InitializeAlways` (new `0xb9d0`)

**Факт.** Через parser (`0x15f0` → `Gothic2.exe 0x78dec0`, `0x15d0` → `0x7938d0`) обращается к script-символам `CURRENTGAMEVERSION` и `GAME_VERSION`; результаты не используются (old делал то же через `0x1690`/`0x1670`). В new DAT: `GAME_VERSION = 101`, `GAME_VERSION_NAME = "v2.0"`, `CURRENTGAMEVERSION = 0` (var); в old: `GAME_VERSION = 23`, `GAME_VERSION_NAME = "v1.2.11"`.

### 5.6. Скриптовые обёртки KmLib в new DAT

**Факт.** В new DAT есть:

- `INIT_KMLIB` (body `134441+`): при `ZCOPTION__PARM("DEBUGLIB")` грузит `KmLib_Debug.dll`, иначе `KmLib.dll` через `LOADLIBRARY`; при ошибке — `MEM_FATAL` с `ERROR_KMLIB_2` (файл не найден), `ERROR_KMLIB_126` (не загрузить библиотеку), `ERROR_KMLIB_OTHER`.
- `KMLIB_GETPROCADDRESS` (`134302+`): `GETPROCADDRESS(_KMLIBHNDL, name)`; при 0 — `WIN_GETLASTERROR` + `ERROR_KMLIB_GETPROCADDRESS` + `MEM_FATAL`.
- `KMLIB_INITIALIZEMENU` / `KMLIB_INITIALIZEGAMESTART` / `KMLIB_INITIALIZEALWAYS` — вызовы соответствующих экспортов.
- `INIT_MOD` (вызывается из `INITPERCEPTIONS`): при `ARCHOLOSPATCHESAPPLIED == 0` → `MEM_FATAL(ERROR_UNION)`; затем `INIT_KMLIB`, `KMLIB_INITIALIZEMENU`; если `HARDCORE` и есть INI-секция `HARDCORE` (`MEM_GOTHOPTSECTIONEXISTS`) — задаёт `MEM_SETGOTHOPT` для: `Hardcore_Difficulty`, `Hardcore_HPPerLevel=5`, `Hardcore_MPPerLevel=1`, `Hardcore_PNPerLevel=10`, `Hardcore_ExpForPartyMember=2`, `BiggerPMDebts=1`, `Enemy_BodyInterruptable=0`, `Enemy_HP_Low=1`, `Enemy_DMG_Low=1`, `Enemy_ScaleCritChance=1`, `Enemy_FellDown_Buff=0`, `Enemy_AttackImmediately=0`, `IFrames=0`, `Enemy_HealInWater=1`, `FoodBonus=1`, `RandomFAI=1`, `HarderBosses=1`, `DropFromMonsters=1`, `LessXPFromAmbientNPC=1`, `BuffWeakHumanNPC=1`, `RandomEvents=1`, `FollowInWater=0`, `Healing=1`, `HarderBeginning=1`, `HealingOnLoad=1`, `Teaching=1`, `WeakPartyMember=1`.
- В DAT `ARCHOLOSPATCHESAPPLIED` — const INT 0. `ZARCHOLOS.PATCH` (строки 880–892) пишет 1 в `zCPar_Symbol::content` через assembler на `0x6C12BC`. `HARDCORE`/`HARDCORE_DIFFICULTY` — script vars.
- `INIT_GAMESTART` (вызывается из `INIT_GLOBAL`) вызывает `KMLIB_INITIALIZEGAMESTART`, `INIT_FEATURES_GAMESTART`, `CALLAFTERWORLDLOADED`; `INIT_ALWAYS` — `KMLIB_INITIALIZEALWAYS`, `INIT_FEATURES_ALWAYS` и др.
- `KM_PERFRAME` (body `11154105`) вызывает `QUESTSEVENTSMANAGER`, `RANDOMEVENTSMANAGER`; `GETWORLDNAME` возвращает имя мира по `CURRENTMUSICZONE`/`CURRENTLEVEL`.
- `GAMESERVICES_UNLOCKACHIEVEMENT` (`178432+`): `PRINTD`, если строка пустая — возврат, иначе `CALL_CSTRINGPTRPARAM` + `CALL__CDECL(_KMLIB_GAMESERVICES_UNLOCKACHIEVEMENT_PTR)`; указатели заполняются в `INIT_ACHIEVEMENTS_GAMESTART` (`178362+`) через `KMLIB_GETPROCADDRESS` для `GameServices_UnlockAchievement`, `GameServices_GetStat`, `GameServices_IncrementStat`, затем `FF_APPLYONCEEXT(150812, 10000, 1)` (отложенная инициализация). `GAMESERVICES_INCREMENTSTAT` (`178553+`) — аналогично.
- `INIT_MUSICSYSTEM_ALWAYS` (`209263+`): если `MUSIC_CURRENTOVERRIDE` — `MUSIC_OVERRIDETRACK`, иначе `MUSIC_DISABLEOVERRIDE`. `MUSIC_OVERRIDETRACK` (`209136+`) и `MUSIC_DISABLEOVERRIDE` (`209215+`) каждый раз вызывают `KMLIB_GETPROCADDRESS` без проверки на 0 (при отсутствии экспорта будет `MEM_FATAL`), затем `CALL__CDECL`. В new DAT `MUSIC_OVERRIDETRACK` вызывается 133 раза (музыканты), `MUSIC_DISABLEOVERRIDE` — 91 раз; `GAMESERVICES_UNLOCKACHIEVEMENT` — 66, `GAMESERVICES_INCREMENTSTATANDCHECKACHIEVEMENT` — 40.
- `PC_SCOPE` — см. § 5.1 (фактически no-op, т. к. `_KMLIB_CHROMETRACEEVENT_PTR` = 0).
- Скриптовые функции `C_CANOPENINVENTORY`, `C_CANSHOWMANABAR`, `C_CANPROGRESSTIME`, `C_CANFOCUSNPC`, `C_SHOWFOCUSBAR`, `C_FORCEUNTRANSFORM`, `C_CANUNTRANSFORM`, `C_CANPARADEBLOCK`, `C_CANPARADEJUMP`, `GAME_KEYEVENT` определены в DAT и вызываются патчем через parser `CallFunc` (см. § 5.7); порт должен их вызывать/поддержать.

### 5.7. `ZARCHOLOS.PATCH` — что он делает (для порта)

**Факт.** `ZARCHOLOS.PATCH` (772 строки) — Windows-специфичный патч памяти `Gothic2.exe` через Ikarus-ассемблер/`CallFunc` по адресам. Среди эффектов: импорт `KmLib.dll` (строки 6–20), Initial options (22–70), патчи callback (436–808), `MarkSavesNotCompatible` (810–828, `SAVE_VERSION == 2`), `SaveSavedatASCII` (876–878), `ARCHOLOSPATCHESAPPLIED = 1` (880–892), `Force save directory`, `PerFrame`, `SetSaveWorldName`, `CanDeadNpcBeRemovedNoDragonCheck`, `Fix PlayAni no ani`, `Add new transformation spells support` (SPL 58→60), `Increase particles limit`, `NoStepBackTurnToEnemy`, `EV_Dodge fix`, `Mover sound update fix`, `Water footsteps fix`, `DisableWaynetCorrectHeight`, `LowerPrecachingTime`, `DisableSplashScreenOnStartup`, `NoUpperMenu`, `Separate menu for ingame`, `ChangeAppName`/`ChangeAppIcon`, `DisableMenuShowOriginalVersion`, `NoMenuArgumentNotExitGame…`.

**Вывод для 3DS.** Эти эффекты нельзя переносить патчем бинарника; каждый нужно воспроизвести в движке/загрузчике порта. В частности, `ARCHOLOSPATCHESAPPLIED` должен читаться как 1 (или `MEM_FATAL(ERROR_UNION)` в `INIT_MOD` нужно обойти), а `SAVE_VERSION`/`MarkSavesNotCompatible` определяют совместимость сейвов 2.0.

---

## 6. Плагины `KM_Plugins.mod`

**Факт (общее).** Все 4 плагина — Union-плагины: импортируют `Shw32.dll` (`UnionCore`, `FindEngineAddress`, `SetCallPatch`, `RemoveCallPatch`, `GetReturnAddress`, `DefineCRTVersion`, `CStringA`, `CCmd`), своих экспортов почти нет (у `ZCREDITS.DLL` — только `RTDynamicCast_MT`). Они патчат `Gothic2.exe` через `UnionCore`; на 3DS не запускаются, функциональность нужно воспроизводить нативно. Все четыре — 32-битные PE (`machine 0x14c`), собранные современным MSVC (импорт `VCRUNTIME140`/`api-ms-win-crt-*`).

### 6.1. `GOTHICENGINEIMPROVELOADSPEED.DLL` (227 328 байт)

**Факт.** Патчит `&oCAniCtrl_Human::InitAllAnis`, `&oCAniCtrl_Human::InitAnimations`, `&oCWorld::InsertInLists`, `&oCWorld::Unarchive`; строки анимаций: `S_DIVE`, `S_SWIM`, `T_JUMP…`, `RUNL/RUNR`, `SNEAK`, `WALK…`, `T_WARN`, `CBOW`, `FIST`, `npcCount`.

**Вывод.** Назначение — ускорить загрузку оригинального движка (предзагрузка/инициализация анимаций/списков VOB). На 3DS не нужен: у порта свой загрузчик/запечённые данные, игровой логики плагин не добавляет.

### 6.2. `ZCREDITS.DLL` (343 552 байт)

**Факт.** Хук `&CGameManager::Run`; ищет menu items `MENU_CREDITS_BASE` и `MENU_CREDITS_MOTD`; читает `_work/Data/Credits.stxt` (строка `Credits.stxt`); использует `SOUND.musicVolume`, `FONT_CREDITS_DEFAULT.TGA`, теги `FONT`, `COLOR`, `LEFT`, `CENTER`, `CARD`, `IMAGE`, `BACKGROUND`, `SPACE`, `PAGE`, `TRACK`, `MUSIC`, `StartMenu`; выводит прокручиваемые титры и управляет музыкой.

**Факт (формат STXT из `KM_Credits.mod`).** Комментарии `/* … */`; теги `[format=left/center]текст[format\]`, `[columns=N]текст[columns\]`, `[card=4096]текст[card\]`, `[font=FNT.TGA]текст[font\]`, `[color=FFFFFFFF]текст[color\]`, `[image=img.tga]`, `[background=file.tga]` (`background=clear`), `[space=123]` (`space=page`), `[music=NAME]текст[music\]`, `[track=file.wav]`. Файлы: `CREDITS.STXT` (28 832 байта) и `CREDITSMODOFTHEDECADE.STXT` (37 233 байта).

**Факт (DAT 2.0).** `STARTCREDITS` (стр. 2830) вызывает `STARTMENUS("MENU_CREDITS_MOTD")`, `STARTMENUS("MENU_CREDITS_BASE")`, затем `EXITSESSION` при `TARGET_DEBUG && GAME_RUNTIMECONFIG`; `STARTFINALBOARDSCREDITS` (стр. 2841) при `OUTROKMBIK` (`OutroKm.bik`) вызывает `PLAYVIDEO`, затем `STARTCREDITS`. В old вместо плагина играл `CreditsKm.bik` (строка в old DAT); новых `MENU_CREDITS_*`/`CREDITS` в old DAT нет. В new DAT есть музыкальные темы `CREDITS`, `CREDITS_MYRTANYBRZAK`, `CREDITS_GOTHICPIANO` (parent `DEFAULTTRACK`, fi файл 133) — **гипотеза:** используются для музыки титров.

**Неясно.** Точный выбор `CREDITS.STXT` vs `CREDITSMODOFTHEDECADE.STXT` (в DLL найдена только строка `Credits.stxt`; возможно, второй файл подключается через меню/опцию). Нужно проверить, какой из них реально читается в 2.0 (оба лежат в `KM_Credits.mod`).

**Минимальный порт.** Парсер STXT (теги выше) + прокрутка текста/картинок/фона + смена музыки по `[music]`/`[track]` + вызов из `STARTCREDITS`/`STARTFINALBOARDSCREDITS`. `FONT_CREDITS_DEFAULT.TGA` — проверить, лежит ли в архивах 2.0; при отсутствии — использовать системный шрифт порта.

### 6.3. `ZVIDEOSUBTITLES.DLL` (308 224 байт)

**Факт.** Хуки `&oCBinkPlayer::OpenVideo`, `&zCRnd_D3D::Vid_Blit`; читает script `GAME.GAME.subTitles` (строка `subTitles`, `GAME`); загружает `.SRT` рядом с видео; использует `DLG_CONVERSATION.TGA` (**гипотеза:** фон/текстура субтитров). В `KM_Videos.mod`: `INTROKM.BIK` + `INTROKM.SRT` (1006 байт), `OUTROKM.BIK` + `OUTROKM.SRT` (218 байт); SRT — обычный SubRip с ключами `$INTRO_SUBTITLE_1..18`, `$OUTRO_SUBTITLE_1..4`. В new DAT есть строки `INTRO_SUBTITLE_1..18`, `OUTRO_SUBTITLE_1..4` (fi [71]/[72], напр. `"The Kingdom of Myrtana, united by King Rhobar II."`, `"And that’s how I ended up here."`); в old DAT таких символов нет.

**Минимальный порт.** При проигрывании видео с `GAME.subTitles != 0` искать `.SRT` с тем же базовым именем; парсить SubRip; для каждой реплики брать текст по ключу `$…` из таблицы строк DAT (или сам текст SRT — проверить, что в SRT: ключи или текст; по размеру 1006 байт для 18 реплик — скорее ключи/короткие тексты; **проверить**); рисовать поверх видео с учётом таймингов; `DLG_CONVERSATION.TGA` — проверить, нужна ли как фон/подложка. Видео на 3DS уже проигрывается (см. `video_bake`/порт), так что это надстройка над существующим видеоплеером.

### 6.4. `ZLOCALIZEDLOGENTRIES.DLL` (302 592 байт)

**Факт.** Хуки `&oCLogTopic::Archive/Unarchive`, `&oCLogEntry::Archive/Unarchive`; строки `TOPICDESCRIPTION`, `TOPICSECTION`, `TOPICSTATUS`, `LOGTOPICENTRYCOUNT`, `LOGMANAGERENTRYCOUNT`, `ENTRYDESCRIPTION`, `"The symbol \""`, `"The symbol containing the description \""`, `"\" was not found in the symbol table!"`. В DAT символы `TOPICDESCRIPTION`/`TOPICSECTION`/`LOGTOPICENTRYCOUNT`/`LOGMANAGERENTRYCOUNT`/`ENTRYDESCRIPTION` не найдены (ни new, ни old); есть `OCLOGTOPIC.M_STRDESCRIPTION`, `M_ENUSECTION`, `M_ENUSTATUS`, `OCLOGMANAGER.DATA/NEXT`.

**Вывод.** Назначение — сохранять/восстанавливать локализованные описания записей журнала (через имена/ссылки script-символов, чтобы сейв не зависел от языка/текста). Для порта достаточно хранить в своём формате сейва описание/ссылку на символ и корректно восстанавливать после загрузки; DLL не нужна. **Проверить:** как именно в new DAT формируются описания записей журнала (какие функции `LOG_*` и какие строки), и не появились ли новые поля в сейвах 2.0.

### 6.5. Union `.D` из `Union.vdf`

**Факт.** `Union.vdf` содержит zlib-сжатые текстовые исходники (распакованы в temp, не в репозиторий): `zUnionMenu.D` (`namespace zParserExtender`, хуки `MENU_OPTIONS`, `MENUITEM_OPT_BACK`, `MenuItem_UnionAndPluginOptions`, `Menu_UnionAndPluginOptions`, `Str_GetLocalizedString`), `zUnionTrigger.D` (`class C_Trigger`: `Delay`, `Enabled`, `AIVariables[16]`; `SelfTrigger`, `FirstTrigger`; `selfID/otherID/victimID`), `zUnionVob.D` (`C_VOB`, `C_COLOR`, `C_POSITION`, `C_VOB_DATA`, `C_LIGHT_DATA`, `C_MOB_DATA`, `C_MOBINTER_DATA` и externals `Vob_Get*/Set*`).

**Факт (DAT).** В new и old DAT **нет** символов `zParserExtender`/`C_Trigger`/`SelfTrigger`/`FirstTrigger`/`C_VOB_DATA`/`C_MOB_DATA`/`Menu_UnionAndPluginOptions`/`zUnionMenu.D`/`zUnionTrigger.D`/`zUnionVob.D` (совпадения `C_VOB` — только `TELEPORTNPCTOWP.NPC_VOB`). В new DAT есть `ERROR_UNION` (строка «Game has been launched without Union patches!…») и `INIT_MOD` вызывает `MEM_FATAL(ERROR_UNION)` при `ARCHOLOSPATCHESAPPLIED == 0`; строковые литералы `"Union"` встречаются только в `PrintD` в `EVENTSMANAGER_MG101`/`EVENTSMANAGER_TELEKINESIS`. В old DAT `ERROR_UNION`/`ARCHOLOSPATCHESAPPLIED` отсутствуют.

**Вывод.** Скрипты Archolos 2.0 не используют API `zParserExtender`/`zUnionVob`/`zUnionTrigger`. Union нужен оригинальному `Gothic2.exe` как рантайм-патчер (`Shw32.dll`/`Union.vdf`), но для 3DS-порта его символы не требуются. Единственная точка входа — проверка `ARCHOLOSPATCHESAPPLIED`: в порте либо выставить её в 1 (эмуляция результата `ZARCHOLOS.PATCH`), либо не выполнять `MEM_FATAL`.

---

## 7. Итоговые выводы и приоритеты для порта на New 3DS

### 7.1. Обязательно исправить/добавить (высокий приоритет)

1. **`AI_WAITTILLEND`** (3128 вызовов, 1192 вызывающих) — убедиться в корректности fence/wait и взаимных ожиданий в `Npc::aiWaitTillEnd` (`npc.cpp:4087–4098`); это ядро сценарной логики 2.0.
2. **`WLD_REMOVEITEM`** (212 вызовов, +200) — убрать/заменить `assert(user_ptr)` в `findItem`, проверить удаление конкретного экземпляра, повторные вызовы (`ITMIS_WOODPACK` дважды), предметы не в `world().items`; согласовать с `onWldItemRemoved`.
3. **`AI_AIMAT` / `AI_SHOOTAT`** — добавить очередь/поворот (`NPC_ACT_TURN_NPC`), поддержать не только `shootBow`, но и `rangedWeapon`/`startShot` (магия/арбалет); `AI_WAIT` перед `AI_SHOOTAT` должен работать.
4. **`AI_SND_PLAY` / `AI_SND_PLAY3D`** — зарегистрировать (сейчас отсутствуют; 22 + 12 вызовов в new), ставить в очередь, звук у NPC/в позиции `origin`.
5. **`MDL_STARTFACEANI`** — исправить `-1.0` (трактовать `time < 0` как `uint64_t(-1)`), добавить null-check после `findNpc`; проверить работу face/head-анимаций в 3DS.
6. **`SND_PLAY3D` / `NPC_CANSEESOURCE`** — на 3DS 3D-позиционирование no-op; проверить, что `WorldSound`/`effect3d` и `NPC_CANSEESOURCE` (`B_ASSESSQUIETSOUND`) ведут себя как в оригинале; при необходимости — эмулировать 3D-затухание/панораму в DSP-микшере.
7. **`FLOATTOSTRING`** — выбрать семантику (`%g` как в старом движке/оригинале vs `std::to_string` как в OpenGothic) и проверить зависимые скрипты (`TOSTRINGF`, `SBFLT`).
8. **`HLP_STRCMP`** — регистрозависимость в порте против case-insensitive в старом движке; проверить `STR_SPLIT`, `MEM_CALLBYSTRING`, `WLD_GETWAYPOINTBYNAME` и др. (2031 вызов в new).
9. **`INIT_MOD` / `ARCHOLOSPATCHESAPPLIED` / `ERROR_UNION`** — обеспечить прохождение `INIT_MOD` без `MEM_FATAL`: выставить `ARCHOLOSPATCHESAPPLIED = 1` (или пропускать проверку), реализовать `MEM_GOTHOPTSECTIONEXISTS`/`MEM_SETGOTHOPT` (хардкор-опции), `LOADLIBRARY`/`GETPROCADDRESS` (в порте — заглушки для `KmLib.dll`, возвращающие 0/1, см. `directmemory.cpp:1643–1665`), `KMLIB_GETPROCADDRESS` (не должен вызывать `MEM_FATAL` на 3DS).
10. **`AI_DROPITEM`** — проверить, что предмет реально падает в мир и удаляется из инвентаря; решить, нужно ли ограничение «только в диалогах».
11. **`WLD_INSERTOBJECT`** — зарегистрировать no-op (2 служебных вызова Ikarus).

### 7.2. Средний приоритет (функциональность 2.0)

12. **KmLib-обёртки** (`GAMESERVICES_*`, `MUSIC_OVERRIDETRACK`/`DISABLEOVERRIDE`, `INIT_KMLIB`, `KMLIB_INITIALIZEMENU/GAMESTART/ALWAYS`, `PC_SCOPE`):
    - `GAMESERVICES_*` — заглушки-накопители (статистика/ачивки) или no-op; важно, чтобы `CALL__CDECL` не падал на нулевом указателе (в скриптах указатели заполняются через `KMLIB_GETPROCADDRESS`; на 3DS вернуть фиктивный ненулевой указатель или перехватить `CALL__CDECL`).
    - `MUSIC_OVERRIDETRACK` (133 вызова) / `MUSIC_DISABLEOVERRIDE` (91) — реализовать переключение музыкальной темы (в 2.0 это сюжетная механика: музыканты, зоны); без KmLib-музыки часть сцен потеряет музыку.
    - `INIT_KMLIB` — не грузить Windows-DLL; `LOADLIBRARY`/`GETPROCADDRESS` в порте уже «подавляются» (`directmemory.cpp:1643–1665`, возвращают `0x1`), проверить, что этого достаточно для `INIT_KMLIB` и `KMLIB_GETPROCADDRESS` (иначе — `MEM_FATAL`).
    - `PC_SCOPE` — no-op (указатель `ChromeTraceEvent` = 0).
13. **Хуки/эффекты KmLib и `ZARCHOLOS.PATCH`** — воспроизвести в движке: совместимость сейвов (`SAVE_VERSION`/`MENU_TEXT_SAVEGAME_NOT_COMPATIBLE`), версия в меню (`MENU_VERSION`), Hardcore-меню и опции, геймпадные проверки (`*_CanPerformGamepadAction`), хуки `HERO`/`DOCUMENTSREADSTATES`/`PLAYERGUILD`/`KAPITEL`, `KM_PERFRAME` (`QUESTSEVENTSMANAGER`/`RANDOMEVENTSMANAGER`), `GETWORLDNAME`, `C_CAN*`/`GAME_KEYEVENT`, лимит частиц, `SPL 58→60`, `NoStepBackTurnToEnemy`, `EV_Dodge fix`, `Water footsteps fix`, `DisableWaynetCorrectHeight`, `LowerPrecachingTime`, `DisableSplashScreenOnStartup`, `NoUpperMenu`, `Separate menu for ingame` и т. д.
14. **`ZCREDITS`** — парсер STXT и прокрутка титров (`STARTCREDITS`/`STARTFINALBOARDSCREDITS`), музыка титров (`CREDITS`/`CREDITS_MYRTANYBRZAK`/`CREDITS_GOTHICPIANO`); выяснить выбор `CREDITS.STXT` vs `CREDITSMODOFTHEDECADE.STXT`.
15. **`ZVIDEOSUBTITLES`** — субтитры к `INTROKM.BIK`/`OUTROKM.BIK` по `GAME.subTitles`, ключи `$INTRO_SUBTITLE_*`/`$OUTRO_SUBTITLE_*` из new DAT; проверить формат SRT и `DLG_CONVERSATION.TGA`.
16. **`ZLOCALIZEDLOGENTRIES`** — хранение/восстановление описаний журнала в сейвах 2.0; проверить, как new DAT формирует записи (`OCLOGTOPIC.M_STRDESCRIPTION` и др.).
17. **`GOTHICENGINEIMPROVELOADSPEED`** — не портировать (ускорение загрузки оригинального движка).

### 7.3. Главные риски

- **AI-очередь 2.0** (`AI_WAITTILLEND`, `AI_AIMAT`, `AI_SHOOTAT`, `AI_SND_PLAY*`, `AI_DROPITEM`): частичная/синхронная реализация в порте ломает сцены и бои; `AI_WAITTILLEND` — самая массовая функция.
- **Скриптовые обёртки KmLib и `INIT_MOD`**: `MEM_FATAL` при `ARCHOLOSPATCHESAPPLIED == 0`, `LOADLIBRARY`/`GETPROCADDRESS`, `CALL__CDECL` с нулевыми указателями; если не обработать — падение на старте или молчаливое отключение музыки/ачивок/хардкора.
- **`WLD_REMOVEITEM`**: `assert(user_ptr)` и семантика удаления конкретного экземпляра; 212 вызовов в 2.0.
- **3D-звук на 3DS**: `setPosition`/listener — no-op, влияет на `SND_PLAY3D`, `AI_SND_PLAY*` и `NPC_CANSEESOURCE`.
- **`MDL_STARTFACEANI`**: UB при `-1.0`, null-deref, зависимость от face-анимаций.
- **`HLP_STRCMP`**: регистрозависимость против оригинала.
- **Проверка целостности/Windows-специфика KmLib** (`MapFileAndCheckSumW`, `SetProcessWorkingSetSize`, `USER32`/`MessageBoxA`, `zGamePad.dll`, `KmSteam/Gog/Discord.dll`) — на 3DS не переносится; нужно вырезать/заменить.

### 7.4. Что осталось неясным / требует проверки

- Точная логика `0xb520` (`Gothic2.exe 0x465270`) и строки `0x10015cb0` в `InitializeMenu` (вероятно, проверка `INTERNAL`/`3D`/`gameStartsKm`-аналога); в дампе рядом `\x00\x00\x00D` — не интерпретировать как строку без проверки.
- Назначение хуков `0x7acdb0`, `0x7b0330`, `0x7b2200`, `0x7af620`, `0x43d620/0x43d7b0/0x43dd80`, `0x42b940` (и `0xea40`/`0xeb10`/`0xebe0`/`0xecb0`) в KmLib.
- Точный выбор `CREDITS.STXT` vs `CREDITSMODOFTHEDECADE.STXT` и роль `FONT_CREDITS_DEFAULT.TGA`.
- Формат `INTROKM.SRT`/`OUTROKM.SRT`: ключи `$…` или готовый текст; роль `DLG_CONVERSATION.TGA`.
- Точная семантика `AI_SND_PLAY*`/`AI_AIMAT`/`AI_SHOOTAT` в оригинальном движке (GMC: queued; старый движок подтверждает очередь для `AIMAT`/`SHOOTAT`).
- Поведение `WLD_REMOVEITEM` при definition-символах и нескольких экземплярах; как new DAT использует возврат 1/0.
- `NPC_CANSEESOURCE` на 3DS при отсутствии 3D-позиционирования звука.
- Доходит ли legacy-VM бейкера (`tools/bake/populate.cpp`) до `INIT_MOD`/`INIT_GLOBAL` и как обрабатывает `MEM_FATAL(ERROR_UNION)`; нужно ли добавить заглушки 13 функций в `script_check.cpp`.
- Точный список новых/изменённых externals помимо 13 (например, `WLD_REMOVENPC` +4, `NPC_HASRANGEDWEAPONWITHAMMO` −1) и их влияние на порт.

---

## Приложение. Временные артефакты анализа (вне репозитория)

Каталог: `C:\Users\vasya\AppData\Local\Temp\opencode\`

- `new_GOTHIC.DAT`, `old_GOTHIC.DAT`, `audit_full.py`, `datstats.py` — распарсенные DAT и парсер.
- `audit_targets.txt`, `audit_freq.tsv`, `audit_gs_binds.txt`, `audit_initmod.txt`, `audit_patch_callbacks.txt`, `audit_credits_funcs.txt` — результаты по 13 функциям, частотам, KmLib/скриптам.
- `km_analyze2.txt`, `km_hooks_new.txt`, `km_hookpairs.txt`, `km_new_summary*.txt`, `km_old_strings.txt`, `km_new_strings.txt`, `km_strings_diff.txt`, `km_initmenu_new.txt`, `km_misc_dis.txt`, `km_xrefs_new.txt`, `km_xrefs_old.txt` — анализ KmLib.
- `plugin_pe_summary.txt`, `plugin_strings_filtered.txt`, `plugin_ctx.txt`, `zcredits_ctx.txt`, `zcredits_funcs.txt` — анализ плагинов.
- `km_plugins_extracted\`, `union_src\` — распакованные DLL и `.D`-исходники Union.
- `ZARCHOLOS.PATCH` — копия патча.
