
include_directories(
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/subsys
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl
    ${CMAKE_CURRENT_BINARY_DIR})

add_rpc_files(server ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/svcctl.idl)

list(APPEND SOURCE
    config.c
    controlset.c
    database.c
    driver.c
    failure.c
    groupdb.c
    lock.c
    notify.c
    rpcserver.c
    security.c
    services.c
    servicesid.c
    services.h
    ${CMAKE_CURRENT_BINARY_DIR}/svcctl_s.c)

# The UMDF driver manager is C++, so it stays out of the C precompiled header
add_library(wudfdm STATIC wudfdm.cpp wudfdmhost.cpp wudfdmlpc.cpp wudfdmpolicy.cpp wudfdmp.h wudfdmpolicy.h)
target_compile_definitions(wudfdm PRIVATE _WIN32_WINNT=0x601 WINVER=0x601 UNICODE _UNICODE)
target_include_directories(wudfdm PRIVATE ${REACTOS_SOURCE_DIR}/sdk/include/reactos/wudf)
add_dependencies(wudfdm psdk)

add_executable(services ${SOURCE} services.rc)
target_link_libraries(services wudfdm ${PSEH_LIB})

set_module_type(services win32gui UNICODE)
add_importlibs(services userenv user32 advapi32 advapi32_vista rpcrt4 msvcrt kernel32 ntdll)
add_pch(services services.h SOURCE)
add_cd_file(TARGET services DESTINATION reactos/system32 FOR all)
