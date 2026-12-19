
list(APPEND SOURCE
    CallAttributes.c
    testlist.c)

add_executable(rpcrt4_apitest ${SOURCE})
set_module_type(rpcrt4_apitest win32cui)
add_importlibs(rpcrt4_apitest rpcrt4 msvcrt kernel32 ntdll)
add_rostests_file(TARGET rpcrt4_apitest)
