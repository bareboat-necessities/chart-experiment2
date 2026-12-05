#!/usr/bin/env bash
set -euo pipefail

viewer=$(realpath "${1:?Pass the chart-experiment2 executable}")
work_dir=$(mktemp -d)
trap 'rm -rf -- "$work_dir"' EXIT

# Keep the cold run independent of any chart or portrayal assets from a previous run.
cache_dir="$work_dir/cache"
run_and_record() {
    local log_file=$1
    shift
    "$@" 2>&1 | tee "$log_file"
}

# Exercise the default with no display server, then use a NOAA harbor cell to cover a
# different source and a dense mix of soundings, area boundaries, and point symbols.
run_and_record "$work_dir/default-cold.log" env -u DISPLAY -u WAYLAND_DISPLAY \
    "$viewer" --cache-dir "$cache_dir" --prepare-only
grep -Fq 'Scene cache miss' "$work_dir/default-cold.log"
grep -Fq '(0 unsupported points, 0 rule errors, 0 missing symbols)' "$work_dir/default-cold.log"
grep -Eq 'S-101 geometry portrayal used [1-9][0-9]* catalogue rules' "$work_dir/default-cold.log"
grep -Eq '^S-57 Chart 1 ready .*\(14 cells, .* [1-9][0-9]* symbol instances\)' "$work_dir/default-cold.log"
run_and_record "$work_dir/default-warm.log" "$viewer" --cache-dir "$cache_dir" --offline --prepare-only
grep -Fq 'Scene cache hit' "$work_dir/default-warm.log"
grep -Fq 'Portrayal atlas cache hit' "$work_dir/default-warm.log"
grep -Fq '(14 cells,' "$work_dir/default-warm.log"
run_and_record "$work_dir/panels.log" "$viewer" --cache-dir "$cache_dir" --offline --list-panels
test "$(grep -Ec '^AA[45]C1[A-Z0-9]{3}( |$)' "$work_dir/panels.log")" -eq 14
run_and_record "$work_dir/overview.log" "$viewer" --cache-dir "$cache_dir" --offline --panel AA4C1XMS --prepare-only
full_symbols=$(sed -n 's/^S-57 Chart 1 ready .* \([0-9][0-9]*\) symbol instances)$/\1/p' "$work_dir/default-cold.log")
overview_symbols=$(sed -n 's/^AA4C1XMS ready .* \([0-9][0-9]*\) symbol instances)$/\1/p' "$work_dir/overview.log")
test "$full_symbols" -gt "$overview_symbols"
run_and_record "$work_dir/panel.log" "$viewer" --cache-dir "$cache_dir" --offline --panel AA5C1QO2 --prepare-only
grep -Fq ', 0 rule errors, 0 missing symbols)' "$work_dir/panel.log"
grep -Eq '^AA5C1QO2 ready .* [1-9][0-9]* symbol instances\)' "$work_dir/panel.log"
run_and_record "$work_dir/noaa-cold.log" "$viewer" --cache-dir "$cache_dir" --cell US5BOSCD --prepare-only
grep -Fq 'Scene cache miss' "$work_dir/noaa-cold.log"
grep -Fq ', 0 rule errors, 0 missing symbols)' "$work_dir/noaa-cold.log"

check_vector_pdf() {
    local name=$1 expected_label=$2
    shift 2
    local document="$work_dir/$name.pdf"
    run_and_record "$work_dir/$name-export.log" env -u DISPLAY -u WAYLAND_DISPLAY \
        VK_DRIVER_FILES="$work_dir/no-vulkan-driver.json" \
        "$viewer" --cache-dir "$cache_dir" --offline --pdf "$document" "$@"

    LC_ALL=C pdfinfo "$document" > "$work_dir/$name-info.log"
    grep -Eq '^Pages:[[:space:]]+1[[:space:]]*$' "$work_dir/$name-info.log"
    pdfimages -list "$document" > "$work_dir/$name-images.log"
    awk 'NR > 2 && NF { print > "/dev/stderr"; has_images = 1 } END { exit has_images }' \
        "$work_dir/$name-images.log"
    pdftotext -layout "$document" "$work_dir/$name-text.log"
    grep -Fiq "$expected_label" "$work_dir/$name-text.log"
}

check_vector_pdf full-chart 'ECDIS SYMBOLS' --chart1
grep -Fq 'Scene cache hit S-57 Chart 1' "$work_dir/full-chart-export.log"
check_vector_pdf depths-panel 'quality of data' --panel AA5C1HIO
check_vector_pdf route-panel '090 deg' --panel AA5C1MOO --pdf-scale 14000
check_vector_pdf aids-panel 'LFl W 10s' --panel AA5C1PRS --pdf-scale 14000
check_vector_pdf colour-day 'colour test diagram' --panel AA5C1WOO --pdf-scale 14000 --palette day
check_vector_pdf colour-dusk 'colour test diagram' --panel AA5C1WOO --pdf-scale 14000 --palette dusk
for palette in day dusk; do
    pdftoppm -singlefile -scale-to 128 "$work_dir/colour-$palette.pdf" "$work_dir/colour-$palette"
done
if cmp -s "$work_dir/colour-day.ppm" "$work_dir/colour-dusk.ppm"; then
    printf '%s\n' 'Day and dusk exports rendered identically' >&2
    exit 1
fi

export XDG_RUNTIME_DIR="$work_dir/runtime"
mkdir -m 700 "$XDG_RUNTIME_DIR"
export SDL_VIDEODRIVER=x11
export VK_DRIVER_FILES=${VK_DRIVER_FILES:-/usr/share/vulkan/icd.d/lvp_icd.json}
export VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation
export VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
test -r "$VK_DRIVER_FILES"
test -r "${VK_LAYER_PATH:-/usr/share/vulkan/explicit_layer.d}/VkLayer_khronos_validation.json"

run_and_record "$work_dir/vulkan.log" timeout 60s xvfb-run -a -s '-screen 0 1280x800x24' \
    bash -ec '
        "$1" --cache-dir "$2" --offline --frames 3 --chart1
        "$1" --cache-dir "$2" --offline --frames 3 --cell US5BOSCD
    ' smoke "$viewer" "$cache_dir"
grep -Fq 'Scene cache hit S-57 Chart 1' "$work_dir/vulkan.log"
grep -Fq 'Scene cache hit US5BOSCD' "$work_dir/vulkan.log"
if grep -Eq 'Validation Error|VUID-[^ ]+|SYNC-HAZARD' "$work_dir/vulkan.log"; then
    printf '%s\n' 'Vulkan validation reported an error' >&2
    exit 1
fi
