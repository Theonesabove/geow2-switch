#pragma once

#include <SDL2/SDL.h>

#include "app/gl.h"

#include <array>
#include <filesystem>
#include <vector>

#include "game/display_gamma.h"
#include "game/light_map.h"
#include "game/line_quads.h"
#include "game/math.h"
#include "game/stars.h"
#include "data/tga.h"
#include "game/ui.h"

namespace geow2 {

// The render tuning variables the frame uses (registered by the static
// initialisers; variable address, default constant).
struct RenderTuning {
  float contrast = 0.2f;             // Render.Contrast 0x821B3AE0, dat_82000D5C
  float foreground_contrast = 1.0f;  // Render.ForegroundContrast 0x821B3C08, dat_820006C4
  float bloom_bg = 0.5f;             // Render.BloomBg 0x821B3A10, dat_82000724
  float bloom_fg = 0.5f;             // Render.BloomFg 0x821B3A44, dat_82000724
  float bloom_falloff = 1.25f;       // Render.BloomFallOff 0x821B3A78, dat_82000768
  float exposure = 2.0f;             // Render.Exposure 0x821B3B14, dat_820006FC
  float precision = 1.0f;            // Render.Precision 0x821B3B48, dat_820006C4
  float radius = 1.0f;               // Render.Radius 0x821B3BB0, dat_820006C4
  float shadow_factor = 0.0f;        // Render.ShadowFactor 0x821B3C3C, dat_820006CC
  float shadow_add = 0.15f;          // Render.ShadowAdd 0x821B3C70, dat_82000D58
  float shadow_fudge = 0.75f;        // Render.ShadowFudge 0x821B3CA4, dat_82000718
  // dat_821D39F0: scales both blooms; 0 at boot, 1.0 once the intro
  // sequence (sub_8207E9F0) is over.
  float bloom_level = 1.0f;
  // MapLight.* (light map, sub_82065930).
  float light_feedback_mul = 0.75f;  // 0x821B3CD8, dat_82000718
  float light_feedback_add = 0.5f;   // 0x821B3D0C, dat_82000724
  float light_contrast = 0.25f;      // 0x821B3D40, dat_82000720
  float light_bloom = 0.75f;         // 0x821B3D74, dat_82000718
  float light_precision = 1.0f;      // 0x821B3DA8, dat_820006C4
  float light_radius = 2.0f;         // MapLight.BloomRadius 0x821B3DDC, dat_820006FC
  // The display the console's output gamma ramp is built for
  // (VdGetCurrentDisplayGamma; DIFFERENCES.md).
  DisplayGamma display = DisplayGamma::kBt709;
  float display_power = 2.22222233f;
};

// The frame of sub_820653C8: the light map the grid is lit by, two layers
// (background with the grid, foreground lines) drawn into high-range
// targets, each blurred into a five-level bloom, then composited.
class Renderer {
 public:
  // A fatal error also shows a message box (off for runs without a window).
  static inline bool error_boxes = true;
  // Needs the GL context current; the shaders are built in.
  bool init();
  // The UI's textures from the user's files (D3DX's TGA reading, A8R8G8B8,
  // one level); a missing one is left out and its sprites are skipped.
  void load_ui_textures(const std::filesystem::path& files_dir);
  // A UI texture from a decoded image (the achievement icons).
  void set_ui_texture(int index, const Image& image);
  // The bloom's reads: the original's exact ones, or the GPU's bilinear
  // filter (the default; GEOW2_EXACT=1 at start forces exact).
  void set_exact_bloom(bool exact) { exact_ = exact || exact_forced_; }
  void release();

  // The light map's update for one simulation step (sub_82065930): warp
  // last step's map along the grid, add this step's light sprites, bloom,
  // feed back. The original renders one frame per step; the port runs
  // this once per step whatever the display rate.
  void update_light_map(const std::vector<GridVertex>& warp_mesh,
                        const std::vector<LightVertex>& sprites);

  // Draws into the framebuffer `out` (out_w x out_h; 0 is the window's,
  // whose rows run bottom up, the others top down as the original's), the
  // 16:9 picture letterboxed. `grid` is null while the grid is faded out.
  void draw(GLuint out, uint32_t out_w,
            uint32_t out_h, const Mat4& view_projection, const std::vector<StarVertex>& stars,
            const std::vector<GridVertex>* grid, const std::vector<GridVertex>& walls,
            const std::vector<LineVertex>& particles, const LineBatch& linger, const LineBatch& foreground,
            const UiCanvas& ui, const Mat4& ui_transform, const Mat4& icon_view_projection);

  RenderTuning tuning;

 private:
  struct Target {
    GLuint tex = 0, fbo = 0;
    uint32_t w = 0, h = 0;
    GLuint pair = 0;  // chain A's targets: draws into this and chain B's match
  };
  struct Chain {
    Target extra, first;            // the high-definition step and the first downsample
    std::array<Target, 5> level{};  // each level's blurred result
    std::array<Target, 5> temp{};   // the horizontal blur pass; temp[0] ends up holding the bloom
  };
  struct Buffer {
    GLuint buf = 0;  // its own store, or (streamed) the ring's
    uint32_t capacity = 0;
    GLintptr offset = 0;
    GLuint own = 0;
  };
  // Streamed data (vertices, uniforms) goes into one buffer in three
  // parts, a frame's worth each, written unsynchronised: a part is reused
  // once the fence of the frame three back says the GPU is done with it.
  // No buffer is made or orphaned while the game runs (on the Switch each
  // new nouveau buffer is a trip through the kernel). GEOW2_RING=0: the
  // old way, a fresh store per upload.
  struct Ring {
    static constexpr int kParts = 3;
    GLuint buf = 0;
    uint32_t part_size = 0, used = 0, align = 256;
    int part = 0;
    GLsync fence[kParts] = {};
    bool overflowed = false;
    void init(uint32_t size, uint32_t alignment);
    // Room for `size` bytes in this frame's part: the offset, or -1.
    GLintptr put(const void* data, uint32_t size);
    void end_frame();  // fences this part, moves to the next (waiting on it)
    void free();
  };
  enum class Blend { kNone, kAdd, kMin };
  // What an SDL GPU pipeline held: the program, the vertex layout (a VAO
  // reading binding 0) and the blend state.
  struct Pipeline {
    GLuint prog = 0, vao = 0;
    GLsizei stride = 0;
    Blend blend = Blend::kNone;
  };
  struct Attr {
    GLint size;  // floats
    GLuint offset;
  };

