remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.web.http.dll windows.web.http.spec)

list(APPEND SOURCE
    client.cpp
    content.cpp
    filter.cpp
    headers.cpp
    main.cpp
    message.cpp
    method.cpp
    transport.cpp
    util.cpp
    values.cpp)

add_library(windows.web.http MODULE
    ${SOURCE}
    windows.web.http.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.web.http_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.web.http.def)

set_module_type(windows.web.http win32dll UNICODE)
reactrtcpp_target(windows.web.http)
target_link_libraries(windows.web.http uuid)
add_importlibs(windows.web.http winhttp combase msvcrt kernel32 ntdll)
add_dependencies(windows.web.http psdk reactrt_idl)
add_cd_file(TARGET windows.web.http DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.web.http_reg.inf)
