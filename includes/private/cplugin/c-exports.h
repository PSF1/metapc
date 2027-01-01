/*
  What MetaPC gives C plugins: the functions and variables of the emulator a
  plugin can use by name, as declared in MetaPC's headers. A plugin is
  compiled against those headers (the plugin SDK, plugins/c/include), so it
  calls these functions and reads and writes these variables exactly as
  MetaPC's own C code does.

  This file is an X-macro list, included by c-exports.c. The entries:

    C_PLUGIN_FUNC(name)   a function
    C_PLUGIN_FUNC_AS(name, host)  a function the plugin calls by name, which
                          is MetaPC's function host
    C_PLUGIN_DATA(name)   a variable
    C_PLUGIN_DATA_AS(name, host)  a variable the plugin reaches by name,
                          which is MetaPC's variable host (for a variable
                          whose own name a plugin cannot take, see below)
    C_PLUGIN_TABLE(name)  an opcode table a plugin may have a copy of: when a
                          plugin defines a table of the same name, the table
                          pointers (C_PLUGIN_TABLE_PTR) that point at MetaPC's
                          table point at the plugin's while the plugin runs
    C_PLUGIN_TABLE_PTR(name)  a variable that points at one of the tables
                          (also a variable, as C_PLUGIN_DATA)

  A plugin must not define what is listed here: it is MetaPC's. Anything not
  listed, the plugin defines itself (TinyCC fails to link it otherwise), and
  that copy is the plugin's own.

  A variable here must not share its name with a field, local or parameter
  anywhere in a plugin or in the headers a plugin includes: the plugin
  reaches the variable through a macro of the same name (see c-plugins.c).
  That is why ins, rmdat and tempc are not listed as such (ins is, as
  metapc_ins).

  Add to the list when a plugin needs more; never take an entry out or change
  its meaning without changing C_PLUGIN_API_VERSION (c-plugins.h).
*/

/* ---- The C library and the C runtime (MetaPC's own, so memory a plugin
   allocates can be freed by MetaPC and the other way round) ---- */
C_PLUGIN_FUNC(malloc)
C_PLUGIN_FUNC(calloc)
C_PLUGIN_FUNC(realloc)
C_PLUGIN_FUNC(free)
C_PLUGIN_FUNC(memset)
C_PLUGIN_FUNC(memcpy)
C_PLUGIN_FUNC(memmove)
C_PLUGIN_FUNC(memcmp)
C_PLUGIN_FUNC(strlen)
C_PLUGIN_FUNC(strcmp)
C_PLUGIN_FUNC(strncmp)
C_PLUGIN_FUNC(strcpy)
C_PLUGIN_FUNC(strncpy)
C_PLUGIN_FUNC(snprintf)
C_PLUGIN_FUNC(vsnprintf)
C_PLUGIN_FUNC(rand)
C_PLUGIN_FUNC(srand)
C_PLUGIN_FUNC(getenv)
C_PLUGIN_FUNC(atoi)
C_PLUGIN_FUNC(qsort)
C_PLUGIN_FUNC(atan2)
C_PLUGIN_FUNC(ceil)
C_PLUGIN_FUNC(cos)
C_PLUGIN_FUNC(floor)
C_PLUGIN_FUNC(fmod)
C_PLUGIN_FUNC(log)
C_PLUGIN_FUNC(pow)
C_PLUGIN_FUNC(sin)
C_PLUGIN_FUNC(sqrt)
C_PLUGIN_FUNC(tan)
C_PLUGIN_FUNC(fabs)
#if defined(_WIN32)
/* TinyCC's fenv.h on Windows gives the rounding modes as x87 control word
   bits (FE_UPWARD 0x800); MetaPC's C library (UCRT) has values of its own. */
C_PLUGIN_FUNC_AS(fesetround, c_export_fesetround)
#else
C_PLUGIN_FUNC(fesetround)
#endif
#if !defined(_WIN32)
/* Executable memory for a dynamic recompiler (VirtualAlloc on Windows comes
   from TinyCC's kernel32.def) */
C_PLUGIN_FUNC(mmap)
C_PLUGIN_FUNC(munmap)
C_PLUGIN_FUNC(mprotect)
C_PLUGIN_FUNC(sysconf)
#endif
#if defined(__APPLE__) && defined(__aarch64__)
C_PLUGIN_FUNC(pthread_jit_write_protect_np)
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
/* Making code just written visible to the processor: gcc and clang build it
   in (__builtin___clear_cache), TinyCC's run-time library has it on Linux
   only. C_PLUGIN_FUNC_AS(name, host): the plugin calls name, MetaPC's
   function host runs. */
