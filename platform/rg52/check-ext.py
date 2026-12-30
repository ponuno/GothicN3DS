"""Check the extended RG52 Archolos scenario logs (save run and load run).

Usage: python check-ext.py ext-save.log --load ext-load.log
"""
import re
import sys
from pathlib import Path


def common_checks(log, label, failures):
    if "address translation failure:" in log:
        failures.append(label + ": unmapped access in script layer")
    if "the end of the block is not mapped" in log:
        failures.append(label + ": partially unmapped memory write")
    if "ASMINT_OP_call: unknown external function:" in log:
        failures.append(label + ": unknown external call")


def check_save(log):
    failures = []
    common_checks(log, "save", failures)
    if "ext inventory open=1 page=1" not in log:
        failures.append("save: inventory did not open")
    invcat = re.search(r"ext inventory category before=(-?\d+) after=(-?\d+) count=(\d+) name=(.*)", log)
    if not invcat:
        failures.append("save: inventory category was not reported")
    else:
        if int(invcat.group(3)) < 9:
            failures.append("save: script inventory categories are missing")
        if invcat.group(1) == invcat.group(2) or not invcat.group(4).strip():
            failures.append("save: inventory category did not change")
    if "ui: inventory categories=9" not in log:
        failures.append("save: inventory category UI was not initialised")
    trade = re.search(
        r"ext trade begin ok=1 trader=.* item=(\d+) name=(\S+) cost=(\d+) gold=(\d+)", log)
    if not trade:
        failures.append("save: trade did not start")
    elif int(trade.group(3)) <= 0:
        failures.append("save: trade item has no price")
    buy = re.search(r"ext trade buy ok=1 gold=(\d+)->(\d+) item=(\d+)->(\d+) trading=1", log)
    if not buy:
        failures.append("save: buy failed")
    elif int(buy.group(2)) >= int(buy.group(1)) or int(buy.group(4)) <= int(buy.group(3)):
        failures.append("save: buy did not transfer gold and item")
    sell = re.search(r"ext trade sell ok=(0|1) gold=(\d+)->(\d+)", log)
    if not sell:
        failures.append("save: sell not reported")
    elif sell.group(1) != "1" or int(sell.group(3)) <= int(sell.group(2)):
        failures.append("save: sell did not add gold")
    if "ext trade end ok=1 page=0" not in log:
        failures.append("save: trade did not close")
    world = re.search(
        r"ext world change ok=1 world=archolos_island\.zen xyz=([-\d.]+),([-\d.]+),([-\d.]+) gold=(\d+) items=(\d+) npcs=(\d+)",
        log)
    if not world:
        failures.append("save: world change failed")
    elif int(world.group(5)) < 1 or int(world.group(6)) < 1:
        failures.append("save: missing saved item or NPCs in new world")
    if "ext save ok=1 world=archolos_island.zen" not in log:
        failures.append("save: quick save failed")
    if "DMA: file saved saves/savegame1/scrptsave.sav" not in log:
        failures.append("save: DMA script save missing")
    if "world change legacy=1 world=archolos_island.zen" not in log:
        failures.append("save: legacy renderer not reopened on world change")
    if "start: Legacy world ok world=archolos_island" not in log:
        failures.append("save: legacy island world did not load")
    if world and "save ok save_slot_0.sav (rg52-ext-save/" not in log:
        failures.append("save: save slot was not written to test directory")
    return failures


def check_load(log):
    failures = []
    common_checks(log, "load", failures)
    if "ext load call ok=1" not in log:
        failures.append("load: quickLoad call failed")
    loaded = re.search(
        r"ext loaded world=(\S+) player=1 gold=(\d+) items=(\d+) dist=([-\d.]+) compare=1", log)
    if not loaded:
        failures.append("load: restored state mismatch")
    elif loaded.group(1).lower() != "archolos_island.zen":
        failures.append("load: wrong world after load")
    elif float(loaded.group(4)) > 5.0:
        failures.append("load: player position not restored")
    if "DMA: file loaded saves/savegame1/scrptsave.sav" not in log:
        failures.append("load: DMA script load missing")
    if "load legacy possible=1" not in log and "Legacy world ok world=archolos_island" not in log:
        failures.append("load: legacy renderer not restored after load")
    return failures


if __name__ == "__main__":
    args = sys.argv[1:]
    if len(args) < 1:
        print(__doc__)
        sys.exit(2)
    errors = check_save(Path(args[0]).read_text(encoding="utf-8", errors="replace"))
    if "--load" in args:
        path = args[args.index("--load") + 1]
        errors.extend(check_load(Path(path).read_text(encoding="utf-8", errors="replace")))
    for error in errors:
        print(error)
    if not errors:
        print("extended scenario ok")
    sys.exit(bool(errors))
