#pragma once

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace chart {

struct Chart1Dash {
    double start;
    double length;
};

struct Chart1Stroke {
    std::string color;
    double width{};
    double offset{};
    double interval{};
    std::vector<Chart1Dash> dashes;
    std::string glyph;
    double glyph_position{};
};

struct Chart1Fill {
    std::string glyph;
    double repeat_x;
    double repeat_y;
    double stagger_x;
};

struct Chart1Patterns {
    std::unordered_map<std::string, std::vector<Chart1Stroke>> lines;
    std::unordered_map<std::string, Chart1Fill> fills;
};

Chart1Patterns read_chart1_patterns(const std::filesystem::path& catalogue);

} // namespace chart
