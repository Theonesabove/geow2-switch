// geow2: the game.
//
//   geow2 [--data <data-dir>] [--profile <dir>] [--fullscreen | --windowed] [--720p | --native]
//         [--vsync | --no-vsync] [--smooth | --no-smooth] [--language en|de|fr|es|it]
//   geow2 [--profile <dir>] --merge-profile <another device's profile folder>
//   geow2 [--profile <dir>] --online-pair <score server> | --online-sync
//   geow2 --data <data-dir> --frames <n> --screenshot <out.png> | --audio-out <out.wav> [--size <w> <h>]
//         [--mode <n>] [--level <n>]
//         [--stick <x> <y>] [--fire <x> <y>] [--bomb <step>] [--trigger <0-255>] [--spawn <type> <x> <y>]...
//         [--player <pad> <team> <role>]... [--versus] [--pad-stick <pad> <x> <y>] [--pad-fire <pad> <x> <y>]
//         [--inputs <csv>] [--rng-state <file> <step>] [--crt-state <hex>] [--emulator-rounding]
//         [--trace <csv>] [--positions <file>] [--dump <step> <file>] [--perf]
//         [--record <raw-file> <first-step> [--present-hz <rate>]]
//   geow2 --data <data-dir> --frames <n> --screenshot <out.png> --frontend [--press <frame> <button>]...
//         [--online-preview unpaired|editing|waiting|failed|paired|boards|modes|results]
//   geow2 [--data <data-dir>] --setup-preview <out.png> | --setup-from <package>
//
// The first form opens the window at the front end; the profile, the
// local score boards and the display settings (display.txt: fullscreen,
// exact 720p render, vsync, smooth motion between steps on displays faster
// than 60 Hz; F11 toggles fullscreen) are kept in --profile
// (default: the user's preferences folder). --merge-profile adds another
// device's profile folder (its games, unlocks and achievements) to it and
// quits. --online-pair pairs the profile with a group's score server
// (app/online.h; the code to confirm on a phone is printed) and syncs;
// --online-sync syncs a paired profile. Both quit after.
//
// The second runs n simulation steps of a game of --mode (0 Deadline,
// 1 Evolved, 2 Sequence, 3 Waves, 4 Pacifism, 5 King) without a window,
// with a fixed raw stick value (XInput convention), --bomb pulling the
// trigger on one step and --spawn adding enemies (type 16: a power-up
// item) at the start, and saves the final frame; --audio-out also (or
// instead) saves its sound, 5.1 float, with the options at full, and
// --audio-rng starts the audio's own generator (its Random and Selector
// draws, which run through the menus) from a recorded game's value, and
// --audio-steps renders each step with a recording's audio clock.
// --player joins a pad to a multiplayer game (team 0-3, role 0 alone,
// 1 pilot, 2 copilot;
// --versus for teams against each other), every pad holding the --stick
// and --fire values unless --pad-stick / --pad-fire set its own.
//
// For comparing with games recorded in an emulator of the original:
// --inputs replays the pads step by step from a CSV with a step column
// and raw lx, ly, rx, ry, lt, rt columns for pad 0 and p1_lx .. p3_rt for
// the others (a step without a row keeps the previous one; a pad without
// columns keeps its --stick / --fire). With a seq_phase column (Sequence's
// phase in the recorded game) the music's TransitionSwitch, which the
// original reads from its audio thread, is raised on the steps where that
// phase went from 1 to 2 or from 5 to 6. --rng-state loads the
// generator's state (index, then 624 words, in hex) after that step, and
// with it a <state>-spawner.txt next to it (the spawner block drawn at
// game start). --crt-state sets the C runtime rand()'s state, which the
// original keeps for the whole session; the run prints its final value.
// --emulator-rounding rounds the fused multiply-adds twice and takes the
// emulator's frsqrte (game/fused.h). --trace writes a CSV row per step
// (clock, ship, generator, Sequence state, enemy count, particles, units
// by type, score, kills, multiplier), --positions every unit, shot and
// geom after each step, --dump the units after one step. --perf also
// draws every step offscreen at --size and prints the time of each phase
// (src/app/profile.h) every 600 steps. --record appends every frame from
// that step to the last, with the HUD, to one file as raw RGBA at --size
// (for a video encoder: 60 frames a second); with --present-hz, the frames
// a display at that rate would show, with smooth motion (app/smooth.h).
//
// The third runs the front end instead, pressing a button (a, b, x, y,
// start, back, lb, rb, lt, rt, up, down, left, right, or a full stick:
// ls-left, ls-right, ls-up, ls-down, rs-...; pad 0, or another with :<pad>)
// on the given frames; it never saves. --online-preview shows the Online
// scores item and screens in a fixed state, with no server.
//
// The fourth shows the setup window (src/app/setup.h), which otherwise
// appears only when no data folder is found: --setup-preview saves its
// first screen and quits, --setup-from makes the data folder (in --data,
// or the user folder) from that package without the file chooser, then
// plays.

#include <SDL2/SDL.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "app/console.h"
#include "app/frontend.h"
#include "app/profile.h"
#include "game/fused.h"
#include "audio/device.h"
#include "audio/engine.h"
#include "audio/game_audio.h"
#include "app/game.h"
#include "app/platform.h"
#include "app/png.h"
#include "app/renderer.h"
#include "app/online.h"
#include "app/smooth.h"
#include "data/png_read.h"
#include "extract/bytes.h"
#include "game/gravity_well.h"
#include "game/score_log.h"
#include "game/spawn.h"
#include "third_party/qrcodegen/qrcodegen.hpp"
#include "version.h"

namespace fs = std::filesystem;
using namespace geow2;

