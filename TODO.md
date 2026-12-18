# TODO

Order: 1. finish the game logic → 2. test every story section → 3. ports (Miyoo/Onion, Switch).

## 1. Open game-logic items
- [x] Naming screen (player, rival, nicknames)
- [x] PC: Pokémon storage (boxes: deposit, withdraw, move, release), item storage, Bill's PC / Prof. Oak's PC
- [x] Door animations (opendoor/closedoor, walking through doors)
- [x] HMs in the field: Cut, Surf, Strength (boulders), Rock Smash, Flash (dark caves), Waterfall, Fly, Dig/Teleport,
      Softboiled/Milk Drink, Sweet Scent (via the party menu); elevation, currents, spin/ice tiles
  - [x] Sevii special cases found by the story tests: Icefall Cave thin/cracked ice (STEP_CB_ICE), sliding down
        waterfalls, CUT on the Dotted Hole braille door, Seagallop page 2, Victory Road boulder switches/holes
- [x] Fishing rods, bicycle, item use from the bag in the field (Repel, Escape Rope, …)
- [x] Double battles (trainer pairs, twins)
- [x] Teaching TMs/HMs, move tutors, move deleter
- [x] Day care, trades with NPCs, Game Corner (coins), Safari Zone
- [ ] Remaining unimplemented script commands and specials (POKE_DEBUG lists them)
- [x] **Boot and intro as in the original** (src/ppu.c, scene.c, intro.c, title.c, oak.c, main menu in main.c):
      copyright, Game Freak logo with shooting star, intro movie (Nidorino vs. Gengar), title screen
      (FireRed: Charizard, flames, music), main menu (CONTINUE with player data / NEW GAME), controls guide,
      Pikachu introduction, Prof. Oak's speech (Nidoran♀, gender, names with suggestions, rival, exit).
  - [x] LeafGreen title screen (Venusaur, leaves, streaks)
  - [ ] Poké Ball release/return of Nidoran♀ is simplified (zoom + white flash instead of the ball sprite)
  - [ ] the original's text cursor sprite is drawn as a simple triangle; top bar uses the normal font, not the small one
- [x] Battle engine rewrite: 4 battlers, all 214 move effects, abilities, held items, weather, trainer AI by AI flags,
      trainer items, Safari/ghost/old-man battles, EVs, Exp. Share/Lucky Egg/traded bonus, Pickup, Pay Day

## 2. Story tests (headless + screenshots)
- [x] Intro to the rival battle in the lab, save/load
- [x] Route 1 → Viridian → Oak's Parcel → Pokédex
- [x] Viridian Forest → Pewter (Brock) … all 8 gyms, Team Rocket, Silph, Pokémon Tower
- [x] Victory Road, Elite Four, Champion, credits
      `make story` plays tests/story/01–15 from a new game through the post-game with tools/storybot.c (≈29 s,
      3.4 h game time); `make story-asan` runs it under ASan. Shortcuts the tests take on purpose: level/move
      cheats + autoheal (battle luck is not what is tested), HMs set directly into the party (teaching via the
      party menu is tested elsewhere), `cheat warp` out of the Pokémon Mansion (stands in for an Escape Rope).
- [x] Post-game: Sevii Islands, National Dex (sections 12–15): Bill's trip to One Island, Lostelle, Oak's
      National Dex (`cheat dex 60` stands in for the catching), RUBY (Mt. Ember, Ruby Path boulders), Lorelei in
      Icefall Cave, SAPPHIRE (Dotted Hole, Rocket Warehouse), Celio links the network
- [x] LeafGreen (DE): `make story-lg` passes 01–15 (needed the symbol fix below)
- [x] Symbol maps FR/LG: labels at odd addresses were one byte early (extract_syms.py masked bit 0 of every
      symbol, match_data.py of every pointer); .sym and all five FR/LG maps regenerated, packer 5
- [ ] Storybot: Seafoam currents as one-way slides (planner avoids them for now)

## 3. Ports (only once 1+2 are done)
- [ ] Miyoo Mini Plus with **Onion OS** (ARM32, SDL2 / framebuffer)
- [ ] Switch: test the .nro on hardware, check button mapping

