#include <math.h>
#include "ibm.h"
#include "dma.h"
#include "pic.h"
#include "sound.h"
#include "sound_ad1848.h"
#include "x86.h"

static int ad1848_vols_6bits[64];
static uint32_t ad1848_vols_5bits_aux_gain[32];
static int ad1848_vols_adc_gain[16];   /* input gain, I0/I1: 0 to 22.5 dB in 1.5 dB steps */
static int ad1848_vols_mono_atten[16]; /* CS4231 mono input to the mixer, I26: 0 to -45 dB in 3 dB steps */

void ad1848_setirq(ad1848_t *ad1848, int irq) { ad1848->irq = irq; }

void ad1848_setdma(ad1848_t *ad1848, int dma) { ad1848->dma = dma; }

uint8_t ad1848_read(uint16_t addr, void *p) {
        ad1848_t *ad1848 = (ad1848_t *)p;
        uint8_t temp = 0xff;

        switch (addr & 3) {
        case 0: /*Index*/
                temp = ad1848->index | ad1848->trd | ad1848->mce;
                break;
        case 1:
                temp = ad1848->regs[ad1848->index];
                break;
        case 2:
                temp = ad1848->status;
                break;
        }
        //        if ((addr & 3) == 1 && (ad1848->index & 0x1f) > 0x0f)
        //                pclog("ad1848_read_EXTENDED - addr %04X %04X(%08X):%08X return %02X\n", addr, CS, cs, cpu_state.pc,
        //                temp);
        //        else
        //                pclog("ad1848_read - addr %04X %04X(%08X):%08X return %02X\n", addr, CS, cs, cpu_state.pc, temp);
        return temp;
}

void ad1848_write(uint16_t addr, uint8_t val, void *p) {
        ad1848_t *ad1848 = (ad1848_t *)p;
        double freq;
        uint32_t new_cd_vol_l, new_cd_vol_r;
        //        if ((addr & 3) == 0 && (val & 0x1f) > 0x0f)
        //                pclog("ad1848_write_EXTENDED - addr %04X val %02X  %04X(%08X):%08X\n", addr, val, CS, cs, cpu_state.pc);
        //        else
        //                pclog("ad1848_write - addr %04X val %02X  %04X(%08X):%08X\n", addr, val, CS, cs, cpu_state.pc);
        switch (addr & 3) {
        case 0: /*Index*/
                if (ad1848->regs[12] & 0x40 && ad1848->type == AD1848_TYPE_CS4231)
                        ad1848->index = val & 0x1f; // cs4231a extended mode enabled
                else
                        ad1848->index =
                                val &
                                0x0f; // ad1848/cs4248 mode TODO: some variants/clones DO NOT mirror, just ignore the writes?
                ad1848->trd = val & 0x20;
                ad1848->mce = val & 0x40;
                break;
        case 1:
                switch (ad1848->index) {
                case 8:
                        freq = (val & 1) ? 16934400 : 24576000;
                        switch ((val >> 1) & 7) {
                        case 0:
                                freq /= 3072;
                                break;
                        case 1:
                                freq /= 1536;
                                break;
                        case 2:
                                freq /= 896;
                                break;
                        case 3:
                                freq /= 768;
                                break;
                        case 4:
                                freq /= 448;
                                break;
                        case 5:
                                freq /= 384;
                                break;
                        case 6:
                                freq /= 512;
                                break;
                        case 7:
                                freq /= 2560;
                                break;
                        }
                        ad1848->freq = freq;
                        ad1848->timer_latch = (uint64_t)((double)TIMER_USEC * (1000000.0 / (double)ad1848->freq));
                        break;

                case 9: {
                        /* PEN without PPIO: playback by DMA; CEN without CPIO: capture by DMA. */
                        int was_running = ad1848->enable || ad1848->capture;
                        ad1848->enable = ((val & 0x41) == 0x01);
                        ad1848->capture = ((val & 0x82) == 0x02);
                        if (!was_running && (ad1848->enable || ad1848->capture)) {
                                if (ad1848->timer_latch)
                                        timer_set_delay_u64(&ad1848->timer, ad1848->timer_latch);
                                else
                                        timer_set_delay_u64(&ad1848->timer, TIMER_USEC);
                        }
                        if (!ad1848->enable && !ad1848->capture)
                                timer_disable(&ad1848->timer);
                        if (!ad1848->enable)
                                ad1848->out_l = ad1848->out_r = 0;
                        break;
                }

                case 12:
                        ad1848->regs[12] = ((ad1848->regs[12] & 0x0f) + (val & 0xf0)) | 0x80;
                        return;

                case 14:
                        ad1848->count = ad1848->regs[15] | (val << 8);
                        break;
                case 30: /*CS4231 mode 2: capture upper base count*/
                        ad1848->count_c = ad1848->regs[31] | (val << 8);
                        break;
                        // TODO: see which of the extended registers should be read only
                }
                ad1848->regs[ad1848->index] = val;

                if (ad1848->type == AD1848_TYPE_CS4231) // TODO: configure CD volume for CS4248/AD1848 too
                {
                        if (ad1848->regs[0x12] & 0x80)
                                new_cd_vol_l = 0;
                        else
                                new_cd_vol_l = ad1848_vols_5bits_aux_gain[ad1848->regs[0x12] & 0x1f];
                        if (ad1848->regs[0x13] & 0x80)
                                new_cd_vol_r = 0;
                        else
                                new_cd_vol_r = ad1848_vols_5bits_aux_gain[ad1848->regs[0x13] & 0x1f];

                        // Apparently there is no master volume to modulate here
                        // (The windows mixer just adjusts all registers at the same
                        // time when the master slider is adjusted)
                        sound_set_cd_volume(new_cd_vol_l, new_cd_vol_r);
                }

                break;
        case 2:
                ad1848->status &= 0xfe;
                ad1848->regs[24] &= ~0x70; /*CS4231: the interrupt sources go with it*/
                break;
        }
}

