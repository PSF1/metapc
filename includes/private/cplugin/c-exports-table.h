#ifndef _C_EXPORTS_TABLE_H_
#define _C_EXPORTS_TABLE_H_

/*The table built from c-exports.h (c-exports.c), for the loader.*/

enum {
        C_EXPORT_FUNC,     /*a function: the address is the function*/
        C_EXPORT_DATA,     /*a variable: the address is the variable's*/
        C_EXPORT_TABLE,    /*an opcode table: the address is the table*/
        C_EXPORT_TABLE_PTR /*a variable that points at an opcode table*/
};

struct cpu_ctx_t;

typedef struct c_export_t {
        const char *name;
        void *addr;
        int kind;
        /*A variable (C_EXPORT_DATA, C_EXPORT_TABLE_PTR) may be one of each CPU (cpu_ctx.h): the
          address of the given CPU's, which a plugin compiled for that CPU uses. NULL: addr, for
          every CPU.*/
        void *(*cpu_addr)(struct cpu_ctx_t *ctx);
} c_export_t;

/*Ends with an entry whose name is NULL.*/
extern const c_export_t c_exports[];

#if defined(_WIN32)
/*fesetround() for plugins, which pass it the rounding modes of TinyCC's
  fenv.h (c-plugins.c).*/
int c_export_fesetround(int mode);
#endif

#include <stdint.h>

/*io_sethandler() for plugins (c-plugins.c): the handlers a chipset plugin
  sets while it starts are taken out again if the start fails.*/
void c_export_io_sethandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv),
                            uint16_t (*inw)(uint16_t addr, void *priv), uint32_t (*inl)(uint16_t addr, void *priv),
                            void (*outb)(uint16_t addr, uint8_t val, void *priv),
                            void (*outw)(uint16_t addr, uint16_t val, void *priv),
                            void (*outl)(uint16_t addr, uint32_t val, void *priv), void *priv);

#endif /* _C_EXPORTS_TABLE_H_ */
