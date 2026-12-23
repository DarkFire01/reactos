remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

list(APPEND SOURCE
    behavior.cpp
    forwarder.cpp
    main.cpp
    navigation.cpp
    servicehost.cpp
    windowmanagement.cpp)

add_executable(sihost ${SOURCE} sihost.rc)
set_module_type(sihost win32gui UNICODE)
reactrtcpp_target(sihost)
target_link_libraries(sihost uuid)
add_importlibs(sihost ole32 combase rpcrt4 advapi32 msvcrt kernel32 ntdll)
add_dependencies(sihost psdk)
add_cd_file(TARGET sihost DESTINATION reactos/system32 FOR all)
add_registry_inf(sihost_reg.inf)
