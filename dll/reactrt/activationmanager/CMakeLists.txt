remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(activationmanager.dll activationmanager.spec)

list(APPEND SOURCE
    application.cpp
    brokermanager.cpp
    launchargs.cpp
    main.cpp
    manager.cpp)

add_library(activationmanager MODULE
    ${SOURCE}
    activationmanager.rc
    ${CMAKE_CURRENT_BINARY_DIR}/activationmanager_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/activationmanager.def)

set_module_type(activationmanager win32dll UNICODE)
reactrtcpp_target(activationmanager)
target_link_libraries(activationmanager uuid)
add_importlibs(activationmanager kernel.appcore ole32 combase advapi32 msvcrt kernel32 ntdll)
add_dependencies(activationmanager psdk reactrt_idl)
add_cd_file(TARGET activationmanager DESTINATION reactos/system32 FOR all)
add_registry_inf(activationmanager_reg.inf)

add_executable(uwplaunch uwplaunch.cpp uwplaunch.rc)
set_module_type(uwplaunch win32cui UNICODE)
target_link_libraries(uwplaunch uuid)
add_importlibs(uwplaunch ole32 msvcrt kernel32 ntdll)
add_cd_file(TARGET uwplaunch DESTINATION reactos/system32 FOR all)
