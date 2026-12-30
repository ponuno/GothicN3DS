#!/usr/bin/env bash
# Builds gothic3ds.cia (a real application for the HOME menu, New 3DS) from gothic3ds.elf.
# Needs: a finished `make` (gothic3ds.elf), and makerom + bannertool in PATH
#   makerom:    https://github.com/3DSGuy/Project_CTR      (cd makerom && make)
#   bannertool: https://github.com/carstene1ns/3ds-bannertool (cmake, make)
# The game data (data.pak, music.pak, speech.pak, dspfirm.cdc) stays on the SD card in /3ds/gothic3ds/ -
# the CIA contains none of it, so it may be shared like the .3dsx.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CIA="$ROOT/platform/3ds/cia"
OUT="${1:-$ROOT/gothic3ds.cia}"
ELF="$ROOT/gothic3ds.elf"
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
[ -f "$ELF" ] || { echo "no $ELF - run make first"; exit 1; }
command -v makerom >/dev/null || { echo "makerom not found"; exit 1; }
command -v bannertool >/dev/null || { echo "bannertool not found"; exit 1; }
bannertool makebanner -i "$CIA/banner.png" -a "$CIA/jingle.wav" -o "$TMP/banner.bnr"
bannertool makesmdh -s "Gothic 3DS" -l "Gothic 1 for the New 3DS" -p "gothic3ds" -i "$CIA/icon.png" -o "$TMP/icon.smdh"
makerom -f cia -o "$OUT" -elf "$ELF" -rsf "$CIA/gothic3ds.rsf" -icon "$TMP/icon.smdh" -banner "$TMP/banner.bnr" -exefslogo -target t
# Verify that both ACI copies in the generated exheader carry the New 3DS
# flags the runtime relies on (otherwise core 2 threads fail with 0xD9001BEA).
if command -v python3 >/dev/null 2>&1; then
python3 - "$OUT" <<'PY'
import struct, sys
data = open(sys.argv[1], "rb").read()
hdr_size = struct.unpack_from("<I", data, 0)[0]
i = data.find(b"NCCH", max(0, hdr_size - 0x20))
if i < 0 or i + 0x100 + 0x800 > len(data):
    sys.exit("CIA exheader check: NCCH header/exheader not found")
ex = data[i + 0x100 : i + 0x900]
def check(label, off):
    aci = ex[off : off + 0x200]
    flag1, flag2, flag0, prio = aci[0x0c], aci[0x0d], aci[0x0e], aci[0x0f]
    caps = [struct.unpack_from("<I", aci, 0x170 + j * 4)[0] for j in range(28)]
    core2 = any(((v >> 20) & 0xff8) == 0xff0 and (v & 0x2000) for v in caps)
    if (flag1 & 3) != 3 or not core2:
        sys.exit(f"CIA exheader check failed in {label}: L2/804={flag1 & 3} core2={int(core2)}")
    print(f"CIA exheader {label}: L2={(flag1 >> 0) & 1} 804MHz={(flag1 >> 1) & 1} "
          f"core2={int(core2)} sysmodeExt={flag2 & 0xf} prio=0x{prio:02x}")
check("ACI", 0x200)
check("AccessDesc", 0x600)
PY
else
  echo "(python3 not found: skipped CIA exheader verification)"
fi
echo "done: $OUT"
