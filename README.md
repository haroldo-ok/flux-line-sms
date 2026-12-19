# FLUXLINE — anti-gravity racing for the Sega Master System

FLUXLINE is an original anti-gravity racer in the spirit of the 90s futuristic racers. The name, hovercraft, rival liveries, circuits, logo, art and music are all original. It uses no names, logos or assets from any existing series.

* **Four circuits**, each with its own colour palette, against three AI rivals over three laps
* **Vertical loops** and **corkscrews**, plus hairpins, S-bends, hill crests and boost straights
* Tracks are built from **reusable pre-rendered video pieces**
* A track-select screen with a live preview of each circuit in its own colours
* Boost pads, wall bounces, an airbrake, a rolling start
* HUD with lap, position and race timer; a speed bar that turns colour while boosting
* Results screen with finishing position, race time, best lap and wall hits
* Five original tunes on the PSG — one for each circuit plus a menu theme — and engine, boost and impact sound effects

## Circuits

| Circuit | Look | Features | Music |
|---|---|---|---|
| Neon Causeway | Night city: violet sky, teal ground, red barriers | 1 loop, hairpin, S-bend, crest | Night Circuit |
| Solar Rift | Desert day: pale sky, sand, orange barriers | Corkscrew, 2 crests, hairpin | Mirage Run |
| Glacier Spire | Ice field: blue sky, snow, navy barriers | Loop and corkscrew | Ice Cathedral |
| Verdant Helix | Jungle dusk: green sky, yellow barriers | 2 loops, corkscrew, 2 hairpins | Canopy Funk |

Each lap is about 1.7–2.0 km.

## Controls

| Pad | Action |
|---|---|
| Left / Right | Steer; choose a circuit on the select screen |
| Button 1 | Thrust (hold). Confirms on the title, select and results screens. |
| Button 2 | Airbrake: turns tighter and sheds speed. Goes back from the select screen. |

Holding button 1 during the countdown revs the engine and gives you a rolling start. Tight corners push the craft outward, so brake for the hairpins. Hitting a wall bounces you off and costs speed. Drive over the chevron pads for a boost. The select screen remembers the circuit you raced last, and plays each circuit's tune as you browse.

## Running it

`FLUXLINE.sms` is a 2 MB ROM that uses the standard Sega mapper. It runs in Emulicious, MEKA and other accurate Master System emulators.

It has been tested in the headless `smstest` emulator (see Testing), but not yet on real hardware.

## How it works

### Tracks are made of reusable pieces

The game has a library of 13 pieces: start, straight, three boost straights (left, centre and right lane), left and right 90° curves, left and right hairpins, S-bend, hill crest, loop and corkscrew. A circuit is just an ordered list of pieces plus a palette. The game plays the pieces one after another, so the same footage appears many times within a lap and across all four circuits.

Each piece is pre-rendered without knowing what comes before or after it. That works because of two rules:

* **Every piece starts with the same 40 m canonical straight:** identical lane dashes, pylons and level road.
* **The camera only sees 40 m of track ahead.** When a piece is rendered, whatever lies past its end is drawn as that same canonical straight.

So the first frame of every piece is the same picture, the "junction view" J. The last frames of a piece also show exactly what the next piece's lead-in looks like, whichever piece that is. `tools/pieces.py` checks that all 13 pieces start on a pixel-identical view.

### Pieces: built from 3D polygons

`tools/pieces.py` builds each piece as real 3D geometry, about 76,000 triangles in total. A piece's path is a moving frame (forward, right and up vectors) integrated metre by metre from yaw, pitch and roll rates:

* **Curves** use yaw, with the road surface banked into the turn.
* **Hill crests** pitch up, then down, then level out.
* **Corkscrews** roll the road a full 360° around its centreline.
* **Loops** are built parametrically: the road pitches through a full turn, about 48 m high, with a smooth 18 m sideways shift so the exit runs beside the entry. Support struts hold up the crown.

On top of the road: barriers with outer faces, the deck's underside (visible from inside loops), lane markings, pylons, boost pads, the start gate, and blocks out in the field.

### Rendering

`tools/render.c` is a z-buffered software rasterizer that renders every piece frame, 1,710 frames of 256×160 pixels:

* The camera follows the road's own orientation, so loops pitch it and corkscrews roll it.
* It uses a cylindrical projection with 2×2 supersampling and writes palette roles directly, not colours.
* The sky and ground are drawn per pixel from each ray's real-world elevation, so they tilt and flip with the camera. The horizon band continues just below the horizon to hide the 40 m draw-distance cut.

Because the frames store palette *roles* (sky, ground, road, barrier, boost and so on), the same piece footage takes on a completely different look on each circuit just by loading that circuit's palette.

### Encoding: a VRAM tile cache with a pinned junction state

