"""Verify the RG52 island gamepad run: python check-ui.py ui-test.log."""
import re
import sys
from pathlib import Path

log = Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace")
errors = []
for frame, page in [(20, 1), (40, 2), (60, 3), (80, 0)]:
    if f"UI test gamepad-{frame}.bmp open=1 page={page}" not in log:
        errors.append(f"unexpected screen at frame {frame}")
categories = re.findall(r"ui: inventory category=(\d+) script=(-?\d+)", log)
if categories[:3] != [("0", "0"), ("1", "1"), ("0", "0")]:
    errors.append(f"unexpected category sequence: {categories}")
for name in ["INV_BACK", "INV_SLOT", "QUICKMENU_SELECTEDITEM"]:
    if not re.search(rf"ui: texture {name}\.TGA [1-9]\d*x[1-9]\d*", log):
        errors.append(f"missing texture: {name}")
for key in ["MENU_ITEM_LEVEL_BADGE", "MENU_ITEM_LEVEL_NEXT", "MENU_ITEM_CHAPTER",
            "MENU_FIGHT_1H", "MENU_FIGHT_2H", "MENU_FIGHT_BOW", "MENU_FIGHT_CBOW"]:
    if not re.search(rf"ui: script menu text \[{key}\]=\[[^\]\n]+\]", log):
        errors.append(f"missing character value: {key}")
if not re.search(r"ui: dma log bestiary exists=1 .*bounty exists=1", log):
    errors.append("missing special journal sections")
if "address translation failure:" in log or re.search(r"GLES frame \d+ error", log):
    errors.append("DMA or GLES error")
if errors:
    sys.exit("\n".join(errors))
print("UI ok: inventory RB/LB, journal, character values, quick menu, textures")
