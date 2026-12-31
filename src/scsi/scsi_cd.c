#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "ibm.h"
#include "ide.h"
#include "ide_atapi.h"
#include "scsi.h"
#include "scsi_cd.h"
#include "cdrom-recorder.h"
#include "sound.h"
#include "sound_drives.h"
#include "timer.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))

#define BUFFER_SIZE (256 * 1024)

#define MAX_NR_SECTORS 16

enum { CMD_POS_IDLE = 0, CMD_POS_WAIT, CMD_POS_START_SECTOR, CMD_POS_TRANSFER, CMD_POS_COMPLETE };

/* ATAPI Commands */
#define GPCMD_TEST_UNIT_READY 0x00
#define GPCMD_REQUEST_SENSE 0x03
#define GPCMD_READ_6 0x08
#define GPCMD_INQUIRY 0x12
#define GPCMD_MODE_SELECT_6 0x15
#define GPCMD_MODE_SENSE_6 0x1a
#define GPCMD_START_STOP_UNIT 0x1b
#define GPCMD_PREVENT_REMOVAL 0x1e
#define GPCMD_READ_CDROM_CAPACITY 0x25
#define GPCMD_READ_10 0x28
#define GPCMD_SEEK 0x2b
#define GPCMD_READ_SUBCHANNEL 0x42
#define GPCMD_READ_TOC_PMA_ATIP 0x43
#define GPCMD_READ_HEADER 0x44
#define GPCMD_PLAY_AUDIO_10 0x45
#define GPCMD_PLAY_AUDIO_MSF 0x47
#define GPCMD_GET_EVENT_STATUS_NOTIFICATION 0x4a
#define GPCMD_PAUSE_RESUME 0x4b
#define GPCMD_STOP_PLAY_SCAN 0x4e
#define GPCMD_GET_CONFIGURATION 0x46
#define GPCMD_READ_DISC_INFORMATION 0x51
#define GPCMD_MODE_SELECT_10 0x55
#define GPCMD_MODE_SENSE_10 0x5a
#define GPCMD_PLAY_AUDIO_12 0xa5
#define GPCMD_READ_12 0xa8
#define GPCMD_SEND_KEY 0xa3
#define GPCMD_REPORT_KEY 0xa4
#define GPCMD_READ_DVD_STRUCTURE 0xad
#define GPCMD_SET_SPEED 0xbb
#define GPCMD_MECHANISM_STATUS 0xbd
#define GPCMD_READ_CD 0xbe
/* CD-R/RW recorders */
#define GPCMD_WRITE_10 0x2a
#define GPCMD_SYNCHRONIZE_CACHE 0x35
#define GPCMD_READ_TRACK_INFORMATION 0x52
#define GPCMD_RESERVE_TRACK 0x53
#define GPCMD_SEND_OPC_INFORMATION 0x54
#define GPCMD_CLOSE_TRACK_SESSION 0x5b
#define GPCMD_READ_BUFFER_CAPACITY 0x5c
#define GPCMD_SEND_CUE_SHEET 0x5d
#define GPCMD_BLANK 0xa1
#define GPCMD_WRITE_12 0xaa
/* DVD recorders */
#define GPCMD_FORMAT_UNIT 0x04
#define GPCMD_READ_FORMAT_CAPACITIES 0x23
#define GPCMD_GET_PERFORMANCE 0xac
#define GPCMD_SET_STREAMING 0xb6
#define GPCMD_SEND_DVD_STRUCTURE 0xbf

/* Mode page codes for mode sense/set */
#define GPMODE_R_W_ERROR_PAGE 0x01
#define GPMODE_WRITE_PARAMETERS_PAGE 0x05
#define GPMODE_CDROM_PAGE 0x0d
#define GPMODE_CDROM_AUDIO_PAGE 0x0e
#define GPMODE_CAPABILITIES_PAGE 0x2a
#define GPMODE_ALL_PAGES 0x3f

/* ATAPI Sense Keys */
#define SENSE_NONE 0
#define SENSE_NOT_READY 2
#define SENSE_ILLEGAL_REQUEST 5
#define SENSE_UNIT_ATTENTION 6

#define ASCQ_AUDIO_PLAY_OPERATION_IN_PROGRESS 0x11
#define ASCQ_AUDIO_PLAY_OPERATION_PAUSED 0x12
#define ASCQ_AUDIO_PLAY_OPERATION_COMPLETED 0x13

/* Tell RISC OS that we have a 4x CD-ROM drive (600kb/sec data, 706kb/sec raw).
   Not that it means anything */
#define CDROM_SPEED 706

/* Event notification classes for GET EVENT STATUS NOTIFICATION */
#define GESN_NO_EVENTS 0
#define GESN_OPERATIONAL_CHANGE 1
#define GESN_POWER_MANAGEMENT 2
#define GESN_EXTERNAL_REQUEST 3
#define GESN_MEDIA 4
#define GESN_MULTIPLE_HOSTS 5
#define GESN_DEVICE_BUSY 6

/* Event codes for MEDIA event status notification */
#define MEC_NO_CHANGE 0
#define MEC_EJECT_REQUESTED 1
#define MEC_NEW_MEDIA 2
#define MEC_MEDIA_REMOVAL 3       /* only for media changers */
#define MEC_MEDIA_CHANGED 4       /* only for media changers */
#define MEC_BG_FORMAT_COMPLETED 5 /* MRW or DVD+RW b/g format completed */
#define MEC_BG_FORMAT_RESTARTED 6 /* MRW or DVD+RW b/g format restarted */
#define MS_TRAY_OPEN 1
#define MS_MEDIA_PRESENT 2

#define CHECK_READY 2
#define ALLOW_UA 1

/* Table of all ATAPI commands and their flags, needed for the new disc change / not ready handler. */
static uint8_t atapi_cmd_table[0x100] = {
        [GPCMD_TEST_UNIT_READY] = CHECK_READY,
        [GPCMD_REQUEST_SENSE] = ALLOW_UA,
        [GPCMD_READ_6] = CHECK_READY,
        [GPCMD_INQUIRY] = ALLOW_UA,
        [GPCMD_MODE_SELECT_6] = 0,
        [GPCMD_MODE_SENSE_6] = 0,
        [GPCMD_START_STOP_UNIT] = 0,
        [GPCMD_PREVENT_REMOVAL] = CHECK_READY,
        [GPCMD_READ_CDROM_CAPACITY] = CHECK_READY,
        [GPCMD_READ_10] = CHECK_READY,
        [GPCMD_SEEK] = CHECK_READY,
        [GPCMD_READ_SUBCHANNEL] = CHECK_READY,
        [GPCMD_READ_TOC_PMA_ATIP] = CHECK_READY | ALLOW_UA, /* Read TOC - can get through UNIT_ATTENTION, per VIDE-CDD.SYS */
        [GPCMD_READ_HEADER] = CHECK_READY,
        [GPCMD_PLAY_AUDIO_10] = CHECK_READY,
        [GPCMD_PLAY_AUDIO_MSF] = CHECK_READY,
        [GPCMD_GET_EVENT_STATUS_NOTIFICATION] = ALLOW_UA,
        [GPCMD_PAUSE_RESUME] = CHECK_READY,
        [GPCMD_STOP_PLAY_SCAN] = CHECK_READY,
        [GPCMD_READ_DISC_INFORMATION] = CHECK_READY,
        [GPCMD_MODE_SELECT_10] = 0,
        [GPCMD_MODE_SENSE_10] = 0,
        [GPCMD_PLAY_AUDIO_12] = CHECK_READY,
        [GPCMD_READ_12] = CHECK_READY,
        [GPCMD_GET_CONFIGURATION] = ALLOW_UA,    /* DVD models only */
        [GPCMD_SEND_KEY] = 0,                    /* DVD models only */
        [GPCMD_REPORT_KEY] = 0,                  /* DVD models only; RPC state works without a disc */
        [GPCMD_READ_DVD_STRUCTURE] = CHECK_READY, /* DVD models only */
        [GPCMD_SET_SPEED] = 0,
        [GPCMD_MECHANISM_STATUS] = 0,
        [GPCMD_READ_CD] = CHECK_READY,
        [GPCMD_WRITE_10] = CHECK_READY,              /* Recorder models only */
        [GPCMD_WRITE_12] = CHECK_READY,              /* Recorder models only */
        [GPCMD_SYNCHRONIZE_CACHE] = 0,               /* Recorder models only */
        [GPCMD_READ_TRACK_INFORMATION] = CHECK_READY, /* Recorder models only */
        [GPCMD_RESERVE_TRACK] = CHECK_READY,          /* Recorder models only */
        [GPCMD_SEND_OPC_INFORMATION] = CHECK_READY,   /* Recorder models only */
        [GPCMD_CLOSE_TRACK_SESSION] = CHECK_READY,    /* Recorder models only */
        [GPCMD_READ_BUFFER_CAPACITY] = 0,             /* Recorder models only */
        [GPCMD_SEND_CUE_SHEET] = CHECK_READY,         /* Recorder models only */
        [GPCMD_BLANK] = CHECK_READY,                  /* Recorder models only */
        [GPCMD_FORMAT_UNIT] = CHECK_READY,            /* Recorder models only */
        [GPCMD_READ_FORMAT_CAPACITIES] = 0,           /* Recorder models only; says when there is no disc */
        [GPCMD_GET_PERFORMANCE] = CHECK_READY,        /* Recorder models only */
        [GPCMD_SET_STREAMING] = 0,                    /* Recorder models only */
        [GPCMD_SEND_DVD_STRUCTURE] = CHECK_READY      /* Recorders of dual layer DVDs only */
};

#define IMPLEMENTED 1

static uint8_t mode_sense_pages[0x40] = {[GPMODE_R_W_ERROR_PAGE] = IMPLEMENTED,
                                         [GPMODE_WRITE_PARAMETERS_PAGE] = IMPLEMENTED, /* Recorder models only */
                                         [GPMODE_CDROM_PAGE] = IMPLEMENTED,
                                         [GPMODE_CDROM_AUDIO_PAGE] = IMPLEMENTED,
                                         [GPMODE_CAPABILITIES_PAGE] = IMPLEMENTED,
                                         [GPMODE_ALL_PAGES] = IMPLEMENTED};

uint8_t mode_pages_in[256][256];
#define PAGE_CHANGEABLE 1
#define PAGE_CHANGED 2
static uint8_t page_flags[256] = {
        [GPMODE_R_W_ERROR_PAGE] = 0,
        [GPMODE_CDROM_PAGE] = 0,
        [GPMODE_CDROM_AUDIO_PAGE] = PAGE_CHANGEABLE,
        [GPMODE_CAPABILITIES_PAGE] = 0,
};

extern int cd_status;

typedef struct scsi_cd_data_t {
        uint8_t data_in[BUFFER_SIZE];
        uint8_t data_out[BUFFER_SIZE];

        int blocks;

        int cmd_pos, new_cmd_pos;
        pc_timer_t callback_timer;
        int wait_time;
        scsi_bus_t *bus;

        int addr, len;
        int sector_pos;

        uint8_t buf[512];

        uint8_t status;

        int data_pos_read, data_pos_write;
        int data_bytes_read, bytes_expected;

        int cdlen, cdpos;

        int bytes_received, bytes_required;

        int sense_key, asc, ascq;

        int id;

        int received_cdb;
        uint8_t cdb[CDB_MAX_LEN];

        int prev_status;
        int cd_status;

        uint8_t prefix_len;
        uint8_t page_current;

        int is_atapi;
        atapi_device_t *atapi_dev;

        int pio_mode, mdma_mode;

        int short_seek, long_seek;
        int max_speed, cur_speed;

        int cur_model;

        /* Recorder models */
        uint8_t write_params[2 + 0x32]; /* Mode page 05h */
        int cur_write_speed;     /* CDs, in x of 176 kB/s */
        int cur_dvd_write_speed; /* DVDs, in x of 1385 kB/s */
        int asked_kbps;          /* a model with a list of write speeds: the last one asked, 0 for the most */
        uint32_t wr_lba, wr_left, wr_chunk; /* WRITE in progress */
        int wr_block_size;                  /* bytes of a block of that WRITE */
        int test_writing;                   /* a test write goes on, past its first WRITE */
        uint32_t test_lba;                  /* where the last one ended */

        int media_event; /* a disc went in: GET EVENT STATUS NOTIFICATION says so once */
} scsi_cd_data_t;

/* Recorders: wait at the write speed while writing (else writes take no time). */
int cd_write_pacing = 0;

/* Buffer a generic recorder says it has, in KB. */
#define CD_BUFFER_KB 2048

static scsi_cd_data_t *cd_data = NULL;

static void write_params_reset(scsi_cd_data_t *data);
static int dvd_recordable(scsi_cd_data_t *data, cd_recordable_t *info);

/*Note - all transfer speeds currently assume CAV behaviour. Drives above about 8x
  should use CLV instead, but this is not currently supported.*/
static struct {
        int speed;
        int short_seek;
        int long_seek;
} cd_speeds[] = {
        {1, 240, 1446}, {2, 160, 1000}, {3, 150, 900}, {4, 112, 675}, {6, 112, 675}, {8, 112, 675},
        {12, 75, 400},  {16, 58, 350},  {20, 50, 300}, {24, 45, 270}, {32, 45, 270}, {36, 45, 270},
        {40, 50, 300},  {44, 50, 300},  {48, 50, 300}, {52, 45, 270}, {56, 45, 270}, {72, 45, 270},
};

int cd_speed;

int cd_get_speed(int i) { return cd_speeds[i].speed; }

void cd_set_speed(int speed) {
        if (cd_data) {
                int c = 0;

                while (1) {
                        if (cd_speeds[c].speed == speed)
                                break;
                        if (cd_speeds[c].speed >= MAX_CD_SPEED)
                                break;

                        c++;
                }

                cd_data->max_speed = speed;
                cd_data->cur_speed = speed;
                cd_data->short_seek = cd_speeds[c].short_seek;
                cd_data->long_seek = cd_speeds[c].long_seek;
        }
}

/* What a real recorder writes: its speeds on each media, in x10, fastest first; no speed, not that media. */
typedef struct {
        int buffer_kb;
        uint16_t speeds[CD_MEDIA_LAST + 1][8];
} cd_writer_t;

/* The models of real recorders. They are told apart by their INQUIRY and IDENTIFY strings, buffer, media and write
   speeds, all from the sources named here; what else they say, and do, is what the generic recorders do. The
   commands of their makers, and whatever they do that the generic ones don't (DVD-RAM...), are not there. Their
   serial numbers are blank: none of the sources has one. */

/* INQUIRY: "PLEXTOR CD-R PX-W1210A" in the PlexWriter 12/10/32A Operation Manual (model PX-W1210TA), with the
   spaces that Linux shows for the PX-W8432T and the PX-W2410A, and firmware 1.07 of
   https://www.cdrinfo.com/d7/content/plexwriter-px-w1210a-cd-rw?page=1; speeds and buffer from that manual,
   https://theretroweb.com/storage/documentation/121032a-68cd0858cd55f265645227.pdf */
static const cd_writer_t plextor_w1210a = {
        2048, {[CD_MEDIA_CDR] = {120, 80, 40, 10}, [CD_MEDIA_CDRW] = {100, 80, 40, 20}}};

/* INQUIRY from the kernel log in https://www.cs.helsinki.fi/linux/linux-kernel/2002-01/0774.html; CD-R speeds and
   buffer from https://www.cdrinfo.com/d7/node/1152, CD-RW and reading from the press release in
   https://www.cdrinfo.com/d7/node/3638 */
static const cd_writer_t plextor_w2410a = {
        4096, {[CD_MEDIA_CDR] = {240, 200, 160, 120, 40, 10}, [CD_MEDIA_CDRW] = {100}}};

/* https://www.cdrinfo.com/d7/node/1190 (name, firmware, media, speeds, buffer), with the "_NEC" that FreeBSD shows
   for the ND-3500AG in https://lists.freebsd.org/pipermail/freebsd-hardware/2004-September/001925.html. The review
   has only the top speed of most media. No DVD-R DL. */
static const cd_writer_t nec_3520a = {2048,
                                      {[CD_MEDIA_CDR] = {480},
                                       [CD_MEDIA_CDRW] = {240},
                                       [CD_MEDIA_DVDR] = {160},
                                       [CD_MEDIA_DVDRW] = {60},
                                       [CD_MEDIA_DVDPR] = {160},
                                       [CD_MEDIA_DVDPRW] = {80},
                                       [CD_MEDIA_DVDPR_DL] = {40, 24}}};

/* Speeds (tables 20 and 21, for the fastest media) and buffer (table 29) from Pioneer's "R11 Series Drive Command
   Reference Manual", version 1.00,
   https://archive.org/details/manualsonline-id-99a11826-2632-474f-ab20-80781189efaf; INQUIRY from the kernel log in
   https://lkml.iu.edu/hypermail/linux/kernel/0910.0/01003.html. The 111D is the one that writes no DVD-RAM
   (https://www.cdrinfo.com/d7/node/1228). */
static const cd_writer_t pioneer_111d = {2000,
                                         {[CD_MEDIA_CDR] = {400, 320, 240, 160, 100, 40},
                                          [CD_MEDIA_CDRW] = {320, 240, 200, 160, 100},
                                          [CD_MEDIA_DVDR] = {160, 120, 80, 60, 40},
                                          [CD_MEDIA_DVDRW] = {60, 40, 20},
                                          [CD_MEDIA_DVDPR] = {160, 120, 80, 60, 40},
                                          [CD_MEDIA_DVDPRW] = {80, 60, 33},
                                          [CD_MEDIA_DVDPR_DL] = {80, 60, 40, 24},
                                          [CD_MEDIA_DVDR_DL] = {80, 60, 40, 20}}};

static struct {
        // suffix numbers are sizes from the specs
        char *vendor_8;
        char *model_and_firmware_40;
        char *serial_20;
        char *model_16;
        char *firmware_4;

        char *serial2_20;
        char *firmware2_8;
        char *model2_40;

