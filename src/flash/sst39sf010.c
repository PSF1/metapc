/*128 KB JEDEC flash BIOS chips with software data protection: the SST 39SF010, which programs
  one byte at a time, and the Atmel AT29C010A, which programs a 128-byte page at a time.

  Both take their commands as AAh to 5555h, 55h to 2AAAh, then the command to 5555h. The
  AT29C010A's A0h command loads a page: the bytes written next, within one 128-byte page, until
  no byte comes for the byte load cycle time; the page is then written, and the bytes of it that
  were not loaded read FFh. Without A0h first, a write loads a page only while software data
  protection is off (AAh 55h 80h AAh 55h 20h turns it off; A0h turns it back on).*/

#include <stdlib.h>
#include "ibm.h"
#include "device.h"
#include "mem.h"
#include "mem_bios.h"
#include "sst39sf010.h"
#include "timer.h"
#include "xi8088.h"

enum { CHIP_SST39SF010, CHIP_AT29C010A };

typedef struct sst_t {
        int chip;
        int command_state;
        int id_mode;
        int erase;
        int dirty;

        /*AT29C010A page programming*/
        int sdp;       /*software data protection on: writes need the A0h command*/
        int page_load; /*loading a page: writes go into it*/
        int page;      /*the page being loaded (offset in the chip), or -1 before the first byte*/
        pc_timer_t page_timer;

        char flash_path[1024];
        int romset; /* of the machine the chip is in: the settings may change it before the chip closes */
        uint8_t data[0x20000];
} sst_t;

#define SST_CHIP_ERASE 0x10
#define AT_SDP_DISABLE 0x20
#define SST_SECTOR_ERASE 0x30
#define AT_ALT_ID_MODE 0x60
#define SST_ERASE 0x80
#define SST_SET_ID_MODE 0x90
#define SST_BYTE_PROGRAM 0xa0
#define SST_CLEAR_ID_MODE 0xf0

#define AT_PAGE_SIZE 0x80
/*The AT29C010A ends a page load when no byte comes for this long (its byte load cycle time).*/
#define AT_BYTE_LOAD_US 150

static void set_id_mode(sst_t *sst);
static void clear_id_mode(sst_t *sst);

static uint32_t sst_masked_rom_addr(uint32_t addr) {
        // The flipped MSB of the Xi 8088 is only present in the on-disk files,
        // in ram the mapping is as the software sees. This does not cause
        // problems with the programming commands because they only use the
        // lower 2 bytes.
        if (romset == ROM_XI8088 && !xi8088_bios_128kb())
                return addr & 0xffff;
        else
                return addr & 0x1ffff;
}

static void sst_new_command(sst_t *sst, uint8_t val) {
        switch (val) {
        case SST_CHIP_ERASE:
                if (sst->erase) {
                        memset(rom, 0xff, 0x20000);
                        memset(sst->data, 0xff, 0x20000);
                        sst->dirty = 1;
                }
                sst->command_state = 0;
                sst->erase = 0;
                break;

        case AT_SDP_DISABLE:
                if (sst->erase && sst->chip == CHIP_AT29C010A)
                        sst->sdp = 0;
                sst->command_state = 0;
                sst->erase = 0;
                break;

        case AT_ALT_ID_MODE:
                if (sst->erase && sst->chip == CHIP_AT29C010A && !sst->id_mode)
                        set_id_mode(sst);
                sst->command_state = 0;
                sst->erase = 0;
                break;

        case SST_ERASE:
                sst->command_state = 0;
                sst->erase = 1;
                break;

        case SST_SET_ID_MODE:
                if (!sst->id_mode)
                        set_id_mode(sst);
                sst->command_state = 0;
                sst->erase = 0;
                break;

        case SST_BYTE_PROGRAM:
                if (sst->chip == CHIP_AT29C010A) {
                        sst->sdp = 1;
                        sst->page_load = 1;
                        sst->page = -1;
                        sst->command_state = 0;
                } else
                        sst->command_state = 3;
                sst->erase = 0;
                break;

        case SST_CLEAR_ID_MODE:
                if (sst->id_mode)
                        clear_id_mode(sst);
                sst->command_state = 0;
                sst->erase = 0;
                break;

        default:
                sst->command_state = 0;
                sst->erase = 0;
        }
}

