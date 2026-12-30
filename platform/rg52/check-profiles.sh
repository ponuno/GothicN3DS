#!/bin/bash
# Run from SSH with the launcher idle. Two capped, fixed-step runs, no saves.
set -eu
cd "${1:-/storage/roms/ports}/archolos"
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/var/run/0-runtime-dir}
export WAYLAND_DISPLAY=${WAYLAND_DISPLAY:-wayland-1}
export SDL_VIDEODRIVER=wayland RG52_FIXED=1 RG52_FPS=60 RG52_TEST_FRAMES=600
export RG52_CAPTURE=1 G3DS_OG_DIAG=1
if [[ -e world.txt ]] || pidof archolos-gles archolos-rg52 >/dev/null; then
    echo "Close the game and move world.txt before testing."
    exit 1
fi
if [[ -e software.flag || -e cool.flag || ! -x archolos-gles ]]; then
    echo "Test requires GLES and no manual profile flags."
    exit 1
fi
trap 'rm -f world.txt' EXIT
echo ARCHOLOS_ISLAND.ZEN >world.txt
for profile in 0 1; do
    echo "cool=$profile"
    cat /sys/class/thermal/thermal_zone0/temp
    RG52_COOL=$profile timeout -k 5 90 bash ../Archolos.sh || { tail -15 rg52.log; exit 1; }
    grep -E 'max_freq|legacy frame 5|GPU=|hero=|pad=|fps=|GLES|average=|effects|interval|audio unavailable' rg52.log
    mv capture.bmp "profile$profile.bmp"
    cp rg52.log "profile$profile.log"
    cat /sys/class/thermal/thermal_zone0/temp
    cat /sys/devices/system/cpu/cpufreq/policy0/scaling_max_freq /sys/class/devfreq/*gpu*/max_freq
done
