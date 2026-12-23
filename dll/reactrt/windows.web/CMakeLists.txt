remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.web.dll windows.web.spec)

list(APPEND SOURCE
    jsonarray.cpp
    jsonerror.cpp
    jsonobject.cpp
    jsonreader.cpp
    jsonvalue.cpp
    jsonwriter.cpp
    main.cpp)

add_library(windows.web MODULE
    ${SOURCE}
    windows.web.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.web_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.web.def)

set_module_type(windows.web win32dll UNICODE)
reactrtcpp_target(windows.web)
target_link_libraries(windows.web uuid)
add_importlibs(windows.web combase msvcrt kernel32 ntdll)
add_dependencies(windows.web psdk reactrt_idl)
add_cd_file(TARGET windows.web DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.web_reg.inf)
