#ifndef __IDE_ATAPI__
#define __IDE_ATAPI__

#include "scsi.h"

struct cd_recordable_t;
struct cd_track_t;
struct cd_write_mode_t;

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
        /* Fills in *track for the track of that number written to the disc, open or closed. Returns 0 if there is none. */
        int (*track)(int number, struct cd_track_t *track);
        /* Bytes of a block of a WRITE at lba in that mode, 0 if it can't be written so. */
        int (*write_block_size)(uint32_t lba, const struct cd_write_mode_t *mode);
        /* Writes count blocks at lba (a session starts with its pregap: the first one, at LBA -150). With b == NULL
           it only checks that the write may go ahead. */
        int (*writesectors)(const uint8_t *b, uint32_t lba, int count, const struct cd_write_mode_t *mode);
        /* SEND CUE SHEET: the layout of the session at once to be written, len bytes in entries of 8. */
        int (*send_cue_sheet)(const uint8_t *b, int len);
        /* RESERVE TRACK: opens the next track with a fixed size in sectors, to be written in that mode. */
        int (*reserve_track)(uint32_t size, const struct cd_write_mode_t *mode);
        int (*close_track)(void);
        /* Closes the session and, unless next_session (another one may follow), the disc. */
        int (*close_session)(int next_session);
        /* BLANK (CD-RW and DVD-RW): type is the blanking type of the command. */
        int (*blank)(int type);
        /* FORMAT UNIT (DVD+RW, DVD-RW): format_type is the type of the format descriptor (0x26 DVD+RW; 0x00, 0x10,
           0x15 a DVD-RW to restricted overwrite, 0x13 quick grow), blocks its number of blocks, restart its restart
           bit (DVD+RW: carry on with a format already begun, keeping the data). */
        int (*format)(int format_type, uint32_t blocks, int restart);
        /* SYNCHRONIZE CACHE: brings the disc's state file up to date. */
        void (*sync)(void);
        /* SEND DVD STRUCTURE of a dual layer disc: 0x20 the sectors of layer 0 (DVD+R DL); 0x21 the same of a DVD-R DL,
           where its middle area is shifted to; 0x22 a jump interval; 0x23 the address of the next jump; 0x24 where anchor
           point number (1 to 4) is read from. */
        int (*send_structure)(int format, int number, uint32_t value);
        /* Where that anchor point is read from, 0 if it is not remapped. */
        uint32_t (*anchor)(int number);
} ATAPI;

#define CD_DISC_NONE 0
#define CD_DISC_CD 1
#define CD_DISC_DVD 2

/* A recordable disc, as a recorder backend describes it: sessions of tracks, written at the next writable address.
   Only the last track of the last session may be open. A formatted DVD+RW, or a DVD-RW formatted to restricted
   overwrite, is one track the size of the disc that takes writes anywhere. */
#define CD_MEDIA_CDR 1
#define CD_MEDIA_CDRW 2
#define CD_MEDIA_DVDR 3   /* DVD-R */
#define CD_MEDIA_DVDRW 4  /* DVD-RW: sequential, or restricted overwrite once formatted */
#define CD_MEDIA_DVDPR 5  /* DVD+R */
#define CD_MEDIA_DVDPRW 6 /* DVD+RW: blank until formatted */
#define CD_MEDIA_DVDPR_DL 7 /* DVD+R dual layer */
#define CD_MEDIA_DVDR_DL 8  /* DVD-R dual layer: sequential, or layer jump recording */
#define CD_MEDIA_LAST CD_MEDIA_DVDR_DL

#define CD_MEDIA_IS_DVD(m) ((m) >= CD_MEDIA_DVDR)
#define CD_MEDIA_IS_DVDPR(m) ((m) == CD_MEDIA_DVDPR || (m) == CD_MEDIA_DVDPR_DL)
#define CD_MEDIA_IS_DL(m) ((m) == CD_MEDIA_DVDPR_DL || (m) == CD_MEDIA_DVDR_DL)
#define CD_MEDIA_IS_ERASABLE(m) ((m) == CD_MEDIA_CDRW || (m) == CD_MEDIA_DVDRW || (m) == CD_MEDIA_DVDPRW)

#define CD_WDISC_BLANK 0
#define CD_WDISC_APPENDABLE 1 /* the last session still open, or closed so that another one may follow */
#define CD_WDISC_COMPLETE 2

#define CD_WTRACK_NONE 0 /* nothing written or reserved yet in the last session: it only has the blank invisible track */
#define CD_WTRACK_OPEN 1
#define CD_WTRACK_CLOSED 2

