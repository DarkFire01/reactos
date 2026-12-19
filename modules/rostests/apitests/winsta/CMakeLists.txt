
list(APPEND SOURCE
    LocalSession.c
    RemoteClient.c
    testlist.c)

add_executable(winsta_apitest ${SOURCE})
target_link_libraries(winsta_apitest wine)
set_module_type(winsta_apitest win32cui)
add_importlibs(winsta_apitest winsta wtsapi32 user32 advapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET winsta_apitest)
