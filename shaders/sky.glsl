// Procedural sky & volumetric clouds (needs global_ubo.glsl). Colours come from SkyState
// (lve_sky.hpp). -Y is up.

float hash13(vec3 p) {
  p = fract(p * 0.1031);
  p += dot(p, p.zyx + 31.32);
  return fract((p.x + p.y) * p.z);
}

float hash12(vec2 p) {
  vec3 p3 = fract(vec3(p.xyx) * 0.1031);
  p3 += dot(p3, p3.yzx + 33.33);
  return fract((p3.x + p3.y) * p3.z);
}

// Smooth quintic value noise (2D & 3D) for billowing cumulus clouds without grid creases.
float noise2(vec2 p) {
  vec2 i = floor(p);
  vec2 f = fract(p);
  vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
  float a = hash12(i);
  float b = hash12(i + vec2(1.0, 0.0));
  float c = hash12(i + vec2(0.0, 1.0));
  float d = hash12(i + vec2(1.0, 1.0));
  return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

float noise3(vec3 p) {
  vec3 i = floor(p);
  vec3 f = fract(p);
  vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
  float n000 = hash13(i + vec3(0, 0, 0));
  float n100 = hash13(i + vec3(1, 0, 0));
  float n010 = hash13(i + vec3(0, 1, 0));
  float n110 = hash13(i + vec3(1, 1, 0));
  float n001 = hash13(i + vec3(0, 0, 1));
  float n101 = hash13(i + vec3(1, 0, 1));
  float n011 = hash13(i + vec3(0, 1, 1));
  float n111 = hash13(i + vec3(1, 1, 1));
  float nx00 = mix(n000, n100, u.x), nx10 = mix(n010, n110, u.x);
  float nx01 = mix(n001, n101, u.x), nx11 = mix(n011, n111, u.x);
  return mix(mix(nx00, nx10, u.y), mix(nx01, nx11, u.y), u.z);
}

// Rotated-octave FBM prevents axis-aligned streaks in cloud shapes.
const mat2 CLOUD_ROT = mat2(0.80, -0.60, 0.60, 0.80);

// Ridged 3D FBM: sharp creases (1) between smooth bulbous domes (0) for carving cauliflower puffs.
float cloudRidge3(vec3 p) {
  float v = 0.0, amp = 0.55;
  for (int i = 0; i < 3; i++) {
    float s = clamp((noise3(p) - 0.5) * 2.8, -1.0, 1.0);
    v += amp * (1.0 - abs(s));
    p.xz = CLOUD_ROT * p.xz;
    p = p * 2.10 + vec3(13.1, 7.7, 29.3);
    amp *= 0.48;
  }
  return v;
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
  float twilight = ubo.sunsetGlow.w;
  // Multi-band sunrise/sunset colour display: wide coral-amber horizon wrap, intense molten gold
  // near the sun, rose-magenta chromatic bridge into the deep indigo zenith, and a soft rose
  // Belt of Venus on the opposite horizon.
  color += ubo.sunsetGlow.rgb * (0.45 * pow(toSun, 2.0) * pow(1.0 - h, 2.2) +
                                 0.95 * pow(toSun, 6.5) * (1.0 - h * 0.72));
  float magentaBand = smoothstep(0.0, 0.16, h) * (1.0 - smoothstep(0.14, 0.62, h));
  color += vec3(0.95, 0.18, 0.46) * twilight * magentaBand * (0.38 + 0.62 * toSun);
  float antiSun = max(-cosSun, 0.0);
  color += vec3(0.72, 0.24, 0.42) * twilight * pow(antiSun, 1.8) * smoothstep(0.0, 0.08, h) *
           (1.0 - smoothstep(0.08, 0.32, h)) * 0.55;
  color += ubo.sunRadiance.rgb * (0.020 * pow(toSun, 18.0) + 0.065 * pow(toSun, 450.0)); // halo

  if (withDiscs) {
    color += ubo.sunRadiance.rgb * 50.0 * smoothstep(0.99994, 0.99997, cosSun);
    float moonUp = smoothstep(-0.05, 0.05, -ubo.moonDirection.y);
    float cosMoon = dot(dir, ubo.moonDirection.xyz);
    color += vec3(0.78, 0.84, 0.95) * 0.95 * moonUp * smoothstep(0.99990, 0.99994, cosMoon);
    float stars = ubo.skyHorizon.w * smoothstep(0.0, 0.15, up);
    if (stars > 0.0) {
      vec3 p = dir * 350.0;
      vec3 cell = floor(p);
      float r = hash13(cell);
      if (r > 0.997) {
        float d = length(p - cell - 0.5);
        float twinkle = 0.75 + 0.25 * sin(ubo.time * (2.0 + 6.0 * fract(r * 97.0)) + r * 50.0);
        color += vec3(0.9, 0.95, 1.0) * 0.42 * stars * twinkle * smoothstep(0.45, 0.0, d) * fract(r * 1000.0);
      }
    }
  }
  // Lightning lights up the whole overcast sky for a moment (also reaches the SH ambient).
  color += vec3(0.78, 0.84, 1.0) * ubo.weatherParams.z * 0.06;
  return color;
}

// --- Volumetric cloud layer (-Y is up; world top is y = 0, sea level is y = 156).
// Sits ~130-250 blocks above the highest mountain peaks so peaks stay clear while flying still
// has rich 3D parallax (and creative flight can rise up into/above the clouds).
const float CLOUD_BOTTOM_Y = -110.0;
const float CLOUD_TOP_Y = -230.0;
const float CLOUD_MID_Y = 0.5 * (CLOUD_BOTTOM_Y + CLOUD_TOP_Y);

vec2 cloudWind() { return vec2(4.2, 1.6) * (ubo.time * ubo.cloudParams.z); }

// Interleaved Gradient Noise (Jimenez 2014): static spatial jitter eliminates raymarch step
// slicing without introducing temporal flicker under DLSS-SR/RR or raster.
float cloudIgn(vec2 pixel) {
  return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

// Base 2D cumulus coverage 0..1 at world xz (shared by volumetric clouds and cloud shadows).
float cloudCoverageAt(vec2 xz) {
  float coverage = ubo.cloudParams.y;
  if (coverage <= 0.001)
    return 0.0;
  vec2 p = (xz - cloudWind()) * 0.00155;
  // Fast 1-octave domain warp bends cloud banks into organic shapes.
  vec2 warp = vec2(noise2(p * 0.7 + vec2(3.1, 7.4)), noise2(p * 0.7 + vec2(19.2, 11.8))) - 0.5;
  vec2 q = p + warp * 0.55;
  float n = 0.54 * noise2(q);
  q = CLOUD_ROT * q * 2.07 + vec2(17.3, 31.7);
  n += 0.30 * noise2(q);
  q = CLOUD_ROT * q * 2.09 + vec2(9.1, 23.5);
  n += 0.16 * noise2(q);
  float lo = mix(0.80, 0.25, coverage);
  float hi = mix(0.96, 0.58, coverage);
  return smoothstep(lo, hi, n);
}

// Macro vertical profile inside the cloud slab (cheap 2D-only, used for early-out and distant shadow).
float cloudMacroDensity(vec3 p, out float h, out float cov) {
  h = (CLOUD_BOTTOM_Y - p.y) / (CLOUD_BOTTOM_Y - CLOUD_TOP_Y); // 0 bottom .. 1 top
  if (h <= 0.0 || h >= 1.0) {
    cov = 0.0;
    return 0.0;
  }
  cov = cloudCoverageAt(p.xz);
  if (cov <= 0.001)
    return 0.0;
  float bottomFade = smoothstep(0.0, 0.22, h);
  float topHeight = mix(0.30, 1.0, pow(cov, 0.52));
  float topFade = smoothstep(topHeight, topHeight * 0.28, h);
  return cov * bottomFade * topFade;
}

// 3D volumetric cloud density 0..1 at world point `p` inside [CLOUD_TOP_Y, CLOUD_BOTTOM_Y].
// `detailed` uses 3-octave ridged erosion for primary rays; shadow steps use 1 octave for speed.
float cloudDensity(vec3 p, bool detailed) {
  float h, cov;
  float shape = cloudMacroDensity(p, h, cov);
  if (shape <= 0.01)
    return 0.0;

  // 3D ridged erosion carves sculptural cauliflower puffs across both undersides and tops.
  vec3 q = p;
  q.xz -= cloudWind() * 1.15;
  vec3 sp = q * vec3(0.017, 0.022, 0.017);
  float detail;
  if (detailed) {
    detail = cloudRidge3(sp);
  } else {
    float s = clamp((noise3(sp) - 0.5) * 2.8, -1.0, 1.0);
    detail = (1.0 - abs(s)) * 0.80;
  }
  float d = shape - detail * mix(0.38, 0.64, h) * (1.0 - 0.22 * cov);
  return clamp(d * 2.4, 0.0, 1.0);
}

float henyeyGreenstein(float cosTheta, float g) {
  float g2 = g * g;
  return (1.0 - g2) / (4.0 * 3.14159265 * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4), 1.5));
}

