if(FORCE_X11)
        set(PCEM_DEFINES ${PCEM_DEFINES} FORCE_X11)
endif()

set(PCEM_PRIVATE_API ${PCEM_PRIVATE_API}
        ${CMAKE_SOURCE_DIR}/includes/private/bswap.h
        ${CMAKE_SOURCE_DIR}/includes/private/fdi2raw.h
        ${CMAKE_SOURCE_DIR}/includes/private/filters.h
        ${CMAKE_SOURCE_DIR}/includes/private/plugin-api/fs-utils.h
        ${CMAKE_SOURCE_DIR}/includes/private/ibm.h
        ${CMAKE_SOURCE_DIR}/includes/private/io.h
        ${CMAKE_SOURCE_DIR}/includes/private/pch.h
        ${CMAKE_SOURCE_DIR}/includes/private/pgc_palettes.h
        ${CMAKE_SOURCE_DIR}/includes/private/plat-dinput.h
        ${CMAKE_SOURCE_DIR}/includes/private/plat-joystick.h
        ${CMAKE_SOURCE_DIR}/includes/private/plat-keyboard.h
        ${CMAKE_SOURCE_DIR}/includes/private/plat-midi.h
        ${CMAKE_SOURCE_DIR}/includes/private/plat-mouse.h
        ${CMAKE_SOURCE_DIR}/includes/private/pzx.h
        ${CMAKE_SOURCE_DIR}/includes/private/resources.h
        ${CMAKE_SOURCE_DIR}/includes/private/rtc.h
        ${CMAKE_SOURCE_DIR}/includes/private/rtc_tc8521.h
        ${CMAKE_SOURCE_DIR}/includes/private/scamp.h
        ${CMAKE_SOURCE_DIR}/includes/private/thread.h
        ${CMAKE_SOURCE_DIR}/includes/private/viewer.h
        ${CMAKE_SOURCE_DIR}/includes/private/viewer_voodoo.h
        ${CMAKE_SOURCE_DIR}/includes/private/timer.h
        )

include(${CMAKE_CURRENT_SOURCE_DIR}/bus/bus.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cdrom/cdrom.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/codegen/codegen.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cpu/cpu.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/devices/devices.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/disc/disc.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/dosbox/dosbox.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/flash/flash.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/floppy/floppy.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/hdd/hdd.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/ide/ide.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/joystick/joystick.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/keyboard/keyboard.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/lpt/lpt.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/memory/memory.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/mfm/mfm.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/models/models.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/mouse/mouse.cmake)
if(USE_NETWORKING)
        include(${CMAKE_CURRENT_SOURCE_DIR}/networking/networking.cmake)
endif()
include(${CMAKE_CURRENT_SOURCE_DIR}/scsi/scsi.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/sound/sound.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/video/video.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/sdl2/sdl2.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/mcp/mcp.cmake)
if(PCEM_LUA)
        include(${CMAKE_CURRENT_SOURCE_DIR}/lua/lua.cmake)
endif()
if(PCEM_TINYCC)
        include(${CMAKE_CURRENT_SOURCE_DIR}/cplugin/cplugin.cmake)
endif()

if(${PCEM_DISPLAY_ENGINE} STREQUAL "wxWidgets")
        include(${CMAKE_CURRENT_SOURCE_DIR}/wx-ui/wx-ui.cmake)
        include(${CMAKE_CURRENT_SOURCE_DIR}/wx-ui/viewers/viewers.cmake)
endif()
if(${PCEM_DISPLAY_ENGINE} STREQUAL "Qt")
        message(FATAL_ERROR "Qt Mode is not yet implemented.")
endif()

set(PCEM_SRC ${PCEM_SRC}
        fdi2raw.c
        io.c
        mcr.c
        pc.c
        ppi.c
        pzx.c
        rtc.c
        rtc_tc8521.c
        thread.c
        timer.c
        )

