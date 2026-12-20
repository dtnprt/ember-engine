<p align="center"><img src="assets/logo.svg" alt="ember-engine" width="640"></p>

# ember-engine

A native C99 reimplementation of the Gen-3 GBA RPG engine, compatible with Pokémon FireRed, LeafGreen, Ruby,
Sapphire and Emerald (German and English) and with ROM hacks of them. No emulation: the game logic is written
in C and runs on Linux, Windows, Android and the Nintendo Switch.

On the first start your own ROM dump is converted into a **game pack** (`<rom>.ember`: maps, scripts as Lua,
graphics as PNG, sound, data) and the engine plays that pack. This repository contains no game code or assets,
only names, offsets and checksums.

**Website:** <https://dtnprt.github.io/ember/> · **Full guide (German):** [docs/index.html](docs/index.html)

Not affiliated with or endorsed by Nintendo, Creatures, Game Freak or The Pokémon Company. Pokémon is a
trademark of its owners. You need your own legally obtained ROM.

## What plays

| game | languages | status |
|---|---|---|
| FireRed, LeafGreen | German, English (Rev 0 / Rev 1) | the whole story: Kanto, the League, the Sevii Islands (story tests 01–15) |
| Ruby, Sapphire | German, Ruby English | the whole story up to the League (story tests 01–19) |
| Emerald | German | the whole story up to the League (story tests 01–20); Battle Frontier missing |
| Ultra Violet 1.22 (FireRed hack) | English; German with your own translation pack | Kanto, the League, 4-Points Isle (story tests 01–14) |

The story tests are played by a bot (`tools/storybot`) on every change: `make story`, `story-lg`, `story-rs`,
`story-sa`, `story-e`, `story-uv`.

## Features
- **Faithful:** the games' own event scripts, battles (single and double, the trainer AI), menus, Pokédex,
  PC, day care, trades, evolutions, the intros of Prof. Oak and Prof. Birch, music, sound effects and cries.
- **Co-op for up to four players** in one shared world on one screen, with their own party and save each; real
  battles and trades between the players (below).
- **Three choices at the start:** boy, girl or **Divers** (then you pick the figure; the engine's own texts
  about the player stay neutral).
- **Graphics:** HD views up to 640x360, pixel-art scalers (EPX 2x/3x/4x), scanlines and LCD grid, colour correction, day and night,
  texture packs (dump the shown tiles, paint them in higher resolution, load them back).
- **Mods in Lua 5.4** and Ember-Only scripts inside a pack ([mods/README.md](mods/README.md)); the pack format
  is documented in [docs/pack-format.md](docs/pack-format.md).
- **ROM hacks:** binary hacks of FireRed (like Ultra Violet) become packs too; `tools/pack_translate.py` turns a
  hack's pack into another language with the official texts of that language (the result stays local).
- **Map editor** (`ember-edit`): maps, events, scripts, tilesets, tile animations and data of a pack.
- **Debug tools:** F3 info panel, F4 debug menu (warp, walk through walls, heal, give Pokémon and items, flags …),
  hold Tab to fast forward.

## Play

### Linux
    make build/ember
    ./build/ember path/to/firered.gba            # first start: builds path/to/firered.ember (a few seconds)
    ./build/ember path/to/firered.ember          # or play a pack directly

With several games next to the program (or in `packs/`) a menu lets you choose at start. The title screen offers
CONTINUE / NEW GAME; the save is written next to the game (`<name>.esav`). A pack made by an older ember-pack is
built again when its ROM is next to it. Needs SDL2. A portable build: `make linux` (Ubuntu 22.04 container,
`build-linux/ember-linux-x86_64.tar.gz`, see [docs/linux.txt](docs/linux.txt)).

Keys: arrows/WASD move, Z/Space = A, X/Backspace/Shift = B, Enter = START, Right Shift = SELECT, F2 options,
M mute, F1 screenshot, F11 fullscreen, Esc quit. Gamepads work too (SDL GameController).

### Windows
`make windows` cross-builds `build-win/ember-windows.zip` in a MinGW container. Put the ROMs next to `ember.exe`
or drag a `.gba` onto it ([docs/windows.txt](docs/windows.txt)).

### Android
`make android` (Android SDK with an NDK, no Gradle) builds `build-android/ember.apk` for arm64-v8a, armeabi-v7a
and x86_64. Put the ROMs or packs into `Android/data/io.github.dtnprt.ember/files/`; the screen shows touch buttons.

### Nintendo Switch
    make switch     # builds build-switch/ember.nro in the devkitpro/devkita64 container (podman; CONTAINER=docker works too)

