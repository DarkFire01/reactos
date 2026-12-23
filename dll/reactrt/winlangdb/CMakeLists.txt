remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

spec2def(winlangdb.dll winlangdb.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    apiset.cpp
    bcp47.cpp
    exports.cpp
    langdata.cpp
    langdb.cpp
    main.cpp
    names.cpp
    regional.cpp
    userlang.cpp)

add_library(winlangdb MODULE
    ${SOURCE}
    winlangdb.rc
    ${CMAKE_CURRENT_BINARY_DIR}/winlangdb.def)

set_module_type(winlangdb win32dll UNICODE)
reactrtcpp_target(winlangdb)
add_delay_importlibs(winlangdb bcp47langs)
add_importlibs(winlangdb combase advapi32 msvcrt kernel32 ntdll)
add_dependencies(winlangdb psdk)
add_cd_file(TARGET winlangdb DESTINATION reactos/system32 FOR all)
