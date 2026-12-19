# FLUXLINE — anti-gravity racing for the Sega Master System

An original anti-gravity racer in the spirit of the 90s futuristic racers. It has its own name, ships, teams, track and art, and no names, logos or assets from any existing series.

* 3 laps of the **Neon Causeway**, a 2 km closed circuit, against 3 AI rivals
* Boost pads, wall bounces, airbrake, lap and race timer, position, best lap, results screen
* Synthwave title tune and engine/boost/impact sound effects on the PSG

## Controls

| Pad | Action |
|---|---|
| Left / Right | steer |
| Button 1 | thrust (hold), and start on the title or results screen |
| Button 2 | airbrake: turns tighter and sheds speed |

Holding 1 during the countdown gives you a rolling start.

## How it is made

**The track is pre-rendered from 3D polygons.** `tools/track.py` builds the circuit as real 3D geometry: a Catmull-Rom centreline, undulating elevation, banked corners, barriers, lane markings, boost pads, pylons, start-gate towers and roadside blocks (55k triangles). `tools/render.c` is a z-buffered software rasterizer. From a chase camera at every metre of the lap, it renders all 2048 views with a cylindrical projection and 2×2 supersampling, straight to SMS palette indices. `tools/encode_nt.py` turns those frames into a stream that treats VRAM as a **tile cache**: tiles are stored flip-canonical, any cell whose new tile is already in VRAM costs only a 2-byte nametable write, and only genuinely new tiles are uploaded (into slots nothing on screen is using, so no half-drawn tiles). Each step spends a fixed cycle budget on the cells with the most wrong pixels, oldest errors first. The stream is linear and covers the whole race (grid, 3 laps, run-out), so there is no seam at the lap line. `tools/romcheck.py` replays the stream from the ROM bytes and compares it pixel-for-pixel with the emulator's screen. At runtime the player's position *seeks* the stream, so the picture always follows the simulation.

**The ships are pre-rendered 3D models.** `tools/ships.py` defines an original twin-pontoon hovercraft in polygons. It renders the craft with the same camera model the track uses, in 3 bank angles for the player and 3 sizes × 3 liveries for the rivals, then resolves the renders into sprite tiles. The title-screen ship comes from the same model.

**The sidecar.** For every track position there is a 128-byte record that gives where the road centreline lands on screen at 24 distances ahead. Ships are placed on the curving, undulating road through it. Collisions, curves and pads run against tables, never against pixels.

**Screen:** HUD rows locked at the top, a sky and mountains that h-scroll with the camera heading, the 256×88 streamed track window (a line interrupt resets the scroll), and a speed bar.

**Runtime:** C with devkitSMS/SMSlib (SDCC). The stream decoder (`src/trackstream.c`) is hand-written Z80 that parses steps in place. It does unpaced `OUTI` inside VBlank and a paced loop outside it. Sprites go through its own fast SAT path. Opponent AI runs at 30 Hz, interleaved with sprite redraws, so a frame fits in 60 Hz.

## Build

```sh
make assets    # 3D track -> frames -> tile stream; ships -> sprites; title (≈20 s)
make           # -> fluxline.sms (4 MB, Sega mapper)
make playtest  # headless smstest: boot, title, race, steering, walls, boost, 3 laps, results
```

Needs SDCC ≥ 4.2, devkitSMS in `~/.devkitsms`, Python 3 with numpy and Pillow, and gcc.
