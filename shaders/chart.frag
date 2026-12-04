#version 450

layout(location = 0) in vec4 vertex_color;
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
    vec3 color = view.srgb_attachment != 0 ? srgb_to_linear(vertex_color.rgb) : vertex_color.rgb;
    output_color = vec4(color * vertex_color.a, vertex_color.a);
}
