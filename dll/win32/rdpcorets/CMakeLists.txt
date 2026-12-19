
spec2def(rdpcorets.dll rdpcorets.spec)

list(APPEND SOURCE
    connection.cpp
    manager.cpp
    tibus.cpp
    rdpcorets.h)

add_library(rdpcorets MODULE
    ${SOURCE}
    rdpcorets.rc
    ${CMAKE_CURRENT_BINARY_DIR}/rdpcorets.def)

set_module_type(rdpcorets win32dll UNICODE)

target_compile_definitions(rdpcorets
    PRIVATE _WIN32_WINNT=0xA00 WINVER=0xA00 NTDDI_VERSION=0x0A000008)

target_link_libraries(rdpcorets uuid wine cpprt)
add_importlibs(rdpcorets rdpbase rdpserverbase cfgmgr32 ole32 user32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET rdpcorets DESTINATION reactos/system32 FOR all)
