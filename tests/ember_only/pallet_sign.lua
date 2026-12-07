-- Ember-Only test script: the Pallet Town sign runs free Lua (tests/ember_only/run.sh puts this file into an
-- unpacked game pack as scripts/lua/pallet_sign.lua)
local S = require("script")
script(LABEL, function()
  ember.log("sign runs Lua")
  S.cmd("lockall")
  S.msgbox("Hallo {PLAYER}!\nDieses Schild läuft in Lua.")
  if S.yesno("Möchtest du zwei Tränke?") then
    S.giveitem(13, 2)                                    -- ITEM_POTION
  else
    S.msgbox("Dann eben nicht.")
  end
  S.cmd("releaseall")
end)
