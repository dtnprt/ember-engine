#!/bin/sh
# Builds the Ember starter NSP: an installable HOME menu icon that launches sdmc:/switch/ember/ember.nro.
#   make nsp                      (KEYS=~/.switch/prod.keys TITLEID=... NRO=sdmc:/switch/ember/ember.nro)
# The NSP holds a patched nx-hbloader (switchbrew, ISC license) and no game code, so a new ember.nro on
# the SD card works with it right away. hacBrewPack signs it with your own console keys (prod.keys,
# dumped with Lockpick_RCM); keys are never part of this repository.
# Output: build-switch/nsp/EmberEngine_<titleid>.nsp
set -eu

TOP=$(cd "$(dirname "$0")/.." && pwd)
OUT=$TOP/build-switch/nsp
KEYS=${KEYS:-$HOME/.switch/prod.keys}
TITLEID=${TITLEID:-01e3be4000000000}
NRO=${NRO:-sdmc:/switch/ember/ember.nro}
NAME=${NAME:-Ember Engine}
AUTHOR=${AUTHOR:-ember-engine}
VERSION=${VERSION:-0.1.0}
CONTAINER=${CONTAINER:-podman}
DEVKIT_IMAGE=${DEVKIT_IMAGE:-docker.io/devkitpro/devkita64:latest}
HBL_REPO=https://github.com/switchbrew/nx-hbloader
HBL_REV=82b95122c5ae8dc059bf23893ba7623c72c86773
HBP_REPO=https://github.com/rlaphoenix/hacBrewPack   # mirror of the deleted The-4n/hacBrewPack
HBP_REV=745b16ecfc9ce055743067d200572204cb2aac6c

TITLEID=$(printf '%s' "$TITLEID" | tr 'A-F' 'a-f' | sed 's/^0x//')
case $TITLEID in
    01[0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]000) ;;
    *) echo "TITLEID must be 16 hex digits, 0100...-01ff..., ending in 000 (got $TITLEID)" >&2; exit 1 ;;
esac

fetch() { # dir repo rev
    if [ ! -d "$1/.git" ]; then
        git init -q "$1"
        git -C "$1" remote add origin "$2"
    fi
    if [ "$(git -C "$1" rev-parse -q --verify HEAD 2>/dev/null)" != "$3" ]; then
        git -C "$1" fetch -q --depth 1 origin "$3"
        git -C "$1" checkout -q -f FETCH_HEAD
    fi
}

mkdir -p "$OUT/src"
fetch "$OUT/src/nx-hbloader" "$HBL_REPO" "$HBL_REV"
fetch "$OUT/src/hacBrewPack" "$HBP_REPO" "$HBP_REV"

# 1. Forwarder: hbloader that loads $NRO first and quits when the game exits (instead of loading hbmenu).
HBL=$OUT/hbl
rm -rf "$HBL"; mkdir -p "$HBL"
cp -r "$OUT/src/nx-hbloader/source" "$OUT/src/nx-hbloader/Makefile" "$HBL/"
sed "s/@TITLEID@/0x$TITLEID/" "$TOP/switch/forwarder/forwarder.json" > "$HBL/hbl.json"
python3 - "$HBL/source/main.c" "$NRO" <<'EOF'
import sys
path, nro = sys.argv[1], sys.argv[2]
src = open(path).read()
def sub(old, new):
    global src
    if src.count(old) != 1:
        sys.exit("forwarder patch: hbloader source changed near: " + old.splitlines()[0])
    src = src.replace(old, new)
sub('#define DEFAULT_NRO "sdmc:/hbmenu.nro"', '#define DEFAULT_NRO "%s"' % nro)
sub('static bool g_isApplication = 0;', 'static bool g_isApplication = 0;\nstatic bool g_ranOnce = 0;')
sub("    if (g_nextNroPath[0] == '\\0')\n    {",
    "    // ember forwarder: the game exited without asking for another NRO -> back to HOME\n"
    "    if (g_ranOnce && g_nextNroPath[0] == '\\0')\n"
    "        svcExitProcess();\n"
    "    g_ranOnce = 1;\n\n"
    "    if (g_nextNroPath[0] == '\\0')\n    {")
open(path, 'w').write(src)
EOF

# 2. Build hbloader (exefs: main + main.npdm) and the control NACP in the devkitPro container.
mkdir -p "$OUT/exefs" "$OUT/control"
$CONTAINER run --rm -v "$OUT:/nsp:Z" -w /nsp/hbl "$DEVKIT_IMAGE" sh -c "
    make RELEASE=1 -j2 >/dev/null &&
    cp hbl.nso /nsp/exefs/main && cp hbl.npdm /nsp/exefs/main.npdm &&
    nacptool --create '$NAME' '$AUTHOR' '$VERSION' /nsp/control/control.nacp"
for lang in AmericanEnglish BritishEnglish Japanese French German LatinAmericanSpanish Spanish Italian Dutch \
            CanadianFrench Portuguese Russian Korean TraditionalChinese SimplifiedChinese; do
    cp "$TOP/switch/icon.jpg" "$OUT/control/icon_$lang.dat"
done

# 3. hacBrewPack (host tool)
HBP=$OUT/src/hacBrewPack
if [ ! -x "$HBP/hacbrewpack" ]; then
    cp "$HBP/config.mk.template" "$HBP/config.mk"
    make -C "$HBP" -j2 >/dev/null 2>&1
fi

# 4. Pack (needs your console's keys)
if [ ! -f "$KEYS" ]; then
    echo "Forwarder built ($OUT/exefs, $OUT/control), but no keys at $KEYS." >&2
    echo "Dump prod.keys from your own Switch (Lockpick_RCM), then: make nsp KEYS=/path/to/prod.keys" >&2
    exit 2
fi
rm -rf "$OUT/work" "$OUT/nca"; mkdir -p "$OUT/work"
(cd "$OUT/work" && "$HBP/hacbrewpack" -k "$KEYS" --titleid "$TITLEID" --titlename "$NAME" \
    --titlepublisher "$AUTHOR" --exefsdir ../exefs --controldir ../control --noromfs --nologo \
    --ncadir ../nca --nspdir . >/dev/null)
mv "$OUT/work/$TITLEID.nsp" "$OUT/EmberEngine_$TITLEID.nsp"
rm -rf "$OUT/work" "$OUT/nca"
echo "$OUT/EmberEngine_$TITLEID.nsp"
