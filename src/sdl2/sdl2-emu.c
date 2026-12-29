#include <SDL2/SDL.h>

#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <math.h>
#include "ibm.h"
#include "device.h"
#include "cassette.h"
#include "cdrom-ioctl.h"
#include "cdrom-image.h"
#include "config.h"
#include "video.h"
#include "cpu.h"
#include "ide.h"
#include "hdd.h"
#include "model.h"
#include "mouse.h"
#include "nvr.h"
#include "lpt.h"
#include "plat-joystick.h"
#include "gameport.h"
#include "plat-midi.h"
#include "scsi_zip.h"
#include "sound.h"
#include "thread.h"
#include "disc.h"
#include "disc_img.h"
#include "mem.h"
#include "rom.h"
#include "rom_probe.h"
#include "paths.h"
#include "nethandler.h"

#include "sdl2-video.h"
#include "sdl2-emu.h"
#include "sdl2-host.h"
#include "sdl2-display.h"
#include "fs-utils.h"

#include "plugin.h"
#include "pic.h"
#include "mcp.h"

uint64_t timer_freq;

int gfx_present[GFX_MAX];

SDL_mutex *ghMutex;
SDL_mutex *mainMutex;
SDL_cond *mainCond;

SDL_Thread *mainthreadh = NULL;

SDL_TimerID onesectimer;

int running = 0;

int drawits = 0;

int romspresent[ROM_MAX];
extern int config_machine_locked; /* pc.c */
int quited = 0;

SDL_Rect oldclip;

emulation_state_t emulation_state = EMULATION_STOPPED;
int pauseEmulation = 0;

int window_doreset = 0;
int window_dosetresize = 0;
int renderer_doreset = 0;
int window_dofullscreen = 0;
int window_dowindowed = 0;
int window_doremember = 0;
int window_doinputgrab = 0;
int window_doinputrelease = 0;
int window_dotogglefullscreen = 0;

int video_scale = 1;

int video_width = 640;
int video_height = 480;

extern void sdl_set_window_title(const char *title);

char screenshot_format[10];
int screenshot_flash = 1;
int take_screenshot = 0;

void updatewindowsize(int x, int y) {
        if (video_width == x && video_height == y) {
                return;
        }
        video_width = x;
        video_height = y;

        display_resize(x, y);
}

unsigned int get_ticks() { return SDL_GetTicks(); }

void delay_ms(unsigned int ms) { SDL_Delay(ms); }

void startblit() { SDL_LockMutex(ghMutex); }

void endblit() { SDL_UnlockMutex(ghMutex); }

/* See sdl2-emu.h. Pausing alone did not keep the emulation thread off the machine: while
   paused it still answers MCP calls, which could read RAM a hard reset had just freed. Made
   once, before the first emulation thread, and kept: a thread left running after a stop
   (stop_emulation() waits 10 s at most) may still use it. */
static SDL_mutex *machine_lock = NULL;
static SDL_atomic_t machine_lock_waiters;

void emulation_lock(void) {
        if (!machine_lock)
                return;
        SDL_AtomicIncRef(&machine_lock_waiters);
        SDL_LockMutex(machine_lock);
        SDL_AtomicDecRef(&machine_lock_waiters);
}

void emulation_unlock(void) {
        if (machine_lock)
                SDL_UnlockMutex(machine_lock);
}

void enter_fullscreen() { window_dofullscreen = window_doinputgrab = 1; }

void leave_fullscreen() { window_dowindowed = window_doinputrelease = 1; }

void toggle_fullscreen() { window_dotogglefullscreen = 1; }

uint64_t main_time;

