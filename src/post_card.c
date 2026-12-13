/*
  MetaPC POST card (Copyright 2026 Pedro A. Pelaez, GPL v2): the codes BIOSes write to port 80h
  during the power-on self test, kept for the POST panel, and what they mean.

  Code tables:
    - MetaPC test BIOS: src/testbios/testbios.S (its POST macro and the steps around each).
    - XT 8088 BIOS (Sergey Kiselev, bios/8088_bios): src/errno.inc, in our own words.
    - Bochs BIOS (bios/bochs/rombios.c): the PORT_DIAG writes of keyboard_init(), the only
      ones it makes; it shows them while it waits for the keyboard controller.
    - AMI, Award and Phoenix: the lists these BIOS families are known by. They were written
      from general knowledge, not checked against the vendors' manuals: codes differ between
      versions and OEMs, so the panel says they are the usual meaning, not the exact one.
*/
#include <string.h>

#include "post_card.h"

typedef struct {
        uint8_t code;
        const char *text;
} post_code_t;

static const post_code_t codes_metapc_test[] = {
        {0x01, "Started: stack set, results area cleared next"},
        {0x02, "Video ready (CGA/MDA text, no video BIOS)"},
        {0x03, "CPU class found"},
        {0x04, "Timer checked (IRQ 0 through the PIC, HLT)"},
        {0x05, "8086 code checked"},
        {0x06, "186 instructions checked"},
        {0x07, "386 32-bit real-mode code checked"},
        {0x08, "FPU checked"},
        {0x09, "MMX checked"},
        {0x0a, "3DNow! checked"},
        {0x0b, "Protected mode and paging checked"},
        {0x0c, "All checks passed; waiting for test programs"},
        {0xee, "Some checks failed (count on screen); waiting for test programs"},
        {0, NULL}};

static const post_code_t codes_xt8088[] = {
        {0x00, "Boot the OS (INT 19h)"},
        {0x01, "POST start: CPU test"},
        {0x02, "Chipset setup: PPI, NMI off, turbo off, display off"},
        {0x03, "DMA controller initialization"},
        {0x04, "Test of the low 32 KiB of RAM"},
        {0x05, "Interrupt table initialization"},
        {0x06, "Timer (PIT) initialization"},
        {0x07, "Interrupt controller (PIC) initialization"},
        {0x08, "Keyboard controller and keyboard initialization"},
        {0x09, "Interrupts enabled"},
        {0x10, "Looking for a video BIOS"},
        {0x11, "Video BIOS initialization"},
        {0x12, "No video BIOS: using MDA/CGA"},
        {0x20, "RTC initialization"},
        {0x21, "CPU type detection"},
        {0x22, "FPU detection"},
        {0x24, "Serial port detection"},
        {0x25, "Parallel port detection"},
        {0x30, "RAM test start"},
        {0x31, "RAM test done"},
        {0x32, "RAM test canceled"},
        {0x40, "ROM extension scan start"},
        {0x41, "ROM extension found: initializing it"},
        {0x42, "ROM extension initialized"},
        {0x43, "ROM extension scan done"},
        {0x52, "ERROR: CPU test failed"},
        {0x54, "ERROR: low 32 KiB RAM test failed"},
        {0x55, "ERROR: RAM test failed"},
        {0x60, "ERROR: keyboard controller output buffer won't empty"},
        {0x61, "ERROR: can't send a command to the keyboard controller"},
        {0x62, "ERROR: keyboard controller self test failed"},
        {0x63, "ERROR: keyboard interface test failed"},
        {0x70, "ERROR: keyboard BAT test failed"},
        {0x71, "ERROR: keyboard disable command failed"},
        {0x72, "ERROR: keyboard enable command failed"},
        {0, NULL}};

