#pragma once

#include <filesystem>
#include <string_view>

namespace chart {

struct PortrayalAtlas;
struct RenderScene;

void export_pdf(const std::filesystem::path& destination, const RenderScene& scene,
                const PortrayalAtlas& atlas, std::string_view title, double scale_denominator = 0);

} // namespace chart
