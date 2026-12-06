-- Test mod: the Pallet Town sign runs Lua.
local C = require("const")
local S = require("script")
local M = require("map")

local sign = M.at(M.signs(M.header(C.MAP_PALLET_TOWN)), 9, 11)
M.set_script(sign, S.new(function()
  S.msgbox("Hallo {PLAYER}!\nDieses Schild läuft in Lua.")
  if S.yesno("Möchtest du einen Trank?") then
    S.giveitem(C.ITEM_POTION, 2)
  else
    S.msgbox("Dann eben nicht.")
  end
end))
ember.log("Pallet sign replaced at", string.format("%06x", sign.at))