static const post_code_t codes_bochs[] = {
        {0x00, "Keyboard init: flushing the controller buffers"},
        {0x01, "Keyboard init: waiting for the controller self test result"},
        {0x10, "Keyboard init: waiting for the controller input buffer"},
        {0x11, "Keyboard init: waiting for the interface test result"},
        {0x20, "Keyboard init: keyboard reset sent, waiting for the buffer"},
        {0x21, "Keyboard init: waiting for the keyboard ACK"},
        {0x31, "Keyboard init: waiting for the keyboard BAT result"},
        {0x40, "Keyboard init: disable keyboard sent"},
        {0x41, "Keyboard init: waiting for the disable ACK"},
        {0x50, "Keyboard init: writing the controller mode"},
        {0x60, "Keyboard init: mode byte sent"},
        {0x70, "Keyboard init: enable keyboard sent"},
        {0x71, "Keyboard init: waiting for the enable ACK"},
        {0x77, "Keyboard init done (the last code Bochs BIOS shows)"},
        {0, NULL}};

static const post_code_t codes_ami[] = {
        {0x00, "Passing control to INT 19h boot loader"},
        {0x03, "NMI disabled; chipset initialization next"},
        {0x04, "Checking for soft reset or power on"},
        {0x05, "BIOS stack set; disabling cache"},
        {0x06, "Uncompressing POST code"},
        {0x07, "CPU and CPU data area initialization"},
        {0x08, "CMOS checksum calculation"},
        {0x0a, "CMOS checksum done; CMOS status register init"},
        {0x0b, "Keyboard controller BAT test next"},
        {0x0c, "Keyboard controller BAT result verified"},
        {0x0e, "Keyboard controller test done; input devices init"},
        {0x0f, "Keyboard controller command byte written"},
        {0x10, "Keyboard controller pin 23/24 blocking"},
        {0x11, "Checking End/Ins keys pressed at power on"},
        {0x12, "Disabling DMA and interrupt controllers"},
        {0x13, "Video disabled; chipset initialization"},
        {0x14, "8254 timer test"},
        {0x19, "Memory refresh line test"},
        {0x1a, "Memory refresh period test"},
        {0x20, "Base 64 KB memory test"},
        {0x23, "Reading 8042 input port; interrupt vector table"},
        {0x24, "Interrupt vectors / power management init"},
        {0x25, "Interrupt vector initialization done"},
        {0x27, "Initialization before setting the video mode"},
        {0x28, "Setting monochrome / color video mode"},
        {0x2a, "Bus initialization"},
        {0x2b, "Passing control to the video ROM"},
        {0x2c, "Looking for an EGA/VGA ROM"},
        {0x2d, "Video ROM returned"},
        {0x2e, "Checking for a mono/color adapter"},
        {0x2f, "Alternate adapter memory test"},
        {0x30, "Video adapter tests done"},
        {0x34, "Video mode check done"},
        {0x38, "Bus input, IPL and general device init"},
        {0x39, "Displaying bus initialization errors"},
        {0x3a, "Displaying the \"Hit DEL\" message"},
        {0x3b, "Virtual mode memory test next"},
        {0x40, "Preparing descriptor tables"},
        {0x42, "Entering protected mode"},
        {0x43, "Protected mode: interrupts enabled for diagnostics"},
        {0x44, "Checking memory wrap-around at 0:0"},
        {0x45, "Sizing total memory"},
        {0x46, "Writing test patterns in extended memory"},
        {0x47, "Writing test patterns in base memory"},
        {0x48, "Finding memory below 1 MB"},
        {0x49, "Finding memory above 1 MB"},
        {0x4b, "Checking soft or hard reset"},
        {0x4c, "Clearing memory below 1 MB (soft reset)"},
        {0x4d, "Clearing memory above 1 MB (soft reset)"},
        {0x4e, "Saving memory size"},
        {0x4f, "Memory test start; showing memory size"},
        {0x50, "Memory test below 1 MB"},
        {0x51, "Memory test above 1 MB"},
        {0x52, "Memory test done; saving memory size"},
        {0x53, "Saving CPU registers; back to real mode"},
        {0x54, "Real mode; disabling A20, parity and NMI"},
        {0x57, "Adjusting memory size (relocation/shadow)"},
        {0x58, "Clearing the \"Hit DEL\" message"},
        {0x59, "DMA and interrupt controller tests"},
        {0x60, "DMA page register test passed"},
        {0x62, "DMA #1 base register test passed"},
        {0x65, "DMA #2 base register test passed"},
        {0x66, "DMA programmed; 8259 initialization"},
        {0x67, "8259 initialization done"},
        {0x80, "Keyboard test; checking for stuck keys"},
        {0x81, "Keyboard reset"},
        {0x82, "Keyboard controller interface test done"},
        {0x83, "Keyboard command byte written"},
        {0x84, "Lock key check"},
        {0x85, "Memory size checked against CMOS"},
        {0x86, "Password check; before setup"},
        {0x87, "CMOS setup"},
        {0x88, "Back from CMOS setup; clearing the screen"},
        {0x89, "Programming after setup"},
        {0x8b, "Power-on message"},
        {0x8c, "Mouse and setup options init"},
        {0x8d, "Hard disk reset"},
        {0x8f, "Floppy setup done; hard disk check"},
        {0x91, "Hard disk setup"},
        {0x95, "Option ROMs from C800h"},
        {0x96, "Before passing control to an option ROM"},
        {0x97, "Option ROM returned"},
        {0x98, "Option ROM check done"},
        {0x99, "Timer and printer base addresses"},
        {0x9a, "Serial port base addresses"},
        {0x9b, "Coprocessor initialization"},
        {0x9c, "Before coprocessor initialization"},
        {0x9d, "Coprocessor initialized"},
        {0x9e, "Extended keyboard, keypad and Num Lock"},
        {0xa2, "Displaying soft errors"},
        {0xa3, "Keyboard typematic rate"},
        {0xa4, "Memory wait states"},
        {0xa5, "Clearing the screen; parity and NMI on"},
        {0xa7, "Before the option ROM at E000h"},
        {0xa8, "Option ROM at E000h returned"},
        {0xa9, "Back from E000h ROM"},
        {0xaa, "Displaying the system configuration"},
        {0xb0, "System configuration displayed"},
        {0xb1, "Copying code to its areas"},
        {0, NULL}};

