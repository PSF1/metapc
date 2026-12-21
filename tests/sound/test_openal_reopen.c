/* Host audio output (src/sound/soundopenal.c): when the output device goes
   away while MetaPC runs (Windows invalidates it when the session is locked,
   headphones are unplugged, the default device changes), OpenAL plays
   nothing on it for good. MetaPC must notice and open the device again, also
   when no device is there for a while, and the sound must reach the new one.

   OpenAL is replaced here by a fake one whose device can be pulled out. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <AL/al.h>
#include <AL/alc.h>

#include "ibm.h"
#include "sound.h"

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

/* The rest of the emulator */
int sound_gain = 0;
int sound_volume = 100;
void pclog(const char *format, ...) { (void)format; }

/* ---- A fake OpenAL ---- */
static int dev_tag; /*what a device handle points at*/
static int ctx_tag;
static int device_present = 1; /*a device can be opened*/
static int device_connected;   /*the open device still works*/
static int devices_open, opens, buffers_queued, buffers_played_on_live_device;

ALCdevice *ALC_APIENTRY alcOpenDevice(const ALCchar *name) {
        (void)name;
        if (!device_present)
                return NULL;
        devices_open++;
        opens++;
        device_connected = 1;
        return (ALCdevice *)&dev_tag;
}
ALCboolean ALC_APIENTRY alcCloseDevice(ALCdevice *d) {
        (void)d;
        devices_open--;
        return ALC_TRUE;
}
ALCcontext *ALC_APIENTRY alcCreateContext(ALCdevice *d, const ALCint *a) {
        (void)d;
        (void)a;
        return (ALCcontext *)&ctx_tag;
}
ALCboolean ALC_APIENTRY alcMakeContextCurrent(ALCcontext *c) {
        (void)c;
        return ALC_TRUE;
}
void ALC_APIENTRY alcDestroyContext(ALCcontext *c) { (void)c; }
ALCcontext *ALC_APIENTRY alcGetCurrentContext(void) { return (ALCcontext *)&ctx_tag; }
ALCdevice *ALC_APIENTRY alcGetContextsDevice(ALCcontext *c) {
        (void)c;
        return (ALCdevice *)&dev_tag;
}
ALCboolean ALC_APIENTRY alcIsExtensionPresent(ALCdevice *d, const ALCchar *name) {
        (void)d;
        return !strcmp(name, "ALC_EXT_disconnect");
}
void ALC_APIENTRY alcGetIntegerv(ALCdevice *d, ALCenum p, ALCsizei n, ALCint *v) {
        (void)d;
        (void)n;
        if (p == 0x313 /*ALC_CONNECTED*/)
                *v = device_connected;
}
ALenum AL_APIENTRY alGetError(void) { return AL_NO_ERROR; }
void AL_APIENTRY alGenBuffers(ALsizei n, ALuint *b) {
        int i;
        for (i = 0; i < n; i++)
                b[i] = i + 1;
}
void AL_APIENTRY alGenSources(ALsizei n, ALuint *s) {
        int i;
        for (i = 0; i < n; i++)
                s[i] = 1;
}
void AL_APIENTRY alSource3f(ALuint s, ALenum p, ALfloat a, ALfloat b, ALfloat c) {
        (void)s;
        (void)p;
        (void)a;
        (void)b;
        (void)c;
}
void AL_APIENTRY alSourcef(ALuint s, ALenum p, ALfloat v) {
        (void)s;
        (void)p;
        (void)v;
}
void AL_APIENTRY alSourcei(ALuint s, ALenum p, ALint v) {
        (void)s;
        (void)p;
        (void)v;
}
void AL_APIENTRY alListenerf(ALenum p, ALfloat v) {
        (void)p;
        (void)v;
}
void AL_APIENTRY alBufferData(ALuint b, ALenum f, const ALvoid *d, ALsizei n, ALsizei r) {
        (void)b;
        (void)f;
        (void)d;
        (void)n;
        (void)r;
}
void AL_APIENTRY alSourceQueueBuffers(ALuint s, ALsizei n, const ALuint *b) {
        (void)s;
        (void)b;
        buffers_queued += n;
        if (device_connected)
                buffers_played_on_live_device += n;
}
void AL_APIENTRY alSourceUnqueueBuffers(ALuint s, ALsizei n, ALuint *b) {
        (void)s;
        while (n--)
                *b++ = 1;
}
void AL_APIENTRY alSourcePlay(ALuint s) { (void)s; }
void AL_APIENTRY alGetSourcei(ALuint s, ALenum p, ALint *v) {
        (void)s;
        if (p == AL_BUFFERS_PROCESSED)
                *v = 1; /*the device always wants the next buffer*/
        else if (p == AL_SOURCE_STATE)
                *v = AL_PLAYING;
        else
                *v = 0;
}

void initalmain(int argc, char *argv[]);
void inital();
void givealbuffer(int32_t *buf);

/* Gives OpenAL n buffers; returns how many reached a working device */
static int give(int n) {
        static int32_t buf[MAXSOUNDBUFLEN * 2];
        int before = buffers_played_on_live_device;
        while (n--)
                givealbuffer(buf);
        return buffers_played_on_live_device - before;
}

int main(void) {
        int got;

        initalmain(0, NULL);
        inital();
        CHECK(opens == 1 && devices_open == 1, "start: %d opens, %d devices open", opens, devices_open);
        got = give(100);
        CHECK(got == 100, "start: %d of 100 buffers played", got);

        /* The device is invalidated: within a second or so MetaPC opens it again */
        device_connected = 0;
        give(100);
        CHECK(opens == 2 && devices_open == 1, "device lost: %d opens, %d devices open", opens, devices_open);
        got = give(100);
        CHECK(got == 100, "after reopening: %d of 100 buffers played", got);

        /* Lost, and no device to be had for a while (session locked) ... */
        device_connected = 0;
        device_present = 0;
        give(200);
        CHECK(devices_open == 0, "no device: %d devices open", devices_open);
        /* ... then it is back */
        device_present = 1;
        give(40);
        CHECK(devices_open == 1, "device back: %d devices open", devices_open);
        got = give(100);
        CHECK(got == 100, "device back: %d of 100 buffers played", got);

        /* A device that keeps working is not reopened */
        opens = 0;
        give(500);
        CHECK(opens == 0, "working device opened %d more times", opens);

        if (failures) {
                fprintf(stdout, "%d failure(s)\n", failures);
                return 1;
        }
        fprintf(stdout, "openal-reopen: all passed\n");
        return 0;
}
