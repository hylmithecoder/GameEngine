#version 450
// Camera-facing 3D billboard particles (dust, smoke, mist, ash).
// Shares SceneRenderer's set=1 Scene uniform buffer (viewProj + fog).

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec2 inUV;
layout(location = 2) in vec4 inColor;
layout(location = 3) in vec2 inParams; // x = softness, y = seed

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

layout(location = 0) out vec3 vPosWorld;
layout(location = 1) out vec2 vUV;
layout(location = 2) out vec4 vColor;
layout(location = 3) out vec2 vParams;

void main() {
    vPosWorld = inPos;
    vUV = inUV;
    vColor = inColor;
    vParams = inParams;
    gl_Position = scene.viewProj * vec4(inPos, 1.0);
}