/* Award Modular BIOS 4.5x */
static const post_code_t codes_award[] = {
        {0x01, "CPU test 1: CPU status"},
        {0x02, "CPU test 2: CPU registers"},
        {0x03, "Chip init: NMI, DMA, video, timer off"},
        {0x04, "Memory refresh toggle test"},
        {0x05, "Blank video; keyboard init"},
        {0x07, "CMOS interface and battery test"},
        {0x08, "Low memory setup: chipset, first 64 KB test"},
        {0x09, "Early cache initialization"},
        {0x0a, "Interrupt vector table"},
        {0x0b, "CMOS checksum; defaults if bad"},
        {0x0c, "Keyboard initialization"},
        {0x0d, "Video: CPU clock, CMOS video type, adapter init"},
        {0x0e, "Video memory test; screen; shadow"},
        {0x0f, "DMA #1 test; BIOS checksum; keyboard controller"},
        {0x10, "DMA #2 test"},
        {0x11, "DMA page registers test"},
        {0x14, "8254 timer counter 2 test"},
        {0x15, "8259 #1 mask bits test"},
        {0x16, "8259 #2 mask bits test"},
        {0x17, "8259 function test"},
        {0x19, "Stuck NMI (parity / I/O check) test"},
        {0x1a, "Displaying the CPU clock"},
        {0x1e, "EISA slots test"},
        {0x1f, "EISA mode"},
        {0x20, "System board devices / slot 0"},
        {0x30, "Base and extended memory size"},
        {0x31, "Memory test: base 256-640 KB and extended"},
        {0x32, "EISA adapter memory test"},
        {0x3c, "Setup prompt (Del)"},
        {0x3d, "PS/2 mouse initialization"},
        {0x3e, "Cache controller setup"},
        {0x3f, "Shadow RAM setup"},
        {0x41, "Floppy drives and controller"},
        {0x42, "Hard disks and controller"},
        {0x43, "Serial, parallel and game ports"},
        {0x45, "Math coprocessor"},
        {0x4e, "Manufacturing loop / displaying messages"},
        {0x4f, "Security (password) check"},
        {0x50, "Writing CMOS; clearing the screen"},
        {0x51, "Pre-boot: parity, NMI, cache on"},
        {0x52, "Option ROMs C8000h-F7FFFh"},
        {0x53, "Time of day in the BIOS data area"},
        {0x60, "Boot sector virus protection"},
        {0x61, "Boot speed"},
        {0x62, "Num Lock"},
        {0x63, "Boot attempt"},
        {0xb0, "Spurious interrupt in protected mode"},
        {0xb1, "Unclaimed NMI"},
        {0xbe, "Chipset defaults"},
        {0xbf, "Chipset registers from CMOS"},
        {0xc0, "Early: chipset cache off"},
        {0xc1, "Early: memory presence test"},
        {0xc3, "Early: BIOS decompression"},
        {0xc5, "Early: shadow"},
        {0xc6, "Early: cache presence test"},
        {0xcf, "CMOS check"},
        {0xff, "Boot (INT 19h)"},
        {0, NULL}};

