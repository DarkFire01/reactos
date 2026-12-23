remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(appextension.dll appextension.spec)

list(APPEND SOURCE
    catalog.cpp
    main.cpp)

add_library(appextension MODULE
    ${SOURCE}
    appextension.rc
    ${CMAKE_CURRENT_BINARY_DIR}/appextension_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/appextension.def)

set_module_type(appextension win32dll UNICODE)
reactrtcpp_target(appextension)
target_link_libraries(appextension uuid)
add_importlibs(appextension combase advapi32 msvcrt kernel32 ntdll)
add_dependencies(appextension psdk reactrt_idl)
add_cd_file(TARGET appextension DESTINATION reactos/system32 FOR all)
add_registry_inf(appextension_reg.inf)
