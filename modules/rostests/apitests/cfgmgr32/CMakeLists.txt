
remove_definitions(-D_WIN32_WINNT=0x502)
add_definitions(-D_WIN32_WINNT=0x601)

list(APPEND SOURCE
    SwDeviceCreate.c
    testlist.c)

add_executable(cfgmgr32_apitest ${SOURCE})
set_module_type(cfgmgr32_apitest win32cui)
add_importlibs(cfgmgr32_apitest cfgmgr32 msvcrt kernel32)
add_rostests_file(TARGET cfgmgr32_apitest)
