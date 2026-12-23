remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(threadpoolwinrt.dll threadpoolwinrt.spec)

list(APPEND SOURCE
    main.cpp
    pools.cpp
    signal.cpp
    timer.cpp
    workitem.cpp)

add_library(threadpoolwinrt MODULE
    ${SOURCE}
    threadpoolwinrt.rc
    ${CMAKE_CURRENT_BINARY_DIR}/threadpoolwinrt_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/threadpoolwinrt.def)

set_module_type(threadpoolwinrt win32dll UNICODE)
reactrtcpp_target(threadpoolwinrt)
target_link_libraries(threadpoolwinrt uuid)
add_importlibs(threadpoolwinrt combase msvcrt kernel32 ntdll)
add_dependencies(threadpoolwinrt psdk reactrt_idl)
add_cd_file(TARGET threadpoolwinrt DESTINATION reactos/system32 FOR all)
add_registry_inf(threadpoolwinrt_reg.inf)
