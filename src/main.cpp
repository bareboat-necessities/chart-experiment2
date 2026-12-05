#include "cache.hpp"
#include "chart1_patterns.hpp"
#include "chart1_scene.hpp"
#include "download.hpp"
#include "enc.hpp"
#include "pdf_export.hpp"
#include "portrayal.hpp"
#include "vulkan_viewer.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace fs = std::filesystem;

namespace chart {
namespace {

constexpr std::string_view overview_panel = "AA4C1XMS";
constexpr std::array<std::string_view, 14> chart1_panels{
    overview_panel, "AA5C1AB1", "AA5C1AB2", "AA5C1CDE", "AA5C1FOO", "AA5C1HIO", "AA5C1JKL",
    "AA5C1MNS", "AA5C1MOO", "AA5C1NOO", "AA5C1PRS", "AA5C1QO1", "AA5C1QO2", "AA5C1WOO",
};

std::string_view canonical_panel(std::string_view id) {
    if (id == "AA5C1F00") return "AA5C1FOO";
    if (id == "AA5C1Q01") return "AA5C1QO1";
    if (id == "AA5C1Q02") return "AA5C1QO2";
    if (id == "AA5C1W00") return "AA5C1WOO";
    return id;
}

struct Options {
    enum class Source { chart1, noaa, local, url };
    Source source = Source::chart1;
    std::string input;
    std::string panel;
    fs::path cache;
    fs::path catalogue;
    fs::path chart1_archive;
    fs::path pdf;
    ChartPalette palette{ChartPalette::day};
    double pdf_scale{};
    bool refresh{};
    bool offline{};
    bool prepare_only{};
    bool list_panels{};
    bool help{};
    unsigned frames{};
};

constexpr std::string_view usage = R"(Usage: chart-experiment2 [source] [options]

Sources
  --chart1              Full IHO S-57 ECDIS Chart 1 (default)
  --cell NOAA_ID        NOAA S-57 ENC, for example US1GLBCF or US5BOSCD
  --enc FILE            Local S-57 .000 or ZIP containing one S-57 cell
  --url HTTPS_URL       Remote S-57 single-cell exchange-set ZIP

Options
  --panel ID            Open one cell of ECDIS Chart 1, including its overview
  --chart1-archive ZIP  Use a local, complete S-57 Chart 1 exchange set
  --list-panels         List available ECDIS Chart 1 cell IDs and exit
  --catalogue FILE      Use a local copy of the pinned IHO portrayal ZIP
  --cache-dir DIR       Override $XDG_CACHE_HOME/chart-experiment2
  --offline             Use previously downloaded archives
  --refresh             Retrieve a fresh copy of the selected remote chart
  --prepare-only        Build or check the cache without opening a window
  --pdf FILE            Export the selected chart as a vector PDF and exit
  --pdf-scale N         Export at 1:N scale, for example 14000 for a Chart 1 detail
  --palette NAME        S-101 day, dusk or night palette (default: day)
  --frames N            Close after N presented frames
  -h, --help            Show this help
)";

fs::path default_cache_directory() {
    if (const auto* xdg = std::getenv("XDG_CACHE_HOME"); xdg && fs::path(xdg).is_absolute()) {
        return fs::path(xdg) / "chart-experiment2";
    }
    if (const auto* home = std::getenv("HOME"); home && *home) {
        return fs::path(home) / ".cache" / "chart-experiment2";
    }
    throw std::runtime_error("set --cache-dir when HOME and XDG_CACHE_HOME are unavailable");
}

Options parse_options(int argc, char** argv) {
    Options options;
    bool source_set = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        const auto value = [&]() -> std::string_view {
            if (++i >= argc || std::string_view(argv[i]).empty() || std::string_view(argv[i]).starts_with("--")) {
                throw std::invalid_argument("missing value for " + std::string(arg));
            }
            return argv[i];
        };
        const auto select = [&](Options::Source source) {
            if (source_set) {
                throw std::invalid_argument("select one of --chart1, --cell, --enc and --url");
            }
            source_set = true;
            options.source = source;
        };

        if (arg == "--chart1") {
            select(Options::Source::chart1);
        } else if (arg == "--cell" || arg == "--enc" || arg == "--url") {
            select(arg == "--cell" ? Options::Source::noaa :
                   arg == "--enc" ? Options::Source::local : Options::Source::url);
            options.input = value();
        } else if (arg == "--panel") {
            options.panel = canonical_panel(value());
        } else if (arg == "--chart1-archive") {
            options.chart1_archive = value();
        } else if (arg == "--list-panels") {
            options.list_panels = true;
        } else if (arg == "--catalogue") {
            options.catalogue = value();
        } else if (arg == "--cache-dir") {
            options.cache = value();
        } else if (arg == "--offline") {
            options.offline = true;
        } else if (arg == "--refresh") {
            options.refresh = true;
        } else if (arg == "--prepare-only") {
            options.prepare_only = true;
        } else if (arg == "--pdf") {
            options.pdf = value();
        } else if (arg == "--pdf-scale") {
            const auto scale = value();
            const auto [end, error] = std::from_chars(scale.data(), scale.data() + scale.size(), options.pdf_scale);
            if (error != std::errc{} || end != scale.data() + scale.size() ||
                !std::isfinite(options.pdf_scale) || options.pdf_scale <= 0) {
                throw std::invalid_argument("--pdf-scale requires a positive scale denominator");
            }
        } else if (arg == "--palette") {
            const auto name = value();
            if (name == "day") {
                options.palette = ChartPalette::day;
            } else if (name == "dusk") {
                options.palette = ChartPalette::dusk;
            } else if (name == "night") {
                options.palette = ChartPalette::night;
            } else {
                throw std::invalid_argument("--palette requires day, dusk or night");
            }
        } else if (arg == "--frames") {
            const auto count = value();
            const auto [end, error] = std::from_chars(count.data(), count.data() + count.size(), options.frames);
            if (error != std::errc{} || end != count.data() + count.size() || options.frames == 0) {
                throw std::invalid_argument("--frames requires a positive integer");
            }
        } else if (arg == "--help" || arg == "-h") {
            options.help = true;
        } else {
            throw std::invalid_argument("unrecognized option " + std::string(arg));
        }
    }

