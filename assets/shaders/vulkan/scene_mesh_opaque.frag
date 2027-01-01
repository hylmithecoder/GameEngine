#version 450
#extension GL_GOOGLE_include_directive : require

// Opaque variant of scene_mesh.frag: identical lighting & NPR math, but with
// no `discard` instructions and explicit early_fragment_tests so mobile GPUs
// (Mali Early-ZS / Forward Pixel Kill) reject occluded fragments before
// running the lighting shader. Sprites & WorldText use scene_mesh.frag.

layout(early_fragment_tests) in;

layout(location = 0) in vec3 vNormalWorld;
layout(location = 1) in vec3 vPosWorld;
layout(location = 2) in vec4 vLightPosOrDir;  // xyz = position/direction, w = intensity
layout(location = 3) in vec4 vLightColorType; // xyz = color, w = type (special -1.0 = emissive/unlit)
layout(location = 4) in vec4 vLightDir;       // xyz = spotlight forward vector, w = unused
layout(location = 5) in vec4 vLightParams;    // x = range, y = spotAngleRad, z = gamma, w = spotCosOuter
layout(location = 6) in vec2 vUV;
layout(location = 7) in vec4 vMaterial;       // xyz = diffuse tint, w = 0 untextured / 1 textured / 2 textured unlit

layout(set = 0, binding = 0) uniform sampler2D albedoTex;

layout(set = 1, binding = 0) uniform Scene {
    mat4 viewProj;
    vec4 lightPosOrDir;
    vec4 lightColorType;
    vec4 lightDir;
    vec4 lightParams;
    vec4 cameraPos;      // xyz = eye, w = 1 when NPR lighting is on
    vec4 npr;            // x = bands, y = softness, z = specular size, w = specular strength
    vec4 nprShadow;      // rgb = shadow colour, w = rim width
    vec4 nprRim;         // rgb = rim colour, w = rim strength
    vec4 nprOutline;
    vec4 fogColor;       // rgb, w = 0 off / 1 linear / 2 exp / 3 exp squared
    vec4 fogParams;      // x = density, y = start, z = 1 / (end - start), w = far plane
    vec4 fogHeight;      // x = density (0 off), y = base, z = falloff, w = 1 orthographic
    vec4 fogView;        // dot(fogView, vec4(P, 1)) = view-space depth of P
    vec4 extraLightCount;
    vec4 extraPosRange[16]; // xyz position (directional: toward light), w range (0 = directional)
    vec4 extraColor[16];    // rgb colour, w intensity
    vec4 extraDirCone[16];  // xyz forward, w cos outer half-angle (-2 = no cone)
} scene;

#include "fog.glsl"

vec3 ExtraLights(vec3 N, vec3 P) {
    vec3 sum = vec3(0.0);
    int count = int(scene.extraLightCount.x + 0.5);
    for (int i = 0; i < 16; ++i) {
        if (i >= count) break;
        vec4 pr = scene.extraPosRange[i];
        vec3 L;
        float atten = 1.0;
        if (pr.w <= 0.0) {
            L = normalize(pr.xyz);
        } else {
            vec3 toLight = pr.xyz - P;
            float dist2 = dot(toLight, toLight);
            if (dist2 >= pr.w * pr.w) continue;
            float dist = sqrt(dist2);
            L = toLight / max(dist, 1e-4);
            atten = 1.0 - dist / pr.w;
            atten *= atten;
        }
        float ndotl = dot(N, L);
        if (ndotl <= 0.0) continue;
        vec4 dc = scene.extraDirCone[i];
        if (dc.w > -1.5) {
            float cosAngle = dot(-L, normalize(dc.xyz));
            float cosInner = mix(1.0, dc.w, 0.4);
            atten *= smoothstep(dc.w, cosInner, cosAngle);
        }
        sum += scene.extraColor[i].rgb * scene.extraColor[i].w * ndotl * atten;
    }
    return sum;
}

float ToonStep(float x, float bands, float softness) {
    float scaled = clamp(x, 0.0, 1.0) * bands;
    float band = floor(scaled);
    float edge = smoothstep(0.5 - softness, 0.5 + softness, scaled - band);
    return clamp((band + edge) / bands, 0.0, 1.0);
}

layout(location = 0) out vec4 outColor;

