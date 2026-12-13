
remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

spec2def(pfclient.dll pfclient.spec)

list(APPEND SOURCE
    heap.c
    main.c
    offer.c
    vamgr.c
    pfclient.h)

add_library(pfclient MODULE
    ${SOURCE}
    pfclient.rc
    ${CMAKE_CURRENT_BINARY_DIR}/pfclient_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/pfclient.def)

set_module_type(pfclient win32dll UNICODE)
add_importlibs(pfclient msvcrt kernel32 ntdll)
add_cd_file(TARGET pfclient DESTINATION reactos/system32 FOR all)
