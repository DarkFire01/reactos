remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(graphicscapture.dll graphicscapture.spec)

list(APPEND SOURCE
    dwmclient.cpp
    framepool.cpp
    item.cpp
    main.cpp
    session.cpp)

add_library(graphicscapture MODULE
    ${SOURCE}
    graphicscapture.rc
    ${CMAKE_CURRENT_BINARY_DIR}/graphicscapture_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/graphicscapture.def)

set_module_type(graphicscapture win32dll UNICODE)
reactrtcpp_target(graphicscapture)
target_link_libraries(graphicscapture uuid)
add_importlibs(graphicscapture combase user32 msvcrt kernel32 ntdll)
add_dependencies(graphicscapture psdk d3d_idl_headers reactrt_idl)
add_cd_file(TARGET graphicscapture DESTINATION reactos/system32 FOR all)
add_registry_inf(graphicscapture_reg.inf)
