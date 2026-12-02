#version 440
// Animated menu/game backdrop: deep navy gradient, two parallax perspective grids, drifting glow orbs,
// danger pulse. `time` is frozen by the QML side when reduced motion is on.
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float time;
    float danger;
    float aspect;
};

float grid(vec2 p, float w) {
    vec2 g = abs(fract(p) - 0.5);
    return smoothstep(0.5 - w, 0.5, max(g.x, g.y));
}

void main() {
    vec2 uv = qt_TexCoord0;
    vec3 top = vec3(0.035, 0.055, 0.20);
    vec3 bottom = vec3(0.012, 0.016, 0.06);
    vec3 col = mix(top, bottom, uv.y);
    // perspective floor grid (lower half), scrolling slowly
    float horizon = 0.58;
    if (uv.y > horizon) {
        float d = (uv.y - horizon) / (1.0 - horizon);
        vec2 p = vec2((uv.x - 0.5) * aspect / (d + 0.08), 1.0 / (d + 0.08) + time * 0.25);
        float g = grid(p * 0.9, 0.03) * d;
        col += vec3(0.10, 0.55, 0.85) * g * 0.35;
    }
    // far parallax grid
    vec2 q = vec2(uv.x * aspect, uv.y) * 9.0 + vec2(time * 0.03, time * 0.05);
    col += vec3(0.25, 0.20, 0.65) * grid(q, 0.015) * 0.06;
    // drifting orbs
    for (int i = 0; i < 4; i++) {
        float fi = float(i);
        vec2 c = vec2(0.5 + 0.38 * sin(time * (0.05 + fi * 0.013) + fi * 1.7), 0.35 + 0.25 * cos(time * (0.04 + fi * 0.011) + fi * 2.3));
        vec2 dv = (uv - c) * vec2(aspect, 1.0);
        float o = exp(-dot(dv, dv) * 9.0);
        vec3 oc = i == 0 ? vec3(0.13, 0.85, 1.0) : (i == 1 ? vec3(1.0, 0.24, 0.94) : (i == 2 ? vec3(0.3, 0.4, 1.0) : vec3(1.0, 0.85, 0.3)));
        col += oc * o * 0.10;
    }
    // danger: pulsing red from the edges
    float edge = smoothstep(0.25, 0.75, length((uv - 0.5) * vec2(1.2, 1.0)));
    col = mix(col, vec3(0.55, 0.02, 0.10), danger * edge * (0.45 + 0.25 * sin(time * 6.0)));
    // vignette
    col *= 1.0 - 0.35 * smoothstep(0.4, 0.95, length(uv - 0.5));
    fragColor = vec4(col, 1.0) * qt_Opacity;
}
