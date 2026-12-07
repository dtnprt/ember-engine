#include "scene.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

void scene_init(Scene *s, const Rom *r, uint32_t sine_off)
{
    int i;
    ppu_reset(&s->ppu);
    memset(s->spr, 0, sizeof s->spr);
    for (i = 0; i < 320; i++) {
        if (sine_off && sine_off + 640 <= r->size)
            s->sine[i] = (int16_t)(r->data[sine_off + i * 2] | r->data[sine_off + i * 2 + 1] << 8);
        else
            s->sine[i] = (int16_t)lround(sin(i * 3.14159265358979 / 128.0) * 256.0);
    }
}

void scene_free(Scene *s) { ppu_free(&s->ppu); }

int scene_sin(const Scene *s, int i) { return s->sine[((i % 320) + 320) % 320]; }

SceneSpr *scene_spr(Scene *s, const uint8_t *sheet, int w, int h, int x, int y, int sub, int pal, int prio)
{
    int i;
    for (i = 0; i < SCENE_SPRITES; i++) {
        SceneSpr *sp = &s->spr[i];
        if (sp->used) continue;
        memset(sp, 0, sizeof *sp);
        sp->used = 1; sp->sheet = sheet; sp->w = w; sp->h = h; sp->x = x; sp->y = y;
        sp->sub = sub; sp->pal = pal; sp->prio = prio; sp->scale_x = sp->scale_y = 256;
        return sp;
    }
    return NULL;
}

void scene_kill(SceneSpr *sp) { if (sp) sp->used = 0; }
void scene_kill_all(Scene *s) { int i; for (i = 0; i < SCENE_SPRITES; i++) s->spr[i].used = 0; }

void scene_anim(SceneSpr *sp, int anim)
{
    sp->anim = anim; sp->anim_i = 0; sp->anim_ended = 0;
    if (sp->anims && sp->anims[anim]) {
        sp->frame_tile = sp->anims[anim][0].tile;
        sp->anim_t = sp->anims[anim][0].dur;
        if (sp->anims[anim][1].tile == ANIM_END && sp->anim_t <= 1) sp->anim_ended = 1;
    }
}

void scene_zoom(SceneSpr *sp, int d, int n) { sp->zoom_d = d; sp->zoom_n = n; }

static void anim_step(SceneSpr *sp)
{
    const SceneFrame *a;
    if (!sp->anims || !(a = sp->anims[sp->anim]) || sp->anim_ended) return;
    if (sp->anim_t > 1) { sp->anim_t--; return; }
    sp->anim_i++;
    if (a[sp->anim_i].tile == ANIM_JUMP) sp->anim_i = a[sp->anim_i].dur;
    if (a[sp->anim_i].tile == ANIM_END) { sp->anim_i--; sp->anim_ended = 1; return; }
    sp->frame_tile = a[sp->anim_i].tile;
    sp->anim_t = a[sp->anim_i].dur;
}

void scene_update(Scene *s)
{
    int i;
    for (i = 0; i < SCENE_SPRITES; i++) {
        SceneSpr *sp = &s->spr[i];
        if (!sp->used) continue;
        if (sp->fn) sp->fn(s, sp);
        if (!sp->used) continue;
        anim_step(sp);
        if (sp->zoom_n > 0) { sp->scale_x += sp->zoom_d; sp->scale_y += sp->zoom_d; sp->zoom_n--; }
    }
}

void scene_build(Scene *s)
{
    int order[SCENE_SPRITES], n = 0, i, j;
    for (i = 0; i < PPU_OBJS; i++) s->ppu.obj[i].on = 0;
    for (i = 0; i < SCENE_SPRITES; i++) if (s->spr[i].used && !s->spr[i].invisible) order[n++] = i;
    for (i = 1; i < n; i++) {                      /* lower sub-priority in front = lower OAM index */
        int k = order[i];
        for (j = i; j > 0 && s->spr[order[j - 1]].sub > s->spr[k].sub; j--) order[j] = order[j - 1];
        order[j] = k;
    }
    for (i = 0; i < n && i < PPU_OBJS; i++) {
        SceneSpr *sp = &s->spr[order[i]];
        PpuObj *o = &s->ppu.obj[i];
        int bw, bh, cx = sp->x + sp->x2, cy = sp->y + sp->y2;
        memset(o, 0, sizeof *o);
        o->on = 1; o->prio = sp->prio; o->pal = sp->pal; o->sheet = sp->sheet; o->tile = sp->tile + sp->frame_tile;
        o->w = sp->w; o->h = sp->h; o->blend = sp->blend; o->win = sp->win;
        if (sp->affine) {
            ppu_obj_scale(o, sp->scale_x, sp->scale_y);
            o->dbl = sp->dbl;
            if (sp->anchored) {                    /* keep the anchor pixel where it was at 1:1 */
                cx += (sp->ax - sp->w / 2) * (256 - sp->scale_x) / 256;
                cy += (sp->ay - sp->h / 2) * (256 - sp->scale_y) / 256;
            }
        }
        bw = sp->w << (sp->affine && sp->dbl); bh = sp->h << (sp->affine && sp->dbl);
        o->x = cx - bw / 2; o->y = cy - bh / 2;
    }
}
