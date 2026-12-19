
list(APPEND SOURCE
    Loopback.c
    testlist.c)

add_executable(schannel_apitest ${SOURCE})
set_module_type(schannel_apitest win32cui)
add_importlibs(schannel_apitest secur32 crypt32 advapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET schannel_apitest)
