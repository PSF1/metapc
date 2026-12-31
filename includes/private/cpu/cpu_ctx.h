#ifndef _CPU_CTX_H_
#define _CPU_CTX_H_

/*What belongs to one CPU of the machine (MetaPC, Copyright 2026 Pedro A. Pelaez, GPL v2).

  A board with more than one CPU (cpu/smp.c) has one cpu_ctx_t for each, at a fixed address in
  cpu_ctxs[]: its registers and the rest of its state, its TLB (the lookup tables), and its
  translated code (the dynarec's code cache, and its own record of which pages hold code). The
  C code of the CPU core reaches the CPU it runs through cpu_cur, one for each host thread
  (cpu_ctx_time.h): the names it has always used (cpu_state, cr3, readlookup2, codeblock, ...)
  are macros for the fields of *cpu_cur. To run another CPU, a thread points cpu_cur at that CPU
  (cpu_cur_set()); nothing is copied. A function that has to work on a given CPU (all of them,
  for a flush) points cpu_cur at it for a while. A field that has a macro is never named through
  another pointer (cpu_ctxs[1].pages): the macro would take its place.

  Code the dynarec generates holds the addresses of the CPU it was translated for, which is
  why each CPU has its own code cache. A C plugin that runs the CPU (src/cplugin) is compiled
  once for each CPU, its variables pointing at that CPU's fields.

  The plugin SDK sees none of this: under METAPC_C_PLUGIN the headers declare these as the
  plain variables they are to a plugin.*/

#ifndef METAPC_C_PLUGIN

#include <stdint.h>
#include "cpu_ctx_time.h"

#define CPU_CTX_MAX 2

struct page_t;
struct codeblock_t;
struct mem_block_t;

/*The opcode tables the CPU runs (cpu_set(); a C plugin points them at its own copies)*/
typedef int (*cpu_ctx_opfn_t)(uint32_t fetchdat);
#define CPU_CTX_OPCODE_TABLES(X) \
        X(x86_dynarec_opcodes) \
        X(x86_dynarec_opcodes_0f) \
        X(x86_dynarec_opcodes_d8_a16) \
        X(x86_dynarec_opcodes_d8_a32) \
        X(x86_dynarec_opcodes_d9_a16) \
        X(x86_dynarec_opcodes_d9_a32) \
        X(x86_dynarec_opcodes_da_a16) \
        X(x86_dynarec_opcodes_da_a32) \
        X(x86_dynarec_opcodes_db_a16) \
        X(x86_dynarec_opcodes_db_a32) \
        X(x86_dynarec_opcodes_dc_a16) \
        X(x86_dynarec_opcodes_dc_a32) \
        X(x86_dynarec_opcodes_dd_a16) \
        X(x86_dynarec_opcodes_dd_a32) \
        X(x86_dynarec_opcodes_de_a16) \
        X(x86_dynarec_opcodes_de_a32) \
        X(x86_dynarec_opcodes_df_a16) \
        X(x86_dynarec_opcodes_df_a32) \
        X(x86_dynarec_opcodes_REPE) \
        X(x86_dynarec_opcodes_REPNE) \
        X(x86_dynarec_opcodes_3DNOW) \
        X(x86_opcodes) \
        X(x86_opcodes_0f) \
        X(x86_opcodes_d8_a16) \
        X(x86_opcodes_d8_a32) \
        X(x86_opcodes_d9_a16) \
        X(x86_opcodes_d9_a32) \
        X(x86_opcodes_da_a16) \
        X(x86_opcodes_da_a32) \
        X(x86_opcodes_db_a16) \
        X(x86_opcodes_db_a32) \
        X(x86_opcodes_dc_a16) \
        X(x86_opcodes_dc_a32) \
        X(x86_opcodes_dd_a16) \
        X(x86_opcodes_dd_a32) \
        X(x86_opcodes_de_a16) \
        X(x86_opcodes_de_a32) \
        X(x86_opcodes_df_a16) \
        X(x86_opcodes_df_a32) \
        X(x86_opcodes_REPE) \
        X(x86_opcodes_REPNE) \
        X(x86_opcodes_3DNOW)

