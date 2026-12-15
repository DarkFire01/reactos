
spec2def(winsta.dll winsta.spec ADD_IMPORTLIB)

include_directories(BEFORE ${REACTOS_SOURCE_DIR}/sdk/include/wine)

add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/lsmapi.idl)
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/termsrv.idl)

list(APPEND SOURCE
    logon.c
    lsmclient.c
    main.c
    misc.c
    query.c
    rcmclient.c
    security.c
    server.c
    ws.c
    winsta.h)

add_library(winsta MODULE
    ${SOURCE}
    ${CMAKE_CURRENT_BINARY_DIR}/lsmapi_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/termsrv_c.c
    winsta.rc
    ${CMAKE_CURRENT_BINARY_DIR}/winsta.def)

set_module_type(winsta win32dll)
target_link_libraries(winsta wine)
add_importlibs(winsta rpcrt4 msvcrt kernel32 ntdll)
add_pch(winsta winsta.h SOURCE)
add_cd_file(TARGET winsta DESTINATION reactos/system32 FOR all)
