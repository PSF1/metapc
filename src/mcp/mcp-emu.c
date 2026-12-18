/*
  MCP server, emulator side: the hooks through which the server (src/mcp/
  mcp-server.cc) drives the machine.

  The server runs on its own threads. Whatever reads or changes the machine
  runs on the emulation thread, between two runpc() slices, so the CPU and the
  devices are never caught halfway: mcp_emu_call() queues a function and the
  emulation thread runs it from mcp_emu_poll(), which mainthread() calls on
  every loop, also while paused.

  Emulated time is counted in runpc() slices (10 ms each, see mainthread()).
  Keys are held and released over slices, so a key press is seen by the
  guest whatever the host speed.
*/
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "config.h"
#include "cpu.h"
#include "x86.h"
#include "x86_flags.h"
#include "mem.h"
#include "model.h"
#include "nvr.h"
#include "disc.h"
#include "ide.h"
#include "ide_atapi.h"
#include "sound.h"
#include "cdrom-image.h"
#include "cdrom-recorder.h"
#include "cdrom-ioctl.h"
#include "cdrom-host.h"
#include "sdl2-emu.h"
#include "sdl2-host.h"
#include "mcp.h"
#include "mcp-emu.h"
#include "tape_deck.h"
#include "gameport.h"
#include "logging-internal.h"
#include "smp.h"
#include "io.h"
#include "timer.h"


uint8_t mcp_key_state[272];
int mcp_mouse_dx, mcp_mouse_dy, mcp_mouse_dz, mcp_mouse_buttons;

static SDL_mutex *call_lock = NULL;
static SDL_cond *call_cond = NULL;
static SDL_mutex *call_serial = NULL;
static mcp_emu_fn pending_fn = NULL;
static void *pending_data = NULL;
static int pending_done = 0;
static volatile int emu_alive = 0;

static volatile uint64_t ticks = 0;
static volatile int64_t pause_at = -1;
static int start_paused = 0;
static SDL_atomic_t stop_requested;

void mcp_emu_init(int paused) {
        if (call_lock)
                return;
        call_lock = SDL_CreateMutex();
        call_cond = SDL_CreateCond();
        call_serial = SDL_CreateMutex();
        start_paused = paused;
}

int mcp_emu_alive(void) { return emu_alive; }

uint64_t mcp_emu_ticks(void) { return ticks; }

int mcp_emu_paused(void) { return pauseEmulation != 0; }

int mcp_emu_call(mcp_emu_fn fn, void *data, int timeout_ms) {
        int ret;
        uint32_t start = SDL_GetTicks();

        if (!call_lock)
                return -1;
        SDL_LockMutex(call_serial);
        SDL_LockMutex(call_lock);
        if (!emu_alive) {
                SDL_UnlockMutex(call_lock);
                SDL_UnlockMutex(call_serial);
                return -1;
        }
        pending_fn = fn;
        pending_data = data;
        pending_done = 0;
        /* Wakes the emulation thread if it waits in mcp_emu_idle(). */
        SDL_CondBroadcast(call_cond);
        while (!pending_done && emu_alive) {
                if ((int)(SDL_GetTicks() - start) >= timeout_ms)
                        break;
                SDL_CondWaitTimeout(call_cond, call_lock, 50);
        }
        /* The emulation thread runs fn holding call_lock, so once we hold it again fn has either run
           or will never run: data on our stack is safe to drop. */
        ret = pending_done ? 0 : emu_alive ? -2 : -1;
        pending_fn = NULL;
        pending_data = NULL;
        SDL_UnlockMutex(call_lock);
        SDL_UnlockMutex(call_serial);
        return ret;
}

/* Pausing and resuming come from two threads: the server's (pause, resume)
   and the emulation thread's (started paused, run_for reaching its end). Each
   sets pauseEmulation at once and queues ui_sync_pause() for the UI thread,
   which owns emulation_state. The UI calls may run in another order than the
   flags were set: a client that saw the flag set to 1 could resume before the
   emulation thread had queued its pause, and that pause, run last, stopped the
   machine for good. So ui_sync_pause() does not carry a request: it applies
   want_paused, the last one made, and the last call queued sees it. */
static volatile int want_paused = 0;

static int ui_sync_pause(void *data) {
        if (want_paused) {
                if (emulation_state == EMULATION_RUNNING)
                        pause_emulation();
        } else if (emulation_state == EMULATION_PAUSED)
                resume_emulation();
        pauseEmulation = want_paused;
        return 0;
}

