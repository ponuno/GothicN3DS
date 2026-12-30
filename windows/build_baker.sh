#!/usr/bin/env bash
# Run inside MSYS2 UCRT64 by build_baker.bat.
set -e
cd "$(dirname "$0")/.."
unset CC CXX CFLAGS CXXFLAGS LDFLAGS CPATH LIBRARY_PATH
need="mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja git"
# (The mirrors are sometimes slow: try again, with no download timeout.)
for try in 1 2 3 4; do
  if pacman -S --needed --noconfirm --disable-download-timeout $need; then ok=1; break; fi
  echo "pacman failed, try $try of 4; changing the mirror order and trying again"
  sleep 3
done
[ -n "$ok" ] || { echo "could not install the compiler"; exit 1; }
which g++ cmake ninja
# The collision-cache host (bakes .col/.vbs/.wp for Gothic II/Archolos) is built
# once in its own directory and embedded into the one-file Gothic3DS-Baker.exe.
if [ ! -f build-og-win/port/opengothic/g3ds-og-host.exe ]; then
  rm -rf build-og-win
  cmake -S . -B build-og-win -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ \
    -DG3DS_BAKER_ONLY=OFF -DG3DS_OPENGOTHIC=ON -DG3DS_WITH_ZENKIT=ON -DG3DS_BUILD_TESTS=OFF -DCMAKE_EXE_LINKER_FLAGS=-static
  cmake --build build-og-win --target g3ds-og-host -j"$(nproc)"
fi
HOST_EXE="$(cygpath -m "$(pwd)/build-og-win/port/opengothic/g3ds-og-host.exe")"
rm -rf build-win
cmake -S . -B build-win -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ \
  -DG3DS_BAKER_ONLY=ON -DG3DS_OG_HOST_EXE="$HOST_EXE"
cmake --build build-win --target g3ds-bake Gothic3DS-Baker dmrender -j"$(nproc)"
cp build-win/g3ds-bake.exe build-win/Gothic3DS-Baker.exe windows/
cp build-win/tools/dmrender/dmrender.exe windows/ 2>/dev/null || cp "$(find build-win -name dmrender.exe | head -1)" windows/