typedef struct cpu_ctx_t {
        cpu_ctx_time_t time; /*first: timer.h reaches it without the rest (cpu_ctx_time.h)*/
        cpu_state_t state;

        int index; /*0 for the first CPU (the bootstrap processor)*/

        uint32_t cr2, cr3, cr4;
        uint32_t dr[8];
        x86seg gdt, ldt, idt, tr;
        uint16_t sysenter_cs;
        uint32_t sysenter_eip, sysenter_esp;
        uint16_t cpu_cur_status;
        uint32_t use32;
        int stack32;
        int nmi_enable;
        int trap;
        int cgate16, cgate32, intgatesize;
        int oldcpl;
        uint32_t oldss;
        uint32_t abrt_error;
        int x86_was_reset;
        uint32_t x87_pc_off, x87_op_off;
        uint16_t x87_pc_seg, x87_op_seg;
        int cpu_cache_int_enabled;
        int cpu_halted; /*set by HLT while it waits; cpu_halted_pc is where the HLT is*/
        uint32_t cpu_halted_pc;

        /*The instruction being run: its memory operand, how it is taken, and its block (x86.h,
          codegen.h)*/
        uint32_t easeg;
        uint32_t *eal_r, *eal_w;
        int optype;
        int cpl_override;
        int fpucount;
        uint32_t mem_logical_addr;
        int cpu_block_end, cpu_end_block_after_ins;
        int codegen_in_recompile, codegen_block_cycles;
        uint32_t recomp_page;
        /*The recompiler's statistics (the status bar's, summed over the CPUs once a second): per
          CPU, as a counter two CPUs' threads increment would bounce between their caches*/
        int cpu_recomp_blocks, cpu_recomp_full_ins, cpu_new_blocks, cpu_recomp_flushes, cpu_recomp_evicted, cpu_recomp_reuse,
                cpu_recomp_removed;
        int insc; /*instructions run by the interpreter (the status bar's MIPS)*/

        /*Memory timings, which follow the CPU's cache (CR0.CD, cpu_update_waitstates())*/
        int cpu_cycles_read, cpu_cycles_read_l, cpu_cycles_write, cpu_cycles_write_l;
        int cpu_prefetch_cycles, cpu_prefetch_width, cpu_mem_prefetch_cycles, cpu_rom_prefetch_cycles;

        /*The 16-bit addressing modes, pointing at this CPU's registers (makemod1table())*/
        uint16_t *mod1add[2][8];
        uint32_t *mod1seg[8];

        /*The TLB (mem.c)*/
        int readlookup[256], readlookupp[256];
        uintptr_t *readlookup2;
        int readlnext;
        int writelookup[256], writelookupp[256];
        uintptr_t *writelookup2;
        int writelnext;
        struct page_t **page_lookup;
        int mmu_perm;
        uint32_t pccache;
        uint8_t *pccache2;
        uint32_t get_phys_virt, get_phys_phys;

        /*Translated code: the pages, as this CPU's code cache sees them (mem.c), and the code
          cache (codegen)*/
        struct page_t *pages;
        uint64_t *byte_dirty_mask, *byte_code_present_mask; /*what the pages' masks point into (mem.c)*/
        uint32_t purgable_page_list_head;
        int purgeable_page_count;
        int codegen_flat_ds, codegen_flat_ss;
        struct codeblock_t *codeblock;
        uint16_t *codeblock_hash;
        uint16_t block_free_list;
        uint16_t block_dirty_list_head, block_dirty_list_tail;
        int dirty_list_size;
        struct mem_block_t *mem_blocks;
        uint32_t mem_block_free_list;
        uint8_t *mem_block_alloc;
        void *ireg_table; /*the dynarec's ireg_data (codegen_reg.c)*/
        void *codegen_mem_load_byte, *codegen_mem_load_word, *codegen_mem_load_long, *codegen_mem_load_quad;
        void *codegen_mem_load_single, *codegen_mem_load_double;
        void *codegen_mem_store_byte, *codegen_mem_store_word, *codegen_mem_store_long, *codegen_mem_store_quad;
        void *codegen_mem_store_single, *codegen_mem_store_double;
        void *codegen_fp_round; /*arm32*/
        void *codegen_gpf_rout, *codegen_exit_rout, *codegen_enter_rout;
        void *codegen_flags_rout[8]; /*FLAGS_ROUT_* (codegen_backend.h)*/
        int codegen_ready; /*codegen_init() ran for this CPU*/
        int tlb_flush_pending; /*another CPU's thread asked for a flush of the TLB (mem.c)*/

        struct {
#define CPU_CTX_TABLE_FIELD(n) cpu_ctx_opfn_t *n;
                CPU_CTX_OPCODE_TABLES(CPU_CTX_TABLE_FIELD)
#undef CPU_CTX_TABLE_FIELD
        } ops;
} cpu_ctx_t;

