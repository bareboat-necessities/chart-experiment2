#!/usr/bin/env bash
set -euo pipefail

viewer=$(realpath "${1:?Pass the chart-experiment2 executable}")
corrected_archive=${2:-}
test_dir=$(dirname -- "$(realpath "${BASH_SOURCE[0]}")")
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
run_and_record "$work_dir/default-explicit.log" "$viewer" --cache-dir "$cache_dir" --offline --prepare-only \
    --safety-depth 8 --safety-contour 10 --shallow-contour 5 --deep-contour 30 \
    --depth-shades 4 --shallow-pattern off --contour-labels on --symbols traditional --boundaries symbolized
grep -Fq 'Scene cache hit S-57 Chart 1' "$work_dir/default-explicit.log"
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
grep -Eq 'S-101 geometry portrayal used [1-9][0-9]* catalogue rules' "$work_dir/noaa-cold.log"
if [ -n "${CHART_GEOMETRY_TEST:-}" ]; then
    catalogues=("$cache_dir/portrayal/"*.zip)
    test "${#catalogues[@]}" -eq 1
    test -f "${catalogues[0]}"
    "$CHART_GEOMETRY_TEST" "${catalogues[0]}"
fi

# Prepare the catalogue once, then portray in another palette with neither the
# network nor the catalogue ZIP: only the prepared rules and atlases remain.
prepared_cache="$work_dir/prepared"
mkdir -p "$prepared_cache/portrayal"
cp "$cache_dir/portrayal/Signed101_PC_2.1.0.zip" "$prepared_cache/portrayal/"
cp -R "$cache_dir/sources" "$prepared_cache/"
run_and_record "$work_dir/prepare-catalogue.log" "$viewer" --cache-dir "$prepared_cache" --offline --prepare-catalogue
grep -Fq '(3 atlas(es) built' "$work_dir/prepare-catalogue.log"
rm "$prepared_cache/portrayal/Signed101_PC_2.1.0.zip"
run_and_record "$work_dir/prepared-night.log" "$viewer" --cache-dir "$prepared_cache" --offline --cell US5BOSCD \
    --palette night --prepare-only
grep -Fq 'Portrayal atlas cache hit' "$work_dir/prepared-night.log"
grep -Fq ', 0 rule errors, 0 missing symbols)' "$work_dir/prepared-night.log"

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
    if [ -n "$expected_label" ]; then
        grep -Fiq "$expected_label" "$work_dir/$name-text.log"
    fi
}

check_portrayals_differ() {
    local first=$1 second=$2 description=$3 scale=$4
    local name
    for name in "$first" "$second"; do
        if [ ! -f "$work_dir/$name-$scale.ppm" ]; then
            pdftoppm -singlefile -scale-to "$scale" "$work_dir/$name.pdf" "$work_dir/$name-$scale"
        fi
    done
    if cmp -s "$work_dir/$first-$scale.ppm" "$work_dir/$second-$scale.ppm"; then
        printf '%s rendered identically\n' "$description" >&2
        exit 1
    fi
}

check_vector_pdf full-chart 'ECDIS SYMBOLS' --chart1
grep -Fq 'Scene cache hit S-57 Chart 1' "$work_dir/full-chart-export.log"
check_vector_pdf display-active 'Fl(2) W 10s' --panel AA5C1AB1 --pdf-scale 14000 \
    --date-range 2014-08-27,2014-08-27
check_vector_pdf display-expired 'Information about chart display' --panel AA5C1AB1 --pdf-scale 14000 \
    --date-range 2014-08-28,2014-08-28
if grep -Fq 'Fl(2) W 10s' "$work_dir/display-expired-text.log"; then
    printf '%s\n' 'Expired Chart 1 light appeared after the encoded end date' >&2
    exit 1
fi
check_vector_pdf display-winter 'Information about chart display' --panel AA5C1AB1 --pdf-scale 14000 \
    --date-range 2014-12-01,2014-12-01
check_portrayals_differ display-expired display-winter 'Active and inactive seasonal buoy' 500
if "$viewer" --help --date-range 2014-02-29,2014-03-01 > "$work_dir/invalid-date.log" 2>&1; then
    printf '%s\n' 'Invalid portrayal date was accepted' >&2
    exit 1
fi
if [ -n "$corrected_archive" ]; then
    check_vector_pdf corrected-chart 'ECDIS SYMBOLS' --chart1-archive "$corrected_archive"
    grep -Fq '(14 cells,' "$work_dir/corrected-chart-export.log"
