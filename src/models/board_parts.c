/*Chips of a board that a machine can swap for another one (see board_parts.h).*/

#include <stdio.h>
#include <string.h>
#include "ibm.h"
#include "model.h"
#include "board_parts.h"

#define MAX_PARTS 4

typedef struct board_parts_t {
        const char *model;
        board_part_t parts[BOARD_PART_KINDS][MAX_PARTS + 1];
} board_parts_t;

static const board_parts_t board_parts[] = {
        {"fic_va503p",
         {{{"w83877tf", "Winbond W83877TF"}, {"fdc37c669", "SMSC FDC37C669"}, {NULL, NULL}},
          {{"sst39sf010", "SST 39SF010"}, {"at29c010a", "Atmel AT29C010A"}, {NULL, NULL}}}},
};

char board_part_chosen[BOARD_PART_KINDS][32];

static const board_parts_t *find_board(const char *model_internal_name) {
        size_t c;

        if (!model_internal_name)
                return NULL;
        for (c = 0; c < sizeof(board_parts) / sizeof(board_parts[0]); c++)
                if (!strcmp(board_parts[c].model, model_internal_name))
                        return &board_parts[c];
        return NULL;
}

int board_part_count(const char *model_internal_name, int kind) {
        const board_parts_t *b = find_board(model_internal_name);
        int n = 0;

        if (!b || kind < 0 || kind >= BOARD_PART_KINDS)
                return 0;
        while (n < MAX_PARTS && b->parts[kind][n].internal_name)
                n++;
        return n > 1 ? n : 0;
}

const board_part_t *board_part_get(const char *model_internal_name, int kind, int index) {
        if (index < 0 || index >= board_part_count(model_internal_name, kind))
                return NULL;
        return &find_board(model_internal_name)->parts[kind][index];
}

int board_part_find(const char *model_internal_name, int kind, const char *internal_name) {
        int c;

        for (c = 0; c < board_part_count(model_internal_name, kind); c++)
                if (internal_name && !strcmp(board_part_get(model_internal_name, kind, c)->internal_name, internal_name))
                        return c;
        return 0;
}

void board_part_set(int kind, const char *internal_name) {
        if (kind >= 0 && kind < BOARD_PART_KINDS)
                snprintf(board_part_chosen[kind], sizeof(board_part_chosen[kind]), "%s", internal_name ? internal_name : "");
}

const char *board_part_config_key(int kind) { return kind == BOARD_PART_SUPERIO ? "board_superio" : "board_flash"; }

const char *board_part_current(int kind) {
        const char *m = model_get_internal_name();
        const board_part_t *p = board_part_get(m, kind, board_part_find(m, kind, board_part_chosen[kind]));

        return p ? p->internal_name : "";
}

void board_parts_check() {
        const char *m = model_get_internal_name();
        int kind, c;

        for (kind = 0; kind < BOARD_PART_KINDS; kind++) {
                const char *chosen = board_part_chosen[kind];
                int found = !chosen[0];

                for (c = 0; c < board_part_count(m, kind); c++)
                        if (!strcmp(board_part_get(m, kind, c)->internal_name, chosen))
                                found = 1;
                if (!found)
                        pclog("%s = %s in the configuration: the board %s cannot have that chip here, it runs with its own\n",
                              board_part_config_key(kind), chosen, m);
        }
}
