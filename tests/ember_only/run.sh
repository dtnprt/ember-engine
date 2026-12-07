#!/bin/sh
# Ember-Only scripts in a game pack: unpacks PACK (a .ember file or folder), adds pallet_sign.lua as
# scripts/lua/, and plays sign.txt from a new game.
# usage: tests/ember_only/run.sh ROM PACK [MAPFILE]
ROM=${1:?rom}; PACK=${2:?pack}; MAP=${3:-data/firered_de_rev0.map}
cd "$(dirname "$0")/../.." || exit 1
D=build/ember_only_pack
rm -rf "$D"; mkdir -p "$D"
if [ -d "$PACK" ]; then cp -r "$PACK"/. "$D"; else (cd "$D" && unzip -q "$OLDPWD/$PACK") || exit 1; fi
LABEL=$(sed -n 's/.*x = 9, y = 11, .*script = "\([A-Za-z0-9_]*\)".*/\1/p' "$D/maps/MAP_PALLET_TOWN.lua")
[ -n "$LABEL" ] || { echo "FAIL no Pallet Town sign"; exit 1; }
mkdir -p "$D/scripts/lua"
{ echo "local LABEL = \"$LABEL\""; cat tests/ember_only/pallet_sign.lua; } > "$D/scripts/lua/pallet_sign.lua"
sed -i 's/^}$/  "lua\/pallet_sign.lua",\n}/' "$D/scripts/index.lua"
./build/storybot "$ROM" "$MAP" tests/ember_only/sign.txt --pack "$D"
