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

layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2DArray blockTextures;

void main() {
  vec4 base = texture(blockTextures, vec3(fragUv, fragLayer)) * fragColor;
  vec3 n = normalize(fragNormalWorld);
  Material material = materials[fragBlock];
#ifdef RT_REFLECTIONS
  vec3 toLight = ubo.sunDirection.y < 0.0 ? ubo.sunDirection.xyz : ubo.moonDirection.xyz;
  float shadow = dot(n, toLight) > 0.0 ? traceVisibility(fragPosWorld + n * 0.01, toLight, 1000.0) : 0.0;
#else
  float viewDepth = (ubo.view * vec4(fragPosWorld, 1.0)).z;
  float shadow = sunShadow(fragPosWorld, n, viewDepth, fragLight.x, gl_FragCoord.xy);
#endif

  vec3 color = shadeDiffuse(base.rgb, n, fragLight, fragAo, shadow) +
               base.rgb * material.emission.rgb * ubo.lightParams.y;
  float alpha = base.a;

  vec3 cameraPos = ubo.invView[3].xyz;
  bool underwater = ubo.fogParams.z > 0.5;
  if (fragFluidDepth >= 0.0) {
    // Fluid surface: opacity from the absorption coefficient (per block) and the path length.
    float absorption = material.emission.w;
    vec3 V = normalize(cameraPos - fragPosWorld);
    float cosTheta = abs(dot(V, n));
    float skyVisible = levelBrightness(fragLight.x);
    if (!underwater) {
      float path = fragFluidDepth / max(cosTheta, 0.05);
      float opacity = 1.0 - exp(-absorption * path);
      // Schlick Fresnel (water F0 ~ 0.02) towards the reflected sky, plus a sharp sun glint.
      vec3 R = reflect(-V, n);
      float fresnel = 0.02 + 0.98 * pow(1.0 - cosTheta, 5.0);
#ifdef RT_REFLECTIONS
      // Ray-traced reflection: the hit is shaded like a GI hit (sun shadow ray, voxel light).
      vec3 reflected;
      SurfaceHit hit;
      if (traceClosest(fragPosWorld + n * 0.01, R, 512.0, hit)) {
        vec3 hitLight = ambientIrradiance(hit.normal) * levelBrightness(hit.light.x) +
                        vec3(levelBrightness(hit.light.y), levelBrightness(hit.light.z), levelBrightness(hit.light.w)) *
                            ubo.lightParams.x;
        if (dot(hit.normal, toLight) > 0.0)
          hitLight += (ubo.sunDirection.y < 0.0 ? ubo.sunRadiance.rgb : ubo.moonRadiance.rgb) * dot(hit.normal, toLight) *
                      traceVisibility(hit.position + hit.normal * 0.002, toLight, 1000.0);
        reflected = hit.albedo * hitLight + hit.albedo * materials[hit.block].emission.rgb * ubo.lightParams.y;
        reflected = applyFog(reflected, hit.position, cameraPos);
      } else {
        reflected = skyRadiance(R, false);
      }
#else
      vec3 reflected = skyRadiance(R, false) * skyVisible;
#endif
      vec3 glint = ubo.sunRadiance.rgb * 12.0 * pow(max(dot(R, ubo.sunDirection.xyz), 0.0), 900.0) * shadow;
      alpha = mix(opacity, 1.0, fresnel);
      color = mix(color, reflected, fresnel);
      color += glint * fresnel / max(alpha, 0.05); // not dimmed by blending
    } else {
      // From below: the sky is only visible inside Snell's window (~48.6 deg from straight
      // up); outside it the surface reflects the dark water (total internal reflection).
      float window = smoothstep(0.62, 0.72, cosTheta);
      vec3 refracted = skyRadiance(refract(-V, -n, 1.33), false) * skyVisible;
      color = mix(ubo.fogColor.rgb, refracted * 0.8 + color * 0.2, window);
      alpha = mix(1.0, 0.55, window);
    }
  }

  outColor = vec4(applyFog(color, fragPosWorld, cameraPos), alpha);
}
