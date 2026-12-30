# geow2 for Nintendo Switch

A native homebrew port of [geow2](https://github.com/techknight/geow2), the reverse-engineered
reimplementation of Geometry Wars: Retro Evolved 2 (Xbox 360 / XBLA, 2008), to the Nintendo Switch.

> **Bring your own game.** Neither this repository nor its releases contain anything from the game. You need
> your own copy of the Xbox Live Arcade release (title ID 584108FF), turned into a data folder on a PC.

## Highlights

- **All six modes**: Deadline, King, Evolved, Pacifism, Waves and Sequence, with the original's menus,
  rules screens, unlocks, local score boards and achievements.
- **60 fps at full resolution**: 1280×720 handheld, 1920×1080 docked, at the stock GPU clock.
- **Local multiplayer for up to 4 players**, versus and co-op, on Joy-Con, Pro Controller or handheld.
- **The game's timing is untouched**: one step per 60 Hz frame, as on the Xbox 360.

## Added for the Switch

- **Options > Graphics**, a new page in the game's own Options screen:
  - **Resolution**: Auto (default: lowers the render resolution a little, down to 70%, only while frames
    run late, then goes back up), or fixed 100 / 90 / 80 / 70%.
  - **Bloom**: Fast (default; the GPU's filtering) or Exact (the original's arithmetic, slower).
  - **Frame rate**: shows the fps (and the render resolution when it is below 100%).
  - **Rumble**: Off, Low, Medium or High. HD Rumble, on the player's own controller, when a ship dies, a
    bomb goes off or a gravity well bursts.
  - **Buttons**: Switch layout (A confirms, B goes back) or Xbox positions.
- **Switch wording**: on-screen prompts and the controls page show the Switch's buttons; the controller
  diagram is drawn as two Joy-Con.
- **Achievement pop-ups** when an achievement unlocks, in the game's style.
- **The console's language**: English, German, French, Spanish or Italian, following System Settings.
- **Pauses on the HOME menu and sleep**, as the original pauses on the Xbox guide.

## Removed or turned off

- **Online scores and Xbox Live** features: there is no service to talk to, so their menu entries are hidden.
- **Window and display options** (fullscreen, smooth motion above 60 Hz): the Switch always runs at 60 Hz.

## Requirements

- A Nintendo Switch running [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere).
- **Title takeover**, not applet mode: the game keeps its sound in memory (about 300 MB). Open the
  homebrew menu by holding **R** while starting any installed game, not from the Album.
- A data folder made from your own copy of the game (see the README).

## Known limitations

- **Applet mode** (the Album) does not have enough memory.
- **Startup** takes about 9 seconds: the sound is loaded up front.
- **One sideways Joy-Con per player** is not supported yet; each player needs a pair, a Pro Controller or
  handheld mode.

## Credits

- [techknight/geow2](https://github.com/techknight/geow2) (MIT): the reimplementation this port is built on.
- [devkitPro](https://devkitpro.org), libnx, SDL2 and Mesa (nouveau) for the Switch.
- Geometry Wars: Retro Evolved 2 is by Bizarre Creations. This is an unofficial fan project, not affiliated
  with or endorsed by the game's owners.
