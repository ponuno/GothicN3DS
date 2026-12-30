"""Compare RG52_PROFILE=1 logs. Report only complete, steady 30-frame windows."""
import re
import sys
from pathlib import Path
from statistics import mean

for name in sys.argv[1:]:
    text = Path(name).read_text(errors="replace")
    rows = [dict((k, float(v)) for k, v in re.findall(r"(\w+)=([\d.]+)", line))
            for line in text.splitlines() if line.startswith("PROFILE end=")]
    steady = [row for row in rows if row["n"] == 30 and row["end"] > 30]
    if not steady:
        raise SystemExit(f"{name}: no full timing windows")
    print(name, "frames:", 30*len(steady), "excluding startup and partial windows")
    for key in ("game", "obj", "npc", "inter", "phys", "snd", "anim", "npcAnim", "objAnim", "ui"):
        print(f"{key:10s} {mean(row[key] for row in steady):6.2f} ms")
    print("game + anim:", round(mean(row["game"] + row["anim"] for row in steady), 2), "ms")
    for line in text.splitlines():
        if line.startswith(("interval median=", "total=")):
            print(line)
