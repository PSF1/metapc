/* Recordable CD images (see cdrom-recorder.h): the backend of a disc in a
   CD-R/RW recorder model. It reads what has been burnt, writes new sectors
   at the next writable address of the open track and keeps the state of the
   disc in the ".burn" file next to the image. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "ide.h"
#include "cdrom-recorder.h"

#define SENSE_ILLEGAL_REQUEST 5
#define ERR_INVALID_FIELD CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x24, 0x00)
#define ERR_SEQUENCE CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x2c, 0x00)     /* COMMAND SEQUENCE ERROR */
#define ERR_ADDRESS CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x21, 0x02)      /* INVALID ADDRESS FOR WRITE */
#define ERR_END_OF_DISC CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x21, 0x00)  /* LOGICAL BLOCK ADDRESS OUT OF RANGE */
#define ERR_CANNOT_WRITE CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x30, 0x05) /* CANNOT WRITE MEDIUM - INCOMPATIBLE FORMAT */
#define ERR_WRITE_FAULT CD_WRITE_ERROR(3, 0x0c, 0x00)                    /* MEDIUM ERROR, WRITE ERROR */

static struct {
        int loaded;
        int changed;
        FILE *f;
        char path[1024];
        cd_recordable_t st;
} rec;

uint32_t recorder_capacity_for_minutes(int minutes) {
        if (minutes < RECORDER_MIN_MINUTES)
                minutes = RECORDER_MIN_MINUTES;
        if (minutes > RECORDER_MAX_MINUTES)
                minutes = RECORDER_MAX_MINUTES;
        /* The lead-out may start at minutes:00:00 at the latest; LBA 0 is at 00:02:00. */
        return (uint32_t)minutes * 60 * 75 - 150;
}

static void state_path(char *out, size_t size, const char *path) { snprintf(out, size, "%s%s", path, RECORDER_STATE_SUFFIX); }

static const char *disc_names[] = {"blank", "appendable", "complete"};
static const char *track_names[] = {"none", "open", "closed"};

static int save_state(const char *path, const cd_recordable_t *st) {
        char sp[1100];
        FILE *f;

        state_path(sp, sizeof(sp), path);
        f = fopen(sp, "w");
        if (!f)
                return -1;
        fprintf(f, "metapc-recordable-disc 1\n");
        fprintf(f, "media %s\n", st->media == CD_MEDIA_CDRW ? "cd-rw" : "cd-r");
        fprintf(f, "capacity %u\n", st->capacity);
        fprintf(f, "disc %s\n", disc_names[st->disc]);
        fprintf(f, "track %s\n", track_names[st->track]);
        fprintf(f, "written %u\n", st->written);
        fprintf(f, "reserved %u\n", st->reserved);
        fclose(f);
        return 0;
}

static int name_index(const char *v, const char **names, int n) {
        int i;
        for (i = 0; i < n; i++)
                if (!strcmp(v, names[i]))
                        return i;
        return -1;
}

static int load_state(const char *path, cd_recordable_t *st) {
        char sp[1100], line[256], key[64], val[64];
        FILE *f;
        int magic = 0;

        state_path(sp, sizeof(sp), path);
        f = fopen(sp, "r");
        if (!f)
                return -1;
        memset(st, 0, sizeof(*st));
        st->media = CD_MEDIA_CDR;
        st->capacity = recorder_capacity_for_minutes(80);
        while (fgets(line, sizeof(line), f)) {
                if (sscanf(line, "%63s %63s", key, val) != 2)
                        continue;
                if (!strcmp(key, "metapc-recordable-disc"))
                        magic = 1;
                else if (!strcmp(key, "media"))
                        st->media = !strcmp(val, "cd-rw") ? CD_MEDIA_CDRW : CD_MEDIA_CDR;
                else if (!strcmp(key, "capacity"))
                        st->capacity = strtoul(val, NULL, 10);
                else if (!strcmp(key, "disc")) {
                        int i = name_index(val, disc_names, 3);
                        st->disc = i < 0 ? CD_WDISC_BLANK : i;
                } else if (!strcmp(key, "track")) {
                        int i = name_index(val, track_names, 3);
                        st->track = i < 0 ? CD_WTRACK_NONE : i;
                } else if (!strcmp(key, "written"))
                        st->written = strtoul(val, NULL, 10);
                else if (!strcmp(key, "reserved"))
                        st->reserved = strtoul(val, NULL, 10);
        }
        fclose(f);
        if (!magic || !st->capacity)
                return -1;
        return 0;
}