int mainthread(void *param) {
        SDL_SetThreadPriority(SDL_THREAD_PRIORITY_HIGH);
        thread_prefer_performance(); /*the BSP runs here, the APs wait for it each period*/

        int frames = 0;
        uint32_t old_time, new_time;
        /*For testing: PCEM_AUTO_SCREENSHOT=N takes a screenshot every N
          seconds of emulated time, so a run can be followed without
          watching the screen.*/
        const char *auto_shot = getenv("PCEM_AUTO_SCREENSHOT");
        int auto_shot_period = auto_shot ? atoi(auto_shot) * 100 : 0; /*in runpc() calls, 10 ms each*/
        int auto_shot_count = 0;

        drawits = 0;
        old_time = SDL_GetTicks();
        running = 1;
        while (running) {
                /* Each runpc() emulates 10 ms of guest time; drawits holds the guest time owed, in ms.
                   A speed multiplier of N earns N ms of guest time per real ms. */
                int speed = emu_speed_effective();

                new_time = SDL_GetTicks();
                if (speed == EMU_SPEED_UNLIMITED)
                        drawits = 10;
                else
                        drawits += (int)(new_time - old_time) * speed;
                old_time = new_time;

                int ran = 0;

                SDL_LockMutex(machine_lock);
                mcp_emu_poll();
                if (drawits > 0 && !pauseEmulation) {
                        uint64_t start_time = timer_read();
                        uint64_t end_time;
                        ran = 1;
                        drawits -= 10;
                        /* Host can't keep up: drop the backlog rather than trying to catch up. */
                        if (drawits > 50 * (speed > 1 ? speed : 1))
                                drawits = 0;
                        runpc();
                        mcp_emu_tick();
                        if (auto_shot_period > 0 && ++auto_shot_count >= auto_shot_period) {
                                auto_shot_count = 0;
                                take_screenshot = 1;
                        }
                        frames++;
                        if (frames >= 200 && nvr_dosave) {
                                frames = 0;
                                nvr_dosave = 0;
                                savenvr();
                        }
                        end_time = timer_read();
                        main_time += end_time - start_time;
                }
                SDL_UnlockMutex(machine_lock);
                /* Mutexes are not fair: at unlimited speed this thread would take the lock again
                   at once, and a reset from the interface could wait for ever. With nothing to run,
                   an MCP-driven machine waits for the next call instead (mcp_emu_idle()). */
                if (SDL_AtomicGet(&machine_lock_waiters))
                        SDL_Delay(1);
                else if (!ran && !mcp_emu_idle(1))
                        SDL_Delay(1);
        }

        mcp_emu_thread_exit();
        SDL_LockMutex(mainMutex);
        SDL_CondSignal(mainCond);
        SDL_UnlockMutex(mainMutex);

        return TRUE;
}

void stop_emulation_now(void) {
        /*Deduct a sufficiently large number of cycles that no instructions will
          run before the main thread is terminated*/
        cycles -= 99999999;
        if (sdl_host_get()->request_stop_now)
                sdl_host_get()->request_stop_now();
        else
                display_end();
}

void set_window_title(const char *s) { sdl_set_window_title(s); }

float flash_func(float x) { return 1 - pow(x, 4); }

float flash_failed_func(float x) { return fabs(sin(x * 3.1415926 * 2)); }

void screenshot_taken(unsigned char *rgb, int width, int height) {
        char name[512];
        char date[128];
        strcpy(name, "Screenshot from ");
        sdl_host_date_format(date, sizeof(date), "%Y-%m-%d %H-%M-%S");
        strcat(name, date);
        if (sdl_host_image_save(screenshots_path, name, screenshot_format, rgb, width, height)) {
                pclog("Screenshot saved\n");
                if (screenshot_flash)
                        color_flash(flash_func, 500, 0xff, 0xff, 0xff, 0xff);
        } else {
                pclog("Screenshot was not saved\n");
                if (screenshot_flash)
                        color_flash(flash_failed_func, 500, 0xff, 0, 0, 0xff);
        }
}

uint64_t timer_read() { return SDL_GetPerformanceCounter(); }

Uint32 timer_onesec(Uint32 interval, void *param) {
        onesec();
        return interval;
}

