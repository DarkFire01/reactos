
spec2def(tspkg.dll tspkg.spec)

list(APPEND SOURCE
    client.c
    der.c
    lsamode.c
    policy.c
    usermode.c
    ${CMAKE_CURRENT_BINARY_DIR}/tspkg.def)

add_library(tspkg MODULE ${SOURCE} tspkg.rc)
set_module_type(tspkg win32dll UNICODE)
target_link_libraries(tspkg wine)
add_delay_importlibs(tspkg lsasrv)
add_importlibs(tspkg secur32 crypt32 bcrypt advapi32 msvcrt kernel32 ntdll)
add_dependencies(tspkg psdk)
add_cd_file(TARGET tspkg DESTINATION reactos/system32 FOR all)
