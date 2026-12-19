
spec2def(WppRecorderUM.dll wpprecorderum.spec ADD_IMPORTLIB)

add_library(wpprecorderum MODULE
    wpprecorderum.c
    wpprecorderum.rc
    ${CMAKE_CURRENT_BINARY_DIR}/WppRecorderUM.def)

set_module_type(wpprecorderum win32dll UNICODE ENTRYPOINT 0)
set_target_properties(wpprecorderum PROPERTIES OUTPUT_NAME "WppRecorderUM")
target_compile_definitions(wpprecorderum PRIVATE _WIN32_WINNT=0xA00 WINVER=0xA00)
add_importlibs(wpprecorderum advapi32 kernel32 ntdll)
add_cd_file(TARGET wpprecorderum DESTINATION reactos/system32 FOR all)
