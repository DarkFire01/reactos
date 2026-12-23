remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(rmclient.dll rmclient.spec)

list(APPEND SOURCE
    main.cpp
    memorymanager.cpp)

add_library(rmclient MODULE
    ${SOURCE}
    rmclient.rc
    ${CMAKE_CURRENT_BINARY_DIR}/rmclient_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/rmclient.def)

set_module_type(rmclient win32dll UNICODE)
reactrtcpp_target(rmclient)
target_link_libraries(rmclient uuid)
add_importlibs(rmclient combase msvcrt kernel32 ntdll)
add_dependencies(rmclient psdk reactrt_idl)
add_cd_file(TARGET rmclient DESTINATION reactos/system32 FOR all)
add_registry_inf(rmclient_reg.inf)
