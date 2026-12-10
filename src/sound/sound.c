#include <stdio.h>
#include <stdlib.h>
#include "ibm.h"
#include "device.h"

#include "cdrom-ioctl.h"
#include "cdrom-image.h"
#include "ide.h"

#include "filters.h"

#include "sound_opl.h"

#include "model.h"
#include "sound.h"
#include "audio_route.h"
#include "lpt.h"
#include "cd_source.h"
#include "sound_adlib.h"
#include "sound_adlibgold.h"
#include "sound_audiopci.h"
#include "sound_azt2316a.h"
#include "sound_pas16.h"
#include "sound_sb.h"
#include "sound_sb_dsp.h"
#include "sound_wss.h"
#include "sound_mmb.h"

#include "timer.h"
#include "thread.h"

#include <pcem/devices.h>
#include <pcem/api.h>

PCEM_API extern SOUND_CARD *sound_cards[SOUND_MAX];

int sound_card_current = 0;
static int sound_card_last = 0;

SOUND_CARD sc_none = {"None", "none", NULL};
SOUND_CARD sc_adlib = {"Adlib", "adlib", &adlib_device};
SOUND_CARD sc_adlib_mca = {"Adlib", "adlib_mca", &adlib_mca_device};
SOUND_CARD sc_sb = {"Sound Blaster 1.0", "sb", &sb_1_device};
SOUND_CARD sc_sb1_5 = {"Sound Blaster 1.5", "sb1.5", &sb_15_device};
SOUND_CARD sc_sbmcv = {"Sound Blaster MCV", "sbmcv", &sb_mcv_device};
SOUND_CARD sc_sb2_0 = {"Sound Blaster 2.0", "sb2.0", &sb_2_device};
SOUND_CARD sc_sbprov1 = {"Sound Blaster Pro v1", "sbprov1", &sb_pro_v1_device};
SOUND_CARD sc_sbprov2 = {"Sound Blaster Pro v2", "sbprov2", &sb_pro_v2_device};
SOUND_CARD sc_sbpromcv = {"Sound Blaster Pro MCV", "sbpromcv", &sb_pro_mcv_device};
SOUND_CARD sc_sb16 = {"Sound Blaster 16", "sb16", &sb_16_device};
SOUND_CARD sc_sbawe32 = {"Sound Blaster AWE32", "sbawe32", &sb_awe32_device};
SOUND_CARD sc_adlibgold = {"Adlib Gold", "adlibgold", &adgold_device};
SOUND_CARD sc_wss = {"Windows Sound System", "wss", &wss_device};
SOUND_CARD sc_azt2316a = {"Aztech Sound Galaxy Pro 16 AB (Washington)", "azt2316a", &azt2316a_device};
SOUND_CARD sc_azt1605 = {"Aztech Sound Galaxy Nova 16 Extra (Clinton)", "azt1605", &azt1605_device};
SOUND_CARD sc_pas16 = {"Pro Audio Spectrum 16", "pas16", &pas16_device};
SOUND_CARD sc_es1371 = {"Ensoniq AudioPCI (ES1371)", "es1371", &es1371_device};
SOUND_CARD sc_sbpci128 = {"Sound Blaster PCI 128", "sbpci128", &es1371_device};
SOUND_CARD sc_mmb = {"Mindscape Music Board", "mmb", &mmb_device};

int sound_card_available(int card) {
        if (sound_cards[card] != NULL && sound_cards[card]->device != NULL)
                return device_available(sound_cards[card]->device);

        return 1;
}

char *sound_card_getname(int card) {
        if (sound_cards[card] != NULL)
                return sound_cards[card]->name;

        return "";
}

device_t *sound_card_getdevice(int card) {
        if (sound_cards[card] != NULL)
                return sound_cards[card]->device;

        return NULL;
}

int sound_card_has_config(int card) {
        if (sound_cards[card] == NULL || sound_cards[card]->device == NULL)
                return 0;
        return sound_cards[card]->device->config ? 1 : 0;
}

char *sound_card_get_internal_name(int card) {
        if (sound_cards[card] != NULL)
                return sound_cards[card]->internal_name;
        return "error-no-name";
}

int sound_card_get_from_internal_name(char *s) {
        int c = 0;

        while (sound_cards[c] != NULL) {
                if (!strcmp(sound_cards[c]->internal_name, s))
                        return c;
                c++;
        }

        return 0;
}

void sound_card_init() {
        if (sound_cards[sound_card_current]->device)
                device_add(sound_cards[sound_card_current]->device);
        sound_card_last = sound_card_current;
}

static struct {
        void (*get_buffer)(int32_t *buffer, int len, void *p);
        void *priv;
} sound_handlers[16];

