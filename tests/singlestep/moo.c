/*
  Reading SingleStepTests files, and the lists of known failures: see moo.h.

  Copyright (C) 2026, 2027 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "moo.h"

int read_gz(const char *path, buf_t *b) {
        gzFile f = gzopen(path, "rb");
        size_t cap = 1 << 20;
        int n;

        if (!f)
                return -1;
        b->p = malloc(cap);
        b->len = 0;
        while ((n = gzread(f, b->p + b->len, (unsigned)(cap - b->len))) > 0) {
                b->len += n;
                if (b->len == cap) {
                        cap *= 2;
                        b->p = realloc(b->p, cap);
                }
        }
        gzclose(f);
        return n < 0 ? -1 : 0;
}

const uint8_t *find_chunk(const uint8_t *p, const uint8_t *end, const char *type, uint32_t *len) {
        while (p + 8 <= end) {
                uint32_t l = u32(p + 4);
                if (!memcmp(p, type, 4)) {
                        *len = l;
                        return p + 8;
                }
                p += 8 + l;
        }
        return NULL;
}

static int name_compare(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

int moo_run_dir(const char *data, const char *sub, const char *only, void (*run)(const char *path, const char *label)) {
        char dir[1024], path[1200], label[256];
        char *names[1024];
        int count = 0, c;
#ifdef _WIN32
        WIN32_FIND_DATAA fd;
        HANDLE h;

        snprintf(dir, sizeof(dir), "%s/%s", data, sub);
        snprintf(path, sizeof(path), "%s\\*.MOO.gz", dir);
        h = FindFirstFileA(path, &fd);
        if (h == INVALID_HANDLE_VALUE) {
                printf("cannot open %s\n", dir);
                return -1;
        }
        do
                names[count++] = strdup(fd.cFileName);
        while (count < 1024 && FindNextFileA(h, &fd));
        FindClose(h);
#else
        struct dirent *e;
        DIR *d;

        snprintf(dir, sizeof(dir), "%s/%s", data, sub);
        d = opendir(dir);
        if (!d) {
                printf("cannot open %s\n", dir);
                return -1;
        }
        while ((e = readdir(d)) && count < 1024) {
                size_t n = strlen(e->d_name);
                if (n > 7 && !strcmp(e->d_name + n - 7, ".MOO.gz"))
                        names[count++] = strdup(e->d_name);
        }
        closedir(d);
#endif
        qsort(names, count, sizeof(names[0]), name_compare);
        for (c = 0; c < count; c++) {
                snprintf(label, sizeof(label), "%s/%.*s", sub, (int)(strlen(names[c]) - 7), names[c]);
                snprintf(path, sizeof(path), "%s/%s", dir, names[c]);
                if (!only || !strncmp(label, only, strlen(only)))
                        run(path, label);
                free(names[c]);
        }
        return count;
}

/* ---- Known failures ---- */

typedef struct known_t {
        char label[64];
        uint32_t index;
        int either; /* "N?": it passes on some hosts */
} known_t;

static known_t *known;
static int known_count;
uint64_t known_failed;
int known_list_failures;

int known_load(const char *path, const char *on) {
        FILE *f = fopen(path, "r");
        static char line[65536];
        static int size;

        if (!f) {
                fprintf(stderr, "cannot open %s\n", path);
                return -1;
        }
        known_count = 0;
        while (fgets(line, sizeof(line), f)) {
                char *label, *word, *at;

                if ((at = strchr(line, '#')))
                        *at = 0;
                label = strtok(line, " \r\n");
                if (!label)
                        continue;
                if ((at = strchr(label, '@'))) {
                        *at = 0;
                        if (strcmp(at + 1, on))
                                continue;
                }
                while ((word = strtok(NULL, " \r\n"))) {
                        if (known_count == size) {
                                size = size ? size * 2 : 256;
                                known = realloc(known, size * sizeof(known_t));
                        }
                        snprintf(known[known_count].label, sizeof(known[0].label), "%s", label);
                        known[known_count].either = strchr(word, '?') != NULL;
                        known[known_count++].index = strtoul(word, NULL, 10);
                }
        }
        fclose(f);
        return 0;
}

int known_result(const char *label, uint32_t index, int passed) {
        int c, listed = 0;

        for (c = 0; c < known_count && !listed; c++)
                listed = known[c].index == index && !strcmp(known[c].label, label);
        if (listed && passed && known[c - 1].either)
                return 1;
        if (!passed && known_list_failures)
                printf("FAILED %s %u\n", label, index);
        if (!passed && listed)
                known_failed++;
        if (passed && listed)
                printf("%s test %u passes, but it is in the list of known failures\n", label, index);
        return passed != listed;
}
