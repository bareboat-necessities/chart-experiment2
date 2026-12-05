#include "chart1_instructions.hpp"

#include <cairo.h>
#include <glib.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace chart {
namespace {

std::string_view trim(std::string_view value) {
    constexpr std::string_view whitespace = " \t\r\n";
    const auto first = value.find_first_not_of(whitespace);
    if (first == std::string_view::npos) {
        return {};
    }
    return value.substr(first, value.find_last_not_of(whitespace) - first + 1);
}

std::vector<std::string_view> split_unquoted(std::string_view value, char separator) {
    std::vector<std::string_view> parts;
    bool quoted = false;
    std::size_t start = 0;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\'') {
            quoted = !quoted;
        } else if (value[i] == separator && !quoted) {
            parts.push_back(trim(value.substr(start, i - start)));
            start = i + 1;
        }
    }
    if (!quoted) {
        parts.push_back(trim(value.substr(start)));
    }
    return parts;
}

template <class Number>
std::optional<Number> number(std::string_view field) {
    if (field.empty()) {
        return std::nullopt;
    }
    Number value{};
    const auto* end = field.data() + field.size();
    const auto result = std::from_chars(field.data(), end, value);
    if (result.ec == std::errc{} && result.ptr == end && std::isfinite(value)) {
        return value;
    }
    return std::nullopt;
}

std::optional<std::string> text_literal(std::string_view field) {
    if (field.size() < 2 || field.front() != '\'' || field.back() != '\'') {
        return std::nullopt;
    }
    field.remove_prefix(1);
    field.remove_suffix(1);
    if (!g_utf8_validate(field.data(), static_cast<gssize>(field.size()), nullptr)) {
        return std::nullopt;
    }
    std::string text;
    text.reserve(field.size());
    for (std::size_t i = 0; i < field.size(); ++i) {
        const auto code = static_cast<unsigned char>(field[i]);
        if (code < 32 || code == 127) {
            return std::nullopt;
        }
        if (code == '\'') {
            ++i;
            if (i == field.size() || field[i] != '\'') {
                return std::nullopt;
            }
        }
        text.push_back(static_cast<char>(code));
    }
    return text;
}

std::optional<Chart1PointInstruction> parse_symbol(const std::vector<std::string_view>& fields) {
    if (fields.empty() || fields.size() > 2 || fields[0].empty()) {
        return std::nullopt;
    }
    if (!std::ranges::all_of(fields[0], [](char code) {
            return (code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9') || code == '_';
        })) {
        return std::nullopt;
    }
    Chart1PointInstruction result;
    result.symbol = fields[0];
    if (fields.size() == 2) {
        const auto angle = number<float>(fields[1]);
        if (!angle || *angle < 0 || *angle > 360) {
            return std::nullopt;
        }
        result.rotation_degrees = *angle;
    }
    return result;
}

std::optional<Chart1PointInstruction> parse_text(const std::vector<std::string_view>& fields) {
    if (fields.size() != 9 || (fields[7] != "CHBLK" && fields[7] != "CHMGD")) {
        return std::nullopt;
    }
    auto label = text_literal(fields[0]);
    const auto horizontal = number<unsigned>(fields[1]);
    const auto vertical = number<unsigned>(fields[2]);
    const auto font = text_literal(fields[4]);
    if (!label || label->empty() || !horizontal || *horizontal < 1 || *horizontal > 3 ||
        !vertical || *vertical < 1 || *vertical > 3 || !font || font->size() != 5) {
        return std::nullopt;
    }
    const auto pica = number<unsigned>(std::string_view(*font).substr(3));
    const auto offset_x = number<float>(fields[5]);
    const auto offset_y = number<float>(fields[6]);
    if (!pica || *pica == 0 || !offset_x || !offset_y) {
        return std::nullopt;
    }

    Chart1PointInstruction result;
    result.text = std::move(*label);
    result.horizontal_justification = *horizontal;
    result.vertical_justification = *vertical;
    result.text_body_mm = static_cast<float>(*pica) * 0.351F;
    result.offset_x_mm = *offset_x * result.text_body_mm;
    result.offset_y_mm = *offset_y * result.text_body_mm;
    result.magenta = fields[7] == "CHMGD";
    if (!std::isfinite(result.offset_x_mm) || !std::isfinite(result.offset_y_mm)) {
        return std::nullopt;
    }
    return result;
}

using Surface = std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)>;
using Context = std::unique_ptr<cairo_t, decltype(&cairo_destroy)>;

