remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(inputhost.dll inputhost.spec)

list(APPEND SOURCE
    ctrlnav.c
    inputobjects.cpp
    inputsite.cpp
    inputsystem.cpp
    main.cpp)

add_library(inputhost MODULE
    ${SOURCE}
    inputhost.rc
    ${CMAKE_CURRENT_BINARY_DIR}/inputhost_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/inputhost.def)

set_module_type(inputhost win32dll UNICODE)
reactrtcpp_target(inputhost)
target_link_libraries(inputhost uuid)
add_importlibs(inputhost win32u user32 uiautomationcore combase msvcrt kernel32 ntdll)
add_dependencies(inputhost psdk reactrt_idl)
add_cd_file(TARGET inputhost DESTINATION reactos/system32 FOR all)
add_registry_inf(inputhost_reg.inf)
