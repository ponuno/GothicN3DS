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
  hero=yes`).
- `common/graphics/shaders.cpp` теперь компилируется **без изменений** в составе `g3og`
  (вместо заглушки `og_shaders_stub.cpp`, которая удалена); для сгенерированного upstream
  `shader.h` используется тонкий port-заголовок `compat/shader.h`. Реальный
  `Renderer`/`WorldView`/`Encoder<CommandBuffer>` выполняется на нашем Tempest-адаптере
  и пишет кадр `400x240` (`renderer=OpenGothic ... nonblack=96000`); полноэкранные
  проходы в CPU-адаптере выполняются как pass-through blit, геометрия сцены пока не
  растеризуется нашим gfx_soft-бэкендом.

- `src/tempest_port_backend.cpp` заменяет headless-заглушки реальным адаптером порта:
  - `Device`/`Texture2d`/`Attachment`/`ZBuffer`/`StorageImage`/`CommandBuffer` работают
    на CPU-поверхностях (`PortTexture`, `PortCommandBuffer`), `Pixmap` хранит реальные
    пиксели, читает DDS, сохраняет PNG через `stb_image_write`;
  - `Sound` декодирует WAV (8/16 бит), `SoundDevice::load` создаёт `SoundEffect`,
    который играет через платформенный `g3::AudioOut` (`HostAudio` на PC);
  - `Device::readPixels` возвращает реальные пиксели текстур/вложений.
- `g3ds-og-host --pak data.pak [--world N] [--frames N] [--out frame.png]` грузит
  наш `data.pak` через `g3::Pak`/`g3::App`, рендерит кадр нашим софтверным рендером
  (`gfx_soft`, 400x240) и сохраняет PNG через `Tempest::Pixmap`. Проверено на
  синтетическом `data.pak` (416 записей, `script=yes`): `frame=...png 400x240
  nonblack=96000`, PNG 92953 байта, сигнатура `89504E47`.
- `test_og_backend` (CTest `opengothic_backend`): 19 проверок адаптера
  Pixmap/Texture/Attachment/CommandBuffer/Sound/AudioOut, 0 ошибок.

Дальше (M1+): перенести на этот адаптер рендер сцены OpenGothic (`Shaders`/draw
commands) вместо CPU-заглушек, затем перевести загрузку мира/ресурсов OpenGothic на
`data.pak` и перейти к сверке логики NPC/диалогов/боя.
