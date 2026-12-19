
include_directories(
    ${CMAKE_CURRENT_BINARY_DIR}
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl)

add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/keyiso.idl)
spec2def(ncryptprov.dll ncryptprov.spec)

list(APPEND SOURCE
    blob.c
    dispatch.c
    local.c
    main.c
    store.c
    ncryptprov.h)

# KeyIso client: client.c and the generated RPC client stub
list(APPEND SOURCE
    client.c
    ${CMAKE_CURRENT_BINARY_DIR}/keyiso_c.c)

add_library(ncryptprov MODULE
    ${SOURCE}
    version.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ncryptprov_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/ncryptprov.def)

set_module_type(ncryptprov win32dll)
target_link_libraries(ncryptprov wine ${PSEH_LIB})
add_importlibs(ncryptprov bcrypt crypt32 advapi32 rpcrt4 userenv msvcrt kernel32 ntdll)
add_cd_file(TARGET ncryptprov DESTINATION reactos/system32 FOR all)
