
add_definitions(-D_WINE)
spec2def(schannel.dll schannel.spec)

list(APPEND SOURCE
    lsamode.c
    schannel_mbedtls.c
    schannel_main.c
    schannel_wine.c
    secur32_wine.c
    usermode.c
    stubs.c
    precomp.h
    ${CMAKE_CURRENT_BINARY_DIR}/schannel_stubs.c)

add_library(schannel MODULE
    ${SOURCE}
    version.rc
    ${CMAKE_CURRENT_BINARY_DIR}/schannel.def)
add_pch(schannel precomp.h SOURCE)

set_module_type(schannel win32dll)
target_link_libraries(schannel wine)
add_importlibs(schannel mbedtls crypt32 secur32 advapi32 msvcrt kernel32 ntdll)
# schannel_new builds the shipped schannel.dll when present
if(NOT EXISTS ${REACTOS_SOURCE_DIR}/dll/win32/schannel_new/CMakeLists.txt)
    add_cd_file(TARGET schannel DESTINATION reactos/system32 FOR all)
endif()
set_wine_module(schannel)
