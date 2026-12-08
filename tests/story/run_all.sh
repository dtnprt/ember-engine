#!/bin/sh
# Plays the whole story from a new game: every section loads the save of the one before.
# usage: [PACK=packdir] [DIR=tests/story_rs PFX=rs] tests/story/run_all.sh ROM [MAPFILE]
# Sections save to build/story/<PFX><NN>.esav (PFX empty for FireRed/LeafGreen).
ROM=${1:?rom}; MAP=${2:-data/firered_de_rev0.map}
DIR=${DIR:-tests/story}; PFX=${PFX:-}
cd "$(dirname "$0")/../.." || exit 1
mkdir -p build/story
prev=""
for f in "$DIR"/[0-9][0-9]_*.txt; do
    n=$(basename "$f" | cut -c1-2)
    load=""; [ -n "$prev" ] && load="--load build/story/$PFX$prev.esav"
    if STORY_PFX="$PFX" ./build/storybot "$ROM" "$MAP" "$f" $load ${PACK:+--pack "$PACK"} > "build/story/log_$PFX$n.txt" 2>&1; then
        echo "ok   $(tail -1 "build/story/log_$PFX$n.txt")"
    else
        echo "FAIL $f"; grep -A3 "^FAIL" "build/story/log_$PFX$n.txt"; exit 1
    fi
    prev=$n
done
