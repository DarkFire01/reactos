remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../include)

spec2def(inputservice.dll inputservice.spec)

list(APPEND SOURCE
    processor.cpp
    service.cpp)

add_library(inputservice MODULE
    ${SOURCE}
    inputservice.rc
    ${CMAKE_CURRENT_BINARY_DIR}/inputservice_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/inputservice.def)

set_module_type(inputservice win32dll UNICODE)
reactrtcpp_target(inputservice)
target_link_libraries(inputservice uuid)
add_importlibs(inputservice ole32 advapi32 user32 msvcrt kernel32 ntdll)
add_dependencies(inputservice psdk)
add_cd_file(TARGET inputservice DESTINATION reactos/system32 FOR all)
add_registry_inf(inputservice_reg.inf)
