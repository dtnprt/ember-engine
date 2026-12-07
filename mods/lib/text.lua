-- Text in the game's character set. Line breaks: "\n" next line, "\v" scroll up (pret \l), "\f" new box (pret \p).
-- Codes in braces like pret: {PLAYER}, {RIVAL}, {STR_VAR_1}, {COLOR BLUE}...
local charmap = require("charmap")
local M = {}

function M.encode(s)
  local out, i = {}, 1
  while i <= #s do
    local c = s:sub(i, i)
    if c == "\v" then out[#out + 1] = 0xFA; i = i + 1
    elseif c == "\f" then out[#out + 1] = 0xFB; i = i + 1
    elseif c == "{" then
      local j = s:find("}", i, true) or error("text: missing } in " .. s)
      for word in s:sub(i + 1, j - 1):gmatch("%S+") do
        local code = charmap.codes[word] or error("text: unknown code {" .. word .. "}")
        for _, b in ipairs(code) do out[#out + 1] = b end
      end
      i = j + 1
    else
      local len = 1                                        -- one UTF-8 character
      local b = s:byte(i)
      if b >= 0xF0 then len = 4 elseif b >= 0xE0 then len = 3 elseif b >= 0xC0 then len = 2 end
      local ch = s:sub(i, i + len - 1)
      local code = charmap.chars[ch] or error(("text: no character for %q"):format(ch))
      for _, x in ipairs(code) do out[#out + 1] = x end
      i = i + len
    end
  end
  out[#out + 1] = 0xFF
  local parts = {}
  for k = 1, #out, 4000 do parts[#parts + 1] = string.char(table.unpack(out, k, math.min(k + 3999, #out))) end
  return table.concat(parts)
end

-- text placed permanently in free ROM space (for data); returns its offset
local cache = {}
function M.rom(s)
  if cache[s] then return cache[s] end
  local b = M.encode(s)
  local o = ember.alloc(#b, 1)
  ember.write(o, b)
  cache[s] = o
  return o
end

-- decode game text at a ROM offset (for exports and debugging)
local rev
function M.decode(off, max)
  if not rev then
    rev = {}
    for ch, code in pairs(charmap.chars) do                -- prefer the plain (shortest) spelling: " " over "　"
      local o = code[1] and rev[code[1]]
      if #code == 1 and (not o or #ch < #o or (#ch == #o and ch < o)) then rev[code[1]] = ch end
    end
    rev[0xFA], rev[0xFB], rev[0xFE] = "\\v", "\\f", "\\n"
  end
  local t, n = {}, 0
  while n < (max or 1000) do
    local b = ember.u8(off + n)
    if b == 0xFF then break end
    if b == 0xFC or b == 0xFD then
      local a = ember.u8(off + n + 1)
      local name
      for k, v in pairs(charmap.codes) do                  -- deterministic: field names before battle ones, then shortest
        if v[1] == b and v[2] == a and #v == 2 then
          local function rank(n) return (n:match("^B_") and 1000 or 0) + #n end
          if not name or rank(k) < rank(name) or (rank(k) == rank(name) and k < name) then name = k end
        end
      end
      t[#t + 1] = "{" .. (name or ("%02X %02X"):format(b, a)) .. "}"
      n = n + 2
    else
      t[#t + 1] = rev[b] or ("{%02X}"):format(b)
      n = n + 1
    end
  end
  return table.concat(t)
end
return M
