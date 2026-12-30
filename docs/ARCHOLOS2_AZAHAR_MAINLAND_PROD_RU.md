# Archolos 2.0 Mainland: production-пак и collision-кэши в Azahar (финальная 3DS-сборка)

Дата проверки: 22.12.2026, 00:49–01:15 (локальное время).
Репозиторий: `C:\gothic3ds`. Исходники не менялись, 3DSX/CIA не пересобирались, коммиты не делались. Добавлен только этот отчёт.

## Краткий итог

Финальная сборка `C:\gothic3ds\gothic3ds.3dsx` (22.12 00:47, 6 424 484 Б, SHA-256 `FCFDC746EE979F4D9AD10339AABDBB80F2A721144CD03A82A32FC27E90DBBD71`) с 2.0 `data.pak`, production `legacy.pak` и 2.0 collision-кэшами:

- **Оптимизация памяти подтверждена**: `mem createVm script loaded` снизился с 51 948 536 Б до 41 679 400 Б (−10 269 136 Б ≈ −9,79 МиБ), `mem world done` — с 92 913 496 Б до 77 882 392 Б (−15 031 104 Б ≈ −14,33 МиБ). Суммарно ≈ −25,3 МБ (−24,1 МиБ).
- **Mainland 2.0 прошёл дальше прежнего**: `STARTUP_KM_PART_12`/2275 NPC пройдены, `npcs=2275` и `start: GameSession ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 player=yes` получены (в двух прогонах воспроизводимо).
- **`run: runtime.start ok ... npcs=2275 hero=1` достигнут**, `render: core probe ... parallel=1` есть.
- **Но полный успех не достигнут**: на момент старта арена уже вплотную к лимиту `100 139 008 Б` (95,5 МиБ): `used=98 618 768`, `free=1 520 240` (≈1,45 МиБ). Открытие `legacy.pak` требует две аллокации ~1,09 МБ и ~1,24 МБ и падает:
  - `alloc: fail size=1093465` и `alloc: fail size=1236192` (фрагментация/нехватка непрерывного блока),
  - `legacy: pak open failed errno=12 lin=1995776 malloc=1`,
  - `start: Legacy world open failed; using OpenGothic presenter` (Legacy world НЕ открылся).
- Далее на первом же тике: `alloc: fail size=188416` → `runtime tick exception: std::bad_alloc` → `run: render returned false at frame 0` → `run: loop ended frames=0`. **Кадров нет: 0, FPS/avgTick отсутствуют.**
- **Регресс 1.2.11 с новым 3DSX** (после восстановления старого окружения): `GameSession ok ... npcs=1980`, `Legacy world ok world=archolos_mainland`, `render: core probe ... parallel=1`, `run: runtime.start ok ... npcs=1980 hero=1`. Строк `run: frame` в логе за 15 с после старта не появилось (особенность буферизации лога/наблюдения), т.е. кадры на 1.2.11 отдельно не подтверждены.
- SD полностью восстановлен из свежего backup и проверен по manifest: 2594/2594 файла, `missing=0 mismatches=0 extra=0`. Azahar-процессов не осталось.

## 1. Backup SD и манифест

Перед изменениями сделан полный бэкап SD `C:\gothic3ds-opengothic\build-og\azahar-g3-bvh\user\sdmc\3ds\gothic3ds`:

- Backup: `C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\backup_sd_20261222_004922`
- Manifest: `C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\manifest_backup_sd_20261222_004922.csv` (формат `rel|length|mtime|sha256`)
- Файлов в бэкапе: **2594** (включая `data.pak` 1,56 ГБ, `legacy.pak` 349 МБ, старый кэш `g3og-v3-1f111d26a46ff7e3` 1,83 ГБ, старые `collision/`, `saves/`, `gothic3ds.3dsx`, `stutterfix.3dsx`, `g3og.log`, `mod.txt`, `world.txt`, `settings.bin`).
- Путь к актуальному бэкапу также записан в `azahar20\current_backup_prod.txt`.
- Старый SD-лог 1.2.11 сохранён отдельно: `azahar20\run_mainland_prod\old_sd_g3og_1211.log` (119 411 Б, SHA-256 `FF37DF89E003E4589FDB22C95A2DE8A9504D5404F3C4FD574382F030FAFC70EE`).
- Скрипт бэкапа/манифеста: `azahar20\backup_prod.ps1`.