extern cpu_ctx_t cpu_ctxs[CPU_CTX_MAX];

/*A CPU's pages, for code that looks at every CPU's (the macro below hides the field)*/
static inline struct page_t *cpu_ctx_pages(cpu_ctx_t *ctx) { return ctx->pages; }

#define cpu_state (cpu_cur->state)
#define cr2 (cpu_cur->cr2)
#define cr3 (cpu_cur->cr3)
#define cr4 (cpu_cur->cr4)
#define dr (cpu_cur->dr)
#define gdt (cpu_cur->gdt)
#define ldt (cpu_cur->ldt)
#define idt (cpu_cur->idt)
#define tr (cpu_cur->tr)
#define sysenter_cs (cpu_cur->sysenter_cs)
#define sysenter_eip (cpu_cur->sysenter_eip)
#define sysenter_esp (cpu_cur->sysenter_esp)
#define cpu_cur_status (cpu_cur->cpu_cur_status)
#define use32 (cpu_cur->use32)
#define stack32 (cpu_cur->stack32)
#define nmi_enable (cpu_cur->nmi_enable)
#define trap (cpu_cur->trap)
#define cgate16 (cpu_cur->cgate16)
#define cgate32 (cpu_cur->cgate32)
#define intgatesize (cpu_cur->intgatesize)
#define oldcpl (cpu_cur->oldcpl)
#define oldss (cpu_cur->oldss)
#define abrt_error (cpu_cur->abrt_error)
#define x86_was_reset (cpu_cur->x86_was_reset)
#define x87_pc_off (cpu_cur->x87_pc_off)
#define x87_op_off (cpu_cur->x87_op_off)
#define x87_pc_seg (cpu_cur->x87_pc_seg)
#define x87_op_seg (cpu_cur->x87_op_seg)
#define cpu_cache_int_enabled (cpu_cur->cpu_cache_int_enabled)
#define cpu_halted (cpu_cur->cpu_halted)
#define cpu_halted_pc (cpu_cur->cpu_halted_pc)
#define easeg (cpu_cur->easeg)
#define eal_r (cpu_cur->eal_r)
#define eal_w (cpu_cur->eal_w)
#define optype (cpu_cur->optype)
#define cpl_override (cpu_cur->cpl_override)
#define fpucount (cpu_cur->fpucount)
#define mem_logical_addr (cpu_cur->mem_logical_addr)
#define cpu_block_end (cpu_cur->cpu_block_end)
#define cpu_end_block_after_ins (cpu_cur->cpu_end_block_after_ins)
#define codegen_in_recompile (cpu_cur->codegen_in_recompile)
#define codegen_block_cycles (cpu_cur->codegen_block_cycles)
#define recomp_page (cpu_cur->recomp_page)
#define cpu_recomp_blocks (cpu_cur->cpu_recomp_blocks)
#define cpu_recomp_full_ins (cpu_cur->cpu_recomp_full_ins)
#define cpu_new_blocks (cpu_cur->cpu_new_blocks)
#define cpu_recomp_flushes (cpu_cur->cpu_recomp_flushes)
#define cpu_recomp_evicted (cpu_cur->cpu_recomp_evicted)
#define cpu_recomp_reuse (cpu_cur->cpu_recomp_reuse)
#define cpu_recomp_removed (cpu_cur->cpu_recomp_removed)
#define insc (cpu_cur->insc)
#define cpu_cycles_read (cpu_cur->cpu_cycles_read)
#define cpu_cycles_read_l (cpu_cur->cpu_cycles_read_l)
#define cpu_cycles_write (cpu_cur->cpu_cycles_write)
#define cpu_cycles_write_l (cpu_cur->cpu_cycles_write_l)
#define cpu_prefetch_cycles (cpu_cur->cpu_prefetch_cycles)
#define cpu_prefetch_width (cpu_cur->cpu_prefetch_width)
#define cpu_mem_prefetch_cycles (cpu_cur->cpu_mem_prefetch_cycles)
#define cpu_rom_prefetch_cycles (cpu_cur->cpu_rom_prefetch_cycles)
#define mod1add (cpu_cur->mod1add)
#define mod1seg (cpu_cur->mod1seg)
#define readlookup (cpu_cur->readlookup)
#define readlookupp (cpu_cur->readlookupp)
#define readlookup2 (cpu_cur->readlookup2)
#define readlnext (cpu_cur->readlnext)
#define writelookup (cpu_cur->writelookup)
#define writelookupp (cpu_cur->writelookupp)
#define writelookup2 (cpu_cur->writelookup2)
#define writelnext (cpu_cur->writelnext)
#define page_lookup (cpu_cur->page_lookup)
#define mmu_perm (cpu_cur->mmu_perm)
#define pccache (cpu_cur->pccache)
#define pccache2 (cpu_cur->pccache2)
#define get_phys_virt (cpu_cur->get_phys_virt)
#define get_phys_phys (cpu_cur->get_phys_phys)
#define pages (cpu_cur->pages)
#define purgable_page_list_head (cpu_cur->purgable_page_list_head)
#define purgeable_page_count (cpu_cur->purgeable_page_count)
#define codegen_flat_ds (cpu_cur->codegen_flat_ds)
#define codegen_flat_ss (cpu_cur->codegen_flat_ss)
#define codeblock (cpu_cur->codeblock)
#define codeblock_hash (cpu_cur->codeblock_hash)
#define codegen_mem_load_byte (cpu_cur->codegen_mem_load_byte)
#define codegen_mem_load_word (cpu_cur->codegen_mem_load_word)
#define codegen_mem_load_long (cpu_cur->codegen_mem_load_long)
#define codegen_mem_load_quad (cpu_cur->codegen_mem_load_quad)
#define codegen_mem_load_single (cpu_cur->codegen_mem_load_single)
#define codegen_mem_load_double (cpu_cur->codegen_mem_load_double)
#define codegen_mem_store_byte (cpu_cur->codegen_mem_store_byte)
#define codegen_mem_store_word (cpu_cur->codegen_mem_store_word)
#define codegen_mem_store_long (cpu_cur->codegen_mem_store_long)
#define codegen_mem_store_quad (cpu_cur->codegen_mem_store_quad)
#define codegen_mem_store_single (cpu_cur->codegen_mem_store_single)
#define codegen_mem_store_double (cpu_cur->codegen_mem_store_double)
#define codegen_fp_round (cpu_cur->codegen_fp_round)
#define codegen_gpf_rout (cpu_cur->codegen_gpf_rout)
#define codegen_exit_rout (cpu_cur->codegen_exit_rout)
#define codegen_enter_rout (cpu_cur->codegen_enter_rout)
#define codegen_flags_rout (cpu_cur->codegen_flags_rout)

