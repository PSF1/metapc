#ifndef __IDE_ATAPI__
#define __IDE_ATAPI__

#include "scsi.h"

struct cd_recordable_t;

/*ATAPI stuff*/
typedef struct ATAPI {
        int (*ready)(void);
        int (*medium_changed)(void);
        int (*readtoc)(uint8_t *b, uint8_t starttrack, int msf, int maxlen, int single);
        int (*readtoc_session)(uint8_t *b, int msf, int maxlen);
        int (*readtoc_raw)(uint8_t *b, int maxlen);
        uint8_t (*getcurrentsubchannel)(uint8_t *b, int msf);
        int (*readsector)(uint8_t *b, int sector, int count);
        void (*readsector_raw)(uint8_t *b, int sector);
        void (*playaudio)(uint32_t pos, uint32_t len, int ismsf);
        void (*seek)(uint32_t pos);
        void (*load)(void);
        void (*eject)(void);
        void (*pause)(void);
        void (*resume)(void);
        uint32_t (*size)(void);
        int (*status)(void);
        int (*is_track_audio)(uint32_t pos, int ismsf);
        void (*stop)(void);
        void (*exit)(void);
        /* Optional (may be NULL). Kind of disc loaded: CD_DISC_NONE / CD_DISC_CD / CD_DISC_DVD. */
        int (*disc_type)(void);
        /* Optional (may be NULL). Send a CDB straight to a physical drive.
           data_in: 1 = drive -> host, 0 = host -> drive. *len is the buffer size on entry and the
           bytes transferred on return. sense receives 18 bytes of sense data on CHECK CONDITION.
           Returns the SCSI status (0 = GOOD, 2 = CHECK CONDITION) or -1 if the request couldn't be sent. */
        int (*passthrough)(const uint8_t *cdb, int cdb_len, uint8_t *buf, int *len, int data_in, uint8_t *sense);

        /* Optional recorder operations (NULL on read-only backends). The ones that can fail return 0 on
           success or the sense data to report, packed with CD_WRITE_ERROR(). */
        /* Fills in *info and returns 1 when the disc loaded can be written (a recordable disc), else 0. */
        int (*recordable)(struct cd_recordable_t *info);
        /* Writes count 2048-byte sectors at lba. With b == NULL it only checks that the write may go ahead. */
        int (*writesectors)(const uint8_t *b, uint32_t lba, int count);
        /* RESERVE TRACK: gives the open track a fixed size in sectors. */
        int (*reserve_track)(uint32_t size);
        int (*close_track)(void);
        /* Closes the session and, as multisession is not supported yet, the disc. */
        int (*close_session)(void);
        /* BLANK (CD-RW only): type is the blanking type of the command. */
        int (*blank)(int type);
} ATAPI;

#define CD_DISC_NONE 0
#define CD_DISC_CD 1
#define CD_DISC_DVD 2

/* A recordable disc, as a recorder backend describes it. Phase 1 writes one data track (mode 1, track at once)
   in one session, so track 1 starts at LBA 0 and the image holds that track sector for sector. */
#define CD_MEDIA_CDR 1
#define CD_MEDIA_CDRW 2

#define CD_WDISC_BLANK 0
#define CD_WDISC_APPENDABLE 1 /* track 1 open or closed, session still open */
#define CD_WDISC_COMPLETE 2

#define CD_WTRACK_NONE 0 /* nothing written or reserved yet: track 1 is the blank invisible track */
#define CD_WTRACK_OPEN 1
#define CD_WTRACK_CLOSED 2

typedef struct cd_recordable_t {
        int media;         /* CD_MEDIA_* */
        int disc;          /* CD_WDISC_* */
        int track;         /* CD_WTRACK_*: state of track 1 */
        uint32_t capacity; /* sectors the disc holds: the start of the last possible lead-out */
        uint32_t written;  /* sectors written to track 1 */
        uint32_t reserved; /* size given to track 1 by RESERVE TRACK, 0 if none */
} cd_recordable_t;

#define CD_WRITE_ERROR(key, asc, ascq) (((key) << 16) | ((asc) << 8) | (ascq))

extern ATAPI *atapi;

void atapi_discchanged();

typedef struct atapi_device_t {
        scsi_bus_t bus;

        uint8_t command[12];
        int command_pos;

        int state;

        int max_transfer_len;

        uint8_t data[65536];
        int data_read_pos, data_write_pos;

        int bus_state;

        struct IDE *ide;

        int board;
        uint8_t *atastat;
        uint8_t *error;
        int *cylinder;

        int use_dma;
} atapi_device_t;

void atapi_data_write(atapi_device_t *atapi_dev, uint16_t val);
uint16_t atapi_data_read(atapi_device_t *atapi_dev);
void atapi_command_start(atapi_device_t *atapi, uint8_t features);
uint8_t atapi_read_iir(atapi_device_t *atapi_dev);
uint8_t atapi_read_drq(atapi_device_t *atapi_dev);
void atapi_process_packet(atapi_device_t *atapi_dev);
void atapi_set_transfer_granularity(atapi_device_t *atapi_dev, int size);
void atapi_reset(atapi_device_t *atapi_dev);

#endif
