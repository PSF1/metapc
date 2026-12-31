/*
  The chipset and the DIP switches of 286 boards with the Suntac ST62C00x
  (such as the Protek Suntac 286), for boards found on The Retro Web. The
  chipset has no C code here, only the C plugin plugins/chipset/suntac286.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include "ibm.h"
#include "device.h"
#include "suntac286.h"
#ifdef PCEM_TINYCC
#include "c-plugins.h"
#endif

/*The device's own, so that the plugin reads its settings.*/
static void *suntac286_init(void) {
        static int started;

#ifdef PCEM_TINYCC
        if (c_chipset_start("suntac286"))
                return &started;
#endif
        pclog("Suntac ST62C00x board: the chipset is the C plugin suntac286, which is not loaded or failed: no EMS, and "
              "no memory from A0000h moved above 1 MB\n");
        return &started;
}

static device_config_t suntac286_config[] = {
        {.name = "ems",
         .description = "Memory past 640 KB (DIP switch 8)",
         .type = CONFIG_SELECTION,
         .selection = {{.description = "Extended memory", .value = 0}, {.description = "EMS", .value = 1}, {.description = ""}},
         .default_int = 0},
        {.name = "ems_port",
         .description = "EMS port address",
         .type = CONFIG_SELECTION,
         .selection = {{.description = "E8h", .value = 0xe8}, {.description = "98h", .value = 0x98}, {.description = ""}},
         .default_int = 0xe8},
        {.type = -1}};

device_t suntac286_device = {"Suntac ST62C00x", 0, suntac286_init, NULL, NULL, NULL, NULL, NULL, suntac286_config};