/* Award (Phoenix-Award) BIOS 6.0 */
static const post_code_t codes_award6[] = {
        {0x01, "Expanding Xgroup code"},
        {0x03, "Super I/O early init"},
        {0x05, "Blank screen; clear CMOS error flag"},
        {0x07, "8042 interface init and self test"},
        {0x08, "Special keyboard controller test"},
        {0x0a, "Mouse off; keyboard autodetect"},
        {0x0e, "F000h shadow checksum"},
        {0x10, "Flash type detection"},
        {0x12, "CMOS circuitry test"},
        {0x14, "Chipset defaults"},
        {0x16, "Clock generator early init"},
        {0x18, "CPU detection"},
        {0x1b, "Interrupt vector table"},
        {0x1c, "Early power management"},
        {0x1f, "Keyboard matrix"},
        {0x21, "Hardware power management"},
        {0x23, "CMOS validity; reading the clock"},
        {0x24, "PCI and PnP resource map"},
        {0x25, "Early PCI initialization"},
        {0x26, "Clock generator"},
        {0x27, "INT 09h buffer"},
        {0x29, "CPU MTRRs"},
        {0x2b, "Video BIOS"},
        {0x2d, "Option ROMs; showing CPU type and speed"},
        {0x33, "Keyboard reset"},
        {0x35, "DMA channel 0 test"},
        {0x37, "DMA channel 1 test"},
        {0x39, "DMA page registers test"},
        {0x3c, "8254 test"},
        {0x3e, "8259 mask bits test"},
        {0x43, "8259 function test"},
        {0x47, "EISA slots"},
        {0x49, "Total memory"},
        {0x4e, "MTRRs / cache"},
        {0x50, "USB"},
        {0x52, "Memory test"},
        {0x55, "Number of processors"},
        {0x57, "PnP logo; early PnP init"},
        {0x59, "Anti-virus init"},
        {0x5b, "AWDFLASH prompt"},
        {0x5d, "On-board Super I/O and audio"},
        {0x60, "Setup may be entered"},
        {0x63, "Keyboard reset"},
        {0x65, "PS/2 mouse"},
        {0x67, "Memory size for INT 15h"},
        {0x69, "L2 cache on"},
        {0x6b, "Chipset registers from setup"},
        {0x6d, "ISA PnP resources"},
        {0x6f, "Floppy controller"},
        {0x75, "IDE devices"},
        {0x77, "Serial and parallel ports"},
        {0x7a, "Coprocessor"},
        {0x7f, "Back to text mode; showing errors"},
        {0x82, "Chipset power management hook"},
        {0x83, "Saving stack data to CMOS"},
        {0x84, "ISA PnP boot devices"},
        {0x85, "USB final init; text mode"},
        {0x89, "PCI IRQs; ACPI table"},
        {0x8b, "Adapter ROMs"},
        {0x8d, "Parity check; APM"},
        {0x8f, "Clearing IRQ noise"},
        {0x93, "Boot sector read for anti-virus"},
        {0x94, "L2 cache; boot speed; chipset final init"},
        {0x95, "Keyboard LEDs and typematic rate"},
        {0x96, "MP table, ESCD; CPU features"},
        {0xc0, "Early chipset init"},
        {0xc1, "Memory detection"},
        {0xc3, "BIOS decompression to RAM"},
        {0xc5, "BIOS copied to shadow RAM"},
        {0xcf, "CMOS read/write test"},
        {0xff, "Boot (INT 19h)"},
        {0, NULL}};

