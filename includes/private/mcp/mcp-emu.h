/* MetaPC - MCP server: the emulator side, in C (src/mcp/mcp-emu.c). Everything that touches the
   machine runs on the emulation thread, between two slices, through mcp_emu_call(). */
#ifndef _MCP_EMU_H_
#define _MCP_EMU_H_

#include <stdint.h>

#include "mcp-portlog.h"

#ifdef __cplusplus
extern "C" {
#endif

void mcp_emu_init(int start_paused);

/* Runs fn(data) on the emulation thread and waits for it. 0 when done, -1 if the emulation is not
   running, -2 if it timed out (fn is then never run). */
typedef void (*mcp_emu_fn)(void *data);
int mcp_emu_call(mcp_emu_fn fn, void *data, int timeout_ms);
int mcp_emu_alive(void);

/* Emulated time, in 10 ms slices since the machine started. */
uint64_t mcp_emu_ticks(void);
int mcp_emu_paused(void);

/* Pauses when the emulated time reaches tick (or now, if it is already past). -1 cancels. */
void mcp_emu_pause_at(int64_t tick);
void mcp_emu_pause(void);
void mcp_emu_resume(void);
/* Asks the UI thread to stop the machine and quit. Only the first request of a run is passed on:
   the stop tool's and the one made when stdin closes can both come. */
void mcp_emu_request_stop(void);
/* Nonzero once a stop has been requested: the process is on its way out. */
int mcp_emu_stopping(void);

/* Keyboard and mouse: one queue of input changes, each held for `ticks` slices before the next one.
   A key change (mouse = 0) sets pcem_key[key] (scancode set 1, +0x80 for E0 keys) to down. A mouse
   change (mouse = 1) moves the mouse by dx, dy (and the wheel by dz) and sets its buttons
   (1 left, 2 right, 4 middle). */
typedef struct mcp_key_event_t {
        uint16_t key;
        uint8_t down;
        uint16_t ticks;
        uint8_t mouse;
        int16_t dx, dy, dz;
        uint8_t buttons;
} mcp_key_event_t;
/* The mouse buttons held now, for a move that keeps them. */
int mcp_mouse_buttons_now(void);
int mcp_keys_queue(const mcp_key_event_t *events, int n); /* 0, or -1 if the queue is full */
int mcp_keys_pending(void);
void mcp_keys_clear(void);

/* Text screen (mcp-text.c): the mode from the BIOS data area, the page and the cursor from the
   video card's CRTC, or from the BIOS data area if the card's registers are not known. */
#define MCP_TEXT_MAX_COLS 160
#define MCP_TEXT_MAX_ROWS 64
typedef struct mcp_text_screen_t {
        int mode;      /* BIOS video mode (0x449) */
        int text;      /* 1 if the mode is a text mode */
        int cols, rows;
        int cursor_x, cursor_y;
        uint32_t base; /* physical address of the page shown */
        uint8_t chars[MCP_TEXT_MAX_ROWS][MCP_TEXT_MAX_COLS];
        uint8_t attrs[MCP_TEXT_MAX_ROWS][MCP_TEXT_MAX_COLS];
} mcp_text_screen_t;
void mcp_emu_read_text(void *screen); /* mcp_text_screen_t; run on the emulation thread */

typedef struct mcp_regs_t {
        uint32_t gpr[8]; /* EAX ECX EDX EBX ESP EBP ESI EDI */
        uint32_t eip;
        uint32_t eflags;
        uint16_t sel[6]; /* ES CS SS DS FS GS */
        uint32_t base[6], limit[6];
        uint32_t cr[5]; /* CR0, CR2-CR4 at their numbers; cr[1] unused */
        int is386, cpl_v86;
} mcp_regs_t;
void mcp_emu_read_regs(void *regs); /* mcp_regs_t */

/* Memory and CMOS: on the emulation thread. */
typedef struct mcp_mem_op_t {
        uint32_t addr;
        uint32_t len;
        uint8_t *buf;
        int write;
} mcp_mem_op_t;
void mcp_emu_mem_op(void *op);  /* mcp_mem_op_t, physical addresses */
void mcp_emu_cmos_op(void *op); /* mcp_mem_op_t, offsets 0..127 */
/* I/O ports: count accesses of width bits (8, 16 or 32) to the same port, as inb/inw/inl or outb/outw/outl. */
typedef struct mcp_port_op_t {
        uint16_t port;
        int width;
        uint32_t count;
        uint32_t *vals;
        int write;
} mcp_port_op_t;
void mcp_emu_port_op(void *op); /* mcp_port_op_t */
/* Watching port accesses (watch_ports, unwatch_ports): ranges added or taken away, in the directions
   dirs (MCP_PORTLOG_IN, _OUT); all drops every watched port. size (if not 0) sets how many accesses the
   log keeps, which empties it. Afterwards watched describes the ports watched and count how many
   accesses the log holds. The MCP server's own read_port and write_port are never recorded. */
#define MCP_WATCH_MAX_RANGES 64
typedef struct mcp_watch_op_t {
        int unwatch;
        int all;
        int n;
        uint16_t first[MCP_WATCH_MAX_RANGES], last[MCP_WATCH_MAX_RANGES];
        int dirs;
        int size;
        char watched[2048];
        int count, log_size;
} mcp_watch_op_t;
void mcp_emu_watch_op(void *op); /* mcp_watch_op_t */
/* read_port_log: takes up to max accesses into out (n, dropped as mcp_portlog_take()); left is how many
   stay in the log, now_us the emulated time. */
typedef struct mcp_portlog_read_t {
        mcp_port_access_t *out;
        int max;
        int n;
        uint64_t dropped;
        int left;
        double now_us;
        char watched[2048];
} mcp_portlog_read_t;
void mcp_emu_portlog_read(void *op); /* mcp_portlog_read_t */
/* The machine's last output: frames stereo samples at 48 kHz into buf. */
typedef struct mcp_sound_op_t {
        int frames;
        int16_t *buf;
} mcp_sound_op_t;
void mcp_emu_read_sound(void *op); /* mcp_sound_op_t */
int mcp_cmos_fix_checksum(void); /* the AT checksum over 0x10-0x2D, at 0x2E-0x2F; on the emu thread */

/* Media. */
typedef struct mcp_media_op_t {
        int kind;  /* 0 floppy, 1 CD-ROM, 2 tape */
        int drive; /* floppy: 0 A:, 1 B: */
        int eject;
        const char *path;
        int result;
        /* CD-ROM: cd_blank, a CD_MEDIA_* (CD-R, CD-RW, DVD-R, DVD-RW, DVD+R, DVD+RW, dual layer DVD+R and DVD-R), puts a new blank disc (of
           cd_minutes for a CD) at path, overwriting it; cd_rewritable makes the image at path a CD-RW (or a DVD+RW
           when no CD holds it). For a recorder model. */
        int cd_blank, cd_minutes, cd_rewritable;
        int cd_sides; /* 2: the blank disc is a double-sided DVD */
        int cd_flip;  /* turns the disc in the drive over: path, not used, is then the image of its other side */
} mcp_media_op_t;
void mcp_emu_media_op(void *op);

typedef struct mcp_media_info_t {
        char floppy[2][260];
        int floppy_empty[2];
        int cdrom_drive; /* 0 none, CDROM_IMAGE (200) an image, other: a host drive */
        char cdrom_image[1024];
} mcp_media_info_t;
void mcp_emu_media_info(void *info);

/* 0 soft reset, 1 hard reset (power cycle), 2 Ctrl+Alt+Del */
void mcp_emu_reset(void *kind);
void mcp_emu_save_nvr(void *unused);

/* Speed: a multiplier, 0 for unlimited. */
void mcp_set_speed(int speed);
int mcp_get_speed(void);

typedef struct mcp_status_t {
        char machine[256];
        char model[128];
        char cpu[128];
        int mem_kb;
        int running, paused;
        uint64_t ticks;
        int speed;
        int video_mode;
        char gameports[256]; /* gameport_description() */
        char cpu_activity[256]; /* with more than one CPU: how busy each is; else empty */
} mcp_status_t;
void mcp_get_status(mcp_status_t *status);

/* The last emulated frame, as 0x00RRGGBB pixels (malloc'ed). 0 if there is none yet. */
int mcp_capture_frame(uint32_t **pixels, int *width, int *height);
/* PNG of an RGB frame (malloc'ed), or NULL. */
unsigned char *mcp_png_encode(const uint32_t *pixels, int width, int height, size_t *size);

const char *mcp_log_path(void);

#ifdef __cplusplus
}
#endif

#endif /* _MCP_EMU_H_ */
