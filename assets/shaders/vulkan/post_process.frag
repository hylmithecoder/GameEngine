#version 450
// Fullscreen post-processing pass: chromatic aberration, VHS tape distortion,
// color grading & desaturation, scanlines, film grain, and vignette.
// Reuses bloom.vert (fullscreen triangle, vUv in [0,1]).
layout(set = 0, binding = 0) uniform sampler2D src;

layout(push_constant) uniform PC {
  vec4 texelTime; // xy = 1 / target size, z = time (seconds), w = aspect
  vec4 grade;     // x = saturation, y = contrast, z = brightness, w = temperature
  vec4 tintCa;    // rgb = tint, w = chromaticAberration
  vec4 vignette;  // rgb = vignetteColor, w = vignette strength
  vec4 fx;        // x = vignetteSmoothness, y = grain, z = grainSize, w = vhs
  vec4 extra;     // x = scanlines, yzw = unused
} pc;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

// Fast, artifact-free 2D->1D hash for grain and VHS static.
float Hash12(vec2 p) {
  vec3 p3 = fract(vec3(p.xyx) * 0.1031);
  p3 += dot(p3, p3.yzx + 33.33);
  return fract((p3.x + p3.y) * p3.z);
}

void main() {
  float t = pc.texelTime.z;
  float vhs = pc.fx.w;
  float ca = pc.tintCa.w;

  // Offscreen targets are stored bottom-up (ImGui flips V when presenting),
  // so suv.y = 0 is the top of the screen and 1 is the bottom.
  vec2 suv = vec2(vUv.x, 1.0 - vUv.y);
  vec2 uv = vUv;

  // 1. VHS horizontal tape wobble, per-line jitter, and rolling tracking bar.
  float band = 0.0;
  if (vhs > 1e-4) {
    float bandPos = fract(t * 0.13);
    float distToBand = abs(suv.y - bandPos);
    distToBand = min(distToBand, 1.0 - distToBand);
    band = smoothstep(0.075, 0.0, distToBand) * vhs;

    float lineIdx = floor(suv.y * 240.0);
    float frameStep = floor(t * 24.0);
    float lineRand = Hash12(vec2(lineIdx, frameStep));
    float jitter = (lineRand - 0.5) * (0.0025 * vhs + 0.022 * band);
    float wave = sin(suv.y * 24.0 + t * 5.0) * 0.0016 * vhs;
    float tear = smoothstep(0.975, 1.0, Hash12(vec2(lineIdx * 0.5, frameStep * 1.3))) *
                 (Hash12(vec2(lineIdx, frameStep + 7.0)) - 0.5) * 0.035 * vhs;
    uv.x = clamp(uv.x + jitter + wave + tear, 0.0, 1.0);
  }

  // 2. Chromatic aberration (radial RGB split) + VHS horizontal chroma bleed.
  vec2 fromCenter = uv - vec2(0.5);
  vec2 split = fromCenter * (ca * 0.022) + vec2(vhs * 0.0045 + band * 0.012, 0.0);
  vec4 base = texture(src, uv);
  vec3 c = base.rgb;
  if (dot(split, split) > 1e-10) {
    c.r = texture(src, clamp(uv + split, 0.0, 1.0)).r;
    c.b = texture(src, clamp(uv - split, 0.0, 1.0)).b;
  }

  // 3. Color grading & desaturation.
  float saturation = pc.grade.x;
  float contrast = pc.grade.y;
  float brightness = pc.grade.z;
  float temperature = pc.grade.w;

  c += vec3(brightness);
  c = (c - 0.5) * contrast + 0.5;
  c *= vec3(1.0 + temperature * 0.18,
            1.0 + temperature * 0.04,
            1.0 - temperature * 0.22);
  c *= pc.tintCa.rgb;
  float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
  c = mix(vec3(luma), c, saturation);
  c = max(c, vec3(0.0));

  // 4. CRT scanlines and VHS tape snow / black-level fade.
  float effectiveScan = max(pc.extra.x, vhs * 0.45);
  if (effectiveScan > 1e-4) {
    float lineCount = clamp(0.5 / max(pc.texelTime.y, 1e-5), 120.0, 360.0);
    float scan = 0.5 + 0.5 * sin(suv.y * 6.2831853 * lineCount);
    c *= mix(1.0, 0.65 + 0.35 * scan, effectiveScan);
  }
  if (vhs > 1e-4) {
    vec2 snowCell = floor(gl_FragCoord.xy * 0.5);
    float snow = Hash12(snowCell + vec2(fract(t * 37.0) * 97.0,
                                        fract(t * 53.0) * 131.0));
    float lineRand = Hash12(vec2(floor(suv.y * 240.0), floor(t * 24.0)));
    float streak = band * (0.22 + 0.50 * snow) +
                   step(0.992 - 0.015 * vhs, lineRand) * snow * vhs * 0.45;
    c = mix(c, vec3(snow), clamp(streak, 0.0, 0.72));
    // Slight lifted blacks typical of magnetic tape.
    c = mix(c, c * 0.94 + vec3(0.025), vhs * 0.45);
  }

  // 5. Animated film grain.
  float grain = pc.fx.y;
  if (grain > 1e-4) {
    float grainSize = max(pc.fx.z, 0.5);
    vec2 cell = floor(gl_FragCoord.xy / grainSize);
    vec2 seed = vec2(fract(t * 17.31) * 193.0, fract(t * 29.73) * 257.0);
    float n = Hash12(cell + seed) - 0.5;
    float weight = 1.0 - 0.4 * clamp(dot(c, vec3(0.3333)), 0.0, 1.0);
    c += vec3(n * grain * 0.28 * weight);
  }

  // 6. Vignette.
  float vig = pc.vignette.w;
  if (vig > 1e-4) {
    vec2 p = (suv - vec2(0.5)) * 2.0;
    float dist = length(p);
    float inner = mix(1.05, 0.20, vig);
    float outer = inner + max(pc.fx.x, 0.05) * 1.15;
    float mask = smoothstep(inner, outer, dist) * vig;
    c = mix(c, pc.vignette.rgb, clamp(mask, 0.0, 1.0));
  }

  outColor = vec4(clamp(c, 0.0, 1.0), base.a);
}