static int sound_handlers_num;

static pc_timer_t sound_poll_timer;
static uint64_t sound_poll_latch;
int sound_pos_global = 0;

int soundon = 1;

/* The CD drive's analog output (cd_source.h): the CD thread reads the drive
   and keeps the source a little ahead; a sound card mixes it through its CD
   connector, or the machine itself when no card takes it (cdrom_direct_audio). */
static cd_source_t sound_cd;
static int sound_cd_on; /* the machine has a CD drive: the source is registered */
int cdrom_direct_audio = 1;
static thread_t *sound_cd_thread_h;
static event_t *sound_cd_event;  /* the source wants more */
static event_t *sound_cd_filled; /* the thread gave more */

int sound_buf_len = 48000 / 10;
int sound_gain = 0;
/* The machine's own output volume, 0 to 100 (%): the control in its window's status bar. */
int sound_volume = 100;

int64_t get_sound_poll_timer_remaining() {
        return sound_poll_latch - timer_get_remaining_u64(&sound_poll_timer);
}

void sound_update_buf_length() {
        int new_buf_len = (48000 / (1000 / sound_buf_len)) / 4;

        if (new_buf_len > MAXSOUNDBUFLEN)
                new_buf_len = MAXSOUNDBUFLEN;

        sound_buf_len_al = new_buf_len;
}

/* A sector of CD audio: 588 stereo samples. */
#define CD_SECTOR_FRAMES 588

/* How far ahead of the source the thread keeps: two sound frames of drive
   samples and a sector. More is heard late (a stop, a volume change at the
   drive); less runs dry when the host is slow. */
static int sound_cd_target(void) { return (sound_buf_len_al * 2 * CD_FREQ) / 48000 + CD_SECTOR_FRAMES; }

static void sound_cd_thread(void *param) {
        static int16_t buf[CD_SECTOR_FRAMES * 2];
        while (1) {
                thread_wait_event(sound_cd_event, -1);
                thread_reset_event(sound_cd_event);
                while (cd_source_buffered(&sound_cd) < sound_cd_target()) {
                        /* A stopped drive gives nothing: silence. */
                        memset(buf, 0, sizeof(buf));
                        ioctl_audio_callback(buf, CD_SECTOR_FRAMES * 2);
                        image_audio_callback(buf, CD_SECTOR_FRAMES * 2);
                        cd_source_push(&sound_cd, buf, CD_SECTOR_FRAMES);
                }
                thread_set_event(sound_cd_filled);
        }
}

/* The source is short (the thread did not keep up, or a flush emptied it):
   the emulation waits a little for the drive, so it is not heard late. */
static void sound_cd_refill(cd_source_t *cd) {
        int tries;
        for (tries = 0; tries < 10 && cd_source_buffered(cd) < 2; tries++) {
                thread_reset_event(sound_cd_filled);
                thread_set_event(sound_cd_event);
                thread_wait_event(sound_cd_filled, 10);
        }
}

/* The drive started, stopped or moved: what it gave before is not heard. */
void sound_cd_audio_changed(void) {
        if (sound_cd_on)
                cd_source_flush(&sound_cd);
}

/* The source and its thread, once: on the first sound_reset (the machine's
   setup) or sound_init (the emulation's start), whichever comes first. */
static void sound_cd_setup(void) {
        if (sound_cd_thread_h)
                return;
        sound_cd_event = thread_create_event();
        sound_cd_filled = thread_create_event();
        cd_source_init(&sound_cd, "cdrom", "CD-ROM drive");
        sound_cd.refill = sound_cd_refill;
        sound_cd_thread_h = thread_create(sound_cd_thread, NULL);
}

/* No sound card takes the CD: the machine mixes it itself (as it always did), unless told not to. */
static void sound_cd_direct_get_buffer(int32_t *buffer, int len, void *p) {
        const int16_t *cd;
        int c;
        if (!cdrom_direct_audio || !audio_source_unplaced(&sound_cd.src))
                return;
        cd = audio_source_frame(&sound_cd.src, len);
        for (c = 0; c < len * 2; c++)
                buffer[c] += cd[c];
}

static int32_t *outbuffer;

/* The machine's last second or two of output, as its sound handlers mixed it
   (before the host's volume, at any speed): for the MCP server's read_sound. */
#define SOUND_HISTORY_LEN 131072 /* stereo samples, a power of two: 2.7 s */
static int16_t sound_history[SOUND_HISTORY_LEN * 2];
static int sound_history_wr;

