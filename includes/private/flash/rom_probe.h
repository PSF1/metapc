#ifndef _ROM_PROBE_H_
#define _ROM_PROBE_H_

#include <stdio.h>

/* The ROM probe (--probe-roms file, with --config): finds out which ROM files a machine needs
   without having them. While it is on, romfopen() hands out stand-in files instead of the real
   ones, so the machine's setup asks for every ROM file it would load. The BIOS loader is then run
   again with files left out (to find files it can do without, or that stand in for each other)
   and with one stand-in at a time filled in (to see where its bytes go: even or odd bytes of the
   BIOS, the whole BIOS, a character set...). The result is a text file, one line per fact:

   probe   <model internal name>
   gfx     builtin|card                 whether the probe set the machine up with its built-in video
   common  <name>                       opened for every machine (shared fonts): not one of its own ROMs
   variant <n> <biosmask>               a set of files the BIOS loader accepts (the first is the one it
                                        tries first); biosmask (hex) is the size of its BIOS area - 1
   file    <n> <name> <bytes> <role> <first> <last> required|optional
                                        bytes: how far into the file the loader reads (a real file may
                                        be shorter if the loader reads past its end); role: bios-even,
                                        bios-odd, bios (both), font, checked (opened, nothing loaded
                                        from it); first/last: hex offsets in the ROM area for the bios
                                        roles, else -; optional: the loader also does without it
   device  <name> <bytes> <role> <address>
                                        a ROM the motherboard's devices load (role board or video),
                                        mapped at address (hex, or - if not mapped) */

extern int rom_probe_active;

/* Turns the probe on; out_path is the result file (its stand-ins are made next to it). */
int rom_probe_start(const char *out_path);
/* romfopen() while the probe is on. */
FILE *rom_probe_fopen(const char *fn, const char *mode);
/* Notes how far a stand-in was read before it is closed. */
void rom_probe_note_close(FILE *f);
/* rom_init(): the ROM fn is mapped at address. */
void rom_probe_note_mapping(const char *fn, unsigned long address);
/* The part of the machine's setup that opens ROM files now: "board", "video", or NULL (not noted). */
void rom_probe_phase(const char *phase);
/* After the machine's setup: explores the BIOS loader, writes the result and turns the probe off.
   Returns 0 on success. */
int rom_probe_finish(void);

#endif /* _ROM_PROBE_H_ */
