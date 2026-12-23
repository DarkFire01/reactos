remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.applicationmodel.datatransfer.dll windows.applicationmodel.datatransfer.spec)

list(APPEND SOURCE
    clipboard.cpp
    collections.cpp
    dragdrop.cpp
    format.cpp
    main.cpp
    package.cpp
    propertyset.cpp
    statics.cpp)

add_library(windows.applicationmodel.datatransfer MODULE
    ${SOURCE}
    windows.applicationmodel.datatransfer.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.applicationmodel.datatransfer_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.applicationmodel.datatransfer.def)

set_module_type(windows.applicationmodel.datatransfer win32dll UNICODE)
reactrtcpp_target(windows.applicationmodel.datatransfer)
target_link_libraries(windows.applicationmodel.datatransfer uuid)
add_importlibs(windows.applicationmodel.datatransfer combase ole32 user32 gdi32 shell32 shcore windowscodecs msvcrt kernel32 ntdll)
add_dependencies(windows.applicationmodel.datatransfer psdk reactrt_idl)
add_cd_file(TARGET windows.applicationmodel.datatransfer DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.applicationmodel.datatransfer_reg.inf)
