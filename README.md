# poke-engine

Native engine experiments for Pokémon FireRed/LeafGreen (German + US ROMs), aimed at the
Miyoo Mini Plus (ARM32). Reads all game data from the user's own ROMs at runtime; no ROM
content is stored in this repository (only names and offsets).

## Build
    make            # builds tools into build/   (needs gcc, SDL2 for songplay)
    make test       # identifies all ROMs in ../roms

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
| `viewer rom map [--map G N] [--pos X Y]` | **walk around the game**: maps, collision, connections, warps, NPCs, dialogue (ROM scripts), music. Arrows/WASD move, X/Shift run, Z/Enter/Space = A, M mute, F1 screenshot. `--script "U40,A2,W100" --shot out.png` runs headless |
| `worldtest rom map` / `make asan` | load + random-walk every map under ASan/UBSan |

## Symbol map (US Rev 0 -> other ROM)
`data/firered_us_rev0.sym` comes from building pret/pokefirered (byte-identical build).
`tools/build_map.sh <rom> <out.map>` matches functions (masked Thumb halfwords, order
constraint) and data (literal-pool pointers). Validated Rev0 -> Rev1: 99.7 % precision.

## Engine layout
`world.c` (maps, tilesets, connections, events) · `game.c` (movement, collision, warps, NPCs, messages, rendering)
· `script.c` (event-script VM running the ROM's own bytecode; command sizes generated from pret) · `text.c`
(ROM font, dialogue frame) · `mp2k.c` (music) · `viewer` (SDL front end; the core is platform independent).
Scripted NPC movement and coord events work. Not done yet: yes/no and menus, items, battles, map scripts, show/hide objects, saving.

Battle: `battle.c` (wild/trainer 1v1, Gen-3 damage, status, stages, EXP) and `mon.c` (stats, learnsets, type chart) read all data
from the ROM. Test flags for the viewer: `--give SP LV`, `--wild SP LV`, `--trainer ID`; `POKE_TRACE=1` traces script commands.
Missing: Pokémon switching, bag/catching, grass encounters, trainer sight, saving.
