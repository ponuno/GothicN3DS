# Archolos 2.0: Legacy главное меню и ролик интро в OpenGothic runtime

Дата: 22.12.2026. Контекст: `C:\gothic3ds`, production-ветка
OpenGothic runtime + Legacy renderer, 3DS/Azahar.

## Что сделано

### Главное меню

- В `OpenGothicRuntime` (`port/opengothic/src/og_runtime.cpp/.h`) возвращено
  Legacy-меню запуска: `g3::StartMenu` над `STARTSCREEN`, построенное из
  `script/menu` (2.0 `MENU.DAT`, `MENU_MAIN`) и картинок `pic/*` из
  `legacy.pak` (`PortUi::pak()`).
- Пункты 2.0: `New Game`, `Load Game`, `Options`, `Intro`, `Credits`,
  `Quit Game`; в правом нижнем углу `v2.0` (`GAME_VERSION_NAME`).
- `New Game` закрывает меню и запускает мир (очередь `IntroKm.bik`,
  поставленная при создании `GameSession`, удерживается, пока меню открыто).
- `Load Game` открывает `g3::Menu::PAGE_LOAD` над старт-экраном
  (`B` возвращает в меню), загрузка закрывает меню и сбрасывает
  отложенное интро.
- `Options` открывает `g3::Menu::PAGE_OPTIONS` над старт-экраном.
- `Intro` проигрывает `IntroKm.bik` и после окончания/пропуска возвращает
  в главное меню.
- `Credits` отдаёт `PortUi::openStartCredits()` (STXT MOTD + BASE) и после
  закрытия возвращает в главное меню.
- `Quit Game` завершает приложение.
- Управление в меню: D-Pad/Circle Pad — выбор, `A` — подтвердить, `B`/`START`
  — назад/закрыть подстраницу. Кнопка, закрывшая меню, не попадает в игру
  (`swallowMenuButtons`).
- Для автотестов без меню: удержать `L` при старте или положить
  `sdmc:/3ds/gothic3ds/nostartmenu.flag` (обычный запуск всегда показывает
  меню). `OpenGothicConfig::startMenu` по умолчанию `true`; host-harness
  передаёт `false` (есть `--start-menu` / `--start-menu-confirm`).
- `StartMenu::load(pak, withIntroCredits)` получил необязательный флаг:
  `Intro`/`Credits` включаются только в OpenGothic runtime, старый
  собственный движок (`OPENGOTHIC=0`) сохраняет прежнее поведение и тесты.
- В `OpenGothicRuntime::render()` добавлен отдельный путь
  `renderOverlayOnly()` для старт-экрана, видео и титров: рисуется пустой
  кадр + UI (как Legacy `App::renderStartMenu`/`renderVideo`), без рендера
  мира и без запуска render-thread.

### Ролик интро

- `PLAYVIDEO("IntroKm.bik")` из `GameSession`/скриптов ставит видео в
  очередь; пока активно главное меню, `runtime.tick` её не запускает.
  После `New Game` (или выбора `Intro`) `startVideoPlayback` запускает
  `g3::VideoPlayer` из `video.pak`; `tick` обновляет видео и ждёт
  завершения/пропуска (`A`/`B`/`START`), `render` показывает только кадр
  видео и субтитры.
- Субтитры `video/srt/introkm`/`outrokm` из `legacy.pak` проигрываются
  через `PortUi::updateVideoOverlay`/`drawTop` с учётом
  `GAME.subTitles`.
- `loadSlot` очищает очередь видео (`clearVideoRequests`,
  `pendingVideoPlay`), чтобы загрузка сейва не показывала стартовое интро.
- Для 2.0 собран production `video.pak` из `KM_Videos.mod` (ffmpeg +
  `g3ds-bake world`, `--video-fps 15 --video-size 400x240`, звук 22050 Гц):
  - `video/introkm`: 400x224, 3057 кадров (204 с), звук есть, 30.5 МБ;
  - `video/outrokm`: 400x224, 605 кадров (40 с), звук есть, 4.5 МБ;
  - файл: `C:\Users\vasya\AppData\Local\Temp\opencode\vid20\video.pak`,
    36 675 332 Б, SHA-256
    `B81B5786FF7A1077A8E928B2FC454CCE044404CF87DF3613368C2681ECFF6C6A`.
  Его нужно положить на SD как `sdmc:/3ds/gothic3ds/video.pak` (рядом с
  `data.pak`/`legacy.pak`).
