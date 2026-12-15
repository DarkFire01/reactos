
remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00)

include_directories(
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/subsys
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl)

spec2def(lsm.dll lsm.spec ADD_IMPORTLIB)

add_rpc_files(server ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/lsmapi.idl)
add_idl_headers(lsm_tssession ../../../sdk/include/reactos/idl/tssession.idl)
generate_idl_iids(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/tssession.idl)

list(APPEND SOURCE
    conmgr.c
    csrpipe.c
    lsm.c
    rpcserver.c
    session.c
    lsm.h)

add_library(lsm MODULE
    ${SOURCE}
    ${CMAKE_CURRENT_BINARY_DIR}/lsmapi_s.c
    ${CMAKE_CURRENT_BINARY_DIR}/tssession_i.c
    lsm.rc
    ${CMAKE_CURRENT_BINARY_DIR}/lsm.def)

set_module_type(lsm win32dll UNICODE)
add_dependencies(lsm lsm_tssession)
target_link_libraries(lsm smlib uuid)
add_importlibs(lsm ole32 advapi32 rpcrt4 msvcrt kernel32 ntdll)
add_cd_file(TARGET lsm DESTINATION reactos/system32 FOR all)
