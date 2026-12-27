// Shared surface lighting (needs global_ubo.glsl and sky.glsl).

// Voxel light level (0..1) to brightness: each level down is ~20% darker, like Minecraft.
float levelBrightness(float level) { return level / (4.0 - 3.0 * level); }

// Beyond the shadow maps, sky light stands in for sun shadows: only places that see (nearly)
// all of the sky get direct sun.
float skyShadowApprox(float skyLevel) { return pow(skyLevel, 8.0); }

layout(set = 0, binding = 1) uniform sampler2DArrayShadow shadowMap;
layout(set = 0, binding = 3) uniform sampler2D valleyMistMap;
#ifdef MIST_RT_SHADOWS
#ifndef RT_SCENE_DECLARED
#define RT_SCENE_DECLARED
layout(set = 3, binding = 0) uniform accelerationStructureEXT scene;
#endif
#endif

const vec2 POISSON[12] = vec2[](vec2(-0.326, -0.406), vec2(-0.840, -0.074), vec2(-0.696, 0.457), vec2(-0.203, 0.621),
                                vec2(0.962, -0.195), vec2(0.473, -0.480), vec2(0.519, 0.767), vec2(0.185, -0.893),
                                vec2(0.507, 0.064), vec2(0.896, 0.412), vec2(-0.322, -0.933), vec2(-0.792, -0.598));

float interleavedGradientNoise(vec2 pixel) { return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715)))); }

// Sun/moon visibility 0..1 from the shadow cascades: normal-offset lookup, rotated Poisson PCF
// with a world-space radius (similar softness in every cascade), fading into the sky-light
// approximation at the far end. viewDepth: distance along the camera's view axis.
float sunShadow(vec3 worldPos, vec3 n, float viewDepth, float skyLevel, vec2 pixel, int taps) {
  float approx = skyShadowApprox(skyLevel);
  float cloudShadow = cloudShadowFactor(worldPos, ubo.lightDirection.xyz);
  if (ubo.shadowParams.y < 0.5)
    return approx * cloudShadow;
  int cascade = 0;
  while (cascade < 4 && viewDepth > ubo.cascadeSplits[cascade])
    cascade++;
  if (cascade >= 4)
    return approx * cloudShadow;

  float texel = ubo.cascadeTexel[cascade];
  vec3 p = worldPos + n * texel * 1.5;
  vec4 clip = ubo.shadowMatrices[cascade] * vec4(p, 1.0);
  vec2 uv = clip.xy * 0.5 + 0.5;
  float radius = clamp(ubo.shadowParams.x / texel, 1.0, 6.0) / 2048.0;
  float angle = interleavedGradientNoise(pixel) * 6.2831853;
  mat2 rotation = mat2(cos(angle), sin(angle), -sin(angle), cos(angle));
  float lit = 0.0;
  for (int i = 0; i < taps; i++)
    lit += texture(shadowMap, vec4(uv + rotation * POISSON[i] * radius, float(cascade), clip.z));
  lit /= float(taps);

  // Fade the last cascade out into the approximation.
  float fade = smoothstep(ubo.cascadeSplits[3] * 0.85, ubo.cascadeSplits[3], viewDepth);
  // Fully enclosed places (no sky light at all) never see the sun, even if the map misses it.
  lit *= clamp(skyLevel * 4.0, 0.0, 1.0);
  return mix(lit, approx, fade) * cloudShadow;
}

float sunShadow(vec3 worldPos, vec3 n, float viewDepth, float skyLevel, vec2 pixel) {
  return sunShadow(worldPos, n, viewDepth, skyLevel, pixel, 12);
}

// Water surface: Schlick Fresnel (F0 ~ 0.02), and from which reflectance on cloud reflections are drawn.
const float WATER_CLOUD_FRESNEL = 0.03;
const float SEA_SURFACE_Y = 156.625; // the top of the sea's water blocks (world_generator SEA_LEVEL)
float waterFresnel(float cosTheta) { return 0.02 + 0.98 * pow(1.0 - cosTheta, 5.0); }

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

// Sun/moon visibility 0..1 at volumetric mist point `p`.
// RT paths trace a fast hardware-opaque ray query against the full TLAS (true volumetric god rays
// through mountain passes and cliffs); raster samples the shadow cascades + a 6-tap heightmap march.
float mistSunVisibility(vec3 p, vec3 toLight) {
  if (toLight.y >= -0.01)
    return 0.0;
#ifdef MIST_RT_SHADOWS
  rayQueryEXT rq;
  rayQueryInitializeEXT(rq, scene, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsCullNoOpaqueEXT, 0xFF, p, 0.25,
                        toLight, 1000.0);
  while (rayQueryProceedEXT(rq)) {
  }
  if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT)
    return 0.0;
  return cloudShadowFactor(p, toLight);