Copy `ember.nro` and your `.gba` files to `sdmc:/switch/ember/` (packs: `sdmc:/switch/ember/packs/`) and start it
from the Homebrew Menu (preferably via title takeover, which gives the app full memory). Controls: buttons as labelled,
X or + = START, - = SELECT; hold - and + for two seconds to quit. Saves sit next to the game (`<game>.esav`).
Co-op: a short - and + on another controller adds a player (a lone Joy-Con pair opens the system's controller screen,
so each player can hold one Joy-Con sideways; SL + SR = - and +). Full guide (German): [docs/switch.txt](docs/switch.txt).

Starter NSP (HOME menu icon, optional): `make nsp KEYS=/path/to/prod.keys` builds
`build-switch/nsp/EmberEngine_01e3be4000000000.nsp`, a forwarder (patched nx-hbloader) that launches
`sdmc:/switch/ember/ember.nro` as a full application, so no title takeover is needed and a new `ember.nro` works
without a new NSP. It needs the keys of your own console (Lockpick_RCM); `TITLEID=` and `NRO=` change the defaults.

### Miyoo Mini Plus
Planned (Onion OS).

## Co-op (up to four players on one screen)
Press **F5** to add a player on the keyboard, or press SELECT + START briefly on a gamepad to add a player on that
pad; **F6** (or SELECT + START on that pad) removes the last one. `--coop N` starts with N players.
Two players on one keyboard: left = W A S D, Space/F = A, Left Shift/G = B, Q = START, E = SELECT;
right = arrows, Right Ctrl/. = A, Right Shift/, = B, Enter = START, Backspace = SELECT.

