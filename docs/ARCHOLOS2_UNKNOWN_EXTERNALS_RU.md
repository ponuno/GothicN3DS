# Аудит `unknown external` в Archolos 2.0

Дата: 22.12.2026. Контекст: `C:\gothic3ds`, production-ветка порта
OpenGothic + Legacy renderer, 3DS/Azahar.

## Метод

1. Собраны все строки `ASMINT_OP_call: unknown external function: ...` из
   Azahar-прогонов 2.0 (старт Mainland, диалог Йорна, сценарий
   `run_hooktest9`).
2. По 2.0 `GOTHIC.DAT` дизассемблированы функции-обёртки Ikarus
   (`CALL__THISCALL` / `CALL__CDECL` / `CALL__STDCALL`), определены
   значения const-символов, адреса и вызывающие функции.
3. Для значимых методов зарегистрированы нативные обработчики в
   `port/opengothic/3ds/game/compatibility/directmemory.cpp`
   (`DirectMemory::setupArcholosExternalCompat`). Для PC-only/визуальных
   заглушек возвращается `0`; в `Cpu32::callFunction` добавлен безопасный
   сброс `eax = 0` для неизвестных вызовов вместо утечки старого `EAX`.
4. Проверено на host (`test_og_script`) и в Azahar (`run_exttest2`).

## Обработанные внешние вызовы

| Внешний вызов | Где вызывается в 2.0-скриптах | Решение |
|---|---|---|
| `MEM_MESSAGEBOX.WINAPI__MESSAGEBOX_G2` / `_G1` | `MEM_MESSAGEBOX` (`MEM_INFOBOX`, `_BIN_ERR`) | PC-only WinAPI MessageBox; `register_stdcall`-заглушка, возврат `0` |
| `OCNPC__DROPALLINHAND` | `OCNPC__DROPUNCONSCIOUS_HOOK`, `OCNPC__DODIE_HOOK` | `oCNpc::DropAllInHand`; порт уже сбрасывает оружие/щит/факел в `Npc::onNoHealth` после хука; thiscall-заглушка |
| `OCNPC__GETMODEL` | `OCNPC_GETTIMESCALE`, `ANIISACTIVE`, `NPC_STARTANIMATION` | Возвращает синтетический handle модели = адрес NPC-инстанса; для `npcAt` совместим |
| `ZCMODEL_ANIISACTIVE` | `ANIISACTIVE` → `RANDOMFAI_NOFIGHTANIMATION`, `ONDAMAGE_*` | Проверка активной анимации по слоям `Pose` (`Npc::isAnimActive`), возврат `0/1` |
| `ZCMODEL_STARTANIMATION` | `NPC_STARTANIMATION`, `MOB_STARTANIMATION` | Для NPC запускает `Npc::playAnimByName(..., BS_NONE)` и возвращает успех; для MOB пока `0` |
| `OCNPC__REMOVEEFFECT` | `KILLSUMMONEDNPCS`, `ZCCSCAMERA__ONTRIGGER_HOOK`, `FIREMAGIC_AFTERBURNDMG_*` | Загружает `VisualFx` по имени (`VOB_MAGICBURN` и т.п.) и вызывает `Npc::stopEffect` |
| `OCNPC__PUTINSLOT` | `REFRESHBOWQUIVERMODEL`, `REFRESHCBOWQUIVERMODEL`, `REFRESHGOBBOQUIVERMODEL`, `ONDAMAGE_TIMEDPOTION*` | Визуальные слоты колчана/предметов; порт использует собственную модель экипировки; заглушка `0` |
| `OCNPC__REMOVEFROMSLOT` | `REMOVEQUIVER`, `_EVT_QUIVER_UNEQUIP` | То же; заглушка `0` |
| `ZCINPUT_WIN32__CLEARKEYBUFFER` | `SPELL_PICKLOCK_CLEARKEYBUFFER` | Вводом владеет порт (`KeyCodec`); заглушка `0` |
| `zCOption::Parm` (2.0: `4608624`) | `ZCOPTION__PARM` ← `INIT_KMLIB` (`"DEBUGLIB"`) | Заглушка `0` (загружается обычный `KmLib.dll`, не debug) |
| `zCMenuItemList::DeleteContent` (2.0: `5136064`) | `ZCMENUITEMLIST__DELETECONTENT` ← `BESTIARY_SETTOPICS`, `BOUNTYLOG_SETTOPICS` | UI-очистка; у порта собственный дневник/`PortUi`; заглушка `0` |
| `zCWorld::RemoveVob` (`MEM_DELETEVOB`, G1 `7171824`, G2/2.0 `7864512`) | `REFRESHBOWQUIVERMODEL`, `REFRESHCBOWQUIVERMODEL`, `REFRESHGOBBOQUIVERMODEL`, `ONDAMAGE_TIMEDPOTION*` | `WLD_INSERTOBJECT` в порте no-op, VOB-колчаны не создаются; заглушка |
| `zCActiveSnd::RemoveSoundByVobSlot` (2.0: `5207104`) | `STOPALLSOUNDSBYNPCSLOT` ← `ZS_SIT_FLUTE_LOOP`, `ZS_SIT_FLUTE_SILBACH_LOOP` | cdecl-заглушка `0`; звук управляется звуковым бэкендом порта |

## Проверка

- Host: `test_og_script` 2.0 — **819/0**, 1.2.11 — **423/0**;
  `g3ds-og-host` Mainland 2.0 — exit 0.
- Azahar (`azahar20\run_exttest2\g3og.log` и финальный
  `azahar20\run_finalprod2\g3og.log`):
  - `archolos hooks: registered=112 handled=112 unimplemented=0`;
  - `runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1`;
  - 3 реплики Йорна; `run: frame 120`, **8.67 FPS**;
  - `unknown external` — **0**; `alloc: fail`/`bad_alloc`/`EngineHook failed` — 0.
- Для `ZCMODEL_STARTANIMATION`/`ANIISACTIVE` и остальных заглушек
  адреса именованных символов резолвятся из `GOTHIC.DAT`; числовые адреса
  2.0 совпадают с наблюдаемыми в 1.2.11 (проверено аудитом старого DAT).

## Остаточные ограничения

- `OCNPC_GETTIMESCALE` — обёртка читает `MEM_ReadInt(modelPtr+508)`; в 2.0
  DAT вызовов не найдено, отдельный обработчик не требуется.
- `MOB_STARTANIMATION` использует тот же `ZCMODEL_STARTANIMATION`, но
  мобовый handle пока не отображается на `Interactive` (возвращается `0`).
- `STOPALLSOUNDSBYNPCSLOT` — no-op; в редких сценах с флейтой звуковой
  цикл может завершаться только по таймауту/смене трека.
- При появлении нового неизвестного вызова `Cpu32::callFunction` пишет
  строку один раз на адрес и возвращает `0` в `EAX`, не ломая стек.
