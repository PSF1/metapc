#ifndef _SOUND_AD1848_H_
#define _SOUND_AD1848_H_
#include "timer.h"
#include "audio_route.h"

#define AD1848_TYPE_DEFAULT 0
#define AD1848_TYPE_CS4248 1
#define AD1848_TYPE_CS4231 2

typedef struct ad1848_t {
        int index;
        uint8_t regs[32]; // 16 original + 16 CS4231A extensions
        uint8_t status;

        int trd;
        int mce;

        int count;

        int16_t out_l, out_r;

        int enable;

        int irq, dma;

        int freq;

        pc_timer_t timer;
        uint64_t timer_latch;

        int16_t buffer[MAXSOUNDBUFLEN * 2];
        int pos;

        int type;

        /* Recording: capture enabled (CEN, by DMA), the CS4231's own capture count
           in mode 2, and what the ADC samples. */
        int capture;
        int count_c;
        audio_capture_t capture_buf;

        /* What the card wires to the codec's analog inputs (NULL: nothing), and
           whether the codec's mixer puts them in the card's output (a card with
           another mixer in front, as the Aztech cards' SB Pro mixer, does that). */
        audio_input_t *in_line, *in_aux1, *in_aux2, *in_mic;
        int mix_inputs;
        int mix_line; /* the CS4231's line input to the output, even without mix_inputs (an Aztech card's CD in WSS mode) */
} ad1848_t;

void ad1848_setirq(ad1848_t *ad1848, int irq);
void ad1848_setdma(ad1848_t *ad1848, int dma);

uint8_t ad1848_read(uint16_t addr, void *p);
void ad1848_write(uint16_t addr, uint8_t val, void *p);

void ad1848_update(ad1848_t *ad1848);
/* In the card's sound handler, after ad1848_update(): mixes the analog inputs
   into the output (if mix_inputs) and gives the ADC the frame it records. */
void ad1848_inputs(ad1848_t *ad1848, int32_t *buffer, int len);
void ad1848_speed_changed(ad1848_t *ad1848);

void ad1848_init(ad1848_t *ad1848, int type);

#endif /* _SOUND_AD1848_H_ */
