#include "cache.hpp"
#include "download.hpp"
#include "enc.hpp"
#include "portrayal.hpp"
#include "vulkan_viewer.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace fs = std::filesystem;

namespace chart {
namespace {

constexpr std::string_view overview_panel = "AA4C1XMS";

struct Options {
    enum class Source { chart1, noaa, local, url };
    Source source = Source::chart1;
    std::string input;
    std::string panel{overview_panel};
    fs::path cache;
    fs::path catalogue;
    bool refresh{};
    bool offline{};
    bool prepare_only{};
    bool list_panels{};
    bool help{};
    unsigned frames{};
};

constexpr std::string_view usage = R"(Usage: chart-experiment2 [source] [options]

Sources
  --chart1              IHO ECDIS Chart 1 overview (default)
  --cell NOAA_ID        NOAA S-57 ENC, for example US1GLBCF or US5BOSCD
  --enc FILE            Local S-57 .000 or ZIP containing one S-57 cell
  --url HTTPS_URL       Remote S-57 single-cell exchange-set ZIP

Options
  --panel ID            Open a detail cell of IHO ECDIS Chart 1
  --list-panels         List available ECDIS Chart 1 cell IDs and exit
  --catalogue FILE      Use a local copy of the pinned IHO portrayal ZIP
  --cache-dir DIR       Override $XDG_CACHE_HOME/chart-experiment2
  --offline             Use previously downloaded archives
  --refresh             Retrieve a fresh copy of the selected remote chart
  --prepare-only        Build or check the cache without opening a window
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
    bool panel_set = false;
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
            options.panel = value();
            panel_set = true;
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

    if ((panel_set || options.list_panels) && options.source != Options::Source::chart1) {
        throw std::invalid_argument("--panel and --list-panels apply only to ECDIS Chart 1");
    }
    if (options.refresh && options.offline) {
        throw std::invalid_argument("--offline and --refresh are mutually exclusive");
    }
    if (!options.help && options.cache.empty()) {
        options.cache = default_cache_directory();
    }
    return options;
}

fs::path select_cell(const Options& options) {
    const auto source_cache = options.cache / "sources";
    switch (options.source) {
    case Options::Source::noaa:
        return download_noaa_cell(options.input, source_cache, options.refresh, options.offline);
    case Options::Source::local:
        return prepare_enc_source(options.input, source_cache);
    case Options::Source::url:
        return download_enc_url(options.input, source_cache, options.refresh, options.offline);
    case Options::Source::chart1:
        break;
    }

    const auto files = download_enc_sources(chart1_url, source_cache, options.refresh, options.offline);
    if (options.list_panels) {
        for (const auto& file : files) {
            const auto id = file.stem().string();
            std::cout << id << (id == overview_panel ? " (overview)" : "") << '\n';
        }
        return {};
    }
    const auto panel = std::ranges::find_if(files, [&](const fs::path& file) { return file.stem() == options.panel; });
    if (panel == files.end()) {
        throw std::invalid_argument("unknown Chart 1 panel " + options.panel + " (see --list-panels)");
    }
    return *panel;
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
    const auto cell = select_cell(options);
    if (options.list_panels) {
        return 0;
    }
    auto atlas = load_portrayal_atlas(options.cache / "portrayal", options.catalogue, options.offline);
    std::cout << "Portrayal atlas cache " << (atlas.cache_hit ? "hit" : "miss") << " ("
              << atlas.symbols.size() << " entries, " << atlas.image.width << 'x' << atlas.image.height << ")\n";
    const std::string render_version = std::string(CHART_SCENE_VERSION) + ':' + atlas.digest;
    const auto key = scene_cache_key(cell, render_version);
    const auto cache_file = options.cache / "scenes" / (key + ".bin");
    auto cached = read_scene_cache(cache_file);
    RenderScene scene;
    const auto id = cell.stem().string();
    if (cached) {
        std::cout << "Scene cache hit " << id << '\n';
        scene = std::move(*cached);
    } else {
        std::cout << "Scene cache miss " << id << '\n';
        auto enc = read_enc(cell);
        const auto stats = portray(enc, atlas, scene.symbols);
        std::cout << "Mapped " << stats.mapped_points << " points and " << stats.sounding_labels << " soundings"
                  << " (" << stats.unsupported_points << " unsupported points, " << stats.rule_errors
                  << " rule errors, " << stats.missing_symbols << " missing symbols)\n";
        scene.bounds = enc.bounds;
        scene.triangles = std::move(enc.triangles);
        scene.lines = std::move(enc.lines);
        if (scene.triangles.empty() && scene.lines.empty() && scene.symbols.empty()) {
            throw std::runtime_error("the selected ENC contains no supported display features");
        }
        if (options.source == Options::Source::local && scene_cache_key(cell, render_version) != key) {
            throw std::runtime_error("the ENC changed during preprocessing; reopen it after the update finishes");
        }
        write_scene_cache(cache_file, scene);
    }
    scene.atlas = std::move(atlas.image);
    const auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started);
    std::cout << id << " ready in " << duration.count() << " ms (" << scene.triangles.size() / 3
              << " triangles, " << scene.lines.size() / 2 << " line segments, " << scene.symbols.size()
              << " symbol instances)\n" << std::flush;
    if (!options.prepare_only) {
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
