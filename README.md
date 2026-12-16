<p align="center"><img src="assets/logo.svg" alt="ember-engine" width="640"></p>

# ember-engine

Native C99 reimplementation of a Gen-3 GBA RPG engine, compatible with Pokémon FireRed/LeafGreen
(German + US ROMs), for Linux, Nintendo Switch and (planned) the Miyoo Mini Plus. No emulation: the game
logic is written in C. On the first start your own ROM dump is converted into a game pack (`<rom>.ember`:
maps, scripts as Lua, graphics as PNG, sound, data), and the engine plays that pack. This repository contains
no game code or assets (only names, offsets and checksums).
Hoenn is in progress: ember-pack converts Ruby (USA Rev 0), Rubin (DE) and Saphir (DE Rev 1), and their maps load
and can be walked; their story does not play yet.

Features: HD views up to 640x360, scalers and colour correction, texture packs, Lua 5.4 mods, ROM-hack support.

Not affiliated with or endorsed by Nintendo, Creatures, Game Freak or The Pokémon Company. Pokémon is a
trademark of its owners. You need your own legally obtained ROM.

License: MIT (see LICENSE). `third_party/lua` is Lua 5.4.7, MIT, (c) Lua.org, PUC-Rio.
ROMs are looked for in `../private/roms` by the Makefile targets (`make story ROMS=/path/to/roms`).

Full guide (German): [docs/index.html](docs/index.html)

## Play (Linux)
    make build/ember
    ./build/ember path/to/firered.gba            # first start: builds path/to/firered.ember (a few seconds)
    ./build/ember path/to/firered.ember          # or play a pack directly (also: ember with a pack next to it)

Title screen: CONTINUE / NEW GAME. The save file is written next to the pack (`<name>.esav`, as before).
A pack made by an older ember-pack is built again when its ROM is next to it.
Keys: arrows/WASD move, Z/Space = A, X/Backspace/Shift = B, Enter = START, Right Shift = SELECT,
M mute, F1 screenshot, F11 fullscreen, Esc quit. Gamepads are supported (SDL GameController).
Several games next to the program (or in `packs/`): a menu in the game's style lets you choose one at start.
Debug tools: F3 info panel and collision/event view, F4 debug menu (warp, walk through walls, no wild
battles, heal, give/take Pokémon and items, level, species, moves, money, flags, variables), hold Tab to fast forward.

## Co-op (up to four players on one screen)
Press **F5** to add a player on the keyboard, or press SELECT + START briefly on a gamepad to add a player on that
pad; **F6** (or SELECT + START on that pad) removes the last one. `--coop N` starts with N players.
Two players on one keyboard: left = W A S D, Space/F = A, Left Shift/G = B, Q = START, E = SELECT;
right = arrows, Right Ctrl/. = A, Right Shift/, = B, Enter = START, Backspace = SELECT.

All players walk in the same world, each with an own party, bag, money and save file (`<name>.p2.esav`, ...);
the story belongs to player 1 and is shared: an event one player finishes is finished for everyone. The
screen splits into two halves or four quarters; when everyone is on the same map and fits into one
picture, the lines go away and one view follows the group, at the normal size while they stay close and
zooming out as they spread. Press A in front of another player to battle
(each player chooses for its own team on its own screen; no items, experience or prize money, teams restored
afterwards) or to trade.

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

## Nintendo Switch
    make switch     # builds build-switch/ember.nro in the devkitpro/devkita64 container (podman; CONTAINER=docker works too)

Copy `ember.nro` and your `.gba` files to `sdmc:/switch/ember/` (packs: `sdmc:/switch/ember/packs/`) and start it
from the Homebrew Menu (preferably via title takeover, which gives the app full memory). Controls: buttons as labelled,
X or + = START, - = SELECT; hold - and + for two seconds to quit. Saves sit next to the game (`<game>.esav`).
Co-op: a short - and + on another controller adds a player (a lone Joy-Con pair opens the system's controller screen,
so each player can hold one Joy-Con sideways; SL + SR = - and +). Full guide (German): `docs/switch.txt`.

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

## Engine layout
`world.c` (maps, tilesets, connections, events) · `game.c` (movement, ledges, warps, NPCs, wild encounters, trainer sight,
messages, rendering) · `script.c` (event-script VM running the ROM's own bytecode, specials) · `battle.c` (wild/trainer battles,
catching, bag, switching, EXP, move learning, evolution, money) · `mon.c` (stats, learnsets, type chart) · `items.c` (bag, item
effects) · `menu.c` (start menu, party, bag, summary, Pokédex, trainer card, shops, multichoice) · `save.c` · `audio.c` (music,
fanfares, sound effects, cries) · `main.c` (SDL2 frontend, shared by Linux and Switch). All game data comes from the ROM.

Not done yet: PC box UI (simple stand-in), door animations, double battles, HMs in the field.
