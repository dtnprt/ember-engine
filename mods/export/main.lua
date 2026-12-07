-- Script export: every map's event scripts (map scripts, NPCs, signs, triggers and everything they reach) as
-- readable Lua in the style of mods/lib/script.lua. Run with
--     ./build/ember rom.gba --export-lua OUTDIR
-- The output is made from your ROM: keep it local, never commit or share it.
--
-- One file per map (maps/<MAP_NAME>.lua) plus common.lua for scripts reached from several maps. All files fill
-- the table of scripts.lua, so X.<label>() calls work across files. Control flow:
--   goto L -> return X.L()     call L -> X.L()     goto_if c L -> if S.cond(c) then return X.L() end
local C, T, M = require("const"), require("text"), require("map")
local OUT = ember.arg ~= "" and ember.arg or "export"

-- reverse constant tables
local rev = {}
for k, v in pairs(C) do
  local p = k:match("^(%u+)_")
  if p then
    rev[p] = rev[p] or {}
    local old = rev[p][v]
    if not old or #k < #old or (#k == #old and k < old) then rev[p][v] = k end
  end
end
local function cname(prefix, v) local n = rev[prefix] and rev[prefix][v]; return n and ("C." .. n) end

-- commands -----------------------------------------------------------------------------------------------------
local OP = {}
for op = 0, 255 do local n, sz = ember.cmd_info(op); if n then OP[op] = { name = n, sizes = sz } end end
local TB_PTRS = { [0] = 2, 3, 3, 1, 3, 2, 4, 3, 4, 2 }
local STOP = { ["end"] = true, ["return"] = true, ["goto"] = true, gotostd = true, vgoto = true, gotonative = true,
               gotopostbattlescript = true, gotobeatenscript = true, endram = true }

local function rptr(o) local p = ember.u32(o); if p >> 24 == 8 or p >> 24 == 9 then return p & 0x1FFFFFF end end
local function valid(off) return off and off > 0 and off < ember.size() and off < 0xFF0000 end

local labels = {}                                          -- off -> label
local function camel(map) return (map:gsub("^MAP_", ""):lower():gsub("_?(%w)(%w*)", function(a, b) return a:upper() .. b end)) end
local owners
local function label(off)
  if not labels[off] then
    local n = ember.sym_at(off)
    if not n then
      local only, k = nil, 0
      for m in pairs(owners and owners[off] or {}) do only = m; k = k + 1 end
      n = (k == 1 and camel(only) .. "_" or "") .. ("Script_%06X"):format(off)
    end
    labels[off] = n
  end
  return labels[off]
end
local function name_entry(off, map, what)                  -- readable names for entry points without a symbol
  if labels[off] or ember.sym_at(off) then return end
  labels[off] = camel(map) .. "_" .. what
