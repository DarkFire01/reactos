remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(iertutil.dll iertutil.spec)

list(APPEND SOURCE
    decoder.cpp
    escape.cpp
    main.cpp
    private.cpp
    uri.cpp)

add_library(iertutil MODULE
    ${SOURCE}
    iertutil.rc
    ${CMAKE_CURRENT_BINARY_DIR}/iertutil_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/iertutil.def)

set_module_type(iertutil win32dll UNICODE)
reactrtcpp_target(iertutil)
target_link_libraries(iertutil uuid)
add_importlibs(iertutil urlmon combase oleaut32 msvcrt kernel32 ntdll)
add_dependencies(iertutil psdk reactrt_idl)
add_cd_file(TARGET iertutil DESTINATION reactos/system32 FOR all)
add_registry_inf(iertutil_reg.inf)