static void sound_history_add(const int32_t *buf, int len) {
        int c;
        for (c = 0; c < len * 2; c++) {
                int32_t v = buf[c];
                sound_history[sound_history_wr * 2 + (c & 1)] = v > 32767 ? 32767 : (v < -32768 ? -32768 : v);
                if (c & 1)
                        sound_history_wr = (sound_history_wr + 1) & (SOUND_HISTORY_LEN - 1);
        }
}

int sound_output_history(int16_t *buf, int frames) {
        int c, rd;
        if (frames > SOUND_HISTORY_LEN)
                frames = SOUND_HISTORY_LEN;
        rd = (sound_history_wr - frames) & (SOUND_HISTORY_LEN - 1);
        for (c = 0; c < frames; c++) {
                buf[c * 2] = sound_history[rd * 2];
                buf[c * 2 + 1] = sound_history[rd * 2 + 1];
                rd = (rd + 1) & (SOUND_HISTORY_LEN - 1);
        }
        return frames;
}

void sound_init() {
        initalmain(0, NULL);
        inital();

        outbuffer = malloc(MAXSOUNDBUFLEN * 2 * sizeof(int32_t));

        sound_cd_setup();
}

void sound_add_handler(void (*get_buffer)(int32_t *buffer, int len, void *p), void *p) {
        if (sound_handlers_num >= (int)(sizeof(sound_handlers) / sizeof(sound_handlers[0]))) {
                pclog("Sound: too many sound handlers\n");
                return;
        }
        sound_handlers[sound_handlers_num].get_buffer = get_buffer;
        sound_handlers[sound_handlers_num].priv = p;
        sound_handlers_num++;
}

void sound_poll(void *priv) {
        timer_advance_u64(&sound_poll_timer, sound_poll_latch);

        sound_pos_global++;
        if (sound_pos_global == sound_buf_len_al) {
                int c;
                /*                int16_t buf16[sound_buf_len_al * 2 ];*/

                memset(outbuffer, 0, sound_buf_len_al * 2 * sizeof(int32_t));

                if (sound_cd_on) {
                        /* The drive's own volume and channel select (ATAPI mode page 0Eh). */
                        sound_cd.vol[0] = atapi_get_cd_volume(0);
                        sound_cd.vol[1] = atapi_get_cd_volume(1);
                        sound_cd.chan[0] = atapi_get_cd_channel(0);
                        sound_cd.chan[1] = atapi_get_cd_channel(1);
                }
                for (c = 0; c < sound_handlers_num; c++)
                        sound_handlers[c].get_buffer(outbuffer, sound_buf_len_al, sound_handlers[c].priv);
                audio_route_frame_end();
                sound_history_add(outbuffer, sound_buf_len_al);
                if (sound_cd_on)
                        thread_set_event(sound_cd_event); /* the thread tops the source up for the next frame */

                /*                for (c=0;c<sound_buf_len_al*2;c++)
                                {
                                        if (outbuffer[c] < -32768)
                                                buf16[c] = -32768;
                                        else if (outbuffer[c] > 32767)
                                                buf16[c] = 32767;
                                        else
                                                buf16[c] = outbuffer[c];
                                }

                        if (!soundf) soundf=fopen("sound.pcm","wb");
                        fwrite(buf16,(sound_buf_len_al)*2*2,1,soundf);*/

                /* Faster than real time the buffers arrive quicker than they play and get dropped, which
                   sounds like noise: send silence instead. */
                if (emu_speed_effective() != 1)
                        memset(outbuffer, 0, sound_buf_len_al * 2 * sizeof(int32_t));

                if (soundon)
                        givealbuffer(outbuffer);

                sound_pos_global = 0;
                sound_update_buf_length();
        }
}

void sound_speed_changed() { sound_poll_latch = (uint64_t)((double)TIMER_USEC * (1000000.0 / 48000.0)); }

void sound_reset() {
        timer_add(&sound_poll_timer, sound_poll, NULL, 1);

        sound_handlers_num = 0;
        audio_route_reset();

        ioctl_audio_stop();
        image_audio_stop();
        /* A machine with a CD drive (on an IDE channel, with a disc or not: one
           can be inserted later; SCSI drives are not sources yet): its analog
           output is a source, mixed here if no card takes it. */
        sound_cd_on = cdrom_channel >= 0;
        if (sound_cd_on) {
                sound_cd_setup();
                cd_source_flush(&sound_cd);
                audio_source_add(&sound_cd.src);
                sound_add_handler(sound_cd_direct_get_buffer, NULL);
        }
}

/* The audio inputs of a sound card (as audio_route.h names them), for the
   settings dialog: what the card registers when it runs. Cards whose hardware
   had no ADC have none; cards whose recording is not emulated yet neither. */
