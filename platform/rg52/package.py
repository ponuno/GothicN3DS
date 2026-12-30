"""Package only the SDL frontend and its launcher. Game archives stay local."""
from pathlib import Path
import sys
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

root = Path(__file__).parent
def executable(path):
    binary = Path(path).read_bytes()
    if binary[:6] != b"\x7fELF\x02\x01" or binary[18:20] != b"\xb7\x00":
        sys.exit("Expected an AArch64 Linux executable")
    return binary

files = [
    ("archolos/LICENSE-android", (root / "LICENSE-android").read_bytes()),
    ("Archolos.sh", (root / "Archolos.sh").read_bytes().replace(b"\r\n", b"\n")),
    ("archolos/archolos-rg52", executable(sys.argv[1])),
]
if len(sys.argv) > 3:
    files.append(("archolos/archolos-gles", executable(sys.argv[3])))

with ZipFile(sys.argv[2], "w") as archive:
    for path, data in files:
        entry = ZipInfo(path)
        entry.create_system = 3
        entry.external_attr = 0o100755 << 16
        archive.writestr(entry, data, compress_type=ZIP_DEFLATED)
