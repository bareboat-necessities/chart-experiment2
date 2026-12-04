#pragma once

#include "scene.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace chart {

std::string scene_cache_key(const std::filesystem::path& cell, std::string_view portrayal_version);
std::optional<RenderScene> read_scene_cache(const std::filesystem::path& file);
void write_scene_cache(const std::filesystem::path& file, const RenderScene& scene);

} // namespace chart
