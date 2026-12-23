remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.energy.dll windows.energy.spec)

list(APPEND SOURCE
    displayrequest.cpp
    main.cpp
    powermanager.cpp)

add_library(windows.energy MODULE
    ${SOURCE}
    windows.energy.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.energy_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.energy.def)

set_module_type(windows.energy win32dll UNICODE)
reactrtcpp_target(windows.energy)
target_link_libraries(windows.energy uuid)
add_importlibs(windows.energy combase msvcrt kernel32 ntdll)
add_dependencies(windows.energy psdk reactrt_idl)
add_cd_file(TARGET windows.energy DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.energy_reg.inf)