C_PLUGIN_FUNC_AS(__clear_cache, c_export_clear_cache)
#endif

/* ---- Logging and errors ---- */
C_PLUGIN_FUNC(pclog)
C_PLUGIN_FUNC(fatal)

/* ---- Memory ---- */
C_PLUGIN_FUNC(addreadlookup)
C_PLUGIN_FUNC(flushmmucache)
C_PLUGIN_FUNC(flushmmucache_cr3)
C_PLUGIN_FUNC(getpccache)
C_PLUGIN_FUNC(mem_addr_is_ram)
C_PLUGIN_FUNC(mem_flush_write_page)
C_PLUGIN_FUNC(mem_locked_ram)
C_PLUGIN_FUNC(mem_locked_ram_written)
C_PLUGIN_FUNC(mem_reset_page_blocks)
C_PLUGIN_FUNC(mmu_invalidate)
C_PLUGIN_FUNC(mmutranslate_noabrt)
C_PLUGIN_FUNC(mmutranslatereal)
C_PLUGIN_FUNC(page_add_to_evict_list)
C_PLUGIN_FUNC(page_remove_from_evict_list)
C_PLUGIN_FUNC(readmembl)
C_PLUGIN_FUNC(readmemwl)
C_PLUGIN_FUNC(readmemll)
C_PLUGIN_FUNC(readmemql)
C_PLUGIN_FUNC(writemembl)
C_PLUGIN_FUNC(writememwl)
C_PLUGIN_FUNC(writememll)
C_PLUGIN_FUNC(writememql)
C_PLUGIN_DATA(get_phys_phys)
C_PLUGIN_DATA(get_phys_virt)
C_PLUGIN_DATA(mem_size)
C_PLUGIN_DATA(mmu_perm)
C_PLUGIN_DATA(pages)
C_PLUGIN_DATA(pccache)
C_PLUGIN_DATA(pccache2)
C_PLUGIN_DATA(purgable_page_list_head)
C_PLUGIN_DATA(ram)
C_PLUGIN_DATA(rammask)
C_PLUGIN_DATA(readlookup2)
C_PLUGIN_DATA(writelookup2)

/* ---- Ports, interrupts, timers ---- */
C_PLUGIN_FUNC(inb)
C_PLUGIN_FUNC(inw)
C_PLUGIN_FUNC(inl)
C_PLUGIN_FUNC(outb)
C_PLUGIN_FUNC(outw)
C_PLUGIN_FUNC(outl)
C_PLUGIN_FUNC(checkio)
C_PLUGIN_FUNC(picint)
C_PLUGIN_FUNC(picinterrupt)
C_PLUGIN_FUNC(timer_process)
C_PLUGIN_FUNC(timer_sync_tsc)
C_PLUGIN_DATA(nmi)
C_PLUGIN_DATA(nmi_auto_clear)
C_PLUGIN_DATA(nmi_enable)
C_PLUGIN_DATA(nmi_mask)
C_PLUGIN_DATA(pic_intpending)
C_PLUGIN_DATA(timer_target)
C_PLUGIN_DATA(tsc_sync_cycles)
C_PLUGIN_DATA(tsc_sync_on)
/* (api 4) where the CPU takes its interrupts and NMIs from (cpu_irq.h: the
   8259s, or the running CPU's local APIC on a multiprocessor board), and the
   multiprocessor scheduler (cpu/smp.c), which exec386_dynarec() runs between
   periods and which skips a CPU stopped on a HLT */
C_PLUGIN_DATA(cpu_apic_active)
C_PLUGIN_DATA(cpu_apic_irq_pending)
C_PLUGIN_DATA(cpu_apic_irq_ack)
C_PLUGIN_DATA(cpu_apic_nmi_pending)
C_PLUGIN_DATA(cpu_apic_nmi_ack)
C_PLUGIN_DATA(cpu_apic_waiting)
C_PLUGIN_DATA(cpu_apic_version)
C_PLUGIN_DATA(cpu_apic_off)
C_PLUGIN_DATA(cpu_smp_period_hook)
C_PLUGIN_DATA(smp_lock_ops)
C_PLUGIN_FUNC(smp_bus_lock)
C_PLUGIN_FUNC(smp_bus_unlock)
C_PLUGIN_DATA(cpu_halted)
C_PLUGIN_DATA(cpu_halted_pc)

