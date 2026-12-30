#version 450
#extension GL_GOOGLE_include_directive : require

// downsample.frag with the GPU's bilinear filter: the same five reads, one
// fetch each instead of four.

#include "sampling.glsl"

layout(set = 2, binding = 0) uniform sampler2D src;
layout(set = 3, binding = 0) uniform Pass {
  vec4 rect;
};
layout(location = 0) out vec4 out_colour;
#ifdef GEOW2_PAIR
// Both layers' chains in one pass: the second into colour output 1.
layout(set = 2, binding = 1) uniform sampler2D src2;
layout(location = 1) out vec4 out_colour2;
#endif

vec4 down(sampler2D s, vec2 uv) {
  const vec2 px = 1.0 / vec2(textureSize(s, 0));
  vec4 r = sample_hw(s, uv + vec2(-1.0, -1.0) * px) + sample_hw(s, uv + vec2(-1.0, 1.0) * px);
  r = r + sample_hw(s, uv + vec2(1.0, -1.0) * px);
  r = r + sample_hw(s, uv + vec2(1.0, 1.0) * px);
  r = r + sample_hw(s, uv);
  return r * 0.2;
}

void main() {
  const vec2 uv = pass_uv(rect);
  out_colour = down(src, uv);
#ifdef GEOW2_PAIR
  out_colour2 = down(src2, uv);
#endif
}