void sdl_loadconfig() {
        /* A new machine starts with a resizable 4:3 screen. */
        vid_resize = config_get_int(CFG_MACHINE, NULL, "vid_resize", 1);
        video_fullscreen_scale = config_get_int(CFG_MACHINE, NULL, "video_fullscreen_scale", FULLSCR_SCALE_43);
        video_fullscreen_first = config_get_int(CFG_MACHINE, NULL, "video_fullscreen_first", 1);

        strcpy(screenshot_format, config_get_string(CFG_MACHINE, "SDL2", "screenshot_format", IMAGE_PNG));
        screenshot_flash = config_get_int(CFG_MACHINE, "SDL2", "screenshot_flash", 1);

        custom_resolution_width = config_get_int(CFG_MACHINE, "SDL2", "custom_width", custom_resolution_width);
        custom_resolution_height = config_get_int(CFG_MACHINE, "SDL2", "custom_height", custom_resolution_height);

        video_fullscreen = config_get_int(CFG_MACHINE, "SDL2", "fullscreen", video_fullscreen);
        video_fullscreen_mode = config_get_int(CFG_MACHINE, "SDL2", "fullscreen_mode", video_fullscreen_mode);
        video_scale = config_get_int(CFG_MACHINE, "SDL2", "scale", video_scale);
        video_scale_mode = config_get_int(CFG_MACHINE, "SDL2", "scale_mode", video_scale_mode);
        video_vsync = config_get_int(CFG_MACHINE, "SDL2", "vsync", video_vsync);
        video_focus_dim = config_get_int(CFG_MACHINE, "SDL2", "focus_dim", video_focus_dim);
        video_alternative_update_lock =
                config_get_int(CFG_MACHINE, "SDL2", "alternative_update_lock", video_alternative_update_lock);
        requested_render_driver =
                sdl_get_render_driver_by_name(config_get_string(CFG_MACHINE, "SDL2", "render_driver", ""), RENDERER_SOFTWARE);

        gl3_input_scale = config_get_float(CFG_MACHINE, "GL3", "input_scale", gl3_input_scale);
        gl3_input_stretch = config_get_int(CFG_MACHINE, "GL3", "input_stretch", gl3_input_stretch);
        gl3_shader_refresh_rate = config_get_float(CFG_MACHINE, "GL3", "shader_refresh_rate", gl3_shader_refresh_rate);

        memset(&gl3_shader_file, 0, sizeof(gl3_shader_file));
        int num_shaders = config_get_int(CFG_MACHINE, "GL3 Shaders", "shaders", 0);
        char s[20];
        int i;
        for (i = 0; i < num_shaders; ++i) {
                sprintf(s, "shader%d", i);
                strncpy(gl3_shader_file[i], config_get_string(CFG_MACHINE, "GL3 Shaders", s, ""), 511);
                gl3_shader_file[i][511] = 0;
        }
}

void sdl_saveconfig() {
        config_set_int(CFG_MACHINE, NULL, "vid_resize", vid_resize);
        config_set_int(CFG_MACHINE, NULL, "video_fullscreen_scale", video_fullscreen_scale);
        config_set_int(CFG_MACHINE, NULL, "video_fullscreen_first", video_fullscreen_first);

        config_set_string(CFG_MACHINE, "SDL2", "screenshot_format", screenshot_format);
        config_set_int(CFG_MACHINE, "SDL2", "screenshot_flash", screenshot_flash);

        config_set_int(CFG_MACHINE, "SDL2", "custom_width", custom_resolution_width);
        config_set_int(CFG_MACHINE, "SDL2", "custom_height", custom_resolution_height);

        config_set_int(CFG_MACHINE, "SDL2", "fullscreen", video_fullscreen);
        config_set_int(CFG_MACHINE, "SDL2", "fullscreen_mode", video_fullscreen_mode);
        config_set_int(CFG_MACHINE, "SDL2", "scale", video_scale);
        config_set_int(CFG_MACHINE, "SDL2", "scale_mode", video_scale_mode);
        config_set_int(CFG_MACHINE, "SDL2", "vsync", video_vsync);
        config_set_int(CFG_MACHINE, "SDL2", "focus_dim", video_focus_dim);
        config_set_int(CFG_MACHINE, "SDL2", "alternative_update_lock", video_alternative_update_lock);
        config_set_string(CFG_MACHINE, "SDL2", "render_driver", (char *)requested_render_driver.sdl_id);

        config_set_float(CFG_MACHINE, "GL3", "input_scale", gl3_input_scale);
        config_set_int(CFG_MACHINE, "GL3", "input_stretch", gl3_input_stretch);
        config_set_float(CFG_MACHINE, "GL3", "shader_refresh_rate", gl3_shader_refresh_rate);

        char s[20];
        int i;
        for (i = 0; i < 20; ++i) {
                sprintf(s, "shader%d", i);
                if (strlen(gl3_shader_file[i]))
                        config_set_string(CFG_MACHINE, "GL3 Shaders", s, gl3_shader_file[i]);
                else
                        break;
        }
        config_set_int(CFG_MACHINE, "GL3 Shaders", "shaders", i);
}

void sdl_onconfigloaded() {
        if (sdl_host_get()->config_loaded)
                sdl_host_get()->config_loaded();

        /* create directories */
        if (!pcem_dir_exists(pcem_path))
                pcem_create_directory(pcem_path);
        if (!pcem_dir_exists(configs_path))
                pcem_create_directory(configs_path);
        if (!pcem_dir_exists(nvr_path))
                pcem_create_directory(nvr_path);
        if (!pcem_dir_exists(logs_path))
                pcem_create_directory(logs_path);
        if (!pcem_dir_exists(screenshots_path))
                pcem_create_directory(screenshots_path);
}