typedef struct cd_recordable_t {
        int media;         /* CD_MEDIA_* */
        int disc;          /* CD_WDISC_* */
        int track;         /* CD_WTRACK_*: state of the last track of the last session */
        uint32_t capacity; /* sectors the disc holds: the start of the last possible lead-out */
        uint32_t written;  /* end of what is written: with an open track, the next writable address */
        uint32_t reserved; /* size given to the last track by RESERVE TRACK, 0 if none */
        int formatted;     /* DVD+RW formatted, DVD-RW in restricted overwrite: random access writes */
        int has_toc;       /* there are closed tracks a READ TOC can list */
        int sessions;      /* on the disc, the one still open (or still empty) included */
        int first_track;   /* of the last session: its first track */
        int last_track;    /* the last one written, open or closed; 0: none */
        int next_track;    /* the invisible track: the one a write would start, 0 if none (a track is open, or the disc
                              complete) */
        uint32_t next_start; /* where it starts */
        int32_t next_writable; /* where the next WRITE goes: next_start, or the pregap before it once there is a cue sheet */

        /* A dual layer disc */
        uint32_t layer_break; /* sectors of layer 0: the first one of layer 1 */
        int break_set;        /* chosen by the host, and no longer to be changed */
        int layer_jump;       /* CD_JUMP_*: how its last track, or the next one, jumps. Of a blank disc, once it is written in
                                 layer jump recording */
        uint32_t jump_interval; /* sectors, 0 if none was given */
        uint32_t jump_address;  /* the last sector on layer 0 before the jump asked for, 0 if none */
        uint32_t next_jump;     /* the last sector before the next jump, in the track open or the next one */
        uint32_t last_jump;     /* the same of the last jump done; 0: none */
        uint32_t jump_writable; /* next writable address of the open track; 0 once it is full */
        uint32_t jump_free;     /* sectors left from there */
} cd_recordable_t;

/* Layer jump recording of a DVD-R DL: the layers are written in turns, so that a drive that is no recorder never finds a
   blank one over what it reads. The values are those of READ TRACK INFORMATION. */
#define CD_JUMP_NONE 0
#define CD_JUMP_UNSPECIFIED 1 /* nobody said where to jump yet */
#define CD_JUMP_MANUAL 2      /* at the addresses the host gives, one at a time */
#define CD_JUMP_REGULAR 3     /* every so many sectors */

#define CD_TRACK_AUDIO 0
#define CD_TRACK_MODE1 1
#define CD_TRACK_MODE2 2

typedef struct cd_track_t {
        int session;
        int kind;       /* CD_TRACK_* */
        int control;    /* Q sub-channel control nibble: 4 data; 1 pre-emphasis, 2 copy permitted, 8 four channels */
        int open;       /* not closed yet */
        uint32_t start; /* its INDEX 01 */
        uint32_t end;   /* after its last sector */
        uint32_t last_jump; /* in layer jump recording, its last sector on layer 0 */
} cd_track_t;

#define CD_TRACK_DATA 4 /* control: a data track */

/* Write types of the write parameters mode page. */
#define CD_WRITE_PACKET 0
#define CD_WRITE_TAO 1 /* track at once */
#define CD_WRITE_SAO 2 /* session at once: what is in each sector comes in a cue sheet */
#define CD_WRITE_RAW 3 /* the whole session as it goes on the disc, sub-channels, lead-in and lead-out included */
#define CD_WRITE_JUMP 4 /* layer jump recording, of a DVD-R DL */

/* Data block types of the same page. */
#define CD_BLOCK_RAW 0       /* 2352 bytes */
#define CD_BLOCK_RAW_PQ 1    /* and 16 of P and Q sub-channels */
#define CD_BLOCK_RAW_PACK 2  /* and 96 of P-W sub-channels, in packs */
#define CD_BLOCK_RAW_PW 3    /* and 96 of P-W sub-channels, raw */
#define CD_BLOCK_MODE1 8     /* 2048 bytes */
#define CD_BLOCK_XA_FORM1 10 /* CD-ROM XA mode 2 form 1: 2048 bytes */
#define CD_BLOCK_XA_FORM1_SUB 11 /* the same with its 8-byte subheader first */

typedef struct cd_write_mode_t {
        int write_type;   /* CD_WRITE_* */
        int block_type;   /* CD_BLOCK_* */
        int control;      /* of the track, for a track at once */
        int next_session; /* for a session closed as soon as it is written (CD_WRITE_SAO, CD_WRITE_RAW): another may follow */
} cd_write_mode_t;

/* A disc that takes writes anywhere (formatted DVD+RW, restricted overwrite DVD-RW). */
#define CD_RECORDABLE_RANDOM(info) ((info)->formatted && ((info)->media == CD_MEDIA_DVDPRW || (info)->media == CD_MEDIA_DVDRW))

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