    if ((!options.panel.empty() || options.list_panels || !options.chart1_archive.empty()) &&
        options.source != Options::Source::chart1) {
        throw std::invalid_argument("--panel, --list-panels and --chart1-archive apply only to ECDIS Chart 1");
    }
    if (options.refresh && options.offline) {
        throw std::invalid_argument("--offline and --refresh are mutually exclusive");
    }
    if (!options.pdf.empty() && (options.prepare_only || options.list_panels || options.frames != 0)) {
        throw std::invalid_argument("--pdf is mutually exclusive with --prepare-only, --list-panels and --frames");
    }
    if (options.pdf_scale != 0 && options.pdf.empty()) {
        throw std::invalid_argument("--pdf-scale requires --pdf");
    }
    if (!options.help && options.cache.empty()) {
        options.cache = default_cache_directory();
    }
    return options;
}

std::vector<fs::path> select_cells(const Options& options) {
    const auto source_cache = options.cache / "sources";
    switch (options.source) {
    case Options::Source::noaa:
        return {download_noaa_cell(options.input, source_cache, options.refresh, options.offline)};
    case Options::Source::local:
        return {prepare_enc_source(options.input, source_cache)};
    case Options::Source::url:
        return {download_enc_url(options.input, source_cache, options.refresh, options.offline)};
    case Options::Source::chart1:
        break;
    }

    const auto files = options.chart1_archive.empty()
        ? download_enc_sources(chart1_url, source_cache, options.refresh, options.offline)
        : prepare_enc_sources(options.chart1_archive, source_cache);
    std::vector<fs::path> ordered;
    ordered.reserve(chart1_panels.size());
    for (const auto id : chart1_panels) {
        const auto matches = [id](const fs::path& file) { return canonical_panel(file.stem().string()) == id; };
        const auto panel = std::ranges::find_if(files, matches);
        if (panel == files.end()) {
            throw std::runtime_error("Chart 1 exchange set is missing cell " + std::string(id));
        }
        if (std::find_if(std::next(panel), files.end(), matches) != files.end()) {
            throw std::runtime_error("Chart 1 exchange set contains duplicate cell " + std::string(id));
        }
        ordered.push_back(*panel);
    }
    if (options.list_panels) {
        for (const auto id : chart1_panels) {
            std::cout << id << (id == overview_panel ? " (overview)" : "") << '\n';
        }
        return {};
    }
    if (options.panel.empty()) {
        return ordered;
    }
    const auto panel = std::ranges::find(chart1_panels, options.panel);
    if (panel == chart1_panels.end()) {
        throw std::invalid_argument("unknown Chart 1 panel " + options.panel + " (see --list-panels)");
    }
    return {std::move(ordered[static_cast<std::size_t>(panel - chart1_panels.begin())])};
}

