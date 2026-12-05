#pragma once

#include <optional>

namespace chart {

struct PortrayalSettings {
    double safety_depth{30.0};
    double safety_contour{30.0};
    double shallow_contour{5.0};
    double deep_contour{30.0};
    bool two_shades{true};
    bool shallow_pattern{};
    bool show_contour_labels{};
    bool simplified_symbols{true};
    bool plain_boundaries{true};
    bool chart_one{};
    std::optional<bool> data_quality;
};

} // namespace chart
