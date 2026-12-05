#pragma once

#include "palette.hpp"
#include "portrayal_settings.hpp"
#include "scene.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace chart {

inline constexpr std::string_view portrayal_cache_version = "s101-2.1.0-atlas-v5";
inline constexpr std::string_view portrayal_catalogue_url =
    "https://registry.iho.int/cmm/downLoad.do?idx=1138";
inline constexpr std::string_view portrayal_catalogue_sha256 =
    "33cd0ac8bb883eb4484ab8c7e538f6701247e28ce02abd45326d50412bbbce6c";

struct AtlasSymbol {
    float width;
    float height;
    float anchor_x;
    float anchor_y;
    float u0;
    float v0;
    float u1;
    float v1;
    float advance{};
};

struct PortrayalAtlas {
    AtlasImage image;
    std::unordered_map<std::string, AtlasSymbol> symbols;
    std::filesystem::path catalogue;
    std::string digest;
    bool cache_hit{};
    ChartPalette palette{ChartPalette::day};
    PaletteColors colors;
};

struct MappingStats {
    std::size_t mapped_points{};
    std::size_t unsupported_points{};
    std::size_t rule_errors{};
    std::size_t missing_symbols{};
    std::size_t sounding_labels{};
};

PortrayalAtlas load_portrayal_atlas(const std::filesystem::path& cache_directory,
                                    const std::filesystem::path& local_catalogue = {},
                                    bool offline = false, ChartPalette palette = ChartPalette::day);

class S101GeometryPortrayal {
public:
    S101GeometryPortrayal(const std::filesystem::path& catalogue, const PortrayalSettings& settings);
    ~S101GeometryPortrayal();

    void set_safety_contour(double depth);
    std::vector<std::string> commands(const EncPoint& feature, int primitive);

private:
    struct Implementation;
    std::unique_ptr<Implementation> implementation_;
};

MappingStats portray(EncScene& scene, const PortrayalAtlas& atlas,
                     std::vector<SymbolInstance>& symbols, const PortrayalSettings& settings, bool chart1);

} // namespace chart
