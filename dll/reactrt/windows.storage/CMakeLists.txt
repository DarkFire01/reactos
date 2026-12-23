remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.storage.dll windows.storage.spec)

list(APPEND SOURCE
    appuri.cpp
    common.cpp
    contentprops.cpp
    copy.cpp
    fileio.cpp
    filestream.cpp
    itemcore.cpp
    knownfolders.cpp
    lists.cpp
    main.cpp
    memorystream.cpp
    query.cpp
    queryoptions.cpp
    reference.cpp
    storageitem.cpp
    streamed.cpp
    streamoverras.cpp
    streamoverstream.cpp
    thumbnail.cpp)

add_library(windows.storage MODULE
    ${SOURCE}
    windows.storage.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.storage_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.storage.def)

set_module_type(windows.storage win32dll UNICODE)
reactrtcpp_target(windows.storage)
target_link_libraries(windows.storage uuid)
add_importlibs(windows.storage combase ole32 oleaut32 urlmon shell32 shlwapi propsys gdi32 user32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(windows.storage psdk reactrt_idl)
add_cd_file(TARGET windows.storage DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.storage_reg.inf)