/* ---- The motherboard's chipset (api 3): its ports, where the memory
   areas are read and written from, RAM windows (mem_window.h), the A20 gate
   of port 92h, the external cache ---- */
C_PLUGIN_FUNC_AS(io_sethandler, c_export_io_sethandler)
C_PLUGIN_FUNC(io_removehandler)
C_PLUGIN_FUNC(mem_set_mem_state)
C_PLUGIN_FUNC(mem_window)
C_PLUGIN_FUNC(flushmmucache_nopc)
C_PLUGIN_FUNC(mem_a20_recalc)
C_PLUGIN_DATA(mem_a20_alt)
C_PLUGIN_DATA(cpu_cache_ext_enabled)
/* the memory above 640 KB moved to the top of the RAM */
C_PLUGIN_FUNC(mem_mapping_disable)
C_PLUGIN_DATA(ram_remapped_mapping)
C_PLUGIN_FUNC(mem_remap_top_256k)
C_PLUGIN_FUNC(mem_remap_top_384k)
/* the RAM from A0000h made available (ram_mid_mapping, with mem_size and
   ram) */
C_PLUGIN_FUNC(mem_mapping_set_addr)
C_PLUGIN_FUNC(mem_mapping_set_exec)
C_PLUGIN_DATA(ram_mid_mapping)
/* the board's devices a chipset turns on and off (fdc.h, fdd.h, ide.h,
   lpt.h, serial.h) */
C_PLUGIN_FUNC(fdc_add)
C_PLUGIN_FUNC(fdc_remove)
C_PLUGIN_FUNC(fdc_update_enh_mode)
C_PLUGIN_FUNC(fdc_update_densel_force)
C_PLUGIN_FUNC(fdc_update_rwc)
C_PLUGIN_FUNC(fdc_3f1_enable)
C_PLUGIN_FUNC(fdc_update_is_nsc)
C_PLUGIN_FUNC(fdc_update_densel_polarity)
C_PLUGIN_DATA(fdd_swap)
C_PLUGIN_FUNC(ide_pri_enable)
C_PLUGIN_FUNC(ide_pri_disable)
C_PLUGIN_FUNC(ide_sec_disable)
C_PLUGIN_FUNC(lpt1_init)
C_PLUGIN_FUNC(lpt1_remove)
C_PLUGIN_FUNC(lpt2_remove)
C_PLUGIN_FUNC(serial1_set)
C_PLUGIN_FUNC(serial2_set)
C_PLUGIN_FUNC(serial1_remove)
C_PLUGIN_FUNC(serial1_set_has_fifo)
C_PLUGIN_FUNC(serial2_remove)
/* a chip that is one of the machine's devices: its settings (device.h), a
   timer of its own (timer.h), and the PS/2 mouse on it (f82c710_upc.h,
   keyboard_at.h: the bytes the mouse sends) */
C_PLUGIN_FUNC(device_get_config_int)
C_PLUGIN_FUNC(timer_add)
C_PLUGIN_FUNC(timer_enable)
C_PLUGIN_DATA(TIMER_USEC)
C_PLUGIN_DATA(mouse_queue)
C_PLUGIN_DATA(mouse_queue_start)
C_PLUGIN_DATA(mouse_queue_end)
C_PLUGIN_DATA(mouse_scan)
C_PLUGIN_FUNC(upc_mouse_send)
/* memory of the board's own, with handlers of the chipset's
   (mem_mapping_add()), which note the pages they reach as RAM accesses do
   (addreadlookup() above, addwritelookup(), mem_logical_addr) and write the
   RAM through mem_write_ram*_page() (with pages and ram) */
C_PLUGIN_FUNC(mem_mapping_add)
C_PLUGIN_FUNC(addwritelookup)
C_PLUGIN_DATA(mem_logical_addr)
C_PLUGIN_FUNC(mem_write_ramb_page)
C_PLUGIN_FUNC(mem_write_ramw_page)
C_PLUGIN_FUNC(mem_write_raml_page)
/* the PCI configuration space of the chipset's cards (pci.h) */
C_PLUGIN_FUNC(pci_add_specific)
/* the AGP side of a chipset: the number of the bus behind its PCI-to-AGP
   bridge (pci.h), the graphics aperture and its remapping table (agp.h) */
