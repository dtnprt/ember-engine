#!/bin/sh
# Build the US(Rev0) -> target symbol map. Needs data/firered_us_rev0.sym
# (see tools/extract_syms.py) and the US ROM (REF_ROM, default ../private/roms).
# usage: build_map.sh <target.gba> <out.map>
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$HERE/..
REF="${REF_ROM:-$ROOT/../private/roms/Pokemon - FireRed Version (USA).gba}"
TMP=$(mktemp -d)
python3 -I "$HERE/match_funcs.py" "$REF" "$1" "$ROOT/data/firered_us_rev0.sym" "$TMP/m.txt"
python3 -I "$HERE/match_data.py"  "$REF" "$1" "$ROOT/data/firered_us_rev0.sym" "$TMP/m.txt" "$TMP/d.txt"
python3 -I "$HERE/merge_map.py" "$TMP/m.txt" "$TMP/d.txt" "$TMP/merged.map"
python3 -I "$HERE/interp_map.py" "$ROOT/data/firered_us_rev0.sym" "$TMP/merged.map" "$TMP/interp.map"
python3 -I "$HERE/find_ptr_tables.py" "$REF" "$1" "$ROOT/data/firered_us_rev0.sym" "$TMP/interp.map" "$TMP/ptr.map"
python3 -I "$HERE/content_map.py" "$REF" "$1" "$ROOT/data/firered_us_rev0.sym" "$TMP/ptr.map" "$2"
rm -rf "$TMP"