fs::path shader_directory() {
    const auto executable_dir = fs::read_symlink("/proc/self/exe").parent_path();
    const auto nearby = executable_dir / "shaders";
    const auto installed = executable_dir / CHART_INSTALLED_SHADERS;
    for (const auto& path : {nearby, installed}) {
        if (fs::is_regular_file(path / "chart.vert.spv")) {
            return path;
        }
    }
    throw std::runtime_error("could not locate the compiled Vulkan shaders");
}

int run(const Options& options) {
    if (options.help) {
        std::cout << usage;
        return 0;
    }
    const auto started = std::chrono::steady_clock::now();
    const auto cells = select_cells(options);
    if (options.list_panels) {
        return 0;
    }
    auto atlas = load_portrayal_atlas(options.cache / "portrayal", options.catalogue, options.offline, options.palette);
    std::cout << "Portrayal atlas cache " << (atlas.cache_hit ? "hit" : "miss") << " ("
              << atlas.symbols.size() << " entries, " << atlas.image.width << 'x' << atlas.image.height << ")\n";
    const std::string render_version = std::string(CHART_SCENE_VERSION) + ':' + atlas.digest;
    const auto key = scene_cache_key(cells, render_version);
    const auto cache_file = options.cache / "scenes" / (key + ".bin");
    auto cached = read_scene_cache(cache_file);
    RenderScene scene;
    const bool full_chart1 = cells.size() > 1;
    const auto id = full_chart1 ? "S-57 Chart 1" : cells.front().stem().string();
    const bool chart1 = full_chart1 || std::ranges::find(chart1_panels, canonical_panel(id)) != chart1_panels.end();
    if (cached) {
        std::cout << "Scene cache hit " << id << '\n';
        scene = std::move(*cached);
    } else {
        std::cout << "Scene cache miss " << id << '\n';
        std::optional<Chart1Patterns> patterns;
        if (chart1) {
            patterns = read_chart1_patterns(atlas.catalogue);
            patterns->palette = atlas.colors;
        }
        const auto* chart1_patterns = patterns ? &*patterns : nullptr;
        auto enc = full_chart1 ? read_chart1(cells, chart1_patterns) : read_enc(cells.front(), nullptr, chart1_patterns);
        if (!chart1 && options.palette != ChartPalette::day) {
            for (auto* vertices : {&enc.triangles, &enc.lines}) {
                for (auto& vertex : *vertices) {
                    vertex.color = atlas.colors.from_day(vertex.color);
                }
            }
        }
        const auto stats = portray(enc, atlas, scene.symbols, 10.0, chart1);
        std::cout << "Mapped " << stats.mapped_points << " points and " << stats.sounding_labels << " soundings"
                  << " (" << stats.unsupported_points << " unsupported points, " << stats.rule_errors
                  << " rule errors, " << stats.missing_symbols << " missing symbols)\n";
        scene.bounds = enc.bounds;
        scene.triangles = std::move(enc.triangles);
        scene.lines = std::move(enc.lines);
        if (scene.triangles.empty() && scene.lines.empty() && scene.symbols.empty()) {
            throw std::runtime_error("the selected ENC contains no supported display features");
        }
        if (options.source == Options::Source::local && scene_cache_key(cells, render_version) != key) {
            throw std::runtime_error("the ENC changed during preprocessing; reopen it after the update finishes");
        }
        write_scene_cache(cache_file, scene);
    }
    scene.background = atlas.colors.color("NODTA");
    const auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started);
    std::cout << id << " ready in " << duration.count() << " ms (" << cells.size()
              << (cells.size() == 1 ? " cell, " : " cells, ") << scene.triangles.size() / 3
              << " triangles, " << scene.lines.size() / 2 << " line segments, " << scene.symbols.size()
              << " symbol instances)\n" << std::flush;
    if (!options.pdf.empty()) {
        export_pdf(options.pdf, scene, atlas, id, options.pdf_scale);
        std::cout << "Wrote vector PDF " << options.pdf.string() << '\n';
    } else if (!options.prepare_only) {
        scene.atlas = std::move(atlas.image);
        ViewerOptions viewer;
        viewer.shader_directory = shader_directory();
        viewer.title = "Chart Experiment 2 | " + id + " | Display experiment";
        viewer.frames = options.frames;
        run_viewer(scene, viewer);
    }
    return 0;
}

} // namespace
} // namespace chart

int main(int argc, char** argv) {
    try {
        return chart::run(chart::parse_options(argc, argv));
    } catch (const std::exception& error) {
        std::cerr << "chart-experiment2: " << error.what() << '\n';
        return 1;
    }
}
