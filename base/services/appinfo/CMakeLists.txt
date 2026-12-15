
remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00)

include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl)
add_rpc_files(server ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/appinfo.idl)
spec2def(appinfo.dll appinfo.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    appinfo.c
    launch.c
    precomp.h)

add_library(appinfo MODULE
    ${SOURCE}
    appinfo.rc
    ${CMAKE_CURRENT_BINARY_DIR}/appinfo_s.c
    ${CMAKE_CURRENT_BINARY_DIR}/appinfo.def)

set_module_type(appinfo win32dll UNICODE)
target_link_libraries(appinfo wine)
add_importlibs(appinfo userenv advapi32 user32 rpcrt4 msvcrt kernel32 ntdll)
add_pch(appinfo precomp.h SOURCE)
add_cd_file(TARGET appinfo DESTINATION reactos/system32 FOR all)
