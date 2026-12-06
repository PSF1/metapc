# The free BIOSes MetaPC ships (bios/, see bios/README.md).
# System BIOSes: installed in bios/, offered in the BIOS list of the machines.
set(PCEM_FREE_BIOS_SYSTEM
        ${CMAKE_SOURCE_DIR}/bios/bochs/bochs-legacy-2.8-metapc.bin
        ${CMAKE_SOURCE_DIR}/bios/glabios/GLABIOS_0.4.2_8X.ROM
        ${CMAKE_SOURCE_DIR}/bios/glabios/GLABIOS_0.4.2_8T.ROM
        ${CMAKE_SOURCE_DIR}/bios/glabios/GLABIOS_0.4.2_8P.ROM
        ${CMAKE_SOURCE_DIR}/bios/glabios/GLABIOS_0.4.2_VX.ROM
        ${CMAKE_SOURCE_DIR}/bios/8088_bios/bios-xt.bin)
# Video BIOS: installed in bios/video/, for the "VGA (free BIOS)" card (src/video/vid_vga.c).
set(PCEM_FREE_BIOS_VIDEO
        ${CMAKE_SOURCE_DIR}/bios/vgabios/vgabios-metapc.bin)
# What they are and their licences: installed in bios/licenses/.
set(PCEM_FREE_BIOS_DOCS
        ${CMAKE_SOURCE_DIR}/bios/README.md
        ${CMAKE_SOURCE_DIR}/bios/bochs/COPYING.LESSER
        ${CMAKE_SOURCE_DIR}/bios/glabios/LICENSE)
