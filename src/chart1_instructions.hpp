#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace chart {

inline constexpr float chart1_reference_text_mm = 3.51F;
inline constexpr char chart1_font_family[] = "DejaVu Sans Mono";
inline constexpr std::size_t chart1_glyph_count = 2U * ('~' - '!' + 1U + (0xffU - 0xa1U + 1U) + 1U);

constexpr bool chart1_glyph_supported(char32_t code) {
    return (code >= U'!' && code <= U'~') || (code >= 0xa1U && code <= 0xffU) || code == U'∞';
}

struct Chart1PointInstruction {
    std::string symbol;
    std::string text;
    float rotation_degrees{};
    float offset_x_mm{};
    float offset_y_mm{};
    float text_body_mm{chart1_reference_text_mm};
    unsigned horizontal_justification{3}; // 1 centre, 2 right, 3 left.
    unsigned vertical_justification{1};   // 1 bottom, 2 centre, 3 top.
    bool magenta{};
};

std::vector<Chart1PointInstruction> parse_chart1_point_instructions(std::string_view instructions);

struct Chart1Glyph {
    char32_t code;
    int width;
    int height;
    bool magenta;
    std::vector<std::uint8_t> rgba;
};

// All glyphs have the same bitmap dimensions. Use width as the advance for spaces.
std::vector<Chart1Glyph> make_chart1_glyphs(int raster_pixels_per_mm, std::uint32_t normal_color,
                                           std::uint32_t magenta_color);

} // namespace chart