void check_cairo(cairo_status_t status) {
    if (status != CAIRO_STATUS_SUCCESS) {
        throw std::runtime_error(std::string("Rasterizing Chart 1 text: ") + cairo_status_to_string(status));
    }
}

} // namespace

std::vector<Chart1PointInstruction> parse_chart1_point_instructions(std::string_view instructions) {
    std::vector<Chart1PointInstruction> result;
    for (const auto command : split_unquoted(instructions, ';')) {
        if (command.size() < 4 || command[2] != '(' || command.back() != ')') {
            continue;
        }
        const auto kind = command.substr(0, 2);
        if (kind != "SY" && kind != "TX") {
            continue;
        }
        const auto fields = split_unquoted(command.substr(3, command.size() - 4), ',');
        auto instruction = kind == "SY" ? parse_symbol(fields) : parse_text(fields);
        if (instruction) {
            result.push_back(std::move(*instruction));
        }
    }
    return result;
}

std::vector<Chart1Glyph> make_chart1_glyphs(int raster_pixels_per_mm, std::uint32_t normal_color,
                                           std::uint32_t magenta_color) {
    if (raster_pixels_per_mm < 1 || raster_pixels_per_mm > 64) {
        throw std::invalid_argument("Invalid raster scale for Chart 1 text");
    }

    const Surface font_surface(cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1), cairo_surface_destroy);
    const Context font_context(cairo_create(font_surface.get()), cairo_destroy);
    check_cairo(cairo_status(font_context.get()));
    cairo_select_font_face(font_context.get(), chart1_font_family, CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    const auto body_pixels = static_cast<double>(chart1_reference_text_mm) * raster_pixels_per_mm;
    cairo_set_font_size(font_context.get(), body_pixels);
    cairo_font_extents_t font{};
    cairo_font_extents(font_context.get(), &font);
    const auto width = static_cast<int>(std::ceil(font.max_x_advance));
    const auto height = static_cast<int>(std::ceil(font.ascent + font.descent));
    if (width <= 0 || height <= 0) {
        throw std::runtime_error("Invalid Chart 1 glyph dimensions");
    }

    const Surface surface(cairo_image_surface_create(CAIRO_FORMAT_A8, width, height), cairo_surface_destroy);
    const Context context(cairo_create(surface.get()), cairo_destroy);
    check_cairo(cairo_status(context.get()));
    cairo_set_scaled_font(context.get(), cairo_get_scaled_font(font_context.get()));
    const auto stride = cairo_image_surface_get_stride(surface.get());

    std::vector<Chart1Glyph> glyphs;
    glyphs.reserve(chart1_glyph_count);
    const auto rasterize = [&](char32_t code) {
        cairo_set_operator(context.get(), CAIRO_OPERATOR_CLEAR);
        cairo_paint(context.get());
        cairo_set_operator(context.get(), CAIRO_OPERATOR_OVER);
        cairo_set_source_rgba(context.get(), 1, 1, 1, 1);
        cairo_move_to(context.get(), 0, font.ascent);
        char text[7]{};
        g_unichar_to_utf8(code, text);
        cairo_show_text(context.get(), text);
        check_cairo(cairo_status(context.get()));
        cairo_surface_flush(surface.get());

        const auto* alpha = cairo_image_surface_get_data(surface.get());
        Chart1Glyph glyph{code, width, height, false,
                          std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height * 4)};
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                auto* pixel = glyph.rgba.data() + (static_cast<std::size_t>(y) * width + x) * 4;
                pixel[0] = static_cast<std::uint8_t>(normal_color);
                pixel[1] = static_cast<std::uint8_t>(normal_color >> 8U);
                pixel[2] = static_cast<std::uint8_t>(normal_color >> 16U);
                pixel[3] = alpha[y * stride + x];
            }
        }

        auto magenta = glyph;
        magenta.magenta = true;
        for (std::size_t pixel = 0; pixel < magenta.rgba.size(); pixel += 4) {
            magenta.rgba[pixel] = static_cast<std::uint8_t>(magenta_color);
            magenta.rgba[pixel + 1] = static_cast<std::uint8_t>(magenta_color >> 8U);
            magenta.rgba[pixel + 2] = static_cast<std::uint8_t>(magenta_color >> 16U);
        }
        glyphs.push_back(std::move(glyph));
        glyphs.push_back(std::move(magenta));
    };
    for (auto code = U'!'; code <= U'~'; ++code) {
        rasterize(code);
    }
    for (char32_t code = 0xa1U; code <= 0xffU; ++code) {
        rasterize(code);
    }
    rasterize(U'∞');
    return glyphs;
}

} // namespace chart