        // for PCem config only
        char *model_string_40;
        char *model_config_string_40;
        int interfaces;
        int speed; // Not an index, but a "speed" value. -1 == allow override
        int is_dvd; // DVD-ROM drive: GET CONFIGURATION, READ DVD STRUCTURE, REPORT/SEND KEY
        int write_speed; // CD-R/RW recorder (0 = read only): the most it writes CDs at, in x
        int dvd_write_speed; // DVD recorder (0 = writes no DVDs): the most it writes DVDs at, in x of 1385 kB/s
        int dl_write_speed; // and dual layer DVDs (0 = writes none)
        const cd_writer_t *writer; // a real recorder: what it writes (NULL = as the speeds above say)
} const cd_models[] = {
        {
                // Generic PCem CD
                "PCem",
                "PCemCD v1.0",
                "53R141",
                "PCemCD",
                "1.0",

                "",
                "v1.0",
                "PCemCD",
                "PCemCD",
                "pcemcd",
                CD_MODEL_INTERFACE_ALL,
                -1,
        },

        {
                // A 4x CD-ROM drive from Aztech. Choose if your system image has the SGIDECD.SYS driver
                "AZT",
                "AZT 46802I v1.15",
                "53R141", // TODO: clone serial from my real one
                "46802I",
                "1.15",

                "",
                "v1.15",
                "CDA46802I",
                "AZT CDA 468-02I (4X)",
                "azt_cda_468_02i_4x",
                CD_MODEL_INTERFACE_IDE,
                4,
        },

        {
                // A 6X CD-ROM drive from NEC.
                "NEC",
                "NEC CDR-1300A 1.05",
                "63K3320T113", //
                "CDR-1300A",
                "1.05",

                "",
                "v1.05",
                "CDR-1300A",
                "NEC CDR-1300A (6X)",
                "cdr1300a",
                CD_MODEL_INTERFACE_IDE,
                6,
        },

        {
                // An 8X CD-ROM drive from Sony.
                "Sony",
                "Sony CDU311 3.0h",
                "5345074",
                "CD-ROM CDU311",
                "3.0h",

                "",
                "3.0h",
                "SONY CDU311",
                "Sony CDU311 (8X)",
                "cdu311",
                CD_MODEL_INTERFACE_IDE,
                8,
        },

        {
                // A 12X CD-ROM drive from Toshiba.
                "Toshiba",
                "Toshiba XM-5702B TA70",
                "784P009803",
                "CD-ROM XM-5702B",
                "TA70",

                "",
                "TA70",
                "TOSHIBA XM-5702B",
                "Toshiba XM-5702B (12X)",
                "xm5702b",
                CD_MODEL_INTERFACE_IDE,
                12,
        },

        {
                // A 16X CD-ROM drive from Goldstar.
                "GoldStar",
                "GoldStar CRD-8160B 3.14",
                "11S02K1151ZJ13VG108019",
                "CD-ROM CRD-8160B",
                "3.14",

                "",
                "3.14",
                "GOLDSTAR CRD-8160B",
                "GoldStar CRD-8160B (16X)",
                "crd-8160b",
                CD_MODEL_INTERFACE_IDE,
                16,
        },

        {
                // A 24X CD-ROM drive from Creative Labs by Matshita.
                "MATSHITA",
                "Matshita CR-587-B 7S13",
                "8307DDB76196",
                "CR-587",
                "7S13",

                "",
                "7S13",
                "MATSHITA CR-587-B",
                "Creative CR-587-B (24X)",
                "cr-587-b",
                CD_MODEL_INTERFACE_IDE,
                24,
        },

        {
                // A 32X CD-ROM drive from Creative Labs by Matshita.
                "MATSHITA",
                "Matshita CR-588-B LS15",
                "8516DFA30742",
                "CR-588-B",
                "LS15",

                "",
                "LS15",
                "MATSHITA CR-588-B",
                "Creative CR-588-B (32X)",
                "cr-588-b",
                CD_MODEL_INTERFACE_IDE,
                32,
        },

        {
                // A 36X CD-ROM drive from BTC.
                "BTC",
                "BTC BCD36XH U1.0",
                "P81729496",
                "CD-ROM BCD36XH",
                "U1.0",

                "",
                "U1.0",
                "BCD36XH",
                "BTC BCD36XH (36X)",
                "bcd36xh",
                CD_MODEL_INTERFACE_IDE,
                36,
        },

        {
                // A 40X CD-ROM drive from Philips.
                "Philips",
                "Philips PCA403CD U31P",
                "P66839-20942 B1",
                "CD-ROM PCA403CD",
                "U31P",

                "",
                "U31P",
                "PHILIPS PCA403CD",
                "Philips PCA403CD (40X)",
                "pca403cd",
                CD_MODEL_INTERFACE_IDE,
                40,
        },

        {
                // A 48X CD-ROM drive from Mitsumi.
                "Mitsumi",
                "Mitsumi CRMC-FX4820T D02A",
                "10600125426",
                "CRMC-FX4820T",
                "D02A",

                "",
                "D02A",
                "MITSUMI CRMC-FX4820T",
                "Mitsumi CRMC-FX4820T (48X)",
                "crmc-fx4820t",
                CD_MODEL_INTERFACE_IDE,
                48,
        },
        {
                // A 72X CD-ROM drive from Kenwood.
                "KENWOOD",
                "KENWOOD UCR-421 208E",
                "9Z18612480",
                "CD-ROM UCR-421",
                "208E",

                "",
                "208E",
                "KENWOOD UCR-421",
                "Kenwood True-X UCR-421 (72X)",
                "ucr421",
                CD_MODEL_INTERFACE_IDE,
                72,
        },
        {
                // Generic PCem DVD-ROM. Reads DVDs from images or a host drive (CSS keys are passed to the host drive).
                "PCem",
                "PCemDVD v1.0",
                "53R142",
                "PCemDVD",
                "1.0",

                "",
                "v1.0",
                "PCemDVD",
                "PCemDVD (DVD-ROM)",
                "pcemdvd",
                CD_MODEL_INTERFACE_ALL,
                -1,
                1,
        },
        {
                // Generic PCem CD-RW recorder: burns blank CD-R/CD-RW images (data and audio; track at once, session at once
                // or raw).
                "PCem",
                "PCemCDRW v1.0",
                "53R143",
                "PCemCDRW",
                "1.0",

                "",
                "v1.0",
                "PCemCDRW",
                "PCemCDRW (CD-RW recorder)",
                "pcemcdrw",
                CD_MODEL_INTERFACE_ALL,
                -1,
                0,
                16,
        },
        {
                // Generic PCem DVD recorder: burns blank DVD-R, DVD-RW, DVD+R and DVD+RW images (and CDs, as the CD-RW
                // recorder does). Reads DVDs as the DVD-ROM model.
                "PCem",
                "PCemDVDRW v1.0",
                "53R144",
                "PCemDVDRW",
                "1.0",

                "",
                "v1.0",
                "PCemDVDRW",
                "PCemDVDRW (DVD-RW recorder)",
                "pcemdvdrw",
                CD_MODEL_INTERFACE_ALL,
                -1,
                1,
                48,
                16,
        },
        {
                // The same recorder, with dual layer DVD+R DL and DVD-R DL too
                "PCem",
                "PCemDVDRWDL v1.0",
                "53R145",
                "PCemDVDRWDL",
                "1.0",

                "",
                "v1.0",
                "PCemDVDRWDL",
                "PCemDVDRWDL (DVD-RW recorder, dual layer)",
                "pcemdvdrwdl",
                CD_MODEL_INTERFACE_ALL,
                -1,
                1,
                48,
                16,
                8,
        },
        {
                // A CD-RW recorder from Plextor
                "PLEXTOR",
                "PLEXTOR CD-R   PX-W1210A 1.07",
                "",
                "CD-R   PX-W1210A",
                "1.07",

                "",
                "1.07",
                "PLEXTOR CD-R   PX-W1210A",
                "Plextor PX-W1210A (12/10/32X recorder)",
                "px-w1210a",
                CD_MODEL_INTERFACE_IDE,
                32,
                0,
                12,
                0,
                0,
                &plextor_w1210a,
        },
        {
                // A CD-RW recorder from Plextor
                "PLEXTOR",
                "PLEXTOR CD-R   PX-W2410A 1.02",
                "",
                "CD-R   PX-W2410A",
                "1.02",

                "",
                "1.02",
                "PLEXTOR CD-R   PX-W2410A",
                "Plextor PX-W2410A (24/10/40X recorder)",
                "px-w2410a",
                CD_MODEL_INTERFACE_IDE,
                40,
                0,
                24,
                0,
                0,
                &plextor_w2410a,
        },
        {
                // A DVD recorder from NEC
                "_NEC",
                "_NEC DVD_RW ND-3520A 1.04",
                "",
                "DVD_RW ND-3520A",
                "1.04",

                "",
                "1.04",
                "_NEC DVD_RW ND-3520A",
                "NEC ND-3520A (16X DVD recorder, +R DL)",
                "nd-3520a",
                CD_MODEL_INTERFACE_IDE,
                48,
                1,
                48,
                16,
                4,
                &nec_3520a,
        },
        {
                // A DVD recorder from Pioneer
                "PIONEER",
                "PIONEER DVD-RW  DVR-111D 1.29",
                "",
                "DVD-RW  DVR-111D",
                "1.29",

                "",
                "1.29",
                "PIONEER DVD-RW  DVR-111D",
                "Pioneer DVR-111D (16X DVD recorder, DL)",
                "dvr-111d",
                CD_MODEL_INTERFACE_IDE,
                40,
                1,
                40,
                16,
                8,
                &pioneer_111d,
        },
};

char *cd_model = NULL;

char *cd_get_model(int i) { return cd_models[i].model_string_40; }

char *cd_get_config_model(int i) { return cd_models[i].model_config_string_40; }

void cd_set_model(char *model) {
        if (cd_data) {
                int c = 0;

                while (1) {
                        if (!model)
                                break;
                        if (c >= MAX_CD_MODEL) {
                                c = 0; /* unknown model: default */
                                break;
                        }
                        if (!strncmp(cd_models[c].model_string_40, model, 40))
                                break;

                        c++;
                }

                cd_data->cur_model = c;
                cd_data->cur_write_speed = cd_models[c].write_speed;
                cd_data->cur_dvd_write_speed = cd_models[c].dvd_write_speed;
                cd_data->asked_kbps = 0;
                write_params_reset(cd_data);
        }
}

int cd_get_model_interfaces(int i) { return cd_models[i].interfaces; }

int cd_get_model_speed(int i) { return cd_models[i].speed; }

int cd_get_model_write_speed(int i) { return cd_models[i].write_speed; }

int cd_get_model_dvd_write_speed(int i) { return cd_models[i].dvd_write_speed; }

int cd_get_model_dl_write_speed(int i) { return cd_models[i].dl_write_speed; }

/* Does the recorder of that model write that media (CD_MEDIA_*)? */
static int model_writes_media(int c, int media) {
        if (cd_models[c].writer)
                return cd_models[c].writer->speeds[media][0] > 0;
        if (CD_MEDIA_IS_DL(media))
                return cd_models[c].dl_write_speed > 0;
        return (CD_MEDIA_IS_DVD(media) ? cd_models[c].dvd_write_speed : cd_models[c].write_speed) > 0;
}

int cd_model_writes(char *model, int media) {
        int c;

        for (c = 0; model && c < MAX_CD_MODEL; c++)
                if (!strncmp(cd_models[c].model_string_40, model, 40))
                        return model_writes_media(c, media);
        return 0;
}

int cd_model_is_recorder(char *model) {
        int c;

        for (c = 0; model && c < MAX_CD_MODEL; c++)
                if (!strncmp(cd_models[c].model_string_40, model, 40))
                        return cd_models[c].write_speed > 0;
        return 0;
}

char *cd_model_to_config(char *model) {
        int c = 0;

        while (1) {
                if (!model)
                        break;
                if (c >= MAX_CD_MODEL) {
                        c = 0; // default
                        break;
                }
                if (!strncmp(cd_models[c].model_string_40, model, 40))
                        break;

                c++;
        }
        return cd_models[c].model_config_string_40;
}

char *cd_model_from_config(char *config) {
        int c = 0;

        while (1) {
                if (!config)
                        break;
                if (c >= MAX_CD_MODEL) {
                        c = 0; // default
                        break;
                }
                if (!strncmp(cd_models[c].model_config_string_40, config, 40))
                        break;

                c++;
        }
        return cd_models[c].model_string_40;
}

static void scsi_cd_callback(void *p) {
        scsi_cd_data_t *data = p;

        if (data->cmd_pos == CMD_POS_WAIT) {
                data->wait_time--;
                if (!data->wait_time) {
                        data->cmd_pos = data->new_cmd_pos;
                        scsi_bus_kick(data->bus);
                } else
                        timer_advance_u64(&data->callback_timer, 1000 * TIMER_USEC);
        }
}

//#define SECTOR_TIME 13333 /*Time between sectors on 1x drive*/
#define SECTOR_TIME 12000 /*Adjusted from above value to account for transfer time on current SCSI/ATAPI code*/

/*The seek model is currently very basic. Seeks of less than MIN_SEEK sectors are treated as
  immediate. Seeks between MIN_SEEK and MAX_SEEK sectors scale linearly between short_seek and
  long seek.

  This really shouldn't be a linear scale, but this is a good enough approximation for now.*/
#define MIN_SEEK 2000
#define MAX_SEEK 333000

static int get_seek_time(scsi_cd_data_t *data, uint32_t start, uint32_t dest) {
        uint32_t diff = ABS((int)(start - dest));

        if (diff < MIN_SEEK)
                return 0;
        if (diff > MAX_SEEK)
                diff = MAX_SEEK;

        diff -= MIN_SEEK;

        return data->short_seek + ((data->long_seek * diff) / (MAX_SEEK - MIN_SEEK));
}

static void scsi_add_data(scsi_cd_data_t *data, uint8_t val) {
        data->data_in[data->data_pos_write++] = val;
        data->bytes_expected++;
}

static void atapi_cmd_error(scsi_cd_data_t *data, int sensekey, int asc, int ascq) {
        data->status = STATUS_CHECK_CONDITION;
        data->sense_key = sensekey;
        data->asc = asc;
        data->ascq = ascq;
}

static void atapi_sense_clear(scsi_cd_data_t *data, int command, int ignore_ua) {
        if ((data->sense_key == SENSE_UNIT_ATTENTION) || ignore_ua) {
                data->sense_key = 0;
                data->asc = 0;
                data->ascq = 0;
        }
}

/* The media event of GET EVENT STATUS NOTIFICATION: new media once after a disc goes in, then no change.
   (It used to read the last event from the reply buffer, which every command clears, so every poll said new
   media: growisofs, which polls until the events stop, never got past it.) */
static int atapi_event_status(scsi_cd_data_t *data, uint8_t *buffer) {
        uint8_t event_code = MEC_NO_CHANGE;

        if (data->media_event && atapi->ready()) {
                event_code = MEC_NEW_MEDIA;
                data->media_event = 0;
        }
        buffer[4] = event_code;
        buffer[5] = atapi->ready() ? MS_MEDIA_PRESENT : 0;
        buffer[6] = 0;
        buffer[7] = 0;

        return 8;
}

static void ide_padstr8(uint8_t *buf, int buf_size, const char *src) {
        int i;

        for (i = 0; i < buf_size; i++) {
                if (*src != '\0') {
                        buf[i] = *src++;
                } else {
                        buf[i] = ' ';
                }
        }
}

#define ASC_INCOMPATIBLE_FORMAT 0x30

static int is_dvd_command(uint8_t cmd) {
        return cmd == GPCMD_GET_CONFIGURATION || cmd == GPCMD_SEND_KEY || cmd == GPCMD_REPORT_KEY ||
               cmd == GPCMD_READ_DVD_STRUCTURE;
}

static int cd_disc_type(void) {
        if (atapi->disc_type)
                return atapi->disc_type();
        return atapi->ready() ? CD_DISC_CD : CD_DISC_NONE;
}

static int add_feature(uint8_t *b, int len, int rt, int start, int code, int version, int persistent, int current,
                       const uint8_t *payload, int payload_len) {
        if ((rt == 2) ? (code != start) : (code < start))
                return len;
        if (rt == 1 && !current)
                return len;
        b[len++] = code >> 8;
        b[len++] = code & 0xff;
        b[len++] = (version << 2) | (persistent ? 2 : 0) | (current ? 1 : 0);
        b[len++] = payload_len;
        if (payload_len)
                memcpy(&b[len], payload, payload_len);
        return len + payload_len;
}

/* Hand a DVD command to the physical drive. Only REPORT KEY, SEND KEY and READ DVD STRUCTURE ever get
   here: they read disc structures or do the CSS handshake, nothing that writes to the medium. */
static int dvd_passthrough(scsi_cd_data_t *data, uint8_t *cdb, uint8_t *buf, int len, int data_in) {
        uint8_t sense[18];
        int status;

        if (!(cdb[0] == GPCMD_REPORT_KEY || cdb[0] == GPCMD_SEND_KEY || cdb[0] == GPCMD_READ_DVD_STRUCTURE)) {
                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_OPCODE, 0);
                return SCSI_PHASE_STATUS;
        }
        if (len > BUFFER_SIZE)
                len = BUFFER_SIZE;
        memset(sense, 0, sizeof(sense));
        status = atapi->passthrough(cdb, 12, buf, &len, data_in, sense);
        data->cmd_pos = CMD_POS_IDLE;
        if (status == STATUS_CHECK_CONDITION && (sense[2] & 0x0f)) {
                atapi_cmd_error(data, sense[2] & 0x0f, sense[12], sense[13]);
                return SCSI_PHASE_STATUS;
        }
        if (status != STATUS_GOOD) {
                atapi_cmd_error(data, SENSE_NOT_READY, ASC_MEDIUM_NOT_PRESENT, 0);
                return SCSI_PHASE_STATUS;
        }
        if (!data_in)
                return SCSI_PHASE_STATUS;
        data->bytes_expected = data->data_pos_write = len;
        return len ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
}

/* The physical sector of a sector of the disc: on layer 1 they count from the outside in, as the inverse of those of
   layer 0 under them. */
static uint32_t dl_psn(const cd_recordable_t *info, uint32_t lba) {
        uint32_t end = 0x30000 + info->layer_break;

        return lba < info->layer_break ? 0x30000 + lba : 0x1000000 - end + (lba - info->layer_break);
}

