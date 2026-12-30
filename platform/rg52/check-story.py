"""Check a mainland log recorded with G3DS_OG_DIAG=1 and RG52_STORY_TEST=1."""
import re
import sys
import struct
import zipfile
from collections import Counter
from math import dist
from pathlib import Path


def check(log, save=False):
    failures = []
    addresses = Counter(re.findall(r"address translation failure: (0x[\da-fA-F]+)", log))
    print("unmapped accesses:", sum(addresses.values()), "addresses:", len(addresses))
    if addresses:
        failures.append("unmapped memory accesses in script layer")
    if "the end of the block is not mapped" in log:
        failures.append("partially unmapped memory write")
    for location, count in Counter(re.findall(r"VMFAULT (.*)", log)).most_common():
        print(f"{count:5} {location}")
    for token in ("Archolos native gamepad mappings=6",
                  "runtime.dialog skip", "total=1080 "):
        if token not in log:
            failures.append("missing: " + token)
    if re.search(r"unable to load archive: .*Union\.vdf", log):
        failures.append("Union.vdf failed to mount")
    for token in ("0xbad40030", "ZCWAYPOINT.NAME"):
        if token in log:
            failures.append("unexpected: " + token)
    if "suppress LoadLibrary: KmLib.dll" not in log:
        failures.append("KmLib.dll load was not suppressed")
    exports = dict(re.findall(r"KmLib dispatch: (\w+) id=(\d+)", log))
    for name in ("InitializeMenu", "InitializeGamestart", "InitializeAlways"):
        if int(exports.get(name, 0)) <= 1:
            failures.append("unresolved: " + name)
    if "ASMINT_OP_call: unknown external function:" in log:
        failures.append("unknown external call in Ikarus ASMINT")
    if "DMA: 50 hooks of the libraries are not answered" not in log:
        failures.append("missing: DMA hook summary")
    lines = re.findall(r"dialog: output npc=\d+ key=(\S+)", log)
    print("dialogue:", len(lines), "last:", lines[-1:] or "none")
    if lines != ["DIA_Jorn_Q101_Hello_" + key for key in ("01_01", "15_02", "01_03", "15_04", "01_05", "01_06")]:
        failures.append("unexpected opening dialogue")
    if log.count("runtime.dialog skip player=") != 6:
        failures.append("expected six line skips")
    start = None
    moved = False
    for count, xyz in re.findall(r"story frame=\d+ dialog=0 lock=0 free=(15|46) xyz=([-\d.,]+)", log):
        x, _, z = map(float, xyz.split(","))
        if count == "15":
            start = x, z
        elif start:
            distance = ((x-start[0])**2 + (z-start[1])**2)**0.5
            print(f"horizontal displacement during forward input: {distance:.1f} cm")
            moved |= distance > 10
            start = None
    if not moved:
        failures.append("movement after dialogue unconfirmed")
    if save:
        if "Keine valide PermMem" in log or "PermMem::UnArchive" not in log:
            failures.append("LeGo PermMem restore missing or invalid")
        for operation in ("Archive", "UnArchive"):
            section = log.partition("PermMem::"+operation)[2]
            body, done, _ = section.partition("===        Done")
            counters = re.findall(r"(?:buffer used|buffer cleaned|objects created|objects cleaned):\s+(\d+)",body)
            if (not done or "[og:E]" in body or len(counters)!=4 or "0" in counters
                    or counters[0]!=counters[1] or counters[2]!=counters[3]):
                failures.append("errors or incomplete cleanup in PermMem::"+operation)
        files = re.findall(r"DMA: file (saved|loaded) (\S*scrptsave\.sav) \((\d+) bytes\)", log)
        if [f[0] for f in files] != ["saved", "loaded"] or files[0][1:] != files[1][1:]:
            failures.append("missing or mismatched DMA script save files")
        if "story-state after-load" in log:
            post = log.split("story-state after-load",1)[1]
            after_load = post.count("address translation failure:")
            after_load_gaps = post.count('"kind":"unmapped"')
            print("unmapped accesses after load:", after_load, "IKGAP unmapped:", after_load_gaps)
            if after_load or after_load_gaps:
                failures.append("unmapped memory access after load")
            if re.search(r"unknown external function:", post):
                failures.append("unknown external call after load")
        states = {}
        for stage, mission, topics, entries, xyz in re.findall(
                r"story-state ([\w-]+) MIS_Q101=(-?\d+) topics=(\d+) entries=(\d+) xyz=([-\d.,]+)", log):
            states[stage] = (int(mission), int(topics), int(entries), tuple(map(float, xyz.split(","))))
        print("story states:", states)
        if list(states) != ["initial", "after-dialog", "before-load", "after-load", "final"]:
            failures.append("incomplete save/load sequence")
        else:
            initial, saved, before, loaded, final = states.values()
            if initial[:3] != (0,0,0) or saved[:3] != (1,1,1):
                failures.append("expected MIS_Q101=1 and one new journal entry")
            if dist(saved[3], before[3]) < 10:
                failures.append("no position change between save and load")
            if loaded[:3] != saved[:3] or dist(saved[3], loaded[3]) > 2:
                failures.append("state mismatch immediately after load")
            if final[:3] != saved[:3]:
                failures.append("quest or journal changed after load")
    return failures


def check_slot(path, log):
    """Validate the fresh mainland slot independently of the C++ reader."""
    with zipfile.ZipFile(path) as slot:
        bad = slot.testzip()
        if bad:
            return ["bad CRC: " + bad]
        header = slot.read("header")
        if not header.startswith(b"OpenGothic/Save\0"):
            return ["invalid header signature"]
        pos = 16 + 2
        for _ in range(2):  # slot name, world name
            length, = struct.unpack_from("<I", header, pos)
            pos += 4 + length
        pos += 36 + 8 + 8 + 1  # tm36, world time, play time, game
        errors = []
        saved_npcs = sum(bool(re.fullmatch(r"worlds/ARCHOLOS_MAINLAND\.ZEN/npc/\d+/data", n))
                         for n in slot.namelist())
        loaded = re.search(r"load ok .*world=ARCHOLOS_MAINLAND\.ZEN npcs=(\d+)", log)
        print("NPCs saved:",saved_npcs,"loaded:",loaded[1] if loaded else "unknown")
        if not saved_npcs or not loaded or int(loaded[1]) != saved_npcs:
            errors.append("NPC count mismatch between slot and loaded world")
        if header[pos:] != b"\0\0":
            errors.append("missing or nonempty visited-world list in initial header")
        if len(slot.read("meta/content")) != 70:
            errors.append("unexpected content metadata length")
        quests = slot.read("game/quests_meta")
        dma = slot.read("game/dma") if "game/dma" in slot.namelist() else b""
        if not all(token in dma for token in (b"PermMem::v2\r\n", b"PermMem::End\r\n",
                b"LOOP=sQUIVERS_FF\r\n", b"LOOP=sACHIEVEMENTSMANAGER\r\n",
                b"HUMHEADWITHOUTPONY=sHUM_HEAD_MARVIN\r\n")):
            errors.append("incomplete PermMem archive or unresolved callback names")
        if not all(key in quests for key in (b"TOPIC_Q101", b"LOG_Q101_FIRST")):
            errors.append("missing initial quest metadata")
        print("checked archive entries:",len(slot.infolist()))
        return errors


if __name__ == "__main__":
    log = Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace")
    errors = check(log, "--save" in sys.argv[2:])
    if "--slot" in sys.argv:
        errors.extend(check_slot(sys.argv[sys.argv.index("--slot")+1], log))
    for error in errors:
        print(error)
    sys.exit(bool(errors))
