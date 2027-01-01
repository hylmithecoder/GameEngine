#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec3 vNormalWorld;
layout(location = 1) in vec3 vPosWorld;
layout(location = 2) in vec2 vUV;
layout(location = 3) flat in float vCutoff;

layout(set = 0, binding = 0) uniform sampler2D albedoTex;

layout(set = 1, binding = 0) uniform Scene {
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
    vec4 fogColor;       // rgb, w = 0 off / 1 linear / 2 exp / 3 exp squared
    vec4 fogParams;      // x = density, y = start, z = 1 / (end - start), w = far plane
    vec4 fogHeight;      // x = density (0 off), y = base, z = falloff, w = 1 orthographic
    vec4 fogView;        // dot(fogView, vec4(P, 1)) = view-space depth of P
} scene;

#include "fog.glsl"

layout(location = 0) out vec4 outColor;

void main() {
    // Cull by normal rather than winding: imported models mix CW and CCW
    // triangles, but their normals point outward.
    // Invisible parts of cut-out surfaces have no outline either.
    float alpha = texture(albedoTex, vUV).a;
    vec3 V = scene.cameraPos.xyz - vPosWorld;
    if (dot(vNormalWorld, V) > 0.0 || alpha < vCutoff) discard;
    outColor = vec4(ApplyFog(scene.nprOutline.rgb, vPosWorld), 1.0);
}
