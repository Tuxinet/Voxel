// Body of the translucent chunk shaders (chunk_translucent[_rt].frag).

// Translucent chunk layer (water, ice), forward-shaded into the HDR target over the lit opaque
// scene, back to front with alpha blending.
#include "global_ubo.glsl"
#include "chunk_common.glsl"
#include "sky.glsl"
#include "lighting.glsl"
#ifdef RT_REFLECTIONS
#include "rt_common.glsl"
#endif

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec3 fragPosWorld;
layout(location = 2) in vec3 fragNormalWorld;
layout(location = 3) in vec2 fragUv;
layout(location = 4) flat in float fragLayer;
layout(location = 5) in float fragFluidDepth;
layout(location = 6) in vec4 fragLight;
layout(location = 7) in float fragAo;
layout(location = 8) flat in uint fragBlock;
layout(location = 9) flat in uint fragNormalIndex;

// Dual-source blending: final = outColor + background * outTransmittance (per channel), so glass
// can filter what's behind it by colour instead of just covering it.
layout(location = 0, index = 0) out vec4 outColor;
layout(location = 0, index = 1) out vec4 outTransmittance;

layout(set = 1, binding = 0) uniform sampler2DArray blockTextures;

#ifndef RT_REFLECTIONS
// Low-resolution volumetrics from atmosphere.comp (linear).
layout(set = 0, binding = 4) uniform sampler2D cloudReflection;
layout(set = 0, binding = 5) uniform sampler2D mistLow;

// 3x3 texels evenly weighted: averages out the marches' jitter (mist repeats every 3x3 texels).
vec4 upsampleLow(sampler2D low, vec2 uv) {
  vec2 h = 0.75 / vec2(textureSize(low, 0));
  return 0.25 * (textureLod(low, uv + vec2(-h.x, -h.y), 0.0) + textureLod(low, uv + vec2(h.x, -h.y), 0.0) +
                 textureLod(low, uv + vec2(-h.x, h.y), 0.0) + textureLod(low, uv + h, 0.0));
}
vec4 upsampleReflection(vec2 uv) { return upsampleLow(cloudReflection, uv); }
#endif