void ad1848_speed_changed(ad1848_t *ad1848) {
        ad1848->timer_latch = (uint64_t)((double)TIMER_USEC * (1000000.0 / (double)ad1848->freq));
}

void ad1848_update(ad1848_t *ad1848) {
        for (; ad1848->pos < sound_pos_global; ad1848->pos++) {
                ad1848->buffer[ad1848->pos * 2] = ad1848->out_l;
                ad1848->buffer[ad1848->pos * 2 + 1] = ad1848->out_r;
        }
}

/* A sample went by: the count runs out, the interrupt (and, on the CS4231, which
   one: I24 bit 4 playback, 5 capture). */
static void ad1848_count(ad1848_t *ad1848, int *count, int reload, uint8_t source) {
        if (*count < 0) {
                *count = reload;
                if (ad1848->type == AD1848_TYPE_CS4231)
                        ad1848->regs[24] |= source;
                if (!(ad1848->status & 0x01)) {
                        ad1848->status |= 0x01;
                        if (ad1848->regs[0xa] & 2)
                                picint(1 << ad1848->irq);
                }
        }
        (*count)--;
}

static int ad1848_mode2(ad1848_t *ad1848) { return ad1848->type == AD1848_TYPE_CS4231 && (ad1848->regs[12] & 0x40); }

static void ad1848_capture_sample(ad1848_t *ad1848) {
        /* In mode 2 the CS4231 has a capture format of its own (I28); else I8 is both. */
        uint8_t fmt = ad1848_mode2(ad1848) ? ad1848->regs[28] : ad1848->regs[8];
        int16_t l, r;

        audio_capture_read(&ad1848->capture_buf, &l, &r);
        switch (fmt & 0x70) {
        case 0x10: /*Stereo, 8-bit PCM*/
                dma_channel_write(ad1848->dma, ((uint16_t)l >> 8) ^ 0x80);
                dma_channel_write(ad1848->dma, ((uint16_t)r >> 8) ^ 0x80);
                break;
        case 0x40: /*Mono, 16-bit PCM: the left channel*/
                dma_channel_write(ad1848->dma, l & 0xff);
                dma_channel_write(ad1848->dma, ((uint16_t)l >> 8) & 0xff);
                break;
        case 0x50: /*Stereo, 16-bit PCM*/
                dma_channel_write(ad1848->dma, l & 0xff);
                dma_channel_write(ad1848->dma, ((uint16_t)l >> 8) & 0xff);
                dma_channel_write(ad1848->dma, r & 0xff);
                dma_channel_write(ad1848->dma, ((uint16_t)r >> 8) & 0xff);
                break;
        default: /*Mono, 8-bit PCM (and the companded formats, recorded as it)*/
                dma_channel_write(ad1848->dma, ((uint16_t)l >> 8) ^ 0x80);
                break;
        }

        if (ad1848_mode2(ad1848))
                ad1848_count(ad1848, &ad1848->count_c, ad1848->regs[31] | (ad1848->regs[30] << 8), 0x20);
        else if (!ad1848->enable) /*One count: playback's while it plays*/
                ad1848_count(ad1848, &ad1848->count, ad1848->regs[15] | (ad1848->regs[14] << 8), 0x10);
}

