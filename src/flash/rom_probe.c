/* The ROM probe: finds out which ROM files a machine needs, and what each one holds, without
   having them. See rom_probe.h for what it writes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ibm.h"
#include "mem.h"
#include "model.h"
#include "rom_probe.h"
#include "video.h"

#define PROBE_MAX_NAMES 1024
#define PROBE_MAX_OPEN 64
/* Larger than any ROM a machine reads, offsets included. */
#define STANDIN_SIZE (2 * 1024 * 1024)
/* The byte a highlighted stand-in is filled with; the others hold zeros. */
#define STANDIN_MARK 0x5a
#define PROBE_ROM_SIZE 0x40000 /* loadbios() allocates this much */
/* How many files the loader may be refused at once, and how many loader runs a variant search takes at most. */
#define PROBE_MAX_FORCED 3
#define PROBE_MAX_STATES 400
#define PROBE_MAX_VARIANTS 16

int rom_probe_active = 0;

static char out_path[1024];
static char zero_path[1040], mark_path[1040];

static char *names[PROBE_MAX_NAMES];
static long name_bytes[PROBE_MAX_NAMES]; /* furthest read position, -1 if never closed */
static int name_board[PROBE_MAX_NAMES], name_video[PROBE_MAX_NAMES];
static long name_address[PROBE_MAX_NAMES]; /* -1 if not mapped */
static int name_count;

static struct {
        FILE *f;
        int name;
} open_files[PROBE_MAX_OPEN];

static const char *phase;
static int recording;
static unsigned char run_opened[PROBE_MAX_NAMES];
static unsigned char forced[PROBE_MAX_NAMES];
static int highlight = -1;

static int name_index(const char *fn) {
        int i;

        for (i = 0; i < name_count; i++)
                if (!strcmp(names[i], fn))
                        return i;
        if (name_count == PROBE_MAX_NAMES)
                return -1;
        names[name_count] = strdup(fn);
        name_bytes[name_count] = -1;
        name_address[name_count] = -1;
        return name_count++;
}

static int write_standin(const char *path, int value) {
        FILE *f = fopen(path, "wb");
        static unsigned char block[65536];
        int i, ok = 1;

        if (!f)
                return 0;
        memset(block, value, sizeof(block));
        for (i = 0; i < STANDIN_SIZE / (int)sizeof(block); i++)
                ok &= fwrite(block, sizeof(block), 1, f) == 1;
        return (fclose(f) == 0) && ok;
}

int rom_probe_start(const char *path) {
        snprintf(out_path, sizeof(out_path), "%s", path);
        snprintf(zero_path, sizeof(zero_path), "%s.zero", path);
        snprintf(mark_path, sizeof(mark_path), "%s.mark", path);
        if (!write_standin(zero_path, 0) || !write_standin(mark_path, STANDIN_MARK)) {
                remove(zero_path);
                remove(mark_path);
                return -1;
        }
        rom_probe_active = 1;
        return 0;
}

FILE *rom_probe_fopen(const char *fn, const char *mode) {
        int idx, i;
        FILE *f;

        /* Nothing is written while probing: the machine's own files stay as they are. */
        if (mode[0] != 'r')
                return NULL;
        idx = name_index(fn);
        if (idx < 0)
                return NULL;
        if (phase && !strcmp(phase, "board"))
                name_board[idx] = 1;
        if (phase && !strcmp(phase, "video"))
                name_video[idx] = 1;
        if (recording)
                run_opened[idx] = 1;
        if (forced[idx])
                return NULL;
        f = fopen(idx == highlight ? mark_path : zero_path, "rb");
        if (!f)
                return NULL;
        for (i = 0; i < PROBE_MAX_OPEN; i++)
                if (!open_files[i].f) {
                        open_files[i].f = f;
                        open_files[i].name = idx;
                        break;
                }
        return f;
}

void rom_probe_note_close(FILE *f) {
        int i;

        for (i = 0; i < PROBE_MAX_OPEN; i++)
                if (open_files[i].f == f) {
                        long pos = ftell(f);
                        int idx = open_files[i].name;

                        if (pos > name_bytes[idx])
                                name_bytes[idx] = pos;
                        open_files[i].f = NULL;
                        return;
                }
}

