/* A CD drive's analog audio output as an audio source (see cd_source.h). */

#include <string.h>

#include "cd_source.h"

#define MASK (CD_SOURCE_LEN - 1)

/* The CD thread writes wr, the emulation reads and moves rd: each side
   publishes its index after its samples. */
static int load(int *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void store(int *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }

int cd_source_buffered(cd_source_t *cd) { return (load(&cd->wr) - load(&cd->rd)) & MASK; }

void cd_source_push(cd_source_t *cd, const int16_t *buf, int frames) {
        int wr = cd->wr;
        int room = CD_SOURCE_LEN - 1 - cd_source_buffered(cd);
        int i;
        if (frames > room)
                frames = room; /* the source is not reading: what does not fit is dropped */
        for (i = 0; i < frames; i++) {
                cd->ring[wr * 2] = buf[i * 2];
                cd->ring[wr * 2 + 1] = buf[i * 2 + 1];
                wr = (wr + 1) & MASK;
        }
        store(&cd->wr, wr);
}

void cd_source_flush(cd_source_t *cd) {
        store(&cd->rd, load(&cd->wr));
        cd->frac = 0;
}

static int16_t clip(int32_t v) { return v > 32767 ? 32767 : (v < -32768 ? -32768 : (int16_t)v); }

static void cd_source_render(int16_t *buf, int from, int to, void *priv) {
        cd_source_t *cd = (cd_source_t *)priv;
        int late = 0;
        int i;

        for (i = from; i < to; i++) {
                int32_t in[2], out[2] = {0, 0};
                int rd = cd->rd, next, c;

                /* Two samples to go between. */
                if (cd_source_buffered(cd) < 2 && cd->refill)
                        cd->refill(cd);
                if (cd_source_buffered(cd) < 2) {
                        buf[i * 2] = buf[i * 2 + 1] = 0;
                        late = 1;
                        continue;
                }
                next = (rd + 1) & MASK;
                for (c = 0; c < 2; c++) {
                        int32_t a = cd->ring[rd * 2 + c], b = cd->ring[next * 2 + c];
                        in[c] = a + (int32_t)(((int64_t)(b - a) * cd->frac) / 48000);
                        /* The drive's volume, then where each channel goes. */
                        in[c] = (in[c] * cd->vol[c]) / 255;
                        if (cd->chan[c] & 1)
                                out[0] += in[c];
                        if (cd->chan[c] & 2)
                                out[1] += in[c];
                }
                buf[i * 2] = clip(out[0]);
                buf[i * 2 + 1] = clip(out[1]);

                /* 44100 drive samples for 48000 out. */
                cd->frac += 44100;
                if (cd->frac >= 48000) {
                        cd->frac -= 48000;
                        store(&cd->rd, next);
                }
        }
        if (late)
                cd->underruns++;
}

void cd_source_init(cd_source_t *cd, const char *id, const char *name) {
        memset(cd, 0, sizeof(*cd));
        cd->src.id = id;
        cd->src.name = name;
        cd->src.render = cd_source_render;
        cd->src.priv = cd;
        cd->vol[0] = cd->vol[1] = 255;
        cd->chan[0] = 1;
        cd->chan[1] = 2;
}
