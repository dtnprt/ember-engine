/* Sprites for cut scenes on top of the PPU: centre position plus offset, frame animations, affine zoom,
 * sub-priorities and per-sprite behaviour functions (the way the original's scenes are built). Own code. */
#ifndef EMBER_SCENE_H
#define EMBER_SCENE_H
#include "ppu.h"

#define SCENE_SPRITES 96
#define ANIM_END  (-1)
#define ANIM_JUMP (-2)                 /* {ANIM_JUMP, target index} */

typedef struct { int tile, dur; } SceneFrame;
typedef struct Scene Scene;
typedef struct SceneSpr SceneSpr;
typedef void (*SprFn)(Scene *s, SceneSpr *sp);

struct SceneSpr {
    int used, invisible;
    int x, y, x2, y2;                  /* centre and offset (as the original) */
    int w, h, prio, sub, pal, blend, win;          /* win: object window (shapes a window, not drawn) */
    const uint8_t *sheet;
    int tile;                          /* base tile of the sheet; animation frames add to it */
    const SceneFrame *const *anims; int anim, anim_i, anim_t, anim_ended, frame_tile;
    int affine, dbl, scale_x, scale_y; /* 8.8, 256 = 1:1, larger = bigger */
    int zoom_d, zoom_n;                /* running zoom: add zoom_d to the scale for zoom_n frames */
    int ax, ay, anchored;              /* matrix anchor (image pixels) kept in place while zooming */
    SprFn fn;
    int d[8];
};

struct Scene {
    Ppu ppu;
    SceneSpr spr[SCENE_SPRITES];
    int16_t sine[320];
    void *user;
};

void scene_init(Scene *s, const Rom *r, uint32_t sine_off);
void scene_free(Scene *s);
SceneSpr *scene_spr(Scene *s, const uint8_t *sheet, int w, int h, int x, int y, int sub, int pal, int prio);
void scene_kill(SceneSpr *sp);
void scene_kill_all(Scene *s);
void scene_anim(SceneSpr *sp, int anim);
void scene_zoom(SceneSpr *sp, int d, int n);
void scene_update(Scene *s);           /* behaviour functions and animations */
void scene_build(Scene *s);            /* sprites -> PPU objects (call before rendering) */
int  scene_sin(const Scene *s, int i); /* the game's sine table: 256 = 1.0, index 0..319 */
#endif
