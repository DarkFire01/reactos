
spec2def(rdpserverbase.dll rdpserverbase.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    bulk.cpp
    input.cpp
    pdu.cpp
    rdpsec.cpp
    vchannel.cpp
    wdstack.cpp
    rdpwdp.h)

add_library(rdpserverbase MODULE
    ${SOURCE}
    rdpserverbase.rc
    ${CMAKE_CURRENT_BINARY_DIR}/rdpserverbase.def)

set_module_type(rdpserverbase win32dll UNICODE)

target_compile_definitions(rdpserverbase
    PRIVATE _WIN32_WINNT=0xA00 WINVER=0xA00 NTDDI_VERSION=0x0A000008)

target_link_libraries(rdpserverbase uuid wine cpprt)
add_importlibs(rdpserverbase bcrypt crypt32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET rdpserverbase DESTINATION reactos/system32 FOR all)
