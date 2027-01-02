/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_MENU_BACKDROP_H
#define DISKOS_MENU_BACKDROP_H

#define MENU_DIM_KEY "menu_dim"
#define MENU_DIM_DEFAULT 60

static inline int menu_dim_clamp(int percent){
    return percent<0?0:percent>100?100:percent;
}

/* Halo Home covers the blurred image with LV_OPA_50 (127/255) of
 * IMAGE_TINT; its dark/light tint equals the corresponding CANVAS.
 * Compositing directly over that canvas needs only the remaining
 * 128/255 image opacity. Apply the extra dimming relative to Home.
 * 60% retains the old menu opacity of 51/255. */
static inline unsigned char menu_dim_opacity(int percent){
    return (unsigned char)((128*(100-menu_dim_clamp(percent))+50)/100);
}
#endif