#else
  float vis = 1.0;
  if (ubo.shadowParams.y > 0.5) {
    for (int c = 0; c < 4; c++) {
      vec4 clip = ubo.shadowMatrices[c] * vec4(p, 1.0);
      vec2 suv = clip.xy * 0.5 + 0.5;
      if (all(greaterThanEqual(suv, vec2(0.01))) && all(lessThanEqual(suv, vec2(0.99))) && clip.z > 0.0 &&
          clip.z < 1.0) {
        vis = texture(shadowMap, vec4(suv, float(c), clip.z));
        break;
      }
    }
  }
  if (vis > 0.01) {
    const float DISTS[6] = float[](40.0, 85.0, 145.0, 220.0, 310.0, 420.0);
    for (int k = 0; k < 6; k++) {
      float d = DISTS[k];
      vec2 sunUv = (p.xz + toLight.xz * d - ubo.mistMapBounds.xy) * ubo.mistMapBounds.z;
      if (any(lessThan(sunUv, vec2(0.01))) || any(greaterThan(sunUv, vec2(0.99))))
        break;
      float occY = texture(valleyMistMap, sunUv).r * 256.0;
      float rayY = p.y + toLight.y * d;
      vis *= smoothstep(-4.0, 8.0, occY - rayY);
      if (vis < 0.01)
        break;
    }
  }
  return vis * cloudShadowFactor(p, toLight);
#endif
}

// Volumetric morning mist blowing through valleys and along rivers.
// Returns vec4(inScatteredLight, transmittance). Zero cost when mistParams.x == 0 (midday/night/off).
vec4 marchValleyMist(vec3 origin, vec3 dir, float maxDist, int steps, float jitter) {
  if (ubo.mistParams.x <= 0.001 || ubo.mistMapBounds.w < 0.5 || ubo.fogParams.w > 0.0)
    return vec4(0.0, 0.0, 0.0, 1.0);
  float endT = min(maxDist, 380.0);
  if (endT <= 2.0)
    return vec4(0.0, 0.0, 0.0, 1.0);
  // High above the highest terrain looking further upward can never intersect valley mist.
  if (origin.y < 15.0 && dir.y <= 0.0)
    return vec4(0.0, 0.0, 0.0, 1.0);

  vec3 toLight = ubo.lightDirection.xyz;
  float cosTheta = dot(dir, toLight);
  // Strong forward-scattering lobe for luminous volumetric sun shafts when looking toward the sun.
  float phase = mix(henyeyGreenstein(cosTheta, 0.72) * 1.65, henyeyGreenstein(cosTheta, -0.15), 0.35) * 4.0 * 3.14159265;
  phase = clamp(phase, 0.45, 3.2);

  vec3 sunBase = ubo.lightRadiance.rgb * 0.65 + ubo.sunsetGlow.rgb * 0.60;
  // Cool sky-dome ambient only (no warm direct glow in shadowed valleys so shaded mist matches shaded cliffs).
  vec3 ambBase = ubo.skyZenith.rgb * 0.42 + ubo.skyHorizon.rgb * 0.30;
  float windT = ubo.time * ubo.mistParams.y;
  float invSteps = 1.0 / float(steps);

  float transmittance = 1.0;
  vec3 scattered = vec3(0.0);

  for (int i = 0; i < steps; i++) {
    float u0 = float(i) * invSteps;
    float u1 = float(i + 1) * invSteps;
    float um = (float(i) + jitter) * invSteps;
    float t0 = endT * (0.30 * u0 + 0.70 * u0 * u0);
    float t1 = endT * (0.30 * u1 + 0.70 * u1 * u1);
    float t = endT * (0.30 * um + 0.70 * um * um);
    float dt = t1 - t0;

    vec3 p = origin + dir * t;
    vec2 uv = (p.xz - ubo.mistMapBounds.xy) * ubo.mistMapBounds.z;
    if (any(lessThan(uv, vec2(0.02))) || any(greaterThan(uv, vec2(0.98))))
      continue;

    vec4 m = texture(valleyMistMap, uv);
    float floorY = m.r * 256.0;
    float affinity = m.g;
    if (affinity <= 0.015)
      continue;

    float above = floorY - p.y; // -Y is up; > 0 above valley/river surface, < 0 underground
    float maxH = mix(12.0, ubo.mistParams.z, affinity);
    if (above < -4.0 || above > maxH)
      continue;

    float hNorm = clamp(above / maxH, 0.0, 1.0);
    float vProfile = smoothstep(-4.0, 5.5, above) * pow(1.0 - hNorm, 1.15);

    vec2 flow = m.ba * 2.0 - 1.0;
    float flowLen = length(flow);
    flow = flowLen > 1e-3 ? flow / flowLen : vec2(0.86, 0.51);

    // Two drifting 3D wisp layers channeled along the valley/river flow direction.
    vec3 p1 = vec3(p.x - flow.x * windT * 3.4,
                   p.y * 1.5 + sin(p.x * 0.024 + p.z * 0.024 + windT * 0.35) * 0.9,
                   p.z - flow.y * windT * 3.4) *
              0.028;
    vec3 p2 = vec3(p.x - flow.x * windT * 6.2, p.y * 2.1 - windT * 0.25, p.z - flow.y * windT * 6.2) * 0.068;
    float wisp = noise3(p1) * 0.65 + noise3(p2) * 0.35;
    float puff = smoothstep(0.20 - 0.10 * affinity, 0.68, wisp);

    vec2 edge = min(uv, 1.0 - uv);
    float edgeFade = smoothstep(0.02, 0.08, min(edge.x, edge.y));
    float nearFade = smoothstep(1.5, 8.0, t);
    float d = affinity * vProfile * puff * edgeFade * nearFade * ubo.mistParams.x;
    if (d <= 0.002)
      continue;

    float sunVis = mistSunVisibility(p, toLight);
    vec3 mistLit = sunBase * (sunVis * phase) + ambBase * mix(0.45, 0.90, hNorm);
    float stepT = exp(-d * dt * 0.052);
    scattered += transmittance * (1.0 - stepT) * mistLit;
    transmittance *= stepT;
    if (transmittance < 0.02) {
      transmittance = 0.0;
      break;
    }
  }

  return vec4(scattered, transmittance);
}

