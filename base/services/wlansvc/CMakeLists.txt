
include_directories(
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/drivers/ndisuio)
add_rpc_files(server ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/wlansvc.idl)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/wlansvc_s.c
    APPEND DEPENDS
        ${REACTOS_SOURCE_DIR}/sdk/include/psdk/windot11.h
        ${REACTOS_SOURCE_DIR}/sdk/include/psdk/ntddndis.h)

list(APPEND SOURCE
    device.c
    supplicant.c
    wlansvc.c
    rpcserver.c
    precomp.h
    ${CMAKE_CURRENT_BINARY_DIR}/wlansvc_s.c)

add_executable(wlansvc ${SOURCE} wlansvc.rc)

if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
    target_compile_options(wlansvc PRIVATE "-Wno-cast-calling-convention")
endif()

if(NOT MSVC)
    target_link_libraries(wlansvc ${PSEH_LIB})
endif()

set_module_type(wlansvc win32cui UNICODE)
add_importlibs(wlansvc advapi32 rpcrt4 iphlpapi bcrypt msvcrt kernel32 ntdll)
add_pch(wlansvc precomp.h SOURCE)
add_cd_file(TARGET wlansvc DESTINATION reactos/system32 FOR all)