namespace {

// SDL3's SDL_GetTicksNS.
uint64_t ticks_ns() {
  static const uint64_t freq = SDL_GetPerformanceFrequency();
  const uint64_t c = SDL_GetPerformanceCounter();
  return c / freq * 1000000000ull + c % freq * 1000000000ull / freq;
}

// The start's stages in the log, seconds since main began.
uint64_t g_boot = 0;
void boot_log(const char* stage) { SDL_Log("boot: %s at %.2f s", stage, double(ticks_ns() - g_boot) / 1e9); }


struct DevSpawn {
  int type;
  float x, y;
};

struct Press {
  int frame;
  int axis;
  int pad = 0;
  float value = 1.0f;
};

int16_t clamp16(int v) { return int16_t(std::clamp(v, -32768, 32767)); }

// The folder holding the shaders and the window's icon: next to the program
// (the release archives, geow2.app's Resources), else ../share/geow2 (an
// install with GEOW2_UNIX_LAYOUT, such as the Flatpak).
fs::path resource_dir() {
  const fs::path base = fs::path(SDL_GetBasePath() ? SDL_GetBasePath() : "");
  std::error_code ec;
  if (fs::exists(base / "shaders", ec)) return base;
  const fs::path share = base.parent_path().parent_path() / "share" / "geow2";
  if (fs::exists(share / "shaders", ec)) return share;
  return base;
}

// The files in the profile folder are replaced whole (written beside, then
// renamed over), so the game crashing or a full disk never leaves half a
// file (the data is not synced to the disk before the rename: a power cut
// at that moment can still lose it).
void save_text(const fs::path& path, const std::string& s) {
  if (!replace_file(path, std::span(reinterpret_cast<const uint8_t*>(s.data()), s.size())))
    SDL_Log("cannot save %s", path.string().c_str());
}

// The profile block and the local boards on disk.
Profile load_profile(const fs::path& dir) {
  std::array<uint8_t, 0x30> b{};
  std::ifstream f(dir / "profile.bin", std::ios::binary);
  if (!f || !f.read(reinterpret_cast<char*>(b.data()), std::streamsize(b.size()))) return Profile{};
  Profile p = Profile::from_bytes(b);
  if (p.repair()) SDL_Log("profile.bin had settings out of range; those are back to their defaults");
  return p;
}

void save_profile(const fs::path& dir, const Profile& p) {
  const auto b = p.to_bytes();
  if (!replace_file(dir / "profile.bin", b)) SDL_Log("cannot save %s", (dir / "profile.bin").string().c_str());
}

std::string read_text(const fs::path& path) {
  std::ifstream f(path, std::ios::binary);
  std::ostringstream s;
  s << f.rdbuf();
  return s.str();
}

// This device's id in the score log: random, made once.
std::string device_id(const fs::path& dir) {
  std::istringstream s(read_text(dir / "device.txt"));
  std::string id;
  if (s >> id && id.size() == 32) return id;
  id = new_event_id();
  save_text(dir / "device.txt", id + "\n");
  return id;
}

// scores.log: every finished single-player game (game/score_log.h). An
// earlier version's scores.txt is imported when there is no log yet.
ScoreLog load_score_log(const fs::path& dir, const std::string& device) {
  if (fs::exists(dir / "scores.log")) return ScoreLog::parse(read_text(dir / "scores.log"));
  ScoreLog log;
  log.merge(ScoreLog::import_board_file(read_text(dir / "scores.txt"), device));
  return log;
}

void save_score_log(const fs::path& dir, const ScoreLog& log) { save_text(dir / "scores.log", log.serialize()); }

// The boards: each mode's best games in the log.
void boards_from(const ScoreLog& log, std::array<LocalBoard, 6>& boards) {
  for (int m = 0; m < 6; ++m) {
    auto& rows = boards[size_t(m)].rows;
    rows.clear();
    for (const ScoreEvent* e : log.best(m, LocalBoard::kRows)) rows.push_back({e->score, e->name});
  }
}

// The unlocked achievements (bits of Game::achieved), kept beside the profile.
uint32_t load_achievements(const fs::path& dir) {
  std::istringstream s(read_text(dir / "achievements.txt"));
  unsigned long bits = 0;
  s >> std::hex >> bits;
  return uint32_t(bits);
}

void save_achievements(const fs::path& dir, uint32_t bits) {
  char line[16];
  std::snprintf(line, sizeof(line), "%x\n", unsigned(bits));
  save_text(dir / "achievements.txt", line);
}

// A QR code of `text` as a texture: black modules on white, eight pixels a
// module (so the texture's filtering keeps the edges sharp), with the
// standard four-module quiet zone. A text no QR code holds gives a blank
// square (the pairing screen still shows the code to type).
Image qr_image(const std::string& text) {
  std::optional<qrcodegen::QrCode> made;
  try {
    made = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
  } catch (const std::exception&) {
    Image blank;
    blank.width = blank.height = 8;
    blank.rgba.assign(8 * 8 * 4, 255);
    return blank;
  }
  const qrcodegen::QrCode& q = *made;
  const int n = q.getSize() + 8, px = 8;
  Image img;
  img.width = img.height = uint32_t(n * px);
  img.rgba.assign(size_t(img.width) * img.height * 4, 255);
  for (int y = 0; y < q.getSize(); ++y)
    for (int x = 0; x < q.getSize(); ++x) {
      if (!q.getModule(x, y)) continue;
      for (int dy = 0; dy < px; ++dy)
        for (int dx = 0; dx < px; ++dx) {
          const size_t at = (size_t((y + 4) * px + dy) * img.width + size_t((x + 4) * px + dx)) * 4;
          img.rgba[at] = img.rgba[at + 1] = img.rgba[at + 2] = 0;
        }
    }
  return img;
}

// The progress a score server merges, from and back into the profile block.
OnlineProgress online_progress(const Profile& p, uint32_t achievements) {
  OnlineProgress o;
  o.unlocked = p.unlocked;
  o.millions = p.millions;
  o.progress = p.progress;
  o.achievements = achievements;
  return o;
}

void apply_online_progress(Profile& p, const OnlineProgress& o) {
  p.unlocked = o.unlocked;
  p.millions = o.millions;
  p.progress = o.progress;
}

// One row per line: mode, score, name (tab-separated). Kept beside
// scores.log for earlier versions of the game.
void save_boards(const fs::path& dir, const std::array<LocalBoard, 6>& boards) {
  std::ostringstream f;
  for (int m = 0; m < 6; ++m)
    for (const auto& r : boards[size_t(m)].rows) f << m << '\t' << r.score << '\t' << r.name << '\n';
  save_text(dir / "scores.txt", f.str());
}

// --merge-profile: another device's profile folder added to this one: its
// games join the score log, its unlocks and achievements add to these.
// Settings stay. Merging the same folder again changes nothing.
int merge_profile(const fs::path& dir, const fs::path& other) {
  if (!fs::is_directory(other)) {
    std::fprintf(stderr, "no profile folder at %s\n", other.string().c_str());
    return 1;
  }
  fs::create_directories(dir);
  ScoreLog log = load_score_log(dir, device_id(dir));
  std::istringstream other_device(read_text(other / "device.txt"));
  std::string their_device = "imported";
  other_device >> their_device;
  const size_t games = log.merge(load_score_log(other, their_device).events());
  Profile mine = load_profile(dir);
  const bool progress = merge_progress(mine, load_profile(other));
  const uint32_t had = load_achievements(dir), achieved = had | load_achievements(other);
  save_score_log(dir, log);
  std::array<LocalBoard, 6> boards;
  boards_from(log, boards);
  save_boards(dir, boards);
  if (progress) save_profile(dir, mine);
  if (achieved != had) save_achievements(dir, achieved);
  std::printf("merged %s into %s: %zu new game(s), %s, %d new achievement(s)\n", other.string().c_str(),
              dir.string().c_str(), games, progress ? "unlocks or progress added" : "no new unlocks or progress",
              std::popcount(achieved & ~had));
  return 0;
}

// --online-pair <server> pairs this device from a terminal (the code to
// confirm on a signed-in phone is printed) and syncs; --online-sync syncs
// a paired device. Neither opens a window.
int online_command(const fs::path& dir, const std::string& pair_server) {
  fs::create_directories(dir);
  const std::string device = device_id(dir);
  ScoreLog log = load_score_log(dir, device);
  Profile profile = load_profile(dir);
  uint32_t achievements = load_achievements(dir);
  OnlineProgress progress = online_progress(profile, achievements);
  Online online(dir);
  if (!pair_server.empty()) {
    const std::string base = server_base(pair_server);
    if (base.empty()) {
      std::fprintf(stderr, "not a server address: %s\n", pair_server.c_str());
      return 1;
    }
    online.start_pairing(base, Online::device_name());
    bool shown = false;
    for (;;) {
      const Online::PairingView p = online.pairing();
      if (p.state == Online::Pairing::kWaiting && !shown) {
        std::printf("Confirm this code on your phone: %s\n  %s\n", p.code.c_str(), p.url.c_str());
        std::fflush(stdout);
        shown = true;
      }
      if (p.state == Online::Pairing::kFailed) {
        std::fprintf(stderr, "pairing failed: %s\n", p.error.c_str());
        return 1;
      }
      if (online.update(log, progress, achievements)) break;  // paired: its first sync has started
      SDL_Delay(200);
    }
    std::printf("paired as %s\n", online.state().player_name.c_str());
  } else {
    if (!online.paired()) {
      std::fprintf(stderr, "this device is not paired (use --online-pair <server>)\n");
      return 1;
    }
    online.sync(log, progress);
  }
  size_t games = 0;
  uint32_t new_achievements = 0;
  bool changed = false;
  while (online.syncing() || !online.state().token.empty()) {
    if (auto a = online.update(log, progress, achievements)) {
      games += a->new_games;
      new_achievements |= a->new_achievements;
      changed |= a->progress;
    }
    if (!online.syncing()) break;
    SDL_Delay(100);
  }
  // Each mode's top three on the group's boards.
  auto print_group = [&]() {
    static const char* const kModes[6] = {"Deadline", "Evolved", "Sequence", "Waves", "Pacifism", "King"};
    const auto group = online.group_boards();
    for (int m = 0; m < 6; ++m)
      for (size_t i = 0; i < group[size_t(m)].size() && i < 3; ++i)
        std::printf("  %-9s %zu. %-20s %lld\n", kModes[m], i + 1, group[size_t(m)][i].name.c_str(),
                    (long long)group[size_t(m)][i].score);
  };
  if (const std::string error = online.error(); !error.empty()) {
    std::fprintf(stderr, "sync failed: %s\n", error.c_str());
    if (online.paired()) {
      std::printf("the group's boards from the last sync:\n");
      print_group();
    }
    return 1;
  }
  save_score_log(dir, log);
  std::array<LocalBoard, 6> boards;
  boards_from(log, boards);
  save_boards(dir, boards);
  apply_online_progress(profile, progress);
  if (changed) save_profile(dir, profile);
  if (new_achievements) save_achievements(dir, achievements);
  std::printf("synced with %s (%s) as %s: %zu new game(s) from the server, %s, %d new achievement(s)\n",
              online.state().server.c_str(), online.state().group.c_str(), online.state().player_name.c_str(), games,
              changed ? "unlocks or progress added" : "no new unlocks or progress", std::popcount(new_achievements));
  print_group();
  return 0;
}

// The game's sticks from the player's pad, as the player update reads them
// (sub_8204FF00): movement on axes (bit 0 << 1) and +1, firing on bit 1
// and +1, the bomb on the triggers or (bit 2) the bumpers; XInput
// convention (y up positive). `move_right` (the port's Pacifism stick)
// replaces bits 0 and 1: movement on that stick, firing on the other.
Sticks sticks_from(const PadState& p, const Profile& profile, std::optional<bool> move_right = {}) {
  uint32_t controls = profile.controls;
  if (move_right) controls = (controls & ~3u) | (*move_right ? 1u : 2u);
  const size_t mv = (controls & 1) << 1, fr = controls & 2;
  const size_t bomb = (controls & 4) ? 10 : 8;
  auto raw = [](float v) { return clamp16(int(v * 32767.0f)); };
  Sticks s;
  s.move_x = raw(p.axis[mv]);
  s.move_y = raw(-p.axis[mv + 1]);
  s.fire_x = raw(p.axis[fr]);
  s.fire_y = raw(-p.axis[fr + 1]);
  s.left_trigger = uint8_t(std::clamp(int(p.axis[bomb] * 255.0f), 0, 255));
  s.right_trigger = uint8_t(std::clamp(int(p.axis[bomb + 1] * 255.0f), 0, 255));
  return s;
}

// A connected SDL gamepad as the original's axes.
// The face buttons by their labels (A confirms, B goes back, as the
// prompts say) rather than by position: the Switch's default (SDL's Switch
// buttons are positional, its B where an Xbox pad's A is). The Graphics
// page's Buttons row sets it.
#ifdef __SWITCH__
bool g_buttons_by_label = true;
#else
bool g_buttons_by_label = false;
#endif

PadState pad_state(SDL_GameController* pad) {
  PadState p;
  if (!pad) return p;
  p.connected = true;
  auto axis = [&](SDL_GameControllerAxis a) {
    return std::clamp(float(SDL_GameControllerGetAxis(pad, a)) / 32767.0f, -1.0f, 1.0f);
  };
  auto button = [&](SDL_GameControllerButton b) { return SDL_GameControllerGetButton(pad, b) ? 1.0f : 0.0f; };
  // SDL's Y axes point down, as the original's axes 1 and 3.
  p.axis[0] = axis(SDL_CONTROLLER_AXIS_LEFTX);
  p.axis[1] = axis(SDL_CONTROLLER_AXIS_LEFTY);
  p.axis[2] = axis(SDL_CONTROLLER_AXIS_RIGHTX);
  p.axis[3] = axis(SDL_CONTROLLER_AXIS_RIGHTY);
  p.axis[4] = button(SDL_CONTROLLER_BUTTON_DPAD_RIGHT) - button(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
  p.axis[5] = button(SDL_CONTROLLER_BUTTON_DPAD_DOWN) - button(SDL_CONTROLLER_BUTTON_DPAD_UP);
  p.axis[8] = axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT);
  p.axis[9] = axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
  p.axis[10] = button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
  p.axis[11] = button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
  const bool l = g_buttons_by_label;
  p.axis[0xC] = button(l ? SDL_CONTROLLER_BUTTON_B : SDL_CONTROLLER_BUTTON_A);
  p.axis[0xD] = button(l ? SDL_CONTROLLER_BUTTON_A : SDL_CONTROLLER_BUTTON_B);
  p.axis[0xE] = button(l ? SDL_CONTROLLER_BUTTON_Y : SDL_CONTROLLER_BUTTON_X);
  p.axis[0xF] = button(l ? SDL_CONTROLLER_BUTTON_X : SDL_CONTROLLER_BUTTON_Y);
  p.axis[0x10] = button(SDL_CONTROLLER_BUTTON_START);
  p.axis[0x11] = button(SDL_CONTROLLER_BUTTON_BACK);
  return p;
}

// The keyboard as a pad (DIFFERENCES.md "Input devices"): WASD the left
// stick, the arrows the right stick and the D-pad, Space the right
// trigger, Enter A, Escape START while playing and B otherwise, X and Y.
// Escape keeps the button it pressed until it is let go: held on, it
// would otherwise press B on the pause menu it just opened (and resume),
// or START in the game the pause menu's B just resumed.
void keyboard_pad(PadState& p, bool playing) {
  static size_t escape_button = 0;
  const Uint8* k = SDL_GetKeyboardState(nullptr);
  auto set = [&](size_t a, float v) {
    if (v != 0.0f) p.axis[a] = v;
  };
  set(0, float(k[SDL_SCANCODE_D]) - float(k[SDL_SCANCODE_A]));
  set(1, float(k[SDL_SCANCODE_S]) - float(k[SDL_SCANCODE_W]));
  const float rx = float(k[SDL_SCANCODE_RIGHT]) - float(k[SDL_SCANCODE_LEFT]);
  const float ry = float(k[SDL_SCANCODE_DOWN]) - float(k[SDL_SCANCODE_UP]);
  set(2, rx);
  set(3, ry);
  set(4, rx);
  set(5, ry);
  if (k[SDL_SCANCODE_SPACE]) p.axis[9] = 1.0f;
  if (k[SDL_SCANCODE_RETURN]) p.axis[0xC] = 1.0f;
  if (!k[SDL_SCANCODE_ESCAPE]) escape_button = 0;
  else if (!escape_button) escape_button = playing ? 0x10 : 0xD;
  if (escape_button) p.axis[escape_button] = 1.0f;
  if (k[SDL_SCANCODE_X]) p.axis[0xE] = 1.0f;
  if (k[SDL_SCANCODE_Y]) p.axis[0xF] = 1.0f;
  p.connected = true;
}

// An offscreen picture: an RGBA8 texture and its framebuffer.
struct Offscreen {
  GLuint tex = 0, fbo = 0;
  uint32_t w = 0, h = 0;
  void make(uint32_t width, uint32_t height) {
    w = width;
    h = height;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, GLsizei(w), GLsizei(h));
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  }
  void free() {
    if (fbo) glDeleteFramebuffers(1, &fbo);
    if (tex) glDeleteTextures(1, &tex);
    *this = {};
  }
};

// The frame into the framebuffer `target` (w x h; 0 the window's):
// rendered at that size, or with `exact_720p` at 1280 x 720 into
// `frame720` (made on first use) and scaled (bilinear) into the 16:9 area
// of the target. With `smooth`, the frame a fraction `s` of the way from
// the last step to this one (app/smooth.h).
void draw_frame(Renderer& r, GLuint target, uint32_t w, uint32_t h, const Game& g, const UiCanvas& ui,
                bool exact_720p, Offscreen& frame720, SmoothFrames* smooth = nullptr, float s = 1.0f) {
  auto render = [&](GLuint to, uint32_t tw, uint32_t th) {
    if (smooth) smooth->render(r, to, tw, th, g, ui, s);
    else geow2::render(r, to, tw, th, g, ui);
  };
  if (!exact_720p) {
    render(target, w, h);
    return;
  }
  if (!frame720.fbo) frame720.make(1280, 720);
  render(frame720.fbo, 1280, 720);
  uint32_t pw = w, ph = uint32_t(float(w) * 9.0f / 16.0f + 0.5f);
  if (ph > h) {
    ph = h;
    pw = uint32_t(float(h) * 16.0f / 9.0f + 0.5f);
  }
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target);
  glViewport(0, 0, GLsizei(w), GLsizei(h));
  const float black[4] = {0, 0, 0, 1};
  glClearBufferfv(GL_COLOR, 0, black);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, frame720.fbo);
  // Offscreen pictures are top row first, the window's bottom row first.
  const GLint x0 = GLint((w - pw) / 2), y0 = GLint((h - ph) / 2), x1 = x0 + GLint(pw), y1 = y0 + GLint(ph);
  if (target) glBlitFramebuffer(0, 0, 1280, 720, x0, y0, x1, y1, GL_COLOR_BUFFER_BIT, GL_LINEAR);
  else glBlitFramebuffer(0, 0, 1280, 720, x0, GLint(h) - y0, x1, GLint(h) - y1, GL_COLOR_BUFFER_BIT, GL_LINEAR);
}

