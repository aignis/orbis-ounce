#version 450

layout(location = 0) in vec3 inPos;

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out float outPassTag;

layout(set = 0, binding = 0) uniform CameraUBO {
    mat4 viewProj;
} cam;

layout(push_constant) uniform DrawPush {
    mat4 localToWorld;
    vec4 params; // x = passTag (0 = depth prepass, 1 = basepass)
} pc;

void main() {
    // UE3 FMatrix is row-vector (world = vec4(pos, 1) * M_row_major).
    // Uploading the 16 raw floats into GLSL column-major mat4 places row i into col i,
    // so pc.localToWorld * vec4(inPos, 1.0) evaluates x*row0 + y*row1 + z*row2 + row3.
    vec4 worldPos = pc.localToWorld * vec4(inPos, 1.0);
    outWorldPos = worldPos.xyz;
    outPassTag = pc.params.x;
    gl_Position = cam.viewProj * worldPos;
}