static void ad1848_poll(void *p) {
        ad1848_t *ad1848 = (ad1848_t *)p;

        if (ad1848->timer_latch)
                timer_advance_u64(&ad1848->timer, ad1848->timer_latch);
        else
                timer_advance_u64(&ad1848->timer, TIMER_USEC * 1000);

        ad1848_update(ad1848);
        // TODO: line in, mic, etc...
        if (ad1848->enable) {
                int32_t temp;

                switch (ad1848->regs[8] & 0x70) {
                case 0x00: /*Mono, 8-bit PCM*/
                        ad1848->out_l = ad1848->out_r = (dma_channel_read(ad1848->dma) ^ 0x80) * 256;
                        break;
                case 0x10: /*Stereo, 8-bit PCM*/
                        ad1848->out_l = (dma_channel_read(ad1848->dma) ^ 0x80) * 256;
                        ad1848->out_r = (dma_channel_read(ad1848->dma) ^ 0x80) * 256;
                        break;

                case 0x40: /*Mono, 16-bit PCM*/
                        temp = dma_channel_read(ad1848->dma);
                        ad1848->out_l = ad1848->out_r = (dma_channel_read(ad1848->dma) << 8) | temp;
                        break;
                case 0x50: /*Stereo, 16-bit PCM*/
                        temp = dma_channel_read(ad1848->dma);
                        ad1848->out_l = (dma_channel_read(ad1848->dma) << 8) | temp;
                        temp = dma_channel_read(ad1848->dma);
                        ad1848->out_r = (dma_channel_read(ad1848->dma) << 8) | temp;
                        break;
                }

                if (ad1848->regs[6] & 0x80)
                        ad1848->out_l = 0;
                else
                        ad1848->out_l = (ad1848->out_l * ad1848_vols_6bits[ad1848->regs[6] & 0x3f]) >> 16;

                if (ad1848->regs[7] & 0x80)
                        ad1848->out_r = 0;
                else
                        ad1848->out_r = (ad1848->out_r * ad1848_vols_6bits[ad1848->regs[7] & 0x3f]) >> 16;

                ad1848_count(ad1848, &ad1848->count, ad1848->regs[15] | (ad1848->regs[14] << 8), 0x10);
                //                pclog("ad1848_poll : enable %X %X  %X %X  %X %X\n", ad1848->pcm_buffer[0][ad1848->pos],
                //                ad1848->pcm_buffer[1][ad1848->pos], ad1848->out_l[0], ad1848->out_r[0], ad1848->out_l[1],
                //                ad1848->out_r[1]);
        } else {
                ad1848->out_l = ad1848->out_r = 0;
                sound_set_cd_volume(0, 0);
                //                pclog("ad1848_poll : not enable\n");
        }

        if (ad1848->capture)
                ad1848_capture_sample(ad1848);
}

static int32_t ad1848_mix_aux(int32_t in, uint8_t reg) {
        return (reg & 0x80) ? 0 : (int32_t)(((int64_t)in * ad1848_vols_5bits_aux_gain[reg & 0x1f]) >> 16);
}

static int16_t ad1848_clamp(int32_t v) { return v > 32767 ? 32767 : (v < -32768 ? -32768 : v); }

/* The ADC's input for one channel: I0/I1 bits 7-6 select line, aux 1, microphone
   (+20 dB with bit 5) or the mixer's output; bits 3-0 are the gain. */
static int16_t ad1848_adc_in(uint8_t reg, int32_t line, int32_t aux1, int32_t mic, int32_t mixed) {
        int32_t v;
        switch (reg >> 6) {
        case 0:
                v = line;
                break;
        case 1:
                v = aux1;
                break;
        case 2:
                v = (reg & 0x20) ? mic * 10 : mic;
                break;
        default:
                v = mixed;
                break;
        }
        return ad1848_clamp((int32_t)(((int64_t)v * ad1848_vols_adc_gain[reg & 0x0f]) >> 16));
}