// The frame as a PNG at `out`, or appended to `raw` as w x h RGBA bytes.
int capture(Renderer& r, const Game& g, const UiCanvas& ui, const fs::path& out, uint32_t w, uint32_t h,
            bool exact_720p = false, std::ofstream* raw = nullptr, SmoothFrames* smooth = nullptr, float s = 1.0f) {
  Offscreen shot, frame720;
  shot.make(w, h);
  draw_frame(r, shot.fbo, w, h, g, ui, exact_720p, frame720, smooth, s);
  std::vector<uint8_t> px(size_t(w) * h * 4);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, shot.fbo);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, GLsizei(w), GLsizei(h), GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  if (raw)
    raw->write(reinterpret_cast<const char*>(px.data()), std::streamsize(px.size()));
  else
    write_png(out, w, h, px);
  shot.free();
  frame720.free();
  return 0;
}

// --inputs: the pads' sticks for each step (index = step number, 1-based);
// a pad without columns is left out.
struct StepInputs {
  std::array<bool, 4> has{};
  std::vector<std::array<Sticks, 4>> steps;
  std::vector<int> phase;  // Sequence's phase after each step, -1 unknown
};

StepInputs load_inputs(const fs::path& path) {
  StepInputs out;
  std::ifstream f(path);
  std::string line;
  if (!std::getline(f, line)) {
    SDL_Log("cannot read the inputs %s", path.string().c_str());
    return out;
  }
  const auto split = [](const std::string& l) {
    std::vector<std::string> v;
    std::stringstream ss(l);
    for (std::string c; std::getline(ss, c, ',');) v.push_back(c);
    return v;
  };
  const std::vector<std::string> head = split(line);
  const auto col = [&](const std::string& name) {
    const auto it = std::find(head.begin(), head.end(), name);
    return it == head.end() ? -1 : int(it - head.begin());
  };
  const int cs = col("step");
  const int cph = col("seq_phase");
  // Per pad: lx, ly, rx, ry, lt, rt.
  std::array<std::array<int, 6>, 4> cols{};
  for (int p = 0; p < 4; ++p) {
    const std::string prefix = p == 0 ? "" : "p" + std::to_string(p) + "_";
    const char* names[6] = {"lx", "ly", "rx", "ry", "lt", "rt"};
    out.has[size_t(p)] = true;
    for (int k = 0; k < 6; ++k) {
      cols[size_t(p)][size_t(k)] = col(prefix + names[k]);
      if (cols[size_t(p)][size_t(k)] < 0) out.has[size_t(p)] = false;
    }
  }
  if (cs < 0 || !out.has[0]) {
    SDL_Log("%s: needs step, lx, ly, rx, ry, lt, rt columns", path.string().c_str());
    out.has = {};
    return out;
  }
  while (std::getline(f, line)) {
    const std::vector<std::string> v = split(line);
    if (int(v.size()) < int(head.size())) continue;
    const int step = std::atoi(v[size_t(cs)].c_str());
    if (step < 0) continue;
    std::array<Sticks, 4> row{};
    for (size_t p = 0; p < 4; ++p) {
      if (!out.has[p]) continue;
      const auto num = [&](int k) { return std::atoi(v[size_t(cols[p][size_t(k)])].c_str()); };
      Sticks& st = row[p];
      st.move_x = clamp16(num(0));
      st.move_y = clamp16(num(1));
      st.fire_x = clamp16(num(2));
      st.fire_y = clamp16(num(3));
      st.left_trigger = uint8_t(std::clamp(num(4), 0, 255));
      st.right_trigger = uint8_t(std::clamp(num(5), 0, 255));
    }
    if (size_t(step) >= out.steps.size()) {
      const std::array<Sticks, 4> hold = out.steps.empty() ? std::array<Sticks, 4>{} : out.steps.back();
      out.steps.resize(size_t(step) + 1, hold);
    }
    out.steps[size_t(step)] = row;
    if (cph >= 0) {
      if (size_t(step) >= out.phase.size()) out.phase.resize(size_t(step) + 1, -1);
      // A blank phase (a row with only the pads) keeps the one before.
      const std::string& ph = v[size_t(cph)];
      out.phase[size_t(step)] = !ph.empty() ? std::atoi(ph.c_str()) : step > 0 ? out.phase[size_t(step) - 1] : -1;
    }
  }
  return out;
}

// The recorded game's Sequence phase moved on from 1 or 5 at this step.
bool transition_at(const StepInputs& in, size_t step) {
  if (step == 0 || step >= in.phase.size()) return false;
  const int a = in.phase[step - 1], b = in.phase[step];
  return (a == 1 && b == 2) || (a == 5 && b == 6);
}

// The sound's hooks into the game. The events behind rate gates or in
// alternating pairs go through the glue with the millisecond clock.
void attach_sound(Game& g, audio::GameAudio& glue, std::function<uint32_t()> clock) {
  g.world->sound = [&glue, clock](audio::Event e) {
    const uint32_t now = clock();
    switch (e) {
      case audio::Event::kPickupGeom1: glue.pickup_geom(now); break;
      case audio::Event::kGateBounceBullet1: glue.gate_bounce_bullet(now); break;
      case audio::Event::kPinRicochet1: glue.pin_ricochet(now); break;
      case audio::Event::kPowerUpEndSpeed:
      case audio::Event::kPowerUpEndSlow:
      case audio::Event::kPowerUpEndMagnet:
      case audio::Event::kPowerUpEndWeapon:
      case audio::Event::kPowerUpEndFreeze: glue.power_up_end(e, now); break;
      default: glue.fire(e); break;
    }
  };
  g.world->repulsar_hit = [&glue, clock]() { glue.repulsar_hit_wall(clock()); };
  g.world->well_hum = [&glue](const Entity* w, int hits) { glue.gravity_well_hits(reinterpret_cast<uintptr_t>(w), hits); };
  g.music = [&g, &glue](bool in_game) { glue.select_music(in_game, g.rules.mode, frozen(g)); };
}

// The sound after a step: sub_82078970 after the wells, then sub_82079BC0.
void sound_step(Game& g, audio::GameAudio& glue, const audio::AudioEngine& sound, float sfx_option,
                float music_option) {
  if (!frozen(g)) glue.gravity_wells_update(kWellMaxHits);
  const GameAudioState a = audio_state(g);
  audio::AudioFrame f;
  f.paused = a.paused;
  f.sfx_option = sfx_option;
  f.music_option = music_option;
  f.distance_from_hill = a.distance_from_hill;
  f.thrust = a.thrust;
  f.magnet_active = a.magnet_active;
  f.player_x = a.player_x;
  f.player_y = a.player_y;
  f.progression_level = a.progression_level;
  f.multiplier = a.multiplier;
  f.score = a.score;
  f.no_enemies = a.no_enemies;
  f.time_left = a.time_left;
  f.level_time_left = a.level_time_left;
  f.bomb_kill_count = a.bomb_kills;
  glue.frame(f);
  g.transition_switch = sound.transition_switch();
}