/* Physical format information of a dual layer disc, the same for both layers: as the disc is, or as its lead-in had it
   when it was made. */
static void dl_physical_format(uint8_t *b, const cd_recordable_t *info, int lead_in) {
        int plus = info->media == CD_MEDIA_DVDPR_DL;
        uint32_t layer = lead_in ? RECORDER_DVD_MINUS_DL_SECTORS / 2 : info->layer_break, end = 0xfcffff;

        /* DVD+R DL: category E, version 1 (ECMA-364); DVD-R DL: 2, version 6 in the lead-in it is sold with, and an F once
           written (ECMA-382). */
        b[4] = plus ? 0xe1 : lead_in ? 0x26 : 0x2f;
        b[5] = 0x0f;                      /* 120mm disc, maximum rate not specified */
        b[6] = (1 << 5) | (1 << 4) | 0x02; /* two layers, opposite track path, recordable */
        b[7] = 0x10;
        b[9] = 0x03;
        if (!lead_in && info->disc == CD_WDISC_COMPLETE && atapi->size())
                end = dl_psn(info, atapi->size() > layer ? atapi->size() - 1 : layer);
        b[13] = end >> 16;
        b[14] = end >> 8;
        b[15] = end;
        end = 0x30000 + layer - 1;
        b[17] = end >> 16;
        b[18] = end >> 8;
        b[19] = end;
}

/* The formats of a dual layer disc past those every DVD has. Returns the length, 0 if there is no such format. */
static int dl_structure(uint8_t *b, const cd_recordable_t *info, int format, uint32_t address) {
        uint32_t value = 0;
        int minus = info->media == CD_MEDIA_DVDR_DL;

        if (format != 0x20 && !minus)
                return 0;
        switch (format) {
        case 0x10: /* the lead-in */
                dl_physical_format(b, info, 1);
                return 2052;
        case 0x20: /* sectors of layer 0; those of a DVD-R DL can't be chosen here */
                value = info->layer_break;
                b[4] = (minus || info->break_set || info->sessions > 1 || info->disc == CD_WDISC_COMPLETE) ? 0x80 : 0;
                break;
        case 0x21: /* where the middle area was shifted to */
                value = info->break_set ? info->layer_break : 0;
                b[4] = info->break_set ? 0x80 : 0;
                break;
        case 0x22:
                value = info->jump_interval;
                break;
        case 0x23:
                value = info->jump_address;
                break;
        case 0x24:
                if (address < 1 || address > 4)
                        return 0;
                value = atapi->anchor(address);
                break;
        default:
                return 0;
        }
        b[8] = value >> 24;
        b[9] = value >> 16;
        b[10] = value >> 8;
        b[11] = value;
        return 12;
}

/* READ DVD STRUCTURE for drives that can't pass it through (images): physical format and copyright. */
static int dvd_read_structure(scsi_cd_data_t *data, uint8_t *cdb) {
        int format = cdb[7];
        int alloc_length = (cdb[8] << 8) | cdb[9];
        uint8_t *b = data->data_in;
        cd_recordable_t dl;
        int len;

        if (atapi->passthrough)
                return dvd_passthrough(data, cdb, b, alloc_length, 1);

        if (!dvd_recordable(data, &dl) || !CD_MEDIA_IS_DL(dl.media))
                dl.media = 0;
        if (cd_disc_type() != CD_DISC_DVD) {
                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INCOMPATIBLE_FORMAT, 0);
                return SCSI_PHASE_STATUS;
        }
        if (cdb[6] > (dl.media ? 1 : 0)) { /* layer */
                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                return SCSI_PHASE_STATUS;
        }

        memset(b, 0, 2052);
        switch (format) {
        case 0x00: { /* Physical format information */
                cd_recordable_t info;
                uint32_t size = atapi->size();
                uint32_t end;

                len = 2052;
                if (dl.media) {
                        dl_physical_format(b, &dl, 0);
                        break;
                }
                b[4] = 0x01; /* DVD-ROM, part version 1 */
                b[5] = 0x0f; /* 120mm disc, maximum rate not specified */
                b[6] = 0x01; /* 1 layer, parallel track path, embossed */
                if (dvd_recordable(data, &info)) {
                        /* Book type, part version 1: DVD-R 2, DVD-RW 3, DVD+RW 9, DVD+R 10 */
                        static const uint8_t book[] = {0, 0, 0, 0x2, 0x3, 0xa, 0x9};

                        b[4] = (book[info.media] << 4) | 1;
                        b[5] = 0x02;                                                 /* 120mm disc, 10.08 Mbit/s */
                        b[6] = CD_MEDIA_IS_ERASABLE(info.media) ? 0x04 : 0x02; /* rewritable / recordable layer */
                        if (info.disc == CD_WDISC_BLANK || info.track != CD_WTRACK_CLOSED)
                                size = info.capacity; /* The data zone of a blank disc: all of it */
                }
                end = 0x30000 + size - 1;

                b[7] = 0x10; /* 0.267 um/bit, 0.74 um/track */
                b[9] = 0x03; /* Starting physical sector 0x030000 */
                b[13] = end >> 16;
                b[14] = end >> 8;
                b[15] = end;
                break;
        }
        case 0x01: /* Copyright information: no protection, all regions */
                len = 8;
                break;
        default:
                if (dl.media && (len = dl_structure(b, &dl, format, ((uint32_t)cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5])))
                        break;
                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                return SCSI_PHASE_STATUS;
        }
        b[0] = (len - 2) >> 8;
        b[1] = (len - 2) & 0xff;

        data->bytes_expected = data->data_pos_write = MIN(alloc_length, len);
        data->cmd_pos = CMD_POS_IDLE;
        return data->bytes_expected ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
}

/* REPORT KEY: passed through to a host drive (CSS authentication); images only answer the RPC state. */
static int dvd_report_key(scsi_cd_data_t *data, uint8_t *cdb) {
        int alloc_length = (cdb[8] << 8) | cdb[9];
        int key_format = cdb[10] & 0x3f;
        uint8_t *b = data->data_in;

        if (atapi->passthrough)
                return dvd_passthrough(data, cdb, b, alloc_length, 1);

        if (key_format != 0x08) { /* Only RPC state without CSS */
                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                return SCSI_PHASE_STATUS;
        }
        memset(b, 0, 8);
        b[1] = 6;
        b[4] = (4 << 3) | 5; /* No region set, 4 vendor resets and 5 user changes left */
        b[5] = 0x00;         /* Playable in every region */
        b[6] = 0x01;         /* RPC Phase II */
        data->bytes_expected = data->data_pos_write = MIN(alloc_length, 8);
        data->cmd_pos = CMD_POS_IDLE;
        return data->bytes_expected ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
}

/* ---- CD-R/RW recorder models ---- */

static int is_recorder_model(scsi_cd_data_t *data) { return cd_models[data->cur_model].write_speed > 0; }

static int is_dvd_writer(scsi_cd_data_t *data) { return cd_models[data->cur_model].dvd_write_speed > 0; }

static int buffer_kb(scsi_cd_data_t *data) {
        const cd_writer_t *w = cd_models[data->cur_model].writer;

        return w ? w->buffer_kb : CD_BUFFER_KB;
}

static int is_dl_writer(scsi_cd_data_t *data) { return cd_models[data->cur_model].dl_write_speed > 0; }

/* Does the drive write that media (CD_MEDIA_*)? */
static int writes_media(scsi_cd_data_t *data, int media) { return model_writes_media(data->cur_model, media); }

static int is_recorder_command(uint8_t cmd) {
        return cmd == GPCMD_WRITE_10 || cmd == GPCMD_WRITE_12 || cmd == GPCMD_SYNCHRONIZE_CACHE ||
               cmd == GPCMD_READ_TRACK_INFORMATION || cmd == GPCMD_RESERVE_TRACK || cmd == GPCMD_SEND_OPC_INFORMATION ||
               cmd == GPCMD_CLOSE_TRACK_SESSION || cmd == GPCMD_READ_BUFFER_CAPACITY || cmd == GPCMD_BLANK ||
               cmd == GPCMD_SEND_CUE_SHEET ||
               cmd == GPCMD_FORMAT_UNIT || cmd == GPCMD_READ_FORMAT_CAPACITIES || cmd == GPCMD_GET_PERFORMANCE ||
               cmd == GPCMD_SET_STREAMING || cmd == GPCMD_SEND_DVD_STRUCTURE;
}

/* The recordable disc loaded, if any: 1 and *info filled in, else 0 (a pressed disc, an image, nothing). */
static int cd_recordable(cd_recordable_t *info) { return atapi->recordable && atapi->ready() && atapi->recordable(info); }

static int write_type(scsi_cd_data_t *data) { return data->write_params[2] & 0x0f; }

/* The recordable disc loaded, if this drive can write it: a CD recorder takes no recordable DVDs. */
static int drive_recordable(scsi_cd_data_t *data, cd_recordable_t *info) {
        if (!cd_recordable(info) || !writes_media(data, info->media))
                return 0;
        /* A blank DVD-R DL is in layer jump recording when the write parameters page says so. */
        if (info->media == CD_MEDIA_DVDR_DL && info->disc == CD_WDISC_BLANK) {
                if (write_type(data) != CD_WRITE_JUMP)
                        info->layer_jump = CD_JUMP_NONE;
                else if (!info->layer_jump)
                        info->layer_jump = CD_JUMP_UNSPECIFIED;
        }
        return 1;
}

/* The recordable DVD loaded, for this drive. */
static int dvd_recordable(scsi_cd_data_t *data, cd_recordable_t *info) {
        return drive_recordable(data, info) && CD_MEDIA_IS_DVD(info->media);
}

/* The MMC profile of a recordable disc. */
static int media_profile(const cd_recordable_t *info) {
        switch (info->media) {
        case CD_MEDIA_CDRW:
                return 0x000a;
        case CD_MEDIA_DVDR:
                return 0x0011;
        case CD_MEDIA_DVDRW:
                return info->formatted ? 0x0013 : 0x0014; /* restricted overwrite or sequential */
        case CD_MEDIA_DVDPR:
                return 0x001b;
        case CD_MEDIA_DVDPRW:
                return 0x001a;
        case CD_MEDIA_DVDPR_DL:
                return 0x002b;
        case CD_MEDIA_DVDR_DL:
                return info->layer_jump ? 0x0016 : 0x0015;
        }
        return 0x0009;
}

/* 1x for a DVD, in kB/s. */
#define DVD_KBPS 1385

static void cd_write_error(scsi_cd_data_t *data, int err) { atapi_cmd_error(data, err >> 16, (err >> 8) & 0xff, err & 0xff); }

#define WRITE_PARAMS_LEN 0x32

/* Mode page 05h (Write Parameters) as a recorder starts: track at once, data track, mode 1 (2048-byte blocks). */
static void write_params_reset(scsi_cd_data_t *data) {
        uint8_t *p = data->write_params;

        memset(p, 0, sizeof(data->write_params));
        p[0] = GPMODE_WRITE_PARAMETERS_PAGE;
        p[1] = WRITE_PARAMS_LEN;
        p[2] = 0x01; /* Write type: track at once */
        p[3] = 0x04; /* No multisession, track mode 4: data, recorded uninterrupted */
        p[4] = 0x08; /* Data block type 8: mode 1, 2048 bytes */
        p[8] = 0x00; /* Session format: CD-DA or CD-ROM */
        p[15] = 150; /* Audio pause length */
}

/* A test write: CDs and DVD-R/-RW have one; DVD+R and random access discs ignore the bit. */
static int test_write(scsi_cd_data_t *data) {
        cd_recordable_t info;

        if (!(data->write_params[2] & 0x10))
                return 0;
        if (drive_recordable(data, &info) &&
            (CD_MEDIA_IS_DVDPR(info.media) || info.media == CD_MEDIA_DVDPRW || CD_RECORDABLE_RANDOM(&info)))
                return 0;
        return 1;
}

/* Will the disc take another session after this one? */
static int next_session_allowed(scsi_cd_data_t *data) { return (data->write_params[3] >> 6) == 3; }

/* The same when CLOSE SESSION asks for it (MMC-5): a DVD+R always does, unless it is finalized; a DVD-R/-RW as the page
   says, but never after disc at once. */
static int close_allows_session(scsi_cd_data_t *data) {
        cd_recordable_t info;

        if (dvd_recordable(data, &info)) {
                if (CD_MEDIA_IS_DVDPR(info.media))
                        return 1;
                if (write_type(data) == CD_WRITE_SAO)
                        return 0;
        }
        return next_session_allowed(data);
}

/* How a CD is written, for the disc. */
static cd_write_mode_t write_mode(scsi_cd_data_t *data) {
        cd_write_mode_t mode = {write_type(data), data->write_params[4] & 0x0f, data->write_params[3] & 0x0f,
                                next_session_allowed(data)};
        return mode;
}

/* What the write parameters page may ask for. Data block types, for tracks written at once: 0: raw, 2352 bytes (audio);
   8: mode 1 (cdrecord's default); 10: CD-ROM XA mode 2 form 1, 2048 bytes (Windows XP's IMAPI, cdrecord -xa); 11: the
   same with its 8-byte subheader first, 2056 bytes (cdrecord -xa1). Mode 2 formless, form 2 and mixed form blocks are
   not taken. In a session at once the cue sheet says what the blocks are, and in a raw one they carry sub-channels
   (types 1 to 3). Layer jump recording is only for DVD-R DL discs. */
static int write_params_ok(scsi_cd_data_t *data, int type, int block_type) {
        int track_block = block_type == CD_BLOCK_RAW || block_type == CD_BLOCK_MODE1 || block_type == CD_BLOCK_XA_FORM1 ||
                          block_type == CD_BLOCK_XA_FORM1_SUB;

        if (type == CD_WRITE_RAW)
                return block_type >= CD_BLOCK_RAW_PQ && block_type <= CD_BLOCK_RAW_PW;
        if (type == CD_WRITE_JUMP)
                return writes_media(data, CD_MEDIA_DVDR_DL) && block_type == CD_BLOCK_MODE1;
        return type <= CD_WRITE_SAO && (track_block || (type == CD_WRITE_SAO && block_type == CD_BLOCK_RAW_PW));
}

static void put32(uint8_t *b, uint32_t v) {
        b[0] = v >> 24;
        b[1] = v >> 16;
        b[2] = v >> 8;
        b[3] = v;
}

static uint32_t get32(const uint8_t *b) { return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3]; }

static void put_msf(uint8_t *b, uint32_t lba) {
        uint32_t f = lba + 150;

        b[0] = 0;
        b[1] = f / (60 * 75);
        b[2] = (f / 75) % 60;
        b[3] = f % 75;
}

/* Where the lead-in of a blank disc starts, as its ATIP gives it (97:26:66 is a common value). */
#define ATIP_LEADIN_M 97
#define ATIP_LEADIN_S 26
#define ATIP_LEADIN_F 66

/* READ DISC INFORMATION for a recordable disc. */
static int recorder_disc_information(scsi_cd_data_t *data, cd_recordable_t *info, int alloc_length) {
        uint8_t *b = data->data_in;
        int status, session;

        memset(b, 0, 34);
        if (CD_RECORDABLE_RANDOM(info) || (info->media == CD_MEDIA_DVDPRW && info->disc == CD_WDISC_BLANK)) {
                /* A formatted DVD+RW or restricted overwrite DVD-RW: one complete session, as a pressed disc;
                   a blank DVD+RW: blank until formatted. */
                int blank = !info->formatted;

                b[1] = 32;
                b[2] = 0x10 | (blank ? 0 : (3 << 2) | 2);
                b[3] = 1;
                b[4] = 1;
                b[5] = 1;
                b[6] = 1;
                b[7] = 0x20;
                if (info->media == CD_MEDIA_DVDPRW)
                        b[7] |= blank ? 0 : 3; /* Background format: complete */
                memset(&b[16], 0xff, 8);
                data->bytes_expected = data->data_pos_write = MIN(alloc_length, 34);
                data->cmd_pos = CMD_POS_IDLE;
                return data->bytes_expected ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
        }
        switch (info->disc) {
        case CD_WDISC_BLANK:
                status = 0;
                session = 0; /* empty */
                break;
        case CD_WDISC_APPENDABLE:
                status = 1;
                session = info->track == CD_WTRACK_NONE ? 0 : 1; /* empty, incomplete */
                break;
        default:
                status = 2;
                session = 3; /* complete */
                break;
        }
        b[1] = 32;
        b[2] = (CD_MEDIA_IS_ERASABLE(info->media) ? 0x10 : 0) | (session << 2) | status;
        b[3] = 1;          /* First track on disc */
        b[4] = info->sessions;
        b[5] = info->first_track; /* First track in last session */
        /* Last track in last session: the invisible one, if there is */
        b[6] = info->next_track ? info->next_track : info->last_track;
        b[7] = 0x20;       /* Unrestricted use */
        b[8] = 0x00;       /* CD-DA or CD-ROM */
        if (info->disc == CD_WDISC_COMPLETE) {
                memset(&b[16], 0xff, 8); /* No lead-in or lead-out left to write */
        } else if (CD_MEDIA_IS_DVD(info->media)) {
                put32(&b[20], info->capacity); /* Last possible lead-out start, as an LBA */
        } else if (info->sessions > 1) {
                cd_track_t first;

                /* The lead-in of the open session: 60 seconds before the pregap of its first track. */
                put_msf(&b[16], (atapi->track(info->first_track, &first) ? first.start : info->next_start) - 150 - 4500);
                put_msf(&b[20], info->capacity);
        } else {
                b[17] = ATIP_LEADIN_M;
                b[18] = ATIP_LEADIN_S;
                b[19] = ATIP_LEADIN_F;
                put_msf(&b[20], info->capacity);
        }
        data->bytes_expected = data->data_pos_write = MIN(alloc_length, 34);
        data->cmd_pos = CMD_POS_IDLE;
        return data->bytes_expected ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
}

/* A track of the disc loaded, whatever it is: a host drive's disc is taken for one complete data track. Returns 0 if
   there is no such track. */
