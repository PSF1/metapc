/* Recordable CD and DVD images (see cdrom-recorder.h): the backend of a disc in
   a recorder model. It reads what has been burnt, writes new sectors at the
   next writable address of the open track, or a session at once from a cue
   sheet or raw (or anywhere, on a formatted DVD+RW or a DVD-RW in restricted
   overwrite), and keeps the state of the disc in the ".burn" file next to the
   image. What an ISO cannot hold goes to a BIN file with a CUE sheet, which the
   CD image reader reads back. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#endif

#include "ibm.h"
#include "ide.h"
#include "cdrom-image.h"
#include "cdrom-recorder.h"
#include "cdrom-sector.h"

extern ATAPI image_atapi;

#define SENSE_ILLEGAL_REQUEST 5
#define ERR_INVALID_FIELD CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x24, 0x00)
#define ERR_INVALID_PARAMETER CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x26, 0x00)
#define ERR_SEQUENCE CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x2c, 0x00)     /* COMMAND SEQUENCE ERROR */
#define ERR_ADDRESS CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x21, 0x02)      /* INVALID ADDRESS FOR WRITE */
#define ERR_LAYER_JUMP CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x21, 0x03)   /* INVALID WRITE CROSSING LAYER JUMP */
#define ERR_END_OF_DISC CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x21, 0x00)  /* LOGICAL BLOCK ADDRESS OUT OF RANGE */
#define ERR_INCOMPATIBLE CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x30, 0x00) /* INCOMPATIBLE MEDIUM INSTALLED */
#define ERR_CANNOT_WRITE CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x30, 0x05) /* CANNOT WRITE MEDIUM - INCOMPATIBLE FORMAT */
#define ERR_NOT_FORMATTED CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x30, 0x10) /* MEDIUM NOT FORMATTED */
#define ERR_TRACK_MODE CD_WRITE_ERROR(SENSE_ILLEGAL_REQUEST, 0x64, 0x00) /* ILLEGAL MODE FOR THIS TRACK */
#define ERR_WRITE_FAULT CD_WRITE_ERROR(3, 0x0c, 0x00)                    /* MEDIUM ERROR, WRITE ERROR */

#define MAX_TRACKS 99
#define MAX_OTHER 256
#define MAX_INDEXES 97 /* 02 to 99 (01 is the start of the track), less one: 00 is the pregap */

/* Every session of a CD starts with a pregap of 150 sectors, which no image holds. Between two sessions go also the
   lead-out of the first (longer for the first session of the disc) and the lead-in of the second. */
#define PREGAP 150
#define FIRST_LEADOUT 6750
#define NEXT_LEADOUT 2250
#define LEADIN 4500

/* Sectors between the end of a track written at once and the start of the next one: two run-out blocks, a
   link block, four run-in blocks and the pregap. */
#define TAO_TRACK_GAP (2 + 1 + 4 + PREGAP)

/* DVDs are written in ECC blocks of 16 sectors. Sector 0 of the user's is physical sector 30000h. */
#define DVD_ECC 16
#define DVD_FIRST_PSN 0x30000

/* What a DVD+R has between two sessions (ECMA-349, MMC-5 4.3.6.2): the closure of the first, 768 sectors of buffer zone
   and 256 of session identification, and the intro of the second, 64 + 256 + 640 + 64. */
#define DVD_PLUS_SESSION_GAP (768 + 256 + 64 + 256 + 640 + 64)
/* A DVD+R session needs room for 65 ECC blocks, its intro included, or the disc is finalized. */
#define DVD_PLUS_MIN_SESSION (65 * DVD_ECC)

/* The border-out of a DVD-R starts here at the earliest (ECMA-359, annex M). */
#define DVD_MINUS_BORDER_PSN 0x3ff00

/* A DVD+R DL whose layer break is before this sector (a radius of 30 mm) is finalized with its first session (MMC-5). */
#define DVD_PLUS_DL_MIN_BREAK 0x40000

#define TRACK_FULL 0xffffffffu

typedef struct {
        int session;
        int kind;       /* CD_TRACK_* */
        int control;
        uint32_t first; /* its first sector in the file: before start when the file holds a pregap */
        uint32_t start; /* INDEX 01 */
        uint32_t end;
        int in_image;    /* in the image file, 2048 bytes a sector, at its LBA; else in the BIN file, 2352 */
        uint32_t offset; /* sector of the BIN file first is at */
        int indexes;     /* INDEX 02 on */
        uint32_t index[MAX_INDEXES];
        char isrc[13];
} track_t;

/* What the state file keeps. */
typedef struct {
        int media;
        uint32_t capacity;
        int disc;        /* CD_WDISC_* */
        int sessions;    /* closed */
        int open;        /* the last track is open */
        uint32_t reserved;
        int formatted;
        uint32_t written; /* of a disc written anywhere, which has no tracks here */
        int tracks;
        track_t track[MAX_TRACKS];
        char catalog[14];
        char other[MAX_OTHER]; /* the image of the other side of the disc, in the same folder; "" if it has none */

        /* A dual layer disc */
        uint32_t layer_break; /* sectors of layer 0 */
        int break_set;

        /* Layer jump recording. The sectors of layer 1 count from the outside in: over sector n of layer 0 is sector
           2 * layer_break - 1 - n. A track is written in blocks: some sectors of layer 0 and those over them. The end of a
           track_t is here its end on layer 0. */
        int layer_jump;         /* CD_JUMP_* */
        uint32_t jump_interval; /* what the host asked for, 0 if it did not */
        uint32_t jump_address;
        uint32_t jump_start; /* the block being written in the open track: its first and last sector on layer 0 */
        uint32_t jump_end;
        uint32_t jump_nwa; /* TRACK_FULL: the track is full */
        uint32_t remap[4]; /* where the anchor points are read from, 0: where they are */
} disc_t;

/* A session at once: what the cue sheet says of the sectors from lba to the next entry's. */
#define MAX_CUE_ENTRIES 1024
typedef struct {
        int32_t lba;
        int number;
        int index;
        int control;
        int form;
        char isrc[13];
} cue_entry_t;

static struct {
        int loaded;
        int changed;
        FILE *f; /* the image */
        FILE *b; /* the BIN file, once something is written to it */
        char path[1024];
        disc_t d;
        int has_sheet; /* the CUE sheet is there, written by us */
        int reader; /* the CD image reader has the closed sessions of the disc (they are not a plain ISO) */

        /* Writing a session at once: from a cue sheet, or raw */
        int cue_entries; /* 0: no cue sheet; the last one is the lead-out */
        cue_entry_t cue[MAX_CUE_ENTRIES];
        int cue_iso;     /* the session is a data track an ISO holds */
        int raw;         /* a raw session has begun */
        int raw_leadout; /* and reached its lead-out */
        int raw_next_session;
        int raw_number, raw_index;
        int32_t nwa;
        int index; /* of the last sector written, 0: in the pregap */
} rec;

uint32_t recorder_capacity_for_minutes(int minutes) {
        if (minutes < RECORDER_MIN_MINUTES)
                minutes = RECORDER_MIN_MINUTES;
        if (minutes > RECORDER_MAX_MINUTES)
                minutes = RECORDER_MAX_MINUTES;
        /* The lead-out may start at minutes:00:00 at the latest; LBA 0 is at 00:02:00. */
        return (uint32_t)minutes * 60 * 75 - 150;
}

uint32_t recorder_capacity(int media, int minutes) {
        switch (media) {
        case CD_MEDIA_DVDR:
        case CD_MEDIA_DVDRW:
                return RECORDER_DVD_MINUS_SECTORS;
        case CD_MEDIA_DVDPR:
        case CD_MEDIA_DVDPRW:
                return RECORDER_DVD_PLUS_SECTORS;
        case CD_MEDIA_DVDPR_DL:
                return RECORDER_DVD_PLUS_DL_SECTORS;
        case CD_MEDIA_DVDR_DL:
                return RECORDER_DVD_MINUS_DL_SECTORS;
        }
        return recorder_capacity_for_minutes(minutes);
}

/* ---- Files ---- */

#define PATH_SIZE 1100

static void state_path(char *out, size_t size, const char *path) { snprintf(out, size, "%s%s", path, RECORDER_STATE_SUFFIX); }

/* A disc whose image is a CUE sheet: everything goes to its BIN file. */
static int is_sheet(const char *path) {
        size_t len = strlen(path);
        const char *e = path + len - 4;

        return len > 4 && e[0] == '.' && (e[1] | 0x20) == 'c' && (e[2] | 0x20) == 'u' && (e[3] | 0x20) == 'e';
}

static void sheet_path(char *out, size_t size, const char *path) {
        snprintf(out, size, "%s%s", path, is_sheet(path) ? "" : RECORDER_SHEET_SUFFIX);
}

static void data_path(char *out, size_t size, const char *path) {
        if (is_sheet(path))
                snprintf(out, size, "%.*s%s", (int)strlen(path) - 4, path, RECORDER_DATA_SUFFIX);
        else
                snprintf(out, size, "%s%s", path, RECORDER_DATA_SUFFIX);
}

static int file_exists(const char *path) {
        FILE *f = fopen(path, "rb");

        if (f)
                fclose(f);
        return f != NULL;
}

static const char *base_name(const char *path) {
        const char *p, *base = path;

        for (p = path; *p; p++)
                if (*p == '/' || *p == '\\')
                        base = p + 1;
        return base;
}

/* A DVD is more than the 2 GB a long reaches on Windows. */
static int file_seek(FILE *f, int64_t pos, int from) {
#ifdef _WIN32
        return _fseeki64(f, pos, from);
#else
        return fseeko(f, (off_t)pos, from);
#endif
}

static int64_t file_tell(FILE *f) {
#ifdef _WIN32
        return _ftelli64(f);
#else
        return ftello(f);
#endif
}

static int file_truncate(FILE *f, int64_t size) {
#ifdef _WIN32
        return ftruncate64(fileno(f), size);
#else
        return ftruncate(fileno(f), (off_t)size);
#endif
}

/* An image of which only what is written takes room on the host's disk: a DVD may be written far from its start. */
static void make_sparse(const char *path) {
#ifdef _WIN32
        HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        DWORD got;

        if (h == INVALID_HANDLE_VALUE)
                return;
        DeviceIoControl(h, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &got, NULL); /* not every file system has them */
        CloseHandle(h);
#endif
}

static uint32_t file_sectors(FILE *f, int sector_size) {
        int64_t size;

        file_seek(f, 0, SEEK_END);
        size = file_tell(f);
        return size < 0 ? 0 : (uint32_t)(size / sector_size);
}

/* ---- The state of the disc ---- */

/* By CD_MEDIA_* - 1. */
static const char *media_names[] = {"cd-r", "cd-rw", "dvd-r", "dvd-rw", "dvd+r", "dvd+rw", "dvd+r-dl", "dvd-r-dl"};
static const char *disc_names[] = {"blank", "appendable", "complete"};
static const char *track_names[] = {"none", "open", "closed"};
/* By CD_TRACK_*. */
static const char *kind_names[] = {"audio", "mode1", "mode2"};

static int name_index(const char *v, const char **names, int n) {
        int i;
        for (i = 0; i < n; i++)
                if (!strcmp(v, names[i]))
                        return i;
        return -1;
}