## Hoenn: Ruby / Sapphire / Emerald (started 2026-12-07)
Goal: the same engine plays the German Rubin (AXVD Rev 0), Saphir (AXPD Rev 1) and Smaragd (BPED) completely.
Engine families: FAM_FRLG, FAM_RS, FAM_E (rom.h); one symbol map per ROM version in data/.
- [x] Symbol maps Rubin/Saphir: pret/pokeruby `ruby_de` / `sapphire_de_rev1` build byte-identical (exact maps)
- [x] Ruby (USA) Rev 0 (AXVE): pret/pokeruby `ruby` builds byte-identical (data/ruby_us_rev0.map); packs, 394 maps,
      52 tile animations, editor roundtrip identical
- [ ] other US/EU Ruby/Sapphire revisions: need their dumps (pokeruby builds ruby_rev1/2, sapphire, sapphire_rev1/2)
- [x] Symbol map Smaragd (DE): pokeemerald (US) builds byte-identical -> data/emerald_us.sym; US->DE matching like
      FireRed (tools/build_map.sh, 95.8% of functions; tools/pool_map.py adds data reached from interpolated functions)
- [ ] Emerald (FAM_E) bring-up: command table (227, SCR_OP_* names), specials (names normalised to Ruby's,
      tools/gen_specials_e.py), movement ids (src/movement_e.inc), 31 tile animations, RS frame + FRLG-style glyphs,
      name tables (tools/pack/names_e.inc), trainerbattle types 9-12, 11 std scripts; story_e/01 Littleroot passes
  - [ ] Emerald-only specials (Battle Frontier, Pokénav, Mirage Tower, ...), diagonal movement actions (skipped now)
  - [x] story_e 01-14 (to Steven's Dive): rotating statue puzzle (Mossdeep gym), gym warps keep objects,
        DoSpecialTrainerBattle STEVEN as a double battle against Maxie + Tabitha
  - [x] story_e 15-20 (to the Hall of Fame, `make story-e`): Seafloor Cavern, Sky Pillar cracked floors (setholewarp /
        warphole MAP_UNDEFINED is 0xFFFF in Emerald), Rayquaza scene (StorePlayerCoordsInVars), Juan's thin ice,
        Victory Road, Elite Four, champion Wallace
  - [ ] Emerald gaps seen: Script_DoRayquazaScene animation, camera object pans (SpawnCameraObject), Mach bike on
        cracked floors not modelled in the bot
  - [ ] Steven as partner in the Space Center multi battle (now: the player's party alone, both foes in one party)
- [x] Hoenn MB_WALK_* / MB_SLIDE_* carry the player (Ruby's Mossdeep gym); the bot's walks respect height levels
  - [ ] Ruby's Mossdeep gym: the offline search finds no way from Tate back to the entrance (story_rs/14 warps out);
        check the search (bridges, level 0 tiles) against the game
- [x] M1 text: RS font (4bpp 8x16, fg 15 / shadow 14), dialogue frame and palette
- [x] M2 maps: RS metatile attributes (u16), fixed 2x2 border, behaviour ids per family (MB_* -> engine meaning)
  (Hoenn-only behaviours 0x100|id still act as normal ground: bridges, rails, slopes, secret bases -> M6)
- [ ] M3 scripts: per-family command table + specials + std scripts (gen from pokeruby / pokeemerald)
  - [x] RS command table (tools/gen_scriptcmds.py, names normalised to FireRed's) and RS specials list
  - [ ] RS specials (343, 72 shared with FireRed): worldtest hits 47 missing ones so far (battle tower, secret bases,
        TV/Gabby&Ty, easy chat, weather per route, cable car, rotating gates, size records, ...)
  - [ ] RS-only commands: dotimebasedevents, setmaplayoutindex, erasebox, decorations, braille, getpricereduction
- [ ] M4 data: species/moves/items/trainers table names and layouts per family (gBaseStats etc.)
- [ ] M5 new game: Birch intro, truck, Littleroot; title screen; main menu
  - [x] truck ride (ExecuteTruckSequence: dark start, camera bob, hopping boxes, braking sway, door opens)
  - [x] RS movement action ids translated to FireRed's (src/movement_rs.inc); jump_* moves one tile
  - [x] objects with Hoenn graphics ids >= 152 appear (Mom); symbol maps: labels at odd addresses were one
        byte early (tools/extract_syms.py), so EventScript_ResetAllMapFlags did nothing
  - [x] wall clock (StartWallClock / ScrSpecial_ViewWallClock): ROM face, rotated hands, AM/PM disc, "correct time?";
        the time is an offset from the host clock in the save (SaveState.clock_ofs; older saves still load)
  - [x] starter in Birch's bag (ScrSpecial_ChooseStarter): ROM bag/grass, bobbing balls and hand, darkened label,
        zoom-out in the white circle, yes/no; then the first battle (Poochyena Lv2, no crits, no running, no blackout)
  - [x] early specials: ScrSpecial_HealPlayerParty, DoPCTurnOn/OffEffect (blink), TurnOffTVScreen,
        GetPlayerBigGuyGirlString, GetRivalSonDaughterString
  - [ ] bedroom/player PC uses the FR item PC; RS has its own menu (items, mailbox, decorations, turn off)
  - [x] play Littleroot end to end (neighbour, rival's room, Route 101, lab) from a new game (story_rs/01)
  - [x] Prof. Birch's speech (src/birch.c after main_menu.c): floor shadow slide/fade, alpha fades, Azurill and its cry,
        gender with Brendan/May sliding in, preset names or the naming screen, "So it's ...?", shrink-out, then the truck
    - [ ] Azurill pops out of a Poké Ball in the original (here it zooms in); text window uses the engine's frame
  - [ ] RS title screen and main menu (now a plain menu)
- [ ] M6 Hoenn field features: dive, weather, secret bases, berries, contests, Pokénav, mirage, rotating doors ...
- [ ] M7 battles in RS/E (double battles in the field, Hoenn trainers), Battle Tower / (E) Battle Frontier
- [ ] M8 story tests (storybot) for Ruby, Sapphire (both done: `make story-rs`, `make story-sa`), Emerald: `make story-rs` (tests/story_rs, src/rsconst.h from
      tools/gen_consts.py; the bot loads RS constants and Hoenn badge flags for a Ruby/Sapphire pack)
  - [x] 01 Littleroot: truck, clock, May's room, Route 101 rescue, starter, lab
  - [x] 02 Route 103: first rival battle, Pokédex and Poké Balls, Mom's running shoes
  - [x] 03 Petalburg: Dad's gym, Wally's catching tutorial (BK_WALLY: TACKLE, then his ball; the party is saved
        and restored by SavePlayerParty / LoadPlayerParty)
  - [x] 04 Petalburg Woods, Rustboro gym: Roxanne, Stone Badge
  - [x] 05 Devon goods (Rusturf Tunnel grunt), PokéNav and letter, Briney's boat to Dewford (scripted walks now
        cross map connections and take the walking objects along; hideobjectat the player)
  - [x] 06 Granite Cave (cracked floor and holes: step callback 7, setholewarp/warphole), Steven's letter, Brawly's
        dark gym (setflashlevel / animateflash, Ruby's flash radii); system flags and badges per family (sys_flag)
  - [x] 07 Briney to Slateport (scripted steps update the elevation), Stern's shipyard, Oceanic Museum grunts
  - [x] 08 Route 110 rival, Rydel's bike (Mach/Acro bikes ride; Acro tricks open), Wally at the gym door (a battle
        no longer overwrites VAR_RESULT), Mauville gym barriers (MauvilleGymSpecial1-3), Dynamo Badge
  - [x] 09 Rock Smash, Route 112 / Fiery Path / 113, Fallarbor, Meteor Falls (bot: `avoid MAP VAR` keeps it out of
        the desert without Go-Goggles; field object ids per family: field_gfx)
  - [x] 10 cable car (CableCar special warps; the ride scene is still missing), Maxie on Mt. Chimney, Jagged Pass,
        Lavaridge gym (buried trainers look every way; bot skips warps someone stands on), Heat Badge;
        setweather/resetweather/doweather; objects out of view follow setflag/clearflag
  - [x] 11 Petalburg gym (sliding doors: PetalburgGymOpenDoorsInstantly / SlideOpenDoors, instant), Balance Badge, HM Surf
  - [x] 12 Route 118/119 (planner carries the height level over bridges), Weather Institute, rival hands over Fly,
        Steven's Devon Scope, Kecleon, Winona's Feather Badge; Route 119/123 weather cycles by day
  - [x] 13 Route 120/121 (Cut), Lilycove, Mt. Pyre (the Blue Orb), Stern's interview, Slateport harbor, Magma hideout
        (the sub escapes); storybot plans on maps as their ON_LOAD scripts leave them (game_preview_map)
  - [x] 14 Mossdeep (Tate & Liza), Steven's house, HM Dive; 15 Dive (dive/emerge connections, setdivewarp), Seafloor
        Cavern boulder rooms (solver: up to 7 boulders by distance or id, waypoints), Groudon awakens
  - [x] 16 Sootopolis, Cave of Origin (setmaplayoutindex: all layouts packed, Ruby's lava), Groudon battle;
        17 Wallace's gym (thin/cracked ice, VAR_ICE_STEP_COUNT); 18 HM Waterfall, Victory Road (B1F/B2F boulders,
        bridge stairs), Wally; 19 Elite Four, Steven, Hall of Fame, credits (Ruby's credit pages), back home
  - [ ] storybot: the region graph ignores carried height levels (Victory Road needs explicit waypoints) and dive
        edges (scripted with `dive`/`emerge`)
  - [ ] orb flash in the Cave of Origin (sub_80818A4), underwater player sprite (surf sprite for now)
  - [ ] rotating gates (RotatingGate_InitPuzzle: Fortree gym, Trick House) are missing: the gym is walked straight through
  - [ ] cable car ride scene (CableCar special only warps)

## Multiplayer and cloud saves (added 2026-12-07)
- [x] **Local co-op, up to four players on one device** (2026-12-15, src/coop.c, tools/cooptest): one shared world,
  each player an own Game (party, bag, money, battles, menus, save `<name>.pN.esav`); the host's story flags and
  variables are merged every frame (except temporary flags/vars, Safari, Strength, Flash, Cycling Road); players
  on the same map share its people (the one running a script leads); others drawn with a coloured marker, NPCs
  walk round them, players block each other softly (keep pushing to pass). Split view 2 = halves, 3-4 = quarters;
  one shared view without lines when all are on one map and fit into the picture (hysteresis). Join: F5 (keyboard,
  split into halves when its owner has nothing else) or SELECT+START on a pad; F6 leaves. A in front of another
  player: battle (BK_LINK: each player chooses for its own team, no exp/money/white-out, teams restored, no items) or trade
  (the trade scene with trade evolutions; all saves written afterwards).
  - [x] Real player-vs-player battles: each player chooses for its own team (moves, switches, replacements, Baton
        Pass); the challenger's game runs the battle (battle_start_pvp), the partner's game holds a mirrored copy
        (bt_pvp_mirror: sides swapped, every text written a second time from its side) and only chooses; a step
        runs when both have chosen ("Waiting for ...")
  - [x] Switch controls (2026-12-16): libnx input; a short - and + joins / leaves, held two seconds quits; a lone
        Joy-Con pair opens the system controller screen (single mode, sideways, SL + SR = - and +). Untested on hardware.
  - [x] Zoom (2026-12-16): the shared view keeps the player's own size while the group fits, widens smoothly as they
        spread (same aspect, at most 640x360), widest when split
  - [x] Fixes after the first Switch evening with three players (2026-12-18): a joiner chooses its save from a list
        (by name and badges; saves another player plays are left out) or starts a new game with gender and its own
        name, instead of taking the save of its join number (players got each other's teams); no starter or
        Poke Balls given on joining: a player without a Pokemon chooses a starter once the story has handed out
        the first one (whoever took the lab's ball), items a script gives or takes reach every bag (Oak's Poke
        Balls); the nickname screen after a script's fadescreen was black (also in single player)
  - [x] CONTINUE: LEFT/RIGHT picks the main save or a co-op save to play alone (saves back into that file);
        fixed: since the first co-op commit the frontend dropped player 1's save request (saving from the menu
        did nothing)
  - [ ] Join from the title screen / an options entry
  - [ ] Music: only player 1's map/battle music plays; per-view music or a rule for the shared view
  - [ ] Several players in one script at once on the same map (the second one's people may jump back)
  - [ ] LAN between devices
- [ ] Reference / idea: FireRed multiplayer co-op mod (r/PokemonROMhacks):
  https://www.reddit.com/r/PokemonROMhacks/comments/1sxwjxr/pokemon_firered_multiplayer_coop_mod/
  (look at how it does co-op: shared world, both players visible, syncing; take ideas only, no code/assets)
- [ ] **Remote multiplayer**: the same features over the internet (server or P2P, lobby/pairing)
- [ ] **Save games via Campsite** (../campsite, see SPEC.md + docs/IMPLEMENTING.md + clib/): sync .esav files
  as a Campsite-aware engine under `engines/<engine_id>/<game_id>/saves/`, device pairing via code/QR,
  three-way merge, conflicts left to the user

## Mods (later)
- [x] **ROM hacks on FireRed (USA) Rev 0 (binary patches)**: recognised by code-block checksums
  (data/firered_us_rev0.refs, from tools/gen_refs.py: offsets/CRCs only); tables a hack moved are followed via the
  code's pointers. Tested: Ultra Violet 1.22 (IPS) starts, its new maps/NPCs load. Its few code tweaks are not run.
- [ ] **Decomp-based hacks** (e.g. FireRed Legacy, .bps of a full rebuild): every address moves -> needs a symbol
  map per hack (build from source for its .map, or match with tools/match_*.py); their C code changes must be
  reimplemented (see Lua).
- [x] **Lua 5.4 mods** (`--mod DIR`, mods/README.md): ROM access, symbols, free-space alloc, event scripts as Lua
  coroutines running the game's own script commands, map/event lib, text encoder, constants from pret.
- [ ] Data API: wild encounters, learnsets, evolutions, base stats, trades, marts, trainers; new maps from Lua
  (now: edit the pack's data/*.lua and maps/*.lua; mod packs with base = "<id>" to come).
- [ ] Mod "leafgreen": LeafGreen gameplay on a FireRed ROM (wild tables, trades, prizes, Deoxys form).
- [x] Script export: ROM scripts -> readable Lua (`--export-lua DIR`, mods/export); replaced by ember-pack's
  scripts/ (the exporter was removed with the ROM mode).
- [x] Ultra Violet 1.22 in German (2026-12-09): the user's IPS on FireRed (USA) Rev 0 -> ember-pack (new map groups 43/44
      = 4-Points Isle, unnamed maps get Lua names Map4_4) -> tools/pack_translate.py with the US and the German
      FireRed packs: every string and asset the hack kept comes from Feuerrot (DE), the engine plays it as BPRD; the
      hack's ~140 own strings come from a private overrides file (never in this repo). `make story-uv`
      (tests/story_uv: FireRed 01-10, then the League with UV's save question, 4-Points Isle: ferry, letter,
      house, Earthquake, Jirachi egg, Dread Mountain fossils; 13: Groudon, Kyogre, Rayquaza caught with Master Balls
      (storybot `wild catch`), the fossil scientists, the three Regis in the catacombs, Latias, then Latios).
      The hack moved the object graphics table and added the legendaries (152-156): rom_object_gfx_count counts
      the entries that still look like a GraphicsInfo.
  - [x] The rest of 4-Points Isle (story_uv 14): forest item balls, the town's people (the twin mayors and the
        Spiral Tower guardians are only talk), the PokeMart and the TM seller upstairs, the meteor guide, the
        tunnel to the Guardian Meadow. Nothing else in the hack's maps or the official players guide.
  - [x] Data garbage after the species table: the ROM's tables end at NUM_SPECIES (412); the packer gives the egg
        its name and Unown B-? Unown's (packer 20). The garbage had also broken pack_translate's alignment, so many
        Pokemon kept their English names in the German UV pack.
- [ ] Hooks for engine rules (running indoors, obedience, ...) as the hacks need them.
- [ ] **Asset extraction (like Ship of Harkinian)**: a one-time extractor turns the user's own ROM into an
  ember asset archive (PNG graphics, Lua/JSON data, maps, scripts, texts, songs); the engine then runs from the
  archive without the ROM. Needs an asset layer between engine and ROM (today many direct offset reads).
  Archives are generated locally and never distributed. Enables plain-file mods, HD packs, ROM hacks as data.
- [ ] **Mod support**: own scripts and graphics loaded from a mod folder next to the ROM, without touching the ROM
  - [ ] Scripts: replace or add event scripts / map scripts / texts (own script format or the ROM script bytecode
        from a file), new NPCs, items, trainers
  - [ ] Graphics: replace tiles, sprites, Pokémon pictures, UI (builds on the texture-pack loader of the graphics options)
  - [ ] Maps and data: own maps, encounter tables, Pokémon stats/learnsets
  - [ ] Load order and conflicts between several mods, an on/off list in the options menu

## Optional features (wishes from the community, all switchable in an options menu, default = original)
Collected from rom-hack / QoL threads (see sources in the chat). Engine-side, so cheap for us:
- [ ] **Fast forward** (hold / toggle, e.g. 2×–8×; the logic is decoupled from rendering) and instant text speed
- [ ] **Running indoors**, auto-run toggle
- [ ] **Reusable TMs** (keep the TM after use)
- [ ] **Physical/special split** (by move instead of by type) – optional, changes the balance
- [ ] **Modern Exp. Share** (whole party gets EXP), optional level caps
- [ ] **HMs without party slot** (field moves via key items / any compatible mon), deletable HMs
- [ ] **Portable PC** and heal-anywhere option for casual play
- [ ] More / expanded PC boxes, box search
- [ ] Gen-8+ ability behaviour toggles (Synchronize, Sturdy, Sitrus), Fairy type (big change, later)
- [ ] Save states (snapshot of `Game` – trivial with our design), quick save on the Miyoo sleep button
- [ ] Achievements (own system, RetroAchievements does not apply to a native engine)
- [ ] DexNav / encounter overview per route, nature/IV display in the summary
- [x] **Divers** (2026-12-16): third choice JUNGE / MÄDCHEN / DIVERS in Oak's and Birch's speech and the plain
      new-game dialog; Divers then picks one of the two figures (FIGUR 1 / 2, the picture shows it); the story and
      the ROM's scripts follow the figure (save.gender), the engine's own texts about the player are neutral
      ("großes Kind"; save.divers). The ROM's own script texts stay as they are.

## Graphics options (done, 2026-12-06)
All in own C code (src/gfx.c, src/png.c inflate/PNG reader), default = original look except scaling=smooth.
Start menu OPTIONEN / F2 / `--opt key=value`, saved in ember.cfg next to the save.
- [x] View: gba, 4:3, 16:9, 480x270, 640x360 (Switch 2x), auto. UI stays 240x160 and is anchored; battles/menus get clean margins.
- [x] Scaling fill/integer/smooth (sharp bilinear); filters Scale2x/3x/4x, scanlines, LCD; GBA colour correction.
- [x] Smoothed text (EPX on text pixels only; it is not a new font).
- [x] Day/night (system clock, outdoors), soft Flash light, map weather (fog, shade; rain/snow/ash/sand if a map sets them), eased fades.
- [x] Texture packs: textures/<w>x<h>_<hash>.png replace tiles/sprites at any multiple; dump to textures_dump/.
- [ ] NPCs of neighbouring maps are not drawn (more visible in the large views).
- [ ] Cutscenes that assume the 240x160 camera (NPCs walking in from off-screen).
- [ ] Weather changes from scripts (setweather is ignored); smooth (sub-frame) scrolling.

## Later: modern graphics
Approach still open. Because the game logic is completely separate from rendering (`game_render`/`battle_render`),
we can build our own renderer: e.g. higher resolution, 16:9 view, smooth scrolling, lighting/shaders,
HD sprites/tilesets, our own UI. The GBA renderer stays as the reference/fallback.
- Idea (user): a **complete 3D version**, e.g. with models from https://github.com/Pokemon-3D-api/assets.
  Licensing must be checked first: if the models come from official games, they are not bundled and are only
  loaded at runtime from the user's local copy (like the ROM). Needs: 3D overworld from the map/tile data
  (height from elevation/behaviour), camera, mon models in battles, animations.

## Game packs (engine runs packs, not ROMs)
Spec: docs/pack-format.md. ROM knowledge only in the converter (ember-pack); packs are built locally, never committed.
- [x] maps own metatiles/attributes and semantic header fields (pixel-identical, 205 maps)
- [x] ember-pack: tilesets (indexed PNG + palettes + meta/attr), layouts, maps -> engine loads maps from a pack
      (`--pack DIR`; all 819 FireRed + Ruby maps pixel-identical, FireRed story 15/15 from the pack, same frames)
- [x] packs are one file: <id>.ember (ZIP, own deflate/inflate in src/deflate.c + src/zip.c); a folder still works
- [x] overworld sprites (object graphics as frame strips + palette, surf blob, door animations); the object
      graphics count comes from the game (Ruby: 218 instead of FireRed's 152)
- [x] font (glyph masks + widths) and dialogue frame in a game-independent form (FireRed 2bpp and Ruby 4bpp
      fonts both decode to it); Prof. Oak's intro uses the same data
- [x] data tables I: species, moves, abilities, types + chart, experience, learnsets, evolutions, TM/HM and
      tutor moves, egg moves (src/gamedata.c; ROM and pack data compare equal for FireRed, Feuerrot, Rubin)
- [x] data tables II: items (with descriptions), trainer classes (money, rival, music), trainers + parties,
      wild encounters; Hoenn bag pockets are mapped onto the engine's pockets
- [x] data tables III: Pokédex entries, heal locations + respawns, region map section names, in-game trades,
      VS Seeker rematches
- [x] texts outside scripts: battle messages, stat names, PC + main menu texts, Hall of Fame, credits,
      elevator floors, ferry destinations, std strings, placeholders, multichoice menus, Pokédex ratings
      (fixes: the PC menu's BILL'S/SOMEONE'S PC and Oak's Pokédex rating were empty in the German ROM)
- [x] event scripts as Lua (scripts/): ember-pack decompiles every reachable script into one statement per
      command, texts/movements/marts as values, labels by name; the engine assembles them into its script memory
      (World.code) and maps refer to labels. FireRed story 15/15 from the pack, same frames; Rubin assembles clean
- [x] scripts: names instead of numbers (FLAG_*, VAR_*, ITEM_*, SPECIES_*, MOVE_*, TRAINER_*, songs, MSGBOX_*,
      specials, multichoice lists, movement actions); scripts/constants.lua defines them
- [x] scripts: names for goto_if conditions (EQ, NE, ...), std scripts, warp maps (MAP_*), LOCALID_PLAYER/CAMERA,
      map script types, fades, movement types, text colours
- [ ] scripts: per-map local ids for objects (LOCALID_*), compare values (TRUE/FALSE, item/species by context)
- [x] Ember-Only scripts: scripts/lua/*.lua run in the Lua runtime (also without a mod); script(label, fn)
      defines/replaces an event script; stubs and the run scratch area live in the pack's script memory
      (tests/ember_only/run.sh: the Pallet sign in Lua, yes/no, gives 2 potions)
- [x] mods in pack mode: S.replace/ember.replace by label (applied when the pack's scripts are assembled)
- [ ] mods in pack mode: map/event API on pack maps (M.set_script etc. still work on ROM data only)
- [x] named text codes (pret names: {PLAYER}, {COLOR RED}, {PAUSE 30}, {A_BUTTON}, battle {B_BUFF1}, \f, \v)
      instead of {XX} bytes; lossless (ROM and pack data/texts compare equal, story frames identical)
- [x] named assets (src/assets.inc -> gfx/assets.lua + PNGs): intro, title, Oak's speech (graphics + texts),
      Pokémon/trainer pictures, icons, window frames, Seagallop warps; ROM vs pack identical (5525 checks FR,
      tools/scenecheck: 5936 cut-scene frames FR + LG, story frames)
- [x] audio (songs + voicegroups + samples + cries; render-compared bit-exact, FR DE/US and Rubin)
- [x] remove ROM code from the engine: the engine plays packs only (game_open_pack/game_boot_pack, no ROM data,
      no symbol map); the ROM readers live in src/romread.c for ember-pack; tools take a pack or a ROM (its pack
      is built into build/packs/); the ROM-patching mod API, mods/export, mods/test(_data), map.lua, data.lua and
      tools/viewer are gone (story, cut scenes, worldtest, battletest, Ember-Only and a mod checked from packs)
- [ ] fonts/text window graphics and the remaining battle UI graphics through the same asset list
- [x] first-start: build the pack automatically from a ROM next to the binary (ember-pack linked in,
      src/packbuild.c; rebuilt when the manifest's packer version is older)
- [ ] first-start on Android/Switch: a "building the game pack" screen instead of a black one (a few seconds)
- [ ] mod hooks (ember.on): no engine events are wired yet
- [ ] GBA export: pack -> pret decomp export -> GBA ROM (see spec "Back to the GBA"); Ember-Only scripts excluded
- [ ] ember-edit: compact editor for Linux/Windows: ROM -> pack, pack -> ROM (via GBA export), edit maps,
      events, scripts, data, graphics; mods as packs on top of a base pack
  - [x] map editor (tools/ember_edit.c): metatiles (stamps, fill), collision/elevation, events and header,
        undo/redo, save into the pack (pack_write: other ZIP entries copied raw), play-test at the cursor (F5);
        --roundtrip (all 425 map files written back byte-identical), --selftest (edits, saves, checks)
  - [x] map resize, border, connections (with the way back), new maps; neighbour maps shown around the map
  - [x] script editor (map script files, labels, new script per event, syntax check on save, full check via
        ember-edit --check) and text editor for data/, text/ and the common script files
  - [x] tileset editing: metatile slots, attributes, tile pixels, palettes, new metatiles/tiles; --roundtrip writes
        all tilesets back byte-identical (unnamed behaviour values are kept as numbers since packer 2)
  - [x] data editor: forms over every data/*.lua (edits in place, constants checked and suggested, list entries
        added/removed where the lists differ in length), undo, Check boots the pack
  - [x] data editor: keys that other records have are added (moves for a party member, item, double), optional ones removed
  - [x] PNG: tiles exported as an indexed sheet and read back; a picture into a metatile layer or as new metatiles
        (equal and flipped tiles reused), also by dropping it on the window
  - [x] tile animations: ember-pack takes them from the ROM (packer 3; FireRed/LeafGreen 8, Ruby/Sapphire 52 including
        Rustboro's and Ever Grande's staggered ones, Mauville's two-table flowers, Sootopolis Gym's waterfall on tiles
        only the animation fills), the game plays them with the GBA's counters (anim_sync: Mauville and Pacifidlog run
        with the primary counter; tools/animtest), the editor lists, plays, edits and makes them, frames through PNG
- [x] debug tools in the game (src/debug.c): F3 info + collision/event view, F4 menu (warp, noclip, no wild,
      heal, give/take Pokémon and items, level, species, moves, money, flags, vars), Tab fast forward;
      tools/debugtest drives the menu and checks the results
- [x] game selection at start in game style (src/launcher.c): when several games are found next to the program,
      in packs/ or in the current folder (packs, pack folders, ROMs without a pack), with the game's names and
      whether a save exists; tools/launchertest draws it
  - [ ] touch input and the on-screen controls in the selection (Android); a "building the pack" screen
- [ ] hack profiles: a file per ROM hack that describes new script commands and table sizes, so ember-pack can
      convert hacks that change the engine (more species, own commands)
