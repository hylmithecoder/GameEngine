// Scene fog, shared by every mesh fragment shader (FogSettings.hpp holds the
// settings, SceneRenderer::DrawMeshes fills the uniforms). Include it after
// the `Scene` uniform block. Recompile the including shaders after a change:
//   scene_mesh.frag, scene_mesh_opaque.frag, scene_outline.frag

// Average density of the height layer between two heights above its base:
// 1 below the base, exp(-k * y) above it. Integrated exactly, so the layer
// looks the same from inside, above and below without ray marching.
float FogHeightIntegral(float y, float k) {
    return y <= 0.0 ? y : (1.0 - exp(-k * y)) / k;
}
float FogHeightDensity(float y0, float y1, float k) {
    float dy = y1 - y0;
    if (abs(dy) < 0.01) return exp(-k * max(0.5 * (y0 + y1), 0.0));
    return (FogHeightIntegral(y1, k) - FogHeightIntegral(y0, k)) / dy;
}

// 0 = no fog .. 1 = only fog, for a world position.
float FogAmount(vec3 P) {
    int mode = int(scene.fogColor.w + 0.5); // 0 off, else FogMode + 1
    if (mode == 0) return 0.0;
    float depth = max(dot(scene.fogView, vec4(P, 1.0)), 0.0); // view space

    float clear; // how much of the surface is still visible
    if (mode == 1) {
        clear = 1.0 - clamp((depth - scene.fogParams.y) * scene.fogParams.z, 0.0, 1.0);
    } else {
        float d = scene.fogParams.x * depth;
        clear = exp(mode == 2 ? -d : -d * d);
    }

    if (scene.fogHeight.x > 0.0) {
        // Where this pixel's view ray starts; parallel rays when orthographic.
        float eyeY = scene.fogHeight.w > 0.5 ? P.y - scene.fogView.y * depth
                                             : scene.cameraPos.y;
        float mean = FogHeightDensity(eyeY - scene.fogHeight.y,
                                      P.y - scene.fogHeight.y, scene.fogHeight.z);
        clear *= exp(-scene.fogHeight.x * mean * depth);
    }

    // Thin fog never gets solid by itself: finish it just before the far
    // plane, where geometry would otherwise be cut off visibly.
    clear *= 1.0 - smoothstep(0.80 * scene.fogParams.w, 0.98 * scene.fogParams.w, depth);
    return 1.0 - clear;
}

vec3 ApplyFog(vec3 color, vec3 P) {
    float amount = FogAmount(P);
    return amount > 0.0 ? mix(color, scene.fogColor.rgb, amount) : color;
}
