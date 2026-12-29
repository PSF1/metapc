#ifndef _MEM_BIOS_H_
#define _MEM_BIOS_H_

#include <stdio.h>

int loadbios();

/* A BIOS image the user chose for a machine (for example one downloaded from The Retro Web),
   used instead of the model's own ROM set. It only applies while the machine uses the model
   it was chosen for, so switching to another model goes back to that model's own ROMs. */
extern char custom_bios_path[512];
extern char custom_bios_model[32];

/* Sets or clears (path NULL or empty) the custom BIOS for the model with that internal name. */
void custom_bios_set(const char *path, const char *model_internal_name);
/* Non-zero if the custom BIOS replaces the ROMs of this romset. */
int custom_bios_applies(int romset_id);
/* Non-zero if the custom BIOS replaces the ROMs of the current romset. */
int custom_bios_active(void);
/* Size in bytes of a BIOS image file, or -1 if it cannot be read. */
long custom_bios_file_size(const char *path);
/* Non-zero if a BIOS image of this size can be loaded as a custom BIOS: 8 to 256 KB. */
int custom_bios_size_supported(long size);

/* The file that keeps what a flash BIOS chip holds (the BIOS's code, ESCD, DMI, settings) between
   runs. Each machine has its own next to its NVR, so what a system writes to the flash of one
   never reaches another with the same motherboard; a custom BIOS has a file per image. */

/* Opens it for reading when the chip is set up; NULL if there is none for the BIOS the machine
   has now. rel_path is the model's flash file under the ROM paths, "model/flash.bin": only read,
   by a machine with no file yet (older versions saved there, for all the machines of the model;
   some ROM sets bring one). */
FILE *flash_file_load(char *rel_path);
/* Opens it for writing when that chip closes, even if the machine has another BIOS by then; NULL
   if it cannot be written. */
FILE *flash_file_save(void);
/* Ends and closes a file flash_file_save() opened. */
void flash_file_save_end(FILE *f);
/* Notes which BIOS is in rom[]: loadbios() calls it. */
void flash_file_rom_loaded(void);

#endif /* _MEM_BIOS_H_ */
