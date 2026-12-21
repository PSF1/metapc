#define USE_OPENAL
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#ifdef USE_OPENAL
#ifdef __APPLE__
#define OPENAL_DEPRECATED
#include <OpenAL/al.h>
#include <OpenAL/alc.h>
#else
#include <AL/al.h>
#include <AL/alc.h>
#endif
#endif
#include "ibm.h"
#include "sound.h"

FILE *allog;
#ifdef USE_OPENAL
ALuint buffers[4];       // front and back buffers
static ALuint source[1]; // audio source
static ALCdevice *al_device;
static ALCcontext *al_context;
#ifndef ALC_CONNECTED
#define ALC_CONNECTED 0x313 /*ALC_EXT_disconnect*/
#endif
/*How often, in buffers given to OpenAL, to check that the output device is still there (about once a second)*/
#define AL_CHECK_EVERY 20
static int al_check_count;
static int al_lost;
#endif
#define FREQ 48000

int sound_buf_len_al = 48000 / 20;

void closeal();
void inital();
ALvoid alutInit(ALint *argc, ALbyte **argv) {
        al_device = alcOpenDevice((void *)"");
        if (!al_device)
                return;
        al_context = alcCreateContext(al_device, NULL);
        if (!al_context) {
                alcCloseDevice(al_device);
                al_device = NULL;
                return;
        }
        alcMakeContextCurrent(al_context);
}

ALvoid alutExit(ALvoid) {
        alcMakeContextCurrent(NULL);
        if (al_context)
                alcDestroyContext(al_context);
        if (al_device)
                alcCloseDevice(al_device);
        al_context = NULL;
        al_device = NULL;
}

/*The output device can go away while MetaPC runs: Windows invalidates it when the session is locked, headphones
  are unplugged, the default device changes. OpenAL then plays nothing on it for good, so it is opened again.*/
static int al_device_gone(void) {
        ALCint connected = ALC_TRUE;

        if (!al_device)
                return 1;
        if (!alcIsExtensionPresent(al_device, "ALC_EXT_disconnect"))
                return 0;
        alcGetIntegerv(al_device, ALC_CONNECTED, 1, &connected);
        return connected != ALC_TRUE;
}

static void al_reopen_if_gone(void) {
        if (++al_check_count < AL_CHECK_EVERY)
                return;
        al_check_count = 0;
        if (!al_device_gone())
                return;
        if (!al_lost)
                pclog("Sound: the audio output device was lost, opening it again\n");
        alutExit();
        alutInit(0, 0);
        if (al_device) {
                inital();
                if (al_lost)
                        pclog("Sound: audio output device back\n");
                al_lost = 0;
        } else {
                al_lost = 1; /*No device yet (the session may still be locked): try again later*/
        }
}
void initalmain(int argc, char *argv[]) {
#ifdef USE_OPENAL
        alutInit(0, 0);
        //        printf("AlutInit\n");
        atexit(closeal);
//        printf("AlutInit\n");
#endif
}

void closeal() {
#ifdef USE_OPENAL
        alutExit();
#endif
}

void check() {
#ifdef USE_OPENAL
        ALenum error;
        if ((error = alGetError()) != AL_NO_ERROR) {
                //                printf("Error : %08X\n", error);
                //                exit(-1);
        }
#endif
}

void inital() {
#ifdef USE_OPENAL
        int c;
        int16_t buf[MAXSOUNDBUFLEN * 2];

        if (!al_device)
                return;

        assert(sound_buf_len_al <= MAXSOUNDBUFLEN);

        //        printf("1\n");
        check();

        //        printf("2\n");
        alGenBuffers(4, buffers);
        check();

        //        printf("3\n");
        alGenSources(1, source);
        check();

        //        printf("4\n");
        alSource3f(source[0], AL_POSITION, 0.0, 0.0, 0.0);
        alSource3f(source[0], AL_VELOCITY, 0.0, 0.0, 0.0);
        alSource3f(source[0], AL_DIRECTION, 0.0, 0.0, 0.0);
        alSourcef(source[0], AL_ROLLOFF_FACTOR, 0.0);
        alSourcei(source[0], AL_SOURCE_RELATIVE, AL_TRUE);
        check();

        memset(buf, 0, sound_buf_len_al * 4);

        //        printf("5\n");
        for (c = 0; c < 4; c++) {
                alBufferData(buffers[c], AL_FORMAT_STEREO16, buf, sound_buf_len_al * 2 * 2, FREQ);
        }

        alSourceQueueBuffers(source[0], 4, buffers);
        check();
        //        printf("6 %08X\n",source);
        alSourcePlay(source[0]);
        check();
//        printf("InitAL!!! %08X\n",source);
#endif
}

void givealbuffer(int32_t *buf) {
#ifdef USE_OPENAL
        int16_t buf16[MAXSOUNDBUFLEN * 2];
        int processed;
        int state;

        assert(sound_buf_len_al <= MAXSOUNDBUFLEN);

        al_reopen_if_gone();
        if (!al_device)
                return;

        //        printf("Start\n");
        check();

        //        printf("GiveALBuffer %08X\n",source);

        alGetSourcei(source[0], AL_SOURCE_STATE, &state);

        check();

        if (state == 0x1014) {
                alSourcePlay(source[0]);
                //                printf("Resetting sound\n");
        }
        //        printf("State - %i %08X\n",state,state);
        alGetSourcei(source[0], AL_BUFFERS_PROCESSED, &processed);

        //        printf("P ");
        check();
        //        printf("Processed - %i\n",processed);

        if (processed >= 1) {
                int c;
                ALuint buffer;
                double gain = pow(10.0, (double)sound_gain / 20.0) * sound_volume / 100.0;

                alListenerf(AL_GAIN, gain);

                alSourceUnqueueBuffers(source[0], 1, &buffer);
                //                printf("U ");
                check();

                for (c = 0; c < sound_buf_len_al * 2; c++) {
                        if (buf[c] < -32768)
                                buf16[c] = -32768;
                        else if (buf[c] > 32767)
                                buf16[c] = 32767;
                        else
                                buf16[c] = buf[c];
                }
                //                for (c=0;c<sound_buf_len_al*2;c++) buf[c]^=0x8000;
                alBufferData(buffer, AL_FORMAT_STEREO16, buf16, sound_buf_len_al * 2 * 2, FREQ);
                //                printf("B ");
                check();

                alSourceQueueBuffers(source[0], 1, &buffer);
                //                printf("Q ");
                check();

                //                printf("\n");

                //                if (!allog) allog=fopen("al.pcm","wb");
                //                fwrite(buf,sound_buf_len_al*2,1,allog);
        }
//        printf("\n");
#endif
}