int pc_main(int argc, char **argv) {
        // Expose some functions to libpcem-plugin-api without moving them over to
        // the plugin api proper
        _savenvr = savenvr;
        _dumppic = dumppic;
        _dumpregs = dumpregs;
        _sound_speed_changed = sound_speed_changed;

        /* --data-dir must be known before the paths are set up. */
        const char *list_roms = NULL, *probe_roms = NULL;
        for (int c = 1; c + 1 < argc; c++) {
                if (!strcasecmp(argv[c], "--data-dir"))
                        set_pcem_path_override(argv[c + 1]);
                else if (!strcasecmp(argv[c], "--list-roms"))
                        list_roms = argv[c + 1];
                else if (!strcasecmp(argv[c], "--probe-roms"))
                        probe_roms = argv[c + 1];
        }
        /* --list-roms file: sets the machine up as when it starts, writes the ROM files it opened to file
           and quits, without running it. Used to put a machine's ROMs into a .metapc file. */
        if (list_roms)
                rom_record_start();
        /* --probe-roms file: the same, but without the machine's ROM files: finds out which ones it needs
           and what each holds (see rom_probe.h). */
        if (probe_roms && rom_probe_start(probe_roms)) {
                fprintf(stderr, "Cannot write next to %s\n", probe_roms);
                exit(1);
        }

        paths_init();

        init_plugin_engine();
        model_init_builtin();
        video_init_builtin();
        lpt_init_builtin();
        sound_init_builtin();
        hdd_controller_init_builtin();
        mouse_init_builtin();
        joystick_init_builtin();
#ifdef USE_NETWORKING
        network_card_init_builtin();
#endif

        add_config_callback(sdl_loadconfig, sdl_saveconfig, sdl_onconfigloaded);

        initpc(argc, argv);
        pclog("Startup: resetting the machine\n");
        resetpchard();
        if (list_roms) {
                int ok = rom_record_write(list_roms);
                pclog("ROM files listed in %s\n", list_roms);
                exit(ok ? 0 : 1);
        }
        if (probe_roms) {
                int ok = rom_probe_finish() == 0;
                pclog("ROM probe written to %s\n", probe_roms);
                exit(ok ? 0 : 1);
        }

        pclog("Startup: initialising sound\n");
        sound_init();

        pclog("Startup: initialising the display\n");
        if (!sdl_host_get()->defer_display_init)
                display_init();
        sdl_video_init();
        joystick_init();
        pclog("Startup: core initialised\n");
        mcp_start();

        return TRUE;
}

int emulator_check_roms(void) {
        int c, d;

        readflash = 0;

        d = romset;
        for (c = 0; c < ROM_MAX; c++) {
                romset = c;
                romspresent[c] = loadbios();
                pclog("romset %i - %i\n", c, romspresent[c]);
        }

        for (c = 0; c < ROM_MAX; c++) {
                if (romspresent[c])
                        break;
        }
        if (c == ROM_MAX) {
                sdl_host_message("MetaPC fatal error", "No ROMs present!\nYou must have at least one romset to use MetaPC.");
                return 0;
        }

        romset = d;
        for (c = 0; c < GFX_MAX; c++)
                gfx_present[c] = video_card_available(video_old_to_new(c));

        return TRUE;
}

int resume_emulation() {
        if (emulation_state == EMULATION_PAUSED) {
                emulation_state = EMULATION_RUNNING;
                pauseEmulation = 0;
                if (sdl_host_get()->emulation_resumed)
                        sdl_host_get()->emulation_resumed();
                return TRUE;
        }
        return FALSE;
}