static void request_pause(int paused) {
        want_paused = paused;
        pauseEmulation = paused; /* at once: a pause lets no slice run after this one */
        sdl_host_ui_call(ui_sync_pause, NULL);
}

static int ui_stop(void *data) {
        stop_emulation_now();
        return 0;
}

void mcp_emu_poll(void) {
        if (!call_lock)
                return;
        if (!emu_alive) {
                emu_alive = 1;
                SDL_AtomicSet(&stop_requested, 0);
                if (start_paused) {
                        start_paused = 0;
                        request_pause(1);
                }
        }
        SDL_LockMutex(call_lock);
        if (pending_fn) {
                pending_fn(pending_data);
                pending_fn = NULL;
                pending_done = 1;
                SDL_CondBroadcast(call_cond);
        }
        SDL_UnlockMutex(call_lock);
}

/* The emulation thread has nothing to run (paused, or ahead of real time):
   it waits for a call instead of sleeping, so a paused machine answers each
   call at once rather than after a sleep (a call took 2 ms on Windows, now
   0.7), which made tests that send thousands of calls slow. */
int mcp_emu_idle(int ms) {
        if (!call_lock || !emu_alive)
                return 0;
        SDL_LockMutex(call_lock);
        if (!pending_fn)
                SDL_CondWaitTimeout(call_cond, call_lock, ms);
        SDL_UnlockMutex(call_lock);
        return 1;
}

void mcp_emu_thread_exit(void) {
        if (!call_lock)
                return;
        SDL_LockMutex(call_lock);
        emu_alive = 0;
        SDL_CondBroadcast(call_cond);
        SDL_UnlockMutex(call_lock);
}

void mcp_emu_pause_at(int64_t tick) { pause_at = tick; }

void mcp_emu_pause(void) {
        pause_at = -1;
        request_pause(1);
}

void mcp_emu_resume(void) { request_pause(0); }

/* A second request would reach the UI while the process exits (the stop tool asks 300 ms after it
   answers; a slow exit, such as a coverage build writing its counters, is still running then) and
   call into a frame already destroyed. */
void mcp_emu_request_stop(void) {
        if (SDL_AtomicCAS(&stop_requested, 0, 1))
                sdl_host_ui_call(ui_stop, NULL);
}

int mcp_emu_stopping(void) { return SDL_AtomicGet(&stop_requested); }

/* ---- Keyboard ---- */

#define KEY_QUEUE_SIZE 4096
static mcp_key_event_t key_queue[KEY_QUEUE_SIZE];
static int key_head = 0, key_count = 0;
static int key_hold = 0; /* slices left before the next event */
static SDL_mutex *key_lock = NULL;

static void key_lock_init(void) {
        if (!key_lock)
                key_lock = SDL_CreateMutex();
}

int mcp_keys_queue(const mcp_key_event_t *events, int n) {
        int i;
        key_lock_init();
        SDL_LockMutex(key_lock);
        if (key_count + n > KEY_QUEUE_SIZE) {
                SDL_UnlockMutex(key_lock);
                return -1;
        }
        for (i = 0; i < n; i++)
                key_queue[(key_head + key_count + i) % KEY_QUEUE_SIZE] = events[i];
        key_count += n;
        SDL_UnlockMutex(key_lock);
        return 0;
}

/* The buttons as they will be once the queue has run: a new move keeps them. */
int mcp_mouse_buttons_now(void) {
        int i, b = mcp_mouse_buttons;
        key_lock_init();
        SDL_LockMutex(key_lock);
        for (i = 0; i < key_count; i++) {
                mcp_key_event_t *ev = &key_queue[(key_head + i) % KEY_QUEUE_SIZE];
                if (ev->mouse)
                        b = ev->buttons;
        }
        SDL_UnlockMutex(key_lock);
        return b;
}

int mcp_keys_pending(void) { return key_count + (key_hold > 0); }

void mcp_keys_clear(void) {
        key_lock_init();
        SDL_LockMutex(key_lock);
        key_count = 0;
        key_hold = 0;
        memset(mcp_key_state, 0, sizeof(mcp_key_state));
        mcp_mouse_dx = mcp_mouse_dy = mcp_mouse_dz = mcp_mouse_buttons = 0;
        SDL_UnlockMutex(key_lock);
}