static void sst_sector_erase(sst_t *sst, uint32_t sst_addr) {
        //        pclog("SST sector erase sst_addr %08x\n", sst_addr);
        memset(&rom[sst_addr & 0x1f000], 0xff, 4096);
        memset(&sst->data[sst_addr & 0x1f000], 0xff, 4096);
        sst->dirty = 1;
}

static uint8_t sst_read_id(uint32_t addr, void *p) {
        sst_t *sst = (sst_t *)p;

        if (sst->chip == CHIP_AT29C010A)
                return (addr & 1) ? 0xd5 : 0x1f; /*Atmel AT29C010A*/
        if ((addr & 0xffff) == 0)
                return 0xbf; /*SST*/
        else if ((addr & 0xffff) == 1)
                return 0xb5; /*39SF010*/
        else
                return 0xff;
        //                fatal("sst_read_id: addr=%08x\n", addr);
}

/*The address a command cycle is decoded at: the AT29C010A looks only at A14-A0 (Award BIOSes
  write the 55h cycle to AAAAh), the SST 39SF010 is kept as PCem decodes it.*/
static uint32_t cmd_addr(sst_t *sst, uint32_t addr) { return addr & (sst->chip == CHIP_AT29C010A ? 0x7fff : 0xffff); }

static void at_page_timeout(void *p) {
        sst_t *sst = (sst_t *)p;

        sst->page_load = 0;
}

/*Loads one byte into the AT29C010A's page. The page is written as the bytes come, so the
  bytes of it not loaded are erased when the first one comes.*/
static void at_load_byte(sst_t *sst, uint32_t addr, uint8_t val) {
        uint32_t offset = sst_masked_rom_addr(addr);
        int page = offset & ~(AT_PAGE_SIZE - 1);

        if (sst->page != page) {
                sst->page = page;
                memset(&rom[page], 0xff, AT_PAGE_SIZE);
                memset(&sst->data[page], 0xff, AT_PAGE_SIZE);
        }
        rom[offset] = val;
        sst->data[offset] = val;
        sst->dirty = 1;
        sst->page_load = 1;
        timer_set_delay_u64(&sst->page_timer, AT_BYTE_LOAD_US * TIMER_USEC);
}

static void sst_write(uint32_t addr, uint8_t val, void *p) {
        sst_t *sst = (sst_t *)p;

        //        pclog("sst_write: addr=%08x val=%02x state=%i\n", addr, val, sst->command_state);
        if (sst->chip == CHIP_AT29C010A) {
                if (sst->page_load) {
                        /*A write in another page ends the load; that write is taken as usual.*/
                        if (sst->page == -1 || sst->page == (int)(sst_masked_rom_addr(addr) & ~(AT_PAGE_SIZE - 1))) {
                                at_load_byte(sst, addr, val);
                                return;
                        }
                        sst->page_load = 0;
                        timer_disable(&sst->page_timer);
                }
                if (sst->command_state == 0 && !sst->sdp && !sst->id_mode &&
                    !(cmd_addr(sst, addr) == 0x5555 && val == 0xaa)) {
                        sst->page = -1;
                        at_load_byte(sst, addr, val);
                        return;
                }
        }

        switch (sst->command_state) {
        case 0:
                if (val == 0xf0) {
                        if (sst->id_mode)
                                clear_id_mode(sst);
                } else if (cmd_addr(sst, addr) == 0x5555 && val == 0xaa)
                        sst->command_state = 1;
                else
                        sst->command_state = 0;
                break;
        case 1:
                if (cmd_addr(sst, addr) == 0x2aaa && val == 0x55)
                        sst->command_state = 2;
                else
                        sst->command_state = 0;
                break;
        case 2:
                if (cmd_addr(sst, addr) == 0x5555)
                        sst_new_command(sst, val);
                else if (val == SST_SECTOR_ERASE && sst->erase && sst->chip == CHIP_SST39SF010) {
                        sst_sector_erase(sst, sst_masked_rom_addr(addr));
                        sst->command_state = 0;
                } else
                        sst->command_state = 0;
                break;
        case 3:
                //                pclog("Byte program %08x %02x\n", addr, val);
                rom[sst_masked_rom_addr(addr)] = val;
                sst->data[sst_masked_rom_addr(addr)] = val;
                sst->command_state = 0;
                sst->dirty = 1;
                break;
        }
}

