
add_executable(klist klist.c klist.rc)
set_module_type(klist win32cui UNICODE)
target_link_libraries(klist conutils ${PSEH_LIB})
add_importlibs(klist secur32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET klist DESTINATION reactos/system32 FOR all)
