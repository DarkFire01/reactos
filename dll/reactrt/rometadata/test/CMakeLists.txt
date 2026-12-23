# Compares rometadata.dll with Windows' copy; runs on Windows only and is not put on the CD

add_executable(mdcompare mdcompare.cpp)
set_module_type(mdcompare win32cui UNICODE)
target_link_libraries(mdcompare uuid)
reactrtcpp_target(mdcompare)
add_importlibs(mdcompare oleaut32 msvcrt kernel32 ntdll)
add_dependencies(mdcompare psdk reactrt_idl)
