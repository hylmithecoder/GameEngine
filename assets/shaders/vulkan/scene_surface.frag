#version 450
#extension GL_GOOGLE_include_directive : require

// Surfaces with a normal map and an occlusion/roughness/metallic map: the
// generated props and environments (SceneRenderer picks this pipeline for them,
// every other mesh keeps scene_mesh_opaque.frag). The light, fog and NPR rules
// are those of scene_mesh.frag, so both kinds sit in one scene.

// True in the second pipeline made from this shader: surfaces with holes. Left
// false, no `discard` remains and the GPU can test depth before shading.
layout(constant_id = 0) const bool kCutout = false;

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

layout(push_constant) uniform PC {
    mat4 model;
    vec4 material;
    vec4 surface;
} pc;

layout(set = 2, binding = 0) uniform sampler2D normalTex;
layout(set = 3, binding = 0) uniform sampler2D ormTex; // r AO, g roughness, b metallic

// Vertex normal turned to the side that is being looked at. The face normal
// decides, not the vertex normal: at a silhouette the smooth one may already
// point away. gl_FrontFacing is no help, imported and mirrored meshes mix
// windings.
vec3 VisibleNormal(vec3 V) {
    vec3 N = normalize(vNormalWorld);
    vec3 face = cross(dFdx(vPosWorld), dFdy(vPosWorld));
    if (dot(face, V) < 0.0) face = -face;
    return dot(N, face) < 0.0 ? -N : N;
}

// Tangent frame from screen-space derivatives: the meshes carry no tangents.
// Normal maps follow glTF: red to +u, green to -v.
vec3 MappedNormal(vec3 N, vec3 V) {
    vec3 map = texture(normalTex, vUV).xyz * 2.0 - 1.0;
    map.xy *= pc.surface.x;
    vec3 dp1 = dFdx(vPosWorld), dp2 = dFdy(vPosWorld);
    vec2 duv1 = dFdx(vUV), duv2 = dFdy(vUV);
    vec3 r1 = cross(dp2, N), r2 = cross(N, dp1);
    float det = dot(dp1, r1);
    vec3 T = r1 * duv1.x + r2 * duv2.x;
    vec3 B = r1 * duv1.y + r2 * duv2.y;
    float len2 = max(dot(T, T), dot(B, B));
    if (len2 < 1e-20) return N;
    float scale = (det < 0.0 ? -1.0 : 1.0) * inversesqrt(len2);
    vec3 n = normalize(T * (scale * map.x) - B * (scale * map.y) + N * max(map.z, 0.05));
    // A bump must not turn the surface away from the eye.
    float facing = dot(n, V);
    return facing < 0.02 ? normalize(n + V * (0.02 - facing)) : n;
}

// GGX highlight of one light, already times N.L. Scaled by pi like the
// engine's diffuse term, which leaves out the 1/pi.
vec3 Highlight(vec3 N, vec3 V, vec3 L, float rough, vec3 f0) {
    float nl = dot(N, L);
    if (nl <= 0.0) return vec3(0.0);
    vec3 H = normalize(L + V);
    float nv = max(dot(N, V), 1e-3), nh = max(dot(N, H), 0.0), vh = max(dot(V, H), 0.0);
    float a = rough * rough, a2 = a * a;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float D = a2 / (d * d);
    float k = a * 0.5;
    float G = 0.25 / ((nv * (1.0 - k) + k) * (nl * (1.0 - k) + k));
    vec3 F = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    return F * min(D * G * nl, 6.0);
}

vec3 ExtraHighlights(vec3 N, vec3 V, vec3 P, float rough, vec3 f0) {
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
        vec4 dc = scene.extraDirCone[i];
        if (dc.w > -1.5)
            atten *= smoothstep(dc.w, mix(1.0, dc.w, 0.4), dot(-L, normalize(dc.xyz)));
        if (atten <= 0.0) continue;
        sum += scene.extraColor[i].rgb * (scene.extraColor[i].w * atten)
             * Highlight(N, V, L, rough, f0);
    }
    return sum;
}

