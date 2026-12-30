#version 450
#extension GL_GOOGLE_include_directive : require

// combine.frag with the GPU's bilinear filter.

#include "sampling.glsl"

layout(set = 2, binding = 0) uniform sampler2D level0;
layout(set = 2, binding = 1) uniform sampler2D level1;
layout(set = 2, binding = 2) uniform sampler2D level2;
layout(set = 2, binding = 3) uniform sampler2D level3;
layout(set = 2, binding = 4) uniform sampler2D level4;
layout(set = 3, binding = 0) uniform Pass {
  vec4 rect;
  vec4 c0;
  vec4 c1;
};
layout(location = 0) out vec4 out_colour;
#ifdef GEOW2_PAIR
layout(set = 2, binding = 5) uniform sampler2D level0b;
layout(set = 2, binding = 6) uniform sampler2D level1b;
layout(set = 2, binding = 7) uniform sampler2D level2b;
layout(set = 2, binding = 8) uniform sampler2D level3b;
layout(set = 2, binding = 9) uniform sampler2D level4b;
layout(location = 1) out vec4 out_colour2;
#endif

vec4 combine(sampler2D l0, sampler2D l1, sampler2D l2, sampler2D l3, sampler2D l4, vec2 uv) {
  vec4 r = sample_hw(l4, uv) * c1.y;
  r = sample_hw(l3, uv) * c1.x + r;
  r = sample_hw(l2, uv) * c0.z + r;
  r = sample_hw(l1, uv) * c0.y + r;
  return sample_hw(l0, uv) * c0.x + r;
}

void main() {
  const vec2 uv = pass_uv(rect);
  out_colour = combine(level0, level1, level2, level3, level4, uv);
#ifdef GEOW2_PAIR
  out_colour2 = combine(level0b, level1b, level2b, level3b, level4b, uv);
#endif
}
