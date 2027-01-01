# MetaPC's own copyright notice says the same years in the README and in the
# About window: cmake -DROOT=<source directory> -P check.cmake
set(NOTICE_TEXT "Copyright (C) 2026, 2027 Pedro A. Pelaez")

foreach(name README.md src/wx-ui/wx-status.xrc)
        file(READ ${ROOT}/${name} text)
        string(FIND "${text}" "${NOTICE_TEXT}" at)
        if(at EQUAL -1)
                message(SEND_ERROR "${name}: no \"${NOTICE_TEXT}\"")
        endif()
endforeach()
