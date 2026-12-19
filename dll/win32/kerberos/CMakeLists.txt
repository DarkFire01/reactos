
spec2def(kerberos.dll kerberos.spec)

add_library(kerbcrypt STATIC crypto.c)
add_dependencies(kerbcrypt psdk)

list(APPEND SOURCE
    asn1.c
    cache.c
    callpkg.c
    client.c
    context.c
    gss.c
    kdc.c
    kerberos.c
    logon.c
    messages.c
    pac.c
    server.c
    usermode.c
    ${CMAKE_CURRENT_BINARY_DIR}/kerberos_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/kerberos.def)

add_library(kerberos MODULE ${SOURCE} kerberos.rc)
set_module_type(kerberos win32dll UNICODE)
target_link_libraries(kerberos kerbcrypt wine ${PSEH_LIB})
add_delay_importlibs(kerberos lsasrv)
add_importlibs(kerberos bcrypt ws2_32 dnsapi netapi32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(kerberos psdk)
add_cd_file(TARGET kerberos DESTINATION reactos/system32 FOR all)