static void keys_tick(void) {
        if (!key_lock)
                return;
        if (key_hold > 0) {
                key_hold--;
                return;
        }
        if (!key_count)
                return;
        SDL_LockMutex(key_lock);
        if (key_count) {
                mcp_key_event_t *ev = &key_queue[key_head];
                if (ev->mouse) {
                        mcp_mouse_dx += ev->dx;
                        mcp_mouse_dy += ev->dy;
                        mcp_mouse_dz += ev->dz;
                        mcp_mouse_buttons = ev->buttons;
                } else if (ev->key < 272)
                        mcp_key_state[ev->key] = ev->down;
                key_hold = ev->ticks > 0 ? ev->ticks - 1 : 0;
                key_head = (key_head + 1) % KEY_QUEUE_SIZE;
                key_count--;
        }
        SDL_UnlockMutex(key_lock);
}

void mcp_emu_tick(void) {
        ticks++;
        keys_tick();
        if (pause_at >= 0 && (int64_t)ticks >= pause_at) {
                pause_at = -1;
                request_pause(1);
        }
}

/* ---- Text screen ---- */

static uint16_t bda_word(uint32_t addr) { return ram[addr] | (ram[addr + 1] << 8); }

void mcp_emu_read_text(void *p) {
        mcp_text_screen_t *s = (mcp_text_screen_t *)p;
        int x, y, page;
        uint32_t vbase;

        memset(s, 0, sizeof(*s));
        s->mode = ram[0x449] & 0x7f;
        s->cols = bda_word(0x44a);
        s->rows = ram[0x484] ? ram[0x484] + 1 : 25;
        /* Before the BIOS sets the video mode up, the data area is empty: assume 80x25 colour text. */
        if (s->cols == 0) {
                s->mode = 3;
                s->cols = 80;
        }
        s->text = s->mode <= 3 || s->mode == 7;
        if (s->cols > MCP_TEXT_MAX_COLS)
                s->cols = MCP_TEXT_MAX_COLS;
        if (s->rows < 1 || s->rows > MCP_TEXT_MAX_ROWS)
                s->rows = 25;
        page = ram[0x462] & 7;
        s->cursor_x = ram[0x450 + page * 2];
        s->cursor_y = ram[0x451 + page * 2];
        vbase = (s->mode == 7) ? 0xb0000 : 0xb8000;
        s->base = vbase + bda_word(0x44e);
        if (!s->text)
                return;
        for (y = 0; y < s->rows; y++) {
                for (x = 0; x < s->cols; x++) {
                        uint32_t a = s->base + (y * s->cols + x) * 2;
                        s->chars[y][x] = mem_readb_phys(a);
                        s->attrs[y][x] = mem_readb_phys(a + 1);
                }
        }
}

/* ---- CPU ---- */

void mcp_emu_read_regs(void *p) {
        mcp_regs_t *r = (mcp_regs_t *)p;
        x86seg *segs[6] = {&cpu_state.seg_es, &cpu_state.seg_cs, &cpu_state.seg_ss,
                           &cpu_state.seg_ds, &cpu_state.seg_fs, &cpu_state.seg_gs};
        int i;

        memset(r, 0, sizeof(*r));
        flags_rebuild();
        for (i = 0; i < 8; i++)
                r->gpr[i] = cpu_state.regs[i].l;
        r->eip = cpu_state.pc;
        r->eflags = cpu_state.flags | ((uint32_t)cpu_state.eflags << 16);
        for (i = 0; i < 6; i++) {
                r->sel[i] = segs[i]->seg;
                r->base[i] = segs[i]->base;
                r->limit[i] = segs[i]->limit;
        }
        r->cr[0] = cr0;
        r->cr[2] = cr2;
        r->cr[3] = cr3;
        r->cr[4] = cr4;
        r->is386 = is386;
        r->cpl_v86 = (cr0 & 1) ? ((cpu_state.eflags & VM_FLAG) ? 4 : CPL) : -1;
}

/* ---- Memory and CMOS ---- */

void mcp_emu_mem_op(void *p) {
        mcp_mem_op_t *op = (mcp_mem_op_t *)p;
        uint32_t i;
        for (i = 0; i < op->len; i++) {
                if (op->write)
                        mem_writeb_phys(op->addr + i, op->buf[i]);
                else
                        op->buf[i] = mem_readb_phys(op->addr + i);
        }
}

