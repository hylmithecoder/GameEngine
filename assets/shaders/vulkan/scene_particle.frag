#version 450
// Procedural soft particle puff / mote shader with scene fog integration.

layout(set = 0, binding = 0) uniform Scene {
    mat4 viewProj;
    vec4 lightPosOrDir;
    vec4 lightColorType;
    vec4 lightDir;
    vec4 lightParams;
    vec4 cameraPos;
    vec4 npr;
    vec4 nprShadow;
    vec4 nprRim;
    vec4 nprOutline;
    vec4 fogColor;
    vec4 fogParams;
    vec4 fogHeight;
    vec4 fogView;
} scene;

#include "fog.glsl"

layout(push_constant) uniform PC {
    float additive;
} pc;

layout(location = 0) in vec3 vPosWorld;
layout(location = 1) in vec2 vUV;
layout(location = 2) in vec4 vColor;
layout(location = 3) in vec2 vParams; // x = softness, y = seed

layout(location = 0) out vec4 outColor;

void main() {
    float r = length(vUV);
    if (r >= 1.0)
        discard;

    float softness = clamp(vParams.x, 0.05, 1.0);
    float inner = mix(0.65, 0.0, softness);
    float mask = 1.0 - smoothstep(inner, 1.0, r);

    // Organic wispy cloud variation for soft puffs (smoke / thin mist).
    if (softness > 0.55) {
        float wispWeight = smoothstep(0.55, 0.95, softness);
        float s = vParams.y;
        float w1 = sin(vUV.x * 3.7 + s * 1.3) * cos(vUV.y * 3.3 - s * 0.9);
        float w2 = sin((vUV.x + vUV.y) * 5.1 - s * 2.1);
        float cloud = 0.78 + 0.22 * (0.65 * w1 + 0.35 * w2);
        mask = pow(mask, mix(1.2, 1.75, wispWeight)) * mix(1.0, cloud, wispWeight);
    }

    float alpha = clamp(vColor.a * mask, 0.0, 1.0);
    if (alpha <= 0.002)
        discard;

    vec3 rgb = vColor.rgb;
    float fogAmt = FogAmount(vPosWorld);
    if (pc.additive > 0.5) {
        // Additive dust motes fade out into thick fog instead of glowing through it.
        alpha *= (1.0 - fogAmt);
    } else if (fogAmt > 0.0) {
        rgb = mix(rgb, scene.fogColor.rgb, fogAmt);
    }
    outColor = vec4(rgb, alpha);
}
