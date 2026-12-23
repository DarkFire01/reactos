remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.ui.dll windows.ui.spec)

# Windows.UI.dll is also the PSFactoryBuffer for the settings event handlers
generate_idl_iids(uiproxy.idl)
add_rpcproxy_files(uiproxy.idl)
set_source_files_properties(
    ${CMAKE_CURRENT_BINARY_DIR}/uiproxy_p.c
    ${CMAKE_CURRENT_BINARY_DIR}/proxy.dlldata.c
    PROPERTIES COMPILE_DEFINITIONS "PROXY_DELEGATION;PROXY_CLSID=CLSID_WindowsUIProxyStub;ENTRY_PREFIX=WindowsUiProxy")

list(APPEND SOURCE
    contentbridge.cpp
    coreinput.cpp
    coreinternal.cpp
    coresite.cpp
    corewindow.cpp
    cursor.cpp
    devicesinput.cpp
    dispatcher.cpp
    eventargs.cpp
    exports.cpp
    gesture.cpp
    haptics.cpp
    inputhaptics.cpp
    interactivedevice.cpp
    keyinterceptor.cpp
    main.cpp
    navigation.cpp
    physicalgesture.cpp
    pointer.cpp
    pointervisualization.cpp
    radialcontroller.cpp
    resizemanager.cpp
    settingswatch.cpp
    uicontext.cpp
    uisettings.cpp
    viewmanagement.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/uiproxy_i.c
    ${CMAKE_CURRENT_BINARY_DIR}/uiproxy_p.c
    ${CMAKE_CURRENT_BINARY_DIR}/proxy.dlldata.c)

add_library(windows.ui MODULE
    ${SOURCE}
    windows.ui.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.ui_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.ui.def)

set_module_type(windows.ui win32dll UNICODE)
reactrtcpp_target(windows.ui)
target_link_libraries(windows.ui uuid ${PSEH_LIB})
add_importlibs(windows.ui rpcrt4 combase ole32 oleaut32 user32 gdi32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(windows.ui psdk reactrt_idl)
add_cd_file(TARGET windows.ui DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.ui_reg.inf)