// Volumetric march through the cloud slab. `jitter` in [0, 1) offsets the ray start to eliminate
// grazing-angle step slicing. Returns vec4(inScatteredLight, transmittance); `cloudT` is the
// distance along the ray of what it saw (weighted by contribution; 0 if nothing), for motion vectors.
vec4 marchClouds(vec3 origin, vec3 dir, int steps, float jitter, out float cloudT) {
  cloudT = 0.0;
  if (ubo.cloudParams.x < 0.5 || ubo.cloudParams.y <= 0.001)
    return vec4(0.0, 0.0, 0.0, 1.0);

  bool inside = origin.y <= CLOUD_BOTTOM_Y && origin.y >= CLOUD_TOP_Y;
  float tMin = 0.0, tMax = 0.0;
  if (abs(dir.y) < 1e-4) {
    if (!inside)
      return vec4(0.0, 0.0, 0.0, 1.0);
    tMin = 0.0;
    tMax = 820.0;
  } else {
    float tA = (CLOUD_BOTTOM_Y - origin.y) / dir.y;
    float tB = (CLOUD_TOP_Y - origin.y) / dir.y;
    tMin = max(min(tA, tB), 0.0);
    tMax = max(tA, tB);
    if (tMax <= 0.0 || tMin > 5000.0)
      return vec4(0.0, 0.0, 0.0, 1.0);
    tMax = min(tMax, tMin + 820.0);
    tMax = min(tMax, 5600.0);
  }

  // Smooth aerial perspective towards the horizon so clouds dissolve into the sky haze cleanly.
  float distFade = exp(-tMin * 0.00032);
  float angleFade = inside ? 1.0 : smoothstep(0.025, 0.16, abs(dir.y));
  float vis = distFade * angleFade;
  if (vis < 0.01)
    return vec4(0.0, 0.0, 0.0, 1.0);

  vec3 toLight = ubo.lightDirection.xyz;
  vec3 lightRad = ubo.lightRadiance.rgb;
  float cosTheta = dot(dir, toLight);
  // Dual-lobe phase: crisp forward silver lining near the sun + soft isotropic backscatter.
  float phase = mix(henyeyGreenstein(cosTheta, 0.72) * 1.45, henyeyGreenstein(cosTheta, -0.22), 0.52) * 4.0 * 3.14159265;
  phase = clamp(phase, 0.55, 4.5);

  // Ambient sky illumination: crisp sky ambient on tops, cool ground/horizon bounce on bellies,
  // plus vivid fiery coral-orange/rose underlighting at sunrise & sunset.
  float twilight = ubo.sunsetGlow.w;
  vec3 ambTop = ubo.skyZenith.rgb * 0.44 + ubo.skyHorizon.rgb * 0.58 + vec3(0.55, 0.14, 0.36) * twilight * 0.22;
  vec3 ambBottom = ubo.skyHorizon.rgb * 0.36 + ubo.ambientDown.rgb * 0.52 + ubo.sunsetGlow.rgb * 1.15 +
                   vec3(0.95, 0.20, 0.42) * twilight * 0.38;
  vec3 sunColor = lightRad * 1.15 + ubo.sunsetGlow.rgb * 1.15;

  float dt = (tMax - tMin) / float(steps);
  float transmittance = 1.0;
  vec3 scattered = vec3(0.0);
  float t = tMin + jitter * dt;
  float weightedT = 0.0, weight = 0.0;

  for (int i = 0; i < steps; i++) {
    vec3 p = origin + dir * t;
    float d = cloudDensity(p, true);
    if (d > 0.002) {
      // 2-step self-shadowing: near sample captures local puff shadows, far sample uses cheap 2D macro density.
      float hFar, covFar;
      float lightDepth = cloudDensity(p + toLight * 18.0, false) * 26.0 +
                         cloudMacroDensity(p + toLight * 62.0, hFar, covFar) * 68.0;

      // Dual-octave Beer approximation: bright sunlit cauliflower tops + luminous multi-scattered interior.
      float directAtten = max(exp(-lightDepth * 0.062), 0.34 * exp(-lightDepth * 0.014));
      // Subtle sugar-powder shading darkens crevices facing away from the sun for stronger 3D volume.
      float powder = mix(1.0, 1.0 - 0.42 * exp(-d * 4.5), smoothstep(-0.2, 0.7, -cosTheta));
      float h = clamp((CLOUD_BOTTOM_Y - p.y) / (CLOUD_BOTTOM_Y - CLOUD_TOP_Y), 0.0, 1.0);
      vec3 ambient = mix(ambBottom, ambTop, smoothstep(0.0, 0.85, h)) * mix(0.60, 1.0, exp(-lightDepth * 0.014));
      vec3 lit = sunColor * directAtten * powder * phase + ambient;
      // Storm clouds: dark, heavy undersides; lightning glows inside them around the flash.
      lit *= mix(1.0, 0.38, ubo.weatherParams.y);
      if (ubo.weatherParams.z > 0.0) {
        float flashDist = length(p - ubo.lightningFlash.xyz) / max(ubo.lightningFlash.w, 1.0);
        lit += vec3(0.78, 0.84, 1.0) * ubo.weatherParams.z * (2.6 * exp(-flashDist * 2.2) + 0.12);
      }

      float stepT = exp(-d * dt * 0.032 * (1.0 + 1.2 * ubo.weatherParams.y));
      scattered += transmittance * (1.0 - stepT) * lit;
      weightedT += transmittance * (1.0 - stepT) * t;
      weight += transmittance * (1.0 - stepT);
      transmittance *= stepT;
      if (transmittance < 0.015) {
        transmittance = 0.0;
        break;
      }
    }
    t += dt;
  }

  cloudT = weight > 0.0 ? weightedT / weight : 0.0;
  return vec4(scattered * vis, mix(1.0, transmittance, vis));
}