static long file_sectors(FILE *f) {
        long size;
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        return size < 0 ? 0 : size / 2048;
}

int recorder_create_blank(const char *path, int media, int minutes) {
        cd_recordable_t st;
        FILE *f = fopen(path, "wb");

        if (!f)
                return -1;
        fclose(f);
        memset(&st, 0, sizeof(st));
        st.media = (media == CD_MEDIA_CDRW) ? CD_MEDIA_CDRW : CD_MEDIA_CDR;
        st.capacity = recorder_capacity_for_minutes(minutes);
        st.disc = CD_WDISC_BLANK;
        st.track = CD_WTRACK_NONE;
        return save_state(path, &st);
}

int recorder_make_rewritable(const char *path) {
        cd_recordable_t st;
        FILE *f = fopen(path, "rb");
        long sectors;

        if (!f)
                return -1;
        sectors = file_sectors(f);
        fclose(f);
        memset(&st, 0, sizeof(st));
        st.media = CD_MEDIA_CDRW;
        st.capacity = recorder_capacity_for_minutes(80);
        if ((uint32_t)sectors > st.capacity)
                st.capacity = (uint32_t)sectors;
        if (sectors) {
                st.disc = CD_WDISC_COMPLETE;
                st.track = CD_WTRACK_CLOSED;
                st.written = (uint32_t)sectors;
        }
        return save_state(path, &st);
}

int recorder_is_image(const char *path) {
        char sp[1100];
        FILE *f;

        if (!path || !path[0])
                return 0;
        state_path(sp, sizeof(sp), path);
        f = fopen(sp, "r");
        if (!f)
                return 0;
        fclose(f);
        return 1;
}

void recorder_close(void) {
        if (!rec.loaded)
                return;
        save_state(rec.path, &rec.st);
        if (rec.f)
                fclose(rec.f);
        rec.f = NULL;
        rec.loaded = 0;
}

int recorder_open(const char *path) {
        cd_recordable_t st;
        FILE *f;

        recorder_close();
        if (load_state(path, &st))
                return -1;
        f = fopen(path, "r+b");
        if (!f)
                return -1;
        /* A track left open holds what reached the image, whatever the state file says. */
        if (st.track == CD_WTRACK_OPEN)
                st.written = (uint32_t)file_sectors(f);
        if (st.track == CD_WTRACK_NONE && st.disc != CD_WDISC_BLANK)
                st.disc = CD_WDISC_BLANK;
        rec.f = f;
        rec.st = st;
        strncpy(rec.path, path, sizeof(rec.path) - 1);
        rec.path[sizeof(rec.path) - 1] = 0;
        rec.loaded = 1;
        rec.changed = 1;
        atapi = &recorder_atapi;
        return 0;
}

/* ---- Reading ---- */

static int rec_ready(void) { return rec.loaded; }

static int rec_medium_changed(void) {
        if (!rec.loaded)
                return 0;
        if (old_cdrom_drive != cdrom_drive) {
                old_cdrom_drive = cdrom_drive;
                return 1;
        }
        if (rec.changed) {
                rec.changed = 0;
                return 1;
        }
        return 0;
}

/* Sectors that can be read back: what track 1 holds. */
static uint32_t rec_size(void) { return rec.loaded ? rec.st.written : 0; }

static int track_in_toc(void) { return rec.loaded && rec.st.track == CD_WTRACK_CLOSED; }

static void put_addr(uint8_t *b, uint32_t lba, int msf) {
        if (msf) {
                uint32_t f = lba + 150;
                b[0] = 0;
                b[1] = f / (60 * 75);
                b[2] = (f / 75) % 60;
                b[3] = f % 75;
        } else {
                b[0] = lba >> 24;
                b[1] = lba >> 16;
                b[2] = lba >> 8;
                b[3] = lba;
        }
}

static int rec_readtoc(uint8_t *b, uint8_t starttrack, int msf, int maxlen, int single) {
        int len = 4;

        if (!track_in_toc())
                return 0;
        b[2] = 1;
        b[3] = 1;
        if (starttrack <= 1) {
                b[len++] = 0;
                b[len++] = 0x14; /* ADR 1, data track recorded uninterrupted */
                b[len++] = 1;
                b[len++] = 0;
                put_addr(&b[len], 0, msf);
                len += 4;
        }
        if (!single || starttrack == 0xaa) {
                b[len++] = 0;
                b[len++] = 0x14;
                b[len++] = 0xaa; /* lead-out */
                b[len++] = 0;
                put_addr(&b[len], rec.st.written, msf);
                len += 4;
        }
        b[0] = (len - 2) >> 8;
        b[1] = (len - 2) & 0xff;
        return len;
}