end
local function q(s) return '"' .. s:gsub('"', '\\"') .. '"' end
local function textarg(off) if valid(off) then return q(T.decode(off, 2000)) end return ("0x%08X"):format(off) end
local function movement(off)
  local t = {}
  for i = 0, 255 do local b = ember.u8(off + i); if b == 0xFE then break end; t[#t + 1] = ("0x%02X"):format(b) end
  return "{" .. table.concat(t, ", ") .. "}"
end

-- decode one instruction at off: returns { name, args = {raw}, len }
local function decode(off)
  local op = ember.u8(off)
  local info = OP[op]
  if not info then return nil end
  local args, p = {}, off + 1
  if info.sizes == "V" then                                -- trainerbattle type trainer local ptrs...
    local ty = ember.u8(p); args[1] = { 1, ty }; args[2] = { 2, ember.u16(p + 1) }; args[3] = { 2, ember.u16(p + 3) }
    p = p + 5
    for _ = 1, TB_PTRS[ty] or 0 do args[#args + 1] = { 4, ember.u32(p) }; p = p + 4 end
  else
    for sz in info.sizes:gmatch("%d") do
      local n = tonumber(sz)
      local v = n == 1 and ember.u8(p) or n == 2 and ember.u16(p) or ember.u32(p)
      args[#args + 1] = { n, v }; p = p + n
    end
  end
  return { op = op, name = info.name, args = args, len = p - off }
end

-- discovery ----------------------------------------------------------------------------------------------------
local order, queue = {}, {}
owners = {}
local function reach(off, owner)
  if not valid(off) then return end
  if not owners[off] then owners[off] = {}; order[#order + 1] = off; queue[#queue + 1] = { off, owner } end
  owners[off][owner] = true
end
local function is_target(name, i, sz)                      -- argument i of name is a script pointer
  if name == "goto" or name == "call" or name == "vgoto" then return i == 1 end
  if name == "goto_if" or name == "call_if" or name == "vgoto_if" then return i == 2 end
  return false
end

local function scan(off, owner)                            -- follow one script, queue the scripts it reaches
  local seen = 0
  while seen < 2000 do
    local ins = decode(off)
    if not ins then return end
    for i, a in ipairs(ins.args) do
      if is_target(ins.name, i) then reach(a[2] & 0x1FFFFFF, owner) end
      if ins.name == "trainerbattle" and i >= 4 then
        local ty, k = ins.args[1][2], i - 3
        local script_ptr = ((ty == 1 or ty == 2) and k == 3) or ((ty == 6 or ty == 8) and k == 4)
        if script_ptr then reach(a[2] & 0x1FFFFFF, owner) end
      end
    end
    off = off + ins.len; seen = seen + 1
    if STOP[ins.name] then return end
    if off ~= nil and ember.sym_at(off) and owners[off] == nil then reach(off, owner); return end  -- falls into the next label
    if owners[off] then owners[off][owner] = true; return end
  end
end

-- entry points per map
local maps = {}
local byid = {}                                            -- one name per map id (aliases: the first by name)
for k, v in pairs(C) do
  if k:match("^MAP_") and type(v) == "number" and v < 0xFF00 and (not byid[v] or k < byid[v]) then byid[v] = k end
end
for v, k in pairs(byid) do maps[#maps + 1] = { k, v } end
table.sort(maps, function(a, b) return a[2] < b[2] end)
local entries = {}                                         -- map name -> list of { what, off }
for _, mp in ipairs(maps) do
  local name, id = mp[1], mp[2]
  local ok, h = pcall(M.header, id)
  if ok and h and h < ember.size() then
    local e, list = {}, {}
    local function add(what, off, short) if valid(off) then list[#list + 1] = { what, off, short }; reach(off, name) end end
    local ms = M.ptr(h + 8)
    if ms then
      for i = 0, 15 do
        local ty = ember.u8(ms + i * 5); if ty == 0 then break end
        local p = rptr(ms + i * 5 + 1)
        if ty == 2 or ty == 4 then                         -- table of { var, value, script }
          for j = 0, 31 do
            local var = p and ember.u16(p + j * 8); if not var or var == 0 then break end
            add(("map script %d (%s == %d)"):format(ty, cname("VAR", var) or ("0x%X"):format(var), ember.u16(p + j * 8 + 2)), rptr(p + j * 8 + 4), ("MapScript%d_%d"):format(ty, j))
          end
        else add(("map script %d"):format(ty), p, ("MapScript%d"):format(ty)) end
      end
    end
    for i, o in ipairs(M.objects(h)) do add(("object %d at %d,%d"):format(o.id, o.x, o.y), o.script, ("Object%d"):format(o.id)) end
    for _, s in ipairs(M.signs(h)) do if s.kind < 5 then add(("sign at %d,%d"):format(s.x, s.y), s.script, ("Sign_%d_%d"):format(s.x, s.y)) end end
    for _, t in ipairs(M.triggers(h)) do add(("trigger at %d,%d"):format(t.x, t.y), t.script, ("Trigger_%d_%d"):format(t.x, t.y)) end
    entries[name] = list
  end
end
for _, mp in ipairs(maps) do                               -- name entry points used by one map only
  local map, list = mp[1], entries[mp[1]] or {}
  for _, e in ipairs(list) do
    local k = 0; for _ in pairs(owners[e[2]]) do k = k + 1 end
    if k == 1 then name_entry(e[2], map, e[3]) end
  end
end
local qi = 1
while qi <= #queue do scan(queue[qi][1], queue[qi][2]); qi = qi + 1 end

-- writing ------------------------------------------------------------------------------------------------------
local FLAGCMD = { setflag = 1, clearflag = 1, checkflag = 1 }
local function fmt_arg(ins, i, a)
  local n, v, name = a[1], a[2], ins.name
  if n == 4 then
    local off = v & 0x1FFFFFF
    if is_target(name, i) then return nil end
    if name == "loadword" or name == "message" or name == "bufferstring" or name == "braillemessage" then return textarg(off) end
    if name == "applymovement" or name == "applymovementat" then return movement(off) end
    if name == "trainerbattle" then
      local ty, k = ins.args[1][2], i - 3
      if ((ty == 1 or ty == 2) and k == 3) or ((ty == 6 or ty == 8) and k == 4) then return ("S.ptr(0x%06X) --[[%s]]"):format(off, label(off)) end
      return textarg(off)
    end
    return v >> 24 == 8 and ("S.ptr(0x%06X)"):format(off) or ("0x%X"):format(v)
  end
  if n == 2 then
    if FLAGCMD[name] then return cname("FLAG", v) or ("0x%X"):format(v) end
    if v >= 0x4000 and v < 0x4100 or v >= 0x8000 and v <= 0x8014 then return cname("VAR", v) or ("0x%X"):format(v) end
    if (name == "givemon" or name == "setwildbattle" or name == "playmoncry" or name == "bufferspeciesname" or name == "showmonpic") and i == 1 then return cname("SPECIES", v) or tostring(v) end
    if (name:match("item") or name:match("decoration")) and i == 1 then return cname("ITEM", v) or tostring(v) end
    if name == "playse" then return cname("SE", v) or tostring(v) end
    if name == "playbgm" or name == "playfanfare" then return cname("MUS", v) or tostring(v) end
  end
  return tostring(v)
end

local function emit(off, out)
  local seen, prev = 0, nil
  local function line(s) out[#out + 1] = "  " .. s end
  while seen < 2000 do
    if seen > 0 and owners[off] then line(("return X.%s()"):format(label(off))); return end
    local ins = decode(off)
    if not ins then line(("-- unknown opcode 0x%02X at 0x%06X"):format(ember.u8(off), off)); return end
    local n, a = ins.name, ins.args
    local nexti = decode(off + ins.len)
    if n == "end" or n == "return" or n == "endram" then line("do return end"); return
    elseif n == "goto" or n == "vgoto" then line(("return X.%s()"):format(label(a[1][2] & 0x1FFFFFF))); return
    elseif n == "call" then line(("X.%s()"):format(label(a[1][2] & 0x1FFFFFF)))
    elseif n == "goto_if" or n == "vgoto_if" then line(("if S.cond(%d) then return X.%s() end"):format(a[1][2], label(a[2][2] & 0x1FFFFFF)))
    elseif n == "call_if" then line(("if S.cond(%d) then X.%s() end"):format(a[1][2], label(a[2][2] & 0x1FFFFFF)))
    elseif n == "special" then
      local sn = ember.special(a[1][2]); line(sn and ("S.special_named(%q)"):format(sn) or ("S.cmd(\"special\", %d)"):format(a[1][2]))
    elseif n == "loadword" and a[1][2] == 0 and nexti and nexti.name == "callstd" and not owners[off + ins.len] then
      line(("S.msgbox(%s, %s)"):format(textarg(a[2][2] & 0x1FFFFFF), cname("MSGBOX", nexti.args[1][2]) or nexti.args[1][2]))
      off = off + ins.len; ins = nexti
    else
      local t = {}
      for i = 1, #a do local s = fmt_arg(ins, i, a[i]); if s then t[#t + 1] = s end end
      line(("S.cmd(%q%s)"):format(n, #t > 0 and (", " .. table.concat(t, ", ")) or ""))
      if STOP[n] then return end
    end
    off = off + ins.len; seen = seen + 1
  end
end

local function count(t) local k = 0; for _ in pairs(t) do k = k + 1 end; return k end
local files = {}                                           -- file -> list of offsets
for _, off in ipairs(order) do
  local f = "common"
  if count(owners[off]) == 1 then f = "maps/" .. next(owners[off]) end
  files[f] = files[f] or {}
  table.insert(files[f], off)
end

if package.config:sub(1, 1) == "\\" then                -- Windows: cmd's mkdir creates parent folders too
  os.execute(('mkdir "%s\\maps" 2>NUL'):format((OUT:gsub("/", "\\"):gsub('"', ""))))
else
  os.execute(("mkdir -p '%s/maps'"):format((OUT:gsub("'", ""))))
end
local function write(path, s) local fh = assert(io.open(OUT .. "/" .. path, "w")); fh:write(s); fh:close() end
write("scripts.lua", "-- generated by ember --export-lua: the shared table of exported scripts\nreturn {}\n")
local HEAD = ("-- generated by ember --export-lua from %s (%s); local use only, do not distribute\n"
  .. "local S, C, X = require(\"script\"), require(\"const\"), require(\"scripts\")\n"):format(ember.game(), ember.lang())
local nscripts = 0
local fnames = {}
for f in pairs(files) do fnames[#fnames + 1] = f end
table.sort(fnames)
for _, f in ipairs(fnames) do
  local list = files[f]
  table.sort(list)
  local out = { HEAD }
  local mapname = f:match("^maps/(.*)")
  if mapname and entries[mapname] then
    out[#out + 1] = ("-- %s: entry points"):format(mapname)
    for _, e in ipairs(entries[mapname]) do out[#out + 1] = ("--   %-28s X.%s"):format(e[1], label(e[2])) end
  end
  for _, off in ipairs(list) do
    out[#out + 1] = ("\n-- 0x%06X\nX.%s = function()"):format(off, label(off))
    emit(off, out)
    out[#out + 1] = "end"
    nscripts = nscripts + 1
  end
  write(f .. ".lua", table.concat(out, "\n") .. "\n")
end
ember.log(("export: %d scripts from %d maps written to %s"):format(nscripts, count(entries), OUT))
