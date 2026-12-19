
spec2def(rdpbase.dll rdpbase.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    listener.cpp
    secfilter.cpp
    transport.cpp
    precomp.h)

add_library(rdpbase MODULE
    ${SOURCE}
    rdpbase.rc
    ${CMAKE_CURRENT_BINARY_DIR}/rdpbase.def)

set_module_type(rdpbase win32dll UNICODE)

target_compile_definitions(rdpbase
    PRIVATE _WIN32_WINNT=0xA00 WINVER=0xA00 NTDDI_VERSION=0x0A000008)

target_link_libraries(rdpbase uuid wine cpprt)
add_importlibs(rdpbase ws2_32 secur32 crypt32 advapi32 msvcrt kernel32 ntdll)
add_pch(rdpbase precomp.h SOURCE)
add_cd_file(TARGET rdpbase DESTINATION reactos/system32 FOR all)