  Pipeline make_pipeline(const char* vs, const char* fs, Blend blend, GLsizei stride, std::initializer_list<Attr> attrs,
                         bool per_instance = false, bool screen = false, int hw = 0);
  void bind(const Pipeline& p, const Buffer* vertices = nullptr);
  void textures(std::initializer_list<GLuint> t, GLuint sampler = 0);
  void textures(const GLuint* t, size_t n, GLuint sampler);
  void uniforms(int stage, const void* data, uint32_t size);  // 0 vertex, 1 fragment
  void indexed(GLuint indices, GLenum type, uint32_t count, uint32_t first = 0, int32_t base_vertex = 0);
  void begin(const Target& t, bool clear);

  void resize(uint32_t w, uint32_t h);
  Target make_target(uint32_t w, uint32_t h);
  // make_target's format: RGBA16F, or for the picture's layers and bloom
  // chains R11F_G11F_B10F (half the memory traffic; nothing reads their
  // alpha, and its precision is near the original's 7e3 targets).
  // GEOW2_FP16=1 keeps RGBA16F for them.
  GLenum target_format_ = GL_RGBA16F;
  void free_target(Target& t);
  void make_chain(Chain& c, uint32_t w, uint32_t h, bool extra);
  void make_pairs(Chain& a, Chain& b);
  void free_chain(Chain& c);
  void blur_levels(const Target& src, Chain& chain, float radius, float precision, const Target* src2 = nullptr,
                   Chain* chain2 = nullptr);
  void bloom(const Target& layer, Chain& chain, const Target* layer_b = nullptr, Chain* b = nullptr);
  void pass(const Target& dst, const Pipeline& pipe, std::initializer_list<GLuint> textures, const void* uniforms,
            uint32_t uniform_size, GLuint sampler = 0);
  void pass(const Target& dst, const Pipeline& pipe, const GLuint* tex, size_t n, const void* data, uint32_t size,
            GLuint sampler);
  void upload(Buffer& b, GLenum target, const void* data, uint32_t size);
  void quad_indices(uint32_t quads);

  bool ready_ = false;
  std::vector<GLuint> programs_;
  GLuint ubo_[2] = {};
  bool use_ring_ = true;
  Ring vertex_ring_, uniform_ring_;
  Pipeline body_, caps_, grid_, warp_, sprites_, stars_, walls_, particles_, ui_body_, ui_caps_, ui_fill_, ui_sprite_,
      ui_sprite_flat_, downsample_, blur_, combine_, light_combine_, feedback_;
  // The bloom's reads with the GPU's bilinear filter (unless GEOW2_EXACT=1).
  Pipeline downsample_hw_, blur_hw_, combine_hw_, grid_hw_, walls_hw_, composite_hw_, composite_screen_hw_;
  Pipeline downsample_pair_, blur_pair_, combine_pair_;
  bool pair_bloom_ = true;  // GEOW2_PAIR=0: the two chains one after the other
  bool exact_ = false, exact_forced_ = false;
  GLuint bloom_sampler_ = 0;  // bilinear, black border
  Pipeline composite_, composite_screen_;  // into a texture, into the window
  std::array<GLuint, kUiTextureCount> ui_textures_{};
  GLuint sampler_ = 0;         // reads go through texelFetch
  GLuint sprite_sampler_ = 0;  // bilinear, clamped
  GLuint sprite_ = 0;          // dat_821A1D60
  GLuint star_sprite_ = 0;     // dat_821B4768

  Buffer ui_fill_vertices_, ui_sprite_vertices_, icon_lines_;
  Buffer lines_, ui_lines_, linger_lines_, particle_vertices_, grid_vertices_, wall_vertices_, warp_vertices_, sprite_vertices_, star_vertices_, quad_index_,
      warp_index_;
  uint32_t quad_index_quads_ = 0;
  uint32_t warp_index_count_ = 0;

  uint32_t width_ = 0, height_ = 0;
  Target layer_a_, layer_b_;
  Chain chain_a_, chain_b_;
  // Light map (150 x 100): the final map (0x821B3520) kept from step to
  // step, the warped previous map (0x821B3524), this step's sprites and
  // their combined bloom, and the bloom chain (table 0x821B3730).
  Target light_, light_warped_, light_new_, light_combined_;
  Chain light_chain_;
  bool light_cleared_ = false;

  // --perf: GPU time per part of the frame, from timestamps read kRing
  // frames later (so nothing waits), and the CPU's time between the same
  // marks. Marks: light map start, end; frame start, uploads done, layer
  // A, layer B, bloom, composite.
  static constexpr int kMarks = 8, kRing = 4;
  uint64_t cpu_mark_ = 0;
  GLuint queries_[kRing][kMarks] = {};
  bool marked_[kRing][kMarks] = {};
  int ring_ = 0;
  void mark(int m);
  void end_gpu_frame();
};

}  // namespace geow2
