#!/bin/sh
# Plays the whole story from a new game: every section loads the save of the one before.
# usage: [PACK=packdir] tests/story/run_all.sh ROM [MAPFILE]
ROM=${1:?rom}; MAP=${2:-data/firered_de_rev0.map}
cd "$(dirname "$0")/../.." || exit 1
mkdir -p build/story
prev=""
for f in tests/story/[0-9][0-9]_*.txt; do
    n=$(basename "$f" | cut -c1-2)
    load=""; [ -n "$prev" ] && load="--load build/story/$prev.esav"
    if ./build/storybot "$ROM" "$MAP" "$f" $load ${PACK:+--pack "$PACK"} > "build/story/log_$n.txt" 2>&1; then
        echo "ok   $(tail -1 "build/story/log_$n.txt")"
    else
        echo "FAIL $f"; grep -A3 "^FAIL" "build/story/log_$n.txt"; exit 1
    fi
    prev=$n
done