`tools/encode_pieces.py` turns each piece into a stream of small per-metre steps:

* The 372 video-memory tile slots act as a cache shared by all 640 cells of the view.
* Tiles are stored in a canonical orientation; the nametable's flip bits restore the original.
* If a cell's new tile is already in video memory, the step only rewrites that cell's 2-byte nametable entry. Genuinely new tiles go into slots no on-screen cell is using, so a half-written tile is never visible.
* Each step has a fixed CPU-cycle budget, spent on the cells with the most wrong pixels first, with long-wrong cells ranked higher so stale cells always get cleaned up.
* **The junction view's 87 tiles are pinned** in fixed slots for the whole race. Every piece's last step returns the nametable to exactly J's. So at every join the visible state is identical, whichever piece came before, and each piece's stream only references pinned slots or slots it filled itself.

All 13 pieces fit in about 780 KB: a 466 KB shared tile dictionary plus 300 KB of steps. The old single-track stream needed 2 MB for one circuit.

Average pixel error is under 0.2% on straights, 1–2% on curves and crests, and about 4% on loops and corkscrews. In loops and corkscrews the whole screen rotates at once, so the stream briefly lags behind and shows a stair-stepped edge.

### Ships: pre-rendered 3D models

`tools/ships.py` defines an original twin-pontoon hovercraft as polygons and renders it with the same camera model as the track:

* **Player:** three bank angles (left, level, right), 32×16 pixels each
* **Rivals:** three liveries (gold, azure, lime), each at three distance sizes: 24×16, 16×8 and 8×8

The large ship on the title screen comes from the same model.

### Placing ships on the road: the sidecar

Every piece frame has a 128-byte record giving, for 20 distances ahead, where the road centreline lands on screen and the screen direction of "one metre to the right". Ships are placed on the road through it, so they ride the walls of a loop and swing round a corkscrew with the road. Physics, AI, boost pads and collisions run on per-metre tables. At race start these are expanded into RAM from the circuit's piece list.

### Screen layout

| Rows | Content |
|---|---|
| 0–1 | HUD: lap, position, timer and countdown |
| 2–21 | The streamed 256×160 view, sky included |
| 22–23 | Speed bar |

### Music

All five tunes are original compositions, written in `tools/music.py` as step patterns: note names on a 16th-note grid, plus helpers for bass lines, arpeggios and drum patterns. They're compiled into compact per-channel note streams, about 6 KB in total.

| Tune | Used for | Style |
|---|---|---|
| Afterglow | Title, select, results | A minor synthwave, 129 bpm |
| Night Circuit | Neon Causeway | E minor, driving four-on-the-floor, 150 bpm |
| Mirage Run | Solar Rift | E Phrygian dominant, snake-charmer melody and fast scale runs, 150 bpm |
| Ice Cathedral | Glacier Spire | D major sevenths, glassy bell arpeggios, 112 bpm |
| Canopy Funk | Verdant Helix | G minor funk: syncopated bass, off-beat stabs, breakbeat, 150 bpm |

The player in `src/main.c` uses the PSG's four channels: lead, bass, a harmony line (menus only, since the engine sound has that channel during a race) and noise drums. Each tone channel has its own volume envelope. The noise sound effects (wall, boost, bump) take priority over the drums, and the countdown beeps over the lead. If a game-loop pass runs long, the player catches up on the missed frames, so the tempo never drags.

`tools/psg2wav.py` renders an `smstest` sound-chip log to a WAV file. The MP3 previews were recorded from the actual ROM this way.

### Runtime

The game is written in C with devkitSMS/SMSlib and compiled with SDCC. The timing-critical paths are hand-written Z80:

* **Stream decoder** (`src/trackstream.c`): parses each step in place from ROM. During VBlank it writes at full speed (unpaced `OUTI`/`OTIR`); outside VBlank it uses a paced loop that is safe during active display.
* **Piece cursor:** tracks which piece and metre the camera is on. At the end of a piece it jumps to the next piece's stream.
* **Sprites** go through the game's own sprite table and a fast copy routine. Rival AI runs at 30 Hz, alternating with the full sprite redraw.
* **Frame budget:** the acceptance tests count frames where a game-loop pass took longer than one frame. On the four circuits this happens in fewer than 1% of frames.

## Project layout

