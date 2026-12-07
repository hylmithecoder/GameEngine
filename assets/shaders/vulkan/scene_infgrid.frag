#version 450

layout(location = 0) in vec3 vNear;
layout(location = 1) in vec3 vFar;

layout(push_constant) uniform PC {
  mat4 viewProj;
  vec4 params; // x = plane: 0 XY (front), 1 XZ (ground), 2 ZY (side)
               // y = 1: dark background, use light lines
} pc;

layout(location = 0) out vec4 outColor;

// Anti-aliased line coverage for a grid of the given world-space spacing,
// ~1px wide at any distance. `fw` = world units per pixel. Cells smaller
// than a few pixels fade out instead of turning into moire.
float gridLevel(vec2 coord, vec2 fw, float spacing) {
  vec2 g = abs(fract(coord / spacing - 0.5) - 0.5) * spacing / fw;
  float line = 1.0 - min(min(g.x, g.y), 1.0);
  float cellPx = spacing / max(fw.x, fw.y);
  return line * smoothstep(3.0, 12.0, cellPx);
}

const vec3 kAxisX = vec3(0.85, 0.25, 0.25);
const vec3 kAxisY = vec3(0.40, 0.75, 0.25);
const vec3 kAxisZ = vec3(0.30, 0.55, 0.95);

void main() {
  int plane = int(pc.params.x + 0.5);
  // Raycast the plane through the origin along this fragment's view ray.
  int n = plane == 0 ? 2 : (plane == 1 ? 1 : 0);
  float denom = vFar[n] - vNear[n];
  if (abs(denom) < 1e-6)
    discard;
  float t = -vNear[n] / denom;
  vec3 P = vNear + t * (vFar - vNear);

  // Project the hit back to clip space: gives the depth (so meshes occlude
  // the grid) and the linear eye distance (perspective w = -z_eye) for the
  // fade. Orthographic views have w = 1: no fade.
  vec4 clip = pc.viewProj * vec4(P, 1.0);
  if (clip.w <= 0.0)
    discard; // behind the camera
  gl_FragDepth = clamp(clip.z / clip.w, 0.0, 1.0);
  float eyeDepth = clip.w;

  vec2 coord = plane == 0 ? P.xy : (plane == 1 ? P.xz : P.zy);
  vec2 fw = max(fwidth(coord), vec2(1e-7));
  float tenth = gridLevel(coord, fw, 0.1);
  float minor = gridLevel(coord, fw, 1.0);
  float major = max(gridLevel(coord, fw, 10.0), gridLevel(coord, fw, 100.0));

  vec3 minorCol = mix(vec3(0.32, 0.32, 0.34), vec3(0.58, 0.60, 0.64), pc.params.y);
  vec3 majorCol = mix(vec3(0.55, 0.55, 0.58), vec3(0.72, 0.74, 0.78), pc.params.y);
  vec3 col = mix(minorCol, majorCol, major);
  float a = max(max(tenth * 0.18, minor * 0.5), major * 0.85);

  // Coloured world axes: the line where the first coordinate is 0 runs along
  // the second axis, and the other way round.
  vec3 firstAxis = plane == 2 ? kAxisZ : kAxisX;
  vec3 secondAxis = plane == 1 ? kAxisZ : kAxisY;
  float onSecond = 1.0 - min(abs(coord.x) / fw.x, 1.0);
  float onFirst = 1.0 - min(abs(coord.y) / fw.y, 1.0);
  if (onSecond > 0.0) {
    col = secondAxis;
    a = max(a, onSecond);
  }
  if (onFirst > 0.0) {
    col = firstAxis;
    a = max(a, onFirst);
  }

  // Dissolve toward the horizon so the grid covers only the near, useful
  // area and never shows a hard square edge.
  float fade = 1.0 - clamp((eyeDepth - 25.0) / 125.0, 0.0, 1.0);
  a *= fade;

  if (a <= 0.001)
    discard;
  outColor = vec4(col, a);
}
