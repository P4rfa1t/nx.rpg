#version 460

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(binding = 0) uniform sampler2D source_texture;

void main() {
    color = texture(source_texture, uv);
}
