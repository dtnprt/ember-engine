-- Game data tables in the ROM, by name. Same layout in every FireRed/LeafGreen language.
local C = require("const")
local D = {}

local function ptr(o) local p = ember.u32(o); if p >> 24 == 8 then return p & 0xFFFFFF end end
local function le16(v) return string.char(v & 0xFF, (v >> 8) & 0xFF) end

-- ---- wild encounters -------------------------------------------------------------------------------
-- kinds and slot counts; a table: { rate = n, { min, max, SPECIES }, ... }
D.WILD = { land = { 4, 12 }, water = { 8, 5 }, rock = { 12, 5 }, fishing = { 16, 10 } }

local function wild_header(map)
  local t = ember.sym("gWildMonHeaders")
  for i = 0, 400 do
    local e = t + i * 20
    local g = ember.u8(e)
    if g == 0xFF then return nil, e end
    if (g << 8 | ember.u8(e + 1)) == map then return e end
  end
end

function D.wild_get(map, kind)
  local h = wild_header(map)
  if not h then return nil end
  local info = ptr(h + D.WILD[kind][1])
  if not info then return nil end
  local mons, t = ptr(info + 4), { rate = ember.u8(info) }
  for i = 0, D.WILD[kind][2] - 1 do
    local m = mons + i * 4
    t[#t + 1] = { ember.u8(m), ember.u8(m + 1), ember.u16(m + 2) }
  end
  return t
end

function D.wild_set(map, kind, t)
  local slot, n = D.WILD[kind][1], D.WILD[kind][2]
  assert(#t == n, ("wild %s needs %d slots, got %d"):format(kind, n, #t))
  local h, endp = wild_header(map)
  if not h then                                            -- new map: copy the table with one more entry
    local old = ember.sym("gWildMonHeaders")
    local len = endp - old
    local new = ember.alloc(len + 40)
    ember.write(new, ember.read(old, len))
    h = new + len
    ember.write(h, string.char(map >> 8, map & 0xFF, 0, 0) .. string.rep("\0", 16))
    ember.write(h + 20, ember.read(endp, 20))               -- the end marker
    ember.sym_set("gWildMonHeaders", new)
  end
  local bytes = {}
  for i, m in ipairs(t) do bytes[i] = string.char(m[1], m[2]) .. le16(m[3]) end
  local info = ptr(h + slot)
  if not info then                                         -- no encounters of this kind yet
    info = ember.alloc(8)
    ember.w32(info + 4, 0x08000000 + ember.alloc(n * 4))
    ember.w32(h + slot, 0x08000000 + info)
  end
  ember.w8(info, t.rate or ember.u8(info))
  ember.write(ptr(info + 4), table.concat(bytes))
end

-- ---- species --------------------------------------------------------------------------------------------
function D.species_name(sp, s)                             -- read or set (string) the name
  local o = ember.sym("gSpeciesNames") + sp * 11
  if s == nil then return require("text").decode(o, 10) end
  local b = require("text").encode(s)
  assert(#b <= 11, "name too long")
  ember.write(o, b .. string.rep("\xFF", 11 - #b))
end

-- level-up moves: { {level, MOVE}, ... }
function D.learnset_get(sp)
  local o, t = ptr(ember.sym("gLevelUpLearnsets") + sp * 4), {}
  while true do
    local v = ember.u16(o)
    if v == 0xFFFF then break end
    t[#t + 1] = { v >> 9, v & 0x1FF }
    o = o + 2
  end
  return t
end

function D.learnset_set(sp, t)
  local b = {}
  for i, m in ipairs(t) do b[i] = le16(m[1] << 9 | m[2]) end
  b[#b + 1] = "\xFF\xFF"
  local s = table.concat(b)
  local tab = ember.sym("gLevelUpLearnsets") + sp * 4
  local old = ptr(tab)
  if #D.learnset_get(sp) >= #t then ember.write(old, s)   -- fits in place
  else
    local o = ember.alloc(#s, 2)
    ember.write(o, s)
    ember.w32(tab, 0x08000000 + o)
  end
end

-- ---- in-game trades ------------------------------------------------------------------------------------
-- fields: nickname, species, ivs{6}, ability, ot_id, conditions{5}, personality, item, mail, ot_name, ot_gender,
--         sheen, wants
local TR = 0x3C
function D.trade_set(idx, t)
  local o = ember.sym("sInGameTrades") + idx * TR
  local text = require("text")
  local function str(at, s, n)
    local b = text.encode(s)
    assert(#b <= n, "trade text too long: " .. s)
    ember.write(at, b .. string.rep("\xFF", n - #b))
  end
  if t.nickname then str(o, t.nickname, 11) end
  if t.species then ember.w16(o + 0x0C, t.species) end
  if t.ivs then for k = 1, 6 do ember.w8(o + 0x0D + k, t.ivs[k]) end end
  if t.ability then ember.w8(o + 0x14, t.ability) end
  if t.ot_id then ember.w32(o + 0x18, t.ot_id) end
  if t.conditions then for k = 1, 5 do ember.w8(o + 0x1B + k, t.conditions[k]) end end
  if t.personality then ember.w32(o + 0x24, t.personality) end
  if t.item then ember.w16(o + 0x28, t.item) end
  if t.mail then ember.w8(o + 0x2A, t.mail) end
  if t.ot_name then str(o + 0x2B, t.ot_name, 11) end
  if t.ot_gender then ember.w8(o + 0x36, t.ot_gender) end
  if t.sheen then ember.w8(o + 0x37, t.sheen) end
  if t.wants then ember.w16(o + 0x38, t.wants) end
end
function D.trade_get(idx)
  local o = ember.sym("sInGameTrades") + idx * TR
  local text = require("text")
  return { nickname = text.decode(o, 11), species = ember.u16(o + 0x0C), wants = ember.u16(o + 0x38) }
end

-- ---- bytes search (for small script edits) --------------------------------------------------------------
function D.find(bytes, from, to)
  local chunk = 0x10000
  for o = from or 0, (to or ember.size()) - 1, chunk - #bytes do
    local n = math.min(chunk, (to or ember.size()) - o)
    local i = ember.read(o, n):find(bytes, 1, true)
    if i then return o + i - 1 end
  end
end
D.le16 = le16
return D
