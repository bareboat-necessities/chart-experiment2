#pragma once

#include "scene.hpp"

#include <filesystem>
#include <string>

namespace chart {

struct ViewerOptions {
    std::filesystem::path shader_directory;
    std::string title{"Chart Experiment 2"};
    unsigned width{1280};
    unsigned height{800};
    unsigned frames{};
};

void run_viewer(const RenderScene& scene, const ViewerOptions& options);

} // namespace chart