```
src/main.c             game: title, track select, countdown, race, physics, AI, HUD, sound, results
src/trackstream.*      piece-stream runtime
tools/pieces.py        piece library (3D geometry, loop/corkscrew), cameras, sidecar, circuit definitions
tools/render.c         offline polygon rasterizer
tools/encode_pieces.py tile-cache stream encoder with the pinned junction state
tools/gen_tables.py    circuits, palettes and piece tables -> C
tools/ships.py         hovercraft model and renderer
tools/assets.py        sprites, fonts, speed bar, title screen, circuit thumbnails, note table
tools/font.py          original 5×7 font
tools/music.py         the five songs -> per-channel note streams
tools/psg2wav.py       renders an smstest sound log to WAV (song previews)
tools/pal.py           palette helpers
tools/pack.py          appends sidecar, title and thumbnail banks after the video
tools/mkrom.py         splices the code ROM and the data banks into the final .sms
tools/romcheck.py      replays a circuit's piece streams from the ROM bytes, checks every
                       join lands on J, and diffs the view against a screenshot
tools/preview.py       PNG preview of piece frames in any circuit's palette
tests/playtest.txt     smstest acceptance: title, select, a full race on Neon Causeway
tests/tracks.txt       smstest: full races on the other three circuits
```

### ROM layout

| Banks | Content |
|---|---|
| 0–1 | Code, fixed tables and music (about 23 KB) |
| 2–50 | Shared tile dictionary, junction view J, and all piece streams |
| 51–64 | Sidecar: 1,710 records of 128 bytes |
| 65 | Title screen: tiles, tilemap, palette and UI font |
| 66 | Circuit thumbnails and palettes |
| Rest | Padding to 2 MB |

## Building

Requirements:

* SDCC 4.2 or newer
* devkitSMS (SMSlib, `ihx2sms`) in `~/.devkitsms`
* Python 3 with numpy and Pillow
* gcc

```sh
make assets    # pieces -> frames -> piece streams; ships, title, thumbnails, music (about 30 s)
make           # -> fluxline.sms
make playtest  # both acceptance scripts (needs smstest in ~/.devkitsms/bin)
```

`make assets` writes the generated files in `gen/` and `out/`. Run it before the first `make`, because the source archive doesn't include the large generated data.

## Testing

The two scripts drive the real ROM in `smstest`:

* **`tests/playtest.txt`:** title and its theme; the right tune per screen and circuit; the select screen cycling both ways with thumbnails; the countdown on the junction view; boost pad, steering and walls; the camera entering the loop on the right piece; lap counting as the piece list wraps; frame budget; no fast VRAM writes during active display; finish, results and back to the title.
* **`tests/tracks.txt`:** a full three-lap race on each of the other three circuits, each with its own tune, through every loop and corkscrew, checking the frame budget on each.

To check the view pixel-for-pixel against the streams stored in the ROM, and that every join landed exactly on J:

```sh
python3 tools/romcheck.py fluxline.sms screenshot.ppm <track> <pieces_played> <pc_k>
```

Only the sprites should show up as differences.

## Adding or changing circuits

A circuit is an entry in `TRACKS` in `tools/pieces.py`: a name, a subtitle, an ordered list of piece names and 16 palette colours (2-bit RGB). The palette entries are roles:

| Index | Role |
|---|---|
| 0, 1 | Black and white (HUD) |
| 2, 3, 4 | Sky top, middle and horizon |
| 5 | Ground |
| 6 | Unused |
| 7, 8 | Road and skirt |
| 9 | Barrier face |
| 10, 11 | Barrier tops (left and right) |
| 12, 13 | Boost pad |
| 14, 15 | Accent and blocks |

Reusing existing pieces costs no new video, and a new circuit only adds a thumbnail. Circuit *n* plays song *n + 1* from `tools/music.py`, so add a song there too. A new piece type goes in `piece_def()`. Rerun `make assets` after either change.

## Tuning

| What | Where |
|---|---|
| Rival speeds | `bases[]` in `place_grid()`, `src/main.c` |
| Player top speed, boost speed, wall position | `MAXSPD`, `BOOSTSPD`, `WALL` in `src/main.c` |
| Steering and cornering force | `player_physics()` in `src/main.c` |
| Picture quality vs CPU time | `--budget` (cycles per step) in the `assets` target of the `Makefile`. Raising it sharpens loops and corkscrews but risks more overrun frames. |
| Loop size, corkscrew length, curve radii | `piece_def()`, `LOOP_N` and `LOOP_SHIFT` in `tools/pieces.py` |

## Known limitations

* While the whole screen rotates in loops and corkscrews, the stream briefly lags and edges look stair-stepped. Elsewhere the nearest lane dashes can look broken for a moment on fast straights.
* The 40 m draw distance is what lets pieces join seamlessly: the road fades into the horizon band, and loops rise into view as you approach.
* Every piece starts with a 40 m straight, so features are always separated by straights.
* Loops and corkscrews don't change the physics: no gravity, no minimum speed.
* The race is fixed at three laps.
* Fewer than 1% of frames overrun their time budget.

## Legal

FLUXLINE is an original work. It is not affiliated with, and contains no material from, any existing racing series. No trademark search has been done on the name.
