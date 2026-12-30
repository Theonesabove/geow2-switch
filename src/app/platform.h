#pragma once

// What the Switch build does differently (app/switch.cpp); nothing elsewhere.
namespace geow2::platform {

#ifdef __SWITCH__
// Once a frame: writes the buffered log out every 250 ms.
void frame();
// False while the HOME menu or sleep has the console (the game pauses).
bool focused();
// SDL lists every controller slot; only those with a controller count.
bool pad_live(int index);
// Docked (the TV, 1920 x 1080) rather than handheld (1280 x 720). SDL
// resizes the window when this changes, not for the mode it starts in.
bool docked();
// The console's language as a code ("en", "de", ...), or null.
const char* system_language();
#else
inline void frame() {}
inline bool focused() { return true; }
inline bool pad_live(int) { return true; }
inline bool docked() { return false; }
inline const char* system_language() { return nullptr; }
#endif

}  // namespace geow2::platform