int start_emulation(void *params) {
        if (resume_emulation())
                return TRUE;
        int c;
        pclog("Starting emulation...\n");
        loadconfig(NULL);

        /* A BIOS the machine needs is missing: the user may start it with another motherboard or video card for this
           session only. The machine's configuration is never changed for it (config_machine_locked). */
        pclog("Start: loading the BIOS (romset %d)\n", romset);
        if (!loadbios()) {
                char message[1024];
                char wanted[256];

                pclog("Start: the BIOS for romset %d is not available\n", romset);
                snprintf(wanted, sizeof(wanted), "%s", model_getname());
                for (c = 0; c < ROM_MAX; c++)
                        if (romspresent[c])
                                break;
                if (c == ROM_MAX) {
                        config_machine_locked = 1;
                        sdl_host_message("MetaPC", "The BIOS of this machine's motherboard (%s) was not found, and there "
                                                   "is no other motherboard to start with.", wanted);
                        return FALSE;
                }
                romset = c;
                model = model_getmodel(romset);
                snprintf(message, sizeof(message),
                         "The BIOS of this machine's motherboard (%s) was not found.\n\n"
                         "Start it with %s instead, for this session only? The machine's configuration is not changed.",
                         wanted, model_getname());
                if (!sdl_host_ask("MetaPC", message, "Start with it", "Do not start")) {
                        pclog("Start: not started\n");
                        config_machine_locked = 1;
                        return FALSE;
                }
                config_machine_locked = 1;
        }

        if (!video_card_available(video_old_to_new(gfxcard))) {
                char message[1024];
                char wanted[256];

                pclog("Start: the BIOS for video card %d is not available\n", gfxcard);
                snprintf(wanted, sizeof(wanted), "%s", video_card_getname(video_old_to_new(gfxcard)));
                for (c = GFX_MAX - 1; c >= 0; c--)
                        if (gfx_present[c])
                                break;
                if (c < 0) {
                        sdl_host_message("MetaPC", "The BIOS of this machine's video card (%s) was not found, and there is "
                                                   "no other video card to start with.", wanted);
                        config_machine_locked = 1;
                        return FALSE;
                }
                gfxcard = c;
                snprintf(message, sizeof(message),
                         "The BIOS of this machine's video card (%s) was not found.\n\n"
                         "Start it with %s instead, for this session only? The machine's configuration is not changed.",
                         wanted, video_card_getname(video_old_to_new(gfxcard)));
                if (!sdl_host_ask("MetaPC", message, "Start with it", "Do not start")) {
                        pclog("Start: not started\n");
                        config_machine_locked = 1;
                        return FALSE;
                }
                config_machine_locked = 1;
        }

        emulation_state = EMULATION_RUNNING;
        pauseEmulation = 0;

        ghMutex = SDL_CreateMutex();
        mainMutex = SDL_CreateMutex();
        mainCond = SDL_CreateCond();
        if (!machine_lock)
                machine_lock = SDL_CreateMutex();

        loadbios();
        pclog("Start: resetting the machine (romset %d, video card %d)\n", romset, gfxcard);
        resetpchard();
        pclog("Start: initialising MIDI\n");
        midi_init();

        pclog("Start: opening the display\n");
        display_start(params);
        pclog("Start: starting the emulation thread\n");
        mainthreadh = SDL_CreateThread(mainthread, "Main Thread", NULL);

        onesectimer = SDL_AddTimer(1000, timer_onesec, NULL);

        updatewindowsize(640, 480);

        timer_freq = SDL_GetPerformanceFrequency();

        if (sdl_host_get()->emulation_started)
                sdl_host_get()->emulation_started();
        pclog("Start: emulation started\n");

        return TRUE;
}

int pause_emulation() {
        pclog("Emulation paused.\n");
        emulation_state = EMULATION_PAUSED;
        pauseEmulation = 1;
        if (sdl_host_get()->emulation_paused)
                sdl_host_get()->emulation_paused();
        return TRUE;
}

int stop_emulation() {
        /* Two stop requests can both arrive (an MCP client's stop tool, then its stdin closing): the
           second finds the machine stopped, and its mutex, condition and devices already freed. */
        if (emulation_state == EMULATION_STOPPED)
                return TRUE;
        emulation_state = EMULATION_STOPPED;
        pclog("Stopping emulation...\n");
        SDL_LockMutex(mainMutex);
        running = 0;
        SDL_CondWaitTimeout(mainCond, mainMutex, 10 * 1000);
        SDL_UnlockMutex(mainMutex);

        SDL_DestroyCond(mainCond);
        SDL_DestroyMutex(mainMutex);

        startblit();
        display_stop();

#if SDL_VERSION_ATLEAST(2, 0, 2)
        SDL_DetachThread(mainthreadh);
#endif
        mainthreadh = NULL;
        SDL_RemoveTimer(onesectimer);
        savenvr();
        saveconfig(NULL);

        endblit();
        SDL_DestroyMutex(ghMutex);

        /* While the memory is still mapped: it reads what the CPU sees, through the guest's page
           tables if paging is on. */
        dumpregs();

        /* Empty the mapping list first; see resetpchard(). */
        mem_mapping_clear();
        device_close_all();
        midi_close();

        pclog("Emulation stopped.\n");

        if (sdl_host_get()->emulation_stopped)
                sdl_host_get()->emulation_stopped();

        return TRUE;
}

void reset_emulation() {
        pause_emulation();
        emulation_lock();
        resetpchard();
        emulation_unlock();
        resume_emulation();
}

int emulator_shutdown(void) {
        pclog("Shutting down...\n");
        closepc();
        display_close();
        sdl_video_close();

        printf("Shut down successfully!\n");
        return TRUE;
}

void atapi_close(void) {
        switch (cdrom_drive) {
        case CDROM_IMAGE:
                image_close();
                break;
        default:
                ioctl_close();
                break;
        }
}