C_PLUGIN_FUNC(pci_set_agp_bus)
C_PLUGIN_FUNC(agp_gart_init)
C_PLUGIN_FUNC(agp_gart_set_aperture)
C_PLUGIN_FUNC(agp_gart_set_table)
/* what the chipset does when the CPU enters and leaves System Management
   Mode (mem.h): MetaPC calls them if set; they are cleared when the machine
   starts */
C_PLUGIN_DATA(smram_enable)
C_PLUGIN_DATA(smram_disable)
/* a hard reset of the PC through the chipset's port: the CPU, the keyboard
   controller (keyboard_at.h) and the IDE drives (ide.h) */
C_PLUGIN_FUNC(resetx86)
C_PLUGIN_FUNC(keyboard_at_reset)
C_PLUGIN_FUNC(ide_reset_devices)
/* south bridges and IDE controllers: how the board wires the chip
   (c-plugins.h), the secondary IDE channel (ide.h) and the IDE bus master
   (ide_sff8038i.h, on the plugin's own sff_busmaster_t), system management
   interrupts, the power switch, and the CPU's speed for a timer that counts
   tsc */
C_PLUGIN_DATA(chipset_pci_card)
C_PLUGIN_DATA(chipset_pci_reset)
C_PLUGIN_FUNC(ide_sec_enable)
C_PLUGIN_FUNC(sff_bus_master_init)
C_PLUGIN_FUNC(sff_bus_master_read)
C_PLUGIN_FUNC(sff_bus_master_write)
C_PLUGIN_FUNC(x86_smi_trigger)
C_PLUGIN_FUNC(stop_emulation_now)
C_PLUGIN_FUNC(cpu_get_speed)
/* the APICs of a multiprocessor board (apic.h, ioapic.h, smp.h): what the
   board has, where a plugin puts its functions, the messages between the
   local APICs and the I/O APIC, the CPU that runs, the I/O lock (the CPUs
   take interrupts without it), and what an interrupt message does to a CPU */
C_PLUGIN_DATA(chipset_apic_cpus)
C_PLUGIN_DATA(chipset_ioapic_base)
C_PLUGIN_DATA(chipset_ioapic_id)
C_PLUGIN_DATA(apic_plugin)
C_PLUGIN_DATA(ioapic_plugin)
C_PLUGIN_DATA(apic_extint_cpus)
C_PLUGIN_FUNC(apic_match)
C_PLUGIN_FUNC(apic_bus_message)
C_PLUGIN_FUNC(ioapic_eoi)
C_PLUGIN_DATA(smp_cpu)
C_PLUGIN_DATA(smp_concurrent)
C_PLUGIN_FUNC(smp_io_lock)
C_PLUGIN_FUNC(smp_io_unlock)
C_PLUGIN_FUNC(smp_send_init)
C_PLUGIN_FUNC(smp_send_startup)
C_PLUGIN_FUNC(smp_send_smi)
C_PLUGIN_FUNC(timer_disable)
C_PLUGIN_DATA(cpu_busspeed)
/* chipsets that map all of the RAM and the BIOS themselves: the mappings
   MetaPC sets (ram_low_mapping, ram_high_mapping, bios_mapping), turned
   on and off, the BIOS read through the usual handlers (rom, biosmask),
   which board it is (romset, the ROM_ numbers of ibm.h), the A20 gate of the
   keyboard controller, the wait states and the speed when not in turbo */
C_PLUGIN_FUNC(mem_mapping_enable)
C_PLUGIN_DATA(ram_low_mapping)
C_PLUGIN_DATA(ram_high_mapping)
C_PLUGIN_DATA(bios_mapping)
C_PLUGIN_FUNC(mem_read_bios)
C_PLUGIN_FUNC(mem_read_biosw)
C_PLUGIN_FUNC(mem_read_biosl)
C_PLUGIN_FUNC(mem_write_null)
C_PLUGIN_FUNC(mem_write_nullw)
C_PLUGIN_FUNC(mem_write_nulll)
/* the low RAM read and written through the chipset's own handlers while its
   DRAMs are set as other than they are, and through the usual ones again */
