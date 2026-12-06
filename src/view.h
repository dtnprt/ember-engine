/* Size of the picture the engine draws. The world is drawn into view_w x view_h (240x160 is the GBA screen,
   larger values show more of the map); menus, text boxes and battles keep the 240x160 GBA layout and are drawn
   into a 240x160 window of that buffer. fb_stride is the row length of the buffer being drawn into. */
#ifndef VIEW_H
#define VIEW_H

#define VIEW_MAX_W 640
#define VIEW_MAX_H 360

extern int view_w, view_h, fb_stride;

#endif
