
include_directories(${REACTOS_SOURCE_DIR}/dll/win32/rdpserverbase)

list(APPEND SOURCE
    codec.cpp
    ${REACTOS_SOURCE_DIR}/dll/win32/rdpserverbase/bulk.cpp
    ${REACTOS_SOURCE_DIR}/dll/win32/rdpserverbase/input.cpp
    ${REACTOS_SOURCE_DIR}/dll/win32/rdpserverbase/pdu.cpp
    testlist.c)

add_executable(rdpwd_apitest ${SOURCE})
target_compile_definitions(rdpwd_apitest
    PRIVATE _WIN32_WINNT=0xA00 WINVER=0xA00 NTDDI_VERSION=0x0A000008)
target_link_libraries(rdpwd_apitest wine uuid cpprt)
set_module_type(rdpwd_apitest win32cui)
add_importlibs(rdpwd_apitest msvcrt kernel32 ntdll)
add_rostests_file(TARGET rdpwd_apitest)
