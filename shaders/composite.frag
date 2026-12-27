#version 450

// HDR -> display: bloom, exposure, ACES tonemap. The swapchain is sRGB, so output stays linear.
layout(location = 0) in vec2 fragUv;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D hdr;
layout(set = 0, binding = 1) uniform sampler2D bloom;
layout(std430, set = 0, binding = 2) readonly buffer Exposure {
  float adaptedLuminance;
  float exposure;
};

layout(push_constant) uniform Push {
  float bloomStrength;
  float bloomLevels;
  int debugView; // != 0: show the HDR value as is
  int upscale;   // != 0: the HDR image is smaller than the screen
}
push;

// Catmull-Rom upscaling in 9 bilinear taps (sharper than bilinear), clamped to the four nearest
// texels so bright edges don't ring.
vec3 upscaleHdr(vec2 uv) {
  vec2 size = vec2(textureSize(hdr, 0));
  vec2 p = uv * size;
  vec2 c = floor(p - 0.5) + 0.5;
  vec2 f = p - c;
  vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
  vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
  vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
  vec2 w3 = f * f * (-0.5 + 0.5 * f);
  vec2 w12 = w1 + w2;
  vec2 t0 = (c - 1.0) / size, t12 = (c + w2 / w12) / size, t3 = (c + 2.0) / size;
  vec3 sum = (textureLod(hdr, vec2(t0.x, t0.y), 0.0).rgb * w0.x + textureLod(hdr, vec2(t12.x, t0.y), 0.0).rgb * w12.x +
              textureLod(hdr, vec2(t3.x, t0.y), 0.0).rgb * w3.x) * w0.y +
             (textureLod(hdr, vec2(t0.x, t12.y), 0.0).rgb * w0.x + textureLod(hdr, vec2(t12.x, t12.y), 0.0).rgb * w12.x +
              textureLod(hdr, vec2(t3.x, t12.y), 0.0).rgb * w3.x) * w12.y +
             (textureLod(hdr, vec2(t0.x, t3.y), 0.0).rgb * w0.x + textureLod(hdr, vec2(t12.x, t3.y), 0.0).rgb * w12.x +
              textureLod(hdr, vec2(t3.x, t3.y), 0.0).rgb * w3.x) * w3.y;
  vec4 r = textureGather(hdr, uv, 0), g = textureGather(hdr, uv, 1), b = textureGather(hdr, uv, 2);
  vec3 lo = vec3(min(min(r.x, r.y), min(r.z, r.w)), min(min(g.x, g.y), min(g.z, g.w)), min(min(b.x, b.y), min(b.z, b.w)));
  vec3 hi = vec3(max(max(r.x, r.y), max(r.z, r.w)), max(max(g.x, g.y), max(g.z, g.w)), max(max(b.x, b.y), max(b.z, b.w)));
  return clamp(sum, lo, hi);
}

// Narkowicz's ACES filmic fit.
vec3 aces(vec3 x) { return clamp(x * (2.51 * x + 0.03) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0); }

void main() {
  vec3 color = push.upscale != 0 ? upscaleHdr(fragUv) : texture(hdr, fragUv).rgb;
  if (push.debugView != 0) {
    outColor = vec4(color, 1.0);
    return;
  }
  vec3 glow = texture(bloom, fragUv).rgb / push.bloomLevels;
  color = mix(color, glow, push.bloomStrength);
  color = aces(color * exposure);
  // Dither (about half a step of 8-bit sRGB in the darks) against banding in the sky.
  float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
  color += (noise - 0.5) / 255.0 * (color * 2.0 + 0.02);
  outColor = vec4(max(color, 0.0), 1.0);
}
