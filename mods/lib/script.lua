-- Event scripts in Lua. A function given to script(label, fn) runs as the game pack's script <label>: every
-- command below runs the game's own script command (same behaviour as on the GBA) and returns when it is done.
--   local S = require("script")
--   script("PalletTown_EventScript_Sign", function()
--     S.cmd("lockall")
--     if not S.flag(C.FLAG_X) then S.msgbox("Hallo {PLAYER}!") ; S.giveitem(C.ITEM_POTION) end
--     S.cmd("releaseall")
--   end)
local text = require("text")
local C = require("const")
local S = {}

local function le(v, n)
  local t = {}
  for i = 1, n do t[i] = v % 256; v = v // 256 end
  return string.char(table.unpack(t))
end

-- assemble one command from its name and arguments (numbers; strings become text pointers)
function S.asm(name, ...)
  local op, sizes = ember.cmd(name)
  if not op then error("unknown script command " .. name) end
  local args, out = { ... }, { string.char(op) }
  local k = 1
  if sizes == "V" then                                     -- trainerbattle: type, trainer, local id, pointers
    sizes = "122" .. ("4"):rep(#args - 3)
  end
  for sz in sizes:gmatch("%d") do
    local v = args[k]; k = k + 1
    if type(v) == "string" then v = 0x08000000 + ember.scratch_text(text.encode(v)) end
    if type(v) == "boolean" then v = v and 1 or 0 end
    if type(v) == "table" then                             -- movement list: bytes + 0xFE in scratch space
      local b = { table.unpack(v) }; b[#b + 1] = 0xFE
      v = 0x08000000 + ember.scratch_text(string.char(table.unpack(b)))
    end
    out[#out + 1] = le(v or 0, tonumber(sz))
  end
  return table.concat(out)
end

function S.cmd(name, ...) ember.run(S.asm(name, ...)) end
function S.new(fn) return ember.script(fn) end
function S.ptr(off) return 0x08000000 + off end

-- run a ROM/Lua special by name (pret name), e.g. S.special_named("HealPlayerParty")
function S.special_named(name) S.cmd("special", ember.special(name) or error("unknown special " .. name)) end
function S.cond(c) return ember.cond(c) end                -- goto_if condition c (0 < 1 = 2 > 3 <= 4 >= 5 !=) on the last compare

-- results and state
function S.flag(id, v) if v == nil then return ember.flag(id) end ember.flag(id, v) end
function S.var(id, v) if v == nil then return ember.var(id) end ember.var(id, v) end
function S.result() return ember.var(C.VAR_RESULT) end

-- common commands (pret names)
local simple = { "lock", "lockall", "release", "releaseall", "faceplayer", "waitmessage", "closemessage",
  "waitmovement", "special", "specialvar", "setflag", "clearflag", "setvar", "addvar", "playse", "playfanfare",
  "waitfanfare", "playbgm", "fadescreen", "delay", "addobject", "removeobject", "setobjectxy", "warp", "warpsilent",
  "setmetatile", "special", "givemon", "checkitem", "additem", "removeitem", "checkitemspace", "getpartysize",
  "bufferspeciesname", "bufferitemname", "playmoncry", "waitmoncry", "showmoneybox", "hidemoneybox", "checkmoney",
  "removemoney", "addmoney", "setrespawn", "dofieldeffect", "showmonpic", "hidemonpic", "waitbuttonpress",
  "copyvar", "random", "pokemart", "trainerbattle", "multichoice", "yesnobox" }
for _, n in ipairs(simple) do S[n] = function(...) S.cmd(n, ...) end end
S.wait = S.delay

-- msgbox(text, type): like pret's msgbox macro (loadword 0, text; callstd type)
function S.message(t) S.cmd("message", t) end
function S.msgbox(t, kind)
  ember.run(S.asm("loadword", 0, t) .. S.asm("callstd", kind or C.MSGBOX_DEFAULT))
end
function S.yesno(t)                                        -- true for YES
  S.msgbox(t, C.MSGBOX_YESNO)
  return S.result() == 1
end
function S.giveitem(item, qty)                             -- the standard "obtained an item" sequence
  ember.run(S.asm("setorcopyvar", C.VAR_0x8000, item) .. S.asm("setorcopyvar", C.VAR_0x8001, qty or 1)
           .. S.asm("callstd", C.STD_OBTAIN_ITEM))
  return S.result() == 1
end
function S.goto_rom(off) ember.run(S.asm("goto", S.ptr(off))) end   -- continue at a script offset (does not return)
function S.call_rom(off) ember.run(S.asm("call", S.ptr(off))) end
local function label_addr(name) return ember.label(name) or error("unknown script label " .. name) end
function S.goto_label(name) ember.run(S.asm("goto", label_addr(name))) end   -- continue in the pack's script <name>
function S.call_label(name) ember.run(S.asm("call", label_addr(name))) end

-- movement: list of movement action ids, ends with 0xFE
function S.move(obj, actions)
  local b = {}
  for i, a in ipairs(actions) do b[i] = a end
  b[#b + 1] = 0xFE
  local o = ember.scratch_text(string.char(table.unpack(b)))
  ember.run(S.asm("applymovement", obj, S.ptr(o)) .. S.asm("waitmovement", 0))
end

-- replace a script by its label with a Lua function: everything that jumps there now runs Lua (ROM: the symbol;
-- game pack: the label, e.g. in an Ember-Only file scripts/lua/*.lua, where script(label, fn) does the same)
function S.replace(label, fn) ember.replace(label, fn) end
return S
