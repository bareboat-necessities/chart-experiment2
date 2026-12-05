#!/usr/bin/env bash
set -euo pipefail

if (( $# < 2 || $# > 3 )); then
    echo "Usage: $0 VIEWER OUTPUT_DIRECTORY [CACHE_DIRECTORY]" >&2
    exit 2
fi

if [[ -z ${DISPLAY:-} ]]; then
    exec xvfb-run -a -s '-screen 0 2144x1888x24' env CHART_CAPTURE_XVFB=1 "$0" "$@"
fi

viewer=$1
output=$2
cache=()
if (( $# == 3 )); then
    cache=(--cache-dir "$3")
fi

export SDL_VIDEODRIVER=x11
mkdir -p -- "$output"
scratch=$(mktemp -d "$output/.capture.XXXXXX")
viewer_pid=''

stop_viewer() {
    if [[ -n $viewer_pid ]]; then
        kill "$viewer_pid" 2>/dev/null || true
        wait "$viewer_pid" 2>/dev/null || true
        viewer_pid=''
    fi
}

cleanup() {
    stop_viewer
    rm -rf -- "$scratch"
}
trap cleanup EXIT

capture() {
    local filename=$1 window colors background
    shift
    "$viewer" "${cache[@]}" "$@" --prepare-only
    "$viewer" "${cache[@]}" "$@" --offline >"$scratch/viewer.log" 2>&1 &
    viewer_pid=$!

    if window=$(timeout 15s xdotool search --sync --onlyvisible --pid "$viewer_pid"); then
        window=${window%%$'\n'*}
        if [[ $filename == full-chart.png && ${CHART_CAPTURE_XVFB:-} == 1 ]]; then
            xdotool windowmove --sync "$window" 32 32
            xdotool windowsize --sync "$window" 2080 1824
            xdotool key --window "$window" Home
            sleep 0.2
        fi
        for (( attempt=0; attempt<30; ++attempt )); do
            if magick import -window "$window" "$scratch/frame.png" 2>/dev/null &&
               colors=$(magick identify -format '%k' "$scratch/frame.png") && (( colors > 16 )); then
                background=$(magick identify -format '%[pixel:p{0,0}]' "$scratch/frame.png")
                magick "$scratch/frame.png" -trim +repage -bordercolor "$background" -border 12 "$scratch/chart.png"
                mv -f -- "$scratch/chart.png" "$output/$filename"
                stop_viewer
                return
            fi
            sleep 0.1
        done
    fi
    cat "$scratch/viewer.log" >&2
    echo "Could not capture $filename" >&2
    return 1
}

capture full-chart.png
capture buoys-and-beacons.png --panel AA5C1QO1
capture depths-and-currents.png --panel AA5C1HIO
capture port-features.png --panel AA5C1FOO
