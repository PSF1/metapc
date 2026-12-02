/*Stand-in for 86Box's device.h (see ../../README.md).*/
#ifndef TEST_86BOX_DEVICE_H
#define TEST_86BOX_DEVICE_H
#include <stdint.h>
typedef struct device_t {
        const char *name;
        const char *internal_name;
        uint32_t flags;
        uintptr_t local;
        void *(*init)(const struct device_t *);
        void (*close)(void *priv);
        void (*reset)(void *priv);
        int (*available)(void);
        void (*speed_changed)(void *priv);
        void (*force_redraw)(void *priv);
        const void *config;
} device_t;
void *device_add(const device_t *d);
#endif