static int rec_readtoc_session(uint8_t *b, int msf, int maxlen) {
        int len = 4;

        if (!track_in_toc())
                return 0;
        b[2] = 1;
        b[3] = 1;
        b[len++] = 0;
        b[len++] = 0x14;
        b[len++] = 1;
        b[len++] = 0;
        put_addr(&b[len], 0, msf);
        len += 4;
        return len;
}

static uint8_t bcd(int v) { return ((v / 10) << 4) | (v % 10); }

static int raw_entry(uint8_t *b, int point, int pm, int ps, int pf) {
        b[0] = 1;    /* session */
        b[1] = 0x14; /* ADR 1, data */
        b[2] = 0;    /* TNO */
        b[3] = point;
        b[4] = b[5] = b[6] = b[7] = 0;
        b[8] = pm;
        b[9] = ps;
        b[10] = pf;
        return 11;
}

static int rec_readtoc_raw(uint8_t *b, int maxlen) {
        uint32_t f;
        int len = 4;

        if (!track_in_toc())
                return 0;
        b[2] = 1;
        b[3] = 1;
        f = rec.st.written + 150;
        len += raw_entry(&b[len], 0xa0, 1, 0, 0); /* first track 1, CD-ROM disc */
        len += raw_entry(&b[len], 0xa1, 1, 0, 0); /* last track 1 */
        len += raw_entry(&b[len], 0xa2, f / 4500, (f / 75) % 60, f % 75);
        len += raw_entry(&b[len], 1, 0, 2, 0);
        b[0] = (len - 2) >> 8;
        b[1] = (len - 2) & 0xff;
        return len;
}

static uint8_t rec_getcurrentsubchannel(uint8_t *b, int msf) {
        memset(b, 0, 11);
        return 0x15; /* no audio status */
}

static int rec_readsector(uint8_t *b, int sector, int count) {
        if (!rec.loaded || sector < 0 || count < 0 || (uint32_t)sector + (uint32_t)count > rec.st.written)
                return -1;
        if (fseek(rec.f, (long)sector * 2048, SEEK_SET))
                return -1;
        if (fread(b, 2048, count, rec.f) != (size_t)count)
                return -1;
        return 0;
}

/* A raw mode 1 sector: sync, header, data; EDC/ECC left as zeroes. */
static void rec_readsector_raw(uint8_t *b, int sector) {
        uint32_t f = (uint32_t)sector + 150;

        memset(b, 0, 2352);
        memset(&b[1], 0xff, 10);
        b[12] = bcd(f / 4500);
        b[13] = bcd((f / 75) % 60);
        b[14] = bcd(f % 75);
        b[15] = 1;
        rec_readsector(&b[16], sector, 1);
}

static void rec_playaudio(uint32_t pos, uint32_t len, int ismsf) {}
static void rec_seek(uint32_t pos) {}
static void rec_load(void) {}
static void rec_eject(void) {}
static void rec_pause(void) {}
static void rec_resume(void) {}
static void rec_stop(void) {}
static int rec_status(void) { return rec.loaded ? CD_STATUS_DATA_ONLY : CD_STATUS_EMPTY; }
static int rec_is_track_audio(uint32_t pos, int ismsf) { return 0; }
static void rec_exit(void) {}
static int rec_disc_type(void) { return rec.loaded ? CD_DISC_CD : CD_DISC_NONE; }

/* ---- Writing ---- */

static int rec_recordable(cd_recordable_t *info) {
        if (!rec.loaded)
                return 0;
        *info = rec.st;
        return 1;
}

/* The end of the area track 1 may be written to. */
static uint32_t track_limit(void) { return rec.st.reserved ? rec.st.reserved : rec.st.capacity; }

