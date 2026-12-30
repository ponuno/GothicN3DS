#!/bin/bash
set -eo pipefail
cd -- "$(dirname -- "$0")/archolos"
exec >rg52.log 2>&1
echo "Archolos RG52 $(date -Iseconds)"
uname -smr
engine=archolos-rg52
if [[ -s archolos-gles && ! -e software.flag ]]; then
    engine=archolos-gles
fi
echo "renderer=$engine"
for asset in data.pak legacy.pak "$engine"; do
    if [[ ! -s "$asset" ]]; then
        echo "Missing file: $asset"
        exit 1
    fi
done
if [[ ! -x ./$engine ]]; then
    chmod +x "./$engine"
fi
db=/storage/.config/PortMaster/gamecontrollerdb.txt
if [[ -r "$db" ]]; then
    export SDL_GAMECONTROLLERCONFIG_FILE="$db"
fi
export SDL_VIDEO_MINIMIZE_ON_FOCUS_LOSS=0
# Optional session-only upper bounds. Never raise a lower limit or change
# governors. Restore only our own values; leave subsequent OS changes alone.
declare -A previous applied
restore_caps() {
    local path
    for path in "${!previous[@]}"; do
        if [[ $(<"$path") == "${applied[$path]}" ]]; then
            echo "${previous[$path]}" >"$path" || echo "Cannot restore $path"
        fi
        echo "exit $path: $(<"$path")"
    done
}
cap() {
    local path=$1 limit=$2 value
    [[ -r $path && -w $path ]] || return 0
    value=$(<"$path")
    [[ $value =~ ^[0-9]+$ && $value -gt $limit ]] || return 0
    previous[$path]=$value
    applied[$path]=$limit
    if echo "$limit" >"$path"; then
        echo "$path: $value -> $(<"$path")"
    fi
}
if [[ -f cool.flag || ${RG52_COOL:-0} == 1 ]] && grep -aq 'RG52 MINI' /proc/device-tree/model; then
    trap restore_caps EXIT
    trap 'exit 130' INT TERM HUP
    cap /sys/devices/system/cpu/cpufreq/policy0/scaling_max_freq 1608000
    for gpu in /sys/class/devfreq/*gpu*/max_freq; do cap "$gpu" 700000000; done
    for path in "${!previous[@]}"; do
        echo "before launch $path: $(<"$path") (requested ${applied[$path]})"
    done
fi
# The current Ikarus shim can repeat the same pointer warnings every tick.
# Keep examples without filling the SD card over a long run.
"./$engine" "${RG52_TEST_FRAMES:-0}" 2>&1 | awk '
    /address translation failure|mem_ptrtoinst: address is null/ {
        if (++warnings == 41) print "Further pointer warnings suppressed"
        if (warnings > 40) next
    }
    {print; fflush()}
'