C_PLUGIN_FUNC(mem_mapping_set_handler)
C_PLUGIN_FUNC(mem_mapping_set_p)
C_PLUGIN_FUNC(mem_read_ram)
C_PLUGIN_FUNC(mem_read_ramw)
C_PLUGIN_FUNC(mem_read_raml)
C_PLUGIN_FUNC(mem_write_ram)
C_PLUGIN_FUNC(mem_write_ramw)
C_PLUGIN_FUNC(mem_write_raml)
C_PLUGIN_DATA(rom)
C_PLUGIN_DATA(biosmask)
C_PLUGIN_DATA(romset)
C_PLUGIN_DATA(mem_a20_key)
C_PLUGIN_DATA(cpu_waitstates)
C_PLUGIN_FUNC(cpu_get_turbo)
C_PLUGIN_FUNC(cpu_set_nonturbo_divider)
/* the video chip on the Acer 386SX's board, turned on and off
   (acer386sx.h) */
C_PLUGIN_FUNC(acer386sx_video_enable)
/* the PCI interrupts (pci.h) and the 8259s' edge/level registers (pic.h) */
C_PLUGIN_FUNC(pci_set_irq_routing)
C_PLUGIN_FUNC(pci_set_card_routing)
C_PLUGIN_FUNC(pic_init_elcrx)
/* the CPU model the machine has (cpu.h), and the cycles of a PIT clock, in
   32.32 fixed point (pit.h) */
C_PLUGIN_DATA(cpu_s)
C_PLUGIN_DATA(PITCONST)

/* ---- Expansion cards (api 5): with the ports, the memory, the timers and the
   settings above, the sound a card plays (sound.h) ---- */
C_PLUGIN_FUNC(sound_add_handler)
C_PLUGIN_DATA(sound_pos_global)

/* ---- The x86 CPU: state ---- */
C_PLUGIN_DATA(cpu_state)
C_PLUGIN_DATA(cgate16)
C_PLUGIN_DATA(cgate32)
C_PLUGIN_DATA(cpl_override)
C_PLUGIN_DATA(cpu_cur_status)
C_PLUGIN_DATA(cr2)
C_PLUGIN_DATA(cr3)
C_PLUGIN_DATA(cr4)
C_PLUGIN_DATA(dr)
C_PLUGIN_DATA(eal_r)
C_PLUGIN_DATA(eal_w)
C_PLUGIN_DATA(easeg)
C_PLUGIN_DATA(gdt)
C_PLUGIN_DATA(idt)
C_PLUGIN_DATA(ldt)
C_PLUGIN_DATA(tr)
C_PLUGIN_DATA(insc)
C_PLUGIN_DATA(oldcpl)
C_PLUGIN_DATA(oldss)
C_PLUGIN_DATA(optype)
C_PLUGIN_DATA(stack32)
C_PLUGIN_DATA(sysenter_cs)
C_PLUGIN_DATA(trap)
C_PLUGIN_DATA(tsc)
C_PLUGIN_DATA(tsc_read_offset)
C_PLUGIN_DATA(use32)
C_PLUGIN_DATA(x86_was_reset)
C_PLUGIN_DATA(mod1add)
C_PLUGIN_DATA(mod1seg)
C_PLUGIN_DATA(znptable8)

/* ---- The x86 CPU: the model and its timings ---- */
C_PLUGIN_DATA(CPUID)
C_PLUGIN_DATA(cpu_16bitbus)
C_PLUGIN_DATA(cpu_CR4_mask)
C_PLUGIN_DATA(cpu_cache_int_enabled)
C_PLUGIN_DATA(cpu_cycles_read)
C_PLUGIN_DATA(cpu_cycles_read_l)
C_PLUGIN_DATA(cpu_cycles_write)
C_PLUGIN_DATA(cpu_cycles_write_l)
C_PLUGIN_DATA(cpu_features)
C_PLUGIN_DATA(cpu_iscyrix)
C_PLUGIN_DATA(cpu_manufacturer)
C_PLUGIN_DATA(cpu_prefetch_cycles)
C_PLUGIN_DATA(cpu_prefetch_width)
C_PLUGIN_DATA(cpu_use_dynarec)
C_PLUGIN_DATA(fpu_type)
C_PLUGIN_DATA(fpucount)
C_PLUGIN_DATA(is386)
C_PLUGIN_DATA(is486)
C_PLUGIN_DATA(timing_bnt)
C_PLUGIN_DATA(timing_bt)
C_PLUGIN_DATA(timing_call_rm)
C_PLUGIN_DATA(timing_iret_rm)
C_PLUGIN_DATA(timing_mm)
C_PLUGIN_DATA(timing_mml)
C_PLUGIN_DATA(timing_mr)
C_PLUGIN_DATA(timing_retf_rm)
C_PLUGIN_DATA(timing_rm)
C_PLUGIN_DATA(timing_rml)
C_PLUGIN_DATA(timing_rr)
C_PLUGIN_DATA(x87_timings)
C_PLUGIN_DATA(x87_op_off)
C_PLUGIN_DATA(x87_op_seg)
C_PLUGIN_DATA(x87_pc_off)
C_PLUGIN_DATA(x87_pc_seg)

