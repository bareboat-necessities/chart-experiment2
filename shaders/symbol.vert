#version 450

layout(location = 0) in vec2 position;
layout(location = 1) in vec2 size_px;
layout(location = 2) in vec2 anchor_px;
layout(location = 3) in vec4 uv_rectangle;
layout(location = 4) in vec2 rotation_and_max_scale;
layout(location = 5) in float world_units_per_pixel;
layout(location = 6) in uvec4 clip_triangle_ab;
layout(location = 7) in uvec2 clip_triangle_c;
layout(location = 0) out vec2 texture_coords;

layout(push_constant) uniform View {
    vec2 center;
    vec2 world_to_clip;
    vec2 pixel_to_clip;
    float scale_denominator;
    float pixel_ratio;
    uint srgb_attachment;
} view;

void main() {
    const vec2 corners[4] = vec2[4](vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(1.0, 1.0));
    vec2 corner = corners[gl_VertexIndex];
    if (any(notEqual(clip_triangle_ab, uvec4(0))) || any(notEqual(clip_triangle_c, uvec2(0)))) {
        // A clipped tile contributes one triangle to the shared triangle-strip draw.
        uvec2 vertices[3] = uvec2[3](clip_triangle_ab.xy, clip_triangle_ab.zw, clip_triangle_c);
        corner = vec2(vertices[min(gl_VertexIndex, 2)]) / 65535.0;
    }
    texture_coords = mix(uv_rectangle.xy, uv_rectangle.zw, corner);
    float max_scale = rotation_and_max_scale.y;
    if (max_scale > 0.0 && view.scale_denominator > max_scale) {
        gl_Position = vec4(2.0, 2.0, 0.0, 1.0);
        return;
    }

    vec2 offset = corner * size_px - anchor_px;
    float rotation = rotation_and_max_scale.x;
    if (rotation != 0.0) {
        float cosine = cos(rotation);
        float sine = sin(rotation);
        offset = mat2(cosine, sine, -sine, cosine) * offset;
    }
    vec2 chart_position = (position - view.center) * view.world_to_clip;
    vec2 offset_to_clip = view.pixel_ratio * view.pixel_to_clip;
    if (world_units_per_pixel != 0.0) {
        vec2 world_scale = abs(world_units_per_pixel) * vec2(view.world_to_clip.x, -view.world_to_clip.y);
        offset_to_clip = world_units_per_pixel < 0.0 ? min(world_scale, offset_to_clip) : world_scale;
    }
    gl_Position = vec4(chart_position + offset * offset_to_clip, 0.0, 1.0);
}