// --audio-out: interleaved 5.1 float samples as a WAVE_FORMAT_EXTENSIBLE file.
void write_wav(const fs::path& path, const std::vector<float>& samples) {
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  auto u16 = [&](uint32_t v) { f.put(char(v & 0xFF)).put(char(v >> 8 & 0xFF)); };
  auto u32 = [&](uint32_t v) {
    u16(v & 0xFFFF);
    u16(v >> 16);
  };
  const uint32_t data = uint32_t(samples.size() * sizeof(float));
  f.write("RIFF", 4);
  u32(4 + 8 + 40 + 8 + data);
  f.write("WAVEfmt ", 8);
  u32(40);
  u16(0xFFFE);  // WAVE_FORMAT_EXTENSIBLE
  u16(6);
  u32(uint32_t(audio::kSampleRate));
  u32(uint32_t(audio::kSampleRate) * 6 * 4);
  u16(6 * 4);
  u16(32);
  u16(22);
  u16(32);
  u32(0x3F);  // FL FR FC LFE BL BR
  // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT
  const uint8_t guid[16] = {0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
                            0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
  f.write(reinterpret_cast<const char*>(guid), 16);
  f.write("data", 4);
  u32(data);
  f.write(reinterpret_cast<const char*>(samples.data()), std::streamsize(data));
}

int run_headless(Renderer& r, Game& g, int frames, const std::array<Sticks, 4>& sticks,
                 const StepInputs& inputs, int bomb_step, const std::vector<DevSpawn>& spawns, const fs::path& out, uint32_t w, uint32_t h,
                 bool exact_720p, const fs::path& trace_path, const fs::path& rng_path, int rng_step,
                 const fs::path& dump_path, int dump_step, const fs::path& positions_path, const fs::path& data_dir,
                 const fs::path& audio_path, const fs::path& record_path, int record_from, int64_t audio_rng,
                 const fs::path& audio_steps_path, double present_hz) {
  // --trace: after each step, the clock and slot 0's object (x, y, vx,
  // vy) at full precision, as memory reads of the original in an emulator give them.
  std::ofstream trace;
  if (!trace_path.empty()) {
    trace.open(trace_path, std::ios::trunc);
    trace << "step,clock,x,y,vx,vy,rng_index,rng_word0,seq_phase,seq_wait,enemies,particles,units,score,kills,multiplier\n";
  }
  // Type 16 (0x10) is a power-up item; the rest are enemies.
  for (const DevSpawn& d : spawns)
    if (d.type == 0x10)
      g.world->add(std::make_unique<PowerUp>(*g.world, d.x, d.y, 3));
    else
      spawn_enemy(*g.world, d.type, 0.0f, d.x, d.y);
  // --positions: every unit (creation order) after each step, as
  // "step type:x:y ...".
  std::ofstream positions;
  if (!positions_path.empty()) positions.open(positions_path, std::ios::trunc);
  // --audio-out: the sound of each step (800 samples at 48 kHz), with the
  // options' volumes at full and a clock of whole steps.
  audio::AudioEngine sound;
  audio::GameAudio glue(sound);
  std::vector<float> samples;
  int step_now = 0;
  // --audio-steps: a recorded game's audio clock (tools/scripts/mprec.py's
  // <tag>-audio-steps.csv: per step the wall time and the emulator's audio
  // file size), so each step renders as many samples as the recording had
  // and the event gates see its milliseconds. An emulator running slower
  // than 60 steps a second otherwise puts the music's bars, which run on
  // the audio clock, at other steps than the port's 800 samples a step.
  std::vector<int64_t> clock_bytes;
  std::vector<double> clock_t;
  if (!audio_steps_path.empty()) {
    std::ifstream f(audio_steps_path);
    std::string line;
    std::getline(f, line);
    while (std::getline(f, line)) {
      int s = 0;
      double t = 0;
      long long b = 0;
      if (std::sscanf(line.c_str(), "%d,%lf,%lld", &s, &t, &b) != 3 || s < 0) continue;
      if (size_t(s) >= clock_bytes.size()) {
        clock_bytes.resize(size_t(s) + 1, -1);
        clock_t.resize(size_t(s) + 1, 0.0);
      }
      clock_bytes[size_t(s)] = b;
      clock_t[size_t(s)] = t;
    }
  }
  int64_t rendered = 0;
  if (!audio_path.empty()) {
    std::string error;
    if (sound.init(data_dir, &error)) {
      glue.start();
      // --audio-rng: the audio generator as a recorded game began.
      if (audio_rng >= 0) sound.set_random(uint32_t(audio_rng));
      attach_sound(g, glue, [&step_now, &clock_t]() {
        if (size_t(step_now) < clock_t.size()) return uint32_t(600000.0 + clock_t[size_t(step_now)] * 1000.0);
        return uint32_t(uint64_t(step_now) * 50 / 3);
      });
      glue.select_music(true, g.rules.mode, frozen(g));  // the game's start, before the hooks existed
    } else {
      SDL_Log("no sound: %s", error.c_str());
    }
  }
  // --perf: every step is also drawn (offscreen, at --size) and waited
  // for, and the phase times are reported every 600 steps.
  Offscreen prof_target;
  const UiCanvas prof_ui{};
  if (g_profile.on) prof_target.make(w, h);
  // The in-game screen (the HUD), drawn for --record and the final frame.
  Profile profile;
  std::array<LocalBoard, 6> boards;
  Frontend fe(g, g.text, profile, boards, {});
  fe.watch_game();
  // --record: every frame from that step on, as raw RGBA at --size.
  std::ofstream record;
  if (!record_path.empty()) record.open(record_path, std::ios::binary | std::ios::trunc);
  // --present-hz: the frames a display at that rate shows, with smooth
  // motion, as the window paces them (run_window): locked k frames a step
  // at 60 Hz times k, else from the clock.
  SmoothFrames smooth;
  int present_k = 0;
  if (present_hz > 0.0) {
    const int k = int(std::lround(present_hz / 60.0));
    if (k >= 1 && std::fabs(present_hz / k - 60.0) < 0.6) present_k = k;
  }
  double present_pending = kStep;
  for (int i = 0; i < frames; ++i) {
    // By joined index, from each joined pad.
    std::array<Sticks, 4> pads = sticks;
    if (!inputs.steps.empty()) {
      const std::array<Sticks, 4>& row = inputs.steps[std::min(size_t(i) + 1, inputs.steps.size() - 1)];
      for (size_t p = 0; p < 4; ++p)
        if (inputs.has[p]) pads[p] = row[p];
      if (!inputs.phase.empty()) g.transition_switch = transition_at(inputs, size_t(i) + 1) ? 1.0f : 0.0f;
    }
    std::array<Sticks, 4> s{};
    for (int j = 0; j < g.joined_count && j < 4; ++j) s[size_t(j)] = pads[size_t(g.joined_pad[size_t(j)] & 3)];
    if (i == bomb_step) s[0].right_trigger = 255;
    if (prof_target.fbo) {
      {
        PROFILE("frame (cpu)");
        tick(g, std::span<const Sticks>(s.data(), size_t(std::max(g.joined_count, 1))), r);
        // With --present-hz, drawn half way between steps (the blend's cost).
        if (present_hz > 0.0) {
          smooth.after_step(g);
          smooth.render(r, prof_target.fbo, w, h, g, prof_ui, 0.5f);
        } else {
          render(r, prof_target.fbo, w, h, g, prof_ui);
        }
      }
      {
        PROFILE("gpu wait");
        glFinish();
      }
      g_profile.end_frame(i + 1);
      if ((i + 1) % 600 == 0) {
        char label[32];
        std::snprintf(label, sizeof(label), "steps %d-%d", i - 598, i + 1);
        g_profile.report(label);
      }
    } else {
      tick(g, std::span<const Sticks>(s.data(), size_t(std::max(g.joined_count, 1))), r);
    }
    if (sound.loaded()) {
      step_now = i + 1;
      sound_step(g, glue, sound, 1.0f, 1.0f);
      int64_t n = 800;
      const size_t next = size_t(i) + 2;
      if (next < clock_bytes.size() && clock_bytes[next] >= 0 && clock_bytes[1] >= 0)
        n = std::max<int64_t>(0, (clock_bytes[next] - clock_bytes[1]) / 24 - rendered);  // 6 floats a frame
      rendered += n;
      const size_t at = samples.size();
      samples.resize(at + size_t(n) * 6);
      sound.render(samples.data() + at, size_t(n));
    }
    if (present_hz > 0.0 && !prof_target.fbo) smooth.after_step(g);
    if (record.is_open() && i + 1 >= record_from) {
      UiCanvas ui;
      fe.draw(ui);
      if (present_hz <= 0.0) {
        if (capture(r, g, ui, {}, w, h, exact_720p, &record)) return 1;
      } else if (present_k > 0) {
        for (int j = 0; j < present_k; ++j)
          if (capture(r, g, ui, {}, w, h, exact_720p, &record, &smooth, float(j + 1) / float(present_k)))
            return 1;
      } else {
        // The frame that took this step, then those until the next.
        present_pending -= kStep;
        do {
          if (capture(r, g, ui, {}, w, h, exact_720p, &record, &smooth, float(present_pending / kStep)))
            return 1;
          present_pending += 1.0 / present_hz;
        } while (present_pending < kStep);
      }
    }
    // --rng-state: the generator's state read from the original in an
    // emulator (the index, then 624 words, in hex), loaded after that step.
    if (!rng_path.empty() && i + 1 == rng_step) {
      std::ifstream f(rng_path);
      uint32_t words[GameRng::kWords] = {};
      int index = 0;
      f >> std::hex >> index;
      for (auto& wd : words) f >> std::hex >> wd;
      if (f) g.rng.load(words, index);
      else SDL_Log("cannot read the generator state %s", rng_path.string().c_str());
      // With it, the spawner state the game drew before that step
      // (0x8219DDA0, 0x30 bytes in hex, big-endian), when the file exists.
      fs::path sp = rng_path;
      sp.replace_filename(rng_path.stem().string() + "-spawner.txt");
      if (std::ifstream sf(sp); sf) {
        uint8_t b[0x30] = {};
        for (auto& v : b) {
          unsigned x = 0;
          sf >> std::hex >> x;
          v = uint8_t(x);
        }
        if (sf) {
          auto u32 = [&](int o) { return uint32_t(b[o]) << 24 | uint32_t(b[o + 1]) << 16 | uint32_t(b[o + 2]) << 8 | b[o + 3]; };
          auto f32 = [&](int o) {
            const uint32_t v = u32(o);
            float r;
            std::memcpy(&r, &v, 4);
            return r;
          };
          WaveSpawner& ws = g.waves;
          for (int k = 0; k < 4; ++k) {
            ws.side[k] = int(u32(4 * k));
            ws.full[k] = b[0x10 + k] != 0;
          }
          ws.index = int(u32(0x14));
          ws.flip = b[0x18] != 0;
          ws.current_full = b[0x19] != 0;
          ws.progress = f32(0x1C);
          ws.timer = f32(0x20);
          ws.state = int(u32(0x24));
          ws.group_type = int(u32(0x28));
          ws.group_count = int(u32(0x2C));
        }
      }
    }
    // --dump: every unit (creation order) after that step: type, x, y.
    if (!dump_path.empty() && i + 1 == dump_step) {
      std::ofstream f(dump_path, std::ios::trunc);
      for (const auto& e : g.world->entities) {
        if (!e->unit_based || (e->flags & kEntityRemoved)) continue;
        char line[128];
        std::snprintf(line, sizeof(line), "%d %.9g %.9g\n", e->type, double(e->x), double(e->y));
        f << line;
      }
    }
    if (positions.is_open()) {
      positions << (i + 1);
      for (const auto& e : g.world->entities) {
        if (!e->unit_based || (e->flags & kEntityRemoved)) continue;
        char u[96];
        std::snprintf(u, sizeof(u), " %d:%.9g:%.9g", e->type, double(e->x), double(e->y));
        positions << u;
      }
      // Then the shots: x:y:vx:vy.
      positions << " |";
      for (const Bullet& b : g.bullets) {
        if (b.removed) continue;
        char u[128];
        std::snprintf(u, sizeof(u), " %.9g:%.9g:%.9g:%.9g", double(b.x), double(b.y), double(b.vx), double(b.vy));
        positions << u;
      }
      // Then the geoms (type 0x22): x:y:vx:vy.
      positions << " |";
      for (const auto& e : g.world->entities) {
        if (e->type != 0x22 || (e->flags & kEntityRemoved)) continue;
        char u[128];
        std::snprintf(u, sizeof(u), " %.9g:%.9g:%.9g:%.9g", double(e->x), double(e->y), double(e->vx), double(e->vy));
        positions << u;
      }
      positions << '\n';
    }
    if (trace.is_open()) {
      const PlayerMotion& m = g.ships[0].motion;
      char line[256];
      std::snprintf(line, sizeof(line), "%d,%.9g,%.9g,%.9g,%.9g,%.9g,%d,%08x,%d,%.9g,%d,%zu,", i + 1,
                    double(g.elapsed), double(m.x), double(m.y), double(m.vx), double(m.vy), g.rng.index(),
                    g.rng.word(0), g.sequence.phase, double(g.sequence.wait), g.world->enemy_count,
                    g.world->particles.size());
      trace << line;
      // The units by type code, as memread.py unitsteps writes them.
      std::map<int, int> types;
      for (const auto& e : g.world->entities)
        if (e->unit_based && !(e->flags & kEntityRemoved)) ++types[e->type];
      bool first = true;
      for (const auto& [t, n] : types) {
        trace << (first ? "" : ";") << t << ':' << n;
        first = false;
      }
      trace << ',' << g.world->records[0].score << ',' << g.world->records[0].kills << ','
            << g.world->records[0].multiplier << '\n';
    }
  }
  if (record.is_open()) SDL_Log("recorded %d frames of %ux%u to %s", std::max(0, frames - std::max(record_from, 1) + 1),
                                w, h, record_path.string().c_str());
  UiCanvas ui;
  fe.draw(ui);
  if (!out.empty() && capture(r, g, ui, out, w, h, exact_720p)) return 1;
  SDL_Log("wrote %s after %d steps: player at (%.3f, %.3f), heading %.4f, camera (%.3f, %.3f) zoom %.3f, %zu bullets, "
          "%zu entities, score %lld x%d, %zu particles, %zu debris, %zu linger quads, %d deaths, %d bombs left, "
          "%d bomb kills, %d lives%s; sequence phase %d level %d",
          out.string().c_str(), frames, g.ships[0].motion.x, g.ships[0].motion.y, g.ships[0].motion.heading,
          g.camera.x, g.camera.y, g.camera.zoom, g.bullets.size(), g.world->entities.size(),
          (long long)g.world->records[0].score, g.world->records[0].multiplier, g.world->particles.size(),
          g.world->debris.size(), g.linger_lines.body.size() / 4, g.recs[0].deaths, g.recs[0].bombs,
          g.world->bomb_kills, g.recs[0].lives, g.over ? ", game over" : "", g.sequence.phase, g.sequence.level);
  if (sound.loaded()) {
    write_wav(audio_path, samples);
    double sum[6] = {};
    float peak[6] = {};
    for (size_t k = 0; k < samples.size(); ++k) {
      sum[k % 6] += double(samples[k]) * samples[k];
      peak[k % 6] = std::max(peak[k % 6], std::fabs(samples[k]));
    }
    const double n = double(samples.size() / 6);
    SDL_Log("audio: %s, RMS / peak FL %.4f/%.3f FR %.4f/%.3f C %.4f/%.3f LFE %.4f/%.3f BL %.4f/%.3f BR %.4f/%.3f",
            audio_path.string().c_str(), std::sqrt(sum[0] / n), peak[0], std::sqrt(sum[1] / n), peak[1],
            std::sqrt(sum[2] / n), peak[2], std::sqrt(sum[3] / n), peak[3], std::sqrt(sum[4] / n), peak[4],
            std::sqrt(sum[5] / n), peak[5]);
  }
  if (g.multiplayer) {
    for (int k = 0; k < g.ship_count; ++k) {
      const Ship& s = g.ships[size_t(k)];
      SDL_Log("ship %d: pads %d/%d, number %d, record %d, colour %d, at (%.3f, %.3f)%s", k,
              g.joined_pad[size_t(s.pilot)], g.joined_pad[size_t(s.copilot)], s.number, s.record, s.colour,
              s.motion.x, s.motion.y, s.life.alive() ? "" : ", out");
    }
    for (int rec = 0; rec < g.record_count; ++rec)
      SDL_Log("record %d: score %lld x%d, %d lives, rank %d%s", rec, (long long)g.world->records[size_t(rec)].score,
              g.world->records[size_t(rec)].multiplier, g.recs[size_t(rec)].lives, g.recs[size_t(rec)].rank,
              g.recs[size_t(rec)].tie ? " (tie)" : "");
    for (int pad = 0; pad < 4; ++pad)
      if (g.lobby[size_t(pad)].joined)
        SDL_Log("pad %d: rank %d, +%d, total %d", pad, g.lobby[size_t(pad)].last_rank, g.lobby[size_t(pad)].last_points,
                g.lobby[size_t(pad)].total);
  }
  return 0;
}

// --online-preview: the online scores in a fixed state, for captures of
// their screens (no server): "unpaired", "editing" (typing the address),
// "waiting" (a pairing code), "failed", "paired", "boards", "modes" (the
// mode select's tiles with the group's boards, every mode unlocked) or
// "results" (the game over screen after a game of Deadline).
struct PreviewOnline : OnlineMenu {
  std::string state;
  explicit PreviewOnline(std::string s) : state(std::move(s)) {}
  bool paired() const override {
    return state == "paired" || state == "modes" || state == "results" || state.rfind("boards", 0) == 0;
  }
  std::string server() const override { return "https://geow2-scores.example.workers.dev"; }
  std::string player() const override { return "Ace"; }
  std::string group() const override { return "Friday Night Grid"; }
  std::string status() const override { return "last synced at 2026-10-19 23:25"; }
  std::string set_server(const std::string&) override { return ""; }
  void start_pairing() override {}
  Pairing pairing() const override {
    Pairing p;
    if (state == "failed") {
      p.state = Pairing::kFailed;
      p.error = "server not found";
    } else {
      p.state = Pairing::kWaiting;
      p.code = "KQ7M-3XPH";
      p.url = "https://geow2-scores.example.workers.dev/pair/KQ7M3XPH";
    }
    return p;
  }
  void cancel_pairing() override {}
  void unpair() override {}
  void sync_now() override {}
  std::string player_id() const override { return "p-ace"; }
  std::array<std::vector<GroupRow>, 6> boards() const override {
    std::array<std::vector<GroupRow>, 6> b;
    b[0] = {{"p-kim", "Kim", 1840250, 9, 0}, {"p-ace", "Ace", 1392405, 8, 0}, {"p-jo", "Jo", 905110, 6, 0},
            {"p-rob", "Robbie", 411500, 4, 0}};
    if (state == "modes") {
      // A long board (Ace low on it), and one Ace has no score on.
      b[1] = {{"p-kim", "Kim", 3514865, 9, 0},    {"p-jo", "Jo", 2821060, 8, 0},       {"p-rob", "Robbie", 2795535, 7, 0},
              {"p-mae", "Maettes", 2003265, 6, 0}, {"p-cj", "EagleOne CJ", 1697605, 5, 0}, {"p-sam", "Sam", 1155000, 4, 0},
              {"p-ace", "Ace", 880400, 3, 0},      {"p-lee", "Lee", 412000, 2, 0}};
      b[4] = {{"p-jo", "Jo", 9245275, 9, 0}, {"p-kim", "Kim", 6436725, 7, 0}};
    }
    return b;
  }
};

int run_frontend_headless(Renderer& r, Game& g, int frames, const std::vector<Press>& presses,
                          const fs::path& out, uint32_t w, uint32_t h, const std::string& online_preview) {
  Profile profile;
  if (online_preview == "modes") {
    profile.unlocked = 0x3F;
    profile.progress.fill(1);
  }
  if (online_preview == "results") {
    // A finished game of Deadline by the preview's player.
    g.rules.mode = 0;
    g.tables[0].insert(1276745, 8, "Ace");
  }
  std::array<LocalBoard, 6> boards;
  // Smooth motion's Settings item, on, and the Pacifism stick's Controls
  // item, left; never saved.
  bool smooth = true, pacifism_right = false;
  Frontend::Hooks hooks;
  hooks.smooth = [&]() { return smooth; };
  hooks.set_smooth = [&](bool on) { smooth = on; };
  hooks.pacifism_right = [&]() { return pacifism_right; };
  hooks.set_pacifism_right = [&](bool right) { pacifism_right = right; };
  Frontend fe(g, g.text, profile, boards, hooks);
  PreviewOnline preview(online_preview);
  if (!online_preview.empty()) fe.set_online(&preview);
  fe.boot();
  for (int i = 0; i < frames; ++i) {
    // Pad 0 and every pad a press names are connected throughout.
    std::array<PadState, 4> pads{};
    pads[0].connected = true;
    for (const Press& p : presses) pads[size_t(p.pad)].connected = true;
    for (const Press& p : presses) {
      if (p.frame != i) continue;
      PadState& ps = pads[size_t(p.pad)];
      switch (p.axis) {
        case -1: ps.axis[5] = -1.0f; break;
        case -2: ps.axis[5] = 1.0f; break;
        case -3: ps.axis[4] = -1.0f; break;
        case -4: ps.axis[4] = 1.0f; break;
        default: ps.axis[size_t(p.axis)] = p.value; break;
      }
    }
    debug_camera_frame(g, pads[0].axis.data());
    fe.frame(pads);
    // The Online scores screens once the intro is over.
    if (!online_preview.empty() && i == frames / 2) fe.preview_online(online_preview);
    tick(g, {}, r);
  }
  UiCanvas ui;
  fe.draw(ui);
  if (!fe.qr_text().empty()) r.set_ui_texture(kTexQr, qr_image(fe.qr_text()));
  r.tuning.bloom_level = g.bloom_level;
  if (capture(r, g, ui, out, w, h)) return 1;
  SDL_Log("wrote %s after %d frames: flow state %d, %zu UI quads", out.string().c_str(), frames, g.flow,
          ui.lines.body.size() / 4);
  return 0;
}

// The display settings (display.txt in the profile folder): one
// "name value" per line.
struct Display {
  bool fullscreen = false;
  bool exact_720p = false;  // render at 1280 x 720 and scale to the window
  bool vsync = true;
  bool smooth = true;  // smooth motion above 60 Hz (app/smooth.h)
};

Display load_display(const fs::path& dir) {
  Display d;
  std::ifstream f(dir / "display.txt");
  std::string name;
  int value = 0;
  while (f >> name >> value) {
    if (name == "fullscreen") d.fullscreen = value != 0;
    else if (name == "exact720p") d.exact_720p = value != 0;
    else if (name == "vsync") d.vsync = value != 0;
    else if (name == "smooth") d.smooth = value != 0;
  }
  return d;
}

void save_display(const fs::path& dir, const Display& d) {
  std::ostringstream f;
  f << "fullscreen " << int(d.fullscreen) << "\nexact720p " << int(d.exact_720p) << "\nvsync " << int(d.vsync)
    << "\nsmooth " << int(d.smooth) << '\n';
  save_text(dir / "display.txt", f.str());
}

// The port's control settings beside the profile's own (controls.txt in
// the profile folder): one "name value" per line.
// Also the Graphics page's settings.
struct PortControls {
  bool pacifism_right = false;  // Pacifism moves with the right stick
  int rumble = 2;               // 0 off, 1 low, 2 medium, 3 high
  bool fps = false;             // the frame rate in the corner
  bool exact_bloom = false;     // the original's exact bloom reads (slower)
  bool xbox_buttons = false;    // the Switch: buttons by position, the Xbox 360 pad's picture
  int scale = 0;                // the picture drawn at auto, 100, 90, 80 or 70% and scaled up (pipelined only)
};

constexpr float kScales[5] = {0.0f, 1.0f, 0.9f, 0.8f, 0.7f};  // 0: auto

PortControls load_port_controls(const fs::path& dir) {
  PortControls c;
  std::ifstream f(dir / "controls.txt");
  std::string name;
  int value = 0;
  while (f >> name >> value) {
    if (name == "pacifismright") c.pacifism_right = value != 0;
    else if (name == "rumble") c.rumble = std::clamp(value, 0, 3);
    else if (name == "fps") c.fps = value != 0;
    else if (name == "exactbloom") c.exact_bloom = value != 0;
    else if (name == "xboxbuttons") c.xbox_buttons = value != 0;
    else if (name == "scale") c.scale = std::clamp(value, 0, 4);
  }
  return c;
}

void save_port_controls(const fs::path& dir, const PortControls& c) {
  std::ostringstream f;
  f << "pacifismright " << int(c.pacifism_right) << "\nrumble " << c.rumble << "\nfps " << int(c.fps)
    << "\nexactbloom " << int(c.exact_bloom) << "\nxboxbuttons " << int(c.xbox_buttons) << "\nscale " << c.scale
    << '\n';
  save_text(dir / "controls.txt", f.str());
}

// A Retina display's full resolution on macOS (elsewhere as before: the
// window's own pixel size).
#ifdef __APPLE__
constexpr Uint32 kHighDensity = SDL_WINDOW_ALLOW_HIGHDPI;
#else
constexpr Uint32 kHighDensity = 0;
#endif

int run_window(SDL_Window* window, Renderer& r, Game& g, const fs::path& data_dir, const fs::path& profile_dir,
               Display display) {
  SDL_SetWindowFullscreen(window, display.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
  SDL_ShowWindow(window);
#if !defined(_WIN32) && !defined(__APPLE__)
  // The window's icon from geow2.png beside the shaders (Windows takes the
  // executable's icon resource, macOS the bundle's).
  try {
    const Bytes png = read_file(resource_dir() / "geow2.png");
    if (const std::optional<Image> icon = decode_png(png)) {
      if (SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(const_cast<uint8_t*>(icon->rgba.data()),
                                                              int(icon->width), int(icon->height), 32,
                                                              int(icon->width * 4), SDL_PIXELFORMAT_RGBA32)) {
        SDL_SetWindowIcon(window, s);
        SDL_FreeSurface(s);
      }
    }
  } catch (const std::exception&) {
  }
#endif
  // Vsync (the default), or immediate presentation when the driver has it.
  // GEOW2_VSYNC=0 or 1 overrides (no vsync: tearing, but the raw frame rate).
  if (const char* e = std::getenv("GEOW2_VSYNC")) display.vsync = std::atoi(e) != 0;
  SDL_GL_SetSwapInterval(display.vsync ? 1 : 0);
  // The exact 720p render target, scaled into the window.
  Offscreen frame720;
  // Pipelined: each frame drawn into `pipe` and put in the window after the
  // next frame's steps, so the GPU draws it while the CPU runs them (one
  // frame later on screen). On the Switch the CPU's ~11 ms and the GPU's
  // ~9 ms one after the other missed the vblank (frames of 33 ms); side by
  // side they fit. GEOW2_PIPELINE=0 or 1 chooses (on by default on the
  // Switch only).
  Offscreen pipe;
  // Resolution Auto: 5% down when frames miss the refresh (3 or more in a
  // second), 5% back up after 10 s without one; 70 to 100%.
  float auto_k = 1.0f;
  int auto_frames = 0, auto_missed = 0, auto_clean = 0;
#ifdef __SWITCH__
  bool pipeline = true;
#else
  bool pipeline = false;
#endif
  if (const char* e = std::getenv("GEOW2_PIPELINE")) pipeline = std::atoi(e) != 0;
  Profile profile = load_profile(profile_dir);
  const std::string device = device_id(profile_dir);
  ScoreLog score_log = load_score_log(profile_dir, device);
  if (!fs::exists(profile_dir / "scores.log")) save_score_log(profile_dir, score_log);
  std::array<LocalBoard, 6> boards;
  boards_from(score_log, boards);
  bool running = true;
  Frontend::Hooks hooks;
  hooks.save_profile = [&]() { save_profile(profile_dir, profile); };
  hooks.save_boards = [&]() { save_boards(profile_dir, boards); };
  hooks.smooth = [&]() { return display.smooth; };
  hooks.set_smooth = [&](bool on) {
    display.smooth = on;
    save_display(profile_dir, display);
  };
  PortControls port_controls = load_port_controls(profile_dir);
  hooks.pacifism_right = [&]() { return port_controls.pacifism_right; };
  hooks.set_pacifism_right = [&](bool right) {
    port_controls.pacifism_right = right;
    save_port_controls(profile_dir, port_controls);
  };
  // The Graphics page (Options), applied at once and saved.
  auto apply_port = [&]() {
    r.set_exact_bloom(port_controls.exact_bloom);
#ifdef __SWITCH__
    g_buttons_by_label = !port_controls.xbox_buttons;
    g_split_pad = !port_controls.xbox_buttons;
    // The Controls pages' picture: the port's Switch pad, or the original's.
    try {
      if (port_controls.xbox_buttons) {
        if (std::optional<Image> img = decode_tga(read_file(data_dir / "files" / "controller.tga")))
          r.set_ui_texture(kTexController, *img);
      } else {
        static const uint8_t kSwitchPad[] = {
#include "app/switch_pad.inc"
        };
        if (std::optional<Image> img = decode_tga(kSwitchPad)) r.set_ui_texture(kTexController, *img);
      }
    } catch (const std::exception&) {
    }
#endif
  };
  apply_port();
  auto port_row = [&](std::string name, std::vector<std::string> choices, std::function<int()> get,
                      std::function<void(int)> set) {
    hooks.graphics.push_back({std::move(name), std::move(choices), std::move(get), [&, set](int v) {
                                set(v);
                                save_port_controls(profile_dir, port_controls);
                                apply_port();
                              }});
  };
#ifdef __SWITCH__
  port_row("Resolution", {"Auto", "100%", "90%", "80%", "70%"}, [&] { return port_controls.scale; },
           [&](int v) { port_controls.scale = v; });
#endif
  port_row("Bloom", {"Fast", "Exact"}, [&] { return int(port_controls.exact_bloom); },
           [&](int v) { port_controls.exact_bloom = v != 0; });
  port_row("Frame rate", {"Hidden", "Shown"}, [&] { return int(port_controls.fps); },
           [&](int v) { port_controls.fps = v != 0; });
  port_row("Rumble", {"Off", "Low", "Medium", "High"}, [&] { return port_controls.rumble; },
           [&](int v) { port_controls.rumble = v; });
#ifdef __SWITCH__
  port_row("Buttons", {"Switch", "Xbox"}, [&] { return int(port_controls.xbox_buttons); },
           [&](int v) { port_controls.xbox_buttons = v != 0; });
#endif
  // The online scores: a sync after each game (once the game's unlock
  // progress is in the profile, later in the same frame), when the game
  // starts, and every five minutes in the menus.
  Online online(profile_dir);
  bool sync_soon = online.paired();
  uint64_t last_sync = 0;
  hooks.scored = [&](int mode, int64_t score, int multiplier, const std::string& name) {
    score_log.add({new_event_id(), mode, score, multiplier, int64_t(std::time(nullptr)), device, name});
    save_score_log(profile_dir, score_log);
    sync_soon = true;
  };
  struct OnlineAdapter : OnlineMenu {
    Online& o;
    std::function<void()> sync;
    OnlineAdapter(Online& on, std::function<void()> s) : o(on), sync(std::move(s)) {}
    bool paired() const override { return o.paired(); }
    std::string server() const override { return o.state().server; }
    std::string player() const override { return o.state().player_name; }
    std::string group() const override { return o.state().group; }
    std::string status() const override { return o.status(); }
    std::string set_server(const std::string& typed) override {
      if (typed.empty()) return "";
      const std::string base = server_base(typed);
      if (base.empty()) return "That isn't a web address. It looks like geow2-scores.example.workers.dev.";
      o.set_server(base);
      return "";
    }
    void start_pairing() override { o.start_pairing(o.state().server, Online::device_name()); }
    Pairing pairing() const override {
      const Online::PairingView v = o.pairing();
      Pairing p;
      p.state = Pairing::State(int(v.state));
      p.code = v.code;
      p.url = v.url;
      p.error = v.error;
      return p;
    }
    void cancel_pairing() override { o.cancel_pairing(); }
    void unpair() override { o.unpair(); }
    void sync_now() override { sync(); }
    std::string player_id() const override { return o.state().player_id; }
    std::array<std::vector<GroupRow>, 6> boards() const override { return o.group_boards(); }
  };
  OnlineAdapter online_menu(online, [&]() { sync_soon = true; });
  hooks.quit = [&]() { running = false; };
  // The sound: the AOBJ graphs over the extracted waves, mixed in 5.1.
  boot_log("loading the sound");
  audio::AudioEngine sound;
  std::string sound_error;
  bool has_sound = sound.init(data_dir, &sound_error);
  if (!has_sound) SDL_Log("no sound: %s", sound_error.c_str());
  boot_log("sound loaded");
  audio::AudioDevice output;
  // Without an output nothing would drain the engine's message queue (a
  // device lost later is replaced by SDL, which keeps pulling).
  if (has_sound && !output.open(sound)) has_sound = false;
  audio::GameAudio glue(sound);
  if (has_sound) {
    glue.start();
    attach_sound(g, glue, []() { return uint32_t(SDL_GetTicks()); });
  }
  Frontend fe(g, g.text, profile, boards, hooks);
#ifndef __SWITCH__  // no online scores on the Switch (no libcurl): the menu item stays hidden
  fe.set_online(&online_menu);
#endif
  g.achieved = load_achievements(profile_dir);
  g.unlocked = [&](uint32_t bit) {
    save_achievements(profile_dir, g.achieved);
    fe.achievement_unlocked(bit);
  };
  // A finished sync: the player's games from other devices, and their
  // unlocks and achievements, into this profile.
  auto apply_online = [&]() {
    OnlineProgress progress = online_progress(profile, g.achieved);
    uint32_t achieved = g.achieved;
    const auto a = online.update(score_log, progress, achieved);
    if (!a) return;
    if (a->new_games) {
      save_score_log(profile_dir, score_log);
      boards_from(score_log, boards);
      save_boards(profile_dir, boards);
    }
    if (a->progress) {
      apply_online_progress(profile, progress);
      save_profile(profile_dir, profile);
    }
    if (achieved != g.achieved) {
      g.achieved = achieved;
      save_achievements(profile_dir, g.achieved);
    }
  };
  bool text_input = false, keyboard_quiet = false;
  std::string qr_shown;  // the pairing QR code in texture kTexQr
  fe.boot();
  std::array<SDL_GameController*, 4> pads{};
  // Rumble (the Graphics page's strength): a pad, or every pad (-1, a
  // single-player game, which any pad may be playing).
  g.world->rumble = [&](int pad, float low, float high, int ms) {
    static const float kStrength[4] = {0.0f, 0.35f, 0.7f, 1.0f};
    const float k = kStrength[std::clamp(port_controls.rumble, 0, 3)];
    if (k <= 0.0f) return;
    for (int i = 0; i < 4; ++i)
      if (pads[size_t(i)] && (pad < 0 || pad == i))
        SDL_GameControllerRumble(pads[size_t(i)], Uint16(std::min(low * k, 1.0f) * 65535.0f),
                                 Uint16(std::min(high * k, 1.0f) * 65535.0f), Uint32(ms));
  };
  UiCanvas ui;
  // The frame rate shown in the corner (the Graphics page): over the last
  // half second.
  double fps_shown = 0.0;
  float shown_scale = 1.0f;  // the picture's scale, with the fps
  uint64_t fps_since = ticks_ns();
  int fps_frames = 0;
  uint64_t last = ticks_ns();
  double pending = 0.0;
  // Pacing. The original takes one step per vblank. With vsync on a
  // display at 60 Hz or a whole multiple of it (59.94, 120, 240, ...) the
  // steps lock to the refresh: one every `frames_per_step` presented
  // frames, so frame-time jitter never shows as a doubled or missing step.
  // Other rates (or vsync off) step from real time, with frame times
  // snapped to the refresh period first.
  double refresh = 0.0;
  int frames_per_step = 0;
  int frame_in_step = 0;
  auto read_refresh = [&]() {
    refresh = 0.0;
    frames_per_step = 0;
    SDL_DisplayMode m{};
    if (SDL_GetCurrentDisplayMode(SDL_GetWindowDisplayIndex(window), &m) == 0) refresh = double(m.refresh_rate);
    if (display.vsync && refresh > 0.0) {
      const int k = int(std::lround(refresh / 60.0));
      if (k >= 1 && std::fabs(refresh / k - 60.0) < 0.6) frames_per_step = k;
    }
  };
  read_refresh();
  // Smooth motion (app/smooth.h): on unless turned off or the display takes
  // one step per refresh (60 Hz), where it would change nothing.
  SmoothFrames smooth;
  bool smoothing = false;
  // The last frame reached the swapchain. A minimised or hidden window can
  // hand back no image without waiting for a vblank, so the refresh lock
  // only counts presented frames; the others step from real time.
  bool presented = true;
  // The system UI stand-in (Frontend::set_system_ui): minimised, hidden,
  // covered, or the focus elsewhere.
  bool minimised = false, unfocused = false;
  // A slot whose pad was pulled counts as gone for one step, though the
  // keyboard (slot 0) or a spare pad taking the slot keeps it connected.
  std::array<bool, 4> pulled{};
  auto open_pads = [&]() {
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
      if (!SDL_IsGameController(i) || SDL_GameControllerFromInstanceID(SDL_JoystickGetDeviceInstanceID(i)))
        continue;  // already open
      for (auto& p : pads)
        if (!p) {
          p = SDL_GameControllerOpen(i);
          break;
        }
    }
  };
  while (running) {
    SDL_Event e;
    {  // the events and pads
    PROFILE("events");
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_QUIT) running = false;
      if (e.type == SDL_WINDOWEVENT) switch (e.window.event) {
          case SDL_WINDOWEVENT_MINIMIZED:
          case SDL_WINDOWEVENT_HIDDEN:
            minimised = true;
            break;
          case SDL_WINDOWEVENT_RESTORED:
          case SDL_WINDOWEVENT_MAXIMIZED:
          case SDL_WINDOWEVENT_SHOWN:
          case SDL_WINDOWEVENT_EXPOSED:
            minimised = false;
            break;
          case SDL_WINDOWEVENT_FOCUS_LOST:
            unfocused = true;
            break;
          case SDL_WINDOWEVENT_FOCUS_GAINED:
            unfocused = false;
            break;
          case SDL_WINDOWEVENT_DISPLAY_CHANGED:
            read_refresh();
            break;
          default:
            break;
        }
      if (e.type == SDL_DISPLAYEVENT) read_refresh();
      const SDL_Keysym& key = e.key.keysym;
      if (e.type == SDL_KEYDOWN && !e.key.repeat &&
          (key.scancode == SDL_SCANCODE_F11 || (key.scancode == SDL_SCANCODE_RETURN && (key.mod & KMOD_ALT)) ||
           // macOS's own shortcut, Ctrl+Cmd+F
           (key.scancode == SDL_SCANCODE_F && (key.mod & KMOD_CTRL) && (key.mod & KMOD_GUI)))) {
        display.fullscreen = !display.fullscreen;
        SDL_SetWindowFullscreen(window, display.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        save_display(profile_dir, display);
        read_refresh();
      }
      // Typing into a text field (the Online scores screen's address).
      if (fe.text_entry()) {
        if (e.type == SDL_TEXTINPUT) fe.type(e.text.text);
        if (e.type == SDL_KEYDOWN) {
          if (key.sym == SDLK_BACKSPACE) fe.text_key(Frontend::TextKey::kBackspace);
          if (key.sym == SDLK_RETURN || key.sym == SDLK_KP_ENTER) fe.text_key(Frontend::TextKey::kEnter);
          if (key.sym == SDLK_ESCAPE) fe.text_key(Frontend::TextKey::kEscape);
          // Ctrl+V, or Cmd+V on a Mac.
          if (key.sym == SDLK_v && (key.mod & (KMOD_CTRL | KMOD_GUI))) {
            if (char* clip = SDL_GetClipboardText()) {
              fe.paste(clip);
              SDL_free(clip);
            }
          }
        }
      }
      if (e.type == SDL_CONTROLLERDEVICEADDED) open_pads();
      if (e.type == SDL_CONTROLLERDEVICEREMOVED) {
        for (size_t i = 0; i < pads.size(); ++i)
          if (pads[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads[i])) == e.cdevice.which) {
            SDL_GameControllerClose(pads[i]);
            pads[i] = nullptr;
            pulled[i] = true;
          }
        open_pads();  // a fifth pad takes the freed slot
      }
    }
    }
    platform::frame();
    fe.set_system_ui(minimised || unfocused || !platform::focused());
    // (Before the clock is read: a frame without a command buffer loses no
    // steps, the next one catches up.)
    // Fixed 1/60 s frames from real time: the front end, then the
    // simulation step (the main loop's order, sub_82037E00).
    const uint64_t now = ticks_ns();
    double dt = double(now - last) / 1e9;
    last = now;
    int steps = 0;
    // Smooth motion: how far from the last step to this one the frame is
    // drawn (1: this step as it is).
    const bool smooth_now = display.smooth && frames_per_step != 1;
    if (smooth_now != smoothing) {
      smoothing = smooth_now;
      smooth.reset();
    }
    float between = 1.0f;
    if (frames_per_step > 0 && presented) {
      // Locked to the refresh (a frame that misses a vblank slows the
      // game, as on the console).
      if (++frame_in_step >= frames_per_step) {
        frame_in_step = 0;
        steps = 1;
      }
      // The step's frame shows 1/k of the way, the last before the next
      // step this step.
      between = float(frame_in_step + 1) / float(frames_per_step);
    } else {
      if (refresh > 0.0) {
        // Snap to whole refresh periods when close.
        const double period = 1.0 / refresh;
        const double n = std::round(dt / period);
        if (n >= 1.0 && std::fabs(dt - n * period) < 0.25 * period) dt = n * period;
      }
      pending += dt;
      while (pending >= kStep && steps < 8) {
        pending -= kStep;
        ++steps;
      }
      if (pending > kStep) pending = 0.0;
      // The time since the last step, in steps.
      between = float(std::clamp(pending / kStep, 0.0, 1.0));
    }
    for (int n = 0; n < steps; ++n) {
      PROFILE("step+audio");
      std::array<PadState, 4> state{};
      for (size_t i = 0; i < 4; ++i) state[i] = platform::pad_live(int(i)) ? pad_state(pads[i]) : PadState{};
      // The keyboard is a pad except while it types, and until the keys
      // that ended the typing are let go (else Enter or Escape would act
      // on the menu too).
      if (fe.text_entry()) keyboard_quiet = true;
      if (keyboard_quiet) {
        const Uint8* k = SDL_GetKeyboardState(nullptr);
        keyboard_quiet = fe.text_entry() || k[SDL_SCANCODE_RETURN] || k[SDL_SCANCODE_KP_ENTER] || k[SDL_SCANCODE_ESCAPE];
      }
      if (!keyboard_quiet) keyboard_pad(state[0], g.flow == 2);
      else state[0].connected = true;
      for (size_t i = 0; i < 4; ++i)
        if (pulled[i]) {
          state[i].connected = false;
          pulled[i] = false;
        }
      // The debug free camera after the pad poll, before the menus
      // (0x82037E3C).
      debug_camera_frame(g, state[0].axis.data());
      fe.frame(state);
      // Each joined index's pad (one profile's stick settings for all; in
      // Pacifism, mode 4, the port's Pacifism stick).
      std::array<Sticks, 4> s{};
      const std::optional<bool> move_right =
          g.rules.mode == 4 ? std::optional<bool>(port_controls.pacifism_right) : std::nullopt;
      if (g.flow == 2)
        for (int j = 0; j < g.joined_count && j < 4; ++j)
          s[size_t(j)] = sticks_from(state[size_t(g.joined_pad[size_t(j)] & 3)], profile, move_right);
      tick(g, std::span<const Sticks>(s.data(), size_t(std::max(g.joined_count, 1))), r);
      if (smoothing) smooth.after_step(g);
      if (has_sound) sound_step(g, glue, sound, profile.sound_volume, profile.music_volume);
    }
    // The online scores, between frames.
    if (fe.text_entry() != text_input) {
      text_input = fe.text_entry();
      if (text_input) SDL_StartTextInput();
      else SDL_StopTextInput();
    }
    apply_online();
    if (online.paired() && g.flow != 2 && SDL_GetTicks() - last_sync > 5 * 60 * 1000) sync_soon = true;
    if (sync_soon && online.paired() && !online.syncing()) {
      online.sync(score_log, online_progress(profile, g.achieved));
      sync_soon = false;
      last_sync = SDL_GetTicks();
    }
    PROFILE("ui+draw+present");
    ui.clear();
    fe.draw(ui);
    if (port_controls.fps) {
      ++fps_frames;
      const uint64_t t = ticks_ns();
      if (t - fps_since >= 500000000ull) {
        fps_shown = double(fps_frames) * 1e9 / double(t - fps_since);
        fps_since = t;
        fps_frames = 0;
      }
      static const float kColour[4] = {0.3f, 1.0f, 0.3f, 1.0f};
      g.font.left(ui.lines, 6.0f, 4.0f, 7.0f, 7.0f, kColour,
                  shown_scale < 0.999f ? format("%.0f fps %.0f%%", fps_shown, shown_scale * 100.0f)
                                       : format("%.0f fps", fps_shown));
    }
    if (fe.qr_text() != qr_shown) {
      qr_shown = fe.qr_text();
      if (!qr_shown.empty()) r.set_ui_texture(kTexQr, qr_image(qr_shown));
    }
    r.tuning.bloom_level = g.bloom_level;
    int w = 0, h = 0;
    SDL_GL_GetDrawableSize(window, &w, &h);
    presented = w > 0 && h > 0;
    if (presented && pipeline) {
      if (pipe.fbo) {
        // The last frame's picture (top row first) to the window (bottom row
        // first), then shown.
        {
          PROFILE("present: copy to window");
          glBindFramebuffer(GL_READ_FRAMEBUFFER, pipe.fbo);
          glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
          glViewport(0, 0, w, h);
          glBlitFramebuffer(0, 0, GLint(pipe.w), GLint(pipe.h), 0, h, w, 0, GL_COLOR_BUFFER_BIT,
                            pipe.w == uint32_t(w) ? GL_NEAREST : GL_LINEAR);
        }
        PROFILE("present: swap");
        SDL_GL_SwapWindow(window);
      }
      // The Graphics page's Resolution: drawn smaller, scaled up above.
      if (port_controls.scale == 0) {
        auto_missed += dt > 0.025;
        if (++auto_frames == 60) {
          if (auto_missed >= 3) {
            auto_k = std::max(0.7f, auto_k - 0.05f);
            auto_clean = 0;
          } else if (auto_missed == 0 && ++auto_clean >= 10) {
            auto_k = std::min(1.0f, auto_k + 0.05f);
            auto_clean = 0;
          }
          auto_frames = auto_missed = 0;
        }
      }
      const float k = port_controls.scale == 0 ? auto_k : kScales[std::clamp(port_controls.scale, 0, 4)];
      shown_scale = k;
      const uint32_t pw = uint32_t(float(w) * k + 0.5f), ph = uint32_t(float(h) * k + 0.5f);
      if (pipe.w != pw || pipe.h != ph) {
        pipe.free();
        pipe.make(pw, ph);
      }
      draw_frame(r, pipe.fbo, pw, ph, g, ui, display.exact_720p, frame720, smoothing ? &smooth : nullptr, between);
      {
        PROFILE("flush");
        glFlush();  // to the GPU now: it draws while the next steps run
      }
      static bool first = true;
      if (first) boot_log("first frame"), first = false;
    } else if (presented) {
      draw_frame(r, 0, uint32_t(w), uint32_t(h), g, ui, display.exact_720p, frame720, smoothing ? &smooth : nullptr,
                 between);
      PROFILE("swap");
      SDL_GL_SwapWindow(window);
    } else {
      SDL_Delay(4);  // minimised: nothing waits for a vblank, do not spin
    }
    if (g_profile.on) {
      // --perf in the window: a report every 600 presented frames, and
      // every frame with more or fewer than one step.
      if (steps > 1 || dt > 0.04)
        std::printf("frame with %d steps, %.2f ms since the last\n", steps, dt * 1000.0);
      g_profile.end_frame(-1, 1e9);
      static int frames_shown = 0;
      static uint64_t since = ticks_ns();
      if (++frames_shown % 600 == 0) {
        const uint64_t t = ticks_ns();
        SDL_Log("fps %.1f over the last 600 frames", 600.0 * 1e9 / double(t - since));
        since = t;
        g_profile.report(refresh > 0.0 ? "window" : "window (refresh unknown)");
      }
    }
  }
  pipe.free();
  frame720.free();
  for (auto& p : pads)
    if (p) SDL_GameControllerClose(p);
  return 0;
}