/* ---- The x86 CPU: what the C cores share (segments, exceptions, interrupts,
   system instructions) ---- */
C_PLUGIN_FUNC(cpu_CPUID)
C_PLUGIN_FUNC(cpu_RDMSR)
C_PLUGIN_FUNC(cpu_WRMSR)
C_PLUGIN_FUNC(cpu_set_edx)
C_PLUGIN_FUNC(cpu_test_reg_read)
C_PLUGIN_FUNC(cpu_test_reg_write)
C_PLUGIN_FUNC(cpu_update_waitstates)
C_PLUGIN_FUNC(cyrix_load_seg_descriptor)
C_PLUGIN_FUNC(cyrix_write_seg_descriptor)
C_PLUGIN_FUNC(divl)
C_PLUGIN_FUNC(idivl)
C_PLUGIN_FUNC(loadcs)
C_PLUGIN_FUNC(loadcsjmp)
C_PLUGIN_FUNC(loadseg)
C_PLUGIN_FUNC(pmodecall)
C_PLUGIN_FUNC(pmodeint)
C_PLUGIN_FUNC(pmodeiret)
C_PLUGIN_FUNC(pmoderetf)
C_PLUGIN_FUNC(softresetx86)
C_PLUGIN_FUNC(sysenter)
C_PLUGIN_FUNC(sysexit)
C_PLUGIN_FUNC(x86_doabrt)
C_PLUGIN_FUNC(x86_int)
C_PLUGIN_FUNC(x86_int_sw)
C_PLUGIN_FUNC(x86_int_sw_rm)
C_PLUGIN_FUNC(x86_smi_enter)
C_PLUGIN_FUNC(x86_smi_leave)
C_PLUGIN_FUNC(x86gpf)
C_PLUGIN_FUNC(x86gpf_expected)
C_PLUGIN_FUNC(x86illegal)
C_PLUGIN_FUNC(x86np)
C_PLUGIN_FUNC(x87_gettag)
/* The host's rounding mode for the x87 instructions (the dynarec's, as
   codegen_set_rounding_mode(); a plugin with a dynarec has its own) */
C_PLUGIN_FUNC_AS(metapc_codegen_set_rounding_mode, codegen_set_rounding_mode)
C_PLUGIN_FUNC(x87_settag)

/* ---- The 8088/8086 core (src/cpu/808x.c): its internal state, which a
   plugin for an 808x-class CPU shares with it so that either core can take
   over from the other, and its 8087 entry point ---- */
C_PLUGIN_FUNC(cpu808x_fpu_op)
C_PLUGIN_DATA(x808x)
C_PLUGIN_DATA(hasfpu)
C_PLUGIN_DATA(is8086)
C_PLUGIN_DATA(pic)
C_PLUGIN_DATA(pic2)
C_PLUGIN_DATA(xt_cpu_multi)
/* MetaPC's instruction count (the status bar's). Not "ins": that name is
   also a field (PIC) and a local. */
C_PLUGIN_DATA_AS(metapc_ins, ins)

/* ---- The dynarec's counters and switches that MetaPC reads or sets (a
   plugin with a dynarec uses these, not copies of its own) ---- */
