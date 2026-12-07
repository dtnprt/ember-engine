-- Self-test of mods/lib/data.lua: round trips on the loaded ROM. Run headless:
--   ./build/ember rom.gba --mod mods/test_data --new --script W2 --mute
-- Prints "data.lua: N checks OK" or stops with the first failed check.
local C, D = require("const"), require("data")
local n = 0
local function eq(a, b, what)
  n = n + 1
  if a ~= b then error(("%s: expected %s, got %s"):format(what, tostring(b), tostring(a)), 2) end
end
local function map(m) return m end                         -- MAP_* constants are (group << 8 | num)

-- wild encounters: Route 1 grass exists, rewrite it, read it back
local r1 = D.wild_get(map(C.MAP_ROUTE1), "land")
assert(r1 and #r1 == 12, "Route 1 land table")
eq(r1[1][3] == C.SPECIES_PIDGEY or r1[1][3] == C.SPECIES_RATTATA, true, "Route 1 slot 1 species")
local t = { rate = 50 }
for i = 1, 12 do t[i] = { 40, 45, C.SPECIES_MEW } end
D.wild_set(C.MAP_ROUTE1, "land", t)
local r = D.wild_get(C.MAP_ROUTE1, "land")
eq(r.rate, 50, "wild rate"); eq(r[7][3], C.SPECIES_MEW, "wild species"); eq(r[12][2], 45, "wild max level")

-- a kind the map does not have yet (Route 1 has no water)
eq(D.wild_get(C.MAP_ROUTE1, "water"), nil, "Route 1 water before")
local w = { rate = 4 }
for i = 1, 5 do w[i] = { 5, 10, C.SPECIES_MAGIKARP } end
D.wild_set(C.MAP_ROUTE1, "water", w)
eq(D.wild_get(C.MAP_ROUTE1, "water")[5][3], C.SPECIES_MAGIKARP, "new water table")

-- a map without any encounters (Pallet Town): the header table is copied and extended
eq(D.wild_get(C.MAP_PALLET_TOWN, "land"), nil, "Pallet before")
local p = { rate = 20 }
for i = 1, 12 do p[i] = { 3, 3, C.SPECIES_PIKACHU } end
D.wild_set(C.MAP_PALLET_TOWN, "land", p)
eq(D.wild_get(C.MAP_PALLET_TOWN, "land")[3][3], C.SPECIES_PIKACHU, "Pallet after")
eq(D.wild_get(C.MAP_ROUTE1, "land")[1][3], C.SPECIES_MEW, "Route 1 survives the copy")
eq(D.wild_get(C.MAP_VIRIDIAN_FOREST, "land") ~= nil, true, "Viridian Forest survives the copy")

-- learnsets: Bulbasaur starts with Tackle + Growl; grow and shrink it
local ls = D.learnset_get(C.SPECIES_BULBASAUR)
eq(ls[1][2], C.MOVE_TACKLE, "Bulbasaur first move")
local before = #ls
ls[#ls + 1] = { 60, C.MOVE_SOLAR_BEAM }; ls[#ls + 1] = { 61, C.MOVE_PETAL_DANCE }
D.learnset_set(C.SPECIES_BULBASAUR, ls)
local ls2 = D.learnset_get(C.SPECIES_BULBASAUR)
eq(#ls2, before + 2, "learnset grown"); eq(ls2[#ls2][2], C.MOVE_PETAL_DANCE, "learnset last move")
D.learnset_set(C.SPECIES_BULBASAUR, { { 1, C.MOVE_TACKLE } })
eq(#D.learnset_get(C.SPECIES_BULBASAUR), 1, "learnset shrunk in place")

-- species names
local old = D.species_name(C.SPECIES_PIDGEY)
eq(#old > 0, true, "Pidgey has a name")
D.species_name(C.SPECIES_PIDGEY, "TESTVOGEL")
eq(D.species_name(C.SPECIES_PIDGEY), "TESTVOGEL", "species rename")
D.species_name(C.SPECIES_PIDGEY, old)

-- in-game trades: trade 0 is Abra for Mr. Mime (FireRed) / the first trade of the game
local tr = D.trade_get(0)
eq(tr.species > 0 and tr.wants > 0, true, "trade 0 readable")
D.trade_set(0, { nickname = "LUA", species = C.SPECIES_EEVEE, wants = C.SPECIES_PIDGEY })
tr = D.trade_get(0)
eq(tr.nickname, "LUA", "trade nickname"); eq(tr.species, C.SPECIES_EEVEE, "trade species"); eq(tr.wants, C.SPECIES_PIDGEY, "trade wants")

-- byte search
local at = D.find("\x01\x02\x03\x04\x05\x06\x07\x08\x09")
eq(at == nil or at >= 0, true, "find runs")

ember.log(("data.lua: %d checks OK (%s, %s)"):format(n, ember.game(), ember.lang()))
