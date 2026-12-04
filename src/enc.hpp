#pragma once

#include "scene.hpp"

#include <filesystem>

namespace chart {

// Read a single S-57 base cell and its numbered updates in the same directory.
EncScene read_enc(const std::filesystem::path& base_cell);

} // namespace chart