int recorder_media_from_name(const char *name) {
        int i = name ? name_index(name, media_names, CD_MEDIA_LAST) : -1;
        return i < 0 ? 0 : i + 1;
}

const char *recorder_media_name(int media) { return (media >= CD_MEDIA_CDR && media <= CD_MEDIA_LAST) ? media_names[media - 1] : "?"; }

const char *recorder_media_title(int media) {
        static const char *titles[] = {"CD-R",           "CD-RW",           "DVD-R (4.7 GB)",    "DVD-RW (4.7 GB)",
                                       "DVD+R (4.7 GB)", "DVD+RW (4.7 GB)", "DVD+R DL (8.5 GB)", "DVD-R DL (8.5 GB)"};

        return (media >= CD_MEDIA_CDR && media <= CD_MEDIA_LAST) ? titles[media - 1] : "?";
}

static int disc_is_random(const disc_t *d) { return CD_RECORDABLE_RANDOM(d); }

static track_t *last_track(disc_t *d) { return d->tracks ? &d->track[d->tracks - 1] : NULL; }

/* Does the session after the closed ones have any track? */
static int session_begun(disc_t *d) { return d->tracks && last_track(d)->session > d->sessions; }

static int track_state(disc_t *d) {
        if (disc_is_random(d))
                return CD_WTRACK_CLOSED;
        return !d->tracks ? CD_WTRACK_NONE : (d->open ? CD_WTRACK_OPEN : CD_WTRACK_CLOSED);
}

/* A disc the first phases of the recorder knew: at most a data track in the image, in the only session. Its state
   file has nothing else. */
static int is_plain(disc_t *d) {
        if (d->layer_jump && d->tracks)
                return 0;
        return disc_is_random(d) || (d->tracks <= 1 && (!d->tracks || d->track[0].in_image) &&
                                     d->sessions == (d->disc == CD_WDISC_COMPLETE) && !d->catalog[0]);
}

static int save_state(const char *path, disc_t *d) {
        char sp[PATH_SIZE];
        FILE *f;
        int i, n;

        state_path(sp, sizeof(sp), path);
        f = fopen(sp, "w");
        if (!f)
                return -1;
        fprintf(f, "metapc-recordable-disc 1\n");
        fprintf(f, "media %s\n", recorder_media_name(d->media));
        fprintf(f, "capacity %u\n", d->capacity);
        fprintf(f, "disc %s\n", disc_names[d->disc]);
        fprintf(f, "track %s\n", track_names[track_state(d)]);
        fprintf(f, "written %u\n", disc_is_random(d) ? d->written : (d->tracks ? last_track(d)->end : 0));
        fprintf(f, "reserved %u\n", d->reserved);
        if (d->media == CD_MEDIA_DVDPRW || d->media == CD_MEDIA_DVDRW)
                fprintf(f, "formatted %d\n", d->formatted);
        if (d->other[0])
                fprintf(f, "other-side %s\n", d->other);
        if (CD_MEDIA_IS_DL(d->media))
                fprintf(f, "layer-break %u %d\n", d->layer_break, d->break_set);
        if (d->layer_jump) {
                /* layer-jump <CD_JUMP_*> <interval> <address asked for> <block being written: first> <last> <next address> */
                fprintf(f, "layer-jump %d %u %u %u %u %u\n", d->layer_jump, d->jump_interval, d->jump_address, d->jump_start,
                        d->jump_end, d->jump_nwa);
                fprintf(f, "remap %u %u %u %u\n", d->remap[0], d->remap[1], d->remap[2], d->remap[3]);
        }
        if (!is_plain(d)) {
                fprintf(f, "sessions %d\n", d->sessions);
                if (d->catalog[0])
                        fprintf(f, "catalog %s\n", d->catalog);
                /* entry <number> <session> <kind> <control> <first sector> <start> <end> <file> <sector in the BIN file> */
                for (n = 0; n < d->tracks; n++) {
                        track_t *t = &d->track[n];

                        fprintf(f, "entry %d %d %s %d %u %u %u %s %u\n", n + 1, t->session, kind_names[t->kind], t->control,
                                t->first, t->start, t->end, t->in_image ? "image" : "bin", t->offset);
                        if (t->isrc[0])
                                fprintf(f, "isrc %d %s\n", n + 1, t->isrc);
                        for (i = 0; i < t->indexes; i++)
                                fprintf(f, "index %d %u\n", n + 1, t->index[i]);
                }
        }
        fclose(f);
        return 0;
}

/* A line of save_state about a track. */
static void load_track_line(disc_t *d, const char *line) {
        char kind[16], file[16], isrc[13];
        track_t t;
        int n, k;
        uint32_t lba;

        memset(&t, 0, sizeof(t));
        if (sscanf(line, "entry %d %d %15s %d %u %u %u %15s %u", &n, &t.session, kind, &t.control, &t.first, &t.start, &t.end,
                   file, &t.offset) == 9) {
                k = name_index(kind, kind_names, 3);
                if (n == d->tracks + 1 && n <= MAX_TRACKS && k >= 0 && t.first <= t.start && t.first <= t.end) {
                        t.kind = k;
                        t.in_image = !strcmp(file, "image");
                        d->track[d->tracks++] = t;
                }
        } else if (sscanf(line, "isrc %d %12s", &n, isrc) == 2) {
                if (n >= 1 && n <= d->tracks)
                        strcpy(d->track[n - 1].isrc, isrc);
        } else if (sscanf(line, "index %d %u", &n, &lba) == 2) {
                if (n >= 1 && n <= d->tracks && d->track[n - 1].indexes < MAX_INDEXES)
                        d->track[n - 1].index[d->track[n - 1].indexes++] = lba;
        }
}

/* A line of save_state about a dual layer disc. */
static void load_layer_line(disc_t *d, const char *line) {
        if (sscanf(line, "layer-break %u %d", &d->layer_break, &d->break_set) == 2)
                return;
        if (sscanf(line, "layer-jump %d %u %u %u %u %u", &d->layer_jump, &d->jump_interval, &d->jump_address, &d->jump_start,
                   &d->jump_end, &d->jump_nwa) == 6)
                return;
        sscanf(line, "remap %u %u %u %u", &d->remap[0], &d->remap[1], &d->remap[2], &d->remap[3]);
}

/* The only track of a plain disc: data, in the image, from LBA 0. */
static void set_image_track(disc_t *d, uint32_t end) {
        d->tracks = 1;
        memset(&d->track[0], 0, sizeof(d->track[0]));
        d->track[0].session = 1;
        d->track[0].kind = CD_TRACK_MODE1;
        d->track[0].control = CD_TRACK_DATA;
        d->track[0].end = end;
        d->track[0].in_image = 1;
}

static int load_state(const char *path, disc_t *d) {
        char sp[PATH_SIZE], line[MAX_OTHER + 64], key[64], val[64];
        FILE *f;
        int magic = 0, track = CD_WTRACK_NONE;

        state_path(sp, sizeof(sp), path);
        f = fopen(sp, "r");
        if (!f)
                return -1;
        memset(d, 0, sizeof(*d));
        d->media = CD_MEDIA_CDR;
        d->capacity = recorder_capacity_for_minutes(80);
        d->sessions = -1;
        while (fgets(line, sizeof(line), f)) {
                if (sscanf(line, "%63s %63s", key, val) != 2)
                        continue;
                if (!strcmp(key, "metapc-recordable-disc"))
                        magic = 1;
                else if (!strcmp(key, "media")) {
                        int m = recorder_media_from_name(val);
                        d->media = m ? m : CD_MEDIA_CDR;
                } else if (!strcmp(key, "capacity"))
                        d->capacity = strtoul(val, NULL, 10);
                else if (!strcmp(key, "disc")) {
                        int i = name_index(val, disc_names, 3);
                        d->disc = i < 0 ? CD_WDISC_BLANK : i;
                } else if (!strcmp(key, "track")) {
                        int i = name_index(val, track_names, 3);
                        track = i < 0 ? CD_WTRACK_NONE : i;
                } else if (!strcmp(key, "written"))
                        d->written = strtoul(val, NULL, 10);
                else if (!strcmp(key, "reserved"))
                        d->reserved = strtoul(val, NULL, 10);
                else if (!strcmp(key, "formatted"))
                        d->formatted = atoi(val) != 0;
                else if (!strcmp(key, "sessions"))
                        d->sessions = atoi(val);
                else if (!strcmp(key, "catalog"))
                        snprintf(d->catalog, sizeof(d->catalog), "%.13s", val);
                else if (!strcmp(key, "other-side")) {
                        char *name = line + strlen(key) + 1;

                        name[strcspn(name, "\r\n")] = 0;
                        if (base_name(name) == name) /* never outside of the folder */
                                snprintf(d->other, sizeof(d->other), "%s", name);
                } else {
                        load_track_line(d, line);
                        load_layer_line(d, line);
                }
        }
        fclose(f);
        if (!magic || !d->capacity)
                return -1;
        if (d->media != CD_MEDIA_DVDPRW && d->media != CD_MEDIA_DVDRW)
                d->formatted = 0;
        if (!CD_MEDIA_IS_DL(d->media))
                d->layer_break = d->break_set = 0;
        else if (!d->layer_break || d->layer_break > d->capacity)
                d->layer_break = d->capacity / 2;
        if (d->media != CD_MEDIA_DVDR_DL)
                d->layer_jump = CD_JUMP_NONE;
        if (d->sessions < 0) /* a plain disc */
                d->sessions = d->disc == CD_WDISC_COMPLETE;
        if (disc_is_random(d))
                d->tracks = 0;
        else {
                if (!d->tracks && track != CD_WTRACK_NONE)
                        set_image_track(d, d->written);
                if (!d->tracks) {
                        d->disc = CD_WDISC_BLANK;
                        d->sessions = 0;
                }
                d->open = d->tracks && track == CD_WTRACK_OPEN;
        }
        return 0;
}

/* A formatted disc: one closed track the size of the disc, in a complete session. */
static void set_formatted(disc_t *d) {
        d->formatted = 1;
        d->disc = CD_WDISC_COMPLETE;
        d->sessions = 1;
        d->tracks = 0;
        d->open = 0;
        d->reserved = 0;
}

static int create_disc(const char *path, int media, int minutes, const char *other) {
        static disc_t d;
        char sheet[PATH_SIZE], data[PATH_SIZE];
        FILE *f;

        if (media < CD_MEDIA_CDR || media > CD_MEDIA_LAST || (CD_MEDIA_IS_DVD(media) && is_sheet(path)))
                return -1;
        sheet_path(sheet, sizeof(sheet), path);
        data_path(data, sizeof(data), path);
        /* Files of these names that are not of a disc being replaced are somebody else's. */
        if (!recorder_is_image(path) && (file_exists(data) || (!is_sheet(path) && file_exists(sheet))))
                return -1;
        if (rec.loaded && !strcmp(rec.path, path))
                recorder_close(); /* or it would save the state of the old disc over the new one's when it is ejected */
        f = fopen(path, "wb");
        if (!f)
                return -1;
        fclose(f);
        remove(data);
        if (!is_sheet(path))
                remove(sheet);
        memset(&d, 0, sizeof(d));
        d.media = media;
        d.capacity = recorder_capacity(media, minutes);
        d.disc = CD_WDISC_BLANK;
        if (CD_MEDIA_IS_DL(media))
                d.layer_break = d.capacity / 2;
        if (CD_MEDIA_IS_DVD(media))
                make_sparse(path);
        snprintf(d.other, sizeof(d.other), "%s", other);
        return save_state(path, &d);
}

