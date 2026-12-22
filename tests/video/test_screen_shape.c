/* The shape of a resizable 4:3 screen (includes/private/video/screen_shape.h): it fits the space
   there is, is as large as it can be, and sdl_scale() has no black bands to add in it. */

#include <stdio.h>
#include <stdlib.h>

#include "screen_shape.h"

static int failures;

static void check(int ok, const char *what, int w, int h, int sw, int sh) {
        if (!ok && failures++ < 20)
                printf("FAIL %s: %dx%d gives %dx%d\n", what, w, h, sw, sh);
}

int main(void) {
        int w, h;
        for (w = 8; w <= 2600; w += 3) {
                for (h = 8; h <= 1500; h++) {
                        int sw = w, sh = h;
                        screen_fit_43(&sw, &sh);
                        check(sw <= w && sh <= h, "fits", w, h, sw, sh);
                        check(w - sw <= 3 || h == sh, "is as large as it can be", w, h, sw, sh);
                        check(abs(sw * 3 - sh * 4) <= 6, "is 4:3", w, h, sw, sh);
                        /* sdl_scale(FULLSCR_SCALE_43): left and right edges of the picture */
                        check(sw / 2 - sh * 4 / 6 == 0 && sw / 2 + sh * 4 / 6 == sw, "has no bands", w, h, sw, sh);

                        int again_w = sw, again_h = sh;
                        screen_fit_43(&again_w, &again_h);
                        check(again_w <= sw && sw - again_w <= 2 && sh - again_h <= 1, "is stable", sw, sh, again_w, again_h);

                        int gw = w, gh = h;
                        screen_grow_43(&gw, &gh);
                        check(gw >= w && gh >= h && (gw - w <= 3 || gh == h), "grows to hold it", w, h, gw, gh);
                }
        }
        w = 640, h = 480;
        screen_fit_43(&w, &h);
        check(w == 640 && h == 480, "keeps 640x480", 640, 480, w, h);
        w = 1000, h = 480;
        screen_fit_43(&w, &h);
        check(w == 640 && h == 480, "narrows a wide space", 1000, 480, w, h);
        w = 720, h = 400;
        screen_grow_43(&w, &h);
        check(w == 720 && h == 540, "grows a text screen", 720, 400, w, h);
        printf(failures ? "%d failures\n" : "ok\n", failures);
        return failures != 0;
}
