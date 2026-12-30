"""Compare matched mainland runs: sleeping enabled (with wake tests), then disabled."""
import re
import statistics
import sys
from pathlib import Path


def read(path):
    log = Path(path).read_text(encoding="utf-8", errors="replace")
    rows = [tuple(map(float, row)) for row in re.findall(
        r"SCHEDULE end=(\d+) visited=(\d+) parked=(\d+) woke=(\d+) "
        r"ticked=(\d+) select=([\d.]+) work=([\d.]+)", log) if int(row[0]) >= 180]
    if len(rows) < 10 or "story-state final MIS_Q101=1 topics=1 entries=1" not in log:
        raise SystemExit(f"{path}: incomplete mainland run")
    if "address translation failure" in log or "the end of the block is not mapped" in log:
        raise SystemExit(f"{path}: DMA error")
    means = [statistics.mean(col) for col in zip(*rows)]
    print(f"{path}: visited={means[1]:.1f} parked={means[2]:.1f} woke={means[3]:.1f} "
          f"ticked={means[4]:.1f} select={means[5]:.3f}ms work={means[6]:.3f}ms")
    return log, means


if __name__ == "__main__":
    log, active = read(sys.argv[1])
    _, baseline = read(sys.argv[2])
    if "vm/position/pose=3/3" not in log:
        raise SystemExit("wake test missing or failed")
    if baseline[1] < 1500 or baseline[2] or baseline[3]:
        raise SystemExit("expected RG52_NO_SLEEP=1 in second run")
    if active[1] >= baseline[1] or not active[2] or not active[3]:
        raise SystemExit("sleeping did not reduce traversal")
    print(f"NPCs skipped: {100*(1-active[1]/baseline[1]):.1f}%")
