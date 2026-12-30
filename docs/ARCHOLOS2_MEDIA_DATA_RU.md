# Archolos 2.0: медиа-данные титров и субтитров в `data.pak`

Дата: 2026-12-21. Зона: `tools/bake/*`, корневой `CMakeLists.txt` (только новая
строка в `G3DS_BAKE_SOURCES`), `tests/*`, временные файлы в
`C:\Users\vasya\AppData\Local\Temp\opencode\mediabake\`, этот отчёт.

Рантайм-код (`port/opengothic`, `platform/3ds`, `engine`) не менялся: задача —
подготовить данные в `data.pak`, чтобы следующий поток сделал по ним экран
титров и субтитры видео.

## 1. Что добавлено в `data.pak` (world bake)

Все записи добавляются в конце world-bake (после миров, скриптов, шрифта и
камеры), **только если соответствующие файлы есть в смонтированном VFS**
(`ZenGame`), с учётом приоритета `.mod`: `openZenGame` монтирует `.mod` с
`VfsOverwriteBehavior::ALL`, поэтому версия из `KM_Credits.mod` /
`KM_Videos.mod` перекрывает базовые архивы. Если файлов нет (Gothic 1/2,
Archolos 1.2.11), `importZenMedia` возвращает `false` без сообщений и
предупреждений; в pak ничего не добавляется.

| Имя в `data.pak` | Тип | Источник в VFS | Размер (Archolos 2.0) | Формат/кодировка |
|---|---|---|---|---|
| `credits/stxt/base` | `ASSET_BLOB` (0) | `_WORK/DATA/CREDITS.STXT` (`KM_Credits.mod`) | 28 832 Б | сырые байты как есть: **UTF-8 без BOM**, CRLF, 1 324 строки, 582 не-ASCII байта |
| `credits/stxt/motd` | `ASSET_BLOB` (0) | `_WORK/DATA/CREDITSMODOFTHEDECADE.STXT` (`KM_Credits.mod`) | 37 233 Б | сырые байты как есть: **UTF-8 без BOM**, CRLF, 2 006 строк, 1 374 не-ASCII байта |
| `video/srt/introkm` | `ASSET_BLOB` (0) | `_WORK/DATA/VIDEO/INTROKM.SRT` (`KM_Videos.mod`) | 1 006 Б | сырые байты: ASCII, CRLF, 71 строка, 18 реплик `$INTRO_SUBTITLE_1..18` |
| `video/srt/outrokm` | `ASSET_BLOB` (0) | `_WORK/DATA/VIDEO/OUTROKM.SRT` (`KM_Videos.mod`) | 218 Б | сырые байты: ASCII, CRLF, 15 строк, 4 реплики `$OUTRO_SUBTITLE_1..4` |
| `font/font_credits_default` | `ASSET_BLOB` (0) | `_WORK/DATA/TEXTURES/_COMPILED/FONT_CREDITS_DEFAULT.FNT` (`KM_Textures.mod`) | 4 387 Б | сырой `.FNT` (ZenGin font, 256 глифов) |
| `font/font_credits_heading` | `ASSET_BLOB` (0) | `.../FONT_CREDITS_HEADING.FNT` | 4 387 Б | сырой `.FNT` |
| `font/font_credits_heading2` | `ASSET_BLOB` (0) | `.../FONT_CREDITS_HEADING2.FNT` | 4 388 Б | сырой `.FNT` |
| `font/font_credits_small` | `ASSET_BLOB` (0) | `.../FONT_CREDITS_SMALL.FNT` | 4 385 Б | сырой `.FNT` |
| `tex/<stem>` | `ASSET_TEXTURE` (1) | `KM_Textures.mod` / `Textures.vdf` (`<NAME>-C.TEX`) | 87 записей | G3TX (`g3ds/tex.h`): `TexHeader` + PICA ETC1/ETC1A4 мипы |

Имена `ASSET_BLOB`/`ASSET_TEXTURE` не конфликтуют с существующими: проверка
`PakWriter::add` на коллизии хешей пройдена, для `tex/<stem>` дополнительно
стоит `if (pak.has(name)) skip` (если текстура с тем же именем уже запечена
миром, она не перезаписывается).

### Кодировка и структура STXT/SRT

- Оба STXT — валидный UTF-8 без BOM, переводы строк CRLF (`\r\n`), без
  одиночных LF. Кодировка не менялась, байты сохранены 1:1 (включая `/*`
  комментарии-примеры тегов в начале файлов).
- Не-ASCII символы в STXT (польские/диакритические буквы в именах и текстах)
  уже в UTF-8 — перекодировать в CP1250/CP1251 не нужно. Если рантайм-парсер
  работает с UTF-8, строки можно показывать напрямую.
- SRT — ASCII, CRLF, без BOM, без перекодирования. Текст реплик в SRT — только
  ключи `$INTRO_SUBTITLE_N` / `$OUTRO_SUBTITLE_N`; тексты лежат в строковых
  символах `GOTHIC.DAT` (`INTRO_SUBTITLE_1..18`, `OUTRO_SUBTITLE_1..4`, без
  `$`). В бейкере ключи не разворачиваются: язык/версия DAT выбирается
  рантаймом.
- Бейкер не парсит и не нормализует STXT/SRT; он лишь извлекает из не
  комментарных строк STXT значения тегов `[font=...]`, `[image=...]`,
  `[background=...]` (`clear` и комментарии `/* ...` пропускаются), чтобы
  запечь используемые текстуры. Сами файлы остаются сырыми.

## 2. Как читать данные в рантайме

`data.pak` читается существующим `g3::Pak` (`core/include/g3ds/pak.h`).
Например, в `PortUi::Impl` уже есть открытый `impl_->pak` (`og_ui.cpp`).

### 2.1. STXT и SRT

```cpp
const g3::PakEntry* e = pak.find("credits/stxt/base"); // или motd, video/srt/introkm, video/srt/outrokm
void* raw = pak.readAlloc(*e);                         // e->size байт, free() после использования
// или std::vector<u8> buf(e->size); pak.read(*e, buf.data());
```

- `credits/stxt/base` → показывать для `MENU_CREDITS_BASE` (как
  `CREDITS.STXT`).
- `credits/stxt/motd` → показывать для `MENU_CREDITS_MOTD` (как
  `CREDITSMODOFTHEDECADE.STXT`).
- `video/srt/introkm` / `video/srt/outrokm` → SubRip для `INTROKM.BIK` /
  `OUTROKM.BIK`; при выводе строки вида `$NAME` искать символ `NAME` (без `$`)
  в строковых символах `GOTHIC.DAT` (уже загружен `GameScript`/`ScriptVm`).
- Комментарии STXT: строки, начинающиеся (после пробелов) с `/*`,
  игнорировать. Теги `[font=...]`, `[image=...]`, `[background=...]`,
  `[color=...]`, `[format=...]`, `[columns=N]`, `[card=N]`, `[space=N|page]`,
  `[music=...]`, `[track=...]` и закрывающие `[xxx\]` — по таблице из
  `docs/ARCHOLOS2_KMLIB_PLUGINS_RU.md` §3.1.2. Разбор — задача рантайма
  (сейчас его нет).

### 2.2. Текстуры

Все 87 текстур — обычные `ASSET_TEXTURE` с именем `tex/<lower stem>` (например
`FinalBoard_City_Think.tga` → `tex/finalboard_city_think`,
`DLG_CONVERSATION.TGA` → `tex/dlg_conversation`,
`FONT_CREDITS_HEADING.TGA` → `tex/font_credits_heading`). Есть два
существующих пути:

1. **Напрямую из `data.pak`** (как `og_ui.cpp` читает `icon/*` и `font/ui`,
   или `loadUiPicture` из `engine/start_menu.cpp`):
   - `const g3::PakEntry* te = pak.find("tex/dlg_conversation");` —
     `te->type == g3::ASSET_TEXTURE`, размер ≥ `sizeof(g3::TexHeader)`.
   - Заголовок `g3::TexHeader` и данные мипов — PICA ETC1/ETC1A4 (см.
     `core/include/g3ds/tex.h`, `docs/FORMATS.md`).
   - На 3DS можно загрузить PICA-данные в `C3D_Tex` (как мировые текстуры);
     на хосте/для `gfx::uiTextureCreate*` — декодировать уровень 0 через
     `g3::texDecodeLevel(h, data, 0, rgba)` в RGBA8 и упаковать в формат
     UI-текстуры. У `FONT_CREDITS_*` установлен `TEXF_ALPHA_TEST`,
     формат `TEX_ETC1A4` (битовая маска альфы для букв); у фонов/логотипов —
     `TEX_ETC1` (непрозрачные).
2. **Через существующий мост OpenGothic `materializeBakedTextures`**
   (`port/opengothic/src/pak_vfs.cpp`): при старте он конвертирует **каждую**
   `ASSET_TEXTURE` в `_work/Data/Textures/_compiled/<UPPER_BASENAME>.DDS`
   (ETC1 → RGBA8 DDS). То есть открытый путь `ogFindVfs` /
   `Resources::loadTexture` видит:
   - `Resources::loadTexture("DLG_CONVERSATION.DDS")`
   - `Resources::loadTexture("FONT_CREDITS_HEADING.DDS")` и т.д.
   - `Resources::loadTexture("FINALBOARD_CITY_THINK.DDS")`
   - `Resources::loadTexture("CREDITS_LOGO_01.DDS")`
   **Важно:** имя для этого пути должно оканчиваться на `.DDS`; запрос
   `Resources::loadTexture("FINALBOARD_CITY_THINK.TGA")` сначала ищет
   `...-C.TEX` в VFS (оригинальный архив, если он смонтирован), а не наш
   `tex/` entry. Для прямого чтения из `data.pak` используйте `pak.find("tex/...")`.

`loadUiPicture` (`engine/start_menu.cpp`) сейчас читает только `pic/<name>` в
формате `PicHeader` (RGB555/RGBA4), поэтому просто передать ему
`tex/finalboard_city_think` нельзя: следующему потоку нужен либо новый
хелпер, читающий `ASSET_TEXTURE` (G3TX), либо загрузка через
`Resources::loadTexture("*.DDS")`.

### 2.3. Шрифты титров

`font/ui` (существующий атлас оверлея) на Archolos 2.0 не запекается
(`font: not baked`: глифы не влезают в 256×512) и заменять его мы не стали.
Для титров вместо этого сохранены:

- сырые `.FNT`: `font/font_credits_default`, `font/font_credits_heading`,
  `font/font_credits_heading2`, `font/font_credits_small` — байты из
  `KM_Textures.mod` (формат ZenGin: `1\n<name>\n<uint height><uint count>`
  затем `count` ширин байтами, `count` пар uv0 и `count` пар uv1; обычно 256
  глифов, индекс = байт Windows-1252/кодовой страницы, uv нормированы 0..1);
- их листы: `tex/font_credits_default`, `tex/font_credits_heading`,
  `tex/font_credits_heading2`, `tex/font_credits_small` (ETC1A4).

Рантайм может либо разобрать `.FNT` + рисовать листом (масштабируя под
400×240), либо отрисовать титры встроенным/оверлейным шрифтом и
использовать эти листы только для заголовков/логотипов. `DLG_CONVERSATION.FNT`
в архивах игры нет (есть только `DLG_CONVERSATION.TGA`/`-C.TEX`), поэтому для
субтитров нужны либо встроенные метрики, либо шрифт `font/ui`/свой.

## 3. Список запечённых текстур и шрифтов (Archolos 2.0)

Все 87 `ASSET_TEXTURE` + 4 `font/font_credits_*` (`.FNT`):

- **Шрифты (4 + 4 файла):**
  `FONT_CREDITS_DEFAULT`, `FONT_CREDITS_HEADING`, `FONT_CREDITS_HEADING2`,
  `FONT_CREDITS_SMALL` → `font/font_credits_*` (сырой `.FNT`) и
  `tex/font_credits_*` (ETC1A4).
- **Субтитры (1):** `DLG_CONVERSATION.TGA` → `tex/dlg_conversation`
  (512×128, ETC1, 5 мипов).
- **Логотипы (15):** `credits_logo_01` … `credits_logo_14`,
  `credits_logo_crowdin` → `tex/credits_logo_*`.
- **FinalBoard-фоны (36):** `finalboard_albyn_power`,
  `finalboard_araxosstatus_good`, `finalboard_arwid_giveup`,
  `finalboard_arwid_success`, `finalboard_badending_03`,
  `finalboard_beast_dead`, `finalboard_bodowin`,
  `finalboard_candac_vahrdal`, `finalboard_caramon_leave`,
  `finalboard_citizens_angry`, `finalboard_city_peace`,
  `finalboard_city_think`, `finalboard_dog_alive`,
  `finalboard_fabio_swamp`, `finalboard_grayson_ship_02`,
  `finalboard_ivy_dead`, `finalboard_ivy_help`, `finalboard_ivy_hide`,
  `finalboard_javad_escape`, `finalboard_judge_runar`,
  `finalboard_kazeem_leave`, `finalboard_kessel_lost`,
  `finalboard_lorenzo_unite`, `finalboard_lutz_dead`,
  `finalboard_marvin_final03`, `finalboard_marvin_final04`,
  `finalboard_monastery_riordian`, `finalboard_peacekeeper_monastery`,
  `finalboard_runaway_novize`, `finalboard_smugglers_alive`,
  `finalboard_valerio_bad`, `finalboard_valerio_good`,
  `finalboard_varhdal_gravefordead`, `finalboard_watercircle_gone`,
  `finalboard_wolfsden_refugee`, `finalboards_ulryk_final_05`.
- **Loa-фоны (28):** `loa_02`, `loa_03`, `loa_04`, `loa_06`, `loa_11`,
  `loa_12`, `loa_14`, `loa_15`, `loa_16`, `loa_17`, `loa_18`, `loa_19`,
  `loa_20`, `loa_21`, `loa_22`, `loa_23`, `loa_24`, `loa_30`, `loa_33`,
  `loa_34`, `loa_35`, `loa_36`, `loa_37`, `loa_39`, `loa_41`, `loa_42`,
  `loa_47`, `loa_50`.
- **Loading-фоны (3):** `loading_archolos_sewers`, `loading_archolos_ulryk`,
  `loading_archolos_volfzacke`.

Все имена соответствуют реальным не комментарным тегам STXT (проверено по
`CREDITS.STXT` и `CREDITSMODOFTHEDECADE.STXT`); `[background=clear]` и
комментарные примеры (`fnt_blubb.tga`, `img_blubb.tga`, `loading.tga`,
`dialog.wav`, `blubb`) не бэкаются. `track=AMBIENTTONE_03_DARK.WAV` из MOTD
есть в `Sounds.vdf` (проверено по каталогу архива), но в медиа-записи не
кладётся — это зона звука/скриптов. Соответствие `music=CR1/CR2/CR3_DAY_STD`
трекам `MUSICTRACK` не менялось.

### Параметры текстур

- Новый флаг `--media-tex N` (степень двойки 8..1024, по умолчанию **512**)
  задаёт максимальную сторону для медиа-текстур; `--max-tex` мира на них не
  влияет. При `--media-tex 512`: `FONT_CREDITS_*` — 512×256 ETC1A4 (6 мипов,
  174 736 Б), `DLG_CONVERSATION` — 512×128 ETC1 (43 664 Б), большинство
  фонов — 512×256 ETC1 (87 376 Б), `finalboard_judge_runar` — 512×512
  (174 768 Б). Для быстрых тестов можно `--media-tex 64` (все 87 текстур —
  164 КБ).
- Исходные текстуры берутся через существующий `loadZenTexture` (ZenKit
  читает `*-C.TEX` из VFS, `.mod` перекрывает `.vdf`) и кодируются
  `bakeTexture` (`rg_etc1`), т.е. тем же путём, что и текстуры мира. Миры не
  затронуты.

## 4. Сборка и проверка

Сборка baker (MSYS2 UCRT64):

```powershell
$env:Path = 'C:\msys64\ucrt64\bin;' + $env:Path
cmake --build build-imp --target g3ds-bake -j 8
```

Тесты (`build-zen-test`, `G3DS_BUILD_TESTS=ON`, `G3DS_OPENGOTHIC=OFF`):

```powershell
$env:Path = 'C:\msys64\ucrt64\bin;' + $env:Path
cmake --build 'C:\Users\vasya\AppData\Local\Temp\opencode\build-zen-test' `
  --target test_media_bake test_audio_bake test_zen -j 8
ctest --test-dir 'C:\Users\vasya\AppData\Local\Temp\opencode\build-zen-test' `
  --output-on-failure -R '^(media_bake|audio_bake|zen_import)$'
```

Результаты:

- `test_media_bake` — **38 checks, 0 failed** (новый тест, синтетические
  STXT/SRT/FNT и RGBA-изображения; не требует установленной игры):
  проверяет UTF-8/CRLF/строки, сбор тегов STXT, сырые записи, сырой `.FNT`,
  G3TX-заголовок, пропуск существующих текстур, warning при отсутствующей
  текстуре и пустой `SrcMedia`.
- `test_audio_bake` — **18 checks, 0 failed**.
- `test_zen` — **11 092 checks, 0 failed** (включая mod/import-фикстуры).
- `g3ds-bake` собран без ошибок (предупреждения в `import_zen.cpp`/`main.cpp`
  — существовавшие ранее, не из новых файлов).

Быстрый бейк нового Archolos 2.0 (остров, без скриптов/звука/героя/видео):

```powershell
build-imp\g3ds-bake.exe world `
  --game 'C:\Program Files (x86)\Steam\steamapps\common\TheChroniclesOfMyrtana' `
  --mod-all --zen ARCHOLOS_ISLAND.ZEN --no-scripts --no-voices --no-video `
  --no-follow --no-hero --no-sound --max-tex 32 `
  -o C:\Users\vasya\AppData\Local\Temp\opencode\mediabake\new_island_media512.pak
```

Результат (по умолчанию `--media-tex 512`): **exit 0**, 10.6 с, **787
entries**, pak 8 742 115 Б. В логе:

```
media: credits/stxt/base 28832 B (UTF-8, CRLF, 1324 lines)
media: credits/stxt/motd 37233 B (UTF-8, CRLF, 2006 lines)
media: video/srt/introkm 1006 B (ASCII, CRLF, 71 lines)
media: video/srt/outrokm 218 B (ASCII, CRLF, 15 lines)
media: credits fonts 4 (FONT_CREDITS_DEFAULT, FONT_CREDITS_HEADING, FONT_CREDITS_HEADING2, FONT_CREDITS_SMALL)
media: textures 87 (87 baked, 0 already in pak, 0 missing), 7274 KB baked, max edge 512
```

С `--media-tex 64`: **exit 0**, 3.3 с, 787 entries, 164 КБ медиа-текстур.
Проверка pak собственным reader-скриптом (временный `pak_inspect`, читает
`g3::Pak`): найдено **95** медиа-записей (4 raw + 4 FNT + 87 текстур),
суммарно 7 533 364 Б raw / 4 948 247 Б packed; заголовки `TexHeader`
корректны (`G3TX`, ширина/высота степень двойки, `format=0/1`, mipCount
5–7). `g3ds-bake info` показывает 8 `blob`, 190 `texture`, 9 `meta` и т.д.

Старый Archolos 1.2.11 (`E:\TheChroniclesOfMyrtana`, те же быстрые флаги,
`ARCHOLOS_VOLFZACKE.ZEN`): **exit 0**, 5.7 с, **317 entries**, pak 9 440 942 Б,
в логе нет строк `media:`, в pak **0** новых медиа-записей (только старое
предупреждение о 8 clamped-треугольниках). Gothic 1/2 без этих файлов ведут
себя так же: `importZenMedia` возвращает `false` без notes.

## 5. Ограничения и что осталось рантайму

- **Рантайм-UI не делался:** нет парсера STXT/SRT, прокрутки титров, экрана
  субтитров VIDEO, подстановки `$INTRO_SUBTITLE_N`; данные и текстуры
  готовы.
- **Не все текстуры `KM_Textures.mod` запечены:** только 87 реально
  используемых в двух STXT (плюс 4 `FONT_CREDITS_*` и `DLG_CONVERSATION`).
  Остальные `FINALBOARD_*`/`LOA_*`/`LOADING_*` (финальные борды, другие
  loading-экраны, `CREDITS_BACK`, `loading.tga` и т.п.) не входят в
  credits-поток и в `data.pak` не добавлены; если рантайму понадобятся
  финальные борды вне титров, их можно добавить тем же списком/механизмом.
- **Шрифты титров** — сырые `.FNT` + ETC1A4-листы; готового разборщика
  `.FNT` в 3DS-рантайме сейчас нет, а `font/ui` для Archolos 2.0
  по-прежнему не собирается (ограничение 256×512, старое).
- **`DLG_CONVERSATION`:** в архивах есть только `TGA`/`-C.TEX`, без `.FNT`;
  для субтитров на 400×240 нужен либо встроенный/альтернативный шрифт, либо
  свои метрики.
- **STXT** сохранён в UTF-8/CRLF как есть; парсеру рантайма нужно
  игнорировать `/*`-комментарии и корректно обрабатывать `\r\n`. Теги
  `[music=CR1_DAY_STD]`/`[track=...]` в данные не разворачиваются
  (музыка/звук — отдельный поток).
- **Память 3DS:** 87 текстур при `--media-tex 512` — ~4.7 МБ packed / ~7.2 МБ
  raw в pak; грузить их следует лениво/кэшировать, а не все сразу в heap.
  Для экономии можно пересобрать с `--media-tex 256` или `64`.
- Изменённые/новые файлы: `tools/bake/media_bake.h`,
  `tools/bake/media_bake.cpp`, `tools/bake/importers.h`,
  `tools/bake/import_zen.cpp`, `tools/bake/import_zen_stub.cpp`,
  `tools/bake/main.cpp` (`--media-tex`, вызов `importZenMedia`/`bakeMedia`),
  `CMakeLists.txt` (`media_bake.cpp` в `G3DS_BAKE_SOURCES`),
  `tests/test_media_bake.cpp`, `tests/CMakeLists.txt` (цель `test_media_bake`),
  `docs/ARCHOLOS2_MEDIA_DATA_RU.md`. Коммитов нет.
