#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <SDL.h>
#include "ibm.h"
#include "config.h"
#include "mem.h"
#include "rom.h"
#include "paths.h"
#include "rom_probe.h"

/* A machine may have ROM files of its own (an imported machine carries those it was exported with): they are
   looked up there before the shared ROM folders. Set from the machine configuration's machine_roms. */
char machine_roms_path[512] = "";

/* The ROM files a machine opened, for --list-roms: <name as asked>\t<file opened>, once each. */
static int rom_record_on;
static int rom_record_skip;
static char **rom_record_lines;
static int rom_record_count;

void rom_record_start(void) { rom_record_on = 1; }

static void rom_record(const char *fn, const char *path) {
        char line[1100];
        int i;

        if (!rom_record_on || rom_record_skip)
                return;
        snprintf(line, sizeof(line), "%s\t%s", fn, path);
        for (i = 0; i < rom_record_count; i++)
                if (!strcmp(rom_record_lines[i], line))
                        return;
        rom_record_lines = realloc(rom_record_lines, (rom_record_count + 1) * sizeof(char *));
        rom_record_lines[rom_record_count++] = strdup(line);
}

int rom_record_write(const char *path) {
        FILE *f = fopen(path, "wt");
        int i;

        if (!f)
                return 0;
        for (i = 0; i < rom_record_count; i++)
                fprintf(f, "%s\n", rom_record_lines[i]);
        return fclose(f) == 0;
}

FILE *romfopen(char *fn, char *mode) {
        FILE *f;
        char s[512];
        int i;

        if (rom_probe_active)
                return rom_probe_fopen(fn, mode);

        if (machine_roms_path[0]) {
                snprintf(s, sizeof(s), "%s", machine_roms_path);
                put_backslash(s);
                strncat(s, fn, sizeof(s) - strlen(s) - 1);
                f = fopen(s, mode);
                if (f) {
                        if (mode[0] == 'r')
                                rom_record(fn, s);
                        return f;
                }
        }
        for (i = 0; i < num_roms_paths; ++i) {
                get_roms_path(i, s, 511);
                put_backslash(s);
                strcat(s, fn);
                f = fopen(s, mode);
                if (f) {
                        if (mode[0] == 'r')
                                rom_record(fn, s);
                        return f;
                }
        }
        return 0;
}

/* Opens one of MetaPC's own ROM images, the free BIOSes it ships (bios/ in the source): from bios/ next to the
   executable (Windows, the Resources of the macOS bundle), ../share/pcem/bios (Linux) or the install prefix the
   build was made for. */
FILE *installed_bios_fopen(const char *fn) {
        char path[1100];
        char *base = SDL_GetBasePath();
        FILE *f = NULL;

        if (base) {
                snprintf(path, sizeof(path), "%sbios/%s", base, fn);
                f = fopen(path, "rb");
                if (!f) {
                        snprintf(path, sizeof(path), "%s../share/pcem/bios/%s", base, fn);
                        f = fopen(path, "rb");
                }
                SDL_free(base);
        }
#ifdef BIOS_DIR
        if (!f) {
                snprintf(path, sizeof(path), "%s/%s", BIOS_DIR, fn);
                f = fopen(path, "rb");
        }
#endif
        return f;
}

int installed_bios_present(const char *fn) {
        FILE *f = installed_bios_fopen(fn);

        if (!f)
                return 0;
        fclose(f);
        return 1;
}

/* rom_init() for one of MetaPC's own ROM images (installed_bios_fopen()). */
int rom_init_installed(rom_t *rom, const char *fn, uint32_t address, int size, int mask, uint32_t flags) {
        FILE *f = installed_bios_fopen(fn);

        if (!f) {
                pclog("MetaPC ROM image not found : %s\n", fn);
                return -1;
        }
        rom->rom = malloc(size);
        memset(rom->rom, 0xff, size);
        if (fread(rom->rom, 1, size, f) == 0)
                pclog("MetaPC ROM image %s: nothing read\n", fn);
        fclose(f);
        rom->mask = mask;
        mem_mapping_add(&rom->mapping, address, size, rom_read, rom_readw, rom_readl, mem_write_null, mem_write_nullw,
                        mem_write_nulll, rom->rom, flags | MEM_MAPPING_ROM, rom);
        return 0;
}