vec4 marchClouds(vec3 origin, vec3 dir, int steps, float jitter) {
  float cloudT;
  return marchClouds(origin, dir, steps, jitter, cloudT);
}

// Screen motion (uv now - last frame, jitter-free) of the cloud seen at distance `cloudT` along
// `dir`: it drifts with the wind and has parallax, unlike the sky behind it (camera rotation only).
// Without this DLSS-RR rejects/smears cloud history (flicker, streaky edges).
vec2 cloudMotion(vec3 origin, vec3 dir, float cloudT, vec2 curUnjitteredNdc) {
  vec2 windDelta = vec2(4.2, 1.6) * (ubo.cloudParams.z * ubo.dlssParams.y);
  vec3 previous = origin + dir * cloudT - vec3(windDelta.x, 0.0, windDelta.y);
  vec4 prevClip = ubo.previousViewProjection * vec4(previous, 1.0);
  if (prevClip.w <= 1e-4)
    return vec2(0.0);
  return (curUnjitteredNdc - prevClip.xy / prevClip.w) * 0.5;
}

// Sky + volumetric clouds composited cleanly (clouds occlude sun/moon discs and stars behind them).
vec3 skyWithClouds(vec3 origin, vec3 dir, bool withDiscs, int steps, float jitter, out float cloudOpacity,
                   out float cloudT) {
  vec3 bg = skyRadiance(dir, withDiscs);
  vec4 c = marchClouds(origin, dir, steps, jitter, cloudT);
  cloudOpacity = 1.0 - c.a;
  return bg * c.a + c.rgb;
}

