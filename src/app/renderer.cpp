#include "app/renderer.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <string_view>

#include "data/tga.h"
#include "extract/bytes.h"
#include "game/bloom_weights.h"
#include "game/fused.h"
#include "app/profile.h"

namespace fs = std::filesystem;

#define GEOW2_GL_DEFINE(f) decltype(geow2_##f) geow2_##f = nullptr;
GEOW2_GL_FUNCTIONS(GEOW2_GL_DEFINE)
#undef GEOW2_GL_DEFINE


namespace geow2 {
namespace {

constexpr float kAspect = 1.77777779f;  // dat_82002DB0

// The back buffer of the original is 1280 x 720, or 1920 x 1080 on a
// high-definition output (sub_8205D538); in that mode the bloom chain
// starts with one more halving step (sub_82064640, flag dat_821A1D68).
constexpr uint32_t kStandardHeight = 720;

// The light map's size (dat_821825FC, dat_82182600).
constexpr uint32_t kLightW = 150, kLightH = 100;

// The shaders' sources (src/app/shaders, built in by CMake).
const std::map<std::string_view, std::string_view> kShaders = {
#include "shaders.inc"
};

void replace_all(std::string& s, std::string_view from, std::string_view to) {
  for (size_t i = s.find(from); i != std::string::npos; i = s.find(from, i + to.size())) s.replace(i, from.size(), to);
}

// The Vulkan GLSL as GLSL 4.30: SDL GPU's resource sets become GL
// bindings (vertex uniforms at block 0, fragment uniforms at 1, samplers
// at their unit). The clip space is SDL's (y up, D3D's), which
// glClipControl(GL_UPPER_LEFT) gives: textures hold the picture top row
// first and gl_FragCoord counts rows from the top. `screen`: the window's
// framebuffer, whose rows run bottom up; its gl_FragCoord is turned over
// so that the pass reads the same.
// hw: 1 the GPU's filter (GEOW2_HW), 2 that and both bloom chains at once (GEOW2_PAIR).
std::string gl_source(std::string_view name, bool screen, int hw) {
  std::string s(kShaders.at(name));
  replace_all(s, "#version 450",
              std::string(screen ? "#version 430 core\nlayout(origin_upper_left) in vec4 gl_FragCoord;" : "#version 430 core") +
                  (hw ? "\n#define GEOW2_HW 1" : "") + (hw == 2 ? "\n#define GEOW2_PAIR 1" : ""));
  replace_all(s, "#extension GL_GOOGLE_include_directive : require", "");
  replace_all(s, "#include \"sampling.glsl\"", kShaders.at("sampling.glsl"));
  replace_all(s, "layout(set = 1, binding = 0) uniform", "layout(std140, binding = 0) uniform");
  replace_all(s, "layout(set = 3, binding = 0) uniform", "layout(std140, binding = 1) uniform");
  replace_all(s, "layout(set = 2, binding = ", "layout(binding = ");
  replace_all(s, "gl_VertexIndex", "gl_VertexID");
  replace_all(s, "gl_InstanceIndex", "gl_InstanceID");
  return s;
}

GLuint compile(std::string_view name, GLenum stage, bool screen, int hw = 0) {
  const std::string src = gl_source(name, screen, hw);
  const char* p = src.c_str();
  const GLuint s = glCreateShader(stage);
  glShaderSource(s, 1, &p, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[2048];
    glGetShaderInfoLog(s, sizeof(log), nullptr, log);
    SDL_Log("shader %.*s: %s", int(name.size()), name.data(), log);
    glDeleteShader(s);
    return 0;
  }
  return s;
}

// sub_82064640 halves with an arithmetic shift and keeps at least 1.
uint32_t half(uint32_t v) { return v >> 1 ? v >> 1 : 1; }

struct Rect {
  float x, y, w, h;
};

Rect full(uint32_t w, uint32_t h) { return {0.0f, 0.0f, float(w), float(h)}; }

GLuint make_texture(GLenum format, uint32_t w, uint32_t h, GLenum data_format, GLenum type, const void* data) {
  GLuint t = 0;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexStorage2D(GL_TEXTURE_2D, 1, format, GLsizei(w), GLsizei(h));
  if (data) {
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLsizei(w), GLsizei(h), data_format, type, data);
  }
  return t;
}

}  // namespace

bool gl_load() {
  bool ok = true;
#define GEOW2_GL_LOAD(f)                                                          \
  geow2_##f = reinterpret_cast<decltype(geow2_##f)>(SDL_GL_GetProcAddress(#f)); \
  if (!geow2_##f) {                                                               \
    SDL_Log("no %s in this OpenGL", #f);                                          \
    ok = false;                                                                   \
  }
  GEOW2_GL_FUNCTIONS(GEOW2_GL_LOAD)
#undef GEOW2_GL_LOAD
  return ok;
}

Renderer::Pipeline Renderer::make_pipeline(const char* vs, const char* fs, Blend blend, GLsizei stride,
                                           std::initializer_list<Attr> attrs, bool per_instance, bool screen,
                                           int hw) {
  Pipeline p;
  p.blend = blend;
  p.stride = stride;
  const GLuint v = compile(vs, GL_VERTEX_SHADER, false), f = compile(fs, GL_FRAGMENT_SHADER, screen, hw);
  if (!v || !f) return p;
  const GLuint prog = glCreateProgram();
  glAttachShader(prog, v);
  glAttachShader(prog, f);
  glLinkProgram(prog);
  glDeleteShader(v);
  glDeleteShader(f);
  GLint ok = 0;
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[2048];
    glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
    SDL_Log("program %s + %s: %s", vs, fs, log);
    glDeleteProgram(prog);
    return p;
  }
  programs_.push_back(prog);
  p.prog = prog;
  glGenVertexArrays(1, &p.vao);
  glBindVertexArray(p.vao);
  GLuint i = 0;
  for (const Attr& a : attrs) {
    glEnableVertexAttribArray(i);
    glVertexAttribFormat(i, a.size, GL_FLOAT, GL_FALSE, a.offset);
    glVertexAttribBinding(i, 0);
    ++i;
  }
  if (per_instance) glVertexBindingDivisor(0, 1);
  return p;
}