static int disc_track(int number, cd_track_t *track) {
        if (atapi->track)
                return atapi->track(number, track);
        if (number != 1)
                return 0;
        memset(track, 0, sizeof(*track));
        track->session = 1;
        track->kind = CD_TRACK_MODE1;
        track->control = CD_TRACK_DATA;
        track->end = atapi->size();
        return 1;
}

static int disc_last_track(void) {
        cd_track_t track;
        int n = 0;

        while (disc_track(n + 1, &track))
                n++;
        return n;
}

/* READ TRACK INFORMATION: the tracks of the disc, and the invisible track the next one would be, in a disc that can
   still be written. */
static int read_track_information(scsi_cd_data_t *data, uint8_t *cdb) {
        int alloc_length = (cdb[7] << 8) | cdb[8];
        uint32_t addr = get32(&cdb[2]);
        cd_recordable_t info;
        cd_track_t t;
        int rec = drive_recordable(data, &info);
        int random = rec && CD_RECORDABLE_RANDOM(&info);
        int last = disc_last_track(), next = rec ? info.next_track : 0;
        uint8_t *b = data->data_in;
        int track = 0, len = 36;

        switch (cdb[1] & 3) {
        case 0: /* LBA */
                if (rec && info.layer_jump && addr >= info.layer_break && addr < 2 * info.layer_break)
                        addr = 2 * info.layer_break - 1 - addr; /* a track is on both layers, one part over the other */
                if (next && (!last || addr >= info.next_start)) {
                        track = next;
                        break;
                }
                for (track = last; track > 1 && disc_track(track, &t) && addr < t.start; track--)
                        ;
                if (rec && track == last && disc_track(track, &t) && !t.open && !next && addr >= t.end)
                        track = 0;
                break;
        case 1: /* Track number; 0xff is the invisible track */
                track = addr != 0xff ? addr : next ? next : last;
                break;
        case 2: /* Session number: its first track */
                for (track = 1; disc_track(track, &t) && t.session != (int)addr; track++)
                        ;
                if (track > last)
                        track = (next && (int)addr == info.sessions) ? next : 0;
                break;
        }
        if (track < 1 || (track != next && !disc_track(track, &t))) {
                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                return SCSI_PHASE_STATUS;
        }

        memset(b, 0, 48);
        b[1] = 34;
        b[2] = track;
        if (random) {
                /* The whole disc, written in fixed packets of an ECC block. */
                b[3] = 1;    /* Session */
                b[5] = 0x04; /* Data track, recorded uninterrupted */
                b[6] = 0x20 | 0x10 | 0x01; /* Packet, fixed packet, mode 1 */
                b[7] = info.written ? 0x02 : 0;
                put32(&b[20], 16);
                put32(&b[24], info.capacity);
                put32(&b[28], info.written ? info.written - 1 : 0);
        } else if (track == next) {
                uint32_t free = (info.capacity > info.next_start) ? info.capacity - info.next_start : 0;

                b[3] = info.sessions;
                b[5] = 0x04;
                b[6] = 0x40 | 0x0f; /* Blank, data mode unknown yet */
                b[7] = 0x01;        /* NWA valid */
                put32(&b[8], info.next_start);
                put32(&b[12], write_type(data) == CD_WRITE_SAO ? (uint32_t)info.next_writable : info.next_start);
                put32(&b[16], free);
                put32(&b[24], free);
        } else {
                int written = t.end > t.start;

                b[3] = t.session;
                b[5] = t.control;
                b[6] = t.kind; /* Data mode: 1 or 2 */
                b[7] = written ? 0x02 : 0; /* LRA valid */
                put32(&b[8], t.start);
                put32(&b[24], t.end - t.start);
                put32(&b[28], written ? t.end - 1 : 0);
                if (t.open) { /* writable from the next writable address to its end */
                        uint32_t end = info.reserved ? t.start + info.reserved : info.capacity;

                        b[6] |= (info.reserved ? 0x80 : 0) | (written ? 0 : 0x40); /* RT, blank */
                        b[7] |= 0x01;
                        put32(&b[12], t.end);
                        put32(&b[16], end - t.end);
                        put32(&b[24], end - t.start);
                }
        }
        if (rec && info.layer_jump) {
                /* Layer jump recording, always in packets: where the jumps are. The size is the address of the end. */
                int here = track == next || t.open;

                len = 48;
                b[1] = len - 2;
                b[5] |= (here ? info.layer_jump : CD_JUMP_UNSPECIFIED) << 6;
                b[6] |= 0x20;
                put32(&b[24], track == next ? 2 * info.layer_break - 1 - info.next_start : t.end - 1);
                put32(&b[44], here ? info.last_jump : t.last_jump);
                if (here) {
                        put32(&b[12], info.jump_writable);
                        put32(&b[16], info.jump_free);
                        put32(&b[40], info.next_jump);
                        if (!info.jump_free)
                                b[7] &= ~0x01;
                } else
                        put32(&b[28], t.end - 1);
        }
        data->bytes_expected = data->data_pos_write = MIN(alloc_length, len);
        data->cmd_pos = CMD_POS_IDLE;
        return data->bytes_expected ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
}

/* A time in BCD, as the PMA keeps them. */
static void put_bcd_msf(uint8_t *b, uint32_t lba) {
        int i;

        put_msf(b, lba);
        for (i = 1; i < 4; i++)
                b[i - 1] = ((b[i] / 10) << 4) | (b[i] % 10);
}

/* READ TOC format 3 (PMA): the tracks closed, as the drive keeps them before the TOC is. */
static int read_pma(scsi_cd_data_t *data, int alloc_length) {
        uint8_t *b = data->data_in;
        cd_recordable_t info;
        cd_track_t t;
        int len = 4, n;

        memset(b, 0, 4);
        if (drive_recordable(data, &info) && !CD_MEDIA_IS_DVD(info.media))
                for (n = 1; disc_track(n, &t) && !t.open; n++) {
                        uint8_t *e = &b[len], msf[4];

                        memset(e, 0, 11);
                        e[1] = 0x10 | t.control; /* ADR 1 */
                        e[3] = n;
                        put_bcd_msf(msf, t.end - 1);
                        memcpy(&e[4], msf, 3);
                        put_bcd_msf(msf, t.start);
                        memcpy(&e[8], msf, 3);
                        len += 11;
                }
        b[0] = (len - 2) >> 8;
        b[1] = (len - 2) & 0xff;
        data->bytes_expected = data->data_pos_write = MIN(alloc_length, len);
        data->cmd_pos = CMD_POS_IDLE;
        return data->bytes_expected ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
}

/* READ TOC format 4 (ATIP): what the pregroove of a blank disc says. Only recordable discs have one. */
static int read_atip(scsi_cd_data_t *data, int alloc_length) {
        uint8_t *b = data->data_in;
        cd_recordable_t info;

        if (!drive_recordable(data, &info) || CD_MEDIA_IS_DVD(info.media)) { /* DVDs have no ATIP */
                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                return SCSI_PHASE_STATUS;
        }
        memset(b, 0, 28);
        b[1] = 26;
        b[4] = 0x80 | (5 << 4) | 1;                              /* Indicative target writing power, reference speed */
        b[5] = 0x40;                                             /* Unrestricted use */
        b[6] = 0x80 | ((info.media == CD_MEDIA_CDRW) ? 0x40 : 0); /* Disc type: CD-R or CD-RW */
        b[8] = ATIP_LEADIN_M;
        b[9] = ATIP_LEADIN_S;
        b[10] = ATIP_LEADIN_F;
        put_msf(&b[11], info.capacity);
        b[11] = 0;
        data->bytes_expected = data->data_pos_write = MIN(alloc_length, 28);
        data->cmd_pos = CMD_POS_IDLE;
        return data->bytes_expected ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
}

/* Bytes of the longest SEND CUE SHEET. */
#define CUE_SHEET_MAX (1024 * 8)

/* Most sectors one data-out phase carries: what the reads use, and below the 64 KB of the ATAPI buffer. */
#define WRITE_CHUNK MAX_NR_SECTORS

static int cur_dvd_speed(scsi_cd_data_t *data);
static int cur_write_kbps(scsi_cd_data_t *data);

/* WRITE (10) and WRITE (12): the data goes to the disc, which knows where it can be written. The whole command
   waits first, at the write speed, when writes are paced; then the data comes in chunks. */
static int cd_write(scsi_cd_data_t *data, uint8_t *cdb) {
        cd_write_mode_t mode = write_mode(data);
        int err;

        if (data->cmd_pos == CMD_POS_IDLE) {
                uint32_t lba = get32(&cdb[2]);
                uint32_t len = (cdb[0] == GPCMD_WRITE_10) ? ((cdb[7] << 8) | cdb[8]) : get32(&cdb[6]);

                cd_recordable_t info;
                int dvd;

                if (!atapi->writesectors || !atapi->recordable || !cd_recordable(&info)) {
                        cd_write_error(data, CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x30, 0x05));
                        return SCSI_PHASE_STATUS;
                }
                if (!drive_recordable(data, &info)) { /* a recordable DVD in a CD recorder */
                        cd_write_error(data, CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x30, 0x00));
                        return SCSI_PHASE_STATUS;
                }
                dvd = CD_MEDIA_IS_DVD(info.media);
                if (!len)
                        return SCSI_PHASE_STATUS;
                /* A test write leaves the disc as it was: only its first WRITE is where the disc would take it. */
                if (!(test_write(data) && data->test_writing && lba >= data->test_lba) &&
                    (err = atapi->writesectors(NULL, lba, len, &mode))) {
                        cd_write_error(data, err);
                        return SCSI_PHASE_STATUS;
                }
                data->wr_block_size = atapi->write_block_size(lba, &mode);
                if (!data->wr_block_size) {
                        atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                        return SCSI_PHASE_STATUS;
                }
                data->test_writing = test_write(data);
                data->test_lba = lba + len;
                data->wr_lba = lba;
                data->wr_left = len;
                drivesnd_cd_read(lba);
                if (cd_write_pacing) {
                        /* A DVD at 1x takes about the time of a CD at 9x. */
                        int speed = cd_models[data->cur_model].writer
                                            ? (dvd ? cur_write_kbps(data) * 9 / DVD_KBPS : cur_write_kbps(data) / 176)
                                            : (dvd ? cur_dvd_speed(data) * 9 : data->cur_write_speed);
                        uint64_t time = (((uint64_t)SECTOR_TIME * TIMER_USEC) / speed) * (uint64_t)len;

                        data->cmd_pos = CMD_POS_WAIT;
                        data->new_cmd_pos = CMD_POS_START_SECTOR;
                        if (time > (TIMER_USEC * 1000ull)) {
                                data->wait_time = (int)(time / (TIMER_USEC * 1000ull));
                                timer_set_delay_u64(&data->callback_timer, time % (TIMER_USEC * 1000ull));
                        } else {
                                timer_set_delay_u64(&data->callback_timer, time);
                                data->wait_time = 1;
                        }
                        return SCSI_PHASE_COMMAND;
                }
                data->cmd_pos = CMD_POS_START_SECTOR;
        }
        if (data->cmd_pos == CMD_POS_WAIT)
                return SCSI_PHASE_COMMAND;
        if (data->cmd_pos == CMD_POS_TRANSFER) {
                if (data->bytes_received < data->bytes_required)
                        return SCSI_PHASE_DATA_OUT;
                readflash_set(READFLASH_HDC, data->id);
                if (!test_write(data) && (err = atapi->writesectors(data->data_out, data->wr_lba, data->wr_chunk, &mode))) {
                        cd_write_error(data, err);
                        data->cmd_pos = CMD_POS_IDLE;
                        return SCSI_PHASE_STATUS;
                }
                data->wr_lba += data->wr_chunk;
                data->wr_left -= data->wr_chunk;
                if (!data->wr_left) {
                        data->cmd_pos = CMD_POS_IDLE;
                        return SCSI_PHASE_STATUS;
                }
                data->cmd_pos = CMD_POS_START_SECTOR;
        }
        /* CMD_POS_START_SECTOR: ask for the next chunk. */
        data->wr_chunk = MIN(data->wr_left, WRITE_CHUNK);
        data->bytes_received = 0;
        data->data_pos_write = 0;
        data->bytes_required = data->wr_chunk * data->wr_block_size;
        data->cmd_pos = CMD_POS_TRANSFER;
        if (data->is_atapi)
                atapi_set_transfer_granularity(data->atapi_dev, data->wr_block_size);
        return SCSI_PHASE_DATA_OUT;
}

/* GET CONFIGURATION: the profiles and features of a DVD-ROM drive, a CD-R/RW recorder or a DVD recorder. */
static int get_configuration(scsi_cd_data_t *data, uint8_t *cdb) {
        int rt = cdb[1] & 3;
        int start = (cdb[2] << 8) | cdb[3];
        int alloc_length = (cdb[7] << 8) | cdb[8];
        int disc = cd_disc_type();
        int is_cd = disc == CD_DISC_CD, is_dvd = disc == CD_DISC_DVD;
        int dvd_model = cd_models[data->cur_model].is_dvd;
        int recorder = is_recorder_model(data);
        int dvd_writer = is_dvd_writer(data);
        cd_recordable_t info;
        int rec = recorder && drive_recordable(data, &info);
        int media = rec ? info.media : 0;
        int random = rec && CD_RECORDABLE_RANDOM(&info);
        /* Written at the next writable address: a disc not closed yet, or a rewritable one once blanked. */
        int seq_writable = rec && !random && media != CD_MEDIA_DVDPRW &&
                           (media == CD_MEDIA_CDRW || media == CD_MEDIA_DVDRW || info.disc != CD_WDISC_COMPLETE);
        int jump = rec && info.layer_jump;
        int readable = (is_cd || is_dvd) && !(rec && info.disc == CD_WDISC_BLANK && !random);
        int profile = is_dvd ? 0x0010 : (is_cd ? 0x0008 : 0);
        uint8_t *b = data->data_in;
        int len = 8;

        if (!dvd_model && is_dvd && !rec)
                readable = 0, profile = 0; /* a CD drive reads no DVD */
        if (!rec && cd_recordable(&info) && info.disc == CD_WDISC_BLANK)
                readable = 0, profile = 0; /* a blank disc it can't write */
        if (rec)
                profile = media_profile(&info);

        memset(b, 0, 512);
        b[6] = profile >> 8;
        b[7] = profile & 0xff;

        {
                /* What each profile is there for: a media it writes, or 0, what the drive reads. */
                static const struct {
                        int profile, media;
                } all[] = {{0x2b, CD_MEDIA_DVDPR_DL}, {0x1b, CD_MEDIA_DVDPR}, {0x1a, CD_MEDIA_DVDPRW}, {0x16, CD_MEDIA_DVDR_DL},
                           {0x15, CD_MEDIA_DVDR_DL},  {0x14, CD_MEDIA_DVDRW}, {0x13, CD_MEDIA_DVDRW},  {0x11, CD_MEDIA_DVDR},
                           {0x10, 0},                 {0x0a, CD_MEDIA_CDRW},  {0x09, CD_MEDIA_CDR},    {0x08, 0}};
                uint8_t profiles[sizeof(all) / sizeof(all[0]) * 4];
                int n = 0, i;

                for (i = 0; i < (int)(sizeof(all) / sizeof(all[0])); i++) {
                        if (all[i].media ? !writes_media(data, all[i].media) : (all[i].profile == 0x10 && !dvd_model))
                                continue;
                        profiles[n * 4] = 0;
                        profiles[n * 4 + 1] = all[i].profile;
                        profiles[n * 4 + 2] = all[i].profile == profile;
                        profiles[n * 4 + 3] = 0;
                        n++;
                }
                len = add_feature(b, len, rt, start, 0x0000, 0, 1, 1, profiles, n * 4);
        }
        uint8_t core[4] = {0, 0, 0, data->is_atapi ? 2 : 1}; /* Physical interface: ATAPI / SCSI */
        len = add_feature(b, len, rt, start, 0x0001, 0, 1, 1, core, sizeof(core));
        uint8_t morphing[4] = {0x02, 0, 0, 0}; /* OCEvent */
        len = add_feature(b, len, rt, start, 0x0002, 1, 1, 1, morphing, sizeof(morphing));
        uint8_t removable[4] = {0x29, 0, 0, 0}; /* Tray, eject, lock */
        len = add_feature(b, len, rt, start, 0x0003, 0, 1, 1, removable, sizeof(removable));
        uint8_t random_read[8] = {0, 0, 0x08, 0x00, 0, is_dvd ? 16 : 1, 0, 0}; /* 2048 byte blocks */
        len = add_feature(b, len, rt, start, 0x0010, 0, 0, readable, random_read, sizeof(random_read));
        if (recorder)
                len = add_feature(b, len, rt, start, 0x001d, 0, 0, readable, NULL, 0); /* Multi-Read */
        uint8_t cd_read[4] = {0, 0, 0, 0};
        len = add_feature(b, len, rt, start, 0x001e, 0, 0, is_cd && readable, cd_read, sizeof(cd_read));
        if (dvd_model)
                len = add_feature(b, len, rt, start, 0x001f, 0, 0, is_dvd && readable, NULL, 0);
        if (dvd_writer) {
                /* Random Writable: last LBA, 2048-byte blocks, blocking 16, page present. */
                uint32_t last = random ? info.capacity - 1 : 0;
                uint8_t random_write[12] = {last >> 24, last >> 16, last >> 8, last, 0, 0, 0x08, 0x00, 0, 16, 0, 1};
                len = add_feature(b, len, rt, start, 0x0020, 0, 0, random, random_write, sizeof(random_write));
        }
        if (recorder) {
                /* Incremental Streaming Writable: data block type 8 (mode 1), one link size (7 on a CD, 16 on a DVD). */
                int incremental_media = media == CD_MEDIA_CDR || media == CD_MEDIA_CDRW || media == CD_MEDIA_DVDR ||
                                        media == CD_MEDIA_DVDRW || (media == CD_MEDIA_DVDR_DL && !jump);
                uint8_t incremental[8] = {0x01, 0x00, 0x00, 1, CD_MEDIA_IS_DVD(media) ? 16 : 7, 0, 0, 0};
                len = add_feature(b, len, rt, start, 0x0021, 1, 0, seq_writable && incremental_media, incremental,
                                  sizeof(incremental));
        }
        if (dvd_writer) {
                uint8_t formattable[4] = {0, 0, 0, 0};
                len = add_feature(b, len, rt, start, 0x0023, 0, 0, media == CD_MEDIA_DVDPRW || media == CD_MEDIA_DVDRW,
                                  formattable, sizeof(formattable));
                /* Restricted Overwrite: a DVD-RW formatted for it. */
                len = add_feature(b, len, rt, start, 0x0026, 0, 0, random && media == CD_MEDIA_DVDRW, NULL, 0);
                /* DVD+RW: writes; DVD+R: writes. */
                uint8_t plus_rw[4] = {0x01, 0, 0, 0};
                len = add_feature(b, len, rt, start, 0x002a, 0, 0, media == CD_MEDIA_DVDPRW, plus_rw, sizeof(plus_rw));
                uint8_t plus_r[4] = {0x01, 0, 0, 0};
                len = add_feature(b, len, rt, start, 0x002b, 0, 0, media == CD_MEDIA_DVDPR, plus_r, sizeof(plus_r));
                /* Rigid Restricted Overwrite: can blank a DVD-RW. */
                uint8_t rigid[4] = {0x01, 0, 0, 0};
                len = add_feature(b, len, rt, start, 0x002c, 1, 0, random && media == CD_MEDIA_DVDRW, rigid, sizeof(rigid));
        }
        if (recorder) {
                /* CD Track at Once: test write, CD-RW, data block types 0, 8, 10 and 11. */
                uint8_t tao[4] = {0x04 | 0x02, 0, 0x0d, 0x01};
                len = add_feature(b, len, rt, start, 0x002d, 2, 0, seq_writable && !CD_MEDIA_IS_DVD(media), tao, sizeof(tao));
                /* CD Mastering: session at once, raw, test write, CD-RW; the longest cue sheet. */
                uint8_t mastering[4] = {0x20 | 0x08 | 0x04 | 0x02, 0, CUE_SHEET_MAX >> 8, CUE_SHEET_MAX & 0xff};
                len = add_feature(b, len, rt, start, 0x002e, 0, 0, seq_writable && !CD_MEDIA_IS_DVD(media), mastering,
                                  sizeof(mastering));
        }
        if (dvd_writer) {
                /* DVD-R/-RW Write: buffer underrun free, dual layer, test write, DVD-RW. */
                uint8_t minus[4] = {0x40 | (writes_media(data, CD_MEDIA_DVDR_DL) ? 0x08 : 0) | 0x04 | 0x02, 0, 0, 0};
                len = add_feature(b, len, rt, start, 0x002f, 1, 0,
                                  seq_writable && (media == CD_MEDIA_DVDR || media == CD_MEDIA_DVDRW ||
                                                   (media == CD_MEDIA_DVDR_DL && !jump)),
                                  minus, sizeof(minus));
        }
        if (writes_media(data, CD_MEDIA_DVDR_DL)) {
                uint8_t layer_jump[8] = {0, 0, 0, 1, 16, 0, 0, 0}; /* one link size */
                len = add_feature(b, len, rt, start, 0x0033, 0, 0, seq_writable && jump, layer_jump, sizeof(layer_jump));
        }
        if (writes_media(data, CD_MEDIA_DVDPR_DL)) {
                uint8_t plus_r_dl[4] = {0x01, 0, 0, 0}; /* writes */
                len = add_feature(b, len, rt, start, 0x003b, 0, 0, media == CD_MEDIA_DVDPR_DL, plus_r_dl, sizeof(plus_r_dl));
        }
        if (dvd_model) {
                uint8_t css[4] = {0, 0, 0, 1}; /* CSS version 1 */
                len = add_feature(b, len, rt, start, 0x0106, 0, 0, is_dvd && !rec, css, sizeof(css));
        }
        if (dvd_writer) {
                /* Real Time Streaming: read buffer capacity block, SET CD SPEED, write speed descriptors (GET
                   PERFORMANCE), stream writing (SET STREAMING). */
                uint8_t streaming[4] = {0x10 | 0x08 | 0x02 | 0x01, 0, 0, 0};
                len = add_feature(b, len, rt, start, 0x0107, 3, 0, 1, streaming, sizeof(streaming));
        }

        b[0] = (len - 4) >> 24;
        b[1] = (len - 4) >> 16;
        b[2] = (len - 4) >> 8;
        b[3] = (len - 4) & 0xff;

        data->bytes_expected = data->data_pos_write = MIN(alloc_length, len);
        data->cmd_pos = CMD_POS_IDLE;
        return data->bytes_expected ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
}

