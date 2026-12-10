#ifndef _SOUND_H_
#define _SOUND_H_
#include "timer.h"

void sound_add_handler(void (*get_buffer)(int32_t *buffer, int len, void *p), void *p);

extern int sound_card_current;

int sound_card_available(int card);
char *sound_card_getname(int card);
struct device_t *sound_card_getdevice(int card);
int sound_card_has_config(int card);
char *sound_card_get_internal_name(int card);
int sound_card_get_from_internal_name(char *s);
void sound_card_init();
/* The last frames stereo samples the machine sent out (48 kHz), oldest first. */
int sound_output_history(int16_t *buf, int frames);

/* The CD drive started, stopped or moved its audio (ATAPI play/stop/pause). */
void sound_cd_audio_changed(void);
/* With no sound card that takes the CD drive, the machine mixes it itself (1, the default). */
extern int cdrom_direct_audio;
/* Whether the card has an audio input ("sound.line", "sound.mic": see audio_route.h). */
int sound_card_has_input(int card, const char *input_id);
/* The card's inputs, the Gravis UltraSound's (gus: it is in the machine) and the
   ones of the board's own audio (the PS/1's audio card's microphone); model is an
   index in models[], -1 for none. */
int machine_has_audio_input(int model, int card, int gus, const char *input_id);
/* Where the card's game port is: 0 none, SOUND_GAMEPORT_BY_DRIVER when the
   driver turns it on and places it (200h-218h). Cards with a fixed port have
   a "gameport" setting, their jumper. */
#define SOUND_GAMEPORT_BY_DRIVER 0xffff
uint16_t sound_card_gameport(int card);
/* The name of an audio input, for people. */
const char *audio_input_name(const char *input_id);

#define CD_FREQ 44100


extern int sound_pos_global;
int64_t get_sound_poll_timer_remaining();
void sound_speed_changed();

void sound_init();
void sound_init_builtin();
void sound_reset();

void initalmain(int argc, char *argv[]);
void inital();

void givealbuffer(int32_t *buf);

extern int sound_buf_len;
void sound_update_buf_length();

extern int sound_gain;
extern int sound_volume;

extern int sound_buf_len_al;
#define MAXSOUNDBUFLEN (48000 / 10)

#endif /* _SOUND_H_ */