## 2. Что установлено в SD для 2.0 Mainland

Скрипт: `azahar20\install_prod.ps1`. Все хэши ниже сверены с источниками (`match=True`).

| Назначение в SD | Источник | Размер, Б | SHA-256 |
|---|---|---:|---|
| `data.pak` | `...\hostsmoke\vfs20.pak` | 1 355 265 580 | `311DFC8333C2E632AADC1DB8025B6E6A85873DF99AB0196D8AF5B50C179AFBA6` |
| `legacy.pak` | `...\lod20\legacy20_prod.pak` | 453 714 219 | `1354DC47E5501B37B9A2515DA24B17B8909371C5C39466912EA9AD42D95070A3` |
| `gothic3ds.3dsx` | `C:\gothic3ds\gothic3ds.3dsx` | 6 424 484 | `FCFDC746EE979F4D9AD10339AABDBB80F2A721144CD03A82A32FC27E90DBBD71` |
| `mod.txt` | записан заново | 12 | `Gothic.ini\r\n` |
| `world.txt` | записан заново | 23 | `ARCHOLOS_MAINLAND.ZEN\r\n` |

### Collision 2.0

`azahar20\collision20\` проверен: в нём есть все требуемые файлы и для Mainland, и для Island. В SD `collision/` удалены старые 1.2.11 файлы и скопированы 8 файлов 2.0 (логи/PNG хост-запекания не копировались):

| Файл `collision/` | Размер, Б | SHA-256 |
|---|---:|---|
| `ARCHOLOS_MAINLAND.ZEN` | 26 714 994 | `221FE8CDE934E20140199C78184F16A1892D0D4422F06D155DDC1F907F09F244` |
| `archolos_mainland.col` | 24 177 768 | `5DC32376BE69AD88D8952B226B9B2CB0B8C3DB10DC6493BF24DF2A2C2654DE03` |
| `archolos_mainland.vbs` | 6 706 352 | `32215444A064ED15EF744D82C5BA08A7E3D4272C7FE12F6B13BA428EF5D2E2CE` |
| `archolos_mainland.wp` | 780 244 | `2DF277D599037C24CEFCADED5F7DE9C940BCEDEA2FC362A500288E7E05475AE8` |
| `ARCHOLOS_ISLAND.ZEN` | 556 142 | `C26221ABDD6EFB48365AA0FC869ADADF60F8F8A7E5F8009CA5F38480F5D13138` |
| `archolos_island.col` | 2 148 328 | `ADE9DA6BCED6830ADF241D1DA1B7E7864A7F28CA49D6BE824838D3A2B1D325A9` |
| `archolos_island.vbs` | 138 772 | `6915838574559AFA3601639866329F70332503184FA1DAAF8D90ED254743F24A` |
| `archolos_island.wp` | 1 172 | `1C2745203282D16B6F85B343B954AC6A2E1582C7D1AE8C9A37A32D98575EAC6F` |

Island-файлы в `collision20` присутствуют, «дыр» для Island не обнаружено.

### VFS-кэш 2.0

- Старый кэш `g3og-v3-1f111d26a46ff7e3` убран из SD (предварительно сохранён в бэкапе).
- Вместо 11-минутной материализации скопирован готовый кэш `...\hostsmoke\vfsmat\g3og-v3-9150cb6437d25cbc` (874 файла, 1 447 937 347 Б, `.ok` = `g3og vfs cache`, `Data` 19 файлов / 1 355 244 749 Б, `etc` 850 файлов / 92 672 960 Б, `system` 2 файла, `_work` 2 файла). Хэш каталога (`v3-9150cb6437d25cbc`) совпал с ожидаемым в логе запуска.
- После теста Azahar дописал в кэш `etc.mesh.tmp` (2 523 136 Б). Кэш перенесён в temp: `azahar20\cache_2.0_sd_after_prod_run` (875 файлов, 1 450 460 483 Б).

## 3. Запуск Mainland 2.0 в Azahar

Команда запуска (внутри `azahar20\run_mainland_prod.ps1`):

```powershell
$dir = 'C:\gothic3ds-opengothic\build-og\azahar-g3-bvh'
$sd  = Join-Path $dir 'user\sdmc\3ds\gothic3ds'
Start-Process -FilePath (Join-Path $dir 'azahar_g3.exe') `
  -ArgumentList ('"' + (Join-Path $sd 'gothic3ds.3dsx') + '"') `
  -WorkingDirectory $dir -PassThru `
  -RedirectStandardOutput '...\run_mainland_prod\azahar_stdout_mainland_prod.log' `
  -RedirectStandardError  '...\run_mainland_prod\azahar_stderr_mainland_prod.log'
