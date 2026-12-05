// Shared surface lighting (needs global_ubo.glsl and sky.glsl).

// Voxel light level (0..1) to brightness: each level down is ~20% darker, like Minecraft.
float levelBrightness(float level) { return level / (4.0 - 3.0 * level); }

// Beyond the shadow maps, sky light stands in for sun shadows: only places that see (nearly)
// all of the sky get direct sun.
float skyShadowApprox(float skyLevel) { return pow(skyLevel, 8.0); }

layout(set = 0, binding = 1) uniform sampler2DArrayShadow shadowMap;

const vec2 POISSON[12] = vec2[](vec2(-0.326, -0.406), vec2(-0.840, -0.074), vec2(-0.696, 0.457), vec2(-0.203, 0.621),
                                vec2(0.962, -0.195), vec2(0.473, -0.480), vec2(0.519, 0.767), vec2(0.185, -0.893),
                                vec2(0.507, 0.064), vec2(0.896, 0.412), vec2(-0.322, -0.933), vec2(-0.792, -0.598));

float interleavedGradientNoise(vec2 pixel) { return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715)))); }

// Sun/moon visibility 0..1 from the shadow cascades: normal-offset lookup, rotated Poisson PCF
// with a world-space radius (similar softness in every cascade), fading into the sky-light
// approximation at the far end. viewDepth: distance along the camera's view axis.
float sunShadow(vec3 worldPos, vec3 n, float viewDepth, float skyLevel, vec2 pixel) {
  float approx = skyShadowApprox(skyLevel);
  if (ubo.shadowParams.y < 0.5)
    return approx;
  int cascade = 0;
  while (cascade < 4 && viewDepth > ubo.cascadeSplits[cascade])
    cascade++;
  if (cascade >= 4)
    return approx;

  float texel = ubo.cascadeTexel[cascade];
  vec3 p = worldPos + n * texel * 1.5;
  vec4 clip = ubo.shadowMatrices[cascade] * vec4(p, 1.0);
  vec2 uv = clip.xy * 0.5 + 0.5;
  float radius = clamp(ubo.shadowParams.x / texel, 1.0, 6.0) / 2048.0;
  float angle = interleavedGradientNoise(pixel) * 6.2831853;
  mat2 rotation = mat2(cos(angle), sin(angle), -sin(angle), cos(angle));
  float lit = 0.0;
  for (int i = 0; i < 12; i++)
    lit += texture(shadowMap, vec4(uv + rotation * POISSON[i] * radius, float(cascade), clip.z));
  lit /= 12.0;

  // Fade the last cascade out into the approximation.
  float fade = smoothstep(ubo.cascadeSplits[3] * 0.85, ubo.cascadeSplits[3], viewDepth);
  // Fully enclosed places (no sky light at all) never see the sun, even if the map misses it.
  lit *= clamp(skyLevel * 4.0, 0.0, 1.0);
  return mix(lit, approx, fade);
}

// Unoccluded sky + ground-bounce irradiance / pi on a surface facing n: L2 spherical harmonics
// of the actual sky, rebuilt every frame by sky_sh.comp (directional: brighter towards the sun).
layout(std430, set = 0, binding = 2) buffer SkySh { vec4 skySh[9]; };

vec3 ambientIrradiance(vec3 n) {
  vec3 e = skySh[0].rgb * 0.282095 + skySh[1].rgb * 0.488603 * n.y + skySh[2].rgb * 0.488603 * n.z +
           skySh[3].rgb * 0.488603 * n.x + skySh[4].rgb * 1.092548 * n.x * n.y + skySh[5].rgb * 1.092548 * n.y * n.z +
           skySh[6].rgb * 0.315392 * (3.0 * n.z * n.z - 1.0) + skySh[7].rgb * 1.092548 * n.x * n.z +
           skySh[8].rgb * 0.546274 * (n.x * n.x - n.y * n.y);
  return max(e, vec3(0.0));
}

// Diffuse lighting of an opaque surface. light = (sky, block r, g, b) levels 0..1, ao 0..1,
// shadow 0..1 for the sun/moon.
vec3 shadeDiffuse(vec3 albedo, vec3 n, vec4 light, float ao, vec3 shadow) {
  float aoFactor = mix(0.3, 1.0, ao);
  vec3 ambient = ambientIrradiance(n) * levelBrightness(light.x) * aoFactor;
  vec3 direct = ubo.lightRadiance.rgb * max(dot(n, ubo.lightDirection.xyz), 0.0) *
                shadow * mix(0.6, 1.0, ao);
  vec3 block = vec3(levelBrightness(light.y), levelBrightness(light.z), levelBrightness(light.w)) *
               ubo.lightParams.x * aoFactor;
  return albedo * (ambient + direct + block + 0.002 * aoFactor);
}

// Distance fog towards the sky in that direction (hides the render-distance edge), or
// exponential water fog when the camera is underwater.
// rgb: fog colour, a: how much of it (0..1) at worldPos.
vec4 fogColorAmount(vec3 worldPos, vec3 cameraPos) {
  vec3 toPoint = worldPos - cameraPos;
  float distance = length(toPoint);
  if (ubo.fogParams.w > 0.0)
    return vec4(ubo.fogColor.rgb, 1.0 - exp(-ubo.fogParams.w * max(distance - ubo.fogParams.x, 0.0)));
  float fog = clamp((distance - ubo.fogParams.x) / max(ubo.fogParams.y - ubo.fogParams.x, 0.001), 0.0, 1.0);
  return vec4(skyRadiance(toPoint / max(distance, 1e-4), false), fog);
}

vec3 applyFog(vec3 color, vec3 worldPos, vec3 cameraPos) {
  vec4 fog = fogColorAmount(worldPos, cameraPos);
  return mix(color, fog.rgb, fog.a);
}

vec3 shadeDiffuse(vec3 albedo, vec3 n, vec4 light, float ao, float shadow) {
  return shadeDiffuse(albedo, n, light, ao, vec3(shadow));
}

// Dynamic point lights (ubo.pointLights: mobs' lighter flames) reach DYNAMIC_LIGHT_RANGE blocks.
const float DYNAMIC_LIGHT_RANGE = 6.0;

// Dynamic point lights, unshadowed, for the raster path.
vec3 pointLightIrradiance(vec3 position, vec3 n) {
  vec3 sum = vec3(0.0);
  for (int i = 0; i < ubo.numLights; i++) {
    vec3 toLight = ubo.pointLights[i].position.xyz - position;
    float d2 = dot(toLight, toLight);
    float d = sqrt(d2);
    if (d >= DYNAMIC_LIGHT_RANGE)
      continue;
    float window = 1.0 - pow(d / DYNAMIC_LIGHT_RANGE, 4.0);
    sum += ubo.pointLights[i].color.rgb * max(dot(n, toLight / max(d, 1e-4)), 0.0) * window * window / max(d2, 0.25);
  }
  return sum;
}
