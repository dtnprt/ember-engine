#!/bin/sh
# Build the US(Rev0) -> target symbol map. Needs data/firered_us_rev0.sym
# (see tools/extract_syms.py) and the US ROM (REF_ROM, default ../private/roms); REF_SYM/REF_ROM select
# another reference, e.g. data/leafgreen_us_rev0.sym + the LeafGreen (USA) ROM for Blattgruen.
# usage: build_map.sh <target.gba> <out.map>
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$HERE/..
REF="${REF_ROM:-$ROOT/../private/roms/Pokemon - FireRed Version (USA).gba}"
SYM="${REF_SYM:-$ROOT/data/firered_us_rev0.sym}"
TMP=$(mktemp -d)
python3 -I "$HERE/match_funcs.py" "$REF" "$1" "$SYM" "$TMP/m.txt"
python3 -I "$HERE/match_data.py"  "$REF" "$1" "$SYM" "$TMP/m.txt" "$TMP/d.txt"
python3 -I "$HERE/merge_map.py" "$TMP/m.txt" "$TMP/d.txt" "$TMP/merged.map"
python3 -I "$HERE/interp_map.py" "$SYM" "$TMP/merged.map" "$TMP/interp.map"
python3 -I "$HERE/find_ptr_tables.py" "$REF" "$1" "$SYM" "$TMP/interp.map" "$TMP/ptr.map"
python3 -I "$HERE/content_map.py" "$REF" "$1" "$SYM" "$TMP/ptr.map" "$TMP/content.map"
python3 -I "$HERE/pool_map.py" "$REF" "$1" "$SYM" "$TMP/content.map" "$2"
rm -rf "$TMP"