C_PLUGIN_DATA(codegen_allocator_usage)
C_PLUGIN_DATA(codegen_block_cycles)
C_PLUGIN_DATA(codegen_flat_ds)
C_PLUGIN_DATA(codegen_flat_ss)
C_PLUGIN_DATA(codegen_in_recompile)
C_PLUGIN_DATA(codegen_timing_start)
C_PLUGIN_DATA(codegen_timing_prefix)
C_PLUGIN_DATA(codegen_timing_opcode)
C_PLUGIN_DATA(codegen_timing_block_start)
C_PLUGIN_DATA(codegen_timing_block_end)
C_PLUGIN_DATA(codegen_timing_jump_cycles)
C_PLUGIN_DATA(cpu_block_end)
C_PLUGIN_DATA(cpu_end_block_after_ins)
C_PLUGIN_DATA(cpu_new_blocks)
C_PLUGIN_DATA(cpu_new_blocks_latched)
C_PLUGIN_DATA(cpu_recomp_blocks)
C_PLUGIN_DATA(cpu_recomp_blocks_latched)
C_PLUGIN_DATA(cpu_recomp_evicted)
C_PLUGIN_DATA(cpu_recomp_evicted_latched)
C_PLUGIN_DATA(cpu_recomp_flushes)
C_PLUGIN_DATA(cpu_recomp_flushes_latched)
C_PLUGIN_DATA(cpu_recomp_full_ins)
C_PLUGIN_DATA(cpu_recomp_full_ins_latched)
C_PLUGIN_DATA(cpu_recomp_ins_latched)
C_PLUGIN_DATA(cpu_recomp_removed)
C_PLUGIN_DATA(cpu_recomp_removed_latched)
C_PLUGIN_DATA(cpu_recomp_reuse)
C_PLUGIN_DATA(cpu_recomp_reuse_latched)
C_PLUGIN_DATA(cycles_main)
C_PLUGIN_DATA(recomp_page)

