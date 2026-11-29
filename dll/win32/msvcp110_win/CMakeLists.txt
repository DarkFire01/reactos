
# Only win64 C++ names are exported, the def file spells them out
list(APPEND SOURCE
    msvcp110_win.c
    msvcp110_win.def)

add_library(msvcp110_win MODULE ${SOURCE} msvcp110_win.rc)
set_module_type(msvcp110_win win32dll ENTRYPOINT 0)
add_importlibs(msvcp110_win kernel32 ntdll)
add_cd_file(TARGET msvcp110_win DESTINATION reactos/system32 FOR all)
