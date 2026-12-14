
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/dll/devmgr)

add_executable(devmgmt devmgmt.c devmgmt.rc)
set_module_type(devmgmt win32gui UNICODE)
target_link_libraries(devmgmt appdark)
add_importlibs(devmgmt devmgr user32 gdi32 msvcrt kernel32)
add_cd_file(TARGET devmgmt DESTINATION reactos/system32 FOR all)
