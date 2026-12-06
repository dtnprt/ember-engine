-- Maps in the ROM: headers, events (NPCs, warps, triggers, signs). All offsets are ROM offsets.
--   local M = require("map")
--   local h = M.header(C.MAP_PALLET_TOWN)
--   for _, s in ipairs(M.signs(h)) do print(s.x, s.y, s.script) end
local M = {}

local function ptr(o) local p = ember.u32(o); if p >> 24 == 8 then return p & 0xFFFFFF end end
M.ptr = ptr
local function s16(o) local v = ember.u16(o); return v >= 0x8000 and v - 0x10000 or v end

function M.header(id)                                      -- id = MAP_* constant (group << 8 | num)
  local groups = ember.sym("gMapGroups")
  local g = ptr(groups + (id >> 8) * 4)
  return g and ptr(g + (id & 0xFF) * 4)
end

function M.events(h)
  local e = ptr(h + 4)
  return { at = e, nobj = ember.u8(e), nwarp = ember.u8(e + 1), ncoord = ember.u8(e + 2), nbg = ember.u8(e + 3),
           obj = ptr(e + 4), warp = ptr(e + 8), coord = ptr(e + 12), bg = ptr(e + 16) }
end

function M.objects(h)
  local e, t = M.events(h), {}
  for i = 0, e.nobj - 1 do
    local o = e.obj + i * 24
    t[#t + 1] = { at = o, id = ember.u8(o), gfx = ember.u8(o + 1), x = s16(o + 4), y = s16(o + 6),
                  movement = ember.u8(o + 9), trainer = ember.u16(o + 12), script = ptr(o + 16), script_at = o + 16,
                  flag = ember.u16(o + 20) }
  end
  return t
end

function M.signs(h)
  local e, t = M.events(h), {}
  for i = 0, e.nbg - 1 do
    local o = e.bg + i * 12
    t[#t + 1] = { at = o, x = s16(o), y = s16(o + 2), kind = ember.u8(o + 5), script = ptr(o + 8), script_at = o + 8 }
  end
  return t
end

function M.triggers(h)
  local e, t = M.events(h), {}
  for i = 0, e.ncoord - 1 do
    local o = e.coord + i * 16
    t[#t + 1] = { at = o, x = s16(o), y = s16(o + 2), var = ember.u16(o + 6), value = ember.u16(o + 8),
                  script = ptr(o + 12), script_at = o + 12 }
  end
  return t
end

function M.warps(h)
  local e, t = M.events(h), {}
  for i = 0, e.nwarp - 1 do
    local o = e.warp + i * 8
    t[#t + 1] = { at = o, x = s16(o), y = s16(o + 2), warp = ember.u8(o + 5), map = ember.u8(o + 7) << 8 | ember.u8(o + 6) }
  end
  return t
end

-- find an event at x,y in a list from objects/signs/triggers
function M.at(list, x, y) for _, e in ipairs(list) do if e.x == x and e.y == y then return e end end end

-- point an event at a Lua script (from script.new)
function M.set_script(ev, stub) ember.w32(ev.script_at, 0x08000000 + stub) end
return M
