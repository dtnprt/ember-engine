/* touch: on-screen buttons (d-pad, A, B, START, SELECT) for touch screens. Drawn in software over the final
 * picture, so it works with every renderer. Shown on Android while no gamepad is connected, elsewhere after the
 * first touch. */
#ifndef TOUCH_H
#define TOUCH_H
#include <stdint.h>

void     touch_finger(long id, int down, float x, float y);   /* x, y normalised 0..1 (SDL finger events) */
void     touch_reset(void);
unsigned touch_buttons(int w, int h);                         /* BTN_* held by the fingers, window size w x h */
void     touch_draw(uint32_t *buf, int w, int h, unsigned held); /* ABGR8888 (0xAABBGGRR) */
void     touch_show(int on);
int      touch_shown(void);
#endif