void Renderer::bind(const Pipeline& p, const Buffer* vertices) {
  glUseProgram(p.prog);
  glBindVertexArray(p.vao);
  if (vertices && vertices->buf) glBindVertexBuffer(0, vertices->buf, vertices->offset, p.stride);
  switch (p.blend) {
    case Blend::kNone:
      glDisable(GL_BLEND);
      break;
    case Blend::kAdd:
      // Blend 0x1010101 (sub_820679A8): ONE + ONE for colour and alpha.
      glEnable(GL_BLEND);
      glBlendEquation(GL_FUNC_ADD);
      glBlendFunc(GL_ONE, GL_ONE);
      break;
    case Blend::kMin:
      // Blend 0x1000741 (sub_82067A08): colour ONE, MIN, INV_SRC_ALPHA (the
      // factors do not apply to MIN); alpha ZERO + ONE (kept).
      glEnable(GL_BLEND);
      glBlendEquationSeparate(GL_MIN, GL_FUNC_ADD);
      glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
      break;
  }
}

void Renderer::textures(std::initializer_list<GLuint> t, GLuint sampler) { textures(t.begin(), t.size(), sampler); }

void Renderer::textures(const GLuint* t, size_t n, GLuint sampler) {
  GLuint unit = 0;
  for (const GLuint* p = t; p != t + n; ++p) {
    const GLuint tex = *p;
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, tex);
    glBindSampler(unit, sampler ? sampler : sampler_);
    ++unit;
  }
}

// SDL_Push*UniformData: the data stays for the draws after it. A fresh
// store each time (orphaning), so draws already made keep theirs.
void Renderer::uniforms(int stage, const void* data, uint32_t size) {
  if (use_ring_) {
    const GLintptr at = uniform_ring_.put(data, size);
    if (at >= 0) {
      glBindBufferRange(GL_UNIFORM_BUFFER, GLuint(stage), uniform_ring_.buf, at, size);
      return;
    }
  }
  glBindBuffer(GL_UNIFORM_BUFFER, ubo_[stage]);
  glBufferData(GL_UNIFORM_BUFFER, size, data, GL_STREAM_DRAW);
  glBindBufferBase(GL_UNIFORM_BUFFER, GLuint(stage), ubo_[stage]);
}

void Renderer::indexed(GLuint indices, GLenum type, uint32_t count, uint32_t first, int32_t base_vertex) {
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
  const size_t bytes = type == GL_UNSIGNED_SHORT ? 2 : 4;
  glDrawElementsBaseVertex(GL_TRIANGLES, GLsizei(count), type, reinterpret_cast<const void*>(first * bytes),
                           base_vertex);
}

void Renderer::begin(const Target& t, bool clear) {
  glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
  glViewport(0, 0, GLsizei(t.w), GLsizei(t.h));
  if (clear) {
    const float zero[4] = {0, 0, 0, 0};
    glClearBufferfv(GL_COLOR, 0, zero);
  }
}

