/*
  What the card tests give C plugins (src/cplugin): the part of MetaPC's list
  (c-exports.h) that the card plugins use, linked to the test's stand-ins
  (test_card.c) and to the real port tables (src/io.c), as
  tests/chipset/test_cexports.c does for the chipsets.

  Every name here must be in c-exports.h, with the same kind: the enum below
  is built from that list, and an entry it does not have does not compile.
  A plugin that uses a name of MetaPC's missing here fails to link in the
  test (TinyCC names it with -v): add it here, and to c-exports.h if it is
  not there either.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "io.h"
#include "sound.h"

#include "c-exports-table.h"

/*One enumerator per entry of MetaPC's list, by kind.*/
enum {
#define C_PLUGIN_FUNC(n) listed_func_##n,
#define C_PLUGIN_FUNC_AS(n, host) listed_func_##n,
#define C_PLUGIN_DATA(n) listed_data_##n,
#define C_PLUGIN_DATA_AS(n, host) listed_data_##n,
#define C_PLUGIN_TABLE(n) listed_table_##n,
#define C_PLUGIN_TABLE_PTR(n) listed_data_##n,
#include "c-exports.h"
#undef C_PLUGIN_FUNC
#undef C_PLUGIN_FUNC_AS
#undef C_PLUGIN_DATA
#undef C_PLUGIN_DATA_AS
#undef C_PLUGIN_TABLE
#undef C_PLUGIN_TABLE_PTR
        listed_end
};

/*The names given to the plugins: F a function, D a variable, FA a function
  under another name.*/
#define TEST_EXPORTS                                                                                                             \
        F(malloc) F(calloc) F(realloc) F(free) F(memset) F(memcpy) F(memmove) F(memcmp) F(strlen) F(strcmp) F(snprintf)          \
        F(pclog) F(fatal)                                                                                                        \
        FA(io_sethandler, c_export_io_sethandler) F(io_removehandler)                                                            \
        F(sound_add_handler) D(sound_pos_global)

/*Each name is in MetaPC's list, with the same kind.*/
#define F(n) enum { checked_func_##n = listed_func_##n };
#define D(n) enum { checked_data_##n = listed_data_##n };
#define FA(n, host) enum { checked_func_##n = listed_func_##n };
TEST_EXPORTS
#undef F
#undef D
#undef FA

/*None of them is one of a CPU's (cpu_ctx.h).*/
const c_export_t c_exports[] = {
#define F(n) {#n, (void *)&n, C_EXPORT_FUNC, NULL},
#define D(n) {#n, (void *)&n, C_EXPORT_DATA, NULL},
#define FA(n, host) {#n, (void *)&host, C_EXPORT_FUNC, NULL},
        TEST_EXPORTS
#undef F
#undef D
#undef FA
        {NULL, NULL, 0}};
