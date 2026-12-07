#include <SDL2/SDL.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "sdl2-host.h"
#include "mcp.h"

static const sdl_host_t default_host = {0};
static const sdl_host_t *current_host = &default_host;

void sdl_host_set(const sdl_host_t *host) { current_host = host ? host : &default_host; }

const sdl_host_t *sdl_host_get(void) { return current_host; }

void sdl_host_message(const char *title, const char *format, ...) {
        char message[2048];
        va_list ap;

        va_start(ap, format);
        vsnprintf(message, sizeof(message), format, ap);
        va_end(ap);

        /* Driven by an MCP client, maybe with no one at the desktop: a message box would hold the
           machine until someone closes it. */
        if (mcp_active()) {
                fprintf(stderr, "%s: %s\n", title, message);
                return;
        }
        if (current_host->message) {
                current_host->message(title, message);
                return;
        }
        fprintf(stderr, "%s: %s\n", title, message);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, message, NULL);
}

int sdl_host_ask(const char *title, const char *message, const char *yes, const char *no) {
        SDL_MessageBoxButtonData buttons[2];
        SDL_MessageBoxData box;
        int answer = 0;

        if (mcp_active()) {
                fprintf(stderr, "%s: %s (%s)\n", title, message, yes);
                return 1;
        }
        if (current_host->ask)
                return current_host->ask(title, message, yes, no);

        memset(buttons, 0, sizeof(buttons));
        buttons[0].flags = SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT;
        buttons[0].buttonid = 1;
        buttons[0].text = yes;
        buttons[1].flags = SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT;
        buttons[1].buttonid = 0;
        buttons[1].text = no;
        memset(&box, 0, sizeof(box));
        box.flags = SDL_MESSAGEBOX_WARNING;
        box.title = title;
        box.message = message;
        box.numbuttons = 2;
        box.buttons = buttons;
        if (SDL_ShowMessageBox(&box, &answer) < 0)
                return 0;
        return answer == 1;
}

void sdl_host_ui_call(SDL_HOST_CALLBACK callback, void *data) {
        if (current_host->ui_call)
                current_host->ui_call(callback, data);
        else
                callback(data);
}

int sdl_host_image_save(const char *path, const char *name, const char *format, unsigned char *rgb, int width, int height) {
        char fn[1024];
        SDL_Surface *surface;
        size_t len;
        int res;

        if (current_host->image_save)
                return current_host->image_save(path, name, format, rgb, width, height);

        len = strlen(path);
        snprintf(fn, sizeof(fn), "%s%s%s.bmp", path, (len && (path[len - 1] == '/' || path[len - 1] == '\\')) ? "" : "/", name);
        surface = SDL_CreateRGBSurfaceWithFormatFrom(rgb, width, height, 24, width * 3, SDL_PIXELFORMAT_RGB24);
        if (!surface)
                return 0;
        res = SDL_SaveBMP(surface, fn) == 0;
        SDL_FreeSurface(surface);
        return res;
}

unsigned char *sdl_host_image_load(const char *path, int *width, int *height) {
        SDL_Surface *surface, *converted;
        unsigned char *data;
        int y;

        if (current_host->image_load)
                return current_host->image_load(path, width, height);

        surface = SDL_LoadBMP(path);
        if (!surface)
                return NULL;
        converted = SDL_ConvertSurfaceFormat(surface, SDL_PIXELFORMAT_RGBA32, 0);
        SDL_FreeSurface(surface);
        if (!converted)
                return NULL;

        data = malloc(converted->w * converted->h * 4);
        if (data) {
                SDL_LockSurface(converted);
                for (y = 0; y < converted->h; y++)
                        memcpy(data + y * converted->w * 4, (unsigned char *)converted->pixels + y * converted->pitch,
                               converted->w * 4);
                SDL_UnlockSurface(converted);
                *width = converted->w;
                *height = converted->h;
        }
        SDL_FreeSurface(converted);
        return data;
}

void sdl_host_date_format(char *s, int size, const char *format) {
        time_t now = time(NULL);
        struct tm *tm = localtime(&now);

        if (!tm || !strftime(s, size, format, tm))
                s[0] = 0;
}
