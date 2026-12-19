
remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00)

include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl)

spec2def(termsrv.dll termsrv.spec ADD_IMPORTLIB)

add_rpc_files(server ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/termsrv.idl)
add_idl_headers(termsrv_tssession ../../../sdk/include/reactos/idl/tssession.idl)
generate_idl_iids(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/tssession.idl)

list(APPEND SOURCE
    config.cpp
    conmgr.cpp
    connection.cpp
    display.cpp
    guid.c
    license.cpp
    lsmlink.cpp
    protocol.cpp
    rcm.cpp
    rpcserver.cpp
    service.cpp
    termsrv.h)

add_library(termsrv MODULE
    ${SOURCE}
    ${CMAKE_CURRENT_BINARY_DIR}/termsrv_s.c
    ${CMAKE_CURRENT_BINARY_DIR}/tssession_i.c
    termsrv.rc
    ${CMAKE_CURRENT_BINARY_DIR}/termsrv.def)

set_module_type(termsrv win32dll UNICODE)
add_dependencies(termsrv termsrv_tssession)
target_link_libraries(termsrv uuid cpprt)
add_importlibs(termsrv cfgmgr32 ole32 advapi32 ws2_32 rpcrt4 msvcrt kernel32 ntdll)
add_cd_file(TARGET termsrv DESTINATION reactos/system32 FOR all)