// Distance fog towards the sky in that direction (hides the render-distance edge), combined with
// volumetric morning valley/river mist, or exponential water fog when the camera is underwater.
// rgb: fog colour, a: how much of it (0..1) at worldPos.
// mist: marchValleyMist() towards worldPos.
vec4 fogColorAmount(vec3 worldPos, vec3 cameraPos, vec4 mist) {
  vec3 toPoint = worldPos - cameraPos;
  float dist = length(toPoint);
  if (ubo.fogParams.w > 0.0)
    return vec4(ubo.fogColor.rgb, 1.0 - exp(-ubo.fogParams.w * max(dist - ubo.fogParams.x, 0.0)));
  vec3 dir = toPoint / max(dist, 1e-4);
  float linFog = clamp((dist - ubo.fogParams.x) / max(ubo.fogParams.y - ubo.fogParams.x, 0.001), 0.0, 1.0);
  vec3 linCol = skyRadiance(dir, false);

  float totalT = (1.0 - linFog) * mist.a;
  float totalA = 1.0 - totalT;
  vec3 totalIn = linCol * (linFog * mist.a) + mist.rgb;
  return vec4(totalIn / max(totalA, 1e-4), totalA);
}

vec4 fogColorAmount(vec3 worldPos, vec3 cameraPos, int mistSteps, float mistJitter) {
  vec3 toPoint = worldPos - cameraPos;
  float dist = length(toPoint);
  return fogColorAmount(worldPos, cameraPos,
                        marchValleyMist(cameraPos, toPoint / max(dist, 1e-4), dist, mistSteps, mistJitter));
}

vec4 fogColorAmount(vec3 worldPos, vec3 cameraPos) {
  return fogColorAmount(worldPos, cameraPos, 8, 0.5);
}

// Fast linear-only distance fog (no volumetric mist march; for secondary reflections).
vec3 applyDistanceFogOnly(vec3 color, vec3 worldPos, vec3 cameraPos) {
  vec3 toPoint = worldPos - cameraPos;
  float dist = length(toPoint);
  if (ubo.fogParams.w > 0.0)
    return mix(color, ubo.fogColor.rgb, 1.0 - exp(-ubo.fogParams.w * max(dist - ubo.fogParams.x, 0.0)));
  float linFog = clamp((dist - ubo.fogParams.x) / max(ubo.fogParams.y - ubo.fogParams.x, 0.001), 0.0, 1.0);
  return mix(color, skyRadiance(toPoint / max(dist, 1e-4), false), linFog);
}

vec3 applyFog(vec3 color, vec3 worldPos, vec3 cameraPos, int mistSteps, float mistJitter) {
  vec4 fog = fogColorAmount(worldPos, cameraPos, mistSteps, mistJitter);
  return mix(color, fog.rgb, fog.a);
}

vec3 applyFog(vec3 color, vec3 worldPos, vec3 cameraPos, float mistJitter) {
  return applyFog(color, worldPos, cameraPos, 20, mistJitter);
}

vec3 applyFog(vec3 color, vec3 worldPos, vec3 cameraPos, vec2 pixel) {
  return applyFog(color, worldPos, cameraPos, 20, cloudIgn(pixel));
}

vec3 applyFog(vec3 color, vec3 worldPos, vec3 cameraPos) {
  return applyFog(color, worldPos, cameraPos, 16, 0.5);
}

vec3 applySkyMist(vec3 sky, vec3 cameraPos, vec3 dir, int mistSteps, float mistJitter) {
  vec4 mist = marchValleyMist(cameraPos, dir, 380.0, mistSteps, mistJitter);
  return sky * mist.a + mist.rgb;
}

vec3 applySkyMist(vec3 sky, vec3 cameraPos, vec3 dir, float mistJitter) {
  return applySkyMist(sky, cameraPos, dir, 20, mistJitter);
}

vec3 applySkyMist(vec3 sky, vec3 cameraPos, vec3 dir, vec2 pixel) {
  return applySkyMist(sky, cameraPos, dir, 20, cloudIgn(pixel));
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
