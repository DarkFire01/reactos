spec2def(defaultprograms.cpl defaultprograms.spec)
remove_definitions(-D_WIN32_WINNT=0x502)
add_definitions(-D_WIN32_WINNT=0x600)

add_library(defaultprograms MODULE
    defaultprograms.cpp
    defaultprograms.rc
    ${CMAKE_CURRENT_BINARY_DIR}/defaultprograms.def)

set_module_type(defaultprograms cpl UNICODE)
target_link_libraries(defaultprograms appdark uuid)
add_importlibs(defaultprograms shell32 shlwapi ole32 advapi32 comctl32 user32 gdi32 uxtheme version msvcrt kernel32 ntdll)
add_cd_file(TARGET defaultprograms DESTINATION reactos/system32 FOR all)
