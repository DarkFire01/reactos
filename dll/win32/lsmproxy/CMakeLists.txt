
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl)

add_definitions(
    -DREGISTER_PROXY_DLL)

generate_idl_iids(lsmproxy.idl)
spec2def(lsmproxy.dll lsmproxy.spec)
add_rpcproxy_files(lsmproxy.idl)

# lsmproxy.idl only includes tssession.idl, widl does not track that
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/lsmproxy_p.c
    DEPENDS ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/tssession.idl
    APPEND)

list(APPEND SOURCE
    ${CMAKE_CURRENT_BINARY_DIR}/lsmproxy_i.c
    ${CMAKE_CURRENT_BINARY_DIR}/lsmproxy_p.c
    ${CMAKE_CURRENT_BINARY_DIR}/proxy.dlldata.c
    ${CMAKE_CURRENT_BINARY_DIR}/lsmproxy.def)

add_library(lsmproxy MODULE ${SOURCE})
set_module_type(lsmproxy win32dll)
target_link_libraries(lsmproxy ${PSEH_LIB} uuid)
add_importlibs(lsmproxy rpcrt4 msvcrt kernel32 ntdll)
add_cd_file(TARGET lsmproxy DESTINATION reactos/system32 FOR all)
