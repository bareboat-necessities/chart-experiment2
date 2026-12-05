#pragma once

#include "scene.hpp"

#include <filesystem>
#include <optional>

namespace chart {

struct Chart1Patterns;

struct EncOrigin {
    double longitude;
    double latitude;
};

// An optional input/output layout for reading multiple cells in one projection.
// Coverage geometries are in projected metres and encoded as WKB.
struct EncCellLayout {
    std::optional<EncOrigin> origin;
    ChartBounds geometry_bounds;
    double metres_per_mm{};
    std::vector<std::vector<std::uint8_t>> data_coverage;
    std::vector<std::vector<std::uint8_t>> no_data_coverage;
};

// Read a single S-57 base cell and its numbered updates in the same directory.
EncScene read_enc(const std::filesystem::path& base_cell, EncCellLayout* layout = nullptr,
                  const Chart1Patterns* patterns = nullptr);

} // namespace chart
