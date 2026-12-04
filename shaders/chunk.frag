#version 450

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec3 fragPosWorld;
layout(location = 2) in vec3 fragNormalWorld;
layout(location = 3) in vec2 fragUv;
layout(location = 4) flat in float fragLayer;

layout(location = 0) out vec4 outColor;

struct PointLight {
  vec4 position; // ignore w
  vec4 color;    // w is intensity
};

layout(set = 0, binding = 0) uniform GlobalUbo {
  mat4 projection;
  mat4 view;
  mat4 invView;
  vec4 sunPosition;
  vec4 sunColor;
  vec4 ambientLightColor;
  PointLight pointLights[10];
  int numLights;
  float time;
  vec4 fogColor;
  vec4 fogParams;
}
ubo;

layout(set = 1, binding = 0) uniform sampler2DArray blockTextures;

void main() {
  vec4 base = texture(blockTextures, vec3(fragUv, fragLayer)) * fragColor;

  vec3 surfaceNormal = normalize(fragNormalWorld);
  vec3 light = ubo.ambientLightColor.xyz * ubo.ambientLightColor.w;

  for (int i = 0; i < ubo.numLights; i++) {
    PointLight pointLight = ubo.pointLights[i];
    vec3 directionToLight = pointLight.position.xyz - fragPosWorld;
    float attenuation = 1.0 / dot(directionToLight, directionToLight); // distance squared
    float cosAngIncidence = max(dot(surfaceNormal, normalize(directionToLight)), 0);
    light += pointLight.color.xyz * pointLight.color.w * attenuation * cosAngIncidence;
  }

  // Sun (directional)
  float cosSun = max(dot(surfaceNormal, normalize(ubo.sunPosition.xyz)), 0);
  light += ubo.sunColor.xyz * ubo.sunColor.w * cosSun;

  vec3 color = light * base.rgb;

  // Linear distance fog towards the sky colour (dense and blue when underwater).
  float distance = length(fragPosWorld - ubo.invView[3].xyz);
  float fog = clamp((distance - ubo.fogParams.x) / max(ubo.fogParams.y - ubo.fogParams.x, 0.001), 0.0, 1.0);
  outColor = vec4(mix(color, ubo.fogColor.rgb, fog), base.a);
}
