/*
  What the runners of SingleStepTests files (the MOO format,
  https://github.com/dbalsom/moo) share: reading the files, and the lists of
  the tests known to fail. See README.md.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef _MOO_H_
#define _MOO_H_

#include <stddef.h>
#include <stdint.h>

typedef struct buf_t {
        uint8_t *p;
        size_t len;
} buf_t;

int read_gz(const char *path, buf_t *b);

static inline uint32_t u32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline uint16_t u16(const uint8_t *p) { return p[0] | (p[1] << 8); }

/* Find the chunk "type" in [p, end): its payload and length, or NULL. */
const uint8_t *find_chunk(const uint8_t *p, const uint8_t *end, const char *type, uint32_t *len);

/* Call run(path, label) for each *.MOO.gz of data/sub, in order of name. The
   label is "sub/NAME"; only, if given, is how the labels to run start.
   Returns the number of files run, or -1 if there is no such directory. */
int moo_run_dir(const char *data, const char *sub, const char *only, void (*run)(const char *path, const char *label));

/* The tests known to fail, from a file with lines "LABEL INDEX INDEX..." (the
   index a test has in its suite). A # starts a comment: why they fail.
   "LABEL@NAME" is only read when on is NAME (a core or a CPU). Replaces the
   list read before. */
int known_load(const char *path, const char *on);
/* Count the result of a test. Returns 1 if it is as expected: it passes, or
   fails and is listed. A listed test that passes is an error too: the list
   is wrong. */
int known_result(const char *label, uint32_t index, int passed);
/* The listed tests that failed so far */
extern uint64_t known_failed;
/* Print each failure as a line for the list */
extern int known_list_failures;

#endif /* _MOO_H_ */