void mcp_emu_read_sound(void *p) {
        mcp_sound_op_t *op = (mcp_sound_op_t *)p;
        op->frames = sound_output_history(op->buf, op->frames);
}

void mcp_emu_port_op(void *p) {
        mcp_port_op_t *op = (mcp_port_op_t *)p;
        void (*hook)(uint16_t port, int width, int out, uint32_t val) = io_watch_hook;
        uint32_t i;

        io_watch_hook = NULL; /* the log holds the machine's accesses, not these */
        for (i = 0; i < op->count; i++) {
                if (op->write) {
                        if (op->width == 32)
                                outl(op->port, op->vals[i]);
                        else if (op->width == 16)
                                outw(op->port, (uint16_t)op->vals[i]);
                        else
                                outb(op->port, (uint8_t)op->vals[i]);
                } else {
                        if (op->width == 32)
                                op->vals[i] = inl(op->port);
                        else if (op->width == 16)
                                op->vals[i] = inw(op->port);
                        else
                                op->vals[i] = inb(op->port);
                }
        }
        io_watch_hook = hook;
}

/* ---- Watched port accesses ---- */

static double emulated_us(void) {
        return TIMER_USEC ? (double)tsc * 4294967296.0 / (double)TIMER_USEC : 0.0;
}

/* io_watch_hook while a port is watched. CS:IP is the instruction's: the cores set oldpc at its start. */
static void port_watch_hook(uint16_t port, int width, int out, uint32_t val) {
        mcp_port_access_t a;

        if (!mcp_portlog_watched(port, width, out ? MCP_PORTLOG_OUT : MCP_PORTLOG_IN))
                return;
        timer_sync_tsc();
        memset(&a, 0, sizeof(a));
        a.time_us = emulated_us();
        a.code_seg = CS;
        a.ip = cpu_state.oldpc;
        a.val = val;
        a.port = port;
        a.width = (uint8_t)width;
        a.out = (uint8_t)(out != 0);
        a.cpu = smp_cpus > 1 ? (uint8_t)smp_cpu : 0;
        mcp_portlog_record(&a);
}

void mcp_emu_watch_op(void *p) {
        mcp_watch_op_t *op = (mcp_watch_op_t *)p;
        int i;

        if (op->all)
                mcp_portlog_unwatch_all();
        for (i = 0; i < op->n; i++) {
                if (op->unwatch)
                        mcp_portlog_unwatch(op->first[i], op->last[i], op->dirs);
                else
                        mcp_portlog_watch(op->first[i], op->last[i], op->dirs);
        }
        if (op->size)
                mcp_portlog_set_size(op->size);
        io_watch_hook = mcp_portlog_watching() ? port_watch_hook : NULL;
        mcp_portlog_describe(op->watched, sizeof(op->watched));
        op->count = mcp_portlog_count();
        op->log_size = mcp_portlog_size();
}

void mcp_emu_portlog_read(void *p) {
        mcp_portlog_read_t *op = (mcp_portlog_read_t *)p;

        op->n = mcp_portlog_take(op->out, op->max, &op->dropped);
        op->left = mcp_portlog_count();
        op->now_us = emulated_us();
        mcp_portlog_describe(op->watched, sizeof(op->watched));
}

void mcp_emu_cmos_op(void *p) {
        mcp_mem_op_t *op = (mcp_mem_op_t *)p;
        uint32_t i;
        for (i = 0; i < op->len && op->addr + i < 128; i++) {
                if (op->write)
                        nvrram[op->addr + i] = op->buf[i];
                else
                        op->buf[i] = nvrram[op->addr + i];
        }
        if (op->write)
                savenvr();
}

int mcp_cmos_fix_checksum(void) {
        int i, sum = 0;
        for (i = 0x10; i <= 0x2d; i++)
                sum += nvrram[i];
        nvrram[0x2e] = (sum >> 8) & 0xff;
        nvrram[0x2f] = sum & 0xff;
        savenvr();
        return sum & 0xffff;
}

void mcp_emu_save_nvr(void *unused) { savenvr(); }

/* ---- Media ---- */

