#version 450
#extension GL_GOOGLE_include_directive : require

// blur.frag with neighbouring taps merged: a bilinear read between texels
// k and k+1, at the offset their weights set, gives w_k a + w_k+1 b in one
// fetch. The weights (all >= 0) and offsets come from renderer.cpp; pairs
// whose weight is negligible are left out (`count`).

#include "sampling.glsl"

layout(set = 2, binding = 0) uniform sampler2D src;
layout(set = 3, binding = 0) uniform Pass {
  vec4 rect;
  vec4 axis;     // (1, 0) or (0, 1); z the centre's weight, w the number of taps
  vec4 taps[2];  // (offset, weight) pairs
};
layout(location = 0) out vec4 out_colour;
#ifdef GEOW2_PAIR
layout(set = 2, binding = 1) uniform sampler2D src2;
layout(location = 1) out vec4 out_colour2;
#endif

vec4 blur(sampler2D s, vec2 uv) {
  const vec2 step = axis.xy / vec2(textureSize(s, 0));
  vec4 r = sample_hw(s, uv) * axis.z;
  const int count = int(axis.w);
  for (int k = 0; k < count; ++k) {
    const vec2 t = (k & 1) == 0 ? taps[k >> 1].xy : taps[k >> 1].zw;
    r = (sample_hw(s, uv - step * t.x) + sample_hw(s, uv + step * t.x)) * t.y + r;
  }
  return r;
}

void main() {
  const vec2 uv = pass_uv(rect);
  out_colour = blur(src, uv);
#ifdef GEOW2_PAIR
  out_colour2 = blur(src2, uv);
#endif
}
