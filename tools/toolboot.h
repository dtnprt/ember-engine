/* The world of a developer tool: the tools take a game pack, or a ROM whose pack is built once into
 * build/packs/<rom name>.ember (again when an older ember-pack made it). Header-only; needs src/packbuild.c. */
#ifndef TOOLBOOT_H
#define TOOLBOOT_H
#include "../src/game.h"
#include "../src/pack.h"
#include "../src/packbuild.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define TB_MKDIR(p) _mkdir(p)
#else
#define TB_MKDIR(p) mkdir(p, 0755)
#endif

static int tb_is_pack(const char *p)
{
    size_t l = strlen(p);
    struct stat st;
    return (l > 6 && !strcmp(p + l - 6, ".ember")) || (!stat(p, &st) && S_ISDIR(st.st_mode));
}

/* src: a pack, or a ROM (its pack is made with the symbol maps in map_dir); 0 on success */
static int tool_world(World *w, Rom *stub, const char *src, const char *map_dir, const char **err)
{
    static char path[1200], msg[500];
    if (tb_is_pack(src)) snprintf(path, sizeof path, "%s", src);
    else {
        const char *b = strrchr(src, '/'), *dot;
        Pack *p;
        int old = 1;
        b = b ? b + 1 : src;
        dot = strrchr(b, '.');
        TB_MKDIR("build"); TB_MKDIR("build/packs");
        snprintf(path, sizeof path, "build/packs/%.*s.ember", (int)(dot ? dot - b : (long)strlen(b)), b);
        if ((p = pack_open(path, err))) { old = pack_manifest_int(p, NULL, "packer", 0) < EMBER_PACKER; pack_close(p); }
        if (old) {
            fprintf(stderr, "building %s from %s\n", path, src);
            if (ember_pack_build(src, path, map_dir, msg, sizeof msg)) { *err = msg; return -1; }
        }
    }
    if (game_open_pack(w, stub, path, err)) return -1;
    return game_boot_pack(w, err);
}
#endif
