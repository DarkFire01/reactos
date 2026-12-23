remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(coremessaging.dll coremessaging.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    buffer.cpp
    call.cpp
    conversation.cpp
    dispatcherqueue.cpp
    endpoint.cpp
    exports.cpp
    faces.cpp
    facesv1.cpp
    loop.cpp
    registrar.cpp
    transport.cpp
    windowid.cpp)

add_library(coremessaging MODULE
    ${SOURCE}
    coremessaging.rc
    ${CMAKE_CURRENT_BINARY_DIR}/coremessaging_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/coremessaging.def)

set_module_type(coremessaging win32dll UNICODE)
reactrtcpp_target(coremessaging)
target_link_libraries(coremessaging uuid)
add_importlibs(coremessaging combase ole32 user32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(coremessaging psdk reactrt_idl)
add_cd_file(TARGET coremessaging DESTINATION reactos/system32 FOR all)
add_registry_inf(coremessaging_reg.inf)
