#pragma once

#include "palette.hpp"

#include <filesystem>
#include <string>
#include <unordered_map>

namespace chart {

inline constexpr float portrayal_pixels_per_mm = 96.0F / 25.4F;
inline constexpr int portrayal_raster_pixels_per_mm = 8;

struct CatalogueSymbols {
    std::string stylesheet;
    std::unordered_map<std::string, std::string> svg;
};

inline std::string chart1_glyph_name(char code, bool magenta) {
    return (magenta ? "$M_" : "$G_") + std::to_string(static_cast<unsigned char>(code));
}

std::unordered_map<std::string, std::string> load_catalogue_rules(
    const std::filesystem::path& path);
std::unordered_map<std::string, std::string> load_catalogue_chart1_patterns(
    const std::filesystem::path& path);
CatalogueSymbols load_catalogue_symbols(const std::filesystem::path& path, ChartPalette palette);

} // namespace chart