/* Phoenix BIOS 4.0 */
static const post_code_t codes_phoenix[] = {
        {0x02, "Verify real mode"},
        {0x03, "Disable NMI"},
        {0x04, "Get CPU type"},
        {0x06, "System hardware init"},
        {0x07, "Shadow off; running from ROM"},
        {0x08, "Chipset init with POST values"},
        {0x09, "IN POST flag set"},
        {0x0a, "CPU registers init"},
        {0x0b, "CPU cache on"},
        {0x0c, "Cache init"},
        {0x0e, "I/O component init"},
        {0x0f, "Local bus IDE init"},
        {0x10, "Power management init"},
        {0x11, "Alternate registers with POST values"},
        {0x12, "CPU control word (warm boot)"},
        {0x13, "PCI bus mastering devices"},
        {0x14, "Keyboard controller init"},
        {0x16, "BIOS ROM checksum"},
        {0x17, "Cache init before memory autosize"},
        {0x18, "8254 timer init"},
        {0x1a, "8237 DMA init"},
        {0x1c, "Interrupt controller reset"},
        {0x20, "DRAM refresh test"},
        {0x22, "8742 keyboard controller test"},
        {0x24, "ES to 4 GB"},
        {0x26, "A20 on"},
        {0x28, "DRAM autosize"},
        {0x29, "POST memory manager"},
        {0x2a, "Clearing 512 KB base RAM"},
        {0x2c, "RAM failure on address line"},
        {0x2e, "RAM failure on low byte data bits"},
        {0x2f, "Cache on before BIOS shadow"},
        {0x30, "RAM failure on high byte data bits"},
        {0x32, "CPU bus clock test"},
        {0x33, "Phoenix Dispatch Manager"},
        {0x36, "Warm start shutdown"},
        {0x38, "Shadowing the system BIOS"},
        {0x3a, "Cache autosize"},
        {0x3c, "Advanced chipset configuration"},
        {0x3d, "Alternate registers from CMOS"},
        {0x42, "Interrupt vectors"},
        {0x45, "POST device init"},
        {0x46, "ROM copyright notice check"},
        {0x48, "Video configuration vs CMOS"},
        {0x49, "PCI bus and devices"},
        {0x4a, "Video adapters init"},
        {0x4b, "QuietBoot start"},
        {0x4c, "Shadowing the video BIOS"},
        {0x4e, "BIOS copyright notice"},
        {0x50, "CPU type and speed"},
        {0x51, "EISA board"},
        {0x52, "Keyboard test"},
        {0x54, "Key click"},
        {0x58, "Unexpected interrupts test"},
        {0x59, "POST display service"},
        {0x5a, "\"Press F2 to enter SETUP\""},
        {0x5b, "CPU cache off"},
        {0x5c, "RAM 512-640 KB test"},
        {0x60, "Extended memory test"},
        {0x62, "Extended memory address lines test"},
        {0x64, "UserPatch1"},
        {0x66, "Advanced cache registers"},
        {0x67, "Multiprocessor APIC"},
        {0x68, "External and CPU caches on"},
        {0x69, "SMM area"},
        {0x6a, "L2 cache size"},
        {0x6b, "Custom defaults"},
        {0x6c, "Shadow area message"},
        {0x6e, "UMB recovery address"},
        {0x70, "Error messages"},
        {0x72, "Configuration errors check"},
        {0x76, "Keyboard errors check"},
        {0x7c, "Hardware interrupt vectors"},
        {0x7e, "Coprocessor init"},
        {0x80, "On-board Super I/O off"},
        {0x81, "Late POST device init"},
        {0x82, "External serial ports"},
        {0x83, "IDE controllers"},
        {0x84, "External parallel ports"},
        {0x85, "PnP ISA devices"},
        {0x86, "On-board I/O ports again"},
        {0x87, "Motherboard configurable devices"},
        {0x88, "BIOS data area"},
        {0x89, "NMI on"},
        {0x8a, "Extended BIOS data area"},
        {0x8b, "PS/2 mouse"},
        {0x8c, "Floppy controller"},
        {0x8f, "Number of ATA drives"},
        {0x90, "Hard disk controllers"},
        {0x91, "Local bus hard disk controllers"},
        {0x92, "UserPatch2"},
        {0x93, "MP table"},
        {0x95, "CD-ROM boot"},
        {0x96, "Clear huge ES"},
        {0x97, "MP table fix-up"},
        {0x98, "Searching for option ROMs"},
        {0x99, "SMART drive check"},
        {0x9a, "Shadowing option ROMs"},
        {0x9c, "Power management"},
        {0x9d, "Security engine"},
        {0x9e, "Hardware interrupts on"},
        {0x9f, "Number of ATA and SCSI drives"},
        {0xa0, "Time of day"},
        {0xa2, "Key lock check"},
        {0xa4, "Typematic rate"},
        {0xa8, "Erasing the F2 prompt"},
        {0xaa, "Scanning for F2"},
        {0xac, "Entering SETUP"},
        {0xae, "Clearing the boot flag"},
        {0xb0, "Error check"},
        {0xb2, "POST done: preparing to boot"},
        {0xb4, "One short beep before boot"},
        {0xb5, "QuietBoot end"},
        {0xb6, "Password check"},
        {0xb9, "Boot preparation"},
        {0xba, "DMI parameters"},
        {0xbb, "PnP option ROMs"},
        {0xbc, "Clearing parity checkers"},
        {0xbd, "MultiBoot menu"},
        {0xbe, "Clearing the screen"},
        {0xbf, "Virus and backup reminders"},
        {0xc0, "Boot with INT 19h"},
        {0xc1, "POST error manager"},
        {0xc2, "Error logging"},
        {0xc3, "Error display"},
        {0xc4, "System error handler"},
        {0xd2, "Unknown interrupt"},
        {0, NULL}};

