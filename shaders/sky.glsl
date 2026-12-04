// Procedural sky (needs global_ubo.glsl). Colours come from SkyState (lve_sky.hpp). -Y is up.

float hash13(vec3 p) {
  p = fract(p * 0.1031);
  p += dot(p, p.zyx + 31.32);
  return fract((p.x + p.y) * p.z);
}

// Radiance arriving from direction `dir` (unit, world space). withDiscs adds the sun and moon
// discs and stars (for sky pixels; reflections and fog skip them).
vec3 skyRadiance(vec3 dir, bool withDiscs) {
  float up = -dir.y;
  float h = max(up, 0.0);
  vec3 color = mix(ubo.skyHorizon.rgb, ubo.skyZenith.rgb, pow(h, 0.45));
  if (up < 0.0) // below the horizon: towards a darker haze
    color = mix(ubo.skyHorizon.rgb, ubo.skyHorizon.rgb * 0.4 + ubo.ambientDown.rgb * 0.3, smoothstep(0.0, 0.3, -up));

  float cosSun = dot(dir, ubo.sunDirection.xyz);
  float toSun = max(cosSun, 0.0);
  color += ubo.sunsetGlow.rgb * pow(toSun, 5.0) * (1.0 - h * 0.8);             // dawn/dusk glow
  color += ubo.sunRadiance.rgb * (0.012 * pow(toSun, 24.0) + 0.05 * pow(toSun, 600.0)); // halo

  if (withDiscs) {
    color += ubo.sunRadiance.rgb * 50.0 * smoothstep(0.99994, 0.99997, cosSun);
    float moonUp = smoothstep(-0.05, 0.05, -ubo.moonDirection.y);
    float cosMoon = dot(dir, ubo.moonDirection.xyz);
    color += vec3(0.75, 0.8, 0.9) * 0.6 * moonUp * smoothstep(0.99990, 0.99994, cosMoon);
    float stars = ubo.skyHorizon.w * smoothstep(0.0, 0.15, up);
    if (stars > 0.0) {
      vec3 p = dir * 350.0;
      vec3 cell = floor(p);
      float r = hash13(cell);
      if (r > 0.997) {
        float d = length(p - cell - 0.5);
        float twinkle = 0.75 + 0.25 * sin(ubo.time * (2.0 + 6.0 * fract(r * 97.0)) + r * 50.0);
        color += vec3(0.9, 0.95, 1.0) * 0.25 * stars * twinkle * smoothstep(0.45, 0.0, d) * fract(r * 1000.0);
      }
    }
  }
  return color;
}