A new player first chooses on its own screen one of the co-op saves that nobody else plays, or a new game
(boy, girl or Divers, then its own name). A player without a Pokémon chooses one of the three starters as soon
as the story has handed out the first one (in Oak's lab: when the first player has taken a ball).
All players walk in the same world, each with an own party, bag, money and save file (`<name>.p2.esav` ..
`<name>.p9.esav`); items a script gives or takes (gifts, item balls, Oak's Poké Balls, key items) reach every
player's bag. CONTINUE on the main menu also loads a co-op save (LEFT/RIGHT), to play that player on alone;
it saves back into its own file. The story belongs to player 1 and is shared: an event one player finishes is finished for everyone. The
screen splits into two halves or four quarters; when everyone is on the same map and fits into one
picture, the lines go away and one view follows the group, at the normal size while they stay close and
zooming out as they spread. Press A in front of another player to battle (each player chooses for its own
team on its own screen; no items, experience or prize money, teams restored afterwards) or to trade (with
trade evolutions). `make coop` plays all of it headless.

## Map editor
    ./build/ember-edit path/to/firered.ember     # or a ROM: its pack is made first

Paint metatiles (1), collision and elevation (2), place and edit events and the map header (3); Ctrl+S saves into
the pack (layouts/*.bin, maps/*.lua), F5 starts the game at the cursor (with its own test save), Ctrl+Z/Y undo/redo.
Right drag picks a stamp from the map, Shift+click fills, wheel zooms, middle drag pans; Enter on a warp opens its target.
The header edits the map size and the border (painted in the tile panel); around the map the connected maps are shown, and
connections are added and edited there ("way back" fixes the other map's side). "+New" makes a map like the current one.
Script (4) edits the map's script file (labels list; "edit/new script" on an event jumps there), Files (5) the pack's
data, text and common script files; saving checks the Lua syntax, Check (F6) assembles all scripts and goes to the first error.
Tileset (6) edits the metatiles of the map's tilesets: the 8 tile slots (tile, palette, flips), behaviour, layer and
encounter type, the pixels of a tile, the palette colours; new metatiles and tiles ("own copy" before changing a shared tile).
PNG: "export tiles" writes the tileset's tiles as an indexed sheet (16 tiles wide, the slot's palette), "import tiles" reads
it back after editing elsewhere; "picture -> layer" (or a PNG dropped on the window) puts a 16x16 picture into the
selected layer of the metatile, larger pictures become new metatiles; equal tiles (also flipped) are reused. Indexed PNGs
keep their colour indices, other pictures take the nearest colour of the palette.
Tile animations (water, flowers, fountains; the game plays them as the GBA does, at 60 ticks a second) are listed below:
tile range, every how many ticks, at which tick, the frame order; "play" shows them on the map, "+ anim" makes one over
the selected slot's tile, "+ frame" keeps what the tiles show as a new frame, a frame number shows it in the tiles to
paint on, export/import move the frames through a PNG.
Data (7) shows the pack's data/*.lua files as forms (species, moves, items, trainers, encounters, ...): a click edits a
value, constants (MOVE_, SPECIES_, ...) are checked and suggested, lists of varying length get + and x; keys that other records have
("+ moves" for a party member, "+ item", "+ double") are added as a copy, keys some records do without get an x. Only the
edited value changes in the file; Check boots the pack with the changes.

## Building
Everything is plain C99 with SDL2; Lua 5.4.7 is in `third_party/lua`. `make` builds the game and the tools,
`make build/ember-pack` the pack builder. The Makefile looks for ROMs in `../private/roms`
(`make story ROMS=/path/to/roms`). Tests: `make story*` (story bots), `make coop`, `make asan` (battle and world
tests under ASan/UBSan). Platform builds: `make linux`, `make windows`, `make switch`, `make android`.

## Developer options (`build/ember`)
`--new` / `--continue` skip the title, `--map G N --pos X Y` start on any map, `--give SP LV`, `--wild SP LV`,
`--trainer ID`. Headless: `--script "U16,A2,W30,S2" --shot out.png` (tokens U D L R A B S(tart) E(select) + frames,
W = wait). Env: `POKE_DEBUG=1` (map events, object states, unimplemented commands), `POKE_TRACE=1` (script trace),
`POKE_POS=1` (player positions), `POKE_GRID=1` (ASCII map with water/collision).
Dev starts also take `--flag ID`, `--teach SLOT MOVE`, `--item ID QTY`, `--use KEYITEM`.
`tools/fix_script_syms.py` corrects event-script/movement offsets in the symbol map (scripts are byte-aligned,
so interpolated offsets can be a few bytes off). `make asan` runs battle and world tests under ASan/UBSan.

## Tools
| tool | purpose |
|---|---|
| `romid rom...` | identify ROM version (game code, revision, SHA-1) |
| `dumpnames rom off size first count` | print Gen-3 string tables |
| `dumpmons rom map species\|moves\|items` | TSV dump of game tables |
| `mapimg rom map group num out.png` | render a map to PNG |
| `mapcheck romA romB map [dir]` | render all maps of two ROMs and compare |
| `songrender rom map song secs out.wav [rate]` | render a song (MP2K) to WAV |
| `songplay rom map song [secs]` | play a song live via SDL2 |

## Symbol map (US Rev 0 -> other ROM)
`data/firered_us_rev0.sym` comes from building pret/pokefirered (byte-identical build).
`tools/build_map.sh <rom> <out.map>` matches functions (masked Thumb halfwords, order
constraint) and data (literal-pool pointers). Validated Rev0 -> Rev1: 99.7 % precision.

## Tools
| tool | purpose |
|---|---|
| `ember-pack rom out.ember [maps]` | build a game pack from a ROM |
| `ember-edit pack` | map, script, tileset and data editor |
| `storybot` | plays the story test scripts (`tests/story*`) |
| `romid rom...` | identify ROM version (game code, revision, SHA-1) |
| `dumpnames rom off size first count` | print Gen-3 string tables |
| `dumpmons rom map species\|moves\|items` | TSV dump of game tables |
| `mapimg rom map group num out.png` | render a map to PNG |
| `mapcheck romA romB map [dir]` | render all maps of two ROMs and compare |
| `songrender rom map song secs out.wav [rate]` | render a song (MP2K) to WAV |
| `songplay rom map song [secs]` | play a song live via SDL2 |
| `tools/pack_translate.py` | translate a ROM hack's pack with the official texts of another language |

## Symbol maps
`data/*.map` hold the offsets of each supported ROM (names and numbers only). `data/firered_us_rev0.sym` comes
from building pret/pokefirered (byte-identical build). `tools/build_map.sh <rom> <out.map>` matches functions
(masked Thumb halfwords, order constraint) and data (literal-pool pointers). Validated Rev0 -> Rev1: 99.7 % precision.

## Engine layout
`world.c` (maps, tilesets, connections, events) · `game.c` (movement, warps, NPCs, wild encounters, trainer sight,
messages, rendering) · `field.c` · `script.c` (event-script VM) · `specials.c` · `battle.c` / `battle_ui.c`
(battles, the AI, catching, EXP, evolution) · `mon.c` · `items.c` · `menu.c` · `pc.c` · `daycare.c` · `save.c` ·
`audio.c` / `mp2k.c` (music, sound effects, cries) · `intro.c`, `title.c`, `oak.c`, `birch.c` (cut scenes) ·
`coop.c` (co-op) · `pack.c` / `packbuild.c` / `romread.c` (game packs) · `mod.c` (Lua) · `gfx.c` (scalers, effects) ·
`main.c` (SDL2 frontend for Linux, Windows, Android and Switch).

Open points are listed in [TODO.md](TODO.md).

## License
MIT (see LICENSE). `third_party/lua` is Lua 5.4.7, MIT, (c) Lua.org, PUC-Rio.