// A language code (en, de, fr, es, it) to the game's number; 0 for others.
int language_code(const std::string& code) {
  const std::string c = code.substr(0, 2);
  if (c == "en") return 1;
  if (c == "de") return 3;
  if (c == "fr") return 4;
  if (c == "es") return 5;
  if (c == "it") return 6;
  return 0;
}

// --press names: the axis (negative: a D-pad direction) and its value.
std::pair<int, float> button_axis(const std::string& b) {
  if (b == "a") return {0xC, 1.0f};
  if (b == "b") return {0xD, 1.0f};
  if (b == "x") return {0xE, 1.0f};
  if (b == "y") return {0xF, 1.0f};
  if (b == "start") return {0x10, 1.0f};
  if (b == "back") return {0x11, 1.0f};
  if (b == "lb") return {0xA, 1.0f};
  if (b == "rb") return {0xB, 1.0f};
  if (b == "lt") return {8, 1.0f};
  if (b == "rt") return {9, 1.0f};
  // Full sticks; their y axes are negative up (sub_82037EA0).
  if (b == "ls-left") return {0, -1.0f};
  if (b == "ls-right") return {0, 1.0f};
  if (b == "ls-up") return {1, -1.0f};
  if (b == "ls-down") return {1, 1.0f};
  if (b == "rs-left") return {2, -1.0f};
  if (b == "rs-right") return {2, 1.0f};
  if (b == "rs-up") return {3, -1.0f};
  if (b == "rs-down") return {3, 1.0f};
  if (b == "up") return {-1, 1.0f};
  if (b == "down") return {-2, 1.0f};
  if (b == "left") return {-3, 1.0f};
  if (b == "right") return {-4, 1.0f};
  return {0xC, 1.0f};
}

}  // namespace

