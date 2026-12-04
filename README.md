# Chart Experiment 2

A C++20 Vulkan viewer for S-57 Electronic Navigational Charts on Debian 13 Trixie. The default view is the IHO ECDIS Chart 1 overview. Open any of its 13 detail panels, download a NOAA ENC by cell ID, or load an S-57 exchange set from disk.

NOAA’s [U.S. Chart No. 1](https://nauticalcharts.noaa.gov/publications/us-chart-1.html) is a reference publication. The default vector test chart comes from Australia’s [ECDIS Chart 1 Edition 4.0.3 submission to the IHO ENC Working Group](https://iho.int/en/encwg5-2020-0), item ENCWG5-4.2C. For U.S. geographic coverage, select a cell from the [NOAA ENC catalog](https://www.charts.noaa.gov/ENCs/ENCsIndv.shtml).

## Build on Debian 13

Use the same dependencies on amd64 PCs and 64-bit Raspberry Pi 4 or 5 desktops. The viewer uses Vulkan 1.0 and SDL2 under X11 or Wayland. The open-source Vulkan driver on Raspberry Pi is [Mesa V3DV](https://docs.mesa3d.org/drivers/v3d.html). Run `vulkaninfo --summary` to check which driver the system exposes.

```sh
sudo apt install build-essential ca-certificates cmake fonts-dejavu-mono ninja-build pkg-config glslang-tools \
  libarchive-dev libcurl4-openssl-dev libgdal-dev libgeos-dev liblua5.4-dev \
  librsvg2-dev libsdl2-dev libssl-dev libvulkan-dev mesa-vulkan-drivers vulkan-tools

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/chart-experiment2
```

`cmake --install build --prefix "$HOME/.local"` installs the program and its SPIR-V shaders. Use a driver that supports your GPU if the machine uses a proprietary graphics stack.

## Open a chart

```sh
./build/chart-experiment2 --list-panels          # All 14 IHO Chart 1 cells
./build/chart-experiment2 --panel AA5C1QO2      # Buoy and beacon topmarks
./build/chart-experiment2 --cell US1GLBCF       # NOAA overview, usage band 1
./build/chart-experiment2 --cell US5NYCBG       # New York Lower Bay
./build/chart-experiment2 --enc path/to/CELL.000
./build/chart-experiment2 --enc path/to/CELL.zip
./build/chart-experiment2 --cell US5NYCBG --prepare-only
./build/chart-experiment2 --cell US5NYCBG --offline
```

Drag with the left mouse button or use the arrow keys to pan. Zoom with the wheel or `+` and `-`, reset with `Home`, and close with `Esc`.

Keep a local `.000` beside its numbered updates `.001`, `.002`, and so on. GDAL applies the updates during preprocessing. A ZIP passed with `--enc` or `--url` should contain one base cell. Use `--refresh` to look for a new edition or updates to a downloaded cell.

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

## Preprocessing and rendering

1. Download the selected exchange set over HTTPS. A local source works with the same ingestion pipeline.
2. Project the S-57 geometry into local coordinates, triangulate polygons with GEOS, and batch line segments. Depth areas, land, coastlines, depth contours, and chart features use DAY palette values.
3. Download the IHO’s signed [S-101 Edition 2.1.0 Portrayal Catalogue](https://registry.iho.int/productspec/view.do?idx=234). Check the archive’s pinned SHA-256 and rasterize all 725 official SVGs into one RGBA texture atlas with librsvg. The atlas preserves the symbol dimensions and placement origins. `--catalogue FILE` accepts a local copy of the same archive.
4. Map supported S-57 point objects and attributes using the IHO [S-65 Annex B conversion guidance](https://iho.int/uploads/user/pubs/standards/s-65/S-65%20Annex%20B_Ed%202.1.0_FINAL.pdf). Run the corresponding S-101 Lua portrayal rules during preprocessing and resolve their symbol placements, with catalogue glyphs for depth soundings. Chart 1 point records with explicit symbol instructions resolve against the S-101 atlas. Chart 1 text labels use pre-rendered glyphs in the same atlas.
5. Cache GPU-ready triangle vertices, line vertices, and symbol instances. The scene key includes the content of the base cell, every available update, and the portrayal version. A warm launch loads those buffers and the atlas from disk. The renderer uploads them once, draws in up to three batches, and presents frames on demand.

Sources, the atlas, and compiled scenes live under `$XDG_CACHE_HOME/chart-experiment2`, or `~/.cache/chart-experiment2` if the variable is unset. Use `--cache-dir DIR` to move them. After the first run, `--offline` reuses local assets, and `--prepare-only` works without a desktop session. The chart and portrayal assets are downloaded from their publishers at run time.

## Portrayal coverage

This viewer provides an experimental portrayal of S-57 geometry with S-101 point symbols. Full S-101 conversion and ECDIS conformance are outside the implemented scope. Area and line styling uses a subset of the day palette and simplified strokes. The preprocessing log reports unsupported point objects and missing symbol IDs. Use approved systems for navigation.

The GitHub Actions workflow builds on Debian Trixie amd64 and arm64. It checks the downloads, offline cache reuse, SPIR-V, and Vulkan presentation under Mesa Lavapipe. Run the same smoke test locally with `bash tests/smoke.sh build/chart-experiment2` after installing `xvfb`, `xauth` and `vulkan-validationlayers`.