- В `ogLogLineShouldFlush` добавлены префиксы `start menu:` и `video`,
  чтобы диагностика меню/видео сразу попадала в `g3og.log`.

## Проверка

- **Host, 2.0 legacy.pak** (`g3ds-og-host -g <vfs> -w ARCHOLOS_MAINLAND.ZEN
  --vfs-pak legacy20_prod.pak`):
  - `--start-menu --frames 1 --out startmenu3.png`: exit 0, 400x240,
    `nonblack=96000 distinctColors=144`; на кадре Legacy-меню 2.0
    (`New Game / Load Game / Options / Intro / Credits / Quit Game`, `v2.0`).
  - `--start-menu-confirm --frames 1`: `start-menu confirm result=1 active=0`
    (Closed), после подтверждения рендерится мир (`nonblack=95866`).
  - `test_og_script`: 2.0 — **819/0**, 1.2.11 — **423/0**.
- **Azahar, меню 2.0** (`azahar20\run_startmenu`): production 3DSX 22.12,
  `data.pak` VFS 2.0, `legacy.pak` `legacy20_prod.pak`, `collision20`,
  `video.pak`:
  - `start: GameSession ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 player=yes`;
  - `start menu: active items=9 script=1 background=1 frame=0 continue=0`;
  - `run: runtime.start ok ... npcs=2275 hero=1`;
  - снимок `run_startmenu\menu.png` (400x480) показывает Legacy-меню на
    верхнем экране и консоль запуска на нижнем.
- **Azahar, ролик интро** (`azahar20\run_introonly`, с
  `nostartmenu.flag` для автоматического старта мира):
  - `run: runtime.start ok ... npcs=2275 hero=1`;
  - `video start: IntroKm.bik`;
  - снимки `run_introonly\intro1.png`/`intro2.png`: кадры ролика 2.0 и
    субтитр `During the long years of his reign, Rhobar was able to defeat
    all foes of his realm. All except one.` (текст из `$INTRO_SUBTITLE_2`
    через `video/srt/introkm`).
- **Azahar, регресс мира с финальным 3DSX** (`azahar20\run_worldonly`, с
  `nostartmenu.flag`, `video.pak` временно убран):
  - `archolos hooks: registered=112 handled=112 unimplemented=0 invoked=0 failed=0`;
  - `start: GameSession ok ... npcs=2275 player=yes`;
  - `start: Legacy deferred preload done`, `legacy frame 1..5`, `run: frame 0..7`,
    снимок `run_worldonly\world.png`; `alloc: fail`/`bad_alloc` — 0.
- **Финальные артефакты:** `gothic3ds.3dsx` 20:44, 6 112 676 Б, SHA-256
  `8EA490ABBB2E72AB46F7AE9D289599EAE78FE5AD92992ABCBCEE04E59DD3745E`;
  `gothic3ds.cia` 20:45, 3 668 416 Б, SHA-256
  `A9AA0766A6F610D3E0AA525A22CB6051FB3B4F64F977A662F92CC4856ED6E053`
  (exheader L2/804/core2 проверен).
- **Ограничения:** на реальной New 3DS меню/ввод/ролик ещё не проверялись
  (нужна установка финальных 3DSX/CIA и `video.pak` на SD); полный проход
  кампании и переходы между мирами вне рамок этой проверки. Пункт `Intro`
  из меню проверен косвенно (та же ветка `startVideoPlayback`), `New Game`
  проверен на host (`result=1`, меню закрывается) и через запуск интро из
  очереди `GameSession` в Azahar (`run_introonly`). Автоматическая отправка
  нажатия `A` в окно Azahar не сработала (ограничение инъекции ввода
  эмулятора, не игры), поэтому `run_worldonly` запускался с
  `nostartmenu.flag`, а меню проверено снимком `run_startmenu\menu.png`.
  В синтетическом `test_core` (`OPENGOTHIC=0`) поведение старого меню не
  менялось.
