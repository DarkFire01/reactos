remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../include)

spec2def(textinputframework.dll textinputframework.spec)

add_library(textinputframework MODULE
    server.cpp
    textinputframework.rc
    ${CMAKE_CURRENT_BINARY_DIR}/textinputframework_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/textinputframework.def)

set_module_type(textinputframework win32dll UNICODE)
reactrtcpp_target(textinputframework)
target_link_libraries(textinputframework uuid)
add_importlibs(textinputframework user32 msvcrt kernel32 ntdll)
add_dependencies(textinputframework psdk)
add_cd_file(TARGET textinputframework DESTINATION reactos/system32 FOR all)
