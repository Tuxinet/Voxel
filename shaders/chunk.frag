#version 450

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec3 fragPosWorld;
layout(location = 2) in vec3 fragNormalWorld;
layout(location = 3) in vec2 fragUv;
layout(location = 4) flat in float fragLayer;
layout(location = 5) in float fragFluidDepth;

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
  vec4 skyColor;
}
ubo;

layout(set = 1, binding = 0) uniform sampler2DArray blockTextures;

// Specialization constant: true for the Cutout pipeline (alpha test instead of blending).
layout(constant_id = 0) const bool ALPHA_TEST = false;

void main() {
  vec4 base = texture(blockTextures, vec3(fragUv, fragLayer)) * fragColor;

  if (ALPHA_TEST) {
    // Mip averaging shrinks alpha, so cutouts would thin out with distance; boost alpha per
    // mip level to keep coverage (Ben Golus' trick).
    float lod = textureQueryLod(blockTextures, fragUv).x;
    base.a *= 1.0 + max(lod, 0.0) * 0.25;
    if (base.a < 0.5)
      discard;
    base.a = 1.0;
  }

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
  float alpha = base.a;

  vec3 cameraPos = ubo.invView[3].xyz;
  float distance = length(fragPosWorld - cameraPos);
  bool underwater = ubo.fogParams.z > 0.5;

  if (fragFluidDepth >= 0.0) {
    // Fluid surface. fragColor.a is the absorption coefficient (per block).
    float cosTheta = abs(dot(normalize(cameraPos - fragPosWorld), surfaceNormal));
    if (!underwater) {
      // Light crossing the fluid travels ~depth / cos(theta); the longer the path, the more
      // of the fluid's own colour we see instead of what's behind it.
      float path = fragFluidDepth / max(cosTheta, 0.05);
      float opacity = 1.0 - exp(-fragColor.a * path);
      // Schlick Fresnel (water F0 ~ 0.02): reflects the sky at grazing angles.
      float fresnel = 0.02 + 0.98 * pow(1.0 - cosTheta, 5.0);
      color = mix(color, ubo.skyColor.rgb, fresnel);
      alpha = mix(opacity, 1.0, fresnel);
    } else {
      // From below: the sky is only visible inside Snell's window (~48.6 deg from straight
      // up); outside it the surface reflects the dark water (total internal reflection).
      float window = smoothstep(0.62, 0.72, cosTheta);
      color = mix(ubo.fogColor.rgb, ubo.skyColor.rgb * 0.8 + color * 0.2, window);
      alpha = mix(1.0, 0.55, window);
    }
  }

  // Distance fog towards the sky colour (exponential and dark blue when underwater).
  float fog;
  if (ubo.fogParams.w > 0.0) {
    fog = 1.0 - exp(-ubo.fogParams.w * max(distance - ubo.fogParams.x, 0.0));
  } else {
    fog = clamp((distance - ubo.fogParams.x) / max(ubo.fogParams.y - ubo.fogParams.x, 0.001), 0.0, 1.0);
  }
  outColor = vec4(mix(color, ubo.fogColor.rgb, fog), alpha);
}
