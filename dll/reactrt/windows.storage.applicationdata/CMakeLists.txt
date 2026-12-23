remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.storage.applicationdata.dll windows.storage.applicationdata.spec)

list(APPEND SOURCE
    applicationdata.cpp
    container.cpp
    values.cpp)

add_library(windows.storage.applicationdata MODULE
    ${SOURCE}
    windows.storage.applicationdata.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.storage.applicationdata_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.storage.applicationdata.def)

set_module_type(windows.storage.applicationdata win32dll UNICODE)
reactrtcpp_target(windows.storage.applicationdata)
target_link_libraries(windows.storage.applicationdata uuid)
add_importlibs(windows.storage.applicationdata kernel.appcore combase ole32 msvcrt kernel32 ntdll)
add_delay_importlibs(windows.storage.applicationdata shell32)
add_dependencies(windows.storage.applicationdata psdk reactrt_idl)
add_cd_file(TARGET windows.storage.applicationdata DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.storage.applicationdata_reg.inf)
