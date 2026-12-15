#!/usr/bin/env bash
# Update / inspect the OpenGothic upstream submodule.
#
# Usage:
#   scripts/opengothic_update.sh [--check | --accept | --build]
#
#   --check   (default) fetch upstream master and show what is new + overlay conflicts
#   --accept  switch the submodule working tree to the fetched upstream master
#   --build   run --check and then scripts/opengothic_build.sh if it exists
#
# The submodule must stay read-only: local port code belongs in port/opengothic,
# port/overlay and port/patches.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SUB="$ROOT/third_party/OpenGothic"
OVERLAY="$ROOT/port/overlay"
UPSTREAM_URL="${OPENGOTHIC_UPSTREAM_URL:-https://github.com/Try/OpenGothic.git}"
BRANCH="${OPENGOTHIC_BRANCH:-master}"
MODE="check"

for arg in "$@"; do
	case "$arg" in
		--check)  MODE="check" ;;
		--accept) MODE="accept" ;;
		--build)  MODE="build" ;;
		-h|--help)
			sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'
			exit 0
			;;
		*)
			echo "unknown option: $arg" >&2
			exit 2
			;;
	esac
done

if [ ! -d "$SUB/.git" ] && [ ! -f "$SUB/.git" ]; then
	echo "error: $SUB is not an initialized submodule" >&2
	echo "run: git submodule update --init third_party/OpenGothic" >&2
	exit 1
fi

if ! git -C "$SUB" diff --quiet || ! git -C "$SUB" diff --cached --quiet; then
	echo "warning: third_party/OpenGothic has local modifications; it must stay read-only" >&2
fi

old="$(git -C "$SUB" rev-parse HEAD)"
echo "current OpenGothic: $old"

# Fetch only the needed branch tip. Shallow fetch works with shallow submodules.
git -C "$SUB" fetch --quiet --depth 1 "$UPSTREAM_URL" "$BRANCH"
new="$(git -C "$SUB" rev-parse FETCH_HEAD)"

if [ "$new" = "$old" ]; then
	echo "upstream $BRANCH: up to date ($new)"
else
	echo "upstream $BRANCH: $new"
	echo
	echo "commits $old..$new:"
	git -C "$SUB" log --oneline --no-decorate "$old..$new" 2>/dev/null || \
		git -C "$SUB" log --oneline --no-decorate -20 "$new"
	echo
	echo "changed files:"
	git -C "$SUB" diff --stat "$old" "$new" 2>/dev/null || echo "  (shallow history: fetch the old commit for a full diff)"
fi

# Check whether upstream touched anything our overlay replaces or patches.
conflicts=0
if [ -d "$OVERLAY" ]; then
	while IFS= read -r -d '' f; do
		rel="${f#"$OVERLAY"/}"
		case "$rel" in
			README.md) continue ;;
		esac
		if [ -n "$(git -C "$SUB" diff --name-only "$old" "$new" -- "$rel" 2>/dev/null || true)" ]; then
			echo "overlay conflict: $rel changed upstream" >&2
			conflicts=$((conflicts + 1))
		fi
	done < <(find "$OVERLAY" -type f -print0)
fi
if [ -d "$ROOT/port/patches" ]; then
	for p in "$ROOT"/port/patches/*.patch "$ROOT"/port/patches/*.diff; do
		[ -e "$p" ] || continue
		if ! git -C "$SUB" apply --check "$p" 2>/dev/null; then
			echo "patch does not apply cleanly to current tree: $(basename "$p")" >&2
			conflicts=$((conflicts + 1))
		fi
	done
fi
if [ "$conflicts" -gt 0 ]; then
	echo "warning: $conflicts upstream overlap(s) need attention after update" >&2
else
	echo "overlay/patches: no upstream conflicts detected"
fi

case "$MODE" in
	check|build)
		if [ "$new" != "$old" ]; then
			echo
			echo "to try the update: scripts/opengothic_update.sh --accept"
		fi
		;;
	accept)
		if [ "$new" != "$old" ]; then
			git -C "$SUB" checkout --quiet --detach "$new"
			echo "submodule switched to $new"
			echo "stage it after a successful build: git add third_party/OpenGothic"
		else
			echo "already at upstream tip"
		fi
		;;
esac

if [ "$MODE" = "build" ]; then
	if [ -x "$ROOT/scripts/opengothic_build.sh" ]; then
		"$ROOT/scripts/opengothic_build.sh"
	else
		echo "scripts/opengothic_build.sh not present yet (build target comes in milestone M0/M1)"
	fi
fi
