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

Дальше (M1): подключить реальные `GameScript`/`GameSession`/`World`/`Npc` из `g3og` к
host-рантайму через engine-адаптер (Tempest/Bullet/ZenKit и наши системы рендера,
коллизий, звука и ввода) — без правок файлов OpenGothic.
