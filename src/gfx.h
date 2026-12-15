/* gfx: optional picture improvements, all in plain C. The defaults reproduce the original picture.
 *
 *   view       gba (240x160) | 4:3 (320x240) | 16:9 (424x240) | 480x270 | 640x360 (1280x720 at exactly 2x) |
 *              auto (240 high, as wide as the window): more of the world; menus keep the 240x160 layout
 *   scaling    fill (as before: nearest, keep aspect) | integer (whole multiples only) | smooth (sharp bilinear)
 *   filter     none | scale2x | scale3x | scale4x (EPX pixel-art upscalers) | scanlines | lcd (pixel grid)
 *   color      GBA LCD colour correction
 *   hdtext     smoothed text edges when the picture is upscaled (the font itself stays the GBA font)
 *   daynight   tint outdoor maps by the system clock          softlight  soft Flash light in dark caves
 *   weather    the map's weather (fog, shade, and rain/snow/ash/sand if a map asks for them)
 *   smooth     eased screen fades
 *   texpack    replace tiles/sprites with PNGs from <dir>/textures/  dump  write the native ones to <dir>/textures_dump/
 *
 * The game draws one frame into fb (view_w x view_h); gfx_present turns it into the window picture. */
#ifndef GFX_H
#define GFX_H
#include <stdint.h>
#include "view.h"

enum { GV_GBA, GV_43, GV_169, GV_270, GV_360, GV_AUTO };
enum { GS_FILL, GS_INTEGER, GS_SMOOTH };
enum { GF_NONE, GF_SCALE2X, GF_SCALE3X, GF_SCALE4X, GF_SCANLINES, GF_LCD };
enum { GO_VIEW, GO_SCALING, GO_FILTER, GO_COLOR, GO_HDTEXT, GO_DAYNIGHT, GO_SOFTLIGHT, GO_WEATHER, GO_SMOOTH, GO_TEXPACK, GO_DUMP, GO_COUNT };

extern int gfx_opt[GO_COUNT];
extern int gfx_dirty;               /* options changed: the frontend saves them */
extern int gfx_hour;                /* -1: system clock; else a fixed hour (tests) */

void gfx_apply_view(void);          /* view option -> view_w/view_h */
void gfx_window(int w, int h);      /* window size, for view=auto */
int gfx_set(const char *key, const char *val);  /* key=value from the config or --opt; 0 on success */
int gfx_load(const char *path);
int gfx_save(const char *path);
void gfx_set_dir(const char *dir);  /* folder holding textures/ and textures_dump/ ("" = current) */
const char *gfx_opt_name(int i, int de);
const char *gfx_opt_value(int i, int de);
void gfx_opt_step(int i, int dir);

/* ---- per frame, filled in by game_render ---- */
typedef struct {
    int world;                      /* the snapshot below holds the field (no full-screen menu/battle) */
    int outdoor, weather, frame, camx, camy;
    int dark, dark_x, dark_y, dark_r;   /* soft light: darkness outside this circle (view pixels) */
    int fade;                       /* 0..16 black fade, done by the presenter when gfx_world_fx() */
    uint32_t clear;                 /* field background colour */
} GfxFx;
extern GfxFx gfx_fx;
extern uint8_t gfx_tmask[VIEW_MAX_W * VIEW_MAX_H];     /* text pixels of fb */
extern uint8_t gfx_lmask[240 * 160];                   /* text pixels of the 240x160 UI layer */

extern int gfx_fx_off;              /* set by co-op: no field effects in the presenter (several views) */
int gfx_world_fx(void);             /* present does field effects/fades itself (needs the snapshot) */
int gfx_recording(void);
void gfx_frame_begin(uint32_t *fb, uint32_t *layer);
void gfx_world_done(const uint32_t *fb);
void gfx_mark_text(const uint32_t *p);
void gfx_rec(const uint8_t *idx, int w, int h, const uint32_t *pal, int dx, int dy, int hf, int vf);

/* Scale fb (w x h) into out (ow x oh, row length ow), letterboxed. */
void gfx_present(const uint32_t *fb, int w, int h, uint32_t *out, int ow, int oh);
#endif