int main(int argc, char** argv) {
  g_boot = ticks_ns();
  attach_parent_console();
  // GEOW2_ARGS: more options, space-separated (the Switch has no command
  // line; env.txt sets it).
  static std::vector<std::string> extra;
  static std::vector<char*> args(argv, argv + argc);
  if (const char* e = std::getenv("GEOW2_ARGS")) {
    std::istringstream in(e);
    for (std::string a; in >> a;) extra.push_back(a);
    for (std::string& a : extra) args.push_back(a.data());
    argc = int(args.size());
    argv = args.data();
    SDL_Log("GEOW2_ARGS: %s", e);
  }
  // The data folder: --data, else "data" next to the program (next to
  // geow2.app on macOS), else "data" in the user folder.
  fs::path data_dir = fs::path(SDL_GetBasePath() ? SDL_GetBasePath() : "") / "data";
  bool data_given = false;
  fs::path profile_dir;
  int frames = -1;
  Sticks sticks;
  std::array<std::optional<Sticks>, 4> pad_sticks{};
  std::array<LobbyPad, 4> lobby{};
  bool versus = false, multiplayer = false;
  fs::path screenshot;
  fs::path trace_path, rng_path, dump_path, inputs_path, positions_path, audio_path, record_path, audio_steps_path;
  int record_from = 1;
  double present_hz = 0.0;
  fs::path merge_from;
  std::string online_pair;
  std::string online_preview;
  bool online_sync = false;
  int rng_step = -1, dump_step = -1;
  uint32_t shot_w = 1280, shot_h = 720;
  int64_t seed = -1;
  int64_t crt_state = -1;  // --crt-state: the C runtime rand()'s state at the start, in hex
  int64_t audio_rng = -1;  // --audio-rng: the audio generator's state as the game starts, in hex
  int bomb_step = -1;
  int mode = 0;
  int start_level = -1;
  bool frontend = false;
  int fullscreen = -1, exact_720p = -1, vsync = -1, smooth = -1;  // -1: as saved
  int language = 0;  // 0: the system's (windowed) or English (headless)
  std::vector<DevSpawn> spawns;
  std::vector<Press> presses;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--data" && i + 1 < argc) {
      data_dir = argv[++i];
      data_given = true;
    } else if (a == "--profile" && i + 1 < argc) profile_dir = argv[++i];
    else if (a == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
    else if (a == "--screenshot" && i + 1 < argc) screenshot = argv[++i];
    else if (a == "--seed" && i + 1 < argc) seed = std::atoll(argv[++i]);
    else if (a == "--mode" && i + 1 < argc) mode = std::clamp(std::atoi(argv[++i]), 0, 5);
    else if (a == "--level" && i + 1 < argc) start_level = std::clamp(std::atoi(argv[++i]), 0, 19);
    else if (a == "--frontend") frontend = true;
    else if (a == "--trace" && i + 1 < argc) trace_path = argv[++i];
    else if (a == "--inputs" && i + 1 < argc) inputs_path = argv[++i];
    else if (a == "--emulator-rounding") emulator_rounding = true;
    else if (a == "--perf") g_profile.on = true;
    else if (a == "--crt-state" && i + 1 < argc) crt_state = int64_t(std::strtoul(argv[++i], nullptr, 16));
    else if (a == "--positions" && i + 1 < argc) positions_path = argv[++i];
    else if (a == "--audio-out" && i + 1 < argc) audio_path = argv[++i];
    else if (a == "--audio-rng" && i + 1 < argc) audio_rng = int64_t(std::strtoul(argv[++i], nullptr, 16));
    else if (a == "--audio-steps" && i + 1 < argc) audio_steps_path = argv[++i];
    else if (a == "--merge-profile" && i + 1 < argc) merge_from = argv[++i];
    else if (a == "--online-pair" && i + 1 < argc) online_pair = argv[++i];
    else if (a == "--online-sync") online_sync = true;
    else if (a == "--online-preview" && i + 1 < argc) online_preview = argv[++i];
    else if (a == "--record" && i + 2 < argc) {
      record_path = argv[++i];
      record_from = std::atoi(argv[++i]);
    }
    else if (a == "--present-hz" && i + 1 < argc) present_hz = std::atof(argv[++i]);
    else if (a == "--rng-state" && i + 2 < argc) {
      rng_path = argv[++i];
      rng_step = std::atoi(argv[++i]);
    } else if (a == "--dump" && i + 2 < argc) {
      dump_step = std::atoi(argv[++i]);
      dump_path = argv[++i];
    }
    else if (a == "--language" && i + 1 < argc) language = language_code(argv[++i]);
    else if (a == "--fullscreen" || a == "--windowed") fullscreen = a == "--fullscreen";
    else if (a == "--720p" || a == "--native") exact_720p = a == "--720p";
    else if (a == "--vsync" || a == "--no-vsync") vsync = a == "--vsync";
    else if (a == "--smooth" || a == "--no-smooth") smooth = a == "--smooth";
    else if (a == "--press" && i + 2 < argc) {
      // <button>[:<pad>]
      const int f = std::atoi(argv[++i]);
      const std::string b = argv[++i];
      const size_t colon = b.find(':');
      const int pad = colon == std::string::npos ? 0 : std::clamp(std::atoi(b.c_str() + colon + 1), 0, 3);
      const auto [axis, value] = button_axis(b.substr(0, colon));
      presses.push_back({f, axis, pad, value});
    } else if (a == "--size" && i + 2 < argc) {
      // Up to 8K (the capture's download buffer is w x h x 4 bytes).
      shot_w = uint32_t(std::clamp(std::atoi(argv[++i]), 1, 7680));
      shot_h = uint32_t(std::clamp(std::atoi(argv[++i]), 1, 4320));
    } else if (a == "--stick" && i + 2 < argc) {
      sticks.move_x = clamp16(std::atoi(argv[++i]));
      sticks.move_y = clamp16(std::atoi(argv[++i]));
    } else if (a == "--spawn" && i + 3 < argc) {
      const int type = std::atoi(argv[++i]);
      const float x = float(std::atof(argv[++i]));
      const float y = float(std::atof(argv[++i]));
      spawns.push_back({type, x, y});
    } else if (a == "--bomb" && i + 1 < argc) {
      bomb_step = std::atoi(argv[++i]);
    } else if (a == "--trigger" && i + 1 < argc) {
      // The right trigger held at this raw value (0-255) on every step.
      sticks.right_trigger = uint8_t(std::clamp(std::atoi(argv[++i]), 0, 255));
    } else if (a == "--fire" && i + 2 < argc) {
      sticks.fire_x = clamp16(std::atoi(argv[++i]));
      sticks.fire_y = clamp16(std::atoi(argv[++i]));
    } else if (a == "--player" && i + 3 < argc) {
      const int pad = std::clamp(std::atoi(argv[++i]), 0, 3);
      lobby[size_t(pad)].joined = true;
      lobby[size_t(pad)].team = std::clamp(std::atoi(argv[++i]), 0, 3);
      lobby[size_t(pad)].role = std::clamp(std::atoi(argv[++i]), 0, 2);
      multiplayer = true;
    } else if (a == "--versus") {
      versus = true;
    } else if ((a == "--pad-stick" || a == "--pad-fire") && i + 3 < argc) {
      const int pad = std::clamp(std::atoi(argv[++i]), 0, 3);
      Sticks& p = pad_sticks[size_t(pad)] ? *pad_sticks[size_t(pad)] : pad_sticks[size_t(pad)].emplace(sticks);
      const int16_t x = clamp16(std::atoi(argv[++i])), y = clamp16(std::atoi(argv[++i]));
      if (a == "--pad-stick") {
        p.move_x = x;
        p.move_y = y;
      } else {
        p.fire_x = x;
        p.fire_y = y;
      }
    } else if (a == "--version") {
      std::printf("geow2 %s\n", GEOW2_VERSION);
      return 0;
    } else {
      // --help and --help-dev print to stdout and succeed; anything else
      // unknown is an error.
      const bool help = a == "--help" || a == "-h", dev = a == "--help-dev";
      FILE* out = help || dev ? stdout : stderr;
      std::fprintf(out,
                   "geow2 %s\n"
                   "usage: geow2 [--data <data-dir>] [--profile <dir>] [--fullscreen | --windowed]\n"
                   "             [--720p | --native] [--vsync | --no-vsync] [--smooth | --no-smooth]\n"
                   "             [--language en|de|fr|es|it] [--version] [--help-dev]\n"
                   "       geow2 [--profile <dir>] --merge-profile <another device's profile folder>\n"
                   "       geow2 [--profile <dir>] --online-pair <score server> | --online-sync\n",
                   GEOW2_VERSION);
      if (dev)
        std::fprintf(out,
                     "development (headless runs; see the comment at the top of src/app/main.cpp):\n"
                     "  geow2 --frames <n> (--screenshot <png> | --audio-out <wav>) [--size <w> <h>] [--seed <n>]\n"
                     "        [--mode <0-5>] [--level <0-19>] [--stick <x> <y>] [--fire <x> <y>] [--bomb <step>]\n"
                     "        [--spawn <type> <x> <y>]... [--player <pad> <team> <role>]... [--versus]\n"
                     "        [--pad-stick <pad> <x> <y>] [--pad-fire <pad> <x> <y>] [--inputs <csv>]\n"
                     "        [--rng-state <file> <step>] [--crt-state <hex>] [--emulator-rounding]\n"
                     "        [--trace <csv>] [--positions <file>] [--dump <step> <file>] [--perf]\n"
                     "        [--record <raw-file> <first-step> [--present-hz <rate>]]\n"
                     "  geow2 --frames <n> --screenshot <png> --frontend [--press <frame> <button>]...\n"
                     "        [--online-preview unpaired|editing|waiting|failed|paired|boards|modes|results]\n"
                     "  geow2 [--data <dir>] --setup-preview <png> | --setup-from <package>\n");
      return help || dev ? 0 : 2;
    }
  }
  // --frames with --screenshot, --audio-out or --record runs without a window.
  const bool headless = frames >= 0 && (!screenshot.empty() || !audio_path.empty() || !record_path.empty());
  // The GPU device needs the video subsystem even when no window is opened.
  if (SDL_Init(headless ? SDL_INIT_VIDEO : (SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER)) != 0) {
    SDL_Log("SDL_Init: %s", SDL_GetError());
    return 1;
  }
  // Sound on its own, so that a machine without an audio device still
  // plays (silently).
  if (!headless && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) SDL_Log("no audio: %s", SDL_GetError());
  if (profile_dir.empty()) {
    char* pref = SDL_GetPrefPath("geow2", "geow2");
    profile_dir = pref ? fs::path(pref) : fs::path("profile");
    SDL_free(pref);
  }
  if (!merge_from.empty()) {
    const int rc = merge_profile(profile_dir, merge_from);
    SDL_Quit();
    return rc;
  }
  if (!online_pair.empty() || online_sync) {
    const int rc = online_command(profile_dir, online_pair);
    SDL_Quit();
    return rc;
  }
  Game game;
  // The language: --language, else the system's first preferred one the
  // game has (the console language in the original), English when headless.
  if (language == 0 && !headless)
    if (const char* l = platform::system_language()) language = language_code(l);
  if (language == 0 && !headless) {
    if (SDL_Locale* locales = SDL_GetPreferredLocales()) {
      for (const SDL_Locale* l = locales; l->language && language == 0; ++l) language = language_code(l->language);
      SDL_free(locales);
    }
  }
  if (!data_given && !fs::exists(data_dir)) {
    // geow2.app/Contents/Resources/ is the base path in a bundle: the folder
    // holding the app comes first.
    const fs::path base = fs::path(SDL_GetBasePath() ? SDL_GetBasePath() : "").parent_path();
    const fs::path app = base.parent_path().parent_path();
    if (app.extension() == ".app" && fs::exists(app.parent_path() / "data")) data_dir = app.parent_path() / "data";
  }
  if (!data_given && !fs::exists(data_dir)) {
    char* pref = SDL_GetPrefPath("geow2", "geow2");
    if (pref && fs::exists(fs::path(pref) / "data")) data_dir = fs::path(pref) / "data";
    SDL_free(pref);
  }
  boot_log("loading the data");
  if (!load(game, data_dir, seed, mode, language == 0 ? 1 : language)) {
    // Started from a desktop there is no console to read the log from.
    if (!headless) {
      const std::string msg = "The game's data was not found in\n" + data_dir.string() +
                              "\n\nCreate it once from your copy of the game:\n"
                              "  geow2-extract unpack <your LIVE package or extracted folder> \"" +
                              data_dir.string() + "\"\n\nor start the game with --data <folder>.";
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "geow2", msg.c_str(), nullptr);
    }
    return 1;
  }
  // Level.StartLevel (value 0x8219D458) for development: Sequence starts at
  // that level (sub_82039628 sets both the level and the one shown).
  // (After a multiplayer start, which resets Sequence.)
  if (multiplayer) {
    game.lobby = lobby;
    start_multiplayer(game, mode, versus);
  }
  if (start_level >= 0) game.sequence.level = game.sequence.shown_level = start_level;
  // OpenGL 4.3 core (with ARB_clip_control): a hidden window's context
  // for runs without one.
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
  const bool tv = platform::docked();
  SDL_Window* window = SDL_CreateWindow("geow2", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                        headless ? 64 : tv ? 1920 : 1280, headless ? 64 : tv ? 1080 : 720,
                                        SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE | kHighDensity);
  SDL_GLContext gl = window ? SDL_GL_CreateContext(window) : nullptr;
  if (!gl || !gl_load()) {
    SDL_Log("no OpenGL 4.3: %s", SDL_GetError());
    if (!headless) {
      const std::string msg = std::string("No usable graphics device (the game needs OpenGL 4.3):\n") + SDL_GetError();
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "geow2", msg.c_str(), nullptr);
    }
    return 1;
  }
  SDL_Log("GL: %s / %s", reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
          reinterpret_cast<const char*>(glGetString(GL_VERSION)));
  Renderer::error_boxes = !headless;
  Renderer renderer;
  boot_log("data loaded; graphics");
  if (!renderer.init()) return 1;
  renderer.load_ui_textures(data_dir / "files");
  // The Controls pages' picture: the port's own drawing of a pad with the
  // Switch's buttons (tools/make_pad.py) on the Switch, the original's
  // Xbox 360 pad elsewhere; GEOW2_PAD=switch or xbox chooses.
  {
    const char* pad = std::getenv("GEOW2_PAD");
#ifdef __SWITCH__
    const bool switch_pad = !pad || std::string_view(pad) != "xbox";
#else
    const bool switch_pad = pad && std::string_view(pad) == "switch";
#endif
    static const uint8_t kSwitchPad[] = {
#include "app/switch_pad.inc"
    };
    if (switch_pad)
      if (std::optional<Image> img = decode_tga(kSwitchPad)) renderer.set_ui_texture(kTexController, *img);
    g_split_pad = switch_pad;
  }
  for (size_t i = 0; i < game.achievements.size() && i < 12; ++i)
    renderer.set_ui_texture(kTexAchievement0 + int(i), game.achievements[i].icon);
  int rc;
  if (headless && frontend) {
    rc = run_frontend_headless(renderer, game, frames, presses, screenshot, shot_w, shot_h, online_preview);
  } else if (headless) {
    std::array<Sticks, 4> per_pad{};
    for (size_t p = 0; p < 4; ++p) per_pad[p] = pad_sticks[p] ? *pad_sticks[p] : sticks;
    const StepInputs inputs = inputs_path.empty() ? StepInputs{} : load_inputs(inputs_path);
    if (crt_state >= 0) game.world->crt.set_state(uint32_t(crt_state));
    rc = run_headless(renderer, game, frames, per_pad, inputs, bomb_step, spawns, screenshot, shot_w, shot_h,
                      exact_720p == 1, trace_path, rng_path, rng_step, dump_path, dump_step, positions_path, data_dir,
                      audio_path, record_path, record_from, audio_rng, audio_steps_path, present_hz);
    SDL_Log("crt state %08x", game.world->crt.state());
  } else {
    Display d = load_display(profile_dir);
    if (fullscreen >= 0) d.fullscreen = fullscreen != 0;
    if (exact_720p >= 0) d.exact_720p = exact_720p != 0;
    if (vsync >= 0) d.vsync = vsync != 0;
    if (smooth >= 0) d.smooth = smooth != 0;
    if (fullscreen >= 0 || exact_720p >= 0 || vsync >= 0 || smooth >= 0) save_display(profile_dir, d);
    rc = run_window(window, renderer, game, data_dir, profile_dir, d);
  }
  renderer.release();
  SDL_GL_DeleteContext(gl);
  SDL_DestroyWindow(window);
  SDL_Quit();
  return rc;
}
