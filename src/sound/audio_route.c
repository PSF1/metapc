/* Audio sources and the inputs they plug into (see audio_route.h). */

#include <stdio.h>
#include <string.h>

#include "audio_route.h"

#ifndef AUDIO_ROUTE_TEST
#include "ibm.h"
#include "sound.h"
#include <pcem/config.h>
#else
/* The unit test provides these. */
extern int sound_pos_global;
#define CFG_MACHINE 0
char *config_get_string(int is_global, char *head, char *name, char *def);
void config_set_string(int is_global, char *head, char *name, char *val);
#endif

#define CONNECTIONS_SECTION "Audio connections"
#define MAX_SOURCES 8
#define MAX_INPUTS 16

static audio_source_t *sources[MAX_SOURCES];
static int nsources;
static audio_input_t inputs[MAX_INPUTS];
static int ninputs;
static const int16_t silence[AUDIO_FRAME_MAX * 2];

void audio_route_reset(void) {
        nsources = 0;
        ninputs = 0;
}

const char *audio_connection_get(const char *source_id) {
        /* Machines from before the registry had the tape only on the parallel port cable. */
        const char *def = !strcmp(source_id, "tape") ? "lpt1.cassette" : "";
        const char *v = config_get_string(CFG_MACHINE, CONNECTIONS_SECTION, (char *)source_id, (char *)def);
        return v ? v : def;
}

void audio_connection_set(const char *source_id, const char *input_id) {
        config_set_string(CFG_MACHINE, CONNECTIONS_SECTION, (char *)source_id, (char *)(input_id ? input_id : ""));
}

static void connect(audio_source_t *src, audio_input_t *in) {
        if (src->input)
                src->input->source = NULL;
        if (in->source)
                in->source->input = NULL;
        src->input = in;
        in->source = src;
}

/* Connects what the configuration says for this source, if its input is there and free. */
static void resolve(audio_source_t *src) {
        const char *want = audio_connection_get(src->id);
        int i;
        for (i = 0; i < ninputs; i++)
                if (want[0] && !strcmp(inputs[i].id, want)) {
                        /* A jack takes one plug: the first source that asks for it keeps it. */
                        if (!inputs[i].source)
                                connect(src, &inputs[i]);
                        return;
                }
}

void audio_source_add(audio_source_t *src) {
        if (nsources >= MAX_SOURCES)
                return;
        src->pos = 0;
        src->input = NULL;
        sources[nsources++] = src;
        resolve(src);
}

audio_input_t *audio_input_add(const char *id, const char *name, int heard) {
        audio_input_t *in;
        int i;
        if (ninputs >= MAX_INPUTS)
                return NULL;
        in = &inputs[ninputs++];
        memset(in, 0, sizeof(*in));
        snprintf(in->id, sizeof(in->id), "%s", id);
        snprintf(in->name, sizeof(in->name), "%s", name);
        in->heard = heard;
        for (i = 0; i < nsources; i++)
                if (!sources[i]->input)
                        resolve(sources[i]);
        return in;
}

void audio_source_update(audio_source_t *src) {
        int to = sound_pos_global < AUDIO_FRAME_MAX ? sound_pos_global : AUDIO_FRAME_MAX;
        if (to > src->pos) {
                src->render(src->buffer, src->pos, to, src->priv);
                src->pos = to;
        }
}

const int16_t *audio_input_frame(audio_input_t *in, int len) {
        audio_source_t *src = in ? in->source : NULL;
        if (!src)
                return silence;
        audio_source_update(src);
        /* A frame a little longer than what was rendered (rounding): repeat the last sample. */
        if (len > AUDIO_FRAME_MAX)
                len = AUDIO_FRAME_MAX;
        for (; src->pos < len; src->pos++) {
                src->buffer[src->pos * 2] = src->pos ? src->buffer[src->pos * 2 - 2] : 0;
                src->buffer[src->pos * 2 + 1] = src->pos ? src->buffer[src->pos * 2 - 1] : 0;
        }
        return src->buffer;
}

int audio_input_level(audio_input_t *in) {
        audio_source_t *src = in ? in->source : NULL;
        if (!src || !src->level)
                return -1;
        return src->level(src->priv);
}

void audio_route_frame_end(void) {
        int i;
        for (i = 0; i < nsources; i++) {
                audio_source_update(sources[i]);
                sources[i]->pos = 0;
        }
}
