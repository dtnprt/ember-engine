#!/usr/bin/env python3
"""Translate a ROM hack's game pack with the official texts of another language.

A binary hack of FireRed (USA) mostly keeps the original texts and changes the game data. Its pack
(ember-pack from the hack's ROM) then lists the same strings in the same order as the pack of the base
ROM. Every string the hack left as it was is replaced by the string at the same place in the pack of the
same game in the target language (e.g. Feuerrote (G)); strings the hack changed stay, or come from an
overrides file:

    tools/pack_translate.py HACK.ember BASE_EN.ember BASE_DE.ember OUT.ember [OVERRIDES.tsv] [--lang de]
                            [--name "Ultra Violet (DE)"] [--report FILE]

OVERRIDES.tsv: one translation per line, "<english text>\\t<translated text>", both written as they
appear inside the pack's Lua strings (escapes like \\n kept). Lines starting with # are comments.
--report writes the hack's changed strings that have no translation yet, in the same format.

All packs and the overrides hold the ROMs' content: they are made and kept locally, never distributed.
"""
import re
import sys
import zipfile

STR = re.compile(r'"((?:[^"\\]|\\.)*)"')
TEXT_DIRS = ("scripts/", "data/", "text/")
CURRENT = [""]                      # the file being translated (for the report)
GLOBAL = {}                         # base text -> translation, over all files (when the positions moved)
SAME_DIRS = ("gfx/", "text/")       # files taken whole when the hack did not touch them (no script labels in them)


def strings_of(src):
    """The string literals of a pack file in order (label lines are names, not text)."""
    out = []
    for line in src.split("\n"):
        if line.startswith("label "):
            continue
        out.extend(STR.findall(line))
    return out


def translate(src, en, de, overrides, missing):
    k = 0
    lines = src.split("\n")
    for i, line in enumerate(lines):
        if line.startswith("label "):
            continue

        def sub(m):
            nonlocal k
            t = m.group(1)
            j = k
            k += 1
            if j < len(en) and j < len(de) and en[j] == t:
                return '"%s"' % de[j]
            if t in overrides:
                return '"%s"' % overrides[t]
            if t in GLOBAL:                                            # moved by an insertion before it
                return '"%s"' % GLOBAL[t]
            if re.search(r"[A-Za-z]{2,}[ !?.,\\]", t) and not re.fullmatch(r"[A-Z0-9_]+|[\w/]+\.lua", t):
                missing.setdefault(t, CURRENT[0])
            return m.group(0)

        lines[i] = STR.sub(sub, line)
    return "\n".join(lines)


ENTRY = re.compile(r"^  ([A-Za-z_]\w*) = ", re.M)


def entries(src):
    """gfx/assets.lua: (head, [(name, text)], tail); every asset starts a line "  name = {"."""
    marks = [m.start() for m in ENTRY.finditer(src)]
    if not marks:
        return src, [], ""
    body = src[marks[0]:]
    end = body.rfind("\n}")
    tail = body[end:] if end >= 0 else ""
    body = body[:end] if end >= 0 else body
    starts = [m.start() for m in ENTRY.finditer(body)] + [len(body)]
    ents = [(ENTRY.match(body, a).group(1), body[a:b]) for a, b in zip(starts, starts[1:])]
    return src[:marks[0]], ents, tail


def merge_assets(src, en_src, de_src, overrides, missing):
    """An asset the hack left as it was comes from the target-language pack (its pictures, tile maps and
    palettes may differ there: German menus, the title screen); a changed one keeps the hack's data, its
    texts translated string by string."""
    head, ents, tail = entries(src)
    _, en_ents, _ = entries(en_src)
    _, de_ents, _ = entries(de_src)
    en_by, de_by = dict(en_ents), dict(de_ents)
    out = []
    for i, (name, text) in enumerate(ents):
        if name in en_by and name in de_by:
            e, d = en_by[name], de_by[name]
        elif i < len(en_ents) and i < len(de_ents) and en_ents[i][0] == de_ents[i][0]:
            e, d = en_ents[i][1], de_ents[i][1]                    # the hack's map names it differently
            e2 = e.replace(en_ents[i][0], name, 1)
            if e2 == text:
                out.append(d.replace(de_ents[i][0], name, 1))
                continue
        else:
            out.append(text)
            continue
        out.append(d if e == text else translate(text, strings_of(e), strings_of(d), overrides, missing))
    return head + "".join(out) + tail


