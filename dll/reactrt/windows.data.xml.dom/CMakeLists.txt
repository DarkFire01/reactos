remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.data.xml.dom.dll windows.data.xml.dom.spec)

list(APPEND SOURCE
    document.cpp
    lists.cpp
    main.cpp
    node.cpp
    parser.cpp
    settings.cpp
    tree.cpp
    writer.cpp
    xpath.cpp)

add_library(windows.data.xml.dom MODULE
    ${SOURCE}
    windows.data.xml.dom.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.data.xml.dom_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.data.xml.dom.def)

set_module_type(windows.data.xml.dom win32dll UNICODE)
reactrtcpp_target(windows.data.xml.dom)
target_link_libraries(windows.data.xml.dom uuid)
add_importlibs(windows.data.xml.dom combase ole32 shcore msvcrt kernel32 ntdll)
add_dependencies(windows.data.xml.dom psdk reactrt_idl)
add_cd_file(TARGET windows.data.xml.dom DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.data.xml.dom_reg.inf)
