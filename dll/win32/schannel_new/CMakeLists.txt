
set(baseaddress_schannel_new ${baseaddress_schannel})

spec2def(schannel.dll schannel.spec)

list(APPEND SOURCE
    attrs.c
    buffer.c
    cache.c
    context.c
    ext.c
    cred.c
    handle.c
    handshake.c
    keys.c
    main.c
    message.c
    record.c
    sslprov.c
    suites.c
    tls13.c
    schanp.h)

add_library(schannel_new MODULE
    ${SOURCE}
    version.rc
    ${CMAKE_CURRENT_BINARY_DIR}/schannel_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/schannel.def)

set_module_type(schannel_new win32dll)
set_target_properties(schannel_new PROPERTIES OUTPUT_NAME "schannel" PDB_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(schannel_new symcrypt)
add_importlibs(schannel_new ncrypt crypt32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET schannel_new DESTINATION reactos/system32 FOR all)
