remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../include)

add_executable(textinputhost main.cpp textinputhost.rc)
set_module_type(textinputhost win32gui UNICODE)
add_importlibs(textinputhost user32 gdi32 msvcrt kernel32)
add_dependencies(textinputhost psdk)
add_cd_file(TARGET textinputhost DESTINATION reactos/system32 FOR all)
