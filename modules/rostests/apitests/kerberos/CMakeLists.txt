
list(APPEND SOURCE
    Crypto.c
    PackageInfo.c
    TicketCache.c
    testlist.c)

add_executable(kerberos_apitest ${SOURCE})
set_module_type(kerberos_apitest win32cui)
target_link_libraries(kerberos_apitest kerbcrypt)
add_importlibs(kerberos_apitest secur32 bcrypt advapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET kerberos_apitest)
