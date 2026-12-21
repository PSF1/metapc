/* Synthesised drive noise (src/sound/sound_drives.c): a hard disk's seeks are
   heard the way the guest asks for them. The guest may send several commands
   to the same cylinder, or move the heads away and back between two sound
   buffers; each time the heads really move, the seek must sound. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "device.h"
#include "fdd.h"
#include "disc.h"
#include "hdd.h"
#include "sound.h"
#include "sound_drives.h"

static int failures;

#define CHECK(cond, ...)                                                                                                         \
        do {                                                                                                                     \
                if (!(cond)) {                                                                                                   \
                        failures++;                                                                                              \
                        fprintf(stdout, "FAIL %s:%d: ", __FILE__, __LINE__);                                                     \
                        fprintf(stdout, __VA_ARGS__);                                                                            \
                        fprintf(stdout, "\n");                                                                                   \
                }                                                                                                                \
        } while (0)

/* The rest of the emulator, as sound_drives.c sees it: no floppy drives, an
   IDE disk, every setting at its default. */
int sound_pos_global;
int drive_empty[2] = {1, 1};
char hdd_controller_name[16] = "ide";

void pclog(const char *format, ...) { (void)format; }
int fdd_get_type(int drive) {
        (void)drive;
        return 0;
}
int fdd_is_525(int drive) {
        (void)drive;
        return 0;
}
int hdd_controller_current_is_scsi() { return 0; }
int device_get_config_int(char *name) {
        if (strstr(name, "volume"))
                return 100;
        return 0;
}

static void (*render)(int32_t *buffer, int len, void *p);
static void *render_p;
void sound_add_handler(void (*get_buffer)(int32_t *buffer, int len, void *p), void *p) {
        render = get_buffer;
        render_p = p;
}

#define RATE 48000
#define CHUNK (RATE / 20) /* 50 ms, a sound buffer */

/* Renders ms of sound and returns its loudest click: the largest step between
   two samples, which the spindle's hum and hiss stay well below. */
static int run(int ms) {
        static int32_t buf[CHUNK * 2];
        int left = ms * (RATE / 1000), peak = 0, prev = 0, first = 1;
        while (left > 0) {
                int len = left < CHUNK ? left : CHUNK, i;
                memset(buf, 0, sizeof(int32_t) * len * 2);
                render(buf, len, render_p);
                for (i = 0; i < len; i++) {
                        int d = abs(buf[i * 2] - prev);
                        if (!first && d > peak)
                                peak = d;
                        prev = buf[i * 2];
                        first = 0;
                }
                left -= len;
        }
        return peak;
}

#define CYLINDERS 4161
#define FAR 2064

/* Back to cylinder 0 with a single command, and quiet again. */
static void settle_at_0(void) {
        drivesnd_hdd_access(0, 0);
        run(500);
}

int main(void) {
        void *dev;
        int quiet, peak;

        dev = drivesnd_device.init();
        drivesnd_hdd_attach(0, CYLINDERS, (uint64_t)CYLINDERS * 16 * 63 * 512);
        /* Up to speed; the heads unlatch and settle. */
        run(8000);
        drivesnd_hdd_access(0, 0);
        run(500);
        quiet = run(500);

        /* One command to a far cylinder: a seek. */
        drivesnd_hdd_access(0, FAR);
        peak = run(100);
        CHECK(peak > 3 * quiet, "a single far access: click %d, quiet %d", peak, quiet);
        run(400);
        settle_at_0();

        /* Two commands in a row to the same far cylinder: still one seek. */
        drivesnd_hdd_access(0, FAR);
        drivesnd_hdd_access(0, FAR);
        peak = run(100);
        CHECK(peak > 3 * quiet, "two accesses to the same cylinder: click %d, quiet %d", peak, quiet);
        run(400);
        settle_at_0();

        /* There and back before the next sound buffer: the heads moved. */
        drivesnd_hdd_access(0, FAR);
        drivesnd_hdd_access(0, FAR);
        drivesnd_hdd_access(0, 0);
        peak = run(100);
        CHECK(peak > 3 * quiet, "away and back in one buffer: click %d, quiet %d", peak, quiet);
        run(400);

        settle_at_0();

        /* A burst of trips to the far cylinder and back, as OS/2 updating
           HPFS makes: a mechanism needs time for each, so they go on being
           heard after the first, not merged into one knock. */
        {
                int i, later;
                for (i = 0; i < 8; i++) {
                        drivesnd_hdd_access(0, FAR);
                        drivesnd_hdd_access(0, 0);
                }
                peak = run(50);
                later = run(50);
                CHECK(peak > 3 * quiet && later > 3 * quiet, "a burst of 8 trips: clicks %d then %d, quiet %d", peak,
                      later, quiet);
                run(1000);
                settle_at_0();

                /* ... and the seeks of a burst do not come at even steps: a
                   train of identical knocks at a fixed rate sounds like a buzz,
                   while a real disk waits for its sector to come round between
                   two seeks. */
                {
                        static int32_t snd[RATE / 2 * 2];
                        int onsets[64], n = 0, last = -1000, k;
                        double mean = 0, var = 0;
                        for (i = 0; i < 8; i++) {
                                drivesnd_hdd_access(0, FAR);
                                drivesnd_hdd_access(0, 0);
                        }
                        memset(snd, 0, sizeof(snd));
                        render(snd, RATE / 2, render_p);
                        for (k = 1; k < RATE / 2 && n < 64; k++) {
                                if (abs(snd[k * 2] - snd[(k - 1) * 2]) > 3 * quiet) {
                                        if (k - last > RATE / 1000 * 4)
                                                onsets[n++] = k;
                                        last = k;
                                }
                        }
                        for (k = 1; k < n; k++)
                                mean += onsets[k] - onsets[k - 1];
                        mean /= n > 1 ? n - 1 : 1;
                        for (k = 1; k < n; k++)
                                var += (onsets[k] - onsets[k - 1] - mean) * (onsets[k] - onsets[k - 1] - mean);
                        var /= n > 1 ? n - 1 : 1;
                        CHECK(n >= 8, "a burst of 8 trips: %d knocks", n);
                        CHECK(sqrt(var) > RATE / 1000 * 1.5, "knocks of a burst every %.1f ms, spread only %.2f ms",
                              mean * 1000 / RATE, sqrt(var) * 1000 / RATE);
                }
                run(1000);
                /* ... and it ends: the guest's trips are not queued forever. */
                drivesnd_hdd_access(0, 0);
                peak = run(100);
                CHECK(peak < 2 * quiet, "after a burst: click %d, quiet %d", peak, quiet);
        }

        /* Repeated commands where the heads already are: silence. */
        drivesnd_hdd_access(0, 0);
        drivesnd_hdd_access(0, 0);
        peak = run(100);
        CHECK(peak < 2 * quiet, "no movement: click %d, quiet %d", peak, quiet);

        drivesnd_device.close(dev);
        if (failures) {
                fprintf(stdout, "%d failure(s)\n", failures);
                return 1;
        }
        fprintf(stdout, "drive-sounds: all passed\n");
        return 0;
}
