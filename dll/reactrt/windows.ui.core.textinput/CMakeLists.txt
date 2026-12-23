remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.ui.core.textinput.dll windows.ui.core.textinput.spec)

list(APPEND SOURCE
    editcontext.cpp
    imeengine.cpp
    inputmethod.cpp
    inputview.cpp
    keyboardview.cpp
    main.cpp
    producer.cpp
    producersite.cpp
    servicesmanager.cpp)

add_library(windows.ui.core.textinput MODULE
    ${SOURCE}
    windows.ui.core.textinput.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.ui.core.textinput_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.ui.core.textinput.def)

set_module_type(windows.ui.core.textinput win32dll UNICODE)
reactrtcpp_target(windows.ui.core.textinput)
target_link_libraries(windows.ui.core.textinput uuid)
add_importlibs(windows.ui.core.textinput combase imm32 comctl32 user32 gdi32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(windows.ui.core.textinput psdk reactrt_idl)
add_cd_file(TARGET windows.ui.core.textinput DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.ui.core.textinput_reg.inf)