static void set_id_mode(sst_t *sst) {
        int c;

        for (c = 0; c < 8; c++) {
                mem_mapping_set_handler(&bios_mapping[c], sst_read_id, NULL, NULL, sst_write, NULL, NULL);
                mem_mapping_set_p(&bios_mapping[c], sst);
                mem_mapping_set_handler(&bios_high_mapping[c], sst_read_id, NULL, NULL, sst_write, NULL, NULL);
                mem_mapping_set_p(&bios_high_mapping[c], sst);
        }
        sst->id_mode = 1;
}

static void clear_id_mode(sst_t *sst) {
        int c;

        for (c = 0; c < 8; c++) {
                mem_mapping_set_handler(&bios_mapping[c], mem_read_bios, mem_read_biosw, mem_read_biosl, sst_write, NULL, NULL);
                mem_mapping_set_p(&bios_mapping[c], sst);
                mem_mapping_set_handler(&bios_high_mapping[c], mem_read_bios, mem_read_biosw, mem_read_biosl, sst_write, NULL,
                                        NULL);
                mem_mapping_set_p(&bios_high_mapping[c], sst);
        }
        sst->id_mode = 0;
}

static void *flash_init(int chip) {
        FILE *f;
        sst_t *sst = malloc(sizeof(sst_t));
        memset(sst, 0, sizeof(sst_t));

        sst->chip = chip;
        sst->romset = romset;
        sst->sdp = 1;
        sst->page = -1;
        timer_add(&sst->page_timer, at_page_timeout, sst, 0);

        switch (romset) {
        case ROM_XI8088:
                strcpy(sst->flash_path, "xi8088/");
                break;

        case ROM_FIC_VA503P:
                strcpy(sst->flash_path, "fic_va503p/");
                break;

        default:
                fatal("sst_39sf010_init on unsupported ROM set %i\n", romset);
        }
        strcat(sst->flash_path, "flash.bin");
        f = flash_file_load(sst->flash_path);
        if (f) {
                switch (romset) {
                case ROM_XI8088:
                        if (xi8088_bios_128kb())
                                fread(rom + 0x10000, 0x10000, 1, f);
                        fread(rom, 0x10000, 1, f);
                        break;

                case ROM_FIC_VA503P:
                        fread(rom, 0x20000, 1, f);
                        break;

                default:
                        fatal("sst_39sf010_init on unsupported ROM set %i\n", romset);
                }
                fclose(f);
        }
        memcpy(sst->data, rom, 0x20000);

        clear_id_mode(sst);

        return sst;
}

static void *sst_39sf010_init() { return flash_init(CHIP_SST39SF010); }

static void *at29c010a_init() { return flash_init(CHIP_AT29C010A); }

static void sst_39sf010_close(void *p) {
        sst_t *sst = (sst_t *)p;

        timer_disable(&sst->page_timer);
        FILE *f = sst->dirty ? flash_file_save() : NULL;
        if (f) {
                switch (sst->romset) {
                case ROM_XI8088:
                        if (xi8088_bios_128kb())
                                fwrite(sst->data + 0x10000, 0x10000, 1, f);
                        fwrite(sst->data, 0x10000, 1, f);
                        break;

                case ROM_FIC_VA503P:
                        fwrite(sst->data, 0x20000, 1, f);
                        break;

                default:
                        fatal("sst_39sf010_init on unsupported ROM set %i\n", sst->romset);
                }
                flash_file_save_end(f);
        }

        free(sst);
}

device_t sst_39sf010_device = {"SST 39SF010 Flash BIOS", 0, sst_39sf010_init, sst_39sf010_close, NULL, NULL, NULL, NULL, NULL};
device_t at29c010a_device = {"Atmel AT29C010A Flash BIOS", 0, at29c010a_init, sst_39sf010_close, NULL, NULL, NULL, NULL, NULL};
