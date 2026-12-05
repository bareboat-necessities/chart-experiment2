#!/usr/bin/env bash
set -euo pipefail

if (( $# < 2 || $# > 3 )); then
    echo "Usage: $0 VIEWER OUTPUT_DIRECTORY [CACHE_DIRECTORY]" >&2
    exit 2
fi

if [[ -z ${DISPLAY:-} ]]; then
    exec xvfb-run -a -s '-screen 0 1920x1400x24' bash "$0" "$@"
fi

viewer=$1
output=$2
cache=()
if (( $# == 3 )); then
    cache=(--cache-dir "$3")
fi

catalogue_url='https://www.charts.noaa.gov/ENCs/ENCsIndv.shtml'
script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
export SDL_VIDEODRIVER=x11
mkdir -p -- "$output"
scratch=$(mktemp -d)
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

curl --fail --silent --show-error --location --proto '=https' --proto-redir '=https' \
    --retry 3 --connect-timeout 15 --max-time 90 "$catalogue_url" -o "$scratch/catalogue.html"
python3 "$script_dir/render-noaa-us1-catalog.py" "$scratch/catalogue.html" >"$scratch/catalogue.tsv"

frame_is_ready() {
    local info width height colors top_left top_right bottom_left bottom_right brightness
    local format='%w %h %k %[pixel:p{0,0}] %[pixel:p{1599,0}] %[pixel:p{0,1199}] %[pixel:p{1599,1199}] %[fx:p{0,0}.r+p{0,0}.g+p{0,0}.b]'
    info=$(magick identify -format "$format" "$scratch/frame.png") || return 1
    read -r width height colors top_left top_right bottom_left bottom_right brightness <<<"$info"
    # A resized X11 window exposes unpainted corners until Vulkan presents the
    # new swapchain. The fitted chart has the same background in every corner.
    [[ $width == 1600 && $height == 1200 && $colors =~ ^[0-9]+$ &&
       $top_left == "$top_right" && $top_left == "$bottom_left" &&
       $top_left == "$bottom_right" && $brightness != 0 ]] && (( colors > 1 ))
}

capture() {
    local cell=$1 window
    local -a args=(--cell "$cell" "${cache[@]}")
    rm -f -- "$output/$cell.png" "$scratch/frame.png"

    if ! timeout 240s "$viewer" "${args[@]}" --prepare-only; then
        echo "Could not download or prepare $cell" >&2
        return 1
    fi

    "$viewer" "${args[@]}" --offline >"$scratch/viewer.log" 2>&1 &
    viewer_pid=$!

    if window=$(timeout 30s xdotool search --sync --onlyvisible --pid "$viewer_pid"); then
        window=${window%%$'\n'*}
        if timeout 10s xdotool windowmove --sync "$window" 16 16 &&
           timeout 10s xdotool windowsize --sync "$window" 1600 1200 &&
           timeout 10s xdotool key --window "$window" Home; then
            for (( attempt=0; attempt<30; ++attempt )); do
                if ! kill -0 "$viewer_pid" 2>/dev/null; then
                    break
                fi
                if magick import -window "$window" "$scratch/frame.png" 2>/dev/null &&
                   frame_is_ready &&
                   mv -f -- "$scratch/frame.png" "$output/$cell.png"; then
                    stop_viewer
                    return 0
                fi
                sleep 0.2
            done
        fi
    fi

    cat "$scratch/viewer.log" >&2
    stop_viewer
    echo "Could not capture the Vulkan frame for $cell" >&2
    return 1
}

rendered=0
failed=0
cancelled=()
printf 'cell\tstatus\tzip_url\tpng\n' >"$output/manifest.tsv"
while IFS=$'\t' read -r status cell source; do
    if [[ $status == cancelled ]]; then
        cancelled+=("$cell")
        printf '%s\tcancelled\t%s\t\n' "$cell" "$source" >>"$output/manifest.tsv"
    elif capture "$cell"; then
        rendered=$((rendered + 1))
        printf '%s\trendered\t%s\t%s.png\n' "$cell" "$source" "$cell" >>"$output/manifest.tsv"
    else
        failed=$((failed + 1))
        printf '%s\tfailed\t%s\t\n' "$cell" "$source" >>"$output/manifest.tsv"
    fi
done <"$scratch/catalogue.tsv"

write_summary() {
    printf 'NOAA US1 ENC images\n\n'
    printf 'Rendered %s active cells with Vulkan. %s active cells failed.\n\n' "$rendered" "$failed"
    printf 'The artifact contains one PNG per rendered cell and a manifest with the NOAA ZIP links.\n\n'
    if (( ${#cancelled[@]} > 0 )); then
        printf 'NOAA marks these %s cells as cancelled, so the batch skipped them.\n\n' "${#cancelled[@]}"
        printf -- '- `%s`\n' "${cancelled[@]}"
    fi
}

write_summary
if [[ -n ${GITHUB_STEP_SUMMARY:-} ]]; then
    write_summary >>"$GITHUB_STEP_SUMMARY"
fi
(( rendered > 0 && failed == 0 ))