void mcp_emu_media_op(void *p) {
        mcp_media_op_t *op = (mcp_media_op_t *)p;
        op->result = 0;
        if (op->kind == 2) {
                if (op->eject) {
                        tape_deck_eject();
                        op->result = 1;
                } else
                        op->result = tape_deck_load(op->path) == NULL;
        } else if (op->kind == 0) {
                disc_close(op->drive);
                if (!op->eject) {
                        disc_load(op->drive, (char *)op->path);
                        op->result = !drive_empty[op->drive];
                } else
                        op->result = 1;
        } else {
                if (atapi)
                        atapi->exit();
                atapi_close();
                if (op->eject) {
                        ioctl_set_drive(0);
                        old_cdrom_drive = cdrom_drive;
                        cdrom_drive = 0;
                        cdrom_host_remember(0);
                        op->result = 1;
                } else {
                        old_cdrom_drive = cdrom_drive;
                        if (op->cd_blank && recorder_create_blank(op->path, op->cd_blank, op->cd_minutes))
                                return;
                        if (op->cd_rewritable && !recorder_is_image(op->path) && recorder_make_rewritable(op->path))
                                return;
                        op->result = image_open((char *)op->path) == 0;
                        cdrom_drive = CDROM_IMAGE;
                        cdrom_host_remember(0);
                }
        }
        saveconfig(NULL);
}

void mcp_emu_media_info(void *p) {
        mcp_media_info_t *m = (mcp_media_info_t *)p;
        int d;
        memset(m, 0, sizeof(*m));
        for (d = 0; d < 2; d++) {
                strncpy(m->floppy[d], discfns[d], sizeof(m->floppy[d]) - 1);
                m->floppy_empty[d] = drive_empty[d];
        }
        m->cdrom_drive = cdrom_drive;
        strncpy(m->cdrom_image, image_path, sizeof(m->cdrom_image) - 1);
}

/* ---- Control ---- */

void mcp_emu_reset(void *p) {
        int kind = *(int *)p;
        savenvr();
        mcp_keys_clear();
        if (kind == 1)
                resetpchard();
        else if (kind == 2)
                resetpc_cad();
        else
                resetpc();
}

void mcp_set_speed(int speed) {
        emu_turbo = 0;
        emu_speed = speed;
}

int mcp_get_speed(void) { return emu_speed_effective(); }

/* Runs on the emulation thread: the main thread frees and rebuilds RAM and the devices in a hard
   reset (resetpchard()), and the server's thread polls the status meanwhile while the machine
   starts. Read from there, a freed ram was an intermittent crash (issue #11). */
static void read_machine_state(void *p) {
        mcp_status_t *s = (mcp_status_t *)p;

        s->video_mode = ram ? (ram[0x449] & 0x7f) : -1;
        snprintf(s->gameports, sizeof(s->gameports), "%s", gameport_description());
        if (smp_cpus > 1) {
                size_t len = 0;
                int c;

                for (c = 0; c < smp_cpus && len < sizeof(s->cpu_activity); c++) {
                        int busy = smp_cpu_busy(c);

                        if (smp_cpu_waiting(c))
                                len += snprintf(s->cpu_activity + len, sizeof(s->cpu_activity) - len, "%sCPU %d waiting for STARTUP",
                                                c ? ", " : "", c);
                        else if (busy < 0)
                                len += snprintf(s->cpu_activity + len, sizeof(s->cpu_activity) - len, "%sCPU %d busy ?", c ? ", " : "", c);
                        else
                                len += snprintf(s->cpu_activity + len, sizeof(s->cpu_activity) - len, "%sCPU %d busy %d%%",
                                                c ? ", " : "", c, busy);
                }
        }
}

void mcp_get_status(mcp_status_t *s) {
        memset(s, 0, sizeof(*s));
        s->video_mode = -1;
        snprintf(s->gameports, sizeof(s->gameports), "unknown (the machine is not running)");
        strncpy(s->machine, config_name, sizeof(s->machine) - 1);
        strncpy(s->model, model_getname(), sizeof(s->model) - 1);
        if (smp_cpus > 1)
                snprintf(s->cpu, sizeof(s->cpu), "%d x %s", smp_cpus, models[model]->cpu[cpu_manufacturer].cpus[cpu].name);
        else
                strncpy(s->cpu, models[model]->cpu[cpu_manufacturer].cpus[cpu].name, sizeof(s->cpu) - 1);
        s->mem_kb = mem_size;
        s->running = emu_alive;
        s->paused = pauseEmulation != 0;
        s->ticks = ticks;
        s->speed = emu_speed_effective();
        mcp_emu_call(read_machine_state, s, 2000);
}

const char *mcp_log_path(void) { return pclog_path(); }