#define x86_dynarec_opcodes (cpu_cur->ops.x86_dynarec_opcodes)
#define x86_dynarec_opcodes_0f (cpu_cur->ops.x86_dynarec_opcodes_0f)
#define x86_dynarec_opcodes_d8_a16 (cpu_cur->ops.x86_dynarec_opcodes_d8_a16)
#define x86_dynarec_opcodes_d8_a32 (cpu_cur->ops.x86_dynarec_opcodes_d8_a32)
#define x86_dynarec_opcodes_d9_a16 (cpu_cur->ops.x86_dynarec_opcodes_d9_a16)
#define x86_dynarec_opcodes_d9_a32 (cpu_cur->ops.x86_dynarec_opcodes_d9_a32)
#define x86_dynarec_opcodes_da_a16 (cpu_cur->ops.x86_dynarec_opcodes_da_a16)
#define x86_dynarec_opcodes_da_a32 (cpu_cur->ops.x86_dynarec_opcodes_da_a32)
#define x86_dynarec_opcodes_db_a16 (cpu_cur->ops.x86_dynarec_opcodes_db_a16)
#define x86_dynarec_opcodes_db_a32 (cpu_cur->ops.x86_dynarec_opcodes_db_a32)
#define x86_dynarec_opcodes_dc_a16 (cpu_cur->ops.x86_dynarec_opcodes_dc_a16)
#define x86_dynarec_opcodes_dc_a32 (cpu_cur->ops.x86_dynarec_opcodes_dc_a32)
#define x86_dynarec_opcodes_dd_a16 (cpu_cur->ops.x86_dynarec_opcodes_dd_a16)
#define x86_dynarec_opcodes_dd_a32 (cpu_cur->ops.x86_dynarec_opcodes_dd_a32)
#define x86_dynarec_opcodes_de_a16 (cpu_cur->ops.x86_dynarec_opcodes_de_a16)
#define x86_dynarec_opcodes_de_a32 (cpu_cur->ops.x86_dynarec_opcodes_de_a32)
#define x86_dynarec_opcodes_df_a16 (cpu_cur->ops.x86_dynarec_opcodes_df_a16)
#define x86_dynarec_opcodes_df_a32 (cpu_cur->ops.x86_dynarec_opcodes_df_a32)
#define x86_dynarec_opcodes_REPE (cpu_cur->ops.x86_dynarec_opcodes_REPE)
#define x86_dynarec_opcodes_REPNE (cpu_cur->ops.x86_dynarec_opcodes_REPNE)
#define x86_dynarec_opcodes_3DNOW (cpu_cur->ops.x86_dynarec_opcodes_3DNOW)
#define x86_opcodes (cpu_cur->ops.x86_opcodes)
#define x86_opcodes_0f (cpu_cur->ops.x86_opcodes_0f)
#define x86_opcodes_d8_a16 (cpu_cur->ops.x86_opcodes_d8_a16)
#define x86_opcodes_d8_a32 (cpu_cur->ops.x86_opcodes_d8_a32)
#define x86_opcodes_d9_a16 (cpu_cur->ops.x86_opcodes_d9_a16)
#define x86_opcodes_d9_a32 (cpu_cur->ops.x86_opcodes_d9_a32)
#define x86_opcodes_da_a16 (cpu_cur->ops.x86_opcodes_da_a16)
#define x86_opcodes_da_a32 (cpu_cur->ops.x86_opcodes_da_a32)
#define x86_opcodes_db_a16 (cpu_cur->ops.x86_opcodes_db_a16)
#define x86_opcodes_db_a32 (cpu_cur->ops.x86_opcodes_db_a32)
#define x86_opcodes_dc_a16 (cpu_cur->ops.x86_opcodes_dc_a16)
#define x86_opcodes_dc_a32 (cpu_cur->ops.x86_opcodes_dc_a32)
#define x86_opcodes_dd_a16 (cpu_cur->ops.x86_opcodes_dd_a16)
#define x86_opcodes_dd_a32 (cpu_cur->ops.x86_opcodes_dd_a32)
#define x86_opcodes_de_a16 (cpu_cur->ops.x86_opcodes_de_a16)
#define x86_opcodes_de_a32 (cpu_cur->ops.x86_opcodes_de_a32)
#define x86_opcodes_df_a16 (cpu_cur->ops.x86_opcodes_df_a16)
#define x86_opcodes_df_a32 (cpu_cur->ops.x86_opcodes_df_a32)
#define x86_opcodes_REPE (cpu_cur->ops.x86_opcodes_REPE)
#define x86_opcodes_REPNE (cpu_cur->ops.x86_opcodes_REPNE)
#define x86_opcodes_3DNOW (cpu_cur->ops.x86_opcodes_3DNOW)

/*The CPU this thread runs (0 = the bootstrap processor), and whether it is the second one of a
  dual-processor pair.*/
#define smp_cpu (cpu_cur->index)
#define cpu_is_dual_processor (cpu_cur->index != 0)

#endif /* METAPC_C_PLUGIN */

#endif /* _CPU_CTX_H_ */
