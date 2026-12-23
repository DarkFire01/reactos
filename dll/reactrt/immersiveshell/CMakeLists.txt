remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.immersiveshell.serviceprovider.dll windows.immersiveshell.serviceprovider.spec)

list(APPEND SOURCE
    controller.cpp
    main.cpp
    shell.cpp)

add_library(windows.immersiveshell.serviceprovider MODULE
    ${SOURCE}
    windows.immersiveshell.serviceprovider.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.immersiveshell.serviceprovider_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.immersiveshell.serviceprovider.def)

set_module_type(windows.immersiveshell.serviceprovider win32dll UNICODE)
reactrtcpp_target(windows.immersiveshell.serviceprovider)
target_link_libraries(windows.immersiveshell.serviceprovider uuid)
add_importlibs(windows.immersiveshell.serviceprovider coremessaging user32 ole32 combase msvcrt kernel32 ntdll)
add_dependencies(windows.immersiveshell.serviceprovider psdk reactrt_idl)
add_cd_file(TARGET windows.immersiveshell.serviceprovider DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.immersiveshell.serviceprovider_reg.inf)