int recorder_create_blank(const char *path, int media, int minutes) { return create_disc(path, media, minutes, ""); }

/* A file called name in the folder path is in. */
static void path_beside(char *out, size_t size, const char *path, const char *name) {
        snprintf(out, size, "%.*s%s", (int)(base_name(path) - path), path, name);
}

int recorder_create_blank_sides(const char *path, int media, int minutes) {
        char side_b[PATH_SIZE], name[MAX_OTHER];
        const char *base = base_name(path), *dot = strrchr(base, '.');
        int stem = dot ? (int)(dot - base) : (int)strlen(base);

        if (!CD_MEDIA_IS_DVD(media))
                return -1;
        if (snprintf(name, sizeof(name), "%.*s%s%s", stem, base, RECORDER_SIDE_SUFFIX, dot ? dot : "") >= (int)sizeof(name) ||
            strlen(base) >= MAX_OTHER)
                return -1;
        path_beside(side_b, sizeof(side_b), path, name);
        if (!recorder_is_image(side_b) && file_exists(side_b))
                return -1; /* somebody else's file */
        return create_disc(side_b, media, minutes, base) || create_disc(path, media, minutes, name) ? -1 : 0;
}

int recorder_other_side(const char *path, char *other, size_t size) {
        static disc_t d;

        if (!path || !path[0] || load_state(path, &d) || !d.other[0])
                return 0;
        path_beside(other, size, path, d.other);
        return recorder_is_image(other) && file_exists(other);
}

int recorder_make_rewritable(const char *path) {
        static disc_t d;
        FILE *f = is_sheet(path) ? NULL : fopen(path, "rb"); /* the files of a CUE sheet may be anybody's */
        uint32_t sectors;

        if (!f)
                return -1;
        sectors = file_sectors(f, 2048);
        fclose(f);
        memset(&d, 0, sizeof(d));
        if (sectors > recorder_capacity_for_minutes(RECORDER_MAX_MINUTES)) {
                /* More than any CD holds: a formatted DVD+RW. */
                d.media = CD_MEDIA_DVDPRW;
                d.capacity = RECORDER_DVD_PLUS_SECTORS;
                if (sectors > d.capacity)
                        d.capacity = sectors;
                d.written = sectors;
                set_formatted(&d);
                return save_state(path, &d);
        }
        d.media = CD_MEDIA_CDRW;
        d.capacity = recorder_capacity_for_minutes(80);
        if (sectors > d.capacity)
                d.capacity = sectors;
        if (sectors) {
                d.disc = CD_WDISC_COMPLETE;
                d.sessions = 1;
                set_image_track(&d, sectors);
        }
        return save_state(path, &d);
}

int recorder_is_image(const char *path) {
        char sp[PATH_SIZE];

        if (!path || !path[0])
                return 0;
        state_path(sp, sizeof(sp), path);
        return file_exists(sp);
}

/* ---- The CUE sheet of the closed sessions ---- */

static void put_time(FILE *f, const char *what, uint32_t frames) {
        fprintf(f, "%s %02u:%02u:%02u\n", what, frames / 4500, (frames / 75) % 60, frames % 75);
}

static int write_sheet(const char *path, disc_t *d) {
        char name[PATH_SIZE], data[PATH_SIZE], what[32];
        const track_t *prev = NULL;
        FILE *f;
        int n, i;

        sheet_path(name, sizeof(name), path);
        data_path(data, sizeof(data), path);
        f = fopen(name, "w");
        if (!f)
                return -1;
        if (d->catalog[0])
                fprintf(f, "CATALOG %s\n", d->catalog);
        if (d->sessions > 1)
                fprintf(f, "REM SESSION 01\n");
        for (n = 0; n < d->tracks && d->track[n].session <= d->sessions; n++) {
                static const char *types[] = {"AUDIO", "MODE1/2352", "MODE2/2352"};
                const track_t *t = &d->track[n];
                uint32_t gap = prev ? t->first - prev->end : 0;
                uint32_t pos = t->in_image ? t->first : t->offset;

                if (CD_MEDIA_IS_DVD(d->media)) {
                        /* The image has the whole disc, what is between the sessions too: a session is a track, and the
                           remarks say where in the file the one before ended. */
                        if (prev && prev->session == t->session) {
                                prev = t;
                                continue;
                        }
                        if (prev) {
                                put_time(f, "REM LEAD-OUT", prev->end);
                                fprintf(f, "REM SESSION %02d\n", t->session);
                        } else
                                fprintf(f, "FILE \"%s\" BINARY\n", base_name(path));
                        fprintf(f, "  TRACK %02d MODE1/2048\n", t->session);
                        put_time(f, "    INDEX 01", t->start);
                        fprintf(f, "    REM LBA: %u\n", t->start);
                        prev = t;
                        continue;
                }
                if (prev && prev->session != t->session) {
                        int cd = gap > LEADIN + PREGAP;

                        put_time(f, "REM LEAD-OUT", cd ? gap - LEADIN - PREGAP : gap);
                        fprintf(f, "REM SESSION %02d\n", t->session);
                        put_time(f, "REM LEAD-IN", cd ? LEADIN : 0);
                        put_time(f, "REM PREGAP", cd ? PREGAP : 0);
                        gap = 0;
                }
                if (!prev || prev->in_image != t->in_image)
                        fprintf(f, "FILE \"%s\" BINARY\n", base_name(t->in_image ? path : data));
                fprintf(f, "  TRACK %02d %s\n", n + 1, t->in_image ? "MODE1/2048" : types[t->kind]);
                if (t->control & ~CD_TRACK_DATA & 0x0f)
                        fprintf(f, "    FLAGS%s%s%s\n", (t->control & 2) ? " DCP" : "", (t->control & 8) ? " 4CH" : "",
                                (t->control & 1) ? " PRE" : "");
                if (t->isrc[0])
                        fprintf(f, "    ISRC %s\n", t->isrc);
                if (gap)
                        put_time(f, "    PREGAP", gap);
                if (t->first != t->start)
                        put_time(f, "    INDEX 00", pos);
                put_time(f, "    INDEX 01", pos + t->start - t->first);
                for (i = 0; i < t->indexes; i++) {
                        snprintf(what, sizeof(what), "    INDEX %02d", i + 2);
                        put_time(f, what, pos + t->index[i] - t->first);
                }
                prev = t;
        }
        return fclose(f) ? -1 : 0;
}

/* The CUE sheet and the reader as the closed sessions are now. A disc that is a plain ISO has none. A DVD of several
   sessions has a sheet, for other drives and programs, but no reader: its image has every sector where the disc does. */
static int update_reader(int write) {
        disc_t *d = &rec.d;
        char name[PATH_SIZE];
        const track_t *last = NULL;
        int n, sheet = 0;

        image_reader_close();
        rec.reader = 0;
        for (n = 0; n < d->tracks && d->track[n].session <= d->sessions; n++) {
                last = &d->track[n];
                sheet |= !last->in_image || (CD_MEDIA_IS_DVD(d->media) && last->session > 1);
        }
        if (d->layer_jump) /* no sheet says that the sectors of a session are in two places */
                sheet = 0;
        sheet_path(name, sizeof(name), rec.path);
        if (!sheet) {
                if (write && is_sheet(rec.path)) {
                        FILE *f = fopen(name, "w"); /* empty: nothing to read yet */

                        if (f)
                                fclose(f);
                } else if (rec.has_sheet)
                        remove(name);
                rec.has_sheet = 0;
                return 0;
        }
        if (rec.b)
                fflush(rec.b);
        if (write || !file_exists(name))
                if (write_sheet(rec.path, d))
                        return -1;
        rec.has_sheet = 1;
        if (CD_MEDIA_IS_DVD(d->media))
                return 0;
        if (image_reader_open(name, last->end))
                return -1;
        rec.reader = 1;
        return 0;
}

static int rec_close_session(int next_session);

static void raw_session_done(void) {
        if (rec.raw && rec.raw_leadout)
                rec_close_session(rec.raw_next_session);
}

void recorder_close(void) {
        if (!rec.loaded)
                return;
        raw_session_done();
        save_state(rec.path, &rec.d);
        image_reader_close();
        rec.reader = 0;
        if (rec.b)
                fclose(rec.b);
        if (rec.f)
                fclose(rec.f);
        rec.f = rec.b = NULL;
        rec.loaded = 0;
}

/* Opens the BIN file to write to it. */
static int open_data(void) {
        char name[PATH_SIZE];
        int n, used = 0;

        if (rec.b)
                return 0;
        for (n = 0; n < rec.d.tracks; n++)
                used |= !rec.d.track[n].in_image && rec.d.track[n].end > rec.d.track[n].first;
        data_path(name, sizeof(name), rec.path);
        if (!used && (rec.b = fopen(name, "rb"))) {
                uint32_t foreign = file_sectors(rec.b, 1);

                fclose(rec.b);
                rec.b = NULL;
                if (foreign)
                        return -1; /* a file of that name, but not of this disc */
        }
        rec.b = fopen(name, used ? "r+b" : "w+b");
        return rec.b ? 0 : -1;
}

