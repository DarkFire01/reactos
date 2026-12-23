remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.ui.xaml.phone.dll windows.ui.xaml.phone.spec)

list(APPEND SOURCE
    appbar.cpp
    common.cpp
    datepickerflyout.cpp
    datetimeflyout.cpp
    exports.cpp
    jumplist.cpp
    listpickerflyout.cpp
    loopingpeers.cpp
    loopingselector.cpp
    main.cpp
    navstagger.cpp
    navtransition.cpp
    pickerflyout.cpp
    pickerflyoutbase.cpp
    pivot.cpp
    timepickerflyout.cpp)

add_library(windows.ui.xaml.phone MODULE
    ${SOURCE}
    windows.ui.xaml.phone.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.ui.xaml.phone_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.ui.xaml.phone.def)

set_module_type(windows.ui.xaml.phone win32dll UNICODE)
reactrtcpp_target(windows.ui.xaml.phone)
target_link_libraries(windows.ui.xaml.phone uuid)
add_importlibs(windows.ui.xaml.phone combase user32 msvcrt kernel32 ntdll)
add_dependencies(windows.ui.xaml.phone psdk reactrt_idl)
add_cd_file(TARGET windows.ui.xaml.phone DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.ui.xaml.phone_reg.inf)