int romfclose(FILE *f) {
        if (rom_probe_active)
                rom_probe_note_close(f);
        return fclose(f);
}

int rom_present(char *fn) {
        FILE *f;
        /* Only asks whether the file is there: the machine does not use it for that. */
        rom_record_skip++;
        f = romfopen(fn, "rb");
        rom_record_skip--;
        if (f) {
                fclose(f);
                return 1;
        }
        return 0;
}

uint8_t rom_read(uint32_t addr, void *p) {
        rom_t *rom = (rom_t *)p;
        //        pclog("rom_read : %08x %08x %02x\n", addr, rom->mask, rom->rom[addr & rom->mask]);
        return rom->rom[addr & rom->mask];
}
uint16_t rom_readw(uint32_t addr, void *p) {
        rom_t *rom = (rom_t *)p;
        //        pclog("rom_readw: %08x %08x %04x\n", addr, rom->mask, *(uint16_t *)&rom->rom[addr & rom->mask]);
        return *(uint16_t *)&rom->rom[addr & rom->mask];
}
uint32_t rom_readl(uint32_t addr, void *p) {
        rom_t *rom = (rom_t *)p;
        //        pclog("rom_readl: %08x %08x %08x\n", addr, rom->mask, *(uint32_t *)&rom->rom[addr & rom->mask]);
        return *(uint32_t *)&rom->rom[addr & rom->mask];
}

int rom_init(rom_t *rom, char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags) {
        FILE *f = romfopen(fn, "rb");

        if (!f) {
                pclog("ROM image not found : %s\n", fn);
                return -1;
        }

        rom->rom = malloc(size);
        fseek(f, file_offset, SEEK_SET);
        fread(rom->rom, size, 1, f);
        romfclose(f);
        rom_probe_note_mapping(fn, address);

        rom->mask = mask;

        mem_mapping_add(&rom->mapping, address, size, rom_read, rom_readw, rom_readl, mem_write_null, mem_write_nullw,
                        mem_write_nulll, rom->rom, flags | MEM_MAPPING_ROM, rom);

        return 0;
}

int rom_init_interleaved(rom_t *rom, char *fn_low, char *fn_high, uint32_t address, int size, int mask, int file_offset,
                         uint32_t flags) {
        FILE *f_low = romfopen(fn_low, "rb");
        FILE *f_high = romfopen(fn_high, "rb");
        int c;

        if (!f_low || !f_high) {
                if (!f_low)
                        pclog("ROM image not found : %s\n", fn_low);
                else
                        romfclose(f_low);
                if (!f_high)
                        pclog("ROM image not found : %s\n", fn_high);
                else
                        romfclose(f_high);
                return -1;
        }

        rom->rom = malloc(size);
        fseek(f_low, file_offset, SEEK_SET);
        fseek(f_high, file_offset, SEEK_SET);
        for (c = 0; c < size; c += 2) {
                rom->rom[c] = getc(f_low);
                rom->rom[c + 1] = getc(f_high);
        }
        romfclose(f_high);
        romfclose(f_low);
        rom_probe_note_mapping(fn_low, address);
        rom_probe_note_mapping(fn_high, address);

        rom->mask = mask;

        mem_mapping_add(&rom->mapping, address, size, rom_read, rom_readw, rom_readl, mem_write_null, mem_write_nullw,
                        mem_write_nulll, rom->rom, flags | MEM_MAPPING_ROM, rom);

        return 0;
}

void rom_deinit(rom_t *rom)
{
    assert(rom);

    mem_mapping_remove(&rom->mapping);
}
