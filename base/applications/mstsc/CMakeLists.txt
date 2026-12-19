add_executable(mstsc
    client/main.cpp
    client/settings.cpp
    client/files.cpp
    client/connection.rc)
add_dependencies(mstsc mstsax_headers mstscax)
target_include_directories(mstsc PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/client
    ${REACTOS_BINARY_DIR}/dll/win32/mstscax)
set_module_type(mstsc win32gui UNICODE)
target_link_libraries(mstsc uuid cpprt)
add_importlibs(mstsc ole32 oleaut32 shell32 comdlg32 advapi32 user32 gdi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET mstsc DESTINATION reactos/system32 FOR all)
