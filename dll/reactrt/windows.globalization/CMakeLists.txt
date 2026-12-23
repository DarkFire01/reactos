remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.globalization.dll windows.globalization.spec)

list(APPEND SOURCE
    applicationlanguages.cpp
    bcp47.cpp
    calendar.cpp
    calendartables.cpp
    collation.cpp
    collationtables.cpp
    common.cpp
    datetimeformatter.cpp
    identifiers.cpp
    language.cpp
    locale.cpp
    main.cpp
    numberformatter.cpp
    numerals.cpp
    preferences.cpp
    region.cpp
    textgenerators.cpp
    timezone.cpp
    unicodecharacters.cpp
    unicodetables.cpp
    wordbreaker.cpp
    wordsegmenter.cpp)

add_library(windows.globalization MODULE
    ${SOURCE}
    windows.globalization.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.globalization_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.globalization.def)

set_module_type(windows.globalization win32dll UNICODE)
reactrtcpp_target(windows.globalization)
target_link_libraries(windows.globalization uuid)
add_delay_importlibs(windows.globalization bcp47langs winlangdb)
add_importlibs(windows.globalization combase user32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(windows.globalization psdk reactrt_idl)
add_cd_file(TARGET windows.globalization DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.globalization_reg.inf)
