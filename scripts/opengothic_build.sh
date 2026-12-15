#!/usr/bin/env bash
# Build/check the OpenGothic host port layer.
# Called by `scripts/opengothic_update.sh --build` and usable by hand.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${OPENGOTHIC_BUILD_DIR:-$ROOT/build-og}"
JOBS="${OPENGOTHIC_JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"

if [ ! -f "$BUILD_DIR/build.ninja" ] && [ ! -f "$BUILD_DIR/Makefile" ] && [ ! -f "$BUILD_DIR/CMakeCache.txt" ]; then
	gen=()
	if command -v ninja >/dev/null 2>&1; then
		gen=(-G Ninja)
	fi
	cmake -S "$ROOT" -B "$BUILD_DIR" "${gen[@]}" -DCMAKE_BUILD_TYPE=Release
fi

cmake --build "$BUILD_DIR" --target test_og_script test_og_backend test_og_pica g3ds-og-host g3ds-og-pack -j "$JOBS"

# Verify the submodule is untouched and report what was compiled from it.
if [ -d "$ROOT/third_party/OpenGothic/.git" ] || [ -f "$ROOT/third_party/OpenGothic/.git" ]; then
	if ! git -C "$ROOT/third_party/OpenGothic" diff --quiet || \
	   ! git -C "$ROOT/third_party/OpenGothic" diff --cached --quiet; then
		echo "error: third_party/OpenGothic has local edits; upstream must stay unmodified" >&2
		exit 1
	fi
fi

if [ -x "$BUILD_DIR/port/opengothic/test_og_script" ] || [ -f "$BUILD_DIR/port/opengothic/test_og_script.exe" ]; then
	"$BUILD_DIR/port/opengothic/test_og_script"
	if [ -x "$BUILD_DIR/port/opengothic/test_og_backend" ] || [ -f "$BUILD_DIR/port/opengothic/test_og_backend.exe" ]; then
		"$BUILD_DIR/port/opengothic/test_og_backend" "$BUILD_DIR/og_backend.png" -g "$BUILD_DIR/og_pakvfs_root"
	fi
	if [ -x "$BUILD_DIR/port/opengothic/test_og_pica" ] || [ -f "$BUILD_DIR/port/opengothic/test_og_pica.exe" ]; then
		"$BUILD_DIR/port/opengothic/test_og_pica"
	fi
	if [ -x "$BUILD_DIR/port/opengothic/g3ds-og-host" ] || [ -f "$BUILD_DIR/port/opengothic/g3ds-og-host.exe" ]; then
		"$BUILD_DIR/port/opengothic/g3ds-og-host" | tail -1
	fi
elif command -v ctest >/dev/null 2>&1; then
	ctest --test-dir "$BUILD_DIR" -R '^opengothic_(script|host|backend|pica)$' --output-on-failure
fi