/* ---- DVD recorder models ---- */

/* Write speeds, in kB/s, for the disc loaded: a DVD's in x of 1385 kB/s, a CD's in x of 176 kB/s. */
static int loaded_dvd(scsi_cd_data_t *data) {
        cd_recordable_t info;
        return dvd_recordable(data, &info);
}

/* The most the drive writes the DVD loaded at, in x: less when it has two layers. */
static int max_dvd_speed(scsi_cd_data_t *data) {
        cd_recordable_t info;
        int dl = dvd_recordable(data, &info) && CD_MEDIA_IS_DL(info.media);

        return dl ? cd_models[data->cur_model].dl_write_speed : cd_models[data->cur_model].dvd_write_speed;
}

static int cur_dvd_speed(scsi_cd_data_t *data) { return MIN(data->cur_dvd_write_speed, max_dvd_speed(data)); }

/* The write speeds of a real recorder for the disc loaded, or for a CD-R if there is none it writes; NULL for the
   generic ones. */
static const uint16_t *listed_speeds(scsi_cd_data_t *data, int *media) {
        const cd_writer_t *w = cd_models[data->cur_model].writer;
        cd_recordable_t info;

        *media = drive_recordable(data, &info) ? info.media : CD_MEDIA_CDR;
        return w ? w->speeds[*media] : NULL;
}

/* A speed of those lists in kB/s: a DVD's 1x is 1385, a CD's 176.4. */
static int listed_kbps(int media, int x10) { return CD_MEDIA_IS_DVD(media) ? x10 * 1385 / 10 : x10 * 1764 / 100; }

/* The fastest that is not over the one asked (give or take what programs round: 48x176 is 19 under 48x), or the slowest. */
static int listed_cur_kbps(scsi_cd_data_t *data, const uint16_t *speeds, int media) {
        int i = 0;

        if (data->asked_kbps)
                while (speeds[i + 1] && listed_kbps(media, speeds[i]) > data->asked_kbps + 32)
                        i++;
        return listed_kbps(media, speeds[i]);
}

static int max_write_kbps(scsi_cd_data_t *data) {
        int media;
        const uint16_t *speeds = listed_speeds(data, &media);

        if (speeds)
                return listed_kbps(media, speeds[0]);
        if (loaded_dvd(data))
                return max_dvd_speed(data) * DVD_KBPS;
        return cd_models[data->cur_model].write_speed * 176;
}

static int cur_write_kbps(scsi_cd_data_t *data) {
        int media;
        const uint16_t *speeds = listed_speeds(data, &media);

        if (speeds)
                return listed_cur_kbps(data, speeds, media);
        if (loaded_dvd(data))
                return cur_dvd_speed(data) * DVD_KBPS;
        return data->cur_write_speed * 176;
}

/* SET CD SPEED, SET STREAMING: the write speed asked, in kB/s, for the disc loaded. */
static void set_write_kbps(scsi_cd_data_t *data, int kbps) {
        data->asked_kbps = MAX(kbps, 1);
        if (loaded_dvd(data)) {
                int max = max_dvd_speed(data);

                data->cur_dvd_write_speed = (kbps + DVD_KBPS / 2) / DVD_KBPS;
                if (data->cur_dvd_write_speed < 1)
                        data->cur_dvd_write_speed = 1;
                else if (data->cur_dvd_write_speed > max)
                        data->cur_dvd_write_speed = max;
        } else {
                data->cur_write_speed = kbps / 176;
                if (data->cur_write_speed < 1)
                        data->cur_write_speed = 1;
                else if (data->cur_write_speed > cd_models[data->cur_model].write_speed)
                        data->cur_write_speed = cd_models[data->cur_model].write_speed;
        }
}

static int reply(scsi_cd_data_t *data, int alloc_length, int len) {
        data->bytes_expected = data->data_pos_write = MIN(alloc_length, len);
        data->cmd_pos = CMD_POS_IDLE;
        return data->bytes_expected ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
}

static int format_descriptor(uint8_t *b, uint32_t blocks, int type, uint32_t param) {
        put32(b, blocks);
        b[4] = type << 2;
        b[5] = param >> 16;
        b[6] = param >> 8;
        b[7] = param;
        return 8;
}

/* READ FORMAT CAPACITIES: the capacity of the disc and, for a DVD+RW or a DVD-RW, the formats it takes. */
static int read_format_capacities(scsi_cd_data_t *data, uint8_t *cdb) {
        int alloc_length = (cdb[7] << 8) | cdb[8];
        uint8_t *b = data->data_in;
        cd_recordable_t info;
        int len = 4;

        memset(b, 0, 64);
        /* Current/maximum capacity: descriptor type 1 unformatted or blank, 2 formatted, 3 no disc. */
        if (!atapi->ready()) {
                put32(&b[4], 0xffffffff);
                b[8] = 3;
        } else if (drive_recordable(data, &info)) {
                int unformatted = info.media == CD_MEDIA_DVDPRW ? !info.formatted : info.disc == CD_WDISC_BLANK;

                put32(&b[4], (unformatted || CD_RECORDABLE_RANDOM(&info)) ? info.capacity : info.written);
                b[8] = unformatted ? 1 : 2;
        } else {
                put32(&b[4], atapi->size());
                b[8] = 2;
        }
        b[10] = 0x08; /* 2048-byte blocks */
        len += 8;
        if (atapi->ready() && drive_recordable(data, &info)) {
                if (info.media == CD_MEDIA_DVDPRW)
                        len += format_descriptor(&b[len], info.capacity, 0x26, 0);
                else if (info.media == CD_MEDIA_DVDRW) {
                        /* Full format, restricted overwrite full and quick, packets of 16 blocks; quick grow. */
                        len += format_descriptor(&b[len], info.capacity, 0x00, 16);
                        len += format_descriptor(&b[len], info.capacity, 0x10, 16);
                        len += format_descriptor(&b[len], info.capacity, 0x15, 16);
                        if (info.formatted)
                                len += format_descriptor(&b[len], info.capacity, 0x13, 16);
                }
        }
        b[3] = len - 4;
        return reply(data, alloc_length, len);
}

/* FORMAT UNIT, with one format descriptor: DVD+RW, DVD-RW. */
static int format_unit(scsi_cd_data_t *data, uint8_t *cdb) {
        const uint8_t *p = data->data_out;
        cd_recordable_t info;
        int err;

        if (data->cmd_pos == CMD_POS_IDLE) {
                /* FmtData with format code 1: a parameter list, its header and one descriptor */
                if ((cdb[1] & 0x17) != 0x11) {
                        atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                        return SCSI_PHASE_STATUS;
                }
                data->cmd_pos = CMD_POS_TRANSFER;
                data->bytes_required = 12;
                return SCSI_PHASE_DATA_OUT;
        }
        if (data->bytes_received < data->bytes_required)
                return SCSI_PHASE_DATA_OUT;
        data->cmd_pos = CMD_POS_IDLE;
        if (((p[2] << 8) | p[3]) != 8) {
                cd_write_error(data, CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x26, 0x00)); /* invalid field in parameter list */
                return SCSI_PHASE_STATUS;
        }
        if (!atapi->format || !dvd_recordable(data, &info)) {
                cd_write_error(data, CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x30, 0x00)); /* incompatible medium */
                return SCSI_PHASE_STATUS;
        }
        /* The format is done at once, even with IMMED. A DVD+RW's restart bit is the last bit of the descriptor. */
        if ((err = atapi->format(p[8] >> 2, get32(&p[4]), p[11] & 1)))
                cd_write_error(data, err);
        return SCSI_PHASE_STATUS;
}

/* GET PERFORMANCE: type 0, the performance of the drive (read or write) over the disc; type 3, the write speeds the
   disc takes. */
static int get_performance(scsi_cd_data_t *data, uint8_t *cdb) {
        int type = cdb[10];
        int max_desc = (cdb[8] << 8) | cdb[9];
        uint8_t *b = data->data_in;
        cd_recordable_t info;
        int dvd = dvd_recordable(data, &info);
        uint32_t end = (drive_recordable(data, &info) ? info.capacity : atapi->size()) - 1;
        int read_kbps = dvd ? cd_models[data->cur_model].dvd_write_speed * DVD_KBPS : data->max_speed * 176;
        int len = 8, n, i;

        memset(b, 0, 8 + 16 * 8);
        if (type == 0x00) { /* Performance: one descriptor for the whole disc */
                int write = cdb[1] & 0x04;
                int kbps = write ? cur_write_kbps(data) : data->cur_speed * (dvd ? DVD_KBPS / 9 : 176);

                b[4] = write ? 0x02 : 0;
                if (max_desc) {
                        put32(&b[len + 4], kbps);
                        put32(&b[len + 8], end);
                        put32(&b[len + 12], kbps);
                        len += 16;
                }
                put32(b, 4 + 16);
        } else if (type == 0x03) { /* Write speed descriptors, fastest first */
                int max = dvd ? max_dvd_speed(data) : cd_models[data->cur_model].write_speed;
                int unit = dvd ? DVD_KBPS : 176;
                int speeds[8], media;
                const uint16_t *list = listed_speeds(data, &media);

                if (list)
                        for (n = 0; n < 8 && list[n]; n++)
                                speeds[n] = listed_kbps(media, list[n]);
                else
                        for (n = 0; n < 4 && max >= 1; n++, max /= 2)
                                speeds[n] = max * unit;
                for (i = 0; i < n && i < max_desc; i++) {
                        put32(&b[len + 4], end);
                        put32(&b[len + 8], read_kbps);
                        put32(&b[len + 12], speeds[i]);
                        len += 16;
                }
                put32(b, 4 + 16 * n); /* All there are, whatever was asked */
        } else {
                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                return SCSI_PHASE_STATUS;
        }
        return reply(data, len, len);
}

/* SET STREAMING with a performance descriptor: its write size over its write time sets the write speed. */
static int set_streaming(scsi_cd_data_t *data, uint8_t *cdb) {
        const uint8_t *p = data->data_out;

        if (data->cmd_pos == CMD_POS_IDLE) {
                data->bytes_required = (cdb[9] << 8) | cdb[10];
                if (cdb[8] != 0 || data->bytes_required < 28) {
                        atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                        return SCSI_PHASE_STATUS;
                }
                data->cmd_pos = CMD_POS_TRANSFER;
                return SCSI_PHASE_DATA_OUT;
        }
        if (data->bytes_received < data->bytes_required)
                return SCSI_PHASE_DATA_OUT;
        data->cmd_pos = CMD_POS_IDLE;
        if (get32(&p[24])) /* write size in kB over write time in ms */
                set_write_kbps(data, (int)((uint64_t)get32(&p[20]) * 1000 / get32(&p[24])));
        return SCSI_PHASE_STATUS;
}

/* The commands only a recorder has, but WRITE (cd_write). */
static int recorder_command(scsi_cd_data_t *data, uint8_t *cdb) {
        int alloc_length, err = 0;

        switch (cdb[0]) {
        case GPCMD_READ_TRACK_INFORMATION:
                return read_track_information(data, cdb);

        case GPCMD_SYNCHRONIZE_CACHE: { /* Writes reach the image as they come; the state file is brought up to date */
                cd_recordable_t info;
                cd_track_t track;

                if (atapi->sync)
                        atapi->sync();

                /* DVD-R/-RW disc at once: once the reserved track is full, the drive closes the disc itself. */
                if (write_type(data) == 2 && !test_write(data) && dvd_recordable(data, &info) &&
                    info.track == CD_WTRACK_OPEN && info.reserved && atapi->track(info.last_track, &track) &&
                    info.written - track.start >= info.reserved)
                        err = atapi->close_session(0);
                break;
        }

        case GPCMD_READ_FORMAT_CAPACITIES:
                return read_format_capacities(data, cdb);

        case GPCMD_FORMAT_UNIT:
                return format_unit(data, cdb);

        case GPCMD_GET_PERFORMANCE:
                return get_performance(data, cdb);

        case GPCMD_SET_STREAMING:
                return set_streaming(data, cdb);

        case GPCMD_SEND_OPC_INFORMATION: /* Optimum power calibration: nothing to calibrate */
                if (data->cmd_pos == CMD_POS_IDLE) {
                        data->bytes_required = (cdb[7] << 8) | cdb[8];
                        if (data->bytes_required) {
                                data->cmd_pos = CMD_POS_TRANSFER;
                                return SCSI_PHASE_DATA_OUT;
                        }
                }
                if (data->bytes_received < data->bytes_required)
                        return SCSI_PHASE_DATA_OUT;
                data->cmd_pos = CMD_POS_IDLE;
                return SCSI_PHASE_STATUS;

        case GPCMD_READ_BUFFER_CAPACITY:
                alloc_length = (cdb[7] << 8) | cdb[8];
                memset(data->data_in, 0, 12);
                data->data_in[1] = 10;
                if (cdb[1] & 1) { /* Block: available buffer in blocks */
                        data->data_in[4] = 0;
                        put32(&data->data_in[8], buffer_kb(data) / 2);
                } else {
                        put32(&data->data_in[4], buffer_kb(data) * 1024);
                        put32(&data->data_in[8], buffer_kb(data) * 1024); /* All of it free: writes go straight through */
                }
                data->bytes_expected = data->data_pos_write = MIN(alloc_length, 12);
                data->cmd_pos = CMD_POS_IDLE;
                return data->bytes_expected ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;

        case GPCMD_RESERVE_TRACK: {
                cd_write_mode_t mode = write_mode(data);

                if (!atapi->reserve_track)
                        err = CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x30, 0x05);
                else if (!test_write(data))
                        err = atapi->reserve_track(get32(&cdb[5]), &mode);
                break;
        }

        case GPCMD_CLOSE_TRACK_SESSION:
                if (!atapi->close_track)
                        err = CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x30, 0x05);
                else if ((cdb[2] & 7) == 0) /* DVD+RW: stop a background format, which is always complete */
                        err = 0;
                else if ((cdb[2] & 7) == 1) /* Close track */
                        err = test_write(data) ? 0 : atapi->close_track();
                else if ((cdb[2] & 7) == 2 || (cdb[2] & 7) == 3 || (cdb[2] & 7) == 5 || (cdb[2] & 7) == 6)
                        /* Close session; finalize (CD); DVD+R finalize with minimal radius, finalize the disc */
                        err = test_write(data) ? 0 : atapi->close_session((cdb[2] & 7) == 2 && close_allows_session(data));
                else
                        err = CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                break;

        case GPCMD_SEND_CUE_SHEET: { /* What a session at once will write */
                cd_recordable_t info;

                if (data->cmd_pos == CMD_POS_IDLE) {
                        data->bytes_required = (cdb[6] << 16) | (cdb[7] << 8) | cdb[8];
                        if (!data->bytes_required || data->bytes_required > CUE_SHEET_MAX) {
                                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                                return SCSI_PHASE_STATUS;
                        }
                        data->cmd_pos = CMD_POS_TRANSFER;
                        return SCSI_PHASE_DATA_OUT;
                }
                if (data->bytes_received < data->bytes_required)
                        return SCSI_PHASE_DATA_OUT;
                data->test_writing = 0;
                if (!atapi->send_cue_sheet || !drive_recordable(data, &info))
                        err = CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x30, 0x05);
                else
                        err = atapi->send_cue_sheet(data->data_out, data->bytes_required);
                break;
        }

        case GPCMD_SEND_DVD_STRUCTURE: { /* The layer break, and layer jumps, of a dual layer disc */
                const uint8_t *p = data->data_out;
                int format = cdb[7];
                cd_recordable_t info;

                if (data->cmd_pos == CMD_POS_IDLE) {
                        data->bytes_required = (cdb[8] << 8) | cdb[9];
                        if (format < 0x20 || format > 0x24 || data->bytes_required < 12) {
                                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                                return SCSI_PHASE_STATUS;
                        }
                        data->cmd_pos = CMD_POS_TRANSFER;
                        return SCSI_PHASE_DATA_OUT;
                }
                if (data->bytes_received < data->bytes_required)
                        return SCSI_PHASE_DATA_OUT;
                if (!atapi->send_structure || !dvd_recordable(data, &info))
                        err = CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x30, 0x05);
                else if (!CD_MEDIA_IS_DL(info.media) || (format >= 0x22 && !info.layer_jump))
                        err = CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                else
                        err = atapi->send_structure(format, p[4], get32(&p[8]));
                break;
        }

        case GPCMD_BLANK:
                if (!atapi->blank)
                        err = CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x30, 0x05);
                else
                        err = atapi->blank(cdb[1] & 7);
                break;
        }
        if (err)
                cd_write_error(data, err);
        data->cmd_pos = CMD_POS_IDLE;
        return SCSI_PHASE_STATUS;
}