vec3 skyWithClouds(vec3 origin, vec3 dir, bool withDiscs, int steps, float jitter) {
  float cloudOpacity, cloudT;
  return skyWithClouds(origin, dir, withDiscs, steps, jitter, cloudOpacity, cloudT);
}

vec3 skyWithClouds(vec3 origin, vec3 dir, bool withDiscs, vec2 pixel) {
  return skyWithClouds(origin, dir, withDiscs, 28, cloudIgn(pixel));
}

vec3 skyWithClouds(vec3 origin, vec3 dir, bool withDiscs, int steps) {
  return skyWithClouds(origin, dir, withDiscs, steps, 0.5);
}

vec3 skyWithClouds(vec3 origin, vec3 dir, bool withDiscs) {
  return skyWithClouds(origin, dir, withDiscs, 28, 0.5);
}

// Drifting cloud shadow multiplier (0.14..1.0) on direct sun/moon light at `worldPos`.
float cloudShadowFactor(vec3 worldPos, vec3 toLight) {
  if (ubo.cloudParams.x < 0.5 || ubo.cloudParams.w <= 0.001 || ubo.cloudParams.y <= 0.001)
    return 1.0;
  if (toLight.y >= -0.03 || worldPos.y < CLOUD_TOP_Y)
    return 1.0;
  float t = (CLOUD_MID_Y - worldPos.y) / toLight.y;
  float cov = cloudCoverageAt(worldPos.xz + toLight.xz * t);
  // Sharpen coverage slightly so dense cumulus clouds cast clearly readable moving shadows on terrain & water.
  float density = pow(clamp(cov, 0.0, 1.0), 0.65);
  float sunFade = smoothstep(0.03, 0.20, -toLight.y);
  return 1.0 - density * 0.86 * ubo.cloudParams.w * sunFade;
}