/* ---- Opcode tables and the pointers to them ---- */
C_PLUGIN_TABLE_PTR(x86_opcodes)
C_PLUGIN_TABLE_PTR(x86_opcodes_0f)
C_PLUGIN_TABLE_PTR(x86_opcodes_d8_a16)
C_PLUGIN_TABLE_PTR(x86_opcodes_d8_a32)
C_PLUGIN_TABLE_PTR(x86_opcodes_d9_a16)
C_PLUGIN_TABLE_PTR(x86_opcodes_d9_a32)
C_PLUGIN_TABLE_PTR(x86_opcodes_da_a16)
C_PLUGIN_TABLE_PTR(x86_opcodes_da_a32)
C_PLUGIN_TABLE_PTR(x86_opcodes_db_a16)
C_PLUGIN_TABLE_PTR(x86_opcodes_db_a32)
C_PLUGIN_TABLE_PTR(x86_opcodes_dc_a16)
C_PLUGIN_TABLE_PTR(x86_opcodes_dc_a32)
C_PLUGIN_TABLE_PTR(x86_opcodes_dd_a16)
C_PLUGIN_TABLE_PTR(x86_opcodes_dd_a32)
C_PLUGIN_TABLE_PTR(x86_opcodes_de_a16)
C_PLUGIN_TABLE_PTR(x86_opcodes_de_a32)
C_PLUGIN_TABLE_PTR(x86_opcodes_df_a16)
C_PLUGIN_TABLE_PTR(x86_opcodes_df_a32)
C_PLUGIN_TABLE_PTR(x86_opcodes_REPE)
C_PLUGIN_TABLE_PTR(x86_opcodes_REPNE)
C_PLUGIN_TABLE_PTR(x86_opcodes_3DNOW)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_0f)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_d8_a16)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_d8_a32)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_d9_a16)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_d9_a32)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_da_a16)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_da_a32)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_db_a16)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_db_a32)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_dc_a16)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_dc_a32)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_dd_a16)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_dd_a32)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_de_a16)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_de_a32)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_df_a16)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_df_a32)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_REPE)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_REPNE)
C_PLUGIN_TABLE_PTR(x86_dynarec_opcodes_3DNOW)
C_PLUGIN_TABLE(ops_286)
C_PLUGIN_TABLE(ops_286_0f)
C_PLUGIN_TABLE(ops_386)
C_PLUGIN_TABLE(ops_386_0f)
C_PLUGIN_TABLE(ops_winchip_0f)
C_PLUGIN_TABLE(ops_winchip2_0f)
C_PLUGIN_TABLE(ops_pentium_0f)
C_PLUGIN_TABLE(ops_pentiummmx_0f)
C_PLUGIN_TABLE(ops_pentiumpro_0f)
C_PLUGIN_TABLE(ops_pentium2_0f)
C_PLUGIN_TABLE(ops_c6x86_0f)
C_PLUGIN_TABLE(ops_c6x86mx_0f)
C_PLUGIN_TABLE(ops_fpu_d8_a16)
C_PLUGIN_TABLE(ops_fpu_d8_a32)
C_PLUGIN_TABLE(ops_fpu_d9_a16)
C_PLUGIN_TABLE(ops_fpu_d9_a32)
C_PLUGIN_TABLE(ops_fpu_da_a16)
C_PLUGIN_TABLE(ops_fpu_da_a32)
C_PLUGIN_TABLE(ops_fpu_db_a16)
C_PLUGIN_TABLE(ops_fpu_db_a32)
C_PLUGIN_TABLE(ops_fpu_dc_a16)
C_PLUGIN_TABLE(ops_fpu_dc_a32)
C_PLUGIN_TABLE(ops_fpu_dd_a16)
C_PLUGIN_TABLE(ops_fpu_dd_a32)
C_PLUGIN_TABLE(ops_fpu_de_a16)
C_PLUGIN_TABLE(ops_fpu_de_a32)
C_PLUGIN_TABLE(ops_fpu_df_a16)
C_PLUGIN_TABLE(ops_fpu_df_a32)
C_PLUGIN_TABLE(ops_nofpu_a16)
C_PLUGIN_TABLE(ops_nofpu_a32)
C_PLUGIN_TABLE(ops_fpu_686_da_a16)
C_PLUGIN_TABLE(ops_fpu_686_da_a32)
C_PLUGIN_TABLE(ops_fpu_686_db_a16)
C_PLUGIN_TABLE(ops_fpu_686_db_a32)
C_PLUGIN_TABLE(ops_fpu_686_df_a16)
C_PLUGIN_TABLE(ops_fpu_686_df_a32)
C_PLUGIN_TABLE(ops_REPE)
C_PLUGIN_TABLE(ops_REPNE)
C_PLUGIN_TABLE(ops_3DNOW)
C_PLUGIN_TABLE(dynarec_ops_286)
C_PLUGIN_TABLE(dynarec_ops_286_0f)
C_PLUGIN_TABLE(dynarec_ops_386)
C_PLUGIN_TABLE(dynarec_ops_386_0f)
C_PLUGIN_TABLE(dynarec_ops_winchip_0f)
C_PLUGIN_TABLE(dynarec_ops_winchip2_0f)
C_PLUGIN_TABLE(dynarec_ops_pentium_0f)
C_PLUGIN_TABLE(dynarec_ops_pentiummmx_0f)
C_PLUGIN_TABLE(dynarec_ops_pentiumpro_0f)
C_PLUGIN_TABLE(dynarec_ops_pentium2_0f)
C_PLUGIN_TABLE(dynarec_ops_c6x86_0f)
C_PLUGIN_TABLE(dynarec_ops_c6x86mx_0f)
C_PLUGIN_TABLE(dynarec_ops_fpu_d8_a16)
C_PLUGIN_TABLE(dynarec_ops_fpu_d8_a32)
C_PLUGIN_TABLE(dynarec_ops_fpu_d9_a16)
C_PLUGIN_TABLE(dynarec_ops_fpu_d9_a32)
C_PLUGIN_TABLE(dynarec_ops_fpu_da_a16)
C_PLUGIN_TABLE(dynarec_ops_fpu_da_a32)
C_PLUGIN_TABLE(dynarec_ops_fpu_db_a16)
C_PLUGIN_TABLE(dynarec_ops_fpu_db_a32)
C_PLUGIN_TABLE(dynarec_ops_fpu_dc_a16)
C_PLUGIN_TABLE(dynarec_ops_fpu_dc_a32)
C_PLUGIN_TABLE(dynarec_ops_fpu_dd_a16)
C_PLUGIN_TABLE(dynarec_ops_fpu_dd_a32)
C_PLUGIN_TABLE(dynarec_ops_fpu_de_a16)
C_PLUGIN_TABLE(dynarec_ops_fpu_de_a32)
C_PLUGIN_TABLE(dynarec_ops_fpu_df_a16)
C_PLUGIN_TABLE(dynarec_ops_fpu_df_a32)
C_PLUGIN_TABLE(dynarec_ops_nofpu_a16)
C_PLUGIN_TABLE(dynarec_ops_nofpu_a32)
C_PLUGIN_TABLE(dynarec_ops_fpu_686_da_a16)
C_PLUGIN_TABLE(dynarec_ops_fpu_686_da_a32)
C_PLUGIN_TABLE(dynarec_ops_fpu_686_db_a16)
C_PLUGIN_TABLE(dynarec_ops_fpu_686_db_a32)
C_PLUGIN_TABLE(dynarec_ops_fpu_686_df_a16)
C_PLUGIN_TABLE(dynarec_ops_fpu_686_df_a32)
C_PLUGIN_TABLE(dynarec_ops_REPE)
C_PLUGIN_TABLE(dynarec_ops_REPNE)
C_PLUGIN_TABLE(dynarec_ops_3DNOW)
