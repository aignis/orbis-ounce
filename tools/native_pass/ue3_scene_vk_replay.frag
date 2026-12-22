#version 450

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in float inPassTag;

layout(location = 0) out vec4 outColor;

void main() {
    vec3 dpdx = dFdx(inWorldPos);
    vec3 dpdy = dFdy(inWorldPos);
    vec3 n = cross(dpdx, dpdy);
    float len = length(n);
    n = (len > 1e-6) ? (n / len) : vec3(0.0, 0.0, 1.0);

    vec3 keyDir = normalize(vec3(0.45, 0.65, 0.60));
    float ndl = abs(dot(n, keyDir));
    float hemi = 0.5 + 0.5 * n.z;
    vec3 baseCol = mix(vec3(0.55, 0.65, 0.78), vec3(0.75, 0.72, 0.68), inPassTag);
    vec3 shaded = baseCol * (0.22 + 0.63 * ndl + 0.15 * hemi);
    shaded = mix(shaded, 0.5 + 0.5 * n, 0.18);
    outColor = vec4(clamp(shaded, 0.0, 1.0), 1.0);
}
