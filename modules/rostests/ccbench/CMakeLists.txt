add_executable(ccbench ccbench.c)
set_module_type(ccbench win32cui)
add_importlibs(ccbench msvcrt kernel32 ntdll)
