#ifndef _TAPE_SOURCE_H_
#define _TAPE_SOURCE_H_

/* The cassette recorder's earphone output as an audio source ("tape", see
   audio_route.h). It owns the deck's clock: a timer moves the tape on in
   emulated time, so the tape runs at its speed whatever reads it, and every
   consumer gets the same signal (AC coupled, gently low passed, at the
   recorder's volume).

   What the tape plays is heard through the machine's sound output (the
   recorder's speaker) unless the input it is plugged into mixes it into a
   sound card's output, or "Hear the tape" is off in the Tape panel. */

#ifdef __cplusplus
extern "C" {
#endif

/* For a new configuration: after the timers and the sound are reset. */
void tape_source_init(void);

/* The level on the earphone now (0/1), the deck moved to the present; -1
   while the deck gives no signal. */
int tape_source_level(void);

/* The Tape panel's "Hear the tape" and volume (0-100); kept in the machine's
   configuration. */
void tape_source_get_sound(int *on, int *volume);
void tape_source_set_sound(int on, int volume);

#ifdef __cplusplus
}
#endif

#endif /* _TAPE_SOURCE_H_ */
