
remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.networking.connectivity.dll windows.networking.connectivity.spec)

list(APPEND SOURCE
    filter.cpp
    hostnames.cpp
    links.cpp
    main.cpp
    profile.cpp
    statics.cpp
    support.cpp)

add_library(windows.networking.connectivity MODULE
    ${SOURCE}
    windows.networking.connectivity.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.networking.connectivity_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.networking.connectivity.def)

set_module_type(windows.networking.connectivity win32dll UNICODE)
reactrtcpp_target(windows.networking.connectivity)
target_link_libraries(windows.networking.connectivity uuid)
add_importlibs(windows.networking.connectivity combase advapi32 iphlpapi dnsapi msvcrt kernel32 ntdll)
add_dependencies(windows.networking.connectivity psdk reactrt_idl)
add_cd_file(TARGET windows.networking.connectivity DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.networking.connectivity_reg.inf)