void main() {
  vec4 texel = SAMPLE_BLOCK(blockTextures, fragUv, fragLayer, ubo.dlssParams.x);
  Material material = materials[fragBlock];
  vec4 base = texel * fragColor;
  if (material.params.w > 0.5) // stained glass: a tinted pane (tint.a) with the texture's frame on top
    base = vec4(fragColor.rgb * mix(vec3(1.0), texel.rgb, texel.a), mix(fragColor.a, 1.0, texel.a));
  vec3 n = normalize(fragNormalWorld);
  vec4 shadeLight = fragLight;
#ifdef RT_REFLECTIONS
  // Voxel sky light only looks straight up, so the sea under a floating island 90 blocks up
  // counts as "indoors". Use local sky occlusion from 5 fixed short rays instead (deterministic,
  // so no noise): caves and overhangs still darken, distant roofs don't.
  {
    vec3 t = normalize(abs(n.x) > 0.5 ? cross(n, vec3(0, 1, 0)) : cross(n, vec3(1, 0, 0)));
    vec3 b = cross(n, t);
    vec3 origin = fragPosWorld + n * 0.01;
    float open = traceOpaqueVisibility(origin, n, 24.0) * 2.0;
    open += traceOpaqueVisibility(origin, normalize(n + 0.9 * t), 24.0) +
            traceOpaqueVisibility(origin, normalize(n - 0.9 * t), 24.0);
    open += traceOpaqueVisibility(origin, normalize(n + 0.9 * b), 24.0) +
            traceOpaqueVisibility(origin, normalize(n - 0.9 * b), 24.0);
    float brightness = open / 6.0;
    shadeLight.x = 4.0 * brightness / (1.0 + 3.0 * brightness); // inverse of levelBrightness
  }
#endif
#ifdef RT_REFLECTIONS
  vec3 toLight = ubo.lightDirection.xyz;
  vec3 shadow = dot(n, toLight) > 0.0
                    ? traceTransmittance(fragPosWorld + n * 0.01, toLight, 1000.0) *
                          cloudShadowFactor(fragPosWorld, toLight)
                    : vec3(0.0);
#else
  float viewDepth = (ubo.view * vec4(fragPosWorld, 1.0)).z;
  float shadow = sunShadow(fragPosWorld, n, viewDepth, fragLight.x, gl_FragCoord.xy, fragFluidDepth >= 0.0 ? 4 : 12);
#endif

  vec3 color = shadeDiffuse(base.rgb, n, shadeLight, fragAo, shadow) +
               base.rgb * material.emission.rgb * ubo.lightParams.y;
  float alpha = base.a;

  vec3 cameraPos = ubo.invView[3].xyz;
  bool underwater = ubo.fogParams.z > 0.5;
  if (fragFluidDepth >= 0.0) {
    // Fluid surface: opacity from the absorption coefficient (per block) and the path length.
    float absorption = material.emission.w;
    vec3 V = normalize(cameraPos - fragPosWorld);
    float cosTheta = abs(dot(V, n));
    float skyVisible = levelBrightness(shadeLight.x);
    if (!underwater) {
      float path = fragFluidDepth / max(cosTheta, 0.05);
      float opacity = 1.0 - exp(-absorption * path);
      // Schlick Fresnel (water F0 ~ 0.02) towards the reflected sky, plus a sharp sun glint.
      vec3 R = reflect(-V, n);
      float fresnel = waterFresnel(cosTheta);
#ifdef RT_REFLECTIONS
      // Ray-traced reflection: the hit is shaded like a GI hit (sun shadow ray, voxel light).
      vec3 reflected;
      SurfaceHit hit;
      vec3 through;
      if (traceClosest(fragPosWorld + n * 0.01, R, 256.0, hit, through)) {
        vec3 hitLight = ambientIrradiance(hit.normal) * levelBrightness(hit.light.x) +
                        vec3(levelBrightness(hit.light.y), levelBrightness(hit.light.z), levelBrightness(hit.light.w)) *
                            ubo.lightParams.x;
        if (dot(hit.normal, toLight) > 0.0)
          hitLight += ubo.lightRadiance.rgb * dot(hit.normal, toLight) *
                      traceOpaqueVisibility(hit.position + hit.normal * 0.002, toLight, 512.0) *
                      cloudShadowFactor(hit.position, toLight);
        reflected = hit.albedo * hitLight + hit.albedo * materials[hit.block].emission.rgb * ubo.lightParams.y;
        reflected = through * applyDistanceFogOnly(reflected, hit.position, cameraPos);
      } else {
        reflected = through * skyWithClouds(fragPosWorld, R, false, 8);
      }
#else
      // Seen from above, water reflects only a few percent: clouds in that wouldn't show, and marching
      // them is most of the cost of water.
      vec3 reflected = skyRadiance(R, false);
      float cloudFade = smoothstep(WATER_CLOUD_FRESNEL, 2.0 * WATER_CLOUD_FRESNEL, fresnel) * skyVisible;
      if (cloudFade > 0.0) {
        vec4 clouds = abs(fragPosWorld.y - SEA_SURFACE_Y) < 0.1 && n.y < -0.5
                          ? upsampleReflection(gl_FragCoord.xy * ubo.viewport.zw)
                          : marchClouds(fragPosWorld, R, 6, 0.5); // lakes and falls: not in the sea's plane
        reflected = mix(reflected, reflected * clouds.a + clouds.rgb, cloudFade);
      }
      reflected *= skyVisible;
#endif
      vec3 glint = ubo.sunRadiance.rgb * 12.0 * pow(max(dot(R, ubo.sunDirection.xyz), 0.0), 900.0) * shadow;
      alpha = mix(opacity, 1.0, fresnel);
      color = mix(color, reflected, fresnel);
      color += glint * fresnel / max(alpha, 0.05); // not dimmed by blending
    } else {
      // From below: the sky is only visible inside Snell's window (~48.6 deg from straight
      // up); outside it the surface reflects the dark water (total internal reflection).
      float window = smoothstep(0.62, 0.72, cosTheta);
      vec3 refracted = skyWithClouds(fragPosWorld, refract(-V, -n, 1.33), false, 8) * skyVisible;
      color = mix(ubo.fogColor.rgb, refracted * 0.8 + color * 0.2, window);
      alpha = mix(1.0, 0.55, window);
    }
  }

  // Light leaving the surface towards the camera, and what fraction of the background shows.
  vec3 emitted = color * alpha;
  vec3 transmittance = vec3(1.0 - alpha);
  if (material.params.w > 0.5) {
    // Stained glass is a colour filter: the pane passes its tint (and nothing untinted), the
    // frame (texture alpha) is opaque and lit like any surface, plus a faint Fresnel reflection.
    float frame = texel.a;
    float cosTheta = abs(dot(normalize(cameraPos - fragPosWorld), n));
    float fresnel = 0.04 + 0.96 * pow(1.0 - cosTheta, 5.0);
    vec3 R = reflect(normalize(fragPosWorld - cameraPos), n);
    emitted =
        color * frame + (1.0 - frame) * fresnel * skyWithClouds(fragPosWorld, R, false, 8) * levelBrightness(shadeLight.x);
    transmittance = fragColor.rgb * (1.0 - frame) * (1.0 - fresnel);
  }
  // Distance fog: fade the surface's own light towards the fog colour where it covers the
  // (already fogged) background.
#ifndef RT_REFLECTIONS
  // Water is close to the ground behind it, which the low-resolution mist was marched to.
  vec4 fog = fragFluidDepth >= 0.0 && ubo.mistParams.x > 0.001
                 ? fogColorAmount(fragPosWorld, cameraPos, upsampleLow(mistLow, gl_FragCoord.xy * ubo.viewport.zw))
                 : fogColorAmount(fragPosWorld, cameraPos);
#else
  vec4 fog = fogColorAmount(fragPosWorld, cameraPos);
#endif
  emitted = emitted * (1.0 - fog.a) + fog.rgb * fog.a * (vec3(1.0) - transmittance);
  outColor = vec4(emitted, 1.0);
  outTransmittance = vec4(transmittance, 1.0);
}