static const struct {
        const char *name;
        const post_code_t *codes;
        int exact;
} bioses[POST_BIOS_COUNT] = {
        [POST_BIOS_UNKNOWN] = {"Unknown BIOS", NULL, 0},
        [POST_BIOS_AMI] = {"AMI BIOS", codes_ami, 0},
        [POST_BIOS_AWARD] = {"Award BIOS 4.5x", codes_award, 0},
        [POST_BIOS_AWARD6] = {"Award BIOS 6.0", codes_award6, 0},
        [POST_BIOS_PHOENIX] = {"Phoenix BIOS", codes_phoenix, 0},
        [POST_BIOS_BOCHS] = {"Bochs BIOS", codes_bochs, 1},
        [POST_BIOS_XT8088] = {"XT 8088 BIOS (Sergey Kiselev)", codes_xt8088, 1},
        [POST_BIOS_METAPC_TEST] = {"MetaPC test BIOS", codes_metapc_test, 1},
};

const char *post_card_bios_name(int bios) {
        if (bios < 0 || bios >= POST_BIOS_COUNT)
                bios = POST_BIOS_UNKNOWN;
        return bioses[bios].name;
}

const char *post_card_describe(int bios, uint8_t code) {
        if (bios <= 0 || bios >= POST_BIOS_COUNT)
                return NULL;
        for (const post_code_t *c = bioses[bios].codes; c && c->text; c++)
                if (c->code == code)
                        return c->text;
        return NULL;
}

int post_card_table_exact(int bios) { return bios > 0 && bios < POST_BIOS_COUNT && bioses[bios].exact; }

