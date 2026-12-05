#ifndef _C_EXPORTS_TABLE_H_
#define _C_EXPORTS_TABLE_H_

/*The table built from c-exports.h (c-exports.c), for the loader.*/

enum {
        C_EXPORT_FUNC,     /*a function: the address is the function*/
        C_EXPORT_DATA,     /*a variable: the address is the variable's*/
        C_EXPORT_TABLE,    /*an opcode table: the address is the table*/
        C_EXPORT_TABLE_PTR /*a variable that points at an opcode table*/
};

typedef struct c_export_t {
        const char *name;
        void *addr;
        int kind;
} c_export_t;

/*Ends with an entry whose name is NULL.*/
extern const c_export_t c_exports[];

#if defined(_WIN32)
/*fesetround() for plugins, which pass it the rounding modes of TinyCC's
  fenv.h (c-plugins.c).*/
int c_export_fesetround(int mode);
#endif

#endif /* _C_EXPORTS_TABLE_H_ */
