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
}
push;

// Narkowicz's ACES filmic fit.
vec3 aces(vec3 x) { return clamp(x * (2.51 * x + 0.03) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0); }

void main() {
  vec3 color = texture(hdr, fragUv).rgb;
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