bool Renderer::init() {
  // SDL GPU's conventions (see gl_source); no depth, no culling.
  glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_SCISSOR_TEST);
  glGenBuffers(2, ubo_);
  if (const char* e = std::getenv("GEOW2_RING")) use_ring_ = std::atoi(e) != 0;
  if (use_ring_) {
    GLint align = 256;
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &align);
    vertex_ring_.init(8u << 20, 16);
    uniform_ring_.init(1u << 20, uint32_t(std::max(align, 16)));
  }
  SDL_Log("streaming: %s", use_ring_ ? "ring buffers" : "a fresh store per upload");

  const auto F = Blend::kNone, A = Blend::kAdd;
  const GLsizei L = sizeof(LineVertex), G = sizeof(GridVertex);
  body_ = make_pipeline("line.vert", "line_body.frag", A, L, {{4, 0}, {4, 16}});
  caps_ = make_pipeline("line.vert", "line_cap.frag", A, L, {{4, 0}, {4, 16}});
  // The UI's line presets 0x821B45B0 / 0x821B45BC: the same pixel shaders.
  ui_body_ = make_pipeline("ui_line.vert", "line_body.frag", A, L, {{4, 0}, {4, 16}});
  ui_caps_ = make_pipeline("ui_line.vert", "line_cap.frag", A, L, {{4, 0}, {4, 16}});
  // The panel fill (preset 0x821B467C) and the sprites (0x821B46D0 bent,
  // 0x821B46DC flat; ONE + ONE).
  ui_fill_ = make_pipeline("ui_line.vert", "ui_fill.frag", Blend::kMin, L, {{4, 0}, {4, 16}});
  ui_sprite_ = make_pipeline("ui_sprite.vert", "ui_sprite.frag", A, L, {{4, 0}, {4, 16}});
  ui_sprite_flat_ = make_pipeline("ui_sprite_flat.vert", "ui_sprite.frag", A, L, {{4, 0}, {4, 16}});
  grid_ = make_pipeline("grid.vert", "grid.frag", A, G, {{3, 0}, {2, 20}});
  warp_ = make_pipeline("light_warp.vert", "light_warp.frag", F, G, {{2, 0}, {2, 12}});
  sprites_ = make_pipeline("light_sprite.vert", "light_sprite.frag", A, sizeof(LightVertex), {{2, 0}, {2, 8}, {3, 16}});
  stars_ = make_pipeline("star.vert", "star.frag", A, sizeof(StarVertex), {{3, 0}, {3, 12}}, true);
  particles_ = make_pipeline("line.vert", "particle.frag", A, L, {{4, 0}, {4, 16}});
  walls_ = make_pipeline("wall.vert", "wall.frag", A, G, {{3, 0}, {2, 12}, {1, 24}});
  // The grid and walls reading the light map through the GPU's filter.
  grid_hw_ = make_pipeline("grid.vert", "grid.frag", A, G, {{3, 0}, {2, 20}}, false, false, true);
  walls_hw_ = make_pipeline("wall.vert", "wall.frag", A, G, {{3, 0}, {2, 12}, {1, 24}}, false, false, true);
  downsample_ = make_pipeline("fullscreen.vert", "downsample.frag", F, 0, {});
  blur_ = make_pipeline("fullscreen.vert", "blur.frag", F, 0, {});
  combine_ = make_pipeline("fullscreen.vert", "combine.frag", F, 0, {});
  light_combine_ = make_pipeline("fullscreen.vert", "light_combine.frag", F, 0, {});
  feedback_ = make_pipeline("fullscreen.vert", "light_feedback.frag", F, 0, {});
  downsample_hw_ = make_pipeline("fullscreen.vert", "downsample_hw.frag", F, 0, {});
  blur_hw_ = make_pipeline("fullscreen.vert", "blur_hw.frag", F, 0, {});
  combine_hw_ = make_pipeline("fullscreen.vert", "combine_hw.frag", F, 0, {});
  downsample_pair_ = make_pipeline("fullscreen.vert", "downsample_hw.frag", F, 0, {}, false, false, 2);
  blur_pair_ = make_pipeline("fullscreen.vert", "blur_hw.frag", F, 0, {}, false, false, 2);
  combine_pair_ = make_pipeline("fullscreen.vert", "combine_hw.frag", F, 0, {}, false, false, 2);
  if (const char* e = std::getenv("GEOW2_EXACT")) exact_ = exact_forced_ = std::atoi(e) != 0;
  if (const char* e = std::getenv("GEOW2_PAIR")) pair_bloom_ = std::atoi(e) != 0;
  composite_ = make_pipeline("fullscreen.vert", "composite.frag", F, 0, {});
  composite_screen_ = make_pipeline("fullscreen.vert", "composite.frag", F, 0, {}, false, true);
  composite_hw_ = make_pipeline("fullscreen.vert", "composite.frag", F, 0, {}, false, false, true);
  composite_screen_hw_ = make_pipeline("fullscreen.vert", "composite.frag", F, 0, {}, false, true, true);
  for (const Pipeline* p : {&body_, &caps_, &ui_body_, &ui_caps_, &ui_fill_, &ui_sprite_, &ui_sprite_flat_, &grid_, &warp_,
                            &sprites_, &stars_, &particles_, &walls_, &downsample_, &blur_, &combine_, &light_combine_,
                            &feedback_, &downsample_hw_, &blur_hw_, &combine_hw_, &composite_, &composite_screen_,
                            &grid_hw_, &walls_hw_, &composite_hw_, &composite_screen_hw_, &downsample_pair_, &blur_pair_, &combine_pair_})
    if (!p->prog) return false;

  glGenSamplers(1, &sampler_);
  glGenSamplers(1, &sprite_sampler_);
  glGenSamplers(1, &bloom_sampler_);
  const float black[4] = {0, 0, 0, 0};
  glSamplerParameteri(bloom_sampler_, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glSamplerParameteri(bloom_sampler_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glSamplerParameteri(bloom_sampler_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
  glSamplerParameteri(bloom_sampler_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
  glSamplerParameterfv(bloom_sampler_, GL_TEXTURE_BORDER_COLOR, black);
  for (GLuint s : {sampler_, sprite_sampler_}) {
    const GLint filter = s == sampler_ ? GL_NEAREST : GL_LINEAR;
    glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, filter);
    glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, filter);
    glSamplerParameteri(s, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(s, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }

  // Static data: the sprite texture, the star sprite (sub_82075318: 3 x 3,
  // all zero but the middle texel, which is 0xFFFFFFFF) and the warp
  // mesh's quads as triangles.
  const std::vector<uint8_t> sprite = light_sprite_texture();
  sprite_ = make_texture(GL_R8, kLightSpriteSize, kLightSpriteSize, GL_RED, GL_UNSIGNED_BYTE, sprite.data());
  uint8_t star[3 * 3 * 4] = {};
  for (int c = 0; c < 4; ++c) star[(1 * 3 + 1) * 4 + c] = 0xFF;
  star_sprite_ = make_texture(GL_RGBA8, 3, 3, GL_RGBA, GL_UNSIGNED_BYTE, star);
  std::vector<uint16_t> tri;
  const std::vector<uint16_t> quads = grid_warp_indices();
  for (size_t q = 0; q + 3 < quads.size(); q += 4)
    for (int i : {0, 1, 2, 0, 2, 3}) tri.push_back(quads[q + size_t(i)]);
  warp_index_count_ = uint32_t(tri.size());
  glBindVertexArray(0);
  upload(warp_index_, GL_ELEMENT_ARRAY_BUFFER, tri.data(), uint32_t(tri.size() * sizeof(uint16_t)));

  light_ = make_target(kLightW, kLightH);
  light_warped_ = make_target(kLightW, kLightH);
  light_new_ = make_target(kLightW, kLightH);
  light_combined_ = make_target(kLightW, kLightH);
  make_chain(light_chain_, kLightW, kLightH, false);
  ready_ = true;
  return true;
}

void Renderer::load_ui_textures(const fs::path& dir) {
  static const char* kFiles[kTexAchievement0] = {"logo0.tga", "star.tga", "controller.tga", "retroatvi.tga",
                                                 "retrobizarre.tga"};
  for (int i = 0; i < kTexAchievement0; ++i) {
    std::optional<Image> img;
    try {
      img = decode_tga(read_file(dir / kFiles[i]));
    } catch (const std::exception&) {
    }
    if (!img) {
      SDL_Log("no UI texture %s", kFiles[i]);
      continue;
    }
    set_ui_texture(i, *img);
  }
}

void Renderer::set_ui_texture(int index, const Image& img) {
  if (index < 0 || index >= kUiTextureCount || img.width == 0 || img.height == 0) return;
  GLuint& slot = ui_textures_[size_t(index)];
  if (slot) glDeleteTextures(1, &slot);
  slot = make_texture(GL_RGBA8, img.width, img.height, GL_RGBA, GL_UNSIGNED_BYTE, img.rgba.data());
}

void Renderer::release() {
  if (!ready_) return;
  resize(0, 0);
  for (Target* t : {&light_, &light_warped_, &light_new_, &light_combined_}) free_target(*t);
  free_chain(light_chain_);
  for (GLuint p : programs_) glDeleteProgram(p);
  programs_.clear();
  for (const Pipeline* p : {&body_, &caps_, &ui_body_, &ui_caps_, &ui_fill_, &ui_sprite_, &ui_sprite_flat_, &grid_, &warp_,
                            &sprites_, &stars_, &particles_, &walls_, &downsample_, &blur_, &combine_, &light_combine_,
                            &feedback_, &downsample_hw_, &blur_hw_, &combine_hw_, &composite_, &composite_screen_,
                            &grid_hw_, &walls_hw_, &composite_hw_, &composite_screen_hw_, &downsample_pair_, &blur_pair_, &combine_pair_})
    glDeleteVertexArrays(1, &p->vao);
  glDeleteSamplers(1, &sampler_);
  glDeleteSamplers(1, &sprite_sampler_);
  glDeleteSamplers(1, &bloom_sampler_);
  glDeleteTextures(1, &sprite_);
  glDeleteTextures(1, &star_sprite_);
  glDeleteTextures(GLsizei(ui_textures_.size()), ui_textures_.data());
  ui_textures_ = {};
  for (Buffer* b : {&ui_fill_vertices_, &ui_sprite_vertices_, &icon_lines_, &lines_, &ui_lines_, &linger_lines_, &particle_vertices_, &grid_vertices_, &wall_vertices_, &warp_vertices_, &sprite_vertices_, &star_vertices_,
                    &quad_index_, &warp_index_})
    glDeleteBuffers(1, &b->own);
  glDeleteBuffers(2, ubo_);
  vertex_ring_.free();
  uniform_ring_.free();
  ready_ = false;
}

Renderer::Target Renderer::make_target(uint32_t w, uint32_t h) {
  Target t{make_texture(target_format_, w, h, 0, 0, nullptr), 0, w, h};
  glGenFramebuffers(1, &t.fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0);
  return t;
}

void Renderer::free_target(Target& t) {
  if (t.fbo) glDeleteFramebuffers(1, &t.fbo);
  if (t.pair) glDeleteFramebuffers(1, &t.pair);
  if (t.tex) glDeleteTextures(1, &t.tex);
  t = {};
}

void Renderer::make_chain(Chain& c, uint32_t w, uint32_t h, bool extra) {
  // Sizes as sub_82064640 derives them: (extra,) first, then each level.
  if (extra) {
    w = half(w);
    h = half(h);
    c.extra = make_target(w, h);
  }
  w = half(w);
  h = half(h);
  c.first = make_target(w, h);
  for (size_t i = 0; i < c.level.size(); ++i) {
    w = half(w);
    h = half(h);
    c.level[i] = make_target(w, h);
    c.temp[i] = make_target(w, h);
  }
}

// Each of a's targets also gets a framebuffer drawing into it and b's
// matching target at once (outputs 0 and 1), for the paired bloom.
void Renderer::make_pairs(Chain& a, Chain& b) {
  auto pair = [](Target& x, const Target& y) {
    if (!x.tex) return;
    glGenFramebuffers(1, &x.pair);
    glBindFramebuffer(GL_FRAMEBUFFER, x.pair);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, x.tex, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, y.tex, 0);
    const GLenum both[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    glDrawBuffers(2, both);
  };
  pair(a.extra, b.extra);
  pair(a.first, b.first);
  for (size_t i = 0; i < a.level.size(); ++i) {
    pair(a.level[i], b.level[i]);
    pair(a.temp[i], b.temp[i]);
  }
}

void Renderer::free_chain(Chain& c) {
  free_target(c.extra);
  free_target(c.first);
  for (Target& t : c.level) free_target(t);
  for (Target& t : c.temp) free_target(t);
}

void Renderer::resize(uint32_t w, uint32_t h) {
  if (w == width_ && h == height_) return;
  for (Target* t : {&layer_a_, &layer_b_}) free_target(*t);
  for (Chain* c : {&chain_a_, &chain_b_}) free_chain(*c);
  width_ = w;
  height_ = h;
  if (w == 0 || h == 0) return;
  // Layer targets at the picture size (sub_82065270).
  static const bool fp16 = [] {
    const char* e = std::getenv("GEOW2_FP16");
    return e && std::atoi(e) != 0;
  }();
  target_format_ = fp16 ? GL_RGBA16F : GL_R11F_G11F_B10F;
  layer_a_ = make_target(w, h);
  layer_b_ = make_target(w, h);
  for (Chain* c : {&chain_a_, &chain_b_}) make_chain(*c, w, h, h > kStandardHeight);
  make_pairs(chain_a_, chain_b_);
  target_format_ = GL_RGBA16F;
}

// Streamed buffers: a fresh store each frame (orphaning) so the driver
// never waits for the last frame's draws; doubling, from 64 KB.
void Renderer::upload(Buffer& b, GLenum target, const void* data, uint32_t size) {
  if (size == 0) return;
  if (use_ring_ && target == GL_ARRAY_BUFFER) {
    const GLintptr at = vertex_ring_.put(data, size);
    if (at >= 0) {
      b.buf = vertex_ring_.buf;
      b.offset = at;
      return;
    }
  }
  if (!b.own) glGenBuffers(1, &b.own);
  b.buf = b.own;
  b.offset = 0;
  if (size > b.capacity) {
    uint32_t cap = b.capacity ? b.capacity : 65536;
    while (cap < size) cap *= 2;
    b.capacity = cap;
  }
  glBindBuffer(target, b.buf);
  glBufferData(target, b.capacity, nullptr, GL_STREAM_DRAW);
  glBufferSubData(target, 0, size, data);
}

void Renderer::quad_indices(uint32_t quads) {
  // Quad lists (primitive 0xD) as triangle pairs (0, 1, 2), (0, 2, 3).
  if (quads <= quad_index_quads_) return;
  uint32_t n = quad_index_quads_ ? quad_index_quads_ : 65536;
  while (n < quads) n *= 2;
  std::vector<uint32_t> idx;
  idx.reserve(size_t(n) * 6);
  for (uint32_t q = 0; q < n; ++q)
    for (uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) idx.push_back(q * 4 + i);
  glBindVertexArray(0);
  upload(quad_index_, GL_ELEMENT_ARRAY_BUFFER, idx.data(), uint32_t(idx.size() * sizeof(uint32_t)));
  quad_index_quads_ = n;
}

void Renderer::pass(const Target& dst, const Pipeline& pipe, std::initializer_list<GLuint> tex, const void* data,
                    uint32_t size, GLuint sampler) {
  pass(dst, pipe, tex.begin(), tex.size(), data, size, sampler);
}

void Renderer::pass(const Target& dst, const Pipeline& pipe, const GLuint* tex, size_t n, const void* data,
                    uint32_t size, GLuint sampler) {
  begin(dst, false);
  bind(pipe);
  textures(tex, n, sampler);
  uniforms(1, data, size);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

void Renderer::mark(int m) {
  if (!g_profile.on) return;
  // The CPU's time since the last mark of this frame or light map update.
  static const char* const kCpu[] = {nullptr, "cpu light map", nullptr, "cpu draw: build+upload", "cpu draw: layer A",
                                     "cpu draw: layer B", "cpu draw: bloom", "cpu draw: composite"};
  const uint64_t now = SDL_GetPerformanceCounter();
  if (kCpu[m] && cpu_mark_)
    g_profile.frame_ms[g_profile.slot(kCpu[m])] += double(now - cpu_mark_) * 1000.0 / double(SDL_GetPerformanceFrequency());
  cpu_mark_ = now;
  if (!queries_[0][0]) glGenQueries(kRing * kMarks, &queries_[0][0]);
  glQueryCounter(queries_[ring_][m], GL_TIMESTAMP);
  marked_[ring_][m] = true;
}

void Renderer::end_gpu_frame() {
  if (!g_profile.on) return;
  ring_ = (ring_ + 1) % kRing;
  // The slot about to be reused: its frame is kRing frames old.
  static const char* const kNames[] = {"gpu light map", nullptr, "gpu uploads", "gpu layer A", "gpu layer B",
                                       "gpu bloom", "gpu composite"};
  GLuint64 t[kMarks] = {};
  bool ok[kMarks] = {};
  for (int m = 0; m < kMarks; ++m) {
    if (!marked_[ring_][m]) continue;
    GLint ready = 0;
    glGetQueryObjectiv(queries_[ring_][m], GL_QUERY_RESULT_AVAILABLE, &ready);
    if (ready) glGetQueryObjectui64v(queries_[ring_][m], GL_QUERY_RESULT, &t[m]);
    ok[m] = ready != 0;
    marked_[ring_][m] = false;
  }
  for (int m = 0; m + 1 < kMarks; ++m)
    if (kNames[m] && ok[m] && ok[m + 1] && t[m + 1] >= t[m])
      g_profile.frame_ms[g_profile.slot(kNames[m])] += double(t[m + 1] - t[m]) / 1e6;
}

void Renderer::Ring::init(uint32_t size, uint32_t alignment) {
  part_size = size;
  align = alignment;
  glGenBuffers(1, &buf);
  glBindBuffer(GL_COPY_WRITE_BUFFER, buf);
  glBufferData(GL_COPY_WRITE_BUFFER, GLsizeiptr(size) * kParts, nullptr, GL_STREAM_DRAW);
}

GLintptr Renderer::Ring::put(const void* data, uint32_t size) {
  const uint32_t at = (used + align - 1) / align * align;
  if (at + size > part_size) {
    if (!overflowed) SDL_Log("a frame's streamed data is past %u KB: the rest goes the old way", part_size >> 10);
    overflowed = true;
    return -1;
  }
  used = at + size;
  const GLintptr offset = GLintptr(part) * part_size + at;
  glBindBuffer(GL_COPY_WRITE_BUFFER, buf);
  void* p = glMapBufferRange(GL_COPY_WRITE_BUFFER, offset, size,
                             GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
  if (!p) return -1;
  std::memcpy(p, data, size);
  glUnmapBuffer(GL_COPY_WRITE_BUFFER);
  return offset;
}

void Renderer::Ring::end_frame() {
  if (fence[part]) glDeleteSync(fence[part]);
  fence[part] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  part = (part + 1) % kParts;
  used = 0;
  if (fence[part]) {
    glClientWaitSync(fence[part], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000);  // at most 1 s
    glDeleteSync(fence[part]);
    fence[part] = nullptr;
  }
}

void Renderer::Ring::free() {
  for (GLsync& f : fence)
    if (f) glDeleteSync(f), f = nullptr;
  if (buf) glDeleteBuffers(1, &buf);
  buf = 0;
}

void Renderer::blur_levels(const Target& layer, Chain& c, float radius, float precision, const Target* layer2,
                           Chain* c2) {
  // sub_82064930 per level: downsample (an extra step first in high
  // definition, and the first step for level 0), then the blur across and
  // down; each level starts from the previous level's result. With c2
  // (the faster path only), layer2 goes through c2 in the same passes.
  const bool two = c2 != nullptr;
  const Pipeline& down = exact_ ? downsample_ : two ? downsample_pair_ : downsample_hw_;
  const Pipeline& blur = two ? blur_pair_ : blur_hw_;
  const GLuint smp = exact_ ? 0 : bloom_sampler_;
  const Target* src = &layer;
  const Target* src2 = layer2;
  // Draws into dst (and c2's matching target), reading s (and s2).
  auto run = [&](const Target& dst, const Pipeline& p, const Target& s, const Target* s2, const void* data,
                 uint32_t size) {
    const GLuint tex[2] = {s.tex, s2 ? s2->tex : 0};
    pass(two ? Target{dst.tex, dst.pair, dst.w, dst.h} : dst, p, tex, two ? 2 : 1, data, size, smp);
  };
  // c2's target matching one of c's.
  auto other = [&](const Target& t) -> const Target* {
    if (!two) return nullptr;
    if (&t == &c.extra) return &c2->extra;
    if (&t == &c.first) return &c2->first;
    for (size_t i = 0; i < c.level.size(); ++i) {
      if (&t == &c.level[i]) return &c2->level[i];
      if (&t == &c.temp[i]) return &c2->temp[i];
    }
    return nullptr;
  };
  for (Target* step : {&c.extra, &c.first}) {
    if (!step->tex) continue;
    const Rect r = full(step->w, step->h);
    run(*step, down, *src, src2, &r, sizeof(r));
    src = step;
    src2 = other(*step);
  }
  const std::array<float, 8> w = blur_weights(radius, precision);
  // The faster blur's taps: texels (1, 2), (3, 4), (5, 6) merged, 7 alone;
  // left out once the rest weigh under 1e-4 (all weights are >= 0).
  struct {
    Rect rect;
    float axis[4];
    float taps[8];
  } hw{};
  int count = 0;
  for (int k = 1; k <= 7; k += 2) {
    const float wa = w[size_t(k)], wb = k < 7 ? w[size_t(k + 1)] : 0.0f, sum = wa + wb;
    if (sum < 1e-4f) break;
    hw.taps[count * 2] = sum > 0.0f ? (float(k) * wa + float(k + 1) * wb) / sum : float(k);
    hw.taps[count * 2 + 1] = sum;
    ++count;
  }
  for (size_t i = 0; i < c.level.size(); ++i) {
    const Rect r = full(c.level[i].w, c.level[i].h);
    run(c.level[i], down, *src, src2, &r, sizeof(r));
    if (exact_) {
      struct {
        Rect rect;
        float axis[4];
        float c0[4], c1[4];
      } blur{r, {1, 0, 0, 0}, {w[0], w[1], w[2], w[3]}, {w[4], w[5], w[6], w[7]}};
      pass(c.temp[i], blur_, {c.level[i].tex}, &blur, sizeof(blur));  // preset 0x821B45F8
      blur.axis[0] = 0;
      blur.axis[1] = 1;
      pass(c.level[i], blur_, {c.temp[i].tex}, &blur, sizeof(blur));  // preset 0x821B4604
    } else {
      hw.rect = r;
      hw.axis[0] = 1;
      hw.axis[1] = 0;
      hw.axis[2] = w[0];
      hw.axis[3] = float(count);
      run(c.temp[i], blur, c.level[i], other(c.level[i]), &hw, sizeof(hw));
      hw.axis[0] = 0;
      hw.axis[1] = 1;
      run(c.level[i], blur, c.temp[i], other(c.temp[i]), &hw, sizeof(hw));
    }
    src = &c.level[i];
    src2 = other(c.level[i]);
  }
}

// Layer B's bloom as well, in the same passes, when b is given.
void Renderer::bloom(const Target& layer, Chain& c, const Target* layer_b, Chain* b) {
  blur_levels(layer, c, tuning.radius, tuning.precision, layer_b, b);
  // sub_82064F88: the five levels combined at level 0's size.
  const std::array<float, 5> k = combine_weights(tuning.precision, tuning.bloom_falloff);
  struct {
    Rect rect;
    float c0[4], c1[4];
  } combine{full(c.temp[0].w, c.temp[0].h), {k[0], k[1], k[2], 0}, {k[3], k[4], 0, 0}};
  if (b) {
    const GLuint tex[10] = {c.level[0].tex,  c.level[1].tex,  c.level[2].tex,  c.level[3].tex,  c.level[4].tex,
                            b->level[0].tex, b->level[1].tex, b->level[2].tex, b->level[3].tex, b->level[4].tex};
    pass({c.temp[0].tex, c.temp[0].pair, c.temp[0].w, c.temp[0].h}, combine_pair_, tex, 10, &combine,
         sizeof(combine), bloom_sampler_);
    return;
  }
  pass(c.temp[0], exact_ ? combine_ : combine_hw_,
       {c.level[0].tex, c.level[1].tex, c.level[2].tex, c.level[3].tex, c.level[4].tex}, &combine, sizeof(combine),
       exact_ ? 0 : bloom_sampler_);
}

void Renderer::update_light_map(const std::vector<GridVertex>& warp, const std::vector<LightVertex>& sprites) {
  mark(0);
  const uint32_t sprite_quads = uint32_t(sprites.size() / 4);
  quad_indices(sprite_quads);
  upload(warp_vertices_, GL_ARRAY_BUFFER, warp.data(), uint32_t(warp.size() * sizeof(GridVertex)));
  upload(sprite_vertices_, GL_ARRAY_BUFFER, sprites.data(), uint32_t(sprites.size() * sizeof(LightVertex)));
  if (!light_cleared_) {
    // The map starts empty.
    begin(light_, true);
    light_cleared_ = true;
  }

  // 1. Last step's map warped along the grid (preset 0x821B4670).
  begin(light_warped_, true);
  if (!warp.empty()) {
    bind(warp_, &warp_vertices_);
    textures({light_.tex});
    indexed(warp_index_.buf, GL_UNSIGNED_SHORT, warp_index_count_);
  }
  // 2. This step's light sprites (preset 0x821B46C4), additively.
  begin(light_new_, true);
  if (sprite_quads) {
    bind(sprites_, &sprite_vertices_);
    textures({sprite_}, sprite_sampler_);
    indexed(quad_index_.buf, GL_UNSIGNED_INT, sprite_quads * 6);
  }
  // 3. Its bloom (table 0x821B3730) and 4. the combine (sub_82064C90).
  const RenderTuning& t = tuning;
  blur_levels(light_new_, light_chain_, t.light_radius, t.light_precision);
  const std::array<float, 5> k = light_combine_weights(t.light_contrast, t.light_bloom, t.light_precision, 1.0f);
  struct {
    Rect rect;
    float c0[4], c1[4];
  } combine{full(kLightW, kLightH), {t.light_contrast, k[0], k[1], 0}, {k[2], k[3], k[4], 0}};
  const Chain& c = light_chain_;
  pass(light_combined_, light_combine_,
       {light_new_.tex, c.level[0].tex, c.level[1].tex, c.level[2].tex, c.level[3].tex, c.level[4].tex}, &combine,
       sizeof(combine));
  // 5. Feedback (preset 0x821B4664): this step's map for the grid.
  const struct {
    Rect rect;
    float c0[4];
  } feedback{full(kLightW, kLightH), {t.light_feedback_mul, t.light_feedback_add, 0, 0}};
  pass(light_, feedback_, {light_combined_.tex, light_warped_.tex}, &feedback, sizeof(feedback));
  mark(1);
}

void Renderer::draw(GLuint out, uint32_t out_w, uint32_t out_h, const Mat4& vp, const std::vector<StarVertex>& stars,
                    const std::vector<GridVertex>* grid, const std::vector<GridVertex>& walls,
                    const std::vector<LineVertex>& particles, const LineBatch& linger, const LineBatch& foreground,
                    const UiCanvas& canvas, const Mat4& ui_transform, const Mat4& icon_vp) {
  const LineBatch& ui = canvas.lines;
  // The 16:9 picture, letterboxed into the output.
  uint32_t pw = out_w, ph = uint32_t(float(out_w) / kAspect + 0.5f);
  if (ph > out_h) {
    ph = out_h;
    pw = uint32_t(float(out_h) * kAspect + 0.5f);
  }
  if (pw == 0 || ph == 0) return;
  resize(pw, ph);
  mark(2);

  // Foreground quads: bodies then caps, in one buffer.
  static std::vector<LineVertex> v, uv, lv, fv, sv, iv;
  v.assign(foreground.body.begin(), foreground.body.end());
  v.insert(v.end(), foreground.caps.begin(), foreground.caps.end());
  const uint32_t body_quads = uint32_t(foreground.body.size() / 4), cap_quads = uint32_t(foreground.caps.size() / 4);
  const uint32_t grid_quads = grid ? uint32_t(grid->size() / 4) : 0;
  const uint32_t particle_quads = uint32_t(particles.size() / 4);
  uv.assign(ui.body.begin(), ui.body.end());
  uv.insert(uv.end(), ui.caps.begin(), ui.caps.end());
  const uint32_t ui_body = uint32_t(ui.body.size() / 4), ui_caps = uint32_t(ui.caps.size() / 4);
  lv.assign(linger.body.begin(), linger.body.end());
  lv.insert(lv.end(), linger.caps.begin(), linger.caps.end());
  const uint32_t linger_body = uint32_t(linger.body.size() / 4), linger_caps = uint32_t(linger.caps.size() / 4);
  // The panel fill: (x, y, 0, side 0, rgb * 0.1, a) (sub_82091E98; the
  // pixel shader ignores the colour).
  fv.clear();
  for (const UiFillVertex& f : canvas.fill) fv.push_back({f.x, f.y, 0.0f, 0.0f, f.r * 0.1f, f.g * 0.1f, f.b * 0.1f, f.a});
  const uint32_t fill_quads = uint32_t(fv.size() / 4);
  // The sprites as quads: bent ones tessellated into 1 + trunc(w / 20) by
  // 1 + trunc(h / 20) cells (sub_8205D980), flat ones one quad
  // (sub_8205DD38); colour (a * 8r, a * 8g, a * 8b).
  sv.clear();
  struct SpriteDraw {
    uint32_t first, quads;
    int texture;
    bool flat;
  };
  std::vector<SpriteDraw> sprite_draws;
  for (const bool flat : {false, true})
    for (const UiSprite& s : canvas.sprites) {
      if (s.flat != flat || s.texture < 0 || s.texture >= kUiTextureCount || !ui_textures_[size_t(s.texture)]) continue;
      const float c[4] = {s.a * s.r, s.a * s.g, s.a * s.b, 1.0f};
      const uint32_t first = uint32_t(sv.size() / 4);
      if (flat) {
        sv.push_back({s.x, s.y, 0.0f, 0.0f, c[0], c[1], c[2], c[3]});
        sv.push_back({s.x + s.w, s.y, 1.0f, 0.0f, c[0], c[1], c[2], c[3]});
        sv.push_back({s.x + s.w, s.y + s.h, 1.0f, 1.0f, c[0], c[1], c[2], c[3]});
        sv.push_back({s.x, s.y + s.h, 0.0f, 1.0f, c[0], c[1], c[2], c[3]});
      } else {
        const int cols = 1 - int(s.w * -0.05f), rows = 1 - int(s.h * -0.05f);  // dat_820028F0
        for (int j = 0; j < rows; ++j) {
          const float v0 = float(j) / float(rows), v1 = float(j + 1) / float(rows);
          const float y0 = fmadds(s.h, v0, s.y), y1 = fmadds(s.h, v1, s.y);
          for (int i = 0; i < cols; ++i) {
            const float u0 = float(i) / float(cols), u1 = float(i + 1) / float(cols);
            const float x0 = fmadds(s.w, u0, s.x), x1 = fmadds(s.w, u1, s.x);
            sv.push_back({x0, y0, u0, v0, c[0], c[1], c[2], c[3]});
            sv.push_back({x1, y0, u1, v0, c[0], c[1], c[2], c[3]});
            sv.push_back({x1, y1, u1, v1, c[0], c[1], c[2], c[3]});
            sv.push_back({x0, y1, u0, v1, c[0], c[1], c[2], c[3]});
          }
        }
      }
      sprite_draws.push_back({first, uint32_t(sv.size() / 4) - first, s.texture, flat});
    }
  iv.assign(canvas.icons.body.begin(), canvas.icons.body.end());
  iv.insert(iv.end(), canvas.icons.caps.begin(), canvas.icons.caps.end());
  const uint32_t icon_body = uint32_t(canvas.icons.body.size() / 4), icon_caps = uint32_t(canvas.icons.caps.size() / 4);
  quad_indices(std::max({body_quads + cap_quads, grid_quads, particle_quads, ui_body + ui_caps,
                         linger_body + linger_caps, fill_quads, uint32_t(sv.size() / 4), icon_body + icon_caps}));
  constexpr GLenum VB = GL_ARRAY_BUFFER;
  upload(linger_lines_, VB, lv.data(), uint32_t(lv.size() * sizeof(LineVertex)));
  upload(ui_fill_vertices_, VB, fv.data(), uint32_t(fv.size() * sizeof(LineVertex)));
  upload(ui_sprite_vertices_, VB, sv.data(), uint32_t(sv.size() * sizeof(LineVertex)));
  upload(icon_lines_, VB, iv.data(), uint32_t(iv.size() * sizeof(LineVertex)));
  upload(ui_lines_, VB, uv.data(), uint32_t(uv.size() * sizeof(LineVertex)));
  upload(particle_vertices_, VB, particles.data(), uint32_t(particles.size() * sizeof(LineVertex)));
  upload(lines_, VB, v.data(), uint32_t(v.size() * sizeof(LineVertex)));
  if (grid_quads) upload(grid_vertices_, VB, grid->data(), uint32_t(grid->size() * sizeof(GridVertex)));
  upload(star_vertices_, VB, stars.data(), uint32_t(stars.size() * sizeof(StarVertex)));
  upload(wall_vertices_, VB, walls.data(), uint32_t(walls.size() * sizeof(GridVertex)));
  const GLuint qi = quad_index_.buf;
  constexpr GLenum U32 = GL_UNSIGNED_INT;
  mark(3);

  // Layers cleared to Render.ClearColour (0x821B39CC, default (0, 0, 0, 0)).
  // Layer A (sub_820663A8): the stars (sub_820756F8, preset 0x821B4658),
  // then the grid (sub_8205CAF0, preset 0x821B45C8), lit by the light map.
  begin(layer_a_, true);
  uniforms(0, vp.m, sizeof(vp.m));
  if (!stars.empty()) {
    // 3 pixels of the original's back buffer (720 or 1080 lines).
    const float px = 3.0f * float(ph) / float(ph > kStandardHeight ? 1080 : 720);
    struct {
      float m[16];
      float size[4];
    } u{};
    std::memcpy(u.m, vp.m, sizeof(u.m));
    u.size[0] = 2.0f * px / float(pw);
    u.size[1] = 2.0f * px / float(ph);
    uniforms(0, &u, sizeof(u));
    bind(stars_, &star_vertices_);
    textures({star_sprite_}, sprite_sampler_);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, GLsizei(stars.size()));
    uniforms(0, vp.m, sizeof(vp.m));
  }
  if (grid_quads) {
    bind(exact_ ? grid_ : grid_hw_, &grid_vertices_);
    textures({light_.tex}, exact_ ? 0 : sprite_sampler_);
    indexed(qi, U32, grid_quads * 6);
  }
  // The walls (sub_8205CF20, preset 0x821B4688), lit by the light map's
  // level-1 bloom (0x821B3794).
  if (!walls.empty()) {
    bind(exact_ ? walls_ : walls_hw_, &wall_vertices_);
    textures({light_chain_.level[1].tex}, exact_ ? 0 : sprite_sampler_);
    indexed(qi, U32, uint32_t(walls.size() / 4) * 6);
  }
  // Particle streaks (preset 0x821B4610).
  if (particle_quads) {
    bind(particles_, &particle_vertices_);
    indexed(qi, U32, particle_quads * 6);
  }
  // The lingering numbers (Render.Layer.Linger): UI lines in world space
  // with the world camera and the line presets 0x821B4694 / 0x821B46B8.
  if (linger_body + linger_caps) {
    bind(body_, &linger_lines_);
    if (linger_body) indexed(qi, U32, linger_body * 6);
    bind(caps_, &linger_lines_);
    if (linger_caps) indexed(qi, U32, linger_caps * 6, 0, int32_t(linger_body * 4));
  }
  // The UI block's end in layer A: the panel fill caps what is behind it.
  if (fill_quads) {
    uniforms(0, ui_transform.m, sizeof(ui_transform.m));
    bind(ui_fill_, &ui_fill_vertices_);
    indexed(qi, U32, fill_quads * 6);
  }

  mark(4);
  // Layer B (sub_820669F0): line bodies (preset 0x821B4694), then caps
  // (0x821B46B8).
  begin(layer_b_, true);
  uniforms(0, vp.m, sizeof(vp.m));
  if (body_quads + cap_quads) {
    bind(body_, &lines_);
    if (body_quads) indexed(qi, U32, body_quads * 6);
    bind(caps_, &lines_);
    if (cap_quads) indexed(qi, U32, cap_quads * 6, 0, int32_t(body_quads * 4));
  }
  // The UI (Render.Layer.Ui in layer B): the panel fill again (its
  // additive second draw adds nothing to the colour of a black fill), then
  // bodies 0x821A4108 and caps 0x821A4948, with the UI transform,
  // additive; then the sprites, bent then flat; then the model icons with
  // their own camera.
  uniforms(0, ui_transform.m, sizeof(ui_transform.m));
  if (fill_quads) {
    bind(ui_fill_, &ui_fill_vertices_);
    indexed(qi, U32, fill_quads * 6);
  }
  if (ui_body + ui_caps) {
    bind(ui_body_, &ui_lines_);
    if (ui_body) indexed(qi, U32, ui_body * 6);
    bind(ui_caps_, &ui_lines_);
    if (ui_caps) indexed(qi, U32, ui_caps * 6, 0, int32_t(ui_body * 4));
  }
  for (const SpriteDraw& d : sprite_draws) {
    bind(d.flat ? ui_sprite_flat_ : ui_sprite_, &ui_sprite_vertices_);
    textures({ui_textures_[size_t(d.texture)]});
    indexed(qi, U32, d.quads * 6, d.first * 6);
  }
  if (icon_body + icon_caps) {
    uniforms(0, icon_vp.m, sizeof(icon_vp.m));
    bind(body_, &icon_lines_);
    if (icon_body) indexed(qi, U32, icon_body * 6);
    bind(caps_, &icon_lines_);
    if (icon_caps) indexed(qi, U32, icon_caps * 6, 0, int32_t(icon_body * 4));
  }

  mark(5);
  if (exact_ || !pair_bloom_) {
    bloom(layer_a_, chain_a_);
    bloom(layer_b_, chain_b_);
  } else {
    bloom(layer_a_, chain_a_, &layer_b_, &chain_b_);
  }
  mark(6);

  // Everything so far to the GPU now: on the Switch the first draw into
  // the window waits for a free screen buffer, and Mesa would hold the
  // frame's commands until after it (the GPU idle while the CPU waits).
  if (out == 0) glFlush();

  // Composite (preset 0x821B45EC) with the constants sub_820653C8 sets.
  const RenderTuning& t = tuning;
  const float c = t.contrast, fc = t.foreground_contrast * c;
  glBindFramebuffer(GL_FRAMEBUFFER, out);
  glViewport(0, 0, GLsizei(out_w), GLsizei(out_h));
  const float black[4] = {0, 0, 0, 1};
  glClearBufferfv(GL_COLOR, 0, black);
  const Rect r{float((out_w - pw) / 2), float((out_h - ph) / 2), float(pw), float(ph)};
  // The window's rows run bottom up: its viewport is placed from the bottom.
  glViewport(GLint(r.x), out ? GLint(r.y) : GLint(out_h - ph - (out_h - ph) / 2), GLsizei(pw), GLsizei(ph));
  if (exact_) bind(out ? composite_ : composite_screen_);
  else bind(out ? composite_hw_ : composite_screen_hw_);
  textures({layer_a_.tex, chain_a_.temp[0].tex, layer_b_.tex, chain_b_.temp[0].tex}, exact_ ? 0 : bloom_sampler_);
  const float inv_exposure = 1.0f / t.exposure;
  struct {
    Rect rect;
    float c0[4], c1[4], c2[4], c3[4];
    std::array<float, 256> ramp;
  } u{r,
      {c, t.bloom_bg * t.bloom_level * c, 0, 0},
      {fc, t.bloom_fg * t.bloom_level * t.foreground_contrast * c, 0, 0},
      {inv_exposure, inv_exposure, inv_exposure, inv_exposure},
      {t.shadow_factor, t.shadow_add, t.shadow_fudge, 0},
      display_gamma_ramp(t.display, t.display_power)};
  uniforms(1, &u, sizeof(u));
  glDrawArrays(GL_TRIANGLES, 0, 3);
  mark(7);
  {
    PROFILE("gpu timer reads");
    end_gpu_frame();
  }
  if (use_ring_) {
    PROFILE("ring wait");
    vertex_ring_.end_frame();
    uniform_ring_.end_frame();
  }
}

}  // namespace geow2