static void *scsi_cd_init(scsi_bus_t *bus, int id) {
        scsi_cd_data_t *data = malloc(sizeof(scsi_cd_data_t));
        memset(data, 0, sizeof(scsi_cd_data_t));

        data->bus = bus;
        data->id = id;

        page_flags[GPMODE_CDROM_AUDIO_PAGE] &= 0xFD;            /* Clear changed flag for CDROM AUDIO mode page. */
        memset(mode_pages_in[GPMODE_CDROM_AUDIO_PAGE], 0, 256); /* Clear the page itself. */
        page_flags[GPMODE_CDROM_AUDIO_PAGE] &= ~PAGE_CHANGED;

        timer_add(&data->callback_timer, scsi_cd_callback, data, 0);

        cd_data = data;
        cd_set_speed(cd_speed);
        cd_set_model(cd_model);
        drivesnd_cd_attach(data->max_speed, cd_models[data->cur_model].is_dvd);

        return data;
}

static void *scsi_cd_atapi_init(scsi_bus_t *bus, int id, atapi_device_t *atapi_dev) {
        scsi_cd_data_t *data = scsi_cd_init(bus, id);

        data->is_atapi = 1;
        data->atapi_dev = atapi_dev;

        return data;
}

static void scsi_cd_close(void *p) {
        scsi_cd_data_t *data = p;

        cd_data = NULL;
        free(data);
}

static void scsi_cd_reset(void *p) {
        scsi_cd_data_t *data = p;

        timer_disable(&data->callback_timer);
        data->cmd_pos = CMD_POS_IDLE;
}

static void scsi_cd_illegal(scsi_cd_data_t *data) { atapi_cmd_error(data, KEY_ILLEGAL_REQ, ASC_INVALID_LUN, 0); }

/**
 * Fill in ide->buffer with the output of the ATAPI "MODE SENSE" command
 *
 * @param pos Offset within the buffer to start filling in data
 *
 * @return Offset within the buffer after the end of the data
 */
static uint32_t ide_atapi_mode_sense(scsi_cd_data_t *data, uint32_t pos, uint8_t type, int changeable) {
        uint8_t *buf = (uint8_t *)data->data_in;
        int recorder = is_recorder_model(data);
        //        pclog("ide_atapi_mode_sense %02X\n",type);
        if (type == GPMODE_ALL_PAGES || type == GPMODE_R_W_ERROR_PAGE) {
                /* &01 - Read error recovery */
                buf[pos++] = GPMODE_R_W_ERROR_PAGE;
                buf[pos++] = 6; /* Page length */
                buf[pos++] = 0; /* Error recovery parameters */
                buf[pos++] = 5; /* Read retry count */
                buf[pos++] = 0; /* Reserved */
                buf[pos++] = 0; /* Reserved */
                buf[pos++] = 0; /* Reserved */
                buf[pos++] = 0; /* Reserved */
        }

        if ((type == GPMODE_ALL_PAGES || type == GPMODE_WRITE_PARAMETERS_PAGE) && recorder) {
                /* &05 - Write Parameters */
                if (changeable) {
                        memset(&buf[pos], 0, sizeof(data->write_params));
                        buf[pos] = GPMODE_WRITE_PARAMETERS_PAGE;
                        buf[pos + 1] = WRITE_PARAMS_LEN;
                        buf[pos + 2] = 0x1f; /* Test write, write type */
                        buf[pos + 3] = 0xff; /* Multisession, FP, copy, track mode */
                        buf[pos + 4] = 0x0f; /* Data block type */
                        buf[pos + 8] = 0xff; /* Session format */
                        buf[pos + 14] = buf[pos + 15] = 0xff; /* Audio pause length */
                } else
                        memcpy(&buf[pos], data->write_params, sizeof(data->write_params));
                pos += sizeof(data->write_params);
        }

        if (type == GPMODE_ALL_PAGES || type == GPMODE_CDROM_PAGE) {
                /* &0D - CD-ROM Parameters */
                buf[pos++] = GPMODE_CDROM_PAGE;
                buf[pos++] = 6; /* Page length */
                buf[pos++] = 0; /* Reserved */
                buf[pos++] = 1; /* Inactivity time multiplier *NEEDED BY RISCOS* value is a guess */
                buf[pos++] = 0;
                buf[pos++] = 60; /* MSF settings */
                buf[pos++] = 0;
                buf[pos++] = 75; /* MSF settings */
        }

        if (type == GPMODE_ALL_PAGES || type == GPMODE_CDROM_AUDIO_PAGE) {
                /* &0e - CD-ROM Audio Control Parameters */
                buf[pos++] = GPMODE_CDROM_AUDIO_PAGE;
                buf[pos++] = 0xE; /* Page length */
                if (page_flags[GPMODE_CDROM_AUDIO_PAGE] & PAGE_CHANGED) {
                        int i;

                        for (i = 0; i < 14; i++) {
                                buf[pos++] = mode_pages_in[GPMODE_CDROM_AUDIO_PAGE][i];
                        }
                } else {
                        buf[pos++] = 5;    /* Reserved */
                        buf[pos++] = 4;    /* Reserved */
                        buf[pos++] = 0;    /* Reserved */
                        buf[pos++] = 0x80; /* Reserved */
                        buf[pos++] = 0;
                        buf[pos++] = 75;   /* Logical audio block per second */
                        buf[pos++] = 1;    /* CDDA Output Port 0 Channel Selection */
                        buf[pos++] = 0xFF; /* CDDA Output Port 0 Volume */
                        buf[pos++] = 2;    /* CDDA Output Port 1 Channel Selection */
                        buf[pos++] = 0xFF; /* CDDA Output Port 1 Volume */
                        buf[pos++] = 0;    /* CDDA Output Port 2 Channel Selection */
                        buf[pos++] = 0;    /* CDDA Output Port 2 Volume */
                        buf[pos++] = 0;    /* CDDA Output Port 3 Channel Selection */
                        buf[pos++] = 0;    /* CDDA Output Port 3 Volume */
                }
        }

        if (type == GPMODE_ALL_PAGES || type == GPMODE_CAPABILITIES_PAGE) {
                //                pclog("Capabilities page\n");
                /* &2A - CD-ROM capabilities and mechanical status */
                buf[pos++] = GPMODE_CAPABILITIES_PAGE;
                buf[pos++] = recorder ? 0x14 : 0x12; /* Page length: recorders add the write speeds */
                /* Reads DVD-ROM; recorders read CD-R and CD-RW, DVD recorders DVD-R */
                buf[pos++] = (cd_models[data->cur_model].is_dvd ? 0x08 : 0) | (recorder ? 0x03 : 0) |
                             (is_dvd_writer(data) ? 0x10 : 0);
                /* Writes CD-R, CD-RW, test write; DVD-R */
                buf[pos++] = (recorder ? 0x07 : 0) | (is_dvd_writer(data) ? 0x10 : 0);
                buf[pos++] = 0x41; /* Supports audio play and multisession */
                buf[pos++] = 0;    /* Some other stuff not supported */
                buf[pos++] = 0;    /* Some other stuff not supported (lock state + eject) */
                buf[pos++] = 0x03; /* Some other stuff not supported */
                buf[pos++] = (uint8_t)((data->max_speed * 176) >> 8);
                buf[pos++] = (uint8_t)(data->max_speed * 176); /* Maximum speed */
                buf[pos++] = 1;
                buf[pos++] = 0; /* Number of audio levels - on and off only */
                buf[pos++] = recorder ? (buffer_kb(data) >> 8) : 0;
                buf[pos++] = recorder ? (buffer_kb(data) & 0xff) : 0; /* Buffer size in KB */
                buf[pos++] = (uint8_t)((data->cur_speed * 176) >> 8);
                buf[pos++] = (uint8_t)(data->cur_speed * 176); /* Current speed */
                buf[pos++] = 0;                                /* Reserved */
                buf[pos++] = 0;                                /* Drive digital format */
                buf[pos++] = (uint8_t)(max_write_kbps(data) >> 8);
                buf[pos++] = (uint8_t)max_write_kbps(data); /* Maximum write speed */
                if (recorder) {
                        buf[pos++] = (uint8_t)(cur_write_kbps(data) >> 8);
                        buf[pos++] = (uint8_t)cur_write_kbps(data); /* Current write speed */
                }
        }

        return pos;
}

#define ASC_INV_FIELD_IN_PARAMETER_LIST 0x26