```

Мониторинг: `g3og.log` опрашивался каждые 500 мс, лимит ожидания старта 600 с, после `runtime.start ok` — до 150 с/до frame 120. Скриншот делается через `CopyFromScreen` по `MainWindowHandle` (скрипт `azahar_capture.ps1` в `build-og`; в первой попытке был ошибочно указан путь к нему, поэтому attempt1 без скриншота; во второй попытке захват встроен в монитор). Процесс остановлен `CloseMainWindow`/`Stop-Process -Force`, после теста процессов `azahar_g3` не осталось.

Выполнено два прогона (для воспроизводимости):
- Attempt 1: лог `azahar20\run_mainland_prod\attempt1\g3og_mainland_prod.log` (и `monitor_mainland_prod.txt`).
- Attempt 2 (основной): `azahar20\run_mainland_prod\g3og_mainland_prod.log`, `monitor_mainland_prod.txt`, `g3og_mainland_prod_sd_final.log`, stdout/stderr пустые.

> Примечание о таймингах: в новом 3DSX `g3og.log` на SD появлялся у хоста крупными порциями (буферизация записи/кэш SD в Azahar). Поэтому в скобках ниже — игровое время из внутренних меток `[мс]` в логе (реальный ход игры), а «наблюдено» — момент, когда строка появилась в файле у хоста. Оба прогона дали одинаковую картину.

### Ключевые события (attempt 2, запуск 00:58:01.544)

| Событие | Метка в логе `[мс]` (игровое время) | Наблюдено у хоста |
|---|---:|---:|
| `start: constructing GameSession(ARCHOLOS_MAINLAND.ZEN)` | 7 421 мс | 19,5 с |
| `mem createVm script loaded` | 20 721 мс | 165,5 с |
| `mem world done` | 49 043 мс | 165,5 с |
| `npcInit=512` | 73 263 мс | 179,4 с |
| `npcInit=1024` | 79 394 мс | 193,9 с |
| `npcInit=1536` | 83 906 мс | 207,6 с |
| `npcInit=2048` | 95 411 мс | 230,0 с |
| `mem script startup_world` | 98 762 мс | 238,2 с |
| `mem script init_global` / `init_world` | 99 412 / 99 417 мс | 242,0 с |
| `mem session after initScripts` | 123 659 мс | 298,2 с |
| `start: GameSession ok ... npcs=2275` | 123 854 мс | 298,2 с |
| `alloc: fail` (Legacy) | 123 881 мс | 298,2 с |
| `run: runtime.start ok` | 123 941 мс | 298,8 с |
| `runtime tick exception: std::bad_alloc` / `loop ended frames=0` | 124 804 мс | 300,4–300,9 с |
| Останов процесса монитором | — | 301,6 с |

Attempt 1 (запуск 00:51:26.572): `GameSession ok` `[123895]`, `legacy: pak open failed` `[123931]`, `runtime.start ok` `[123982]`, `alloc: new fail` `[124843]`, `loop ended frames=0` `[124845]`; останов монитором на 317,6 с. Поведение и цифры памяти идентичны attempt 2.

### Память и NPC (attempt 2)

```
[7422]  mem session begin            arena=13553664 used=11980256 free=1573408 ... lin=16350720/20299776 ord=38242 ...
[7423]  mem session before vm        arena=13553664 used=11980488 free=1573176 ...
[7425]  mem createVm before load     arena=13606912 used=12033360 free=1573552 ...
[20721] mem createVm script loaded   arena=43683840 used=41679400 free=2004440 ... lin=16350720/20299776 ord=21620 ...
[20791] script symbols=239342 name=4176864 long=124299 symSize=32 text=11154187
[20795] mem createVm vm built        arena=45600768 used=42638440 free=2962328 ...
[21329] mem session after vm         arena=45600768 used=43071856 free=2528912 ...
[21353] mem session after perc       arena=46653440 used=44139296 free=2514144 ...
[49042] scr[world done] npcInit=0/0ms ... itemInit=6935/321ms itemAdd=0 inv=0
[49043] mem world done               arena=80297984 used=77882392 free=2415592 ... lin=16346496/20299776 ord=17752 ...
[49043] mem session after world      arena=80297984 used=77882392 free=2415592 ...
[57047] mem session after dialogs    arena=82550784 used=80796520 free=1754264 ...
[57047] mem script startup_global    arena=82550784 used=80796520 free=1754264 ...
[73263] scr[npc] npcInit=512/11354ms routine=103/16ms add=511/16212ms vis=518/8937ms body=512/2ms itemInit=7687/357ms itemAdd=0 inv=0
[79394] scr[npc] npcInit=1024/13047ms routine=336/43ms add=1023/22339ms vis=1030/9179ms body=1024/4ms itemInit=8791/412ms itemAdd=0 inv=0
[83906] scr[npc] npcInit=1536/13331ms routine=534/72ms add=1535/26848ms vis=1543/9213ms body=1536/6ms itemInit=9879/469ms itemAdd=0 inv=0
[95411] scr[npc] npcInit=2048/17002ms routine=958/145ms add=2047/38349ms vis=2055/10108ms body=2048/8ms itemInit=11760/571ms itemAdd=0 inv=0
[98762] mem script startup_world     arena=100139008 used=98897696 free=1241312 ... lin=3918720/20299776 ord=35451 fb=29239/24071565/69632/26039/2544/656 live=11200057 tiny=196608/0/196608 mid=262144/0/262144 m32=2/8160
[99412] mem script init_global       arena=100139008 used=98935568 free=1203440 ... fb=30109/25347350/957376/26844/2607/658 live=12434360 ... tiny=196608/0/196608 mid=262144/0/262144 m32=64/261120
[99417] mem script init_world        arena=100139008 used=98940896 free=1198112 ... live=12441256 ... tiny=196608/0/196608 mid=262144/0/262144 m32=64/261120
[123659] mem session after initScripts arena=100139008 used=98573744 free=1565264 ... lin=2045824/20299776 ord=36589 fb=35111/39178748/957376/29153/4847/1111 live=13022102 tiny=196608/11/196608 mid=262144/2/262144 m32=64/261120
[123842] mem session after player     arena=100139008 used=98618608 free=1520400 ... lin=2020480/20299776 ord=36810 fb=35170/39559544/957376/29153/4889/1128 live=13046718 tiny=196608/11/196608 mid=262144/2/262144 m32=64/261120
[123851] mem session after startup    arena=100139008 used=98618744 free=1520264 ... lin=2020480/20299776 ord=36811 fb=35170/39559544/957376/29153/4889/1128 live=13046718 tiny=196608/11/196608 mid=262144/2/262144 m32=64/261120
[123852] mem session done             arena=100139008 used=98618768 free=1520240 ... lin=2018176/20299776 ord=36810 fb=35171/39561720/957376/29153/4890/1128 live=13048894 tiny=196608/11/196608 mid=262144/2/262144 m32=64/261120
[123854] start: GameSession ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 player=yes
```

Сравнение с предыдущим Mainland-прогоном (`azahar20\run_mainland_col\g3og_mainland_col.log`, до оптимизации):

| Метрика | Было (до оптимизации) | Стало (финальная сборка) | Разница |
|---|---:|---:|---:|
| `mem createVm script loaded` (`used`) | 51 948 536 Б (49,54 МиБ / 51,95 МБ) | 41 679 400 Б (39,75 МиБ / 41,68 МБ) | −10 269 136 Б (−9,79 МиБ) |
| `mem world done` (`used`) | 92 913 496 Б (88,61 МиБ / 92,91 МБ) | 77 882 392 Б (74,27 МиБ / 77,88 МБ) | −15 031 104 Б (−14,33 МиБ) |
| `mem session after dialogs` (`used`) | 95 557 648 Б | 80 796 520 Б | −14 761 128 Б |
| NPC в `GameSession ok` | не дошло (обрыв на `STARTUP_KM_PART_12`, NPC ~? до 2275) | **2275** | пройдено |
| `startup_world`/`initScripts` | не дошло | `arena=100139008 used≈98,6 МБ free≈1,5 МБ` | лимит арены |
| `Legacy world` | не дошло | `pak open failed errno=12` | не открыт |
| Кадры | — | `frames=0`, `bad_alloc` на frame 0 | не отрисовано |

Примечание к единицам: ожидание «39,7–40,5 МБ» соответствует 41,68 МБ в десятичных МБ или 39,75 МиБ; в логе байты. `mem world done` 77,88 МБ (десятичных) / 74,27 МиБ — чуть ниже ожидаемого диапазона 78–84 МБ.

`STARTUP_KM_PART_12`: в логе встречаются штатные (как и в прежнем прогоне) `runtime.stack ... in WLD_INSERTNPC / STARTUP_KM_PART_12` с `[og:D] [zpy]: List_ForFS: No valid pointer` — это ошибки скриптового VM-хука, не ошибка аллокатора; именно на этом месте раньше (196 с) был первый OOM (`lin=651520 mid/tiny/book full`), теперь PART_12 пройден до конца.

### Точное место и строки падения (attempt 2)

```
[123854] start: GameSession ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 player=yes
[123871] legacy preopen fopen=1 errno=0 lin=1995776
[123881] alloc: fail size=1093465 pc=001011bc lin=1995776 mid=262144/262144 tiny=196608/196608 book=0/32768 m32=64/261120
[123881] alloc: fail size=1236192 pc=001011d0 lin=1995776 mid=262144/262144 tiny=196608/196608 book=0/32768 m32=64/261120
[123890] legacy: pak open failed errno=12 lin=1995776 malloc=1
[123890] legacy: cannot open pak sdmc:/3ds/gothic3ds/legacy.pak
[123890] start: Legacy world open failed; using OpenGothic presenter
[123895] start: controls ok
[123940] render: core probe main=13.59ms worker=13.43ms total=13.59ms parallel=1
[123941] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=2275 hero=1 root=sdmc:/3ds/gothic3ds/g3og-v3-9150cb6437d25cbc
[123945] video unavailable: IntroKm.bik
[124801] alloc: fail size=188416 pc=0040b580 lin=907520 mid=262144/262144 tiny=196608/196608 book=0/32768 m32=65/265200
[124802] alloc: new fail size=188416 lin=907520 mid=262144/262144 book=0/32768
[124804] runtime tick exception: std::bad_alloc
[124804] run: render returned false at frame 0
[124804] run: loop ended frames=0 aptLoop=1
```

Фрагмент `fbsite` на `mem session done` (топ по `live`):

```
[123700] fbsite 00525f34 live=2866634 count=2547 bytes=13101692 max=30048
[123700] fbsite 00526f48 live=1882118 count=1648 bytes=7195622 max=45340
[123894] fbsite 0049eba0 live=1710528 count=2832 bytes=1710528 max=604
[123894] fbsite 004ddc60 live=1422720 count=855 bytes=1422720 max=1664
[123894] fbsite 001c57d8 live=957856 count=1151 bytes=1260928 max=957376
[123894] fbsite 0021f654 live=737375 count=1285 bytes=737375 max=803
[123894] fbsite 004b8720 live=663552 count=768 bytes=663552 max=864
[123894] fbsite 003a0610 live=503776 count=2249 bytes=503776 max=224
[123894] fbsite 003ebdcc live=308992 count=14 bytes=308992 max=69632
[123894] fbsite 003e7d38 live=283092 count=433 bytes=283092 max=3864
[123894] fbsite 003e4700 live=271104 count=1059 bytes=271104 max=256
[123894] fbsite 004b00bc live=150624 count=1252 bytes=240336 max=12288
[123894] fbsite 003fe5e0 live=117116 count=36 bytes=117116 max=4140
[123895] fbsite 003e8f44 live=89080 count=160 bytes=463488 max=34816
...
```

Итого `fb=35171/39561720/957376/29153/4890/1128 live=13048894` — живые данные в fbsite-аллокаторе ~13,05 МБ (12,44 МиБ) на момент `mem session done`; при этом `tiny=196608/11/196608` (11 Б свободно), `mid=262144/2/262144` (2 Б свободно), `m32=64/261120`.

Вывод по причине: после прохождения NPC/скриптов свободной арены остаётся лишь ~1,45 МиБ (и она фрагментирована: запросы 1,09 МБ/1,24 МБ не удовлетворяются), поэтому Legacy-пак не открывается, и первый же тик OpenGothic-презентера (188 416 Б) завершается `std::bad_alloc`. Лог `run: frame` не появился ни разу, `frames=0`; FPS/avgTick отсутствуют. Ошибка воспроизведена дважды.

## 4. Скриншоты

В attempt 2 (в момент появления `runtime.start ok` и через 3 с):

- `C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\run_mainland_prod\shot_mainland_prod_at_startok.png` — 416×519, 23 659 Б, SHA-256 `F44C578EC3EABC018F259E93C4EC770C1D77642E71291F4A10DCEE8E504B2BDB`
- `C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\run_mainland_prod\shot_mainland_prod_final.png` — 416×519, 23 659 Б, тот же SHA-256 (экран не изменился, т.к. кадры не пошли).

Скриншоты регресса 1.2.11:
- `azahar20\run_1211_prod_regress\shot_regress1211c_at_startok.png` — 416×519, 5 573 Б
- `azahar20\run_1211_prod_regress\shot_regress1211c_final.png` — 416×519, 2 015 Б

## 5. Восстановление SD после теста

Скрипт: `azahar20\restore_sd_prod.ps1`:

```powershell
robocopy $backup $sd /MIR /COPY:DAT /DCOPY:DAT /R:1 /W:1
```

Перед восстановлением новый 2.0-кэш перенесён в `azahar20\cache_2.0_sd_after_prod_run`, финальный SD-лог сохранён в `azahar20\run_mainland_prod\g3og_mainland_prod_sd_final.log`. Старый SD-лог (`FF37DF...`) возвращён из бэкапа вместе со всем окружением 1.2.11.

Проверка по manifest `manifest_backup_sd_20261222_004922.csv` (длина + mtime с точностью до мс + SHA-256 каждого файла + проверка лишних файлов):

```
VERIFY ok=2594 missing=0 mismatches=0 extra=0 total_files=2594
```

- `gothic3ds.3dsx` в SD снова старый (21.12 14:51, 5 295 936 Б), SHA-256 `815E8BB3768532259DEFF5EC8BC57B6F1E7097FD81A9EC71682EE41DE0F0091E`.
- `data.pak` 1 559 040 977 Б (1.2.11), `legacy.pak` 348 852 221 Б (1.2.11), старые `collision/` (21 083 092 / 5 394 160 / 676 500 / 22 062 306 Б) и старый кэш `g3og-v3-1f111d26a46ff7e3` (2581 файл, 1 834 894 271 Б) на месте.
- `mod.txt` = `TheChroniclesOfMyrtana.ini\r\n`, `world.txt` = `ARCHOLOS_MAINLAND.ZEN\r\n` (как в бэкапе).
- Процессов `azahar_g3` в системе нет.

## 6. Опциональный регресс 1.2.11 с новым 3DSX

После восстановления 1.2.11-окружения временно подменён только `gothic3ds.3dsx` на финальный `FCFDC7...` (остальное — старые 1.2.11 `data.pak`/`legacy.pak`/`collision`/кэш, `mod.txt=TheChroniclesOfMyrtana.ini`). Запуск тем же `azahar20\run_mainland_prod.ps1` (StartupMaxSeconds=480, PostStartMaxSeconds=15), лог: `azahar20\run_1211_prod_regress\g3og_regress1211c.log`, `monitor_regress1211c.txt`.

Ключевые строки (внутренние метки `[мс]`):

```
[6984]  start: constructing GameSession(ARCHOLOS_MAINLAND.ZEN)
[17655] mem createVm script loaded   arena=34775040 used=32878048 free=1896992 ...
[17713] script symbols=206709 name=2921282 long=77267 symSize=32 text=6728153
[39840] mem world done               arena=64241664 used=63189080 free=1052584 ...
[46479] mem script startup_global    arena=66539520 used=65560960 free=978560 ...
[58307] scr[npc] npcInit=512/9351ms ...
[62054] scr[npc] npcInit=1024/10472ms ...
[66480] scr[npc] npcInit=1536/12039ms ...
[72185] mem script startup_world     arena=95080448 used=93256408 free=1824040 ...
[72612] mem script init_global       arena=96129024 used=94323592 free=1805432 ...
[72617] mem script init_world        arena=96141312 used=94332792 free=1808520 ...
[86751] mem session after initScripts arena=98344960 used=94451056 free=3893904 ...
[86753] mem session after player     arena=98344960 used=94454848 free=3890112 ...
[86760] mem session after startup    arena=98344960 used=94454984 free=3889976 ...
[86761] mem session done             arena=98344960 used=94457168 free=3887792 ...
[86761] start: GameSession ok world=ARCHOLOS_MAINLAND.ZEN npcs=1980 player=yes
[86779] legacy preopen fopen=1 errno=0 lin=16346496
[87167] legacy: opened world/archolos_mainland chunks=6935 mats=2095
[87915] legacy preload cam=-39402/-1638/-154537 loaded=76 pend=0 res=4036186 bud=6291456 fail=0 allocRej=0 budRej=0 lin=10820096
[87916] start: Legacy world ok world=archolos_mainland
[87938] start: controls ok
[87983] render: core probe main=13.63ms worker=13.43ms total=13.63ms parallel=1
[87983] run: runtime.start ok world=ARCHOLOS_MAINLAND.ZEN npcs=1980 hero=1 root=sdmc:/3ds/gothic3ds/g3og-v3-1f111d26a46ff7e3
```

Сравнение с прежним логом 1.2.11 (старый 3DSX, `old_sd_g3og_1211.log`):

| Метрика | Старый 3DSX (1.2.11) | Новый 3DSX (1.2.11) |
|---|---:|---:|
| `mem createVm script loaded` (`used`) | 41 528 096 Б | 32 878 048 Б |
| `mem world done` (`used`) | 74 698 448 Б | 63 189 080 Б |
| `mem session done` (`arena`/`used`/`free`) | — (в старом логе не было этих строк) | 98 344 960 / 94 457 168 / 3 887 792 Б |
| `GameSession ok` | `npcs=1980`, `[78073]` | `npcs=1980`, `[86761]` |
| `Legacy world ok` | есть, `[78550]` | есть, `[87916]`, `chunks=6935 mats=2095`, preload `loaded=76 pend=0 fail=0` |
| `parallel=1` | есть, `[78603]` | есть, `[87983]` |
| `runtime.start ok` | есть, `npcs=1980 hero=1`, `[78603]` | есть, `npcs=1980 hero=1`, `[87983]` |
| `run: frame` | в старом логе отсутствовали (баг render thread) | за 15 с после наблюдения `runtime.start ok` в файле не появились (`maxFrame=-1`) |

Ограничение регресса: лог нового 3DSX отдавался хосту порциями (первый прогон 100 с видел только строки до `constructing GameSession`, второй 180 с — до `startup_world`/`initScripts`, третий 480 с — до `runtime.start ok`), поэтому «15 секунд после `runtime.start ok`» по настенным часам могли не успеть отразить frame-строки в файле. Регресс подтверждает, что на 1.2.11 новый 3DSX доходит до `GameSession ok npcs=1980 hero=1`, `Legacy world ok`, `runtime.start ok`, `parallel=1` и не падает по памяти (запас на момент `mem session done` ~3,89 МБ против ~1,52 МБ у 2.0 Mainland). Наличие кадров на 1.2.11 в этом окне не подтверждено; для строгой проверки нужен отдельный длинный прогон (или без буферизации лога).

После регресса SD вновь восстановлен из того же бэкапа (`restore_sd_prod.ps1`): снова `VERIFY ok=2594 missing=0 mismatches=0 extra=0 total_files=2594`, старый 3DSX `815E8B...`, процессов Azahar нет.

## 7. Файлы результатов и ограничения

Основные артефакты (в `C:\Users\vasya\AppData\Local\Temp\opencode\azahar20\`):
- `backup_sd_20261222_004922\`, `manifest_backup_sd_20261222_004922.csv`, `current_backup_prod.txt`
- `backup_prod.ps1`, `install_prod.ps1`, `run_mainland_prod.ps1`, `restore_sd_prod.ps1`
- `run_mainland_prod\g3og_mainland_prod.log`, `monitor_mainland_prod.txt`, `g3og_mainland_prod_sd_final.log`, `old_sd_g3og_1211.log`, `shot_mainland_prod_at_startok.png`, `shot_mainland_prod_final.png`; первая попытка в `run_mainland_prod\attempt1\`
- `cache_2.0_sd_after_prod_run\` — кэш 2.0 после прогона (с `etc.mesh.tmp`)
- `run_1211_prod_regress\g3og_regress1211c.log`, `monitor_regress1211c.txt`, `shot_regress1211c_at_startok.png`, `shot_regress1211c_final.png`; ранние попытки в `attempt1\`, `attempt2\`

Ограничения / замечания:
- 2.0 Mainland не дошёл до кадров: подтверждён прогресс `STARTUP_KM_PART_12`/2275 NPC → `GameSession ok` → `runtime.start ok`/`parallel=1`, но дальше нехватка ~1,5 МБ свободной арены при фрагментированном пуле: Legacy pak не открылся, `bad_alloc` на frame 0, `frames=0`, FPS/avgTick нет.
- Код не правился; причина зафиксирована по логу (точные `mem`/`fbsite`/`alloc: fail` строки выше). Для прохождения Legacy-мира и первых кадров Mainland нужно дополнительно освободить/дефрагментировать хотя бы несколько мегабайт арены (или уменьшить пик после NPC/скриптов), но это вне рамок данной задачи.
- Единицы в логе — байты; в отчёте «МБ» — десятичные (1 000 000), «МиБ» — двоичные (1 048 576).
- Времена появления строк в `g3og.log` у хоста больше внутренних меток из-за буферизации/кэширования SD-записи; для таймингов использованы внутренние метки `[мс]`.
- Git-статус репозитория содержит изменения других задач (в т.ч. изменённые исходники и другие отчёты); мной добавлен только `docs/ARCHOLOS2_AZAHAR_MAINLAND_PROD_RU.md`, коммитов не делалось.