static int rom_has(const uint8_t *rom, uint32_t size, const char *s) {
        size_t n = strlen(s);
        if (!rom || size < n)
                return 0;
        for (uint32_t i = 0; i + n <= size; i++)
                if (rom[i] == (uint8_t)s[0] && !memcmp(rom + i, s, n))
                        return 1;
        return 0;
}

int post_card_detect_bios(const uint8_t *rom, uint32_t size) {
        if (rom_has(rom, size, "MetaPC test BIOS"))
                return POST_BIOS_METAPC_TEST;
        if (rom_has(rom, size, "XT 8088 BIOS") || rom_has(rom, size, "Sergey Kiselev"))
                return POST_BIOS_XT8088;
        if (rom_has(rom, size, "The Bochs Project"))
                return POST_BIOS_BOCHS;
        /* Phoenix-Award BIOSes are Award 6.0 ones */
        if (rom_has(rom, size, "Award") || rom_has(rom, size, "AWARD")) {
                if (rom_has(rom, size, "v6.0") || rom_has(rom, size, "Phoenix - Award") ||
                    rom_has(rom, size, "Phoenix - AwardBIOS"))
                        return POST_BIOS_AWARD6;
                return POST_BIOS_AWARD;
        }
        if (rom_has(rom, size, "Phoenix") || rom_has(rom, size, "PHOENIX"))
                return POST_BIOS_PHOENIX;
        if (rom_has(rom, size, "American Megatrends") || rom_has(rom, size, "AMIBIOS") || rom_has(rom, size, "AMI BIOS"))
                return POST_BIOS_AMI;
        return POST_BIOS_UNKNOWN;
}

/* ---------------------------------------------------------------- the recorded codes */

/* The emulation thread writes, the window reads: a short spinlock keeps them apart. */
static volatile int lock_flag;
static post_card_state_t card;
static uint64_t reset_base;
static uint64_t (*clock_us)(void);

static void lock(void) {
        while (__atomic_test_and_set(&lock_flag, __ATOMIC_ACQUIRE))
                ;
}

static void unlock(void) { __atomic_clear(&lock_flag, __ATOMIC_RELEASE); }

static uint64_t since_reset(void) {
        uint64_t now = clock_us ? clock_us() : 0;
        return now >= reset_base ? now - reset_base : 0;
}

static void add_entry(const post_card_entry_t *e) {
        if (card.count == POST_CARD_HISTORY) {
                memmove(card.entries, card.entries + 1, (POST_CARD_HISTORY - 1) * sizeof(card.entries[0]));
                card.count--;
        }
        card.entries[card.count++] = *e;
}

void post_card_set_clock(uint64_t (*clock)(void)) {
        lock();
        clock_us = clock;
        reset_base = clock ? clock() : 0;
        unlock();
}

void post_card_write(uint8_t val) {
        uint64_t t = since_reset();
        lock();
        card.writes++;
        post_card_entry_t *last = card.count ? &card.entries[card.count - 1] : NULL;
        if (card.has_code && card.code == val && last && !last->reset && last->code == val) {
                last->repeats++;
        } else {
                post_card_entry_t e = {val, 0, 0, t};
                add_entry(&e);
                card.code = val;
                card.code_us = t;
                card.has_code = 1;
        }
        unlock();
}

void post_card_reset(const uint8_t *rom, uint32_t size) {
        int bios = post_card_detect_bios(rom, size);
        uint64_t now = clock_us ? clock_us() : 0;
        lock();
        reset_base = now;
        card.resets++;
        card.bios = bios;
        card.has_code = 0;
        card.code_us = 0;
        post_card_entry_t e = {0, 1, 0, 0};
        if (card.count && card.entries[card.count - 1].reset)
                card.entries[card.count - 1].repeats++;
        else
                add_entry(&e);
        unlock();
}

void post_card_clear(void) {
        lock();
        card.count = 0;
        unlock();
}

void post_card_snapshot(post_card_state_t *state) {
        uint64_t now = since_reset();
        lock();
        *state = card;
        unlock();
        state->now_us = now;
}