static int rec_writesectors(const uint8_t *b, uint32_t lba, int count) {
        if (!rec.loaded)
                return ERR_CANNOT_WRITE;
        if (rec.st.disc == CD_WDISC_COMPLETE || rec.st.track == CD_WTRACK_CLOSED)
                return ERR_ADDRESS;
        if (lba != rec.st.written)
                return ERR_ADDRESS;
        if (count < 0 || lba + (uint32_t)count > track_limit())
                return ERR_END_OF_DISC;
        if (!b || !count)
                return 0;
        if (fseek(rec.f, (long)lba * 2048, SEEK_SET) || fwrite(b, 2048, count, rec.f) != (size_t)count)
                return ERR_WRITE_FAULT;
        fflush(rec.f);
        rec.st.written += count;
        if (rec.st.track == CD_WTRACK_NONE) {
                rec.st.track = CD_WTRACK_OPEN;
                rec.st.disc = CD_WDISC_APPENDABLE;
                save_state(rec.path, &rec.st);
        }
        return 0;
}

static int rec_reserve_track(uint32_t size) {
        if (!rec.loaded)
                return ERR_CANNOT_WRITE;
        if (rec.st.track != CD_WTRACK_NONE)
                return ERR_SEQUENCE;
        if (!size || size > rec.st.capacity)
                return ERR_INVALID_FIELD;
        rec.st.reserved = size;
        rec.st.track = CD_WTRACK_OPEN;
        rec.st.disc = CD_WDISC_APPENDABLE;
        save_state(rec.path, &rec.st);
        return 0;
}

static int rec_close_track(void) {
        if (!rec.loaded)
                return ERR_CANNOT_WRITE;
        if (rec.st.track != CD_WTRACK_OPEN)
                return 0; /* nothing open: nothing to do */
        if (rec.st.written < rec.st.reserved) {
                /* A reserved track is padded to its size. */
                static const uint8_t zero[2048];
                fseek(rec.f, (long)rec.st.written * 2048, SEEK_SET);
                while (rec.st.written < rec.st.reserved) {
                        fwrite(zero, 2048, 1, rec.f);
                        rec.st.written++;
                }
        }
        if (!rec.st.written)
                return ERR_SEQUENCE;
        fflush(rec.f);
        rec.st.track = CD_WTRACK_CLOSED;
        save_state(rec.path, &rec.st);
        return 0;
}

static int rec_close_session(void) {
        int err;

        if (!rec.loaded)
                return ERR_CANNOT_WRITE;
        if (rec.st.disc == CD_WDISC_COMPLETE)
                return 0;
        if (rec.st.track == CD_WTRACK_OPEN && (err = rec_close_track()))
                return err;
        if (rec.st.track != CD_WTRACK_CLOSED)
                return ERR_SEQUENCE; /* a blank disc has no session to close */
        rec.st.disc = CD_WDISC_COMPLETE;
        save_state(rec.path, &rec.st);
        return 0;
}

static int rec_blank(int type) {
        FILE *f;

        if (!rec.loaded)
                return ERR_CANNOT_WRITE;
        if (rec.st.media != CD_MEDIA_CDRW)
                return CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x30, 0x00); /* INCOMPATIBLE MEDIUM INSTALLED */
        switch (type) {
        case 0: /* the whole disc */
        case 1: /* minimal: PMA, TOC and the first pregap */
        case 6: /* the last session: the only one */
                break;
        case 5: /* unclose the last session */
                if (rec.st.disc == CD_WDISC_COMPLETE) {
                        rec.st.disc = CD_WDISC_APPENDABLE;
                        save_state(rec.path, &rec.st);
                }
                return 0;
        default:
                return ERR_INVALID_FIELD;
        }
        f = freopen(rec.path, "w+b", rec.f);
        if (!f) {
                rec.f = fopen(rec.path, "r+b");
                if (!rec.f)
                        rec.loaded = 0;
                return ERR_WRITE_FAULT;
        }
        rec.f = f;
        rec.st.disc = CD_WDISC_BLANK;
        rec.st.track = CD_WTRACK_NONE;
        rec.st.written = 0;
        rec.st.reserved = 0;
        save_state(rec.path, &rec.st);
        return 0;
}

ATAPI recorder_atapi = {rec_ready,
                        rec_medium_changed,
                        rec_readtoc,
                        rec_readtoc_session,
                        rec_readtoc_raw,
                        rec_getcurrentsubchannel,
                        rec_readsector,
                        rec_readsector_raw,
                        rec_playaudio,
                        rec_seek,
                        rec_load,
                        rec_eject,
                        rec_pause,
                        rec_resume,
                        rec_size,
                        rec_status,
                        rec_is_track_audio,
                        rec_stop,
                        rec_exit,
                        rec_disc_type,
                        NULL,
                        rec_recordable,
                        rec_writesectors,
                        rec_reserve_track,
                        rec_close_track,
                        rec_close_session,
                        rec_blank};
