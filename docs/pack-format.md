# ember game packs (format 1, draft)

The engine runs **packs**, not ROMs. A pack is one file, `<name>.ember`: a ZIP archive (stored or deflated
entries) with everything a game needs: Lua scripts and data, graphics, text, maps, music. Any ZIP tool can open
it. `ember-pack` builds a pack from the user's own ROM on the user's machine:

    ember-pack "Pokemon Feuerrote (G).gba" firered_de.ember

For development a pack can also be a plain folder with the same contents (give a folder name instead of a
`.ember` file). Packs are reproducible: the same ROM gives a byte-identical file.

All knowledge about ROM layouts (FireRed/LeafGreen, Ruby/Sapphire, Emerald, hacks) lives in the converter.
The engine has no per-game branches: whatever differs between games is data in the pack.

**Packs built from a ROM contain the ROM's content. They are for local use only and are never committed or
distributed** (`packs/` is in `.gitignore`). A mod pack that only contains its own changes can be shared.

## Layout

    <id>.ember (ZIP) or <id>/
      manifest.lua              id, name, language, format version, source ROM sha1, new-game start, base pack
      data/species.lua          species in id order (entry k = id k-1): name, national dex number, base stats,
                                types, growth, egg groups, abilities, learnset, evolutions, TM/tutor moves, egg moves
      data/moves.lua            moves in id order: name, effect (EFFECT_*), power, type, accuracy, pp, ...
      data/items.lua            items in id order: name, price, pocket (POCKET_*), hold effect, description
      data/trainer_classes.lua  trainer classes: name, prize money factor, rival flag, battle/victory music
      data/trainer_pics.lua     trainer picture ids (the images follow with the battle graphics)
      data/trainers.lua         trainers in id order: class, name, picture, AI, items, double, party
      data/encounters.lua       wild encounters per map: land, water, rock_smash, fishing (rate + slots)
      data/abilities.lua        abilities in id order: name
      data/types.lua            type names and the type chart ("foresight" marks where Foresight stops)
      data/experience.lua       experience for levels 0-100 per growth rate (GROWTH_*)
      data/teachable.lua        the moves of the TMs/HMs and the move tutors, in their order
      data/pokedex.lua          Pokédex entries by national number: category, height, weight, text
      data/heal_locations.lua   heal locations (Fly targets) from id 1, with the whiteout respawn map
      data/map_sections.lua     region map sections (the maps' mapsec) in id order: name
      data/trades.lua           in-game trades: the mon received and the species wanted
      data/rematches.lua        VS Seeker rematch tiers per trainer ("skip" = no battle at that tier)
      maps/<MAP_ID>.lua         map header + events (warps, objects, signs, triggers), connections
      layouts/<LAYOUT_ID>.bin   u16 block grid (metatile id | collision << 10 | elevation << 12), w*h, little endian
      layouts/<LAYOUT_ID>.lua   size, border, tilesets
      tilesets/<TILESET>.png    tiles, indexed PNG (palette index 0-15 per pixel), 16 tiles per row
      tilesets/<TILESET>.lua    palettes, behaviour names used by the attribute table (MB_* names; values without
                                a name as numbers, e.g. "0x70"); tile animations: anim_counter (the tileset's tick
                                counter wraps there) and anims = { { name, tile, tiles, every, phase, frames } }:
                                every `every` ticks at `phase`, frame frames[(counter / every) % #frames + 1] covers
                                tiles tile..tile+tiles-1 (numbered within the tileset); 60 ticks a second;
                                anim_sync = true: a secondary tileset's counter starts at the primary one's
      tilesets/<TILESET>.anim.<NAME>.png  an animation's frames: indexed, 16 tiles wide per frame, the frames one
                                under the other (water, flowers, sand, fountains, steam, doors, lava, TVs, lights ...)
      tilesets/<TILESET>.meta   metatiles: u16[8] each (2 layers x 4 tiles: tile | hflip<<10 | vflip<<11 | pal<<12)
      tilesets/<TILESET>.attr   u32 per metatile: behaviour index (into the .lua's list) | encounter type << 24 |
                                layer type << 29
      gfx/objects/index.lua     object graphics ids (used by map objects) -> names
      gfx/objects/<NAME>.png    an object's frames side by side (indexed); <NAME>.lua: width, height, frames, palette
      gfx/field/surf_blob.*     the surf blob (drawn with the player's palette)
      gfx/doors/index.lua       door animations: metatile, sound, large, image, tile palette slots;
                                gfx/doors/door_NN.png: 3 frames of 16x16 (16x32 large) side by side
      gfx/font/normal.png       glyphs by character code, 16 per row, cells of 16x14 (1 text, 2 shadow);
                                normal.lua: cell size and the glyph widths
      gfx/ui/dialogue_frame.*   the dialogue frame (240x48 over screen rows 112-159) and its palette
      gfx/ui/text.lua           text colours (1 background, 2 text, 3 shadow)
      gfx/                      other sprites, UI, battle graphics: indexed PNG + Lua sidecar
      text/strings.lua          single texts outside scripts by their pret names (PC, main menu, Hall of Fame, ...)
      text/battle.lua           battle messages by STRINGID_*
      text/lists.lua            stat names, credits, elevator floors, ferry destinations, std strings, placeholders
      text/multichoice.lua      multichoice menus in id order
      scripts/index.lua         the script files in load order; scripts/common.lua, scripts/maps/<MAP>.lua (see Scripts)
      scripts/constants.lua     the names scripts use (flags, variables, items, specials, ...)
      audio/songs/<SONG>.bin    song event streams (MP2K semantics, own container, offsets relative to the file)
      audio/voicegroups.lua     instruments; samples in audio/samples/*.wav

All references between files are **names**, never offsets: `MAP_PALLET_TOWN`, `SPECIES_BULBASAUR`,
`MB_TALL_GRASS`, `MUS_PALLET`. Names come from the pret decompilations' constants; the converter maps a ROM's
numeric ids to them.

## manifest.lua

```lua
return {
  format = 1,
  id = "firered_de", name = "Pokémon Feuerrote", lang = "de",
  source = { game = "BPRD", sha1 = "..." },       -- which ROM the pack was built from (no ROM data)
  base = nil,                                    -- a mod pack names the pack it patches
  start = { map = "MAP_PALLET_TOWN_PLAYERS_HOUSE_2F", x = 6, y = 6, facing = "north",
            intro = "intro.lua" },               -- new game
  limits = { metatiles_primary = 640, tiles_primary = 640, pals_primary = 7 },  -- tileset split
}
```

## Graphics

Indexed PNGs keep palette indices, so palette effects (fades, day/night, weather, palette swaps) work as on
the GBA and modders can still edit the images in any editor. The PNG's own palette is a preview; the real
palettes are in the Lua sidecar (`palettes = { {0x7FFF, ...}, ... }` as RGB555, or `"#rrggbb"` strings).
Truecolor PNGs are allowed for replacements; the engine then draws them as they are.

## Data ids

A list's order gives the ids the engine and save files use: `data/species.lua` entry 1 is species 0
(`SPECIES_NONE`). Other files refer to entries by their `id` name. The engine's own vocabulary (`TYPE_*`,
`EFFECT_*`, `EVO_*`, `GROWTH_*`, `EGG_GROUP_*`) uses the Gen 3 names. An entry without a pret name is called
`PREFIX_<number>` (e.g. `SPECIES_412`). Names in data files are UTF-8; characters the font lacks are written
`{XX}` (the character code in hex).

## Text

Texts are UTF-8 with the control codes by their pret names (charmap.txt): `\n` next line, `\f` new box
(pret `\p`), `\v` scroll (pret `\l`), placeholders `{PLAYER}`, `{RIVAL}`, `{STR_VAR_1}` … `{STR_VAR_3}`,
codes with arguments `{COLOR RED}`, `{SHADOW LIGHT_GRAY}`, `{COLOR_HIGHLIGHT_SHADOW DARK_GRAY WHITE LIGHT_GRAY}`,
`{PAUSE 30}`, `{PLAY_SE 5}`, `{PLAY_BGM 300}`, `{FONT 2}`, `{PAUSE_UNTIL_PRESS}`, `{WAIT_SE}`, key icons
`{A_BUTTON}`, `{DPAD_UP}` …, symbols `{UP_ARROW_2}`, `{PP}`, `{LV_2}` …; battle messages (`text/battle.lua`)
use the battle placeholders `{B_BUFF1}`, `{B_ATK_NAME_WITH_PREFIX}`, `{B_TRAINER1_LOSE_TEXT}` …. A code
without a name is written as `{XX}` (the byte in hex). Characters come from the pack's font character map;
the engine lays text out with the pack's font (`gfx/font/*.png` + widths).

## Scripts

Event scripts are Lua files of statements, one per Gen 3 script command, in the order the commands run (a
script that does not end runs into the next statement, as in the decomps' `.inc` files). The engine runs every
file listed in `scripts/index.lua` once at startup; the statements assemble the script memory its interpreter
runs. Command names are pokefirered's (`tools/gen_scriptcmds.py` normalises Ruby/Sapphire/Emerald names); Lua
keywords get a trailing `_` (`end_()`, `return_()`, `goto_(L)`).

```lua
label "PalletTown_EventScript_Sign"
msgbox("ALABASTIA\nEin Ort, so weiß wie Schnee.", MSGBOX_SIGN)
end_()

label "PalletTown_EventScript_OakTrigger"
lockall()
applymovement(1, {MOVEMENT_ACTION_WALK_NORMAL_LEFT, MOVEMENT_ACTION_WALK_NORMAL_UP})   -- movement list
waitmovement(0)
checkflag(FLAG_SYS_POKEDEX_GET)
goto_if(EQ, PalletTown_EventScript_NoDex)    -- a script by its label name
trainerbattle(0, TRAINER_YOUNGSTER_BEN, 0, "intro text", "defeat text")
pokemart(mart{13, 14, 17})                 -- item lists
```

Values: numbers or names from `scripts/constants.lua` (`FLAG_*`, `VAR_*`, `ITEM_*`, `SPECIES_*`, `MOVE_*`,
`TRAINER_*`, `MAP_*`, songs, `MSGBOX_*`/`STD_*`, `MOVEMENT_ACTION_*`, `MOVEMENT_TYPE_*`, `MAP_SCRIPT_*`, `FADE_*`,
`NPC_TEXT_COLOR_*`, `LOCALID_PLAYER`, conditions `LT EQ GT LE GE NE`, multichoice lists, specials by their name:
`special(HealPlayerParty)`); warps take one `MAP_*` for the map's group and number (`warp(MAP_CINNABAR_ISLAND,
255, 14, 11)`); strings are texts (see Text); plain tables are movement lists; `mart{...}` is an item list;
bare names are labels (defined anywhere, labels are global); `native"Fn"` is a native function of the
original game (ignored). Helpers: `label "Name"`, `msgbox(text, type)` (= `loadword 0, text` + `callstd type`),
`pointers("Name", {labels})` (a pointer table, e.g. `gStdScripts`),
`mapscripts("Name", { {MAP_SCRIPT_ON_TRANSITION, Label}, {MAP_SCRIPT_ON_FRAME_TABLE, { {VAR_X, value, Label}, ... }} })` (a map's script table).

Maps refer to their scripts by label: `map_scripts = "PalletTown_MapScripts"`, `script = "Label"` in objects,
signs and triggers. The scripts the engine starts by label are listed in `src/script_labels.inc`.

### Script subset (portable scripts)

Converted scripts are in this form: script commands with constant arguments, labels, texts and lists. It maps
one to one to the decompilations' event script macros, so it can be exported back.

### Ember-Only scripts (free Lua)

Index entries under `lua/` (`scripts/lua/*.lua`) are **Ember-Only**: free Lua, run once at startup in the
engine's Lua runtime (the mod API, `mods/lib`). `script(label, fn)` defines or replaces the event script `label`:
everything that refers to the label (maps, `goto_`/`call`, std tables) runs `fn` instead, as a coroutine; each
script command it runs (`S.cmd`, `S.msgbox`, `S.yesno`, `S.giveitem`, `S.move` …) waits until it has finished.

```lua
local S = require("script")
script("PalletTown_EventScript_Sign", function()
  S.msgbox("Hallo {PLAYER}!")
  if S.yesno("Zwei Tränke?") then S.giveitem(ITEM_POTION, 2) end
end)
```

They run on every platform of the engine (desktop, Android, ...) but cannot be exported to a GBA ROM. Code that
falls through into a replaced label from the statement before still runs the old commands.

## Sound

`sound/` holds music, sound effects and cries. The engine assembles them into the memory image its MP2K player
reads, so playback is bit-identical to the ROM's.

- `songs.lua`: the song table. Entry *i* is song id *i - 1*: `{ "SONG_FILE", player, player2 }` or `false`.
- `songs/<NAME>.lua`: `blocks`, `priority`, `reverb`, `voicegroup` (name), `tracks` (one label per track) and
  `data`. `data` is the MP2K sequence as tokens, one per byte, in the style of the decompilations' song files.
  - Commands: `VOICE VOL PAN BEND BENDR LFOS LFODL MOD MODT TUNE KEYSH TEMPO PRIO XCMD MEMACC FINE GOTO PATT PEND REPT EOT TIE`.
  - Waits and notes: `W24`, `N24`.
  - Note arguments: keys `Cn3`/`CsM1`, velocities `v100`, gate times `gtp1..3`. Plain numbers are allowed
    (running status keeps working as on the GBA).
  - Labels: `@label` defines one; `GOTO label`, `PATT label`, `REPT n label` refer to one. `#0x...` is a raw
    4-byte value. `--` starts a comment.
- `voicegroups/<name>.lua`: a list of tones `{ type, key, length, pan_sweep, ... }`.
  - The tone plays one of: `sample = "name"`, `wave = "name"`, `voices = "voicegroup"` (drum set / key split),
    or `value = n` (square duty / noise period).
  - The envelope is either `attack, decay, sustain, release` or, for key splits, `keysplit = "name"`.
- `samples.lua` + `samples/*.wav`: DirectSound samples. The WAV files are 8-bit mono; `pitch` is rate * 1024.
  The entry also carries `loop_start` and `flags` (0x4000 = loop).
- `waves.lua`: programmable waves, 32 4-bit samples as a 32-digit hex string.
- `keysplits.lua`: voice index per key 0..127.
- `cries.lua` + `cries/*.wav`: cries by cry id, decoded to 8-bit WAV (compressed cries are stored decoded), with
  `pitch`. `species_cry` lists the cry ids of species 277 and up.

## Assets

`gfx/assets.lua` holds the named assets the engine reads directly: cut-scene graphics, Oak's speech, Pokémon
and trainer pictures, icons, window frames and similar. The list of names and kinds is `src/assets.inc`. The
engine assembles them into one memory image, so the readers work exactly as they do with the ROM.

- `kind = "tiles"` / `"tiles8"`: `file` (an indexed PNG in `gfx/assets/`, 4 or 8 bits per pixel) and `tiles`
  (how many 8x8 tiles, left to right, top to bottom). The PNG's palette is a preview. The real colours are the
  palette asset the engine loads with it.
- `kind = "map"` / `"pal"`: `data`, a list of 16-bit values (tilemap entries or RGB555 colours).
- `kind = "text"`: `text`, a game string (UTF-8, named codes as in the texts).
- `kind = "bytes"`: `hex`, raw bytes.
- `kind = "table"`: `fields` (`p u16 u16`: p = pointer, u8/u16/u32 = numbers) and `rows`. A pointer field
  holds an asset's name. That is how front pictures, palettes and icons per species are listed.
- `kind = "alias"`: `of`, another asset's name.
- `lz = true`: the engine compresses the asset again (the GBA data was LZ77-compressed).
- `tail` (hex) and `last` keep bytes that do not fill a whole tile or 16-bit value.

## Back to the GBA (later)

The format is kept so that a pack can be exported to a pret decompilation project (pokefirered/pokeemerald)
and built into a GBA ROM with its toolchain: names are the decomps' constants, graphics stay 4bpp-able indexed
images with 16-colour palettes (truecolor art only as an optional replacement), maps and events map to the
decomps' JSON, portable scripts to event macros, data tables to the C tables.

## Mods

A mod pack sets `base = "<id>"`. Files are looked up in the mod first, then in its base. Lua data files can
patch the base table instead of replacing it:

```lua
local species = base("data/species.lua")
species.SPECIES_PIKACHU.base_stats.speed = 120
return species
```
