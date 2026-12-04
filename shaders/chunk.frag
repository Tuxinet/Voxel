#version 450
#extension GL_GOOGLE_include_directive : require

#include "global_ubo.glsl"
#include "chunk_common.glsl"

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec3 fragPosWorld;
layout(location = 2) in vec3 fragNormalWorld;
layout(location = 3) in vec2 fragUv;
layout(location = 4) flat in float fragLayer;
layout(location = 5) in float fragFluidDepth;
layout(location = 6) in vec4 fragLight;
layout(location = 7) in float fragAo;
layout(location = 8) flat in uint fragBlock;

layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2DArray blockTextures;

// Specialization constant: true for the Cutout pipeline (alpha test instead of blending).
layout(constant_id = 0) const bool ALPHA_TEST = false;

// Voxel light level (0..1) to brightness: each level down is ~20% darker, like Minecraft.
float levelBrightness(float level) { return level / (4.0 - 3.0 * level); }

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
  Material material = materials[fragBlock];

  // Sky light scales sun + ambient (no shadow maps yet: sky light is the only occlusion), block
  // light adds coloured light from emitters, AO darkens creases. A little light everywhere so
  // unlit caves stay readable.
  float sky = levelBrightness(fragLight.x);
  vec3 blockLight = vec3(levelBrightness(fragLight.y), levelBrightness(fragLight.z), levelBrightness(fragLight.w));
  float ao = mix(0.35, 1.0, fragAo);
  float cosSun = max(dot(surfaceNormal, normalize(ubo.sunPosition.xyz)), 0);
  vec3 light = sky * (ubo.ambientLightColor.xyz * ubo.ambientLightColor.w * ao +
                      ubo.sunColor.xyz * ubo.sunColor.w * cosSun * mix(0.6, 1.0, fragAo));
  light += blockLight * 1.4 * ao + vec3(0.012) * ao;

  vec3 color = light * base.rgb + base.rgb * material.emission.rgb;
  float alpha = base.a;

  vec3 cameraPos = ubo.invView[3].xyz;
  float distance = length(fragPosWorld - cameraPos);
  bool underwater = ubo.fogParams.z > 0.5;

  if (fragFluidDepth >= 0.0) {
    // Fluid surface: alpha from the material's absorption coefficient (per block).
    float absorption = material.emission.w;
    float cosTheta = abs(dot(normalize(cameraPos - fragPosWorld), surfaceNormal));
    vec3 sky = ubo.skyColor.rgb * levelBrightness(fragLight.x);
    if (!underwater) {
      // Light crossing the fluid travels ~depth / cos(theta); the longer the path, the more
      // of the fluid's own colour we see instead of what's behind it.
      float path = fragFluidDepth / max(cosTheta, 0.05);
      float opacity = 1.0 - exp(-absorption * path);
      // Schlick Fresnel (water F0 ~ 0.02): reflects the sky at grazing angles.
      float fresnel = 0.02 + 0.98 * pow(1.0 - cosTheta, 5.0);
      color = mix(color, sky, fresnel);
      alpha = mix(opacity, 1.0, fresnel);
    } else {
      // From below: the sky is only visible inside Snell's window (~48.6 deg from straight
      // up); outside it the surface reflects the dark water (total internal reflection).
      float window = smoothstep(0.62, 0.72, cosTheta);
      color = mix(ubo.fogColor.rgb, sky * 0.8 + color * 0.2, window);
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
