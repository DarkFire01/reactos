remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

spec2def(ninput.dll ninput.spec)

list(APPEND SOURCE
    context.c
    engine.c
    gesture.c
    manip.c
    params.c
    predict.c
    ninput.h)

add_library(ninput MODULE
    ${SOURCE}
    ninput.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ninput_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/ninput.def)

set_module_type(ninput win32dll UNICODE)
add_importlibs(ninput user32 gdi32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(ninput psdk)
add_cd_file(TARGET ninput DESTINATION reactos/system32 FOR all)
