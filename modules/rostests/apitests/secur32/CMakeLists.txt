
list(APPEND SOURCE
    Exchange.c
    SchannelOutput.c
    ServiceLogon.c
    testlist.c)

add_executable(secur32_apitest ${SOURCE})
set_module_type(secur32_apitest win32cui)
add_importlibs(secur32_apitest secur32 netapi32 advapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET secur32_apitest)