static const struct {
        const char *card;
        const char *inputs; /* ids separated by spaces */
} card_inputs[] = {{"sb", "sound.mic"},
                   {"sb1.5", "sound.mic"},
                   {"sbmcv", "sound.mic"},
                   {"sb2.0", "sound.mic"},
                   {"sbprov1", "sound.line sound.mic sound.cd"},
                   {"sbprov2", "sound.line sound.mic sound.cd"},
                   {"sbpromcv", "sound.line sound.mic sound.cd"},
                   {"sb16", "sound.line sound.mic sound.cd"},
                   {"sbawe32", "sound.line sound.mic sound.cd"},
                   {"azt2316a", "sound.line sound.mic sound.cd"},
                   {"azt1605", "sound.line sound.mic sound.cd"},
                   {"wss", "sound.line sound.mic"},
                   {"es1371", "sound.line sound.mic sound.cd"},
                   {"sbpci128", "sound.line sound.mic sound.cd"}};

int sound_card_has_input(int card, const char *input_id) {
        const char *name = sound_card_get_internal_name(card);
        size_t n = strlen(input_id);
        unsigned i;
        for (i = 0; i < sizeof(card_inputs) / sizeof(card_inputs[0]); i++)
                if (!strcmp(card_inputs[i].card, name)) {
                        const char *p = card_inputs[i].inputs;
                        while ((p = strstr(p, input_id)) != NULL) {
                                if ((p == card_inputs[i].inputs || p[-1] == ' ') && (p[n] == 0 || p[n] == ' '))
                                        return 1;
                                p += n;
                        }
                }
        return 0;
}

/* The sound cards with a game port, for the settings dialog: where it is.
   The cards themselves add it when they run (gameport_add). */
static const struct {
        const char *card;
        uint16_t addr;
} card_gameports[] = {{"sb", 0x200},      {"sb1.5", 0x200},   {"sb2.0", 0x200},  {"sbprov1", 0x200},
                      {"sbprov2", 0x200}, {"sb16", 0x200},    {"sbawe32", 0x200}, {"es1371", SOUND_GAMEPORT_BY_DRIVER},
                      {"sbpci128", SOUND_GAMEPORT_BY_DRIVER}};

uint16_t sound_card_gameport(int card) {
        const char *name = sound_card_get_internal_name(card);
        unsigned i;
        for (i = 0; name && i < sizeof(card_gameports) / sizeof(card_gameports[0]); i++)
                if (!strcmp(card_gameports[i].card, name))
                        return card_gameports[i].addr;
        return 0;
}

int machine_has_audio_input(int model_index, int card, int gus, const char *input_id) {
        if (gus && (!strcmp(input_id, "sound.line") || !strcmp(input_id, "sound.mic")))
                return 1;
        if (model_index >= 0 && models[model_index] && !strcmp(input_id, "sound.mic") &&
            (!strcmp(models[model_index]->internal_name, "ibmps1es") || !strcmp(models[model_index]->internal_name, "ibmps1_2121")))
                return 1;
        return sound_card_has_input(card, input_id);
}

const char *audio_input_name(const char *input_id) {
        if (!strcmp(input_id, "sound.line"))
                return "Line in";
        if (!strcmp(input_id, "sound.mic"))
                return "Microphone";
        if (!strcmp(input_id, "sound.cd"))
                return "CD audio";
        if (lpt_cassette_port(input_id) >= 0) {
                static char name[64];
                snprintf(name, sizeof(name), "Cassette interface on parallel port %d", lpt_cassette_port(input_id) + 1);
                return name;
        }
        return input_id;
}

void sound_init_builtin() {
        pcem_add_sound(&sc_none);
        pcem_add_sound(&sc_adlib);
        pcem_add_sound(&sc_adlib_mca);
        pcem_add_sound(&sc_sb);
        pcem_add_sound(&sc_sb1_5);
        pcem_add_sound(&sc_sbmcv);
        pcem_add_sound(&sc_sb2_0);
        pcem_add_sound(&sc_sbprov1);
        pcem_add_sound(&sc_sbprov2);
        pcem_add_sound(&sc_sbpromcv);
        pcem_add_sound(&sc_sb16);
        pcem_add_sound(&sc_sbawe32);
        pcem_add_sound(&sc_adlibgold);
        pcem_add_sound(&sc_wss);
        pcem_add_sound(&sc_azt2316a);
        pcem_add_sound(&sc_azt1605);
        pcem_add_sound(&sc_pas16);
        pcem_add_sound(&sc_es1371);
        pcem_add_sound(&sc_sbpci128);
        pcem_add_sound(&sc_mmb);
}
