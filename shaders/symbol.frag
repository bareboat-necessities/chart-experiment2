#version 450

layout(set = 0, binding = 0) uniform sampler2D atlas;
layout(location = 0) in vec2 texture_coords;
layout(location = 0) out vec4 output_color;

layout(push_constant) uniform View {
    vec2 center;
    vec2 world_to_clip;
    vec2 pixel_to_clip;
    float scale_denominator;
    float pixel_ratio;
    uint srgb_attachment;
} view;

vec3 srgb_to_linear(vec3 color) {
    return mix(pow((color + 0.055) / 1.055, vec3(2.4)), color / 12.92,
               lessThanEqual(color, vec3(0.04045)));
}

void main() {
    vec4 color = texture(atlas, texture_coords);
    if (view.srgb_attachment != 0 && color.a > 0.0) {
        color.rgb = srgb_to_linear(color.rgb / color.a) * color.a;
    }
    output_color = color;
}
