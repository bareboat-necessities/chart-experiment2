#version 450

layout(location = 0) in vec2 position;
layout(location = 1) in vec4 color;
layout(location = 0) out vec4 vertex_color;

layout(push_constant) uniform View {
    vec2 center;
    vec2 world_to_clip;
    vec2 pixel_to_clip;
    float scale_denominator;
    float pixel_ratio;
    uint srgb_attachment;
} view;

void main() {
    gl_Position = vec4((position - view.center) * view.world_to_clip, 0.0, 1.0);
    vertex_color = color;
}