void main() {
    vec3 N = normalize(vNormalWorld);
    if (!gl_FrontFacing) N = -N;

    // Unlit textured surface (video screens): the frame as-is.
    if (vMaterial.w > 1.5) {
        outColor = vec4(ApplyFog(texture(albedoTex, vUV).rgb * vMaterial.xyz, vPosWorld), 1.0);
        return;
    }

    // Check for special unlit emissive mode (drawn light source sphere itself).
    // Editor markers only, so no fog: they stay findable.
    if (vLightColorType.w < -0.5) {
        outColor = vec4(vLightColorType.xyz, 1.0);
        return;
    }

    vec3 lightPosOrDir = vLightPosOrDir.xyz;
    float lightInt     = vLightPosOrDir.w;
    vec3 lightCol      = vLightColorType.xyz;
    int type           = int(vLightColorType.w + 0.5);
    vec3 spotDir       = normalize(vLightDir.xyz);
    float range        = vLightParams.x;
    float gamma        = vLightParams.z;
    float cosOuter     = vLightParams.w;

    vec3 L = vec3(0.0);
    float attenuation = 1.0;
    float spotEffect  = 1.0;

    if (type == 0) {
        L = normalize(lightPosOrDir);
    } else if (type == 1) {
        vec3 lightVec = lightPosOrDir - vPosWorld;
        float dist = length(lightVec);
        L = lightVec / max(dist, 1e-4);
        attenuation = clamp(1.0 - (dist / range), 0.0, 1.0);
    } else if (type == 2) {
        vec3 lightVec = lightPosOrDir - vPosWorld;
        float dist = length(lightVec);
        L = lightVec / max(dist, 1e-4);
        attenuation = clamp(1.0 - (dist / range), 0.0, 1.0);

        float cosAngle = dot(-L, spotDir);
        float cosInner = mix(1.0, cosOuter, 0.4);
        spotEffect = smoothstep(cosOuter, cosInner, cosAngle);
    }

    float key = max(dot(N, L), 0.0) * attenuation * spotEffect;
    vec3 V = normalize(scene.cameraPos.xyz - vPosWorld);

    vec3 baseColor = vMaterial.xyz;
    if (vMaterial.w >= 0.5)
        baseColor *= texture(albedoTex, vUV).rgb;

    if (scene.cameraPos.w > 0.5) {
        N = normalize(vNormalWorld);
        if (dot(N, V) < 0.0) N = -N;
        key = max(dot(N, L), 0.0) * attenuation * spotEffect;
        float lit = ToonStep(key, scene.npr.x, scene.npr.y);
        vec3 shade = mix(scene.nprShadow.rgb, lightCol * max(lightInt, 0.0), lit);
        vec3 extra = ExtraLights(N, vPosWorld);
        float extraLum = max(max(extra.r, extra.g), extra.b);
        if (extraLum > 0.0)
            shade += extra / extraLum * ToonStep(extraLum, scene.npr.x, scene.npr.y);
        vec3 col = baseColor * shade;

        vec3 H = normalize(L + V);
        float spec = smoothstep(1.0 - scene.npr.z - 0.005, 1.0 - scene.npr.z + 0.005,
                                max(dot(N, H), 0.0));
        col += lightCol * spec * scene.npr.w * step(0.001, scene.npr.z) * step(0.5, lit);

        float facing = 1.0 - max(dot(N, V), 0.0);
        float rimWidth = scene.nprShadow.w;
        float rim = smoothstep(1.0 - rimWidth, 1.0 - rimWidth + 0.04, facing);
        rim *= smoothstep(0.9, 0.6, abs(N.y));
        col += scene.nprRim.rgb * rim * scene.nprRim.w * step(0.001, rimWidth);

        outColor = vec4(ApplyFog(pow(max(col, 0.0), vec3(1.0 / gamma)), vPosWorld), 1.0);
        return;
    }

    vec3 fillDir  = normalize(vec3(-L.x, L.y * 0.5, -L.z));
    vec3 backDir  = normalize(vec3(L.x * 0.2, -L.y * 0.5, -L.z));

    vec3 fillColor = vec3(0.55, 0.65, 0.85);
    vec3 backColor = vec3(0.30, 0.30, 0.40);
    vec3 ambient   = vec3(0.16, 0.17, 0.20);
    vec3 rimColor  = vec3(0.85, 0.92, 1.00);

    float fill = max(dot(N, fillDir), 0.0);
    float back = max(dot(N, backDir), 0.0);

    vec3 sky    = vec3(0.40, 0.55, 0.75);
    vec3 ground = vec3(0.18, 0.16, 0.14);
    float upDot = clamp(N.y * 0.5 + 0.5, 0.0, 1.0);
    vec3 hemi   = mix(ground, sky, upDot) * 0.35;

    vec3 lit = ambient
             + lightCol * key * lightInt
             + fillColor * fill * 0.25 * attenuation * (type > 0 ? spotEffect : 1.0)
             + backColor * back * 0.15 * attenuation * (type > 0 ? spotEffect : 1.0)
             + hemi
             + ExtraLights(N, vPosWorld);

    float fresnel = pow(1.0 - max(dot(N, V), 0.0), 3.0);
    vec3 rim = rimColor * fresnel * 0.45;

    vec3 col = baseColor * lit + rim;
    col = pow(col, vec3(1.0 / gamma));

    // After gamma: the clear colour it has to meet is not corrected either.
    outColor = vec4(ApplyFog(col, vPosWorld), 1.0);
}