static void cdrom_mode_select(scsi_cd_data_t *data, int data_len) {
        int len;
        int pos;

        /*Skip over the mode parameter header and the block descriptors*/
        if (data->prefix_len == 6)
                pos = 4 + data->data_out[3];
        else
                pos = 8 + ((data->data_out[6] << 8) | data->data_out[7]);

        while (pos < data_len) {
                int page_code = data->data_out[pos] & 0x3f;
                len = data->data_out[pos + 1];

                pos += 2;

                switch (page_code) {
                case GPMODE_CDROM_AUDIO_PAGE:
                        if (len != 0xe) {
                                atapi_cmd_error(data, KEY_ILLEGAL_REQ, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                                return;
                        }
                        memcpy(mode_pages_in[GPMODE_CDROM_AUDIO_PAGE], &data->data_out[pos], 0xe);
                        page_flags[GPMODE_CDROM_AUDIO_PAGE] |= PAGE_CHANGED;
                        pos += len;
                        break;

                case GPMODE_R_W_ERROR_PAGE:
                        if (len != 0x6) {
                                atapi_cmd_error(data, KEY_ILLEGAL_REQ, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                                return;
                        }
                        pos += len;
                        break;

                case GPMODE_CDROM_PAGE:
                        if (len != 0x6) {
                                atapi_cmd_error(data, KEY_ILLEGAL_REQ, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                                return;
                        }
                        pos += len;
                        break;

                case GPMODE_WRITE_PARAMETERS_PAGE: {
                        const uint8_t *p = &data->data_out[pos];
                        int n = MIN(len, WRITE_PARAMS_LEN);

                        if (!is_recorder_model(data) || len < 14 || pos + n > data_len) {
                                atapi_cmd_error(data, KEY_ILLEGAL_REQ, ASC_INV_FIELD_IN_PARAMETER_LIST, 0);
                                return;
                        }
                        if (!write_params_ok(data, p[0] & 0x0f, p[2] & 0x0f)) {
                                atapi_cmd_error(data, KEY_ILLEGAL_REQ, ASC_INV_FIELD_IN_PARAMETER_LIST, 0);
                                return;
                        }
                        data->test_writing = 0;
                        memcpy(&data->write_params[2], p, n);
                        pos += len;
                        break;
                }

                case GPMODE_CAPABILITIES_PAGE:
                        if (len < 0x12) {
                                atapi_cmd_error(data, KEY_ILLEGAL_REQ, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                                return;
                        }
                        pos += len;
                        break;

                default:
                        atapi_cmd_error(data, KEY_ILLEGAL_REQ, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                        return;
                }
        }
}

uint32_t atapi_get_cd_channel(int channel) {
        return (page_flags[GPMODE_CDROM_AUDIO_PAGE] & PAGE_CHANGED) ? mode_pages_in[GPMODE_CDROM_AUDIO_PAGE][channel ? 8 : 6]
                                                                    : (channel + 1);
}

uint32_t atapi_get_cd_volume(int channel) {
        return (page_flags[GPMODE_CDROM_AUDIO_PAGE] & PAGE_CHANGED) ? mode_pages_in[GPMODE_CDROM_AUDIO_PAGE][channel ? 9 : 7]
                                                                    : 0xFF;
}
static int scsi_cd_command(uint8_t *cdb, void *p) {
        scsi_cd_data_t *data = p;
        uint8_t rcdmode = 0;
        int c;
        int len;
        int msf;
        int pos = 0;
        //        unsigned char temp;
        uint32_t size;
        int is_error;
        uint8_t page_code;
        int max_len;
        unsigned idx = 0;
        unsigned size_idx;
        unsigned preamble_len;
        int toc_format;
        int temp_command;
        int alloc_length;
        int completed;
        int changed;

        if (!data->received_cdb)
                memcpy(data->cdb, cdb, CDB_MAX_LEN);

        if ((cdb[0] != SCSI_REQUEST_SENSE /* && cdb[0] != SCSI_INQUIRY*/) && (cdb[1] & 0xe0)) {
                pclog("non-zero LUN\n");
                /*Non-zero LUN - abort command*/
                scsi_cd_illegal(data);
                return BUS_CD | BUS_IO;
        }

        pclog("New CD command %02X %i\n", cdb[0], ins);
        msf = cdb[1] & 2;

        is_error = 0;
        changed = atapi->medium_changed();
        if (changed)
                data->media_event = 1;

        /*If UNIT_ATTENTION is set, error out with NOT_READY.
          VIDE-CDD.SYS will then issue a READ_TOC, which can pass through UNIT_ATTENTION and will clear sense.
          NT 3.1 / AZTIDECD.SYS will then issue a REQUEST_SENSE, which can also pass through UNIT_ATTENTION but will clear sense
          AFTER sending it back. In any case, if the command cannot pass through, set our state to errored.*/
        if (!(atapi_cmd_table[cdb[0]] & ALLOW_UA) && data->sense_key == SENSE_UNIT_ATTENTION) {
                //		fatal("atapi_cmd_error(ide, data->sense_key, data->asc);\n");
                is_error = 1;
        }
        /*Unless the command issued was a REQUEST_SENSE or TEST_UNIT_READY, clear sense.
          This is important because both VIDE-CDD.SYS and NT 3.1 / AZTIDECD.SYS rely on this behaving VERY specifically.
          VIDE-CDD.SYS will clear sense through READ_TOC, while NT 3.1 / AZTIDECD.SYS will issue a REQUEST_SENSE.*/
        if ((cdb[0] != GPCMD_REQUEST_SENSE) && (cdb[0] != GPCMD_TEST_UNIT_READY)) {
                /* GPCMD_TEST_UNIT_READY is NOT supposed to clear sense! */
                atapi_sense_clear(data, cdb[0], 1);
        }

        /*If our state has been set to errored, clear it, and return.*/
        if (is_error) {
                //                fatal("Clear error state\n");
                is_error = 0;
                return SCSI_PHASE_STATUS;
        }

        if (cdb[0] == GPCMD_GET_CONFIGURATION ? !(cd_models[data->cur_model].is_dvd || is_recorder_model(data))
                                              : (is_dvd_command(cdb[0]) && !cd_models[data->cur_model].is_dvd)) {
                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_OPCODE, 0);
                return SCSI_PHASE_STATUS;
        }
        if (is_recorder_command(cdb[0]) &&
            !(cdb[0] == GPCMD_SEND_DVD_STRUCTURE ? is_dl_writer(data) : is_recorder_model(data))) {
                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_OPCODE, 0);
                return SCSI_PHASE_STATUS;
        }

        if ((atapi_cmd_table[cdb[0]] & CHECK_READY) && !atapi->ready()) {
                atapi_cmd_error(data, SENSE_NOT_READY, ASC_MEDIUM_NOT_PRESENT, 0);
                return SCSI_PHASE_STATUS;
        }
        if ((atapi_cmd_table[cdb[0]] & CHECK_READY) && changed) {
                pclog("Medium changed\n");
                atapi_cmd_error(data, SENSE_UNIT_ATTENTION, ASC_MEDIUM_MAY_HAVE_CHANGED, 0);
                return SCSI_PHASE_STATUS;
        }

        data->prev_status = data->cd_status;
        data->cd_status = atapi->status();
        if (((data->prev_status == CD_STATUS_PLAYING) || (data->prev_status == CD_STATUS_PAUSED)) &&
            ((data->cd_status != CD_STATUS_PLAYING) && (data->cd_status != CD_STATUS_PAUSED)))
                completed = 1;
        else
                completed = 0;

        //	pclog("   msf %i completed %i\n", msf, completed);

        data->status = STATUS_GOOD;

        switch (cdb[0]) {
        case GPCMD_TEST_UNIT_READY:
                data->cmd_pos = CMD_POS_IDLE;
                return SCSI_PHASE_STATUS;

        case SCSI_REZERO_UNIT:
                if (data->cmd_pos == CMD_POS_IDLE) {
                        uint32_t old_pos = data->cdpos;
                        int seek_time;

                        data->cdpos = 0;

                        drivesnd_cd_read(data->cdpos);
                        seek_time = get_seek_time(data, old_pos, data->cdpos);
                        if (seek_time) {
                                data->cmd_pos = CMD_POS_WAIT;
                                data->new_cmd_pos = CMD_POS_COMPLETE;
                                data->wait_time = seek_time;
                                timer_set_delay_u64(&data->callback_timer, 1000 * TIMER_USEC);
                                return SCSI_PHASE_COMMAND;
                        }
                }
                data->cmd_pos = CMD_POS_IDLE;
                return SCSI_PHASE_STATUS;

        case SCSI_REQUEST_SENSE: /* Used by ROS 4+ */
                                 //                pclog("CD REQ SENSE\n");
                alloc_length = cdb[4];
                temp_command = cdb[0];
                // atapi_command_send_init(ide, temp_command, 18, alloc_length);

                /*Will return 18 bytes of 0*/
                memset(data->data_in, 0, 512);

                data->data_in[0] = 0x80 | 0x70;

                if ((data->sense_key > 0) || (data->cd_status < CD_STATUS_PLAYING)) {
                        if (completed) {
                                //                                pclog("completed\n");
                                data->data_in[2] = SENSE_ILLEGAL_REQUEST;
                                data->data_in[12] = ASC_AUDIO_PLAY_OPERATION;
                                data->data_in[13] = ASCQ_AUDIO_PLAY_OPERATION_COMPLETED;
                        } else {
                                //                                pclog("!completed %02x %02x %02x\n", data->sense_key, data->asc,
                                //                                data->ascq);
                                data->data_in[2] = data->sense_key;
                                data->data_in[12] = data->asc;
                                data->data_in[13] = data->ascq;
                        }
                } else {
                        data->data_in[2] = SENSE_ILLEGAL_REQUEST;
                        data->data_in[12] = ASC_AUDIO_PLAY_OPERATION;
                        data->data_in[13] = (data->cd_status == CD_STATUS_PLAYING) ? ASCQ_AUDIO_PLAY_OPERATION_IN_PROGRESS
                                                                                   : ASCQ_AUDIO_PLAY_OPERATION_PAUSED;
                }

                data->data_in[7] = 0;

                /* Clear the sense stuff as per the spec. */
                atapi_sense_clear(data, temp_command, 0);

                data->bytes_expected = data->data_pos_write = MIN(alloc_length, 18);
                return alloc_length ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;

        case SCSI_SEEK_6:
                if (data->cmd_pos == CMD_POS_IDLE) {
                        uint32_t old_pos = data->cdpos;
                        int seek_time;

                        data->cdpos = (((uint32_t)cdb[1] & 0x1f) << 16) | ((uint32_t)cdb[2] << 8) | (uint32_t)cdb[3];

                        drivesnd_cd_read(data->cdpos);
                        seek_time = get_seek_time(data, old_pos, data->cdpos);
                        if (seek_time) {
                                data->cmd_pos = CMD_POS_WAIT;
                                data->new_cmd_pos = CMD_POS_COMPLETE;
                                data->wait_time = seek_time;
                                timer_set_delay_u64(&data->callback_timer, 1000 * TIMER_USEC);
                                return SCSI_PHASE_COMMAND;
                        }
                }
                data->cmd_pos = CMD_POS_IDLE;
                return SCSI_PHASE_STATUS;

        case GPCMD_SET_SPEED:
                data->cur_speed = (cdb[3] | (cdb[2] << 8)) / 176;
                if (data->cur_speed < 1)
                        data->cur_speed = 1;
                else if (data->cur_speed > data->max_speed)
                        data->cur_speed = data->max_speed;
                if (is_recorder_model(data))
                        set_write_kbps(data, cdb[5] | (cdb[4] << 8));
                data->cmd_pos = CMD_POS_IDLE;
                return SCSI_PHASE_STATUS;

        case GPCMD_MECHANISM_STATUS: /*0xbd*/
                alloc_length = (cdb[7] << 16) | (cdb[8] << 8) | cdb[9];

                if (alloc_length == 0)
                        fatal("Zero allocation length to MECHANISM STATUS not impl.\n");

                data->data_in[0] = 0;
                data->data_in[1] = 0;
                data->data_in[2] = 0;
                data->data_in[3] = 0;
                data->data_in[4] = 0;
                data->data_in[5] = 1;
                data->data_in[6] = 0;
                data->data_in[7] = 0;
                // len = 8;

                data->data_pos_read = 0;
                data->bytes_expected = data->data_pos_write = MIN(alloc_length, 8);
                return alloc_length ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;

        case GPCMD_READ_TOC_PMA_ATIP:
                //                pclog("Read TOC ready? %08X\n",ide);
                toc_format = cdb[2] & 0xf;
                if (toc_format == 0)
                        toc_format = (cdb[9] >> 6) & 3;
                alloc_length = cdb[8] + (cdb[7] << 8);
                if (is_recorder_model(data) && toc_format == 3)
                        return read_pma(data, alloc_length);
                if (is_recorder_model(data) && toc_format == 4)
                        return read_atip(data, alloc_length);
                {
                        cd_recordable_t info;

                        /* A disc with no closed session has no TOC yet (one whose only track is closed gives it already). */
                        if (toc_format <= 2 && cd_recordable(&info) && !info.has_toc) {
                                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                                data->cmd_pos = CMD_POS_IDLE;
                                return SCSI_PHASE_STATUS;
                        }
                }
                switch (toc_format) {
                case 0: /*Normal*/
                        //			pclog("ATAPI: READ TOC type requested: Normal\n");
                        len = atapi->readtoc(data->data_in, cdb[6], msf, alloc_length, 0);
                        break;
                case 1: /*Multi session*/
                        //			pclog("ATAPI: READ TOC type requested: Multi-session\n");
                        len = atapi->readtoc_session(data->data_in, msf, alloc_length);
                        data->data_in[0] = 0;
                        data->data_in[1] = 0xA;
                        break;
                case 2: /*Raw*/
                        //			pclog("ATAPI: READ TOC type requested: Raw TOC\n");
                        len = atapi->readtoc_raw(data->data_in, alloc_length);
                        break;
                default:
                        atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_LBA_OUT_OF_RANGE, 0);
                        data->cmd_pos = CMD_POS_IDLE;
                        return SCSI_PHASE_STATUS;
                }
                data->data_pos_read = 0;
                data->bytes_expected = data->data_pos_write = MIN(alloc_length, len);
                return alloc_length ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;

        case GPCMD_READ_CD:
                //                pclog("Read CD : start LBA %02X%02X%02X%02X Length %02X%02X%02X Flags
                //                %02X\n",cdb[2],cdb[3],cdb[4],cdb[5],cdb[6],cdb[7],cdb[8],cdb[9]);
                rcdmode = cdb[9] & 0xF8;
                if ((rcdmode != 0x10) && (rcdmode != 0xF8)) {
                        atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_OPCODE, 0);
                        data->cmd_pos = CMD_POS_IDLE;
                        return SCSI_PHASE_STATUS;
                }

                if (data->cmd_pos == CMD_POS_IDLE) {
                        uint32_t old_pos = data->cdpos;
                        int seek_time;

                        data->cdlen = (cdb[6] << 16) | (cdb[7] << 8) | cdb[8];
                        data->cdpos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];

                        data->cmd_pos = CMD_POS_START_SECTOR;
                        data->bytes_expected = data->cdlen * ((rcdmode == 0x10) ? 2048 : 2352);
                        if (data->is_atapi) {
                                if (rcdmode == 0x10)
                                        atapi_set_transfer_granularity(data->atapi_dev, 2048);
                                else
                                        atapi_set_transfer_granularity(data->atapi_dev, 2352);
                        }

                        drivesnd_cd_read(data->cdpos);
                        seek_time = get_seek_time(data, old_pos, data->cdpos);
                        if (seek_time) {
                                data->cmd_pos = CMD_POS_WAIT;
                                data->new_cmd_pos = CMD_POS_START_SECTOR;
                                data->wait_time = seek_time;
                                timer_set_delay_u64(&data->callback_timer, 1000 * TIMER_USEC);
                                return SCSI_PHASE_COMMAND;
                        }
                }
                if (data->cmd_pos == CMD_POS_WAIT)
                        return SCSI_PHASE_COMMAND;
                if (!data->cdlen) {
                        data->cmd_pos = CMD_POS_IDLE;
                        return SCSI_PHASE_STATUS;
                }
                if (data->cmd_pos == CMD_POS_START_SECTOR) {
                        uint64_t time = (((uint64_t)SECTOR_TIME * TIMER_USEC) / data->cur_speed) * (uint64_t)data->cdlen;

                        data->cmd_pos = CMD_POS_WAIT;
                        data->new_cmd_pos = CMD_POS_TRANSFER;

                        if (time > (TIMER_USEC * 1000ull)) {
                                data->wait_time = (int)(time / (TIMER_USEC * 1000ull));
                                timer_set_delay_u64(&data->callback_timer, time % (TIMER_USEC * 1000ull));
                        } else {
                                timer_set_delay_u64(&data->callback_timer, time);
                                data->wait_time = 1;
                        }
                        return SCSI_PHASE_COMMAND;
                }

                if (rcdmode == 0x10) {
                        c = MIN(data->cdlen, MAX_NR_SECTORS);
                        if (atapi->readsector(data->data_in, data->cdpos, c)) {
                                //                                pclog("Read sector failed\n");
                                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_LBA_OUT_OF_RANGE, 0);
                                data->cmd_pos = CMD_POS_IDLE;
                                return SCSI_PHASE_STATUS;
                        }
                        data->cdpos += c;
                        data->cdlen -= c;
                } else {
                        for (c = 0; c < MAX_NR_SECTORS; c++) {
                                atapi->readsector_raw(&data->data_in[c * 2352], data->cdpos);

                                data->cdpos++;
                                data->cdlen--;
                                if (!data->cdlen) {
                                        c++;
                                        break;
                                }
                        }
                }
                readflash_set(READFLASH_HDC, data->id);

                data->data_pos_read = 0;
                data->data_pos_write = c * ((rcdmode == 0x10) ? 2048 : 2352);
                return SCSI_PHASE_DATA_IN;

        case GPCMD_READ_6:
        case GPCMD_READ_10:
        case GPCMD_READ_12:
                //                pclog("Read: cmd_pos=%i cdlen=%i %p\n", data->cmd_pos, data->cdlen, &data->data_in[0]);

                //		readcdmode = 0;
                if (data->cmd_pos == CMD_POS_IDLE) {
                        uint32_t old_pos = data->cdpos;
                        int seek_time;

                        if (cdb[0] == GPCMD_READ_6) {
                                data->cdlen = cdb[4];
                                data->cdpos = (((uint32_t)cdb[1] & 0x1f) << 16) | ((uint32_t)cdb[2] << 8) | (uint32_t)cdb[3];
                        } else if (cdb[0] == GPCMD_READ_10) {
                                data->cdlen = (cdb[7] << 8) | cdb[8];
                                data->cdpos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                        } else {
                                data->cdlen = ((uint32_t)cdb[6] << 24) | ((uint32_t)cdb[7] << 16) | ((uint32_t)cdb[8] << 8) |
                                              (uint32_t)cdb[9];
                                data->cdpos = ((uint32_t)cdb[2] << 24) | ((uint32_t)cdb[3] << 16) | ((uint32_t)cdb[4] << 8) |
                                              (uint32_t)cdb[5];
                        }
                        //                	pclog("cdpos=%08x cdlen=%08x\n", data->cdpos, data->cdlen);

                        data->cmd_pos = CMD_POS_START_SECTOR;
                        data->bytes_expected = data->cdlen * 2048;
                        if (data->is_atapi)
                                atapi_set_transfer_granularity(data->atapi_dev, 2048);

                        drivesnd_cd_read(data->cdpos);
                        seek_time = get_seek_time(data, old_pos, data->cdpos);

                        if (seek_time) {
                                data->cmd_pos = CMD_POS_WAIT;
                                data->new_cmd_pos = CMD_POS_START_SECTOR;
                                data->wait_time = seek_time;
                                timer_set_delay_u64(&data->callback_timer, 1000 * TIMER_USEC);
                                return SCSI_PHASE_COMMAND;
                        }
                }
                if (data->cmd_pos == CMD_POS_WAIT)
                        return SCSI_PHASE_COMMAND;
                if (!data->cdlen) {
                        data->cmd_pos = CMD_POS_IDLE;
                        return SCSI_PHASE_STATUS;
                }
                if (data->cmd_pos == CMD_POS_START_SECTOR) {
                        uint64_t time = (((uint64_t)SECTOR_TIME * TIMER_USEC) / data->cur_speed) * (uint64_t)data->cdlen;

                        data->cmd_pos = CMD_POS_WAIT;
                        data->new_cmd_pos = CMD_POS_TRANSFER;

                        if (time > (TIMER_USEC * 1000ull)) {
                                data->wait_time = (int)(time / (TIMER_USEC * 1000ull));
                                timer_set_delay_u64(&data->callback_timer, time % (TIMER_USEC * 1000ull));
                        } else {
                                timer_set_delay_u64(&data->callback_timer, time);
                                data->wait_time = 1;
                        }
                        return SCSI_PHASE_COMMAND;
                }

                readflash_set(READFLASH_HDC, data->id);
                c = MIN(data->cdlen, MAX_NR_SECTORS);
                if (atapi->readsector(data->data_in, data->cdpos, c)) {
                        //                        pclog("Read sector failed\n");
                        atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_LBA_OUT_OF_RANGE, 0);
                        data->cmd_pos = CMD_POS_IDLE;
                        return SCSI_PHASE_STATUS;
                }
                data->cdpos += c;
                data->cdlen -= c;

                data->data_pos_read = 0;
                data->data_pos_write = c * 2048;
                return SCSI_PHASE_DATA_IN;

        case GPCMD_READ_HEADER:
                alloc_length = cdb[8] | (cdb[7] << 8);
                if (msf) {
                        atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_OPCODE, 0);
                        return SCSI_PHASE_STATUS;
                }
                for (c = 0; c < 4; c++)
                        data->data_in[c + 4] = cdb[c + 2];
                data->data_in[0] = 1; /*2048 bytes user data*/
                data->data_in[1] = data->data_in[2] = data->data_in[3] = 0;

                data->bytes_expected = data->data_pos_write = MIN(6, alloc_length);
                return alloc_length ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;

        case GPCMD_MODE_SENSE_6:
        case GPCMD_MODE_SENSE_10:
                temp_command = cdb[0];

                if (temp_command == GPCMD_MODE_SENSE_6)
                        len = cdb[4];
                else
                        len = cdb[8] | (cdb[7] << 8);

                c = cdb[2] & 0x3F;

                memset(data->data_in, 0, len);
                alloc_length = len;
                // for (c=0;c<len;c++) idebufferb[c]=0;
                if (!(mode_sense_pages[c] & IMPLEMENTED) || (c == GPMODE_WRITE_PARAMETERS_PAGE && !is_recorder_model(data))) {
                        atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                        return SCSI_PHASE_STATUS;
                }

                if (temp_command == GPCMD_MODE_SENSE_6) {
                        len = ide_atapi_mode_sense(data, 4, c, (cdb[2] >> 6) == 1);
                        data->data_in[0] = len - 1;
                        data->data_in[1] = 3; /*120mm data CD-ROM*/
                } else {
                        len = ide_atapi_mode_sense(data, 8, c, (cdb[2] >> 6) == 1);
                        data->data_in[0] = (len - 2) >> 8;
                        data->data_in[1] = (len - 2) & 255;
                        data->data_in[2] = 3; /*120mm data CD-ROM*/
                }

                data->bytes_expected = data->data_pos_write = MIN(len, alloc_length);
                data->cmd_pos = CMD_POS_IDLE;
                return alloc_length ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;

        case GPCMD_MODE_SELECT_6:
        case GPCMD_MODE_SELECT_10:
                if (data->cmd_pos == CMD_POS_IDLE) {
                        int len;

                        if (cdb[0] == GPCMD_MODE_SELECT_6) {
                                len = cdb[4];
                                data->prefix_len = 6;
                        } else {
                                len = (cdb[7] << 8) | cdb[8];
                                data->prefix_len = 10;
                        }

                        data->cmd_pos = CMD_POS_TRANSFER;
                        data->bytes_required = len;
                        return SCSI_PHASE_DATA_OUT;
                }
                if (data->bytes_received == data->bytes_required) {
                        cdrom_mode_select(data, data->bytes_required);
                        data->cmd_pos = CMD_POS_IDLE;
                        return SCSI_PHASE_STATUS;
                }
                return SCSI_PHASE_DATA_OUT;

        case GPCMD_GET_EVENT_STATUS_NOTIFICATION: /*0x4a*/
                temp_command = cdb[0];
                alloc_length = (cdb[7] << 16) | (cdb[8] << 8) | cdb[9];

                {
                        struct __attribute__((__packed__)) {
                                uint8_t opcode;
                                uint8_t polled;
                                uint8_t reserved2[2];
                                uint8_t class;
                                uint8_t reserved3[2];
                                uint16_t len;
                                uint8_t control;
                        } * gesn_cdb;

                        struct __attribute__((__packed__)) {
                                uint16_t len;
                                uint8_t notification_class;
                                uint8_t supported_events;
                        } * gesn_event_header;
                        unsigned int used_len;

                        gesn_cdb = (void *)cdb;
                        gesn_event_header = (void *)data->data_in;

                        /* It is fine by the MMC spec to not support async mode operations */
                        if (!(gesn_cdb->polled & 0x01)) { /* asynchronous mode */
                                /* Only polling is supported, asynchronous mode is not. */
                                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_OPCODE, 0);
                                return SCSI_PHASE_STATUS;
                        }

                        /* polling mode operation */

                        /*
                         * These are the supported events.
                         *
                         * We currently only support requests of the 'media' type.
                         * Notification class requests and supported event classes are bitmasks,
                         * but they are built from the same values as the "notification class"
                         * field.
                         */
                        gesn_event_header->supported_events = 1 << GESN_MEDIA;

                        /*
                         * We use |= below to set the class field; other bits in this byte
                         * are reserved now but this is useful to do if we have to use the
                         * reserved fields later.
                         */
                        gesn_event_header->notification_class = 0;

                        /*
                         * Responses to requests are to be based on request priority.  The
                         * notification_class_request_type enum above specifies the
                         * priority: upper elements are higher prio than lower ones.
                         */
                        if (gesn_cdb->class & (1 << GESN_MEDIA)) {
                                gesn_event_header->notification_class |= GESN_MEDIA;
                                used_len = atapi_event_status(data, data->data_in);
                        } else {
                                gesn_event_header->notification_class = 0x80; /* No event available */
                                used_len = sizeof(*gesn_event_header);
                        }
                        len = used_len;
                        gesn_event_header->len = used_len - sizeof(*gesn_event_header);
                }

                data->bytes_expected = data->data_pos_write = MIN(alloc_length, len);
                data->cmd_pos = CMD_POS_IDLE;
                return alloc_length ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;

        case GPCMD_READ_DISC_INFORMATION:
                alloc_length = cdb[8] | (cdb[7] << 8);
                {
                        cd_recordable_t info;
                        cd_track_t t;

                        if ((cdb[1] & 7) != 0) { /* Only the standard disc information */
                                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                                return SCSI_PHASE_STATUS;
                        }
                        if (drive_recordable(data, &info))
                                return recorder_disc_information(data, &info, alloc_length);
                        memset(data->data_in, 0, 34);
                        c = disc_last_track();
                        data->data_in[6] = c;                                  /* last track of last session */
                        data->data_in[4] = disc_track(c, &t) ? t.session : 1; /* # of sessions */
                        while (c > 1 && disc_track(c - 1, &t) && t.session == data->data_in[4])
                                c--;
                        data->data_in[5] = c; /* first track of last session */
                }

                data->data_in[1] = 32;
                data->data_in[2] = 0xe;  /* last session complete, disc finalized */
                data->data_in[3] = 1;    /* first track on disc */
                data->data_in[7] = 0x20; /* unrestricted use */
                data->data_in[8] = 0x00; /* CD-ROM */

                data->bytes_expected = data->data_pos_write = MIN(alloc_length, 34);
                data->cmd_pos = CMD_POS_IDLE;
                return alloc_length ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;

        case GPCMD_PLAY_AUDIO_10:
        case GPCMD_PLAY_AUDIO_12:
        case GPCMD_PLAY_AUDIO_MSF:
                /*This is apparently deprecated in the ATAPI spec, and apparently
                  has been since 1995 (!). Hence I'm having to guess most of it*/
                if (cdb[0] == GPCMD_PLAY_AUDIO_10) {
                        pos = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                        len = (cdb[7] << 8) | cdb[8];
                } else if (cdb[0] == GPCMD_PLAY_AUDIO_MSF) {
                        pos = (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                        len = (cdb[6] << 16) | (cdb[7] << 8) | cdb[8];
                } else {
                        pos = (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
                        len = (cdb[7] << 16) | (cdb[8] << 8) | cdb[9];
                }

                if ((cdrom_drive < 1) || (data->cd_status <= CD_STATUS_DATA_ONLY) ||
                    !atapi->is_track_audio(pos, (cdb[0] == GPCMD_PLAY_AUDIO_MSF) ? 1 : 0)) {
                        atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_MODE_FOR_THIS_TRACK, 0);
                        return SCSI_PHASE_STATUS;
                }

                atapi->playaudio(pos, len, (cdb[0] == GPCMD_PLAY_AUDIO_MSF) ? 1 : 0);
                sound_cd_audio_changed();
                drivesnd_cd_audio(1);
                data->cmd_pos = CMD_POS_IDLE;
                return SCSI_PHASE_STATUS;

        case GPCMD_READ_SUBCHANNEL:
                alloc_length = cdb[8] | (cdb[7] << 8);
                if (cdb[3] != 1) {
                        atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_OPCODE, 0);
                        return SCSI_PHASE_STATUS;
                }
                pos = 0;
                data->data_in[pos++] = 0;
                data->data_in[pos++] = 0; /*Audio status*/
                data->data_in[pos++] = 0;
                data->data_in[pos++] = 0; /*Subchannel length*/
                data->data_in[pos++] = 1; /*Format code*/
                data->data_in[1] = atapi->getcurrentsubchannel(&data->data_in[5], msf);
                //                pclog("Read subchannel complete - audio status %02X\n",idebufferb[1]);
                len = 11 + 5;
                if (!(cdb[2] & 0x40))
                        len = 4;

                data->bytes_expected = data->data_pos_write = MIN(alloc_length, len);
                return alloc_length ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;

        case GPCMD_START_STOP_UNIT:
                if (!cdb[4]) {
                        atapi->stop();
                        sound_cd_audio_changed();
                        drivesnd_cd_audio(0);
                } else if (cdb[4] == 2) {
                        atapi->eject();
                        drivesnd_cd_tray(1);
                } else if (cdb[4] == 3) {
                        atapi->load();
                        drivesnd_cd_tray(0);
                }
                data->cmd_pos = CMD_POS_IDLE;
                return SCSI_PHASE_STATUS;

        case GPCMD_INQUIRY:
                page_code = cdb[2];
                max_len = cdb[4];
                alloc_length = max_len;
                temp_command = cdb[0];

                if (cdb[1] & 1) {
                        preamble_len = 4;
                        size_idx = 3;

                        data->data_in[idx++] = 05;
                        data->data_in[idx++] = page_code;
                        data->data_in[idx++] = 0;

                        idx++;

                        switch (page_code) {
                        case 0x00:
                                data->data_in[idx++] = 0x00;
                                data->data_in[idx++] = 0x83;
                                break;

                        case 0x83:
                                if (idx + 24 > max_len) {
                                        atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_DATA_PHASE_ERROR, 0);
                                        return SCSI_PHASE_STATUS;
                                }
                                data->data_in[idx++] = 0x02;
                                data->data_in[idx++] = 0x00;
                                data->data_in[idx++] = 0x00;
                                data->data_in[idx++] = 20;
                                ide_padstr8(data->data_in + idx, 20, "53R141"); /* Serial */
                                idx += 20;

                                if (idx + 72 > max_len) {
                                        goto atapi_out;
                                }
                                data->data_in[idx++] = 0x02;
                                data->data_in[idx++] = 0x01;
                                data->data_in[idx++] = 0x00;
                                data->data_in[idx++] = 68;
                                ide_padstr8(data->data_in + idx, 8, cd_models[cd_data->cur_model].vendor_8); /* Vendor */
                                idx += 8;
                                ide_padstr8(data->data_in + idx, 40,
                                            cd_models[cd_data->cur_model].model_and_firmware_40); /* Product */
                                idx += 40;
                                ide_padstr8(data->data_in + idx, 20, cd_models[cd_data->cur_model].serial_20); /* Product */
                                idx += 20;
                                break;

                        default:
                                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                                return SCSI_PHASE_STATUS;
                        }
                } else {
                        preamble_len = 5;
                        size_idx = 4;

                        data->data_in[0] = 5;    /*CD-ROM*/
                        data->data_in[1] = 0x80; /*Removable*/
                        if (data->is_atapi) {
                                data->data_in[2] = 0;    /*Not ANSI compliant*/
                                data->data_in[3] = 0x21; /*ATAPI compliant*/
                        } else {
                                data->data_in[2] = 2; /*SCSI-2 compliant*/
                                data->data_in[3] = 0x02;
                        }
                        data->data_in[4] = 31;
                        data->data_in[5] = 0;
                        data->data_in[6] = 0;
                        data->data_in[7] = 0;

                        ide_padstr8(data->data_in + 8, 8, cd_models[cd_data->cur_model].vendor_8);    /* Vendor */
                        ide_padstr8(data->data_in + 16, 16, cd_models[cd_data->cur_model].model_16);  /* Product */
                        ide_padstr8(data->data_in + 32, 4, cd_models[cd_data->cur_model].firmware_4); /* Revision */

                        idx = 36;
                }

        atapi_out:
                data->data_in[size_idx] = idx - preamble_len;

                data->bytes_expected = data->data_pos_write = MIN(alloc_length, idx);
                return alloc_length ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;

        case GPCMD_PREVENT_REMOVAL:
                data->cmd_pos = CMD_POS_IDLE;
                return SCSI_PHASE_STATUS;

        case GPCMD_PAUSE_RESUME:
                if (cdb[8] & 1)
                        atapi->resume();
                else
                        atapi->pause();
                sound_cd_audio_changed();
                drivesnd_cd_audio(cdb[8] & 1);
                data->cmd_pos = CMD_POS_IDLE;
                return SCSI_PHASE_STATUS;

        case GPCMD_SEEK:
                if (data->cmd_pos == CMD_POS_IDLE) {
                        uint32_t old_pos = data->cdpos;
                        int seek_time;

                        data->cdpos = (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];

                        atapi->seek(data->cdpos);

                        drivesnd_cd_read(data->cdpos);
                        seek_time = get_seek_time(data, old_pos, data->cdpos);
                        if (seek_time) {
                                data->cmd_pos = CMD_POS_WAIT;
                                data->new_cmd_pos = CMD_POS_COMPLETE;
                                data->wait_time = seek_time;
                                timer_set_delay_u64(&data->callback_timer, 1000 * TIMER_USEC);
                                return SCSI_PHASE_COMMAND;
                        }
                }
                data->cmd_pos = CMD_POS_IDLE;
                return SCSI_PHASE_STATUS;

        case GPCMD_READ_CDROM_CAPACITY:
                size = atapi->size(); /* number of sectors */
                if (size)
                        size--; /* READ CAPACITY returns the last LBA */
                scsi_add_data(data, (size >> 24) & 0xff);
                scsi_add_data(data, (size >> 16) & 0xff);
                scsi_add_data(data, (size >> 8) & 0xff);
                scsi_add_data(data, size & 0xff);
                scsi_add_data(data, (2048 >> 24) & 0xff);
                scsi_add_data(data, (2048 >> 16) & 0xff);
                scsi_add_data(data, (2048 >> 8) & 0xff);
                scsi_add_data(data, 2048 & 0xff);
                pclog("READ_CDROM_CAPACITY %08x\n", size);
                data->cmd_pos = CMD_POS_IDLE;
                return SCSI_PHASE_DATA_IN;

        case GPCMD_STOP_PLAY_SCAN:
                atapi->stop();
                sound_cd_audio_changed();
                drivesnd_cd_audio(0);
                data->cmd_pos = CMD_POS_IDLE;
                return SCSI_PHASE_STATUS;

        case GPCMD_GET_CONFIGURATION:
                return get_configuration(data, cdb);

        case GPCMD_WRITE_10:
        case GPCMD_WRITE_12:
                return cd_write(data, cdb);

        case GPCMD_SYNCHRONIZE_CACHE:
        case GPCMD_READ_TRACK_INFORMATION:
        case GPCMD_RESERVE_TRACK:
        case GPCMD_SEND_OPC_INFORMATION:
        case GPCMD_CLOSE_TRACK_SESSION:
        case GPCMD_READ_BUFFER_CAPACITY:
        case GPCMD_SEND_CUE_SHEET:
        case GPCMD_BLANK:
        case GPCMD_FORMAT_UNIT:
        case GPCMD_READ_FORMAT_CAPACITIES:
        case GPCMD_GET_PERFORMANCE:
        case GPCMD_SET_STREAMING:
        case GPCMD_SEND_DVD_STRUCTURE:
                return recorder_command(data, cdb);

        case GPCMD_READ_DVD_STRUCTURE:
                return dvd_read_structure(data, cdb);

        case GPCMD_REPORT_KEY:
                return dvd_report_key(data, cdb);

        case GPCMD_SEND_KEY:
                if (!atapi->passthrough) {
                        atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0);
                        return SCSI_PHASE_STATUS;
                }
                if (data->cmd_pos == CMD_POS_IDLE) {
                        data->cmd_pos = CMD_POS_TRANSFER;
                        data->bytes_required = (cdb[8] << 8) | cdb[9];
                        if (data->bytes_required)
                                return SCSI_PHASE_DATA_OUT;
                }
                if (data->bytes_received == data->bytes_required)
                        return dvd_passthrough(data, cdb, data->data_out, data->bytes_required, 0);
                return SCSI_PHASE_DATA_OUT;

        default:
                atapi_cmd_error(data, SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_OPCODE, 0);
                return SCSI_PHASE_STATUS;
        }
}

