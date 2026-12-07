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

return M
