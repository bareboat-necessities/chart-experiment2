# Chart Experiment 2

A C++20 Vulkan viewer for S-57 Electronic Navigational Charts on Debian 13 Trixie. The default view opens the full S-57 ECDIS Chart 1, with all 14 cells in their chart positions. Open one cell on its own, download a NOAA ENC by cell ID, or load an S-57 exchange set from disk.

NOAA’s [U.S. Chart No. 1](https://nauticalcharts.noaa.gov/publications/us-chart-1.html) is a reference publication. The default vector test chart comes from Australia’s [ECDIS Chart 1 Edition 4.0.3 submission to the IHO ENC Working Group](https://iho.int/en/encwg5-2020-0), item ENCWG5-4.2C. For U.S. geographic coverage, select a cell from the [NOAA ENC catalog](https://www.charts.noaa.gov/ENCs/ENCsIndv.shtml).

## Build on Debian 13

Use the same dependencies on amd64 PCs and 64-bit Raspberry Pi 4 or 5 desktops. The viewer uses Vulkan 1.0 and SDL2 under X11 or Wayland. The open-source Vulkan driver on Raspberry Pi is [Mesa V3DV](https://docs.mesa3d.org/drivers/v3d.html). Run `vulkaninfo --summary` to check which driver the system exposes.

```sh
sudo apt install build-essential ca-certificates cmake fonts-dejavu-core ninja-build pkg-config glslang-tools \
  libarchive-dev libcairo2-dev libcurl4-openssl-dev libgdal-dev libgeos-dev liblua5.4-dev \
  librsvg2-dev libsdl2-dev libssl-dev libvulkan-dev libxml2-dev mesa-vulkan-drivers vulkan-tools

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/chart-experiment2
```

`cmake --install build --prefix "$HOME/.local"` installs the program and its SPIR-V shaders. Use a driver that supports your GPU if the machine uses a proprietary graphics stack.

## Open a chart

```sh
./build/chart-experiment2 --chart1              # Full S-57 ECDIS Chart 1, also the default
./build/chart-experiment2 --list-panels         # All 14 IHO Chart 1 cells
./build/chart-experiment2 --panel AA4C1XMS      # Overview cell by itself
./build/chart-experiment2 --panel AA5C1QO2      # Buoy and beacon topmarks
./build/chart-experiment2 --cell US1GLBCF       # NOAA overview, usage band 1
./build/chart-experiment2 --cell US5NYCBG       # New York Lower Bay
./build/chart-experiment2 --enc path/to/CELL.000
./build/chart-experiment2 --enc path/to/CELL.zip
./build/chart-experiment2 --cell US5NYCBG --prepare-only
./build/chart-experiment2 --cell US5NYCBG --offline
```

Drag with the left mouse button or use the arrow keys to pan. Zoom with the wheel or `+` and `-`, reset with `Home`, and close with `Esc`. Right-click near an aid to inspect its encoded characteristics, including colocated lights, buoy and topmark records, and fog signals. Use `--feature-info FOGSIG` to list fog-signal records in a terminal, including series, intervals, and periods when encoded.

Run `scripts/capture-chart1.sh build/chart-experiment2 output-directory` to capture the whole chart and three detail panels as PNGs. The capture script uses ImageMagick, xdotool and Xvfb with xauth.

Keep a local `.000` beside its numbered updates `.001`, `.002`, and so on. GDAL applies the updates during preprocessing. Use `--chart1-archive path/to/Chart1.zip` for a local copy of the complete S-57 Chart 1 set. A ZIP passed with `--enc` or `--url` should contain one base cell. Use `--refresh` to check for new editions or updates to a downloaded cell.

### ECDIS Chart 1 panels

| Cell ID | Contents |
| --- | --- |
| `AA4C1XMS` | Chart 1 overview |
| `AA5C1AB1` | Chart display, symbol size and colour checks |
| `AA5C1AB2` | Chart display, updates and unknown objects |
| `AA5C1CDE` | Natural and man-made features |
| `AA5C1FOO` | Port features |
| `AA5C1HIO` | Depths, currents and data quality |
| `AA5C1JKL` | Seabed, obstructions and pipelines |
| `AA5C1MNS` | Virtual AIS aids to navigation |
| `AA5C1MOO` | Traffic routes |
| `AA5C1NOO` | Special areas |
| `AA5C1PRS` | Aids and services |
| `AA5C1QO1` | Buoys, beacons and daymarks |
| `AA5C1QO2` | Buoy and beacon topmarks |
| `AA5C1WOO` | Colour test diagram |

## Export a vector PDF

```sh
./build/chart-experiment2 --pdf chart-1.pdf
./build/chart-experiment2 --panel AA5C1HIO --pdf depths-and-currents.pdf
```

The exporter fits the selected chart to one page and draws vector chart geometry, the original S-101 SVG symbols and the chart text. It uses the same selected palette and chart cache as the Vulkan viewer. Add `--offline` to export using previously downloaded sources and catalogue files. Export works without a desktop session.

## Change portrayal settings

The viewer and exporter accept the same settings. Depths are in metres. When the requested safety contour falls between encoded contours, the chart uses the next deeper encoded contour.

| Option | Effect |
| --- | --- |
| `--safety-depth N` | Set the depth that distinguishes prominent soundings. |
| `--safety-contour N` | Set the threshold for safety boundaries and depth shading. |
| `--shallow-contour N` and `--deep-contour N` | Set the additional boundaries in four-shade mode. |
| `--depth-shades 2\|4` and `--shallow-pattern on\|off` | Set the depth palette and shallow-water hatching. |
| `--contour-labels on\|off` | Toggle ordinary depth-contour labels. Safety-contour labels remain visible. |
| `--data-quality on\|off` | Show the S-101 bathymetric quality overlay. The Chart 1 H/I panel enables it by default. |
| `--shallow-water-dangers on\|off` | Show isolated-danger symbols for hazards in shallow water. Chart 1 plot 13 uses this option. |
| `--date-range YYYY-MM-DD,YYYY-MM-DD` | Display features active during an inclusive calendar range. Chart 1 highlights validity changes in the range. Plot 2 includes August 27, 2014. |
| `--symbols traditional\|simplified` | Set the aids-to-navigation symbol style. |
| `--boundaries symbolized\|plain` | Set the boundary style. |
| `--palette day\|dusk\|night` | Set the S-101 catalogue palette. |

Chart 1 defaults to traditional symbols, symbolized boundaries, four shades, an 8 m safety depth, and a 10 m safety contour. Geographic ENCs default to simplified symbols, plain boundaries, two shades, and a 30 m safety depth and safety contour.

```sh
./build/chart-experiment2 --cell US5BOSCD --symbols traditional --safety-depth 8 --safety-contour 10
./build/chart-experiment2 --panel AA5C1HIO --depth-shades 4 --shallow-pattern on --pdf depths.pdf
```

## Compare Chart 1 panels

The [Beetlebug Chart 1 example](https://beetlebug.org/chartplotter/chart1/) frames individual detail cells at 1:14,000. Use the same scale for a PDF comparison. The full composite and the overview cell `AA4C1XMS` are available separately. The two viewers use different revisions of the S-52 Chart 1 source cells, so compare corresponding examples by feature and panel.

```sh
./build/chart-experiment2 --panel AA5C1QO1 --pdf-scale 14000 --pdf buoys-and-beacons.pdf
./build/chart-experiment2 --panel AA5C1WOO --palette dusk --pdf-scale 14000 --pdf colour-test-dusk.pdf
```

The IHO also hosts the [2022 Chart 1 correction proposal](https://iho.int/en/encwg7-2022-0), item ENCWG7-5.2. Pass its corrected ZIP to `--chart1-archive` to inspect that exchange set.

### Render the acceptance plots

```sh
sudo apt install curl poppler-utils python3-pil
python3 scripts/render-chart1.py build/chart-experiment2 chart1-review
```

The script pins the 2022 corrected exchange set. It renders the 14 numbered plots at 1:60,000 for the overview and 1:14,000 for the details. It also exports a supplementary 1:5,000 buoyage-direction plot, the full composite, and the three palettes of the colour test diagram. Each case has a scalable PDF, a 120 DPI PNG, source settings and a log. The **Render ECDIS Chart 1** workflow publishes those files as an artifact.

For side-by-side review, pass `--reference-dir DIR` with reference PNGs named `plot-01.png` through `plot-14.png`, plus `colour-day.png` and `colour-dusk.png` when available. An optional `references.tsv` can record each image's source and edition. [IHO S-64 §4.9.2](https://iho.int/uploads/user/pubs/standards/s-64/S-64%20Ed%203.0.3_EN_Clean_Final.pdf#page=220) describes comparison to the S-52 Part I §16.2 plots. The publicly archived [2014 S-52 4.0.0 draft](https://web.archive.org/web/20240814204920id_/https://legacy.iho.int/iho_pubs/draft_pubs/PresLib_e4.0.0/Part_I/S-52_PresLib_e4.0.0_Part%20I_Clean_Draft.pdf#page=247) supports historical visual review. Match reference plots by cell and symbol style and account for revised source features and S-101 artwork. The report records the reference and renderer provenance and leaves the visual judgment to the reviewer.

## Preprocessing and rendering

1. Download the selected exchange set over HTTPS. A local source works with the same ingestion pipeline.
2. Project the S-57 geometry into local coordinates, triangulate polygons with GEOS, and batch line segments. For the full chart, put the overview and all detail cells in the same projection and clip overview features where a detail cell takes precedence.
3. Download the IHO’s signed [S-101 Edition 2.1.0 Portrayal Catalogue](https://registry.iho.int/productspec/view.do?idx=234). Check the archive’s pinned SHA-256 and rasterize all 725 official SVGs into one RGBA texture atlas with librsvg. The atlas preserves the symbol dimensions and placement origins. `--catalogue FILE` accepts a local copy of the same archive.
4. Map supported S-57 feature classes and attributes using the IHO [S-65 Annex B conversion guidance](https://iho.int/uploads/user/pubs/standards/s-65/S-65%20Annex%20B_Ed%202.1.0_FINAL.pdf). Run the corresponding S-101 Lua portrayal rules during preprocessing and resolve their symbol, line, fill, and text instructions. Chart 1 demonstration objects also resolve their explicit drawing instructions against the S-101 catalogue.
5. Compile complex lines, area patterns, labels, and symbols into geometry and symbol instances. Clip pattern tiles at polygon boundaries and holes. In Vulkan, pattern symbols, depth glyphs, and text share the symbol texture atlas.
6. Cache GPU-ready geometry, symbol instances, and source feature details. The scene key includes the selected cells and updates, the portrayal settings, the chart-processing code, and the atlas checksum. A warm launch loads the compiled buffers and the atlas from disk. The renderer uploads them once, draws in up to three batches, and presents frames on demand.

Sources, the atlas, and compiled scenes live under `$XDG_CACHE_HOME/chart-experiment2`, or `~/.cache/chart-experiment2` if the variable is unset. Use `--cache-dir DIR` to move them. After the first run, `--offline` reuses local assets, and `--prepare-only` works without a desktop session. The chart and portrayal assets are downloaded from their publishers at run time.

## Portrayal coverage

The S-57 adapter runs the catalogue's Lua portrayal rules on both Chart 1 and geographic ENCs. It renders the generated symbols, lines, fills, and labels, including light characteristics, railway and runway styles, dikes, tunnels, and radar reference lines. Chart 1 demonstration objects resolve their explicit instructions against the same catalogue. The viewer has partial coverage of the S-101 instruction set and uses the current S-101 artwork for supported features. Use approved systems for navigation.

The GitHub Actions workflow builds on Debian Trixie amd64 and arm64. It checks the downloads, offline cache reuse, vector PDF export, SPIR-V, and Vulkan presentation under Mesa Lavapipe. Run the same smoke test locally with `bash tests/smoke.sh build/chart-experiment2` after installing `poppler-utils`, `python3-gdal`, `xvfb`, `xauth` and `vulkan-validationlayers`. Pass a corrected Chart 1 ZIP as the second argument to test that archive too.

The **Render NOAA US1 ENCs** workflow discovers the active `US1*` cells from NOAA's [individual ENC catalog](https://www.charts.noaa.gov/ENCs/ENCsIndv.shtml). It downloads and renders each cell with Vulkan and publishes the PNGs and a manifest as a workflow artifact.
