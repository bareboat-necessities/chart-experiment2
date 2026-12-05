#pragma once

#include <filesystem>
#include <span>
#include <string_view>

namespace chart {

struct PortrayalAtlas;
struct RenderScene;
struct ChartFurnitureData;

void export_pdf(const std::filesystem::path& destination, const RenderScene& scene,
                const PortrayalAtlas& atlas, std::string_view title, double scale_denominator = 0,
                std::span<const ChartFurnitureData> furniture = {});
void export_pdf_furniture_reference(const std::filesystem::path& destination);

} // namespace chart