set(PCEM_LIBRARIES ${DISPLAY_ENGINE_LIBRARIES} ${SDL2_LIBRARIES} ${OPENAL_LIBRARY} ${OPENGL_LIBRARIES} ${PCEM_ADDITIONAL_LIBS})

include(${CMAKE_CURRENT_SOURCE_DIR}/plugin-api/plugin-api.cmake)

set(PCEM_LIBRARIES ${PCEM_LIBRARIES} PARENT_SCOPE)
if(${CMAKE_SYSTEM_NAME} STREQUAL "Darwin")
        set(PCEM_MACOS_ICON ${CMAKE_SOURCE_DIR}/cmake/macos/pcem.icns)
        set_source_files_properties(${PCEM_MACOS_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
        set(PCEM_SRC ${PCEM_SRC} ${PCEM_MACOS_ICON})
        # MetaPC's own test BIOS, offered as a BIOS for any machine.
        set(PCEM_TEST_BIOS ${CMAKE_SOURCE_DIR}/src/testbios/metapc-test-bios.bin)
        set_source_files_properties(${PCEM_TEST_BIOS} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/bios)
        set(PCEM_SRC ${PCEM_SRC} ${PCEM_TEST_BIOS})
        # The free BIOSes MetaPC ships (bios/).
        include(${CMAKE_SOURCE_DIR}/cmake/free-bios.cmake)
        set_source_files_properties(${PCEM_FREE_BIOS_SYSTEM} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/bios)
        set_source_files_properties(${PCEM_FREE_BIOS_VIDEO} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/bios/video)
        set_source_files_properties(${PCEM_FREE_BIOS_DOCS} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/bios/licenses)
        set(PCEM_SRC ${PCEM_SRC} ${PCEM_FREE_BIOS_SYSTEM} ${PCEM_FREE_BIOS_VIDEO} ${PCEM_FREE_BIOS_DOCS})
        if(PCEM_LUA)
                # The Lua plugins go in the bundle as plain files, next to the other resources.
                file(GLOB PCEM_LUA_PLUGINS ${CMAKE_SOURCE_DIR}/plugins/lua/*.lua)
                set_source_files_properties(${PCEM_LUA_PLUGINS} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/plugins/lua)
                set(PCEM_SRC ${PCEM_SRC} ${PCEM_LUA_PLUGINS})
        endif()
endif()

add_executable(pcem ${PCEM_SRC} ${PCEM_PRIVATE_API} ${PCEM_EMBEDDED_PLUGIN_API})
if(${CMAKE_SYSTEM_NAME} STREQUAL "Windows")
        target_include_directories(pcem PRIVATE $<$<COMPILE_LANGUAGE:RC>:${CMAKE_SOURCE_DIR}/cmake/windows>)
        set_property(SOURCE wx-ui/wx.rc APPEND PROPERTY OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/cmake/windows/pcem.ico)
endif()
target_compile_definitions(pcem PUBLIC ${PCEM_DEFINES})
target_compile_options(pcem PUBLIC $<$<COMPILE_LANGUAGE:CXX>:-fno-common> $<$<COMPILE_LANGUAGE:C>:-fno-common>)
if(${CMAKE_SYSTEM_NAME} STREQUAL "Windows")
        target_link_options(pcem PRIVATE "-Wl,--subsystem,windows")
endif()
target_link_libraries(pcem PRIVATE ${PCEM_LIBRARIES})

if(${CMAKE_SYSTEM_NAME} STREQUAL "Darwin")
        set_target_properties(pcem PROPERTIES
                MACOSX_BUNDLE TRUE
                BUILD_WITH_INSTALL_RPATH TRUE
                INSTALL_RPATH "@executable_path/../Frameworks"
                OUTPUT_NAME MetaPC
                MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/cmake/macos/Info.plist.in
                MACOSX_BUNDLE_BUNDLE_NAME MetaPC
                MACOSX_BUNDLE_ICON_FILE pcem.icns
                MACOSX_BUNDLE_GUI_IDENTIFIER uk.co.pcem-emulator.PCem
                XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER uk.co.pcem-emulator.PCem
                MACOSX_BUNDLE_SHORT_VERSION_STRING "${PCEM_VERSION_STRING}"
                MACOSX_BUNDLE_BUNDLE_VERSION "${PCEM_VERSION_STRING}")

        set(PCEM_CODESIGN_IDENTITY "-" CACHE STRING "codesign identity for the app bundle (\"-\" = ad-hoc)")
        find_library(PCEM_SDL3_LIBRARY NAMES SDL3)
        set(PCEM_BUNDLE_LIB_DIRS "")
        foreach(lib ${PCEM_LIBRARIES})
                if(TARGET ${lib})
                        get_target_property(lib_type ${lib} TYPE)
                        if(lib_type STREQUAL "INTERFACE_LIBRARY")
                                # e.g. PkgConfig::LUAJIT: no file of its own, only the
                                # libraries it links
                                get_target_property(lib_links ${lib} INTERFACE_LINK_LIBRARIES)
                                foreach(link ${lib_links})
                                        if(IS_ABSOLUTE "${link}")
                                                get_filename_component(lib_dir "${link}" DIRECTORY)
                                                set(PCEM_BUNDLE_LIB_DIRS "${PCEM_BUNDLE_LIB_DIRS}|${lib_dir}")
                                        endif()
                                endforeach()
                        else()
                                set(PCEM_BUNDLE_LIB_DIRS "${PCEM_BUNDLE_LIB_DIRS}|$<TARGET_FILE_DIR:${lib}>")
                        endif()
                elseif(lib MATCHES "^-L")
                        string(SUBSTRING "${lib}" 2 -1 lib_dir)
                        set(PCEM_BUNDLE_LIB_DIRS "${PCEM_BUNDLE_LIB_DIRS}|${lib_dir}")
                elseif(IS_ABSOLUTE "${lib}")
                        get_filename_component(lib_dir "${lib}" DIRECTORY)
                        set(PCEM_BUNDLE_LIB_DIRS "${PCEM_BUNDLE_LIB_DIRS}|${lib_dir}")
                endif()
        endforeach()

        if(PCEM_TINYCC)
                # The C plugins, their SDK and TinyCC's run-time files go in the
                # bundle as plain files (as cmake/install.cmake lays them out),
                # before the bundle is signed.
                set(PCEM_BUNDLE_CPLUGINS "$<TARGET_BUNDLE_DIR:pcem>/Contents/Resources/plugins/c")
                add_custom_command(TARGET pcem POST_BUILD
                        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/plugins/c ${PCEM_BUNDLE_CPLUGINS}
                        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/includes/private ${PCEM_BUNDLE_CPLUGINS}/include/private
                        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/includes/public ${PCEM_BUNDLE_CPLUGINS}/include/public
                        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/includes/libc ${PCEM_BUNDLE_CPLUGINS}/include/libc
                        COMMAND ${CMAKE_COMMAND} -E copy_directory ${TINYCC_RUNTIME_DIR} ${PCEM_BUNDLE_CPLUGINS}/tcc
                        VERBATIM)
        endif()

        add_custom_command(TARGET pcem POST_BUILD
                COMMAND ${CMAKE_COMMAND} "-DAPP=$<TARGET_BUNDLE_DIR:pcem>" "-DLIB_DIRS=${PCEM_BUNDLE_LIB_DIRS}"
                        "-DSDL3_LIBRARY=${PCEM_SDL3_LIBRARY}"
                        "-DCODESIGN_IDENTITY=${PCEM_CODESIGN_IDENTITY}"
                        "-DENTITLEMENTS=${CMAKE_SOURCE_DIR}/cmake/macos/PCem.entitlements"
                        -P ${CMAKE_SOURCE_DIR}/cmake/macos-bundle.cmake
                VERBATIM)
endif()
