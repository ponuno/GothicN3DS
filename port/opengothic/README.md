# port/opengothic

Мост между нашей платформой/рендером и исходниками OpenGothic.

Здесь живут только наши файлы:
- адаптеры (`Tempest`-совместимые заголовки, обёртки над нашим `World`, `Npc`, `Model`, `Audio`, `Video`);
- реализация загрузки данных из `data.pak` для объектов OpenGothic;
- собственные заголовки/хуки, подключаемые к out-of-tree копии upstream при сборке.

Не кладите сюда копии файлов OpenGothic: для замены файла upstream используйте
`port/overlay/`, для точечного изменения — `port/patches/`.

Цель — собирать логику OpenGothic (начиная с `common/game/*` и `DaedalusVm`) без правок
`third_party/OpenGothic`, сначала на host, потом на 3DS.

## Текущее состояние (M0/M1)

- Все `.cpp` из `third_party/OpenGothic/common/` (game, world, graphics, physics, sound,
  ui, utils, dmusic, bink, gothic, resources и т.д.) компилируются в статическую
  библиотеку `g3og` **без изменений исходников**; в out-of-tree копии к ним применяется
  только наш `Tempest/Log` shim (граница движка).
- Исключён пока один файл — `common/graphics/shaders.cpp`: ему нужен сгенерированный
  GLSL-компилятором `shader.h` (это часть рендер-бэкенда, которую заменит наш PGL/PICA
  слой).
- `test_og_script` грузит настоящий `GOTHIC.DAT` через OpenGothic-совместимый
  `zenkit::DaedalusVm` и проверяет символы, `SvmDefinitions`, `SpellDefinitions` и
  загрузку через оба входа (`loadMemory`/`loadFile`). Результат: 18 проверок, 0 ошибок.

- `g3ds-og-host` — headless host-рантайм: реальные `Gothic`/`Resources`/`GameSession`/
  `GameScript`/`World`/`Npc` из `g3og` слинкованы с нашим адаптером границы Tempest
  (`src/tempest_headless.cpp`: headless Device/Pixmap/Sound/UI + настоящие чистые файлы
  Tempest: math, IO, handles, Encoder). Запуск на оригинальных данных Gothic выполняет
  `GameSession` и startup-скрипты (`startup_global`, `startup_world`, `init_global`,
  `init_world`): на `world.zen` создаётся 1026 NPC и герой (`world=world.zen npcs=1026
  hero=yes`). Шейдерный `common/graphics/shaders.cpp` заменён port-заглушкой
  `src/og_shaders_stub.cpp` (рендер-бэкенд).

Дальше (M1+): заменить headless-часть адаптера реальным рендером/физикой/звуком порта,
перенести загрузку данных на `data.pak` и перейти к сверке логики NPC/диалогов/боя.