int recorder_open(const char *path) {
        FILE *f;

        recorder_close();
        memset(&rec, 0, sizeof(rec));
        if (load_state(path, &rec.d))
                return -1;
        f = fopen(path, "r+b");
        if (!f)
                return -1;
        rec.f = f;
        strncpy(rec.path, path, sizeof(rec.path) - 1);
        /* A track left open, or a disc written anywhere, holds what reached the image, whatever the state file says. */
        if (disc_is_random(&rec.d)) {
                rec.d.written = file_sectors(f, 2048);
                set_formatted(&rec.d);
        } else if (rec.d.open) {
                track_t *t = last_track(&rec.d);

                if (rec.d.layer_jump)
                        ; /* the image is no measure of it: the state file is saved at every write */
                else if (t->in_image) {
                        uint32_t sectors = file_sectors(f, 2048);

                        /* A later session of a DVD may have no sector yet */
                        t->end = sectors > t->first ? sectors : t->first;
                }
                else if (t->end > t->first) {
                        uint32_t sectors;

                        if (open_data())
                                goto fail;
                        sectors = file_sectors(rec.b, CD_SECTOR_RAW);
                        t->end = t->first + (sectors > t->offset ? sectors - t->offset : 0);
                }
        }
        if (update_reader(0))
                goto fail;
        rec.loaded = 1;
        rec.changed = 1;
        atapi = &recorder_atapi;
        return 0;

fail:
        fclose(rec.f);
        if (rec.b)
                fclose(rec.b);
        rec.f = rec.b = NULL;
        return -1;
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

static int is_random(void) { return disc_is_random(&rec.d); }

/* The last track of the closed sessions of the disc, from 0, or -1. */
static int last_closed_track(const disc_t *d) {
        int n = d->tracks - 1;

        while (n >= 0 && d->track[n].session > d->sessions)
                n--;
        return n;
}

/* Without the reader, sectors that can be read back: what track 1 holds in the image; the closed sessions of a DVD or,
   while the first is open, its tracks; all of a disc that is written anywhere. */
static uint32_t track_end(void) {
        if (is_random())
                return rec.d.capacity;
        if (rec.d.layer_jump && rec.d.tracks) /* the last sector is over the first */
                return 2 * rec.d.layer_break;
        if (CD_MEDIA_IS_DVD(rec.d.media) && rec.d.tracks) {
                int n = last_closed_track(&rec.d);

                return rec.d.track[n < 0 ? rec.d.tracks - 1 : n].end;
        }
        return rec.d.tracks && rec.d.track[0].in_image ? rec.d.track[0].end : 0;
}

static uint32_t rec_size(void) { return !rec.loaded ? 0 : rec.reader ? image_atapi.size() : track_end(); }

static int track_in_toc(void) {
        const disc_t *d = &rec.d;

        return rec.loaded && (is_random() || rec.reader ||
                              (d->tracks && d->track[0].in_image && !(d->tracks == 1 && d->open)));
}

/* Minutes, seconds and frames end before a DVD does: past 255:59:74 they stay there (MMC-5). */
static uint32_t msf_frames(uint32_t lba) {
        uint32_t f = lba + 150;

        return f < 256 * 60 * 75 ? f : 256 * 60 * 75 - 1;
}

static void put_addr(uint8_t *b, uint32_t lba, int msf) {
        if (msf) {
                uint32_t f = msf_frames(lba);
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

/* A track of the TOC of a disc without the reader. */
typedef struct {
        int session;
        uint32_t start;
        uint32_t end;
} toc_track_t;

/* The TOC of such a disc: one track, or on a DVD of several sessions what MMC-5 has a drive tell, the closed ones only. A
   DVD+R has a track for each session. A DVD-R/-RW has two: the last session, and all there is before it. */
static int get_toc(toc_track_t *toc) {
        disc_t *d = &rec.d;
        int last = is_random() ? -1 : last_closed_track(d), n, count = 0;

        toc[0].session = 1;
        toc[0].start = 0;
        toc[0].end = track_end();
        if (last < 0 || d->track[last].session < 2 || !CD_MEDIA_IS_DVD(d->media))
                return 1;
        for (n = 0; n <= last; n++) {
                const track_t *t = &d->track[n];

                if (n && t->session == t[-1].session)
                        toc[count - 1].end = t->end;
                else if (count < 2 || CD_MEDIA_IS_DVDPR(d->media)) {
                        toc[count].session = t->session;
                        toc[count].start = t->start;
                        toc[count++].end = t->end;
                } else {
                        toc[0].session = toc[1].session;
                        toc[0].end = toc[1].end;
                        toc[1].session = t->session;
                        toc[1].start = t->start;
                        toc[1].end = t->end;
                }
        }
        if (d->layer_jump)
                toc[count - 1].end = toc[0].end = track_end();
        return count;
}

static int rec_readtoc(uint8_t *b, uint8_t starttrack, int msf, int maxlen, int single) {
        toc_track_t toc[MAX_TRACKS];
        int len = 4, count, n;

        if (rec.reader)
                return image_atapi.readtoc(b, starttrack, msf, maxlen, single);
        if (!track_in_toc())
                return 0;
        count = get_toc(toc);
        b[2] = 1;
        b[3] = count;
        for (n = starttrack ? starttrack : 1; n <= count; n++) {
                b[len++] = 0;
                b[len++] = 0x14; /* ADR 1, data track recorded uninterrupted */
                b[len++] = n;
                b[len++] = 0;
                put_addr(&b[len], toc[n - 1].start, msf);
                len += 4;
                if (single)
                        break;
        }
        if (!single || starttrack == 0xaa) {
                b[len++] = 0;
                b[len++] = 0x14;
                b[len++] = 0xaa; /* lead-out */
                b[len++] = 0;
                put_addr(&b[len], track_end(), msf);
                len += 4;
        }
        b[0] = (len - 2) >> 8;
        b[1] = (len - 2) & 0xff;
        return len;
}

static int rec_readtoc_session(uint8_t *b, int msf, int maxlen) {
        toc_track_t toc[MAX_TRACKS];
        int len = 4, count;

        if (rec.reader)
                return image_atapi.readtoc_session(b, msf, maxlen);
        if (!track_in_toc())
                return 0;
        count = get_toc(toc);
        b[2] = 1;
        b[3] = toc[count - 1].session;
        b[len++] = 0;
        b[len++] = 0x14;
        b[len++] = count;
        b[len++] = 0;
        put_addr(&b[len], toc[count - 1].start, msf);
        len += 4;
        return len;
}

static uint8_t bcd(int v) { return ((v / 10) << 4) | (v % 10); }

static int raw_entry(uint8_t *b, int session, int point, int pm, int ps, int pf) {
        b[0] = session;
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
        toc_track_t toc[MAX_TRACKS];
        uint32_t f;
        int len = 4, count, n;

        if (rec.reader)
                return image_atapi.readtoc_raw(b, maxlen);
        if (!track_in_toc())
                return 0;
        count = get_toc(toc);
        b[2] = 1;
        b[3] = toc[count - 1].session;
        for (n = 0; n < count; n++) { /* a session of one track each */
                int session = toc[n].session;

                len += raw_entry(&b[len], session, 0xa0, n + 1, 0, 0); /* first track, CD-ROM disc */
                len += raw_entry(&b[len], session, 0xa1, n + 1, 0, 0); /* last track */
                f = msf_frames(toc[n].end);
                len += raw_entry(&b[len], session, 0xa2, f / 4500, (f / 75) % 60, f % 75);
                f = msf_frames(toc[n].start);
                len += raw_entry(&b[len], session, n + 1, f / 4500, (f / 75) % 60, f % 75);
        }
        b[0] = (len - 2) >> 8;
        b[1] = (len - 2) & 0xff;
        return len;
}

static uint8_t rec_getcurrentsubchannel(uint8_t *b, int msf) {
        if (rec.reader)
                return image_atapi.getcurrentsubchannel(b, msf);
        memset(b, 0, 11);
        return 0x15; /* no audio status */
}

/* The sectors past which a DVD has nothing to read. */
static uint32_t readable_end(void) {
        disc_t *d = &rec.d;

        return CD_MEDIA_IS_DVD(d->media) && d->tracks && !d->layer_jump ? last_track(d)->end : track_end();
}

/* The ECC blocks of the anchor points of a DVD-R DL (MMC-5, table 48): sectors 16 and 256, and the last one, and the one 256
   before it. */
static uint32_t anchor_block(int number) {
        uint32_t last = 2 * rec.d.layer_break - 1;
        uint32_t at[4] = {16, 256, last - 256, last};

        return at[number - 1] & ~(DVD_ECC - 1);
}

static int rec_readsector(uint8_t *b, int sector, int count) {
        size_t got;
        int i, n;

        if (rec.d.remap[0] | rec.d.remap[1] | rec.d.remap[2] | rec.d.remap[3]) {
                /* The anchor points that are somewhere else, one sector at a time. */
                for (i = 0; i < count; i++)
                        for (n = 0; n < 4; n++)
                                if (rec.d.remap[n] && ((uint32_t)(sector + i) & ~(DVD_ECC - 1)) == anchor_block(n + 1)) {
                                        uint32_t remap[4];
                                        int at = rec.d.remap[n] + (sector + i) % DVD_ECC, err;

                                        memcpy(remap, rec.d.remap, sizeof(remap));
                                        memset(rec.d.remap, 0, sizeof(remap));
                                        err = rec_readsector(b, sector, i) || rec_readsector(b + i * 2048, at, 1);
                                        memcpy(rec.d.remap, remap, sizeof(remap));
                                        if (err)
                                                return -1;
                                        return rec_readsector(b + (i + 1) * 2048, sector + i + 1, count - i - 1);
                                }
        }

        if (rec.reader)
                return image_atapi.readsector(b, sector, count);
        if (!rec.loaded || sector < 0 || count < 0 ||
            (uint32_t)sector + (uint32_t)count > readable_end())
                return -1;
        if (file_seek(rec.f, (int64_t)sector * 2048, SEEK_SET))
                return -1;
        got = fread(b, 1, (size_t)count * 2048, rec.f);
        if (got < (size_t)count * 2048) {
                /* A disc written anywhere, or in both layers in turns, reads zeroes where nothing was written. */
                if (!is_random() && !rec.d.layer_jump)
                        return -1;
                memset(b + got, 0, (size_t)count * 2048 - got);
        }
        return 0;
}

/* A raw mode 1 sector: sync, header, data; EDC/ECC left as zeroes. */
static void rec_readsector_raw(uint8_t *b, int sector) {
        uint32_t f = (uint32_t)sector + 150;

        if (rec.reader) {
                image_atapi.readsector_raw(b, sector);
                return;
        }
        memset(b, 0, 2352);
        memset(&b[1], 0xff, 10);
        b[12] = bcd(f / 4500);
        b[13] = bcd((f / 75) % 60);
        b[14] = bcd(f % 75);
        b[15] = 1;
        rec_readsector(&b[16], sector, 1);
}

/* Audio: only the reader has any. */
static void rec_playaudio(uint32_t pos, uint32_t len, int ismsf) {
        if (rec.reader)
                image_atapi.playaudio(pos, len, ismsf);
}
static void rec_seek(uint32_t pos) {
        if (rec.reader)
                image_atapi.seek(pos);
}
static void rec_load(void) {}
static void rec_eject(void) {}
static void rec_pause(void) {
        if (rec.reader)
                image_atapi.pause();
}
static void rec_resume(void) {
        if (rec.reader)
                image_atapi.resume();
}
static void rec_stop(void) {
        if (rec.reader)
                image_atapi.stop();
}
static int rec_status(void) {
        if (rec.reader)
                return image_atapi.status();
        return rec.loaded ? CD_STATUS_DATA_ONLY : CD_STATUS_EMPTY;
}
static int rec_is_track_audio(uint32_t pos, int ismsf) { return rec.reader ? image_atapi.is_track_audio(pos, ismsf) : 0; }
static void rec_exit(void) {}
static int rec_disc_type(void) {
        if (!rec.loaded)
                return CD_DISC_NONE;
        return CD_MEDIA_IS_DVD(rec.d.media) ? CD_DISC_DVD : CD_DISC_CD;
}

/* ---- Writing ---- */

/* Sectors of the border zone of a DVD-R whose border-out starts at lba (ECMA-359, table M.1). */
static uint32_t border_zone(uint32_t lba, int first) {
        uint32_t psn = lba + DVD_FIRST_PSN;

        if (psn < 0xb2600)
                return (first ? 1792 : 384) * DVD_ECC;
        if (psn < 0x165700)
                return (first ? 2368 : 480) * DVD_ECC;
        return (first ? 2944 : 608) * DVD_ECC;
}

/* The same on layer 0 of a DVD-R DL (ECMA-382, table L.1), whatever border it is. */
static uint32_t border_zone_dl(uint32_t lba) {
        uint32_t psn = lba + DVD_FIRST_PSN;

        return (psn < 0xb2600 ? 1844 : psn < 0x165700 ? 2442 : 2972) * DVD_ECC;
}

/* The invisible track: where the next one would start. */
static uint32_t next_track_start(void) {
        disc_t *d = &rec.d;
        uint32_t end;

        if (!d->tracks)
                return 0;
        end = last_track(d)->end;
        if (CD_MEDIA_IS_DVD(d->media)) {
                end = (end + DVD_ECC - 1) & ~(DVD_ECC - 1); /* the next ECC block */
                if (session_begun(d))
                        return end;
                if (CD_MEDIA_IS_DVDPR(d->media))
                        return end + DVD_PLUS_SESSION_GAP;
                if (end + DVD_FIRST_PSN < DVD_MINUS_BORDER_PSN)
                        end = DVD_MINUS_BORDER_PSN - DVD_FIRST_PSN;
                return end + (d->media == CD_MEDIA_DVDR_DL ? border_zone_dl(end) : border_zone(end, d->sessions == 1));
        }
        if (session_begun(d))
                return end + TAO_TRACK_GAP;
        return end + (d->sessions == 1 ? FIRST_LEADOUT : NEXT_LEADOUT) + LEADIN + PREGAP;
}

/* Can a WRITE start a track? */
static int may_start_track(void) {
        disc_t *d = &rec.d;

        if (d->layer_jump && next_track_start() >= d->layer_break)
                return 0;
        return d->disc != CD_WDISC_COMPLETE && !d->open && d->tracks < MAX_TRACKS;
}

/* What layer jump recording says of the disc: where the next jumps are, and what is left to write. */
static void jump_info(cd_recordable_t *info) {
        disc_t *d = &rec.d;
        uint32_t layer = d->layer_break, start, last;

        if (d->open) {
                track_t *t = last_track(d);

                if (d->jump_nwa == TRACK_FULL) {
                        info->last_jump = d->jump_end;
                        return;
                }
                last = d->reserved ? d->jump_end + 1 : layer; /* where the track ends on layer 0 */
                info->jump_writable = d->jump_nwa;
                if (d->jump_nwa < layer) {
                        info->next_jump = d->jump_end;
                        info->last_jump = d->jump_start > t->start ? d->jump_start - 1 : 0;
                        info->jump_free = last - d->jump_nwa + last - d->jump_start;
                } else {
                        info->next_jump = 2 * layer - 1 - d->jump_start;
                        info->last_jump = d->jump_end;
                        info->jump_free = info->next_jump + 1 - d->jump_nwa + 2 * (last - d->jump_end - 1);
                }
        } else if (d->disc != CD_WDISC_COMPLETE && (start = next_track_start()) < layer) {
                info->jump_writable = start;
                info->jump_free = 2 * (layer - start);
                info->next_jump = d->jump_address    ? d->jump_address
                                  : d->jump_interval ? start + d->jump_interval - 1
                                                     : layer - 1;
                if (info->next_jump >= layer)
                        info->next_jump = layer - 1;
        }
}

/* Can a session at once start? */
static int may_start_session(void) {
        return may_start_track() && !session_begun(&rec.d) && !is_random() && !CD_MEDIA_IS_DVD(rec.d.media);
}

static int rec_recordable(cd_recordable_t *info) {
        disc_t *d = &rec.d;
        int n;

        if (!rec.loaded)
                return 0;
        memset(info, 0, sizeof(*info));
        info->media = d->media;
        info->disc = d->disc;
        info->capacity = d->capacity;
        info->reserved = d->reserved;
        info->formatted = d->formatted;
        info->has_toc = track_in_toc();
        info->layer_break = d->layer_break;
        info->break_set = d->break_set;
        info->layer_jump = d->layer_jump;
        info->jump_interval = d->jump_interval;
        info->jump_address = d->jump_address;
        if (d->media == CD_MEDIA_DVDR_DL)
                jump_info(info);
        info->sessions = 1;
        info->first_track = 1;
        info->last_track = 1;
        info->track = track_state(d);
        if (is_random()) {
                info->written = d->written;
                return 1;
        }
        info->written = d->tracks ? last_track(d)->end : 0;
        info->sessions = d->sessions + (d->disc != CD_WDISC_COMPLETE);
        for (n = 0; n < d->tracks && d->track[n].session < info->sessions; n++)
                ;
        info->first_track = n + 1;
        info->last_track = d->tracks;
        if (n == d->tracks)
                info->track = CD_WTRACK_NONE;
        if (d->disc != CD_WDISC_COMPLETE && !d->open) {
                info->next_track = d->tracks + 1;
                info->next_start = next_track_start();
                info->next_writable = rec.cue_entries ? rec.nwa : (int32_t)info->next_start;
        }
        return 1;
}

static int rec_track(int number, cd_track_t *track) {
        const track_t *t;

        if (!rec.loaded || number < 1 || (is_random() ? number > 1 : number > rec.d.tracks))
                return 0;
        memset(track, 0, sizeof(*track));
        if (is_random()) {
                track->session = 1;
                track->kind = CD_TRACK_MODE1;
                track->control = CD_TRACK_DATA;
                track->end = rec.d.capacity;
                return 1;
        }
        t = &rec.d.track[number - 1];
        track->session = t->session;
        track->kind = t->kind;
        track->control = t->control;
        track->start = t->start;
        track->end = t->end;
        track->open = rec.d.open && number == rec.d.tracks;
        if (rec.d.layer_jump) { /* its last sector is over its first one */
                track->last_jump = t->end ? t->end - 1 : 0;
                track->end = 2 * rec.d.layer_break - t->start;
        }
        return 1;
}

/* A formatted disc: any sectors of it, in place. */
static int write_random(const uint8_t *b, uint32_t lba, int count) {
        if (count < 0 || lba >= rec.d.capacity || lba + (uint32_t)count > rec.d.capacity)
                return ERR_END_OF_DISC;
        if (!b || !count)
                return 0;
        if (file_seek(rec.f, (int64_t)lba * 2048, SEEK_SET) || fwrite(b, 2048, count, rec.f) != (size_t)count)
                return ERR_WRITE_FAULT;
        fflush(rec.f);
        if (lba + (uint32_t)count > rec.d.written)
                rec.d.written = lba + (uint32_t)count;
        return 0;
}

/* Opens the next track, in the session being written. */
static track_t *start_track(int kind, int control, uint32_t lba, int in_image) {
        disc_t *d = &rec.d;
        track_t *t = &d->track[d->tracks], *prev = last_track(d);
        uint32_t offset = 0;
        int n;

        if (d->tracks >= MAX_TRACKS || (!in_image && open_data()))
                return NULL;
        for (n = d->tracks - 1; prev && n >= 0; n--)
                if (!d->track[n].in_image) {
                        offset = d->track[n].offset + d->track[n].end - d->track[n].first;
                        break;
                }
        memset(t, 0, sizeof(*t));
        t->session = d->sessions + 1;
        t->kind = kind;
        t->control = control;
        t->first = t->start = t->end = lba;
        t->in_image = in_image;
        t->offset = in_image ? 0 : offset;
        d->tracks++;
        d->open = 1;
        d->disc = CD_WDISC_APPENDABLE;
        d->reserved = 0;
        return t;
}

/* Adds a sector at the end of the open track: 2048 bytes to the image, or a raw one to the BIN file. */
static int put_sector(track_t *t, const uint8_t *b) {
        FILE *f = t->in_image ? rec.f : rec.b;
        int size = t->in_image ? 2048 : CD_SECTOR_RAW;
        uint32_t sector = t->in_image ? t->end : t->offset + t->end - t->first;

        if (!f || file_seek(f, (int64_t)sector * size, SEEK_SET) || fwrite(b, size, 1, f) != 1)
                return ERR_WRITE_FAULT;
        t->end++;
        return 0;
}

static void flush_data(void) {
        fflush(rec.f);
        if (rec.b)
                fflush(rec.b);
}

static const uint8_t *block_data(const uint8_t *b, int block_type) { return block_type == CD_BLOCK_XA_FORM1_SUB ? b + 8 : b; }

/* The raw sector of a block of a track at once. */
static void raw_from_block(uint8_t *raw, uint32_t lba, const uint8_t *b, int block_type) {
        static const uint8_t subheader[8] = {0, 0, 0x08, 0, 0, 0, 0x08, 0}; /* data, form 1 */

        switch (block_type) {
        case CD_BLOCK_XA_FORM1:
                cd_sector_mode2_form1(raw, lba, subheader, b);
                break;
        case CD_BLOCK_XA_FORM1_SUB:
                cd_sector_mode2_form1(raw, lba, b, b + 8);
                break;
        case CD_BLOCK_RAW:
                memcpy(raw, b, CD_SECTOR_RAW);
                break;
        default:
                cd_sector_mode1(raw, lba, b);
                break;
        }
}

static int track_block_size(int block_type) {
        switch (block_type) {
        case CD_BLOCK_RAW:
                return CD_SECTOR_RAW;
        case CD_BLOCK_MODE1:
        case CD_BLOCK_XA_FORM1:
                return 2048;
        case CD_BLOCK_XA_FORM1_SUB:
                return 2056;
        }
        return 0;
}

/* ---- Layer jump recording ---- */

/* The next block of the open track, from start on layer 0. */
static void jump_begin(uint32_t start) {
        disc_t *d = &rec.d;

        d->jump_start = d->jump_nwa = start;
        if (d->reserved)
                d->jump_end = start + ((d->reserved / 2 + DVD_ECC - 1) & ~(DVD_ECC - 1)) - 1;
        else if (d->jump_address && d->jump_address >= start)
                d->jump_end = d->jump_address;
        else if (d->jump_interval)
                d->jump_end = start + d->jump_interval - 1;
        else
                d->jump_end = d->layer_break - 1;
        if (d->jump_end >= d->layer_break)
                d->jump_end = d->layer_break - 1;
}

/* A sector was written at the next writable address: where is the next one? */
static void jump_advance(track_t *t) {
        disc_t *d = &rec.d;
        uint32_t top = 2 * d->layer_break - 1;

        if (d->jump_nwa < d->layer_break && d->jump_nwa + 1 > t->end)
                t->end = d->jump_nwa + 1;
        if (d->jump_nwa == d->jump_end) {
                d->jump_nwa = top - d->jump_end;
                d->jump_address = 0; /* done */
        } else if (d->jump_nwa == top - d->jump_start) {
                if (d->reserved || d->jump_end + 1 >= d->layer_break)
                        d->jump_nwa = TRACK_FULL;
                else
                        jump_begin(d->jump_end + 1);
        } else
                d->jump_nwa++;
}

/* Opens a track to be written in turns. */
static track_t *jump_start_track(uint32_t reserved) {
        disc_t *d = &rec.d;
        uint32_t start = next_track_start();
        track_t *t = start_track(CD_TRACK_MODE1, CD_TRACK_DATA, start, 1);

        if (!t)
                return NULL;
        d->reserved = reserved;
        d->layer_jump = reserved           ? CD_JUMP_UNSPECIFIED
                        : d->jump_interval ? CD_JUMP_REGULAR
                                           : CD_JUMP_MANUAL;
        jump_begin(start);
        return t;
}

/* The next track jumps where the host will say. */
static void jump_track_done(void) {
        rec.d.layer_jump = CD_JUMP_UNSPECIFIED;
        rec.d.jump_interval = rec.d.jump_address = 0;
}

static int write_jump(const uint8_t *b, uint32_t lba, int count, const cd_write_mode_t *mode) {
        disc_t *d = &rec.d;
        track_t *t = d->open ? last_track(d) : NULL;
        cd_recordable_t info;
        int err = 0, i;

        if (mode->write_type != CD_WRITE_JUMP || (d->tracks && !d->layer_jump))
                return ERR_TRACK_MODE; /* a disc stays in the recording mode it began with */
        if (!t && !may_start_track())
                return ERR_ADDRESS;
        memset(&info, 0, sizeof(info));
        jump_info(&info);
        if (!info.jump_free || lba != info.jump_writable)
                return ERR_ADDRESS;
        if (count < 0 || (uint32_t)count > info.next_jump + 1 - lba)
                return ERR_LAYER_JUMP;
        if (!b || !count)
                return 0;
        if (!t && !(t = jump_start_track(0)))
                return ERR_WRITE_FAULT;
        for (i = 0; i < count && !err; i++, b += 2048) {
                if (file_seek(rec.f, (int64_t)(lba + i) * 2048, SEEK_SET) || fwrite(b, 2048, 1, rec.f) != 1)
                        err = ERR_WRITE_FAULT;
                else
                        jump_advance(t);
        }
        fflush(rec.f);
        save_state(rec.path, d);
        return err;
}

/* Closes the open track: what is not written of its last block, on both layers, is padded with zeroes, which the image has
   already. */
static int close_jump_track(void) {
        disc_t *d = &rec.d;
        track_t *t = last_track(d);

        if (t->end == t->first && !d->reserved)
                return ERR_SEQUENCE;
        if (d->reserved || d->jump_nwa >= d->layer_break)
                t->end = d->jump_end + 1;
        t->end = (t->end + DVD_ECC - 1) & ~(DVD_ECC - 1);
        d->open = 0;
        d->reserved = 0;
        jump_track_done();
        save_state(rec.path, d);
        return 0;
}

/* Is there anything written at lba, by a track in turns? */
static int jump_written(uint32_t lba) {
        disc_t *d = &rec.d;
        uint32_t over = lba < d->layer_break ? lba : 2 * d->layer_break - 1 - lba;
        int n;

        if (lba >= 2 * d->layer_break)
                return 0;
        for (n = 0; n < d->tracks; n++) {
                const track_t *t = &d->track[n];

                if (over < t->start || over >= t->end)
                        continue;
                if (!d->open || n < d->tracks - 1 || over < d->jump_start || d->jump_nwa == TRACK_FULL)
                        return 1;
                return lba < d->layer_break || (d->jump_nwa >= d->layer_break && lba < d->jump_nwa);
        }
        return 0;
}

/* SEND DVD STRUCTURE, of the formats of a dual layer disc. */
static int rec_send_structure(int format, int number, uint32_t value) {
        disc_t *d = &rec.d;
        uint32_t used, nwa;

        if (!rec.loaded)
                return ERR_CANNOT_WRITE;
        if (d->media != (format == 0x20 ? CD_MEDIA_DVDPR_DL : CD_MEDIA_DVDR_DL))
                return ERR_INVALID_FIELD;
        if (d->disc == CD_WDISC_COMPLETE)
                return ERR_SEQUENCE;
        nwa = d->layer_jump && d->open ? d->jump_nwa : d->tracks ? last_track(d)->end : 0;
        used = d->tracks ? (last_track(d)->end + DVD_ECC - 1) & ~(DVD_ECC - 1) : 0;
        switch (format) {
        case 0x20: /* the sectors of layer 0 */
                value = value > d->layer_break ? value : (value + DVD_ECC - 1) & ~(DVD_ECC - 1);
                /* fall through */
        case 0x21: /* where the middle area is shifted to: the same thing, in a DVD-R DL */
                if (!value || (value % DVD_ECC) || value > d->layer_break || value < used || d->break_set || d->sessions)
                        return ERR_INVALID_PARAMETER;
                if (format == 0x21 && d->layer_jump && d->tracks &&
                    (d->tracks > 1 || !d->open || d->jump_start || nwa >= d->layer_break))
                        return ERR_INVALID_PARAMETER; /* there are sectors on layer 1, which would change address */
                d->layer_break = value;
                d->capacity = 2 * value;
                d->break_set = 1;
                if (d->layer_jump) {
                        if (d->jump_address >= value)
                                d->jump_address = 0;
                        if (d->open && d->jump_end >= value)
                                d->jump_end = value - 1;
                }
                break;
        case 0x22: /* jump every so many sectors: only for the next track */
                if (value % DVD_ECC || d->open || d->jump_address)
                        return ERR_INVALID_PARAMETER;
                d->jump_interval = value;
                d->layer_jump = value ? CD_JUMP_REGULAR : CD_JUMP_UNSPECIFIED;
                break;
        case 0x23: /* jump after that sector */
                if (value % DVD_ECC != DVD_ECC - 1 || value >= d->layer_break || d->jump_interval || d->jump_address ||
                    d->reserved ||
                    value < (d->open ? (nwa < d->layer_break ? nwa : d->jump_end + 1) : next_track_start()))
                        return ERR_INVALID_PARAMETER;
                d->jump_address = value;
                d->layer_jump = CD_JUMP_MANUAL;
                if (d->open && nwa < d->layer_break)
                        d->jump_end = value;
                break;
        case 0x24: /* an anchor point is read from another ECC block; back to its own with its own address */
                if (number < 1 || number > 4 || value % DVD_ECC || !d->layer_jump || !jump_written(value))
                        return ERR_INVALID_PARAMETER;
                d->remap[number - 1] = value == anchor_block(number) ? 0 : value;
                break;
        default:
                return ERR_INVALID_FIELD;
        }
        save_state(rec.path, d);
        return 0;
}

static uint32_t rec_anchor(int number) { return number >= 1 && number <= 4 ? rec.d.remap[number - 1] : 0; }

/* Track at once (and packets, which are not told apart): at the end of the open track, or where the next one starts. */
static int write_track(const uint8_t *b, uint32_t lba, int count, const cd_write_mode_t *mode) {
        disc_t *d = &rec.d;
        track_t *t = d->open ? last_track(d) : NULL;
        int empty = t && t->end == t->first; /* reserved */
        int block_type = CD_MEDIA_IS_DVD(d->media) ? CD_BLOCK_MODE1 : mode->block_type;
        int size = track_block_size(block_type);
        int control = mode->control | (block_type == CD_BLOCK_RAW ? 0 : CD_TRACK_DATA);
        int audio = !(control & CD_TRACK_DATA), kind, in_image, err = 0, i;
        uint32_t limit = (t && d->reserved) ? t->start + d->reserved : d->capacity;

        if (!t && !may_start_track())
                return ERR_ADDRESS;
        if (lba != (t ? t->end : next_track_start()))
                return ERR_ADDRESS;
        if (count < 0 || lba >= limit || lba + (uint32_t)count > limit)
                return ERR_END_OF_DISC;
        if (!size)
                return ERR_TRACK_MODE;
        if (t && !empty && (audio != (t->kind == CD_TRACK_AUDIO) || (t->in_image && block_type == CD_BLOCK_RAW)))
                return ERR_TRACK_MODE;
        if (!b || !count)
                return 0;

        if (!t || empty) {
                /* An ISO holds the first track of the disc, when it is data and the host gives its 2048 bytes; and all of a
                   DVD. */
                in_image = CD_MEDIA_IS_DVD(d->media) ||
                           ((d->tracks - (t != NULL)) == 0 && !is_sheet(rec.path) && block_type != CD_BLOCK_RAW);
                kind = audio                          ? CD_TRACK_AUDIO
                       : block_type == CD_BLOCK_MODE1 ? CD_TRACK_MODE1
                       : block_type == CD_BLOCK_RAW   ? (b[15] == 2 ? CD_TRACK_MODE2 : CD_TRACK_MODE1)
                                                      : CD_TRACK_MODE2;
                if (t) {
                        uint32_t reserved = d->reserved;

                        d->tracks--;
                        t = start_track(kind, control, lba, in_image);
                        d->reserved = reserved;
                } else
                        t = start_track(kind, control, lba, in_image);
                if (!t)
                        return ERR_WRITE_FAULT;
        }
        for (i = 0; i < count && !err; i++, b += size) {
                uint8_t raw[CD_SECTOR_RAW];

                if (!t->in_image)
                        raw_from_block(raw, lba + i, b, block_type);
                err = put_sector(t, t->in_image ? block_data(b, block_type) : raw);
        }
        flush_data();
        if (t->end == lba + count && lba == t->first)
                save_state(rec.path, d); /* the track has begun */
        return err;
}

/* The next sector of a session written at once, which its cue sheet or its sub-channel says is of that track and index:
   raw, or the 2048 bytes an ISO holds. What comes before lba start (the first pregap) no image keeps. */
static int put_session_sector(int number, int index, int control, int kind, int32_t lba, int32_t start, const uint8_t *b,
                              int in_image) {
        disc_t *d = &rec.d;
        track_t *t = d->open ? last_track(d) : NULL;

        if (lba < start)
                return 0;
        if (!t || d->tracks != number) {
                d->open = 0;
                if (number != d->tracks + 1)
                        return ERR_INVALID_PARAMETER;
                if (!(t = start_track(kind, control, lba, in_image)))
                        return ERR_WRITE_FAULT;
                rec.index = 0;
                save_state(rec.path, d);
        }
        if (index && !rec.index) {
                t->start = lba;
                t->kind = kind;
                t->control = control;
        }
        while (index > 1 && index > rec.index && t->indexes < MAX_INDEXES && t->indexes + 2 <= index)
                t->index[t->indexes++] = lba;
        rec.index = index;
        return put_sector(t, b);
}

/* ---- A session at once, from a cue sheet ---- */

/* Bytes the host sends of each sector of that data form (the main channel, as the MMC cue sheet numbers them);
   0: the drive makes them up; -1: not supported. */
static int form_size(int form) {
        switch (form) {
        case 0x00: /* audio */
        case 0x11: /* mode 1 and mode 2, raw */
        case 0x21:
        case 0x31:
                return CD_SECTOR_RAW;
        case 0x10: /* mode 1 */
                return 2048;
        case 0x20: /* mode 2: subheader, data and what follows it */
        case 0x30:
                return 2336;
        case 0x01:
        case 0x14:
        case 0x24:
        case 0x34:
                return 0;
        }
        return -1;
}

static int form_kind(int form) { return form < 0x10 ? CD_TRACK_AUDIO : form < 0x20 ? CD_TRACK_MODE1 : CD_TRACK_MODE2; }

/* The first entry of the cue sheet that speaks of the sector at lba. */
static const cue_entry_t *cue_entry(int32_t lba) {
        int n;

        for (n = 0; n < rec.cue_entries - 1 && lba >= rec.cue[n + 1].lba; n++)
                ;
        return &rec.cue[n];
}

static int rec_send_cue_sheet(const uint8_t *b, int len) {
        disc_t *d = &rec.d;
        int32_t start = next_track_start(), offset = 0;
        int pos, first = -1, base = d->tracks, tracks = 0, chars = 0, isrc_chars = 0, n = 0, leadout = 0;
        char isrc[13] = "";

        if (!rec.loaded)
                return ERR_CANNOT_WRITE;
        rec.cue_entries = 0;
        rec.raw = 0;
        if (!may_start_session())
                return ERR_SEQUENCE;
        if (len < 4 * 8 || (len % 8) || len / 8 > MAX_CUE_ENTRIES)
                return ERR_INVALID_PARAMETER;
        memset(rec.cue, 0, sizeof(rec.cue));
        if (!d->tracks)
                memset(d->catalog, 0, sizeof(d->catalog));
        for (pos = 0; pos < len && !leadout; pos += 8) {
                const uint8_t *e = b + pos;
                cue_entry_t *c = &rec.cue[n];
                int i;

                switch (e[0] & 0x0f) {
                case 2: /* the catalogue number of the disc, in two entries */
                        for (i = 1; i < 8 && chars < 13 && e[i] > ' '; i++)
                                if (!d->tracks)
                                        d->catalog[chars++] = e[i];
                        continue;
                case 3: /* the ISRC of the track that follows, in two entries */
                        for (i = 2; i < 8 && isrc_chars < 12 && e[i] > ' '; i++)
                                isrc[isrc_chars++] = e[i];
                        continue;
                case 1:
                        break;
                default:
                        return ERR_INVALID_PARAMETER;
                }
                if (e[3] & 0xc0) /* sub-channels from the host: CD-Text, CD+G */
                        return ERR_INVALID_PARAMETER;
                if (e[1] == 0) /* the lead-in: the drive writes it */
                        continue;
                c->lba = ((e[5] * 60) + e[6]) * 75 + e[7] - 150;
                /* In a later session some hosts (cdrecord) count from the start of the session, not of the disc. */
                if (!n && c->lba == (e[2] ? 0 : -PREGAP))
                        offset = start;
                c->lba += offset;
                c->control = e[0] >> 4;
                c->form = e[3];
                if (e[1] == 0xaa) {
                        leadout = 1;
                        c->form = 0x01;
                } else {
                        /* Some hosts number the tracks of a later session from 1 again. */
                        if (first < 0)
                                first = e[1];
                        if (e[1] - first + 1 > tracks + 1 || e[1] - first + 1 < tracks)
                                return ERR_INVALID_PARAMETER;
                        tracks = e[1] - first + 1;
                        c->number = base + tracks;
                        c->index = e[2];
                        if (form_size(c->form) < 0 || c->index > 99 || c->number > MAX_TRACKS)
                                return ERR_INVALID_PARAMETER;
                        strcpy(c->isrc, isrc);
                }
                if (n ? c->lba < c[-1].lba : (c->index ? c->lba != start : c->lba != start - PREGAP))
                        return ERR_INVALID_PARAMETER;
                if (n && c->number == c[-1].number && c->index != c[-1].index + 1)
                        return ERR_INVALID_PARAMETER;
                if (!leadout && c->index && isrc_chars) {
                        isrc_chars = 0;
                        memset(isrc, 0, sizeof(isrc));
                }
                n++;
        }
        if (!leadout || !tracks)
                return ERR_INVALID_PARAMETER;
        if (rec.cue[n - 1].lba <= start || rec.cue[n - 1].lba > (int64_t)d->capacity)
                return ERR_END_OF_DISC;
        rec.cue_entries = n;
        rec.nwa = rec.cue[0].lba;
        rec.cue_iso = !d->tracks && tracks == 1 && !is_sheet(rec.path) && form_size(rec.cue[n - 2].form) == 2048 &&
                      rec.cue[n - 2].index == 1 && rec.cue[n - 2].lba == 0;
        return 0;
}

static int put_cue_sector(const cue_entry_t *c, const uint8_t *b) {
        static const uint8_t zero[CD_SECTOR_RAW];
        uint8_t raw[CD_SECTOR_RAW];
        int32_t start = rec.cue[0].index ? rec.cue[0].lba : rec.cue[0].lba + PREGAP;
        int err;

        if (rec.nwa >= start && !rec.cue_iso)
                switch (c->form) {
                case 0x10:
                case 0x14:
                        cd_sector_mode1(raw, rec.nwa, b ? b : zero);
                        break;
                case 0x20:
                case 0x30:
                case 0x24:
                case 0x34:
                        cd_sector_mode2(raw, rec.nwa, b ? b : zero);
                        break;
                default:
                        memcpy(raw, b ? b : zero, CD_SECTOR_RAW);
                        break;
                }
        err = put_session_sector(c->number, c->index, c->control, form_kind(c->form), rec.nwa, start,
                                 rec.cue_iso ? (b ? b : zero) : raw, rec.cue_iso);
        if (!err && rec.nwa >= start && c->isrc[0])
                strcpy(last_track(&rec.d)->isrc, c->isrc);
        rec.nwa++;
        return err;
}

/* The pregap the session starts with. */
static int in_first_pregap(int32_t lba) { return !rec.cue[0].index && lba < rec.cue[0].lba + PREGAP; }

/* Writes the sectors the drive makes up, up to the first one the host gives, or to lba. */
static int fill_cue(int32_t lba) {
        int err = 0;

        while (!err && rec.nwa < lba) {
                const cue_entry_t *c = cue_entry(rec.nwa);

                if (form_size(c->form) && !in_first_pregap(rec.nwa))
                        break;
                err = put_cue_sector(c, NULL);
        }
        return err;
}

static int write_cue_session(const uint8_t *b, int32_t lba, int count, const cd_write_mode_t *mode) {
        int32_t end = rec.cue_entries ? rec.cue[rec.cue_entries - 1].lba : 0, l;
        int size, err, i;

        if (!rec.cue_entries)
                return ERR_SEQUENCE;
        /* What the drive makes up, and the first pregap, may be left out. */
        for (l = rec.nwa; l < lba && l < end; l++)
                if (form_size(cue_entry(l)->form) && !in_first_pregap(l))
                        return ERR_ADDRESS;
        if (lba < rec.nwa || lba >= end)
                return ERR_ADDRESS;
        if (count < 0 || count > end - lba)
                return ERR_END_OF_DISC;
        size = form_size(cue_entry(lba)->form);
        for (i = 0; i < count; i++)
                if (!size || form_size(cue_entry(lba + i)->form) != size)
                        return ERR_INVALID_FIELD; /* one WRITE has blocks of one size */
        if (!b || !count)
                return 0;
        err = fill_cue(lba);
        for (i = 0; i < count && !err; i++, b += size)
                err = put_cue_sector(cue_entry(lba + i), b);
        if (!err && form_size(cue_entry(rec.nwa)->form) == 0)
                err = fill_cue(end);
        flush_data();
        if (!err && rec.nwa >= end) {
                rec.cue_entries = 0;
                err = rec_close_session(mode->next_session);
        }
        return err;
}

/* ---- A raw session ---- */

static int from_bcd(int v) { return (v >> 4) * 10 + (v & 0x0f); }

static int raw_block_size(int block_type) {
        switch (block_type) {
        case CD_BLOCK_RAW_PQ:
                return CD_SECTOR_RAW + 16;
        case CD_BLOCK_RAW_PACK:
        case CD_BLOCK_RAW_PW:
                return CD_SECTOR_RAW + 96;
        }
        return 0;
}

/* The first bytes of the Q sub-channel of a block: control and ADR, track, index. */
static void get_q(uint8_t *q, int count, const uint8_t *sub, int block_type) {
        int i, j;

        if (block_type == CD_BLOCK_RAW_PQ) {
                memcpy(q, sub, count);
                return;
        }
        for (i = 0; i < count; i++) /* a bit of each sub-channel in every byte, P the highest */
                for (j = q[i] = 0; j < 8; j++)
                        q[i] = (q[i] << 1) | ((sub[i * 8 + j] >> 6) & 1);
}

/* The host writes everything from the lead-in to the lead-out; the Q sub-channel says what each sector is of. */
static int write_raw_session(const uint8_t *b, int32_t lba, int count, const cd_write_mode_t *mode) {
        int32_t start = 0;
        int size = raw_block_size(mode->block_type), err = 0, i;

        if (!rec.raw && !may_start_session())
                return ERR_SEQUENCE;
        if (!size)
                return ERR_TRACK_MODE;
        if (rec.raw ? lba != rec.nwa : lba >= (int32_t)next_track_start())
                return ERR_ADDRESS;
        if (count < 0)
                return ERR_END_OF_DISC;
        if (!b || !count)
                return 0;
        if (!rec.raw) {
                rec.raw = 1;
                rec.raw_leadout = 0;
                rec.raw_number = rec.raw_index = 0;
                rec.cue_entries = 0;
                rec.nwa = lba;
        }
        rec.raw_next_session = mode->next_session;
        for (i = rec.d.tracks; i > 0 && rec.d.track[i - 1].session > rec.d.sessions; i--)
                ;
        if (i == rec.d.tracks)
                start = next_track_start();
        else
                start = rec.d.track[i].first;
        for (i = 0; i < count && !err; i++, b += size, rec.nwa++) {
                uint8_t q[3], raw[CD_SECTOR_RAW];
                int control, kind = CD_TRACK_AUDIO;

                get_q(q, 3, b + CD_SECTOR_RAW, mode->block_type);
                if ((q[0] & 0x0f) == 1) { /* the others carry the catalogue number and the ISRC now and then */
                        rec.raw_number = q[1] == 0xaa ? 0xaa : from_bcd(q[1]);
                        rec.raw_index = from_bcd(q[2]);
                }
                if (rec.raw_number == 0xaa && rec.nwa >= start) {
                        rec.raw_leadout = 1;
                        rec.d.open = 0;
                }
                if (rec.raw_leadout || !rec.raw_number || rec.nwa < start)
                        continue;
                if (rec.nwa >= (int64_t)rec.d.capacity)
                        return ERR_END_OF_DISC;
                control = q[0] >> 4;
                memcpy(raw, b, CD_SECTOR_RAW);
                if (control & CD_TRACK_DATA) {
                        cd_sector_scramble(raw); /* the host sends data as the disc has it */
                        kind = raw[15] == 2 ? CD_TRACK_MODE2 : CD_TRACK_MODE1;
                }
                err = put_session_sector(rec.raw_number, rec.raw_index, control, kind, rec.nwa, start, raw, 0);
        }
        flush_data();
        return err;
}

/* ---- */

static int rec_write_block_size(uint32_t lba, const cd_write_mode_t *mode) {
        if (!rec.loaded)
                return 0;
        if (CD_MEDIA_IS_DVD(rec.d.media))
                return 2048;
        switch (mode->write_type) {
        case CD_WRITE_SAO:
                return rec.cue_entries ? form_size(cue_entry((int32_t)lba)->form) : 0;
        case CD_WRITE_RAW:
                return raw_block_size(mode->block_type);
        }
        return track_block_size(mode->block_type);
}

static int rec_writesectors(const uint8_t *b, uint32_t lba, int count, const cd_write_mode_t *mode) {
        if (!rec.loaded)
                return ERR_CANNOT_WRITE;
        if (is_random())
                return write_random(b, lba, count);
        if (rec.d.media == CD_MEDIA_DVDPRW)
                return ERR_NOT_FORMATTED;
        if (!CD_MEDIA_IS_DVD(rec.d.media) && mode->write_type == CD_WRITE_SAO)
                return write_cue_session(b, (int32_t)lba, count, mode);
        if (!CD_MEDIA_IS_DVD(rec.d.media) && mode->write_type == CD_WRITE_RAW)
                return write_raw_session(b, (int32_t)lba, count, mode);
        if (mode->write_type == CD_WRITE_JUMP || rec.d.layer_jump) {
                if (rec.d.media != CD_MEDIA_DVDR_DL)
                        return ERR_TRACK_MODE;
                if (rec.d.tracks || mode->write_type == CD_WRITE_JUMP)
                        return write_jump(b, lba, count, mode);
                if (b)
                        rec.d.layer_jump = CD_JUMP_NONE; /* a blank disc, written some other way in the end */
        }
        return write_track(b, lba, count, mode);
}

static int rec_reserve_track(uint32_t size, const cd_write_mode_t *mode) {
        uint32_t start;

        if (!rec.loaded)
                return ERR_CANNOT_WRITE;
        if (is_random() || rec.d.media == CD_MEDIA_DVDPRW || !may_start_track())
                return ERR_SEQUENCE;
        start = next_track_start();
        if (!size || start >= rec.d.capacity || size > rec.d.capacity - start)
                return ERR_INVALID_FIELD;
        if (rec.d.media == CD_MEDIA_DVDR_DL) {
                int jump = mode->write_type == CD_WRITE_JUMP;

                if (rec.d.tracks && jump != (rec.d.layer_jump != CD_JUMP_NONE))
                        return ERR_TRACK_MODE;
                if (jump) {
                        if (size > 2 * (rec.d.layer_break - start))
                                return ERR_INVALID_FIELD;
                        jump_track_done();
                        if (!jump_start_track(size))
                                return ERR_WRITE_FAULT;
                        save_state(rec.path, &rec.d);
                        return 0;
                }
                rec.d.layer_jump = CD_JUMP_NONE;
        }
        /* What it holds, and where it goes, is known at the first write. */
        if (!start_track(CD_TRACK_MODE1, CD_TRACK_DATA, start,
                         CD_MEDIA_IS_DVD(rec.d.media) || (!rec.d.tracks && !is_sheet(rec.path))))
                return ERR_WRITE_FAULT;
        rec.d.reserved = size;
        save_state(rec.path, &rec.d);
        return 0;
}

static int rec_close_track(void) {
        track_t *t;
        int err;

        if (!rec.loaded)
                return ERR_CANNOT_WRITE;
        if (!rec.d.open)
                return 0; /* nothing open: nothing to do */
        if (rec.d.layer_jump)
                return close_jump_track();
        t = last_track(&rec.d);
        while (t->end < t->start + rec.d.reserved) { /* A reserved track is padded to its size. */
                static const uint8_t zero[CD_SECTOR_RAW];
                uint8_t raw[CD_SECTOR_RAW];

                if (t->kind == CD_TRACK_MODE1 && !t->in_image)
                        cd_sector_mode1(raw, t->end, zero);
                else if (t->kind == CD_TRACK_MODE2 && !t->in_image)
                        cd_sector_mode2(raw, t->end, zero);
                else
                        memcpy(raw, zero, sizeof(raw));
                if ((err = put_sector(t, raw)))
                        return err;
        }
        if (t->end == t->first)
                return ERR_SEQUENCE;
        flush_data();
        rec.d.open = 0;
        save_state(rec.path, &rec.d);
        return 0;
}

/* Once a session of a DVD+R is closed, it is one track, with the number of the session. */
static void merge_session(disc_t *d) {
        int n = d->tracks - 1;

        while (n > 0 && d->track[n - 1].session == d->track[n].session)
                n--;
        d->track[n].end = last_track(d)->end;
        d->tracks = n + 1;
}

/* Is there room for a session after the closed ones of a DVD? */
static int dvd_takes_session(disc_t *d) {
        uint32_t start = next_track_start(), least = DVD_ECC;

        if (d->media == CD_MEDIA_DVDPR_DL && d->sessions == 1 && d->layer_break < DVD_PLUS_DL_MIN_BREAK)
                return 0;
        if (d->media == CD_MEDIA_DVDR_DL)
                return d->layer_jump && d->tracks < MAX_TRACKS && start < d->layer_break;
        if (CD_MEDIA_IS_DVDPR(d->media)) { /* its intro is before start */
                start -= DVD_PLUS_SESSION_GAP;
                least = DVD_PLUS_SESSION_GAP + DVD_PLUS_MIN_SESSION;
        }
        return d->tracks < MAX_TRACKS && start < d->capacity && d->capacity - start >= least;
}

static int rec_close_session(int next_session) {
        disc_t *d = &rec.d;
        int err;

        if (!rec.loaded)
                return ERR_CANNOT_WRITE;
        rec.raw = rec.raw_leadout = 0;
        rec.cue_entries = 0;
        if (d->disc == CD_WDISC_COMPLETE || is_random()) {
                save_state(rec.path, d);
                return 0;
        }
        if (d->open && (err = rec_close_track()))
                return err;
        if (!d->tracks)
                return ERR_SEQUENCE; /* a blank disc has no session to close */
        if (!session_begun(d))
                return 0; /* the last one is closed already */
        d->sessions++;
        d->disc = CD_WDISC_COMPLETE;
        if (CD_MEDIA_IS_DVDPR(d->media))
                merge_session(d);
        if (next_session && (!CD_MEDIA_IS_DVD(d->media) || dvd_takes_session(d)))
                d->disc = CD_WDISC_APPENDABLE;
        else if (d->media == CD_MEDIA_DVDPR_DL && last_track(d)->end <= d->layer_break) {
                /* Finalized within layer 0: its middle zone is moved to where the data ends. */
                d->layer_break = (last_track(d)->end + DVD_ECC - 1) & ~(DVD_ECC - 1);
                d->break_set = 1;
        }
        save_state(rec.path, d);
        return update_reader(1) ? ERR_WRITE_FAULT : 0;
}

/* Empties the image: the disc as it was before anything was written. */
static int erase_image(void) {
        char name[PATH_SIZE];
        FILE *f;

        image_reader_close();
        rec.reader = 0;
        if (rec.b)
                fclose(rec.b);
        rec.b = NULL;
        if (rec.d.tracks) { /* the BIN file is of this disc only if it wrote it */
                int n, data = 0;

                for (n = 0; n < rec.d.tracks; n++)
                        data |= !rec.d.track[n].in_image;
                data_path(name, sizeof(name), rec.path);
                if (data)
                        remove(name);
                sheet_path(name, sizeof(name), rec.path);
                if ((data || rec.has_sheet) && !is_sheet(rec.path))
                        remove(name);
                rec.has_sheet = 0;
        }
        f = freopen(rec.path, "w+b", rec.f);
        if (!f) {
                rec.f = fopen(rec.path, "r+b");
                if (!rec.f)
                        rec.loaded = 0;
                return ERR_WRITE_FAULT;
        }
        rec.f = f;
        rec.d.written = 0;
        rec.d.reserved = 0;
        rec.d.tracks = 0;
        rec.d.sessions = 0;
        rec.d.open = 0;
        rec.d.disc = CD_WDISC_BLANK;
        memset(rec.d.catalog, 0, sizeof(rec.d.catalog));
        rec.raw = rec.raw_leadout = 0;
        rec.cue_entries = 0;
        return 0;
}

/* Erases the last session of several. */
static int erase_last_session(void) {
        disc_t *d = &rec.d;
        int last = last_track(d)->session, n;
        uint32_t used = 0;
        char name[PATH_SIZE];

        while (d->tracks && last_track(d)->session == last)
                d->tracks--;
        d->open = 0;
        d->reserved = 0;
        d->sessions = last - 1;
        d->disc = CD_WDISC_APPENDABLE;
        rec.raw = rec.raw_leadout = 0;
        rec.cue_entries = 0;
        for (n = 0; n < d->tracks; n++)
                if (!d->track[n].in_image)
                        used = d->track[n].offset + d->track[n].end - d->track[n].first;
        image_reader_close();
        rec.reader = 0;
        if (CD_MEDIA_IS_DVD(d->media)) {
                if (fflush(rec.f) || file_truncate(rec.f, (int64_t)last_track(d)->end * 2048))
                        return ERR_WRITE_FAULT;
        } else if (!used) {
                if (rec.b)
                        fclose(rec.b);
                rec.b = NULL;
                data_path(name, sizeof(name), rec.path);
                remove(name);
        } else if (open_data() || fflush(rec.b) || file_truncate(rec.b, (int64_t)used * CD_SECTOR_RAW))
                return ERR_WRITE_FAULT;
        save_state(rec.path, d);
        return update_reader(1) ? ERR_WRITE_FAULT : 0;
}

static int rec_blank(int type) {
        disc_t *d = &rec.d;
        int err;

        if (!rec.loaded)
                return ERR_CANNOT_WRITE;
        if (d->media != CD_MEDIA_CDRW && d->media != CD_MEDIA_DVDRW)
                return ERR_INCOMPATIBLE; /* write-once discs, and DVD+RW, which is formatted instead */
        switch (type) {
        case 6: /* the last session */
                if (!is_random() && d->tracks && last_track(d)->session > 1)
                        return erase_last_session();
                break;
        case 0: /* the whole disc */
        case 1: /* minimal: PMA, TOC and the first pregap (CD), the lead-in (DVD-RW) */
                break;
        case 5: /* unclose the last session */
                if (!is_random() && d->tracks && !session_begun(d)) {
                        d->sessions--;
                        d->disc = CD_WDISC_APPENDABLE;
                        save_state(rec.path, d);
                        return update_reader(1) ? ERR_WRITE_FAULT : 0;
                }
                return 0;
        default:
                return ERR_INVALID_FIELD;
        }
        if ((err = erase_image()))
                return err;
        /* A blanked DVD-RW is back in sequential recording. */
        d->formatted = 0;
        save_state(rec.path, d);
        return 0;
}

static int rec_format(int format_type, uint32_t blocks, int restart) {
        int err;

        if (!rec.loaded)
                return ERR_CANNOT_WRITE;
        switch (rec.d.media) {
        case CD_MEDIA_DVDPRW:
                if (format_type != 0x26)
                        return ERR_INVALID_PARAMETER;
                /* A blank disc is formatted empty; restarting the format of a formatted disc (or formatting it
                   again) keeps what it holds, as the format only lays down what is still blank. */
                if (!rec.d.formatted && (err = erase_image()))
                        return err;
                break;
        case CD_MEDIA_DVDRW:
                if (format_type == 0x13) { /* Quick grow: a restricted overwrite disc made as big as it gets */
                        if (!rec.d.formatted)
                                return ERR_INVALID_PARAMETER;
                        break;
                }
                if (format_type != 0x00 && format_type != 0x10 && format_type != 0x15)
                        return ERR_INVALID_PARAMETER;
                if ((err = erase_image()))
                        return err;
                break;
        default:
                return ERR_INCOMPATIBLE;
        }
        set_formatted(&rec.d);
        save_state(rec.path, &rec.d);
        return 0;
}

static void rec_sync(void) {
        if (!rec.loaded)
                return;
        raw_session_done();
        save_state(rec.path, &rec.d);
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
                        rec_track,
                        rec_write_block_size,
                        rec_writesectors,
                        rec_send_cue_sheet,
                        rec_reserve_track,
                        rec_close_track,
                        rec_close_session,
                        rec_blank,
                        rec_format,
                        rec_sync,
                        rec_send_structure,
                        rec_anchor};
