# FLUXLINE — anti-gravity racing for the Sega Master System

FLUXLINE is an original anti-gravity racer in the spirit of the 90s futuristic racers. The name, hovercraft, rival liveries, circuits, logo, art and music are all original. It uses no names, logos or assets from any existing series.

* **Three modes:** a single Grand Prix race, a four-round Championship, and Time Trial against your own ghost
* **Four circuits**, each with its own colour palette, against three AI rivals over three laps
* **Vertical loops** and **corkscrews**, plus hairpins, S-bends, hill crests and boost straights
* Tracks are built from **reusable pre-rendered video pieces**
* A track-select screen with a live preview of each circuit in its own colours
* Hovering craft that cast shadows on the road, even upside down in a loop
* **Weapons:** homing missiles, mines, shields and turbos from weapon pads, used by you and the rivals alike
* **Battery save:** lap records, the best ghost on each circuit and your best championship score survive power-off
* **Gravity:** climbs and loops bleed speed, drops give it back, and a craft too slow upside down loses grip
* Boost pads, wall bounces, an airbrake, a rolling start
* HUD with lap, position, held weapon and race timer; a speed bar that turns colour while boosting
* Results screen with finishing position, race time, best lap (flagged when it's a new record) and takedowns; championship standings between rounds
* Five original tunes on the PSG — one for each circuit plus a menu theme — and engine, boost and impact sound effects

## Circuits

| Circuit | Look | Features | Music |
|---|---|---|---|
| Neon Causeway | Night city: violet sky, teal ground, red barriers | 1 loop, hairpin, S-bend, crest | Night Circuit |
| Solar Rift | Desert day: pale sky, sand, orange barriers | Corkscrew, 2 crests, hairpin | Mirage Run |
| Glacier Spire | Ice field: blue sky, snow, navy barriers | Loop and corkscrew | Ice Cathedral |
| Verdant Helix | Jungle dusk: green sky, yellow barriers | 2 loops, corkscrew, 2 hairpins | Canopy Funk |

Each circuit has two weapon pads and three boost straights. A lap is 1.7–2.1 km.

## Controls

| Pad | Action |
|---|---|
| Left / Right | Steer; choose a circuit on the select screen |
| Up / Down | On the select screen: switch between Grand Prix, Championship and Time Trial |
| Down | Airbrake: turns tighter and sheds speed |
| Button 1 | Thrust (hold). Confirms on the title, select, results and standings screens. |
| Button 2 | Fire the held weapon. Goes back from the select screen. |

### Racing

Holding button 1 during the countdown revs the engine and gives you a rolling start. Tight corners push the craft outward, so brake for the hairpins. Hitting a wall bounces you off and costs speed. Drive over the chevron pads for a boost. The select screen remembers the circuit you raced last, and plays each circuit's tune as you browse.

Gravity acts along the track. Climbs, and the way up a loop, cost speed, and the way down gives it back, briefly past top speed. Keep the thrust on through loops and corkscrews: a craft that's too slow on a steep climb or upside down loses grip, tumbles and crawls on until it recovers. The rivals slow on climbs too.

### Game modes

Press Up or Down on the select screen to cycle through the three modes. The mode's name is shown above the circuit preview.

| Mode | What it is | Select screen shows |
|---|---|---|
| Grand Prix | One race on the chosen circuit against the three rivals | The circuit's tune |
| Championship | All four circuits in a row, with points | Your best championship score |
| Time Trial | Three laps alone against your own ghost | The circuit's lap record |

### Championship

The championship always runs the four circuits in the same order (Neon Causeway, Solar Rift, Glacier Spire, Verdant Helix), whichever circuit is showing when you start. Weapons are on, as in Grand Prix.

Every craft scores points in every race:

| Place | Points |
|---|---|
| 1st | 10 |
| 2nd | 6 |
| 3rd | 3 |
| 4th | 1 |

The results screen shows the round and the points you just earned. Then a standings table ranks you against the three rival pilots: **Aurum** (gold), **Cirrus** (azure) and **Jade** (lime). After round four the table becomes the final standings and announces "YOU ARE CHAMPION!" if you top it; you win a tie on points. Your best total is kept in the battery save.

Your place is fixed when you cross the line. The rivals take the remaining places in the order of how far round the circuit they've got.

### Time trial

Time Trial is three laps alone: no rivals, and the weapon pads are switched off (boost pads still work). The HUD shows POS 1/1. After your first lap a ghost appears: a flickering gold craft replaying your best lap so far from the line. Beat it and your new lap becomes the ghost. Each circuit keeps its own ghost in the battery save, so it's waiting for you next time, even after you switch the console off. The results screen shows your race time, best lap, the ghost's lap and the circuit's lap record. It also tells you when you beat the ghost ("GHOST BEATEN!") or set a new lap record for the circuit ("NEW LAP RECORD!"). The lap record counts laps from every mode, so it can be faster than the ghost.

The ghost costs 1 KB of RAM. A lap is stored as one sample every 16 frames: distance travelled in eighths of a metre and position across the track, two bytes per sample. Playback interpolates between samples, so the ghost moves smoothly. A lap slower than 68 seconds doesn't fit and isn't kept.

### Battery save

The cartridge's battery-backed RAM holds:

* the lap record for each circuit, from any mode;
* the ghost for each circuit;
* your best championship score.

A save is only written on the results and standings screens, so it never touches the cartridge RAM during a race. A short header ("FLX1", the records and a checksum) and a checksum on each 522-byte ghost protect it. A blank cartridge, a flat battery or a damaged entry is detected and starts afresh. The select screen shows the circuit's lap record in Time Trial and the best score in Championship.

Emulators keep the save in a file next to the ROM (usually `.sav`). To clear all records, delete that file. There's no in-game option to erase it.

| Offset | Content |
|---|---|
| 0 | `FLX1` |
| 4 | Lap record for each circuit, in tenths of a second (4 × 16 bits; `FFFF` = none) |
| 12 | Best championship score |
| 14 | Checksum of bytes 0–13 |
| 64 + 528 × *n* | Ghost for circuit *n*: sample count, start position, start offset, lap time, 256 distance samples, 256 lateral samples, checksum |

### Weapons

Each circuit has two weapon pads: yellow squares with a black diamond. Drive over one with no weapon held and you get one at random. Its icon blinks next to the position counter, then stays there until you fire it with button 2. Pressing 2 with nothing held gives a low blip.

| Weapon | Effect |
|---|---|
| Missile | Homes in on the nearest craft up to 160 m ahead. Fired with nobody in range, it flies straight. |
| Mines | Drops three in a fan behind you. They arm after a second and last 15 seconds. |
| Shield | Four seconds of protection: missiles and mines do nothing. The craft glows. |
| Turbo | Three seconds of boost. |

A hit spins the craft out: no control and most of its speed gone. The rivals pick up weapons from the same pads and use them tactically: missiles when someone's in range, mines when you're close behind, turbo on a straight. The results screen counts your takedowns.

## Running it

`FLUXLINE.sms` is a 2 MB ROM that uses the standard Sega mapper. It runs in Emulicious, MEKA and other accurate Master System emulators.

It has been tested in the headless `smstest` emulator (see Testing), but not yet on real hardware.

## How it works

### Tracks are made of reusable pieces

The game has a library of 16 pieces: start, straight, three boost straights (left, centre and right lane), three weapon straights (pad on the left, centre or right), left and right 90° curves, left and right hairpins, S-bend, hill crest, loop and corkscrew. A circuit is just an ordered list of pieces plus a palette. The game plays the pieces one after another, so the same footage appears many times within a lap and across all four circuits.

Each piece is pre-rendered without knowing what comes before or after it. That works because of two rules:

* **Every piece starts with the same 40 m canonical straight:** identical lane dashes, pylons and level road.
* **The camera only sees 40 m of track ahead.** When a piece is rendered, whatever lies past its end is drawn as that same canonical straight.

So the first frame of every piece is the same picture, the "junction view" J. The last frames of a piece also show exactly what the next piece's lead-in looks like, whichever piece that is. `tools/pieces.py` checks that all 16 pieces start on a pixel-identical view.

### Pieces: built from 3D polygons

`tools/pieces.py` builds each piece as real 3D geometry, about 88,000 triangles in total. A piece's path is a moving frame (forward, right and up vectors) integrated metre by metre from yaw, pitch and roll rates:

* **Curves** use yaw, with the road surface banked into the turn.
* **Hill crests** pitch up, then down, then level out.
* **Corkscrews** roll the road a full 360° around its centreline.
* **Loops** are built parametrically: the road pitches through a full turn, about 48 m high, with a smooth 18 m sideways shift so the exit runs beside the entry. Support struts hold up the crown.

On top of the road: barriers with outer faces, the deck's underside (visible from inside loops), lane markings, pylons, boost pads, weapon pads, the start gate, and blocks out in the field.

The same path also gives each piece two per-metre tables: curvature (for cornering force and the AI) and grade (for gravity), with a flag for metres where the craft is upside down.

### Rendering

`tools/render.c` is a z-buffered software rasterizer that renders every piece frame, 1,950 frames of 256×160 pixels:

* The camera follows the road's own orientation, so loops pitch it and corkscrews roll it.
* It uses a cylindrical projection with 2×2 supersampling and writes palette roles directly, not colours.
* The sky and ground are drawn per pixel from each ray's real-world elevation, so they tilt and flip with the camera. The horizon band continues just below the horizon to hide the 40 m draw-distance cut.

Because the frames store palette *roles* (sky, ground, road, barrier, boost and so on), the same piece footage takes on a completely different look on each circuit just by loading that circuit's palette.

### Encoding: a VRAM tile cache with a pinned junction state

`tools/encode_pieces.py` turns each piece into a stream of small per-metre steps:

* The 324 video-memory tile slots left after the HUD, font and sprite tiles act as a cache shared by all 640 cells of the view.
* Tiles are stored in a canonical orientation; the nametable's flip bits restore the original.
* If a cell's new tile is already in video memory, the step only rewrites that cell's 2-byte nametable entry. Genuinely new tiles go into slots no on-screen cell is using, so a half-written tile is never visible.
* Each step has a fixed CPU-cycle budget, spent on the cells with the most wrong pixels first, with long-wrong cells ranked higher so stale cells always get cleaned up.
* **The junction view's 87 tiles are pinned** in fixed slots for the whole race. Every piece's last step returns the nametable to exactly J's. So at every join the visible state is identical, whichever piece came before, and each piece's stream only references pinned slots or slots it filled itself.

All 16 pieces fit in about 770 KB, shared tile dictionary included. The old single-track stream needed 2 MB for one circuit.

Straights are nearly exact, and curves and crests have small errors. In loops and corkscrews the whole screen rotates at once, so the stream briefly lags behind and shows a stair-stepped edge.

### Ships: pre-rendered 3D models

`tools/ships.py` defines an original twin-pontoon hovercraft as polygons and renders it with the same camera model as the track:

* **Player:** three bank angles (left, level, right), 32×24 pixels each
* **Rivals:** three liveries (gold, azure, lime), each at three distance sizes: 24×24, 16×16 and 8×8. The Time Trial ghost reuses the gold one, drawn every other redraw so it flickers.
* **Weapons:** an 8×8 missile, a two-frame blinking mine and a two-frame 16×16 explosion, plus 16×8 HUD icons

The craft hover 0.8 m above the road and cast a shadow, rendered from the same 3D footprint onto the road plane. The Master System has no transparency, so the shadow is a 50% checkerboard of black pixels, which reads as see-through. It's part of the sprite, so it costs no extra sprites per scanline, and it stays on the road surface through loops and corkscrews because the ships are placed in the road's own frame.

The large ship on the title screen comes from the same model.

### Placing ships on the road: the sidecar

Every piece frame has a 128-byte record giving, for 20 distances ahead, where the road centreline lands on screen and the screen direction of "one metre to the right". Ships are placed on the road through it, so they ride the walls of a loop and swing round a corkscrew with the road. Physics, AI, boost pads and collisions run on per-metre tables. At race start these are expanded into RAM from the circuit's piece list.

### Screen layout

During a race the VDP's left-column blank is on (register 0 bit 5): the leftmost 8 pixels show the backdrop colour. Sprites can't be placed at negative x, so without the mask a ship sliding off the left edge would vanish 8 pixels at a time; under the mask it slides out cleanly.

| Rows | Content |
|---|---|
| 0–1 | HUD: lap, position, weapon icon, timer and countdown |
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

The player in `src/main.c` uses the PSG's four channels: lead, bass, a harmony line (menus only, since the engine sound has that channel during a race) and noise drums. Each tone channel has its own volume envelope. The noise sound effects (wall, boost, bump, launch, explosion) take priority over the drums, and the countdown beeps over the lead. If a game-loop pass runs long, the player catches up on the missed frames, so the tempo never drags.

`tools/psg2wav.py` renders an `smstest` sound-chip log to a WAV file. The MP3 previews were recorded from the actual ROM this way.

### Runtime

The game is written in C with devkitSMS/SMSlib and compiled with SDCC. The timing-critical paths are hand-written Z80:

* **Stream decoder** (`src/trackstream.c`): parses each step in place from ROM. During VBlank it writes at full speed (unpaced `OUTI`/`OTIR`); outside VBlank it uses a paced loop that is safe during active display.
* **Piece cursor:** tracks which piece and metre the camera is on. At the end of a piece it jumps to the next piece's stream.
* **Sprites** go through the game's own sprite table and a fast copy routine. Rival AI runs at 30 Hz, alternating with the full sprite redraw.
* **Frame budget:** a frame is about 59,700 Z80 cycles. The video step takes most of VBlank, and the rest of the frame holds the game logic. Odd frames run the rival AI, projectiles and weapon sprites, and even frames redraw every ship. After each video step the game reads the VDP's line counter. If the step ran late into the frame, that frame skips its optional work: the rival redraw waits a frame and projectiles hold still for one tick. The acceptance tests count game-loop passes that took longer than one frame. On every circuit this happens in well under 1% of frames.
* **Weapons:** up to six projectiles and four explosions. Missiles home in 30 times a second, and mines test the craft passing over them. The quarter-square multiply table (`qsq`) keeps the sprite projection cheap.
* **Modes and save:** the championship loop, standings and finishing order, the ghost recorder and player, and the cartridge-RAM save are all in `src/main.c`. Cartridge RAM is switched into slot 2 only for the moment a save is read or written.
* **Code space:** about 27 KB of the 32 KB fixed area. The race tiles and the curvature and grade tables live in a data bank and are copied out at race start.
* **RAM:** about 6.3 KB of 8 KB, including two 1,950-byte per-metre tables for the current circuit and 1 KB for the ghost recorder and player.
* **Gravity:** every piece carries a per-metre grade table (sine of the climb angle, with an upside-down flag), built from its 3D path and expanded into RAM with the curvature at race start. Speed never goes past one metre per frame, because the video can't step faster.

## Project layout

```
src/main.c             game: title, select, modes, countdown, race, physics, gravity, AI, weapons,
                       ghost, HUD, sound, results, standings, battery save
src/trackstream.*      piece-stream runtime
tools/pieces.py        piece library (3D geometry, loop/corkscrew), cameras, sidecar, circuit definitions
tools/render.c         offline polygon rasterizer
tools/encode_pieces.py tile-cache stream encoder with the pinned junction state
tools/gen_tables.py    circuits, palettes and piece tables -> C, curvature and grade -> table bank
tools/ships.py         hovercraft model and renderer
tools/assets.py        sprites, weapon sprites and icons, fonts, speed bar, title screen, thumbnails
tools/font.py          original 5×7 font
tools/music.py         the five songs -> per-channel note streams
tools/psg2wav.py       renders an smstest sound log to WAV (song previews)
tools/pal.py           palette helpers
tools/pack.py          appends the sidecar, title and table banks (thumbnails, race tiles,
                       curvature and grade) after the video
tools/mkrom.py         splices the code ROM and the data banks into the final .sms
tools/romcheck.py      replays a circuit's piece streams from the ROM bytes, checks every
                       join lands on J, and diffs the view against a screenshot
tools/preview.py       PNG preview of piece frames in any circuit's palette
tests/playtest.txt     smstest acceptance: title, select, a full race on Neon Causeway
tests/tracks.txt       smstest: full races on the other three circuits
tests/weapons.txt      smstest: pickups, missile hits, shield, turbo, mines, a race with armed rivals
tests/gravity.txt      smstest: speed through a loop at full thrust, and a stall when coasting
tests/timetrial.txt    smstest: mode toggle, solo laps, the ghost, the record, a second run against it
tests/save.txt         smstest: a record and ghost written, the console reset, both loaded back
tests/championship.txt smstest: all four rounds, results and standings screens, best score saved
```

### ROM layout

| Banks | Content |
|---|---|
| 0–1 | Code, fixed tables and music (about 27 KB of 32 KB) |
| 2–48 | Shared tile dictionary, junction view J, and all piece streams |
| 49–64 | Sidecar: 1,950 records of 128 bytes |
| 65 | Title screen: tiles, tilemap, palette and UI font |
| 66 | Circuit thumbnails and palettes, race tiles, per-metre curvature and grade tables |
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
make playtest  # all seven acceptance scripts (needs smstest in ~/.devkitsms/bin)
```

`make assets` writes the generated files in `gen/` and `out/`. Run it before the first `make`, because the source archive doesn't include the large generated data.

## Testing

`make playtest` runs seven scripts on the real ROM in `smstest`:

* **`tests/playtest.txt`:** title and its theme; the right tune per screen and circuit; the select screen cycling both ways with thumbnails; the countdown on the junction view; boost pad, steering and walls; the camera entering the loop on the right piece; lap counting as the piece list wraps; frame budget; no fast VRAM writes during active display; finish, results and back to the title.
* **`tests/tracks.txt`:** a full three-lap race on each of the other three circuits, each with its own tune, through every loop and corkscrew, checking the frame budget on each.
* **`tests/weapons.txt`:** picking up from a pad; a missile fired with button 2 taking down a rival; shield, turbo and mines; then a full race with the rivals armed, checking the frame budget.
* **`tests/timetrial.txt`:** switching to Time Trial; no rivals and no weapons; the first lap becoming the ghost; the ghost running on lap 2; the new-record results; and a second run with the ghost there from lap 1.
* **`tests/save.txt`:** a blank cartridge is detected; a Time Trial writes a lap record and a ghost; after a console reset (cartridge RAM kept), both are read back and the ghost runs from lap 1.
* **`tests/championship.txt`:** a full four-round championship on the right circuits in order, with the results and standings screens between races and the best score saved at the end.
* **`tests/gravity.txt`:** the loop at full thrust (speed drops on the way up, passes top speed on the way down, no stall), then coasting into it (a stall).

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
| Championship points, rival names | `place_pts[]`, `pilot_name[]` in `src/main.c` |
| Ghost sample rate and length | `GH_STEP`, `GH_MAX` in `src/main.c` (the save layout follows `GH_MAX`) |
| Player top speed, boost speed, wall position | `MAXSPD`, `BOOSTSPD`, `WALL` in `src/main.c` |
| Gravity strength, stall speed | `GRAV`, `STALLSPD` in `src/main.c` |
| Weapon odds, missile speed and range | `random_weapon()`, `MISSILE_SPD`, `use_weapon()` in `src/main.c` |
| Weapon pad positions | `WEAPON_LAT`, `WPAD_S` in `tools/pieces.py`; the `weapon_*` pieces in each circuit's list |
| Steering and cornering force | `player_physics()` in `src/main.c` |
| Picture quality vs CPU time | `--budget` (cycles per step, now 14,000) in the `assets` target of the `Makefile`. Raising it sharpens loops and corkscrews but leaves less time for the game. |
| Loop size, corkscrew length, curve radii | `piece_def()`, `LOOP_N` and `LOOP_SHIFT` in `tools/pieces.py` |

## Known limitations

* While the whole screen rotates in loops and corkscrews, the stream briefly lags and edges look stair-stepped. Elsewhere the nearest lane dashes can look broken for a moment on fast straights.
* The 40 m draw distance is what lets pieces join seamlessly: the road fades into the horizon band, and loops rise into view as you approach.
* Every piece starts with a 40 m straight, so features are always separated by straights.
* The video only plays forwards, so a stalled craft can't slide back down a loop. The track holds it at a crawl instead.
* Races are fixed at three laps, and the championship at four rounds in a fixed order.
* The battery save keeps one ghost per circuit (your best Time Trial lap) and can only be cleared by deleting the emulator's save file.
* The ghost only shows when it's ahead of the camera; once you pass it, it drops out of view.
* Fewer than 1% of frames overrun their time budget.

## Legal

FLUXLINE is an original work. It is not affiliated with, and contains no material from, any existing racing series. No trademark search has been done on the name.