void rom_probe_note_mapping(const char *fn, unsigned long address) {
        int idx;

        if (!rom_probe_active)
                return;
        idx = name_index(fn);
        if (idx >= 0)
                name_address[idx] = (long)address;
}

void rom_probe_phase(const char *p) {
        if (rom_probe_active)
                phase = p;
}

/* ------------------------------------------------------------------ BIOS loader runs */

typedef struct {
        int forced[PROBE_MAX_FORCED];
        int nforced;
} probe_state_t;

typedef struct {
        probe_state_t state;
        unsigned char files[PROBE_MAX_NAMES];
        unsigned char optional[PROBE_MAX_NAMES]; /* the loader also does without it */
} probe_variant_t;

static unsigned char common[PROBE_MAX_NAMES];

/* Runs the BIOS loader with the files of state refused. Returns what loadbios() returns; the
   files it asked for are in run_opened. */
static int run_loader(const probe_state_t *state) {
        int i, ret;

        memset(forced, 0, sizeof(forced));
        for (i = 0; i < state->nforced; i++)
                forced[state->forced[i]] = 1;
        memset(run_opened, 0, sizeof(run_opened));
        recording = 1;
        ret = loadbios();
        recording = 0;
        memset(forced, 0, sizeof(forced));
        return ret;
}

/* Whether files is variant v without some of its optional files. */
static int covered_by(const probe_variant_t *v, const unsigned char *files) {
        int i;

        for (i = 0; i < PROBE_MAX_NAMES; i++) {
                if (files[i] && !v->files[i])
                        return 0;
                if (!files[i] && v->files[i] && !v->optional[i])
                        return 0;
        }
        return 1;
}

static int state_seen(probe_state_t *states, int count, const probe_state_t *s) {
        int i, j, k;

        for (i = 0; i < count; i++) {
                if (states[i].nforced != s->nforced)
                        continue;
                for (j = 0; j < s->nforced; j++) {
                        for (k = 0; k < s->nforced; k++)
                                if (states[i].forced[k] == s->forced[j])
                                        break;
                        if (k == s->nforced)
                                break;
                }
                if (j == s->nforced)
                        return 1;
        }
        return 0;
}

/* Where a file's bytes go when the loader reads it: compares the ROM area and the fonts with
   and without that file filled in. */
static void describe_file(const probe_variant_t *v, int idx, FILE *out, int n) {
        static uint8_t base_rom[PROBE_ROM_SIZE];
        static uint8_t base_font[sizeof(fontdat)], base_fontm[sizeof(fontdatm)];
        long first = -1, last = -1;
        int even = 0, odd = 0, font, i;
        const char *role;

        highlight = -1;
        run_loader(&v->state);
        memcpy(base_rom, rom, PROBE_ROM_SIZE);
        memcpy(base_font, fontdat, sizeof(fontdat));
        memcpy(base_fontm, fontdatm, sizeof(fontdatm));

        highlight = idx;
        run_loader(&v->state);
        highlight = -1;
        for (i = 0; i < PROBE_ROM_SIZE; i++)
                if (rom[i] != base_rom[i]) {
                        if (i & 1)
                                odd++;
                        else
                                even++;
                        if (first < 0)
                                first = i;
                        last = i;
                }
        font = memcmp(fontdat, base_font, sizeof(fontdat)) || memcmp(fontdatm, base_fontm, sizeof(fontdatm));

        if (even && odd)
                role = "bios";
        else if (even)
                role = "bios-even";
        else if (odd)
                role = "bios-odd";
        else if (font)
                role = "font";
        else
                role = "checked";
        if (first >= 0)
                fprintf(out, "file\t%d\t%s\t%ld\t%s\t%lx\t%lx\t%s\n", n, names[idx], name_bytes[idx], role, first, last,
                        v->optional[idx] ? "optional" : "required");
        else
                fprintf(out, "file\t%d\t%s\t%ld\t%s\t-\t-\t%s\n", n, names[idx], name_bytes[idx], role,
                        v->optional[idx] ? "optional" : "required");
}

