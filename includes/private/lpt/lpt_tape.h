#ifndef _LPT_TAPE_H_
#define _LPT_TAPE_H_
extern lpt_device_t lpt_tape_device;

/* Whether the tape is heard through the sound output, and how loud (0-100). */
void lpt_tape_get_sound(int *on, int *volume);
void lpt_tape_set_sound(int on, int volume);

#endif /* _LPT_TAPE_H_ */
