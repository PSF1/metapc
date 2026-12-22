#ifndef _SCREEN_SHAPE_H_
#define _SCREEN_SHAPE_H_

/* The largest 4:3 screen inside width x height. Rounded so that sdl_scale()'s 4:3 mode fills it
   exactly, without a black line at an edge. */
static inline void screen_fit_43(int *width, int *height) {
        int h = *height;
        if (h > *width * 3 / 4)
                h = *width * 3 / 4;
        *width = h * 4 / 6 * 2;
        *height = h;
        if (*width < 1)
                *width = 1;
        if (*height < 1)
                *height = 1;
}

/* The smallest 4:3 screen that holds width x height. */
static inline void screen_grow_43(int *width, int *height) {
        int h = (*width * 3 + 3) / 4;
        if (h < *height)
                h = *height;
        *width = (h * 4 + 5) / 6 * 2;
        *height = h;
}

#endif /* _SCREEN_SHAPE_H_ */
