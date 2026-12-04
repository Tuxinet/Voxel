#version 450
#extension GL_GOOGLE_include_directive : require

// Translucent chunk layer (water, ice), forward-shaded into the HDR target over the lit opaque
// scene, back to front with alpha blending.
#include "global_ubo.glsl"
#include "chunk_common.glsl"
#include "sky.glsl"
#include "lighting.glsl"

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
  float viewDepth = (ubo.view * vec4(fragPosWorld, 1.0)).z;
  float shadow = sunShadow(fragPosWorld, n, viewDepth, fragLight.x, gl_FragCoord.xy);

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
      vec3 reflected = skyRadiance(R, false) * skyVisible;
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
