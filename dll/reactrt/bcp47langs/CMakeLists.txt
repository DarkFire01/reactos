remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(bcp47langs.dll bcp47langs.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    activation.cpp
    applanguages.cpp
    bcp47.cpp
    bcp47data.cpp
    displaylanguages.cpp
    fontfallback.cpp
    inputmethods.cpp
    langtag.cpp
    main.cpp
    userlanguages.cpp
    userprofile.cpp)

add_library(bcp47langs MODULE
    ${SOURCE}
    bcp47langs.rc
    ${CMAKE_CURRENT_BINARY_DIR}/bcp47langs_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/bcp47langs.def)

set_module_type(bcp47langs win32dll UNICODE)
reactrtcpp_target(bcp47langs)
add_importlibs(bcp47langs combase shlwapi user32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(bcp47langs psdk)
add_cd_file(TARGET bcp47langs DESTINATION reactos/system32 FOR all)