void ad1848_inputs(ad1848_t *ad1848, int32_t *buffer, int len) {
        static int16_t adc[AUDIO_FRAME_MAX * 2];
        const int16_t *line, *aux1, *aux2, *mic;
        int cs4231 = ad1848->type == AD1848_TYPE_CS4231;
        int c;

        if (!ad1848->capture && !ad1848->mix_inputs)
                return;
        line = audio_input_frame(ad1848->in_line, len);
        aux1 = audio_input_frame(ad1848->in_aux1, len);
        aux2 = audio_input_frame(ad1848->in_aux2, len);
        mic = audio_input_frame(ad1848->in_mic, len);
        if (len > AUDIO_FRAME_MAX)
                len = AUDIO_FRAME_MAX;
        for (c = 0; c < len; c++) {
                int32_t m = (mic[c * 2] + mic[c * 2 + 1]) / 2;
                /* The mixer: aux 1 and 2 (I2-I5); the CS4231 adds line (I18/I19) and the mono input (I26). */
                int32_t mix_l = ad1848_mix_aux(aux1[c * 2], ad1848->regs[2]) + ad1848_mix_aux(aux2[c * 2], ad1848->regs[4]);
                int32_t mix_r = ad1848_mix_aux(aux1[c * 2 + 1], ad1848->regs[3]) + ad1848_mix_aux(aux2[c * 2 + 1], ad1848->regs[5]);
                if (cs4231) {
                        if (ad1848->in_line) {
                                mix_l += ad1848_mix_aux(line[c * 2], ad1848->regs[0x12]);
                                mix_r += ad1848_mix_aux(line[c * 2 + 1], ad1848->regs[0x13]);
                        }
                        if (!(ad1848->regs[0x1a] & 0x80)) {
                                int32_t mm = (int32_t)(((int64_t)m * ad1848_vols_mono_atten[ad1848->regs[0x1a] & 0x0f]) >> 16);
                                mix_l += mm;
                                mix_r += mm;
                        }
                }
                if (ad1848->mix_inputs) {
                        buffer[c * 2] += mix_l / 2;
                        buffer[c * 2 + 1] += mix_r / 2;
                }
                if (ad1848->capture) {
                        adc[c * 2] = ad1848_adc_in(ad1848->regs[0], line[c * 2], aux1[c * 2], m, ad1848->buffer[c * 2] + mix_l);
                        adc[c * 2 + 1] =
                                ad1848_adc_in(ad1848->regs[1], line[c * 2 + 1], aux1[c * 2 + 1], m, ad1848->buffer[c * 2 + 1] + mix_r);
                }
        }
        if (ad1848->capture)
                audio_capture_write(&ad1848->capture_buf, adc, len, ad1848->freq);
}

void ad1848_init(ad1848_t *ad1848, int type) {
        int c;
        double attenuation;

        ad1848->type = type;
        ad1848->enable = 0;

        ad1848->status = 0xcc;
        ad1848->index = ad1848->trd = 0;
        ad1848->mce = 0x40;

        ad1848->regs[0] = ad1848->regs[1] = 0;
        ad1848->regs[2] = ad1848->regs[3] = 0x80; // AZT2316A Line-in
        ad1848->regs[4] = ad1848->regs[5] = 0x80;
        ad1848->regs[6] = ad1848->regs[7] = 0x80; // AZT2316A Master?
        ad1848->regs[8] = 0;
        ad1848->regs[9] = 0x08;
        ad1848->regs[10] = ad1848->regs[11] = 0;
        if (ad1848->type == AD1848_TYPE_CS4248 || ad1848->type == AD1848_TYPE_CS4231)
                ad1848->regs[12] = 0x8a;
        else
                ad1848->regs[12] = 0xa;
        ad1848->regs[13] = 0;
        ad1848->regs[14] = ad1848->regs[15] = 0;

        if (ad1848->type == AD1848_TYPE_CS4231) {
                ad1848->regs[0x12] = ad1848->regs[0x13] = 0x80; // AZT2316A CD
                ad1848->regs[0x1A] = 0x80;                      // AZT2316A Mic
        }

        ad1848->out_l = 0;
        ad1848->out_r = 0;
        ad1848->capture = 0;
        ad1848->count_c = 0;
        audio_capture_reset(&ad1848->capture_buf);

        for (c = 0; c < 64; c++) {
                attenuation = 0.0;
                if (c & 0x01)
                        attenuation -= 1.5;
                if (c & 0x02)
                        attenuation -= 3.0;
                if (c & 0x04)
                        attenuation -= 6.0;
                if (c & 0x08)
                        attenuation -= 12.0;
                if (c & 0x10)
                        attenuation -= 24.0;
                if (c & 0x20)
                        attenuation -= 48.0;

                attenuation = pow(10, attenuation / 10);

                ad1848_vols_6bits[c] = (int)(attenuation * 65536);
                //                pclog("ad1848_vols_6bits %i = %f %i\n", c, attenuation, ad1848_vols_6bits[c]);
        }
        for (c = 0; c < 32; c++) {
                attenuation = 12.0;
                if (c & 0x01)
                        attenuation -= 1.5;
                if (c & 0x02)
                        attenuation -= 3.0;
                if (c & 0x04)
                        attenuation -= 6.0;
                if (c & 0x08)
                        attenuation -= 12.0;
                if (c & 0x10)
                        attenuation -= 24.0;

                attenuation = pow(10, attenuation / 10);

                ad1848_vols_5bits_aux_gain[c] = (int)(attenuation * 65536);
                //                pclog("ad1848_vols_5bits_aux_gain %i = %f %i\n", c, attenuation, ad1848_vols_5bits_aux_gain[c]);
        }

        for (c = 0; c < 16; c++) {
                ad1848_vols_adc_gain[c] = (int)(pow(10, (1.5 * c) / 20) * 65536);
                ad1848_vols_mono_atten[c] = (int)(pow(10, (-3.0 * c) / 20) * 65536);
        }

        timer_add(&ad1848->timer, ad1848_poll, ad1848, 0);
}
