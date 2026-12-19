remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00)

include_directories(
    ${CMAKE_CURRENT_BINARY_DIR}
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl)

add_rpc_files(server ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/keyiso.idl)
spec2def(keyiso.dll keyiso.spec)

list(APPEND SOURCE
    context.c
    crypt.c
    rpcsrv.c
    service.c
    keyiso.h)

add_library(keyiso MODULE
    ${SOURCE}
    keyiso.rc
    ${CMAKE_CURRENT_BINARY_DIR}/keyiso_s.c
    ${CMAKE_CURRENT_BINARY_DIR}/keyiso.def)

set_module_type(keyiso win32dll UNICODE)
target_link_libraries(keyiso wine ${PSEH_LIB})
add_importlibs(keyiso bcrypt advapi32 rpcrt4 msvcrt kernel32 ntdll)
add_pch(keyiso keyiso.h SOURCE)
add_cd_file(TARGET keyiso DESTINATION reactos/system32 FOR all)
