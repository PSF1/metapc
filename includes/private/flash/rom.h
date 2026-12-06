#ifndef _ROM_H_
#define _ROM_H_

FILE *romfopen(char *fn, char *mode);
/* Closes a file romfopen() opened (the ROM probe notes how far it was read). */
int romfclose(FILE *f);
int rom_present(char *fn);

extern char machine_roms_path[512];
/* --list-roms: notes every ROM file opened from now on, then writes the list to a file. */
void rom_record_start(void);
int rom_record_write(const char *path);

typedef struct rom_t {
        uint8_t *rom;
        uint32_t mask;
        mem_mapping_t mapping;
} rom_t;

int rom_init(rom_t *rom, char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags);
/* MetaPC's own ROM images (the free BIOSes it ships), from the folder they are installed in. */
FILE *installed_bios_fopen(const char *fn);
int installed_bios_present(const char *fn);
int rom_init_installed(rom_t *rom, const char *fn, uint32_t address, int size, int mask, uint32_t flags);
int rom_init_interleaved(rom_t *rom, char *fn_low, char *fn_high, uint32_t address, int size, int mask, int file_offset,
                         uint32_t flags);
void rom_deinit(rom_t *rom);

uint8_t rom_read(uint32_t addr, void *p);
uint16_t rom_readw(uint32_t addr, void *p);
uint32_t rom_readl(uint32_t addr, void *p);

#endif /* _ROM_H_ */
