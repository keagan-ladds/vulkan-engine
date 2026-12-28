#version 460
// Depth pre-pass of the terrain (PassKind::DepthPrepass with terrain.vert):
// depth, and the normal for LightVisibilityPass (light_visibility.frag).
layout(location = 1) in vec3 inNormal;
layout(location = 0) out vec4 outNormal;

void main() { outNormal = vec4(normalize(inNormal), 1.0); }