fi
check_vector_pdf depths-panel 'quality of data' --panel AA5C1HIO
check_vector_pdf depths-paper 'Magnetic variation unavailable' --panel AA5C1HIO --pdf-layout paper
grep -Fq 'Sounding datum (depths)' "$work_dir/depths-paper-text.log"
grep -Eq '°.*[NS]' "$work_dir/depths-paper-text.log"
grep -Eq '°.*[EW]' "$work_dir/depths-paper-text.log"
if grep -Fq 'MAGNETIC' "$work_dir/depths-paper-text.log"; then
    printf '%s\n' 'The paper layout drew a magnetic ring without encoded magnetic variation' >&2
    exit 1
fi
check_vector_pdf depths-two-shades 'quality of data' --panel AA5C1HIO --depth-shades 2
check_portrayals_differ depths-panel depths-two-shades 'Two- and four-shade depth areas' 500
check_vector_pdf depths-low-safety 'quality of data' --panel AA5C1HIO --safety-depth 3
check_portrayals_differ depths-panel depths-low-safety 'Safety depths of 8 and 3 metres' 500
check_vector_pdf depths-no-labels 'quality of data' --panel AA5C1HIO --contour-labels off
check_portrayals_differ depths-panel depths-no-labels 'Optional contour labels on and off' 500
check_vector_pdf depths-shallow-pattern 'quality of data' --panel AA5C1HIO --shallow-pattern on
check_portrayals_differ depths-panel depths-shallow-pattern 'Shallow pattern on and off' 500
"${CHART_TEST_PYTHON:-python3}" "$test_dir/shallow_pattern.py" "$viewer" "$cache_dir" "$work_dir"
"${CHART_TEST_PYTHON:-python3}" -B "$test_dir/place_names.py" --check "$viewer" "$cache_dir" "$work_dir/place-names"
"${CHART_TEST_PYTHON:-python3}" "$test_dir/isogonic.py" "$viewer" "$cache_dir" "$work_dir"
"${CHART_TEST_PYTHON:-python3}" "$test_dir/sector_lights.py" --check "$viewer" "$cache_dir" "$work_dir"
check_vector_pdf route-panel '090 deg' --panel AA5C1MOO --pdf-scale 14000
check_vector_pdf aids-panel 'LFl W 10s' --panel AA5C1PRS --pdf-scale 14000
grep -Fq '311 deg' "$work_dir/aids-panel-text.log"
grep -Fq 'Fl(3) G 12s' "$work_dir/aids-panel-text.log"
check_vector_pdf buoy-traditional 'Buoys and beacons (Q)' --panel AA5C1QO1 --pdf-scale 14000
check_vector_pdf buoy-simplified 'Buoys and beacons (Q)' --panel AA5C1QO1 --pdf-scale 14000 --symbols simplified
grep -Fq 'Scene cache miss AA5C1QO1' "$work_dir/buoy-simplified-export.log"
run_and_record "$work_dir/buoy-simplified-warm.log" "$viewer" --cache-dir "$cache_dir" --offline \
    --panel AA5C1QO1 --symbols simplified --prepare-only
grep -Fq 'Scene cache hit AA5C1QO1' "$work_dir/buoy-simplified-warm.log"
check_portrayals_differ buoy-traditional buoy-simplified 'Traditional and simplified buoy symbols' 500
check_vector_pdf topmarks-dangers-off 'Topmarks (Q)' --panel AA5C1QO2 --pdf-scale 14000 --shallow-water-dangers off
check_vector_pdf topmarks-dangers-on 'Topmarks (Q)' --panel AA5C1QO2 --pdf-scale 14000 --shallow-water-dangers on
check_portrayals_differ topmarks-dangers-off topmarks-dangers-on 'Shallow-water isolated-danger portrayal' 500
check_vector_pdf noaa-boston '' --cell US5BOSCD
grep -Eq '(L?Fl|Q)(\([0-9]+\))?[[:blank:]]*[WRGY][[:blank:]]*[0-9]+(\.[0-9]+)?s' \
    "$work_dir/noaa-boston-text.log"
run_and_record "$work_dir/noaa-fog-signals.log" env -u DISPLAY -u WAYLAND_DISPLAY \
    "$viewer" --cache-dir "$cache_dir" --offline --cell US5BOSCD --feature-info FOGSIG
grep -Fq 'Scene cache hit US5BOSCD' "$work_dir/noaa-fog-signals.log"
grep -Fq 'Signal group (SIGGRP): (1)' "$work_dir/noaa-fog-signals.log"
grep -Fq 'Signal period (SIGPER): 10 s' "$work_dir/noaa-fog-signals.log"
grep -Fq 'Signal sequence (SIGSEQ): 01.0+(09.0)' "$work_dir/noaa-fog-signals.log"
check_vector_pdf colour-day 'colour test diagram' --panel AA5C1WOO --pdf-scale 14000 --palette day
check_vector_pdf colour-dusk 'colour test diagram' --panel AA5C1WOO --pdf-scale 14000 --palette dusk
check_portrayals_differ colour-day colour-dusk 'Day and dusk exports' 128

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
