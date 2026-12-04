#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace chart {

struct ChartVertex {
    float x;
    float y;
    std::uint32_t color;
};

constexpr std::uint32_t rgba(std::uint32_t red, std::uint32_t green, std::uint32_t blue,
                             std::uint32_t alpha = 255) {
    return red | (green << 8U) | (blue << 16U) | (alpha << 24U);
}

struct ChartBounds {
    float min_x{};
    float min_y{};
    float max_x{};
    float max_y{};
};

struct EncPoint {
    float x;
    float y;
    std::string acronym;
    std::vector<std::pair<std::string, std::string>> attributes;
};

struct Sounding {
    float x;
    float y;
    float depth;
    float max_scale{};     // SCAMIN denominator; zero when unbounded.
};

struct EncScene {
    ChartBounds bounds;
    std::vector<ChartVertex> triangles;
    std::vector<ChartVertex> lines;
    std::vector<EncPoint> points;
    std::vector<Sounding> soundings;
};

struct SymbolInstance {
    float x;
    float y;
    float width;
    float height;
    float anchor_x;
    float anchor_y;
    float u0;
    float v0;
    float u1;
    float v1;
    float rotation{};      // Clockwise from upright in screen coordinates, in radians.
    float max_scale{};     // SCAMIN denominator; zero when unbounded.
};

struct AtlasImage {
    std::vector<std::uint8_t> rgba;
    std::uint32_t width{};
    std::uint32_t height{};
};

struct RenderScene {
    ChartBounds bounds;
    std::vector<ChartVertex> triangles;
    std::vector<ChartVertex> lines;
    std::vector<SymbolInstance> symbols;
    AtlasImage atlas;
};

} // namespace chart