int rom_probe_finish(void) {
        static probe_state_t states[PROBE_MAX_STATES];
        static probe_variant_t variants[PROBE_MAX_VARIANTS];
        int nstates = 0, nvariants = 0, next = 0;
        int saved_romset = romset;
        FILE *out;
        int i, v;

        if (!rom_probe_active)
                return -1;
        phase = NULL;

        /* Files every machine opens (the shared fonts): the loader with no machine at all. */
        romset = -1;
        memset(&states[0], 0, sizeof(states[0]));
        run_loader(&states[0]);
        memcpy(common, run_opened, sizeof(common));
        romset = saved_romset;

        /* Every set of files the loader accepts: refuse each file it asks for in turn, and see
           whether it does without it or asks for others instead. */
        nstates = 1;
        while (next < nstates) {
                probe_state_t s = states[next++];
                unsigned char files[PROBE_MAX_NAMES];

                if (!run_loader(&s))
                        continue;
                for (i = 0; i < PROBE_MAX_NAMES; i++)
                        files[i] = run_opened[i] && !common[i];
                for (i = 0; i < s.nforced; i++)
                        files[s.forced[i]] = 0;
                for (v = 0; v < nvariants; v++)
                        if (covered_by(&variants[v], files))
                                break;
                if (v == nvariants && nvariants < PROBE_MAX_VARIANTS) {
                        probe_variant_t *nv = &variants[nvariants++];

                        nv->state = s;
                        memcpy(nv->files, files, sizeof(files));
                        memset(nv->optional, 0, sizeof(nv->optional));
                        /* A file is optional if the loader still succeeds when it is refused too, without
                           asking for another file in its place (that is another variant). */
                        for (i = 0; i < name_count && s.nforced < PROBE_MAX_FORCED; i++) {
                                probe_state_t t = s;
                                int j, other = 0;

                                if (!files[i])
                                        continue;
                                t.forced[t.nforced++] = i;
                                if (!run_loader(&t))
                                        continue;
                                for (j = 0; j < name_count; j++)
                                        other |= run_opened[j] && !common[j] && !files[j];
                                nv->optional[i] = !other;
                        }
                }
                if (s.nforced == PROBE_MAX_FORCED)
                        continue;
                for (i = 0; i < name_count && nstates < PROBE_MAX_STATES; i++) {
                        probe_state_t t = s;

                        if (!files[i])
                                continue;
                        t.forced[t.nforced++] = i;
                        if (!state_seen(states, nstates, &t))
                                states[nstates++] = t;
                }
        }

        out = fopen(out_path, "wt");
        if (!out) {
                rom_probe_active = 0;
                return -1;
        }
        fprintf(out, "probe\t%s\n", models[model]->internal_name);
        fprintf(out, "gfx\t%s\n", gfxcard == GFX_BUILTIN ? "builtin" : "card");
        for (i = 0; i < name_count; i++)
                if (common[i])
                        fprintf(out, "common\t%s\n", names[i]);
        for (v = 0; v < nvariants; v++) {
                run_loader(&variants[v].state);
                fprintf(out, "variant\t%d\t%x\n", v, biosmask);
                for (i = 0; i < name_count; i++)
                        if (variants[v].files[i])
                                describe_file(&variants[v], i, out, v);
        }
        for (i = 0; i < name_count; i++) {
                if (common[i] || (!name_board[i] && !name_video[i]))
                        continue;
                if (name_address[i] >= 0)
                        fprintf(out, "device\t%s\t%ld\t%s\t%lx\n", names[i], name_bytes[i], name_video[i] ? "video" : "board",
                                name_address[i]);
                else
                        fprintf(out, "device\t%s\t%ld\t%s\t-\n", names[i], name_bytes[i], name_video[i] ? "video" : "board");
        }
        /* Leave the ROM area as the machine's own loader would. */
        run_loader(&states[0]);

        rom_probe_active = 0;
        remove(zero_path);
        remove(mark_path);
        return fclose(out) == 0 ? 0 : -1;
}