// There is no reflection probe: a soft room (bright above, a window to each
// side, darker floor) stands in for it, so that glaze and metal read as such.
vec3 Surroundings(vec3 R, float rough) {
    float up = smoothstep(-0.35 - 0.5 * rough, 0.5 + 0.5 * rough, R.y);
    float window = smoothstep(0.55, 0.95, abs(R.x)) * (1.0 - rough) * step(-0.2, R.y);
    return mix(vec3(0.24, 0.22, 0.20), vec3(0.62, 0.68, 0.76), up) + 0.30 * window;
}

// Same ambient, key, fill and back light as the plain path, so a generated
// prop sits in the scene like everything around it.
vec3 ShadeSurface(vec3 baseColor, vec3 V, vec3 L, float falloff, vec3 lightCol, float lightInt) {
    vec3 N = MappedNormal(VisibleNormal(V), V);
    vec3 orm = texture(ormTex, vUV).rgb;
    float ao = mix(1.0, orm.r, pc.surface.w);
    float rough = clamp(orm.g * pc.surface.y, 0.06, 1.0);
    float metal = clamp(orm.b * pc.surface.z, 0.0, 1.0);
    vec3 f0 = mix(vec3(0.04), baseColor, metal);

    vec3 fillDir = normalize(vec3(-L.x, L.y * 0.5, -L.z));
    vec3 backDir = normalize(vec3(L.x * 0.2, -L.y * 0.5, -L.z));
    float key = max(dot(N, L), 0.0) * falloff;
    vec3 hemi = mix(vec3(0.18, 0.16, 0.14), vec3(0.40, 0.55, 0.75),
                    clamp(N.y * 0.5 + 0.5, 0.0, 1.0)) * 0.35;
    vec3 soft = vec3(0.16, 0.17, 0.20) + hemi
              + vec3(0.55, 0.65, 0.85) * (max(dot(N, fillDir), 0.0) * 0.25 * falloff)
              + vec3(0.30, 0.30, 0.40) * (max(dot(N, backDir), 0.0) * 0.15 * falloff);
    vec3 direct = lightCol * (key * lightInt) + ExtraLights(N, vPosWorld);
    vec3 col = baseColor * (1.0 - metal) * (soft * ao + direct * mix(1.0, ao, 0.35));

    col += lightCol * (lightInt * falloff) * Highlight(N, V, L, rough, f0)
         + ExtraHighlights(N, V, vPosWorld, rough, f0);

    // Split-sum fit for the reflected surroundings (Karis, "Physically Based
    // Shading on Mobile").
    float nv = max(dot(N, V), 0.0);
    vec4 r = rough * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    float a004 = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    // Brighter near a light, never fully dark: as the constant ambient above.
    vec3 around = soft + 0.45 * (lightCol * (lightInt * falloff));
    float level = 0.45 + 0.75 * dot(around, vec3(0.2126, 0.7152, 0.0722));
    col += (f0 * ab.x + ab.y) * Surroundings(reflect(-V, N), rough) * level * ao;
    return col;
}

layout(location = 0) out vec4 outColor;

void main() {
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

    vec3 V = normalize(scene.cameraPos.xyz - vPosWorld);

    vec4 texel = texture(albedoTex, vUV);
    if (kCutout && texel.a < (vMaterial.w - 1.0) * 2.5) discard;
    vec3 baseColor = vMaterial.xyz * texel.rgb;

    if (scene.cameraPos.w > 0.5) {
        // Toon shading wants flat areas: the plain normal, no maps.
        vec3 N = VisibleNormal(V);
        float key = max(dot(N, L), 0.0) * attenuation * spotEffect;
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

    vec3 lit = ShadeSurface(baseColor, V, L, attenuation * spotEffect, lightCol, lightInt);
    outColor = vec4(ApplyFog(pow(max(lit, 0.0), vec3(1.0 / gamma)), vPosWorld), 1.0);
}