def main(argv):
    args, opts, i = [], {"--lang": "de", "--name": None, "--report": None}, 1
    while i < len(argv):
        if argv[i] in opts and i + 1 < len(argv):
            opts[argv[i]] = argv[i + 1]
            i += 2
        else:
            args.append(argv[i])
            i += 1
    if len(args) < 4:
        sys.stderr.write(__doc__)
        return 2
    hack, en, de = (zipfile.ZipFile(p) for p in args[:3])
    overrides = {}
    if len(args) > 4:
        for line in open(args[4], encoding="utf-8"):
            line = line.rstrip("\n")
            if line and not line.startswith("#") and "\t" in line:
                a, b = line.split("\t", 1)
                if b:
                    overrides[a] = b
    en_names, de_names = set(en.namelist()), set(de.namelist())
    votes = {}
    for name in sorted(en_names & de_names):
        if name.startswith(TEXT_DIRS) and name.endswith(".lua") or name == "gfx/assets.lua":
            a, b = strings_of(en.read(name).decode("utf-8")), strings_of(de.read(name).decode("utf-8"))
            if len(a) == len(b):
                for x, y in zip(a, b):
                    if x != y:
                        votes.setdefault(x, {}).setdefault(y, 0)
                        votes[x][y] += 1
    GLOBAL.update((x, max(v, key=v.get)) for x, v in votes.items())
    missing, kept, done, same = {}, 0, 0, 0
    with zipfile.ZipFile(args[3], "w", zipfile.ZIP_DEFLATED) as out:
        for info in hack.infolist():
            name, data = info.filename, hack.read(info.filename)
            CURRENT[0] = name
            if name == "gfx/assets.lua" and name in en_names and name in de_names:
                data = merge_assets(data.decode("utf-8"), en.read(name).decode("utf-8"),
                                    de.read(name).decode("utf-8"), overrides, missing).encode("utf-8")
                done += 1
            elif name.startswith(SAME_DIRS) and name in en_names and name in de_names and en.read(name) == data:
                data = de.read(name)                                   # unchanged by the hack: the translated file
                same += 1
            elif name.startswith(TEXT_DIRS) and name.endswith(".lua") and name in en_names and name in de_names:
                src = data.decode("utf-8")
                data = translate(src, strings_of(en.read(name).decode("utf-8")),
                                 strings_of(de.read(name).decode("utf-8")), overrides, missing).encode("utf-8")
                done += 1
            elif name.startswith(TEXT_DIRS) and name.endswith(".lua"):     # a file of the hack's own (a new map)
                data = translate(data.decode("utf-8"), [], [], overrides, missing).encode("utf-8")
                kept += 1
            if name == "manifest.lua":
                src = data.decode("utf-8")
                src = re.sub(r'lang = "\w+"', 'lang = "%s"' % opts["--lang"], src, count=1)
                m = re.search(r"^  engine = \{[^}]*\}", de.read("manifest.lua").decode("utf-8"), re.M)
                if m:                                                  # play it as the target-language game
                    src = re.sub(r"^  engine = \{[^}]*\}", lambda _: m.group(0), src, count=1, flags=re.M)
                if opts["--name"]:
                    src = re.sub(r'name = "[^"]*"', 'name = "%s"' % opts["--name"], src, count=1)
                data = src.encode("utf-8")
            out.writestr(info, data)
    print("%d files translated, %d taken whole, %d without a counterpart, %d changed strings untranslated"
          % (done, same, kept, len(missing)))
    if opts["--report"]:
        with open(opts["--report"], "w", encoding="utf-8") as f:
            f.write("# the hack's own strings without a translation: <english>\\t<translation>\n")
            last = None
            for t, where in sorted(missing.items(), key=lambda kv: kv[1]):
                if where != last:
                    f.write("# %s\n" % where)
                    last = where
                f.write("%s\t\n" % t)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
