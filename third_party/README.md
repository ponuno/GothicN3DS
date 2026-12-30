# Сторонний код

Небольшие библиотеки лежат в репозитории как есть, без правок.

| Каталог | Что это | Где используется | Лицензия |
|---|---|---|---|
| `lz4/` | LZ4: `lz4.c` (распаковка), `lz4hc.c` (сильное сжатие) | рантайм — только `lz4.c`; конвертер — оба | BSD 2-Clause, см. `lz4/LICENSE` |
| `rg_etc1/` | Кодировщик ETC1 Рича Гелдрайха | только конвертер | zlib, текст в конце `rg_etc1.h` |
| `stb/` | `stb_image_write.h` (запись PNG), `stb_vorbis.c` / `stb_vorbis.h` (Ogg Vorbis) | только ПК-сборка рантайма | MIT / public domain, см. `stb/LICENSE` |

ZenKit (MIT) в репозиторий не входит: CMake скачивает закреплённую ревизию при настройке сборки.
На консоль он не попадает, им пользуется только конвертер.

## OpenGothic (новая логика игры)

`third_party/OpenGothic/` — git submodule с [Try/OpenGothic](https://github.com/Try/OpenGothic)
(лицензия MIT, Copyright (c) 2019 Try; текст в `third_party/OpenGothic/LICENSE`). Каталог
используется как read-only upstream: локальные адаптеры и замены лежат в `port/`, обновление
и проверка пересечений — `scripts/opengothic_update.sh`, описание архитектуры —
`docs/OPENGOTHIC_PORT.md`.

## Сторонние изображения

`scripts/ui_icons/` — иконки кнопок нижнего экрана (swap-bag, book-cover, breastplate)
с [game-icons.net](https://game-icons.net), автор Lorc, лицензия
[CC BY 3.0](https://creativecommons.org/licenses/by/3.0/); подробности в
`scripts/ui_icons/README.md`. Из них `scripts/make_ui_icons.py` делает
`engine/ui_icons.h`.

## Сторонние шрифты

`scripts/fonts/GothicII-NK.ttf` — шрифт интерфейса Gothic 2 «Ночь ворона»:
латиница, польский набор и обычные знаки; кириллицы, немецких умлаутов и
стрелок в нём нет. Для них берётся Alegreya: Alegreya Medium (текст) и
Alegreya Bold (заголовки), Copyright 2011 The Alegreya Project Authors
(https://github.com/huertatipografica/Alegreya), лицензия
[SIL OFL 1.1](https://openfontlicense.org), текст в `scripts/fonts/OFL.txt`.
Из этих шрифтов `scripts/make_font.py` делает `engine/ui_font.h`: символ
берётся из Gothic, если он есть в его cmap, иначе из Alegreya; базы
выравниваются по разнице подъёмов. Подробности — `scripts/fonts/README.md`.

## Справочные источники

Поведение героя и камеры (правила смены анимаций, движение от корневой кости, схема камеры, скорость поворота, тяготение) сверено с исходниками [OpenGothic](https://github.com/Try/OpenGothic) (лицензия MIT). Оттуда же взяты порядок запуска скриптов мира (герой, `STARTUP_…`, `INIT_…`, расстановка по распорядку) и правило вариантов текстур у тел, доспехов и голов. Код оттуда в проект не включён.

Виртуальная машина Daedalus в `engine/script.cpp` написана заново, но ведёт себя как интерпретатор ZenKit (`DaedalusVm`): порядок операндов, выравнивание стека при возврате из функции, ответ на вызов нереализованной внешней функции. Это проверяется тестами и при каждом запекании — обе машины исполняют одни и те же скрипты, результаты сравниваются.
