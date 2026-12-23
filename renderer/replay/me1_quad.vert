#version 450

layout(location = 0) in vec4 in_position;
layout(location = 1) in vec4 in_attribute;
layout(location = 0) out vec4 out_attribute;

void main() {
    gl_Position = in_position;
    out_attribute = in_attribute;
}