static uint8_t scsi_cd_read(void *p) {
        scsi_cd_data_t *data = p;
        uint8_t temp;

        data->data_bytes_read++;
        temp = data->data_in[data->data_pos_read++];

        if (data->data_pos_read == data->data_pos_write && data->data_bytes_read < data->bytes_expected)
                scsi_cd_command(data->cdb, data);

        return temp;
}

static void scsi_cd_write(uint8_t val, void *p) {
        scsi_cd_data_t *data = p;

        data->data_out[data->data_pos_write++] = val;

        data->bytes_received++;

        if (data->data_pos_write > BUFFER_SIZE)
                fatal("Exceeded data_out buffer size\n");
}

static int scsi_cd_read_complete(void *p) {
        scsi_cd_data_t *data = p;

        return (data->data_bytes_read == data->bytes_expected);
}
static int scsi_cd_write_complete(void *p) {
        scsi_cd_data_t *data = p;

        return (data->bytes_received == data->bytes_required);
}

static void scsi_cd_start_command(void *p) {
        scsi_cd_data_t *data = p;

        data->bytes_received = 0;
        data->bytes_required = 0;
        data->data_pos_read = data->data_pos_write = 0;
        data->data_bytes_read = data->bytes_expected = 0;

        data->received_cdb = 0;

        data->cmd_pos = CMD_POS_IDLE;
        memset(data->data_in, 0, 256);
}

static uint8_t scsi_cd_get_status(void *p) {
        scsi_cd_data_t *data = p;

        return data->status;
}

static uint8_t scsi_cd_get_sense_key(void *p) {
        scsi_cd_data_t *data = p;

        return data->sense_key;
}

static int scsi_cd_get_bytes_required(void *p) {
        scsi_cd_data_t *data = p;

        return data->bytes_required - data->bytes_received;
}

static void scsi_cd_atapi_identify(uint16_t *buffer, void *p) {
        scsi_cd_data_t *data = p;

        memset(buffer, 0, 512);

        buffer[0] = 0x8000 | (5 << 8) | 0x80 | (2 << 5); /* ATAPI device, CD-ROM drive, removable media, accelerated DRQ */
        ide_padstr((char *)(buffer + 10), cd_models[cd_data->cur_model].serial2_20, 20); /* Serial Number */
        ide_padstr((char *)(buffer + 23), cd_models[cd_data->cur_model].firmware2_8, 8); /* Firmware */
        ide_padstr((char *)(buffer + 27), cd_models[cd_data->cur_model].model2_40, 40);  /* Model */
        buffer[49] = 0x300;                                                              /*DMA and LBA supported*/
        buffer[51] = 120;
        buffer[52] = 120;
        buffer[53] = 2; /*Words 64-70 are valid*/
        buffer[62] = 0x0000;
        buffer[63] = 0x0007 | (0x100 << data->mdma_mode); /*Multi-word DMA 0, 1 & 2*/
        buffer[64] = 0x0003;                              /*PIO Modes 3 & 4*/
        if (data->pio_mode >= 3)
                buffer[64] |= (0x100 << (data->pio_mode - 3));
        buffer[65] = 120;     /*Minimum multi-word cycle time*/
        buffer[66] = 120;     /*Recommended multi-word cycle time*/
        buffer[67] = 120;     /*Minimum PIO cycle time*/
        buffer[126] = 0xfffe; /* Interpret zero byte count limit as maximum length */
}

static int scsi_cd_atapi_set_feature(uint8_t feature, uint8_t val, void *p) {
        scsi_cd_data_t *data = p;

        switch (feature) {
        case FEATURE_SET_TRANSFER_MODE:
                if (!(val & 0xfe)) {
                        /*Default transfer mode*/
                        data->pio_mode = 0;
                        return 1;
                } else if ((val & 0xf8) == 0x08) {
                        /*PIO transfer mode*/
                        if ((val & 7) > 4)
                                return 0;
                        data->pio_mode = (val & 7);
                        return 1;
                } else if ((val & 0xf8) == 0x20) {
                        /*Multi-word DMA transfer mode*/
                        if ((val & 7) > 2)
                                return 0;
                        data->mdma_mode = (val & 7);
                        return 1;
                }
                return 0; /*Invalid data*/

        case FEATURE_ENABLE_IRQ_OVERLAPPED:
        case FEATURE_ENABLE_IRQ_SERVICE:
        case FEATURE_DISABLE_REVERT:
        case FEATURE_DISABLE_IRQ_OVERLAPPED:
        case FEATURE_DISABLE_IRQ_SERVICE:
        case FEATURE_ENABLE_REVERT:
                return 1;
        }

        return 0; /*Feature not supported*/
}

scsi_device_t scsi_cd = {
        scsi_cd_init,
        scsi_cd_atapi_init,
        scsi_cd_close,
        scsi_cd_reset,

        scsi_cd_start_command,
        scsi_cd_command,

        scsi_cd_get_status,
        scsi_cd_get_sense_key,
        scsi_cd_get_bytes_required,

        scsi_cd_atapi_identify,
        scsi_cd_atapi_set_feature,

        scsi_cd_read,
        scsi_cd_write,
        scsi_cd_read_complete,
        scsi_cd_write_complete,
};
