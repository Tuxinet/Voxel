// Shared surface lighting (needs global_ubo.glsl and sky.glsl).

// Voxel light level (0..1) to brightness: each level down is ~20% darker, like Minecraft.
float levelBrightness(float level) { return level / (4.0 - 3.0 * level); }

// Sky light also stands in for sun shadows until there are shadow maps: only places that see
// (nearly) all of the sky get direct sun.
float skyShadowApprox(float skyLevel) { return pow(skyLevel, 8.0); }

vec3 ambientIrradiance(vec3 n) { return mix(ubo.ambientDown.rgb, ubo.ambientUp.rgb, clamp(-n.y * 0.5 + 0.5, 0.0, 1.0)); }

// Diffuse lighting of an opaque surface. light = (sky, block r, g, b) levels 0..1, ao 0..1,
// shadow 0..1 for the sun/moon.
vec3 shadeDiffuse(vec3 albedo, vec3 n, vec4 light, float ao, float shadow) {
  float aoFactor = mix(0.3, 1.0, ao);
  vec3 ambient = ambientIrradiance(n) * levelBrightness(light.x) * aoFactor;
  vec3 direct = (ubo.sunRadiance.rgb * max(dot(n, ubo.sunDirection.xyz), 0.0) +
                 ubo.moonRadiance.rgb * max(dot(n, ubo.moonDirection.xyz), 0.0)) *
                shadow * mix(0.6, 1.0, ao);
  vec3 block = vec3(levelBrightness(light.y), levelBrightness(light.z), levelBrightness(light.w)) *
               ubo.lightParams.x * aoFactor;
  return albedo * (ambient + direct + block + 0.002 * aoFactor);
}

// Distance fog towards the sky in that direction (hides the render-distance edge), or
// exponential water fog when the camera is underwater.
vec3 applyFog(vec3 color, vec3 worldPos, vec3 cameraPos) {
  vec3 toPoint = worldPos - cameraPos;
  float distance = length(toPoint);
  if (ubo.fogParams.w > 0.0) {
    float fog = 1.0 - exp(-ubo.fogParams.w * max(distance - ubo.fogParams.x, 0.0));
    return mix(color, ubo.fogColor.rgb, fog);
  }
  float fog = clamp((distance - ubo.fogParams.x) / max(ubo.fogParams.y - ubo.fogParams.x, 0.001), 0.0, 1.0);
  return mix(color, skyRadiance(toPoint / max(distance, 1e-4), false), fog);
}
