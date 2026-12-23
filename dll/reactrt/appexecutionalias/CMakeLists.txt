remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

spec2def(apisethost.appexecutionalias.dll apisethost.appexecutionalias.spec ADD_IMPORTLIB)
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/appxalias.idl)

add_library(apisethost.appexecutionalias MODULE
    appexecalias.c
    appexecalias.rc
    ${CMAKE_CURRENT_BINARY_DIR}/appxalias_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/apisethost.appexecutionalias_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/apisethost.appexecutionalias.def)

set_module_type(apisethost.appexecutionalias win32dll UNICODE)
add_importlibs(apisethost.appexecutionalias kernel.appcore advapi32 rpcrt4 msvcrt kernel32 ntdll)
add_dependencies(apisethost.appexecutionalias psdk)
add_cd_file(TARGET apisethost.appexecutionalias DESTINATION reactos/system32 FOR all)

# Stands in for the alias on volumes without reparse points
add_executable(appxalias appxalias.c appxalias.rc)
set_module_type(appxalias win32cui UNICODE)
add_importlibs(appxalias apisethost.appexecutionalias advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET appxalias DESTINATION reactos/system32 FOR all)
