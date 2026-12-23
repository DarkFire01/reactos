# rometadata.dll: read-only ECMA-335 metadata through the CLR metadata interfaces

remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0x602 -DWINVER=0x602)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(rometadata.dll rometadata.spec)

list(APPEND SOURCE
    assembly.cpp
    dispenser.cpp
    image.cpp
    import.cpp
    tables.cpp
    util.cpp)

add_library(rometadata MODULE
    ${SOURCE}
    rometadata.rc
    ${CMAKE_CURRENT_BINARY_DIR}/rometadata.def)

set_module_type(rometadata win32dll UNICODE)
reactrtcpp_target(rometadata)
add_importlibs(rometadata msvcrt kernel32 ntdll)
add_dependencies(rometadata psdk reactrt_idl)
add_cd_file(TARGET rometadata DESTINATION reactos/system32 FOR all)

add_subdirectory(test)
