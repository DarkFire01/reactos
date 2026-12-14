project(SHELL)

add_definitions(
    -DUNICODE
    -D_UNICODE)

list(APPEND SOURCE
    ACLCustomMRU.cpp
    aclhistory.cpp
    aclistisf.cpp
    aclmulti.cpp
    CBandProxy.cpp
    CAutoComplete.cpp
    CISFBand.cpp
    CProgressDialog.cpp
    CUserAssist.cpp
    regtreeoptions.cpp
    shelluiobj.cpp
    shellui.h)

list(APPEND PCH_SKIP_SOURCE
    UserAssistLog.cpp)

add_library(shellui OBJECT ${SOURCE} ${PCH_SKIP_SOURCE})
target_link_libraries(shellui PRIVATE atl_classes)
add_dependencies(shellui xdk psdk)
add_pch(shellui shellui.h "${PCH_SKIP_SOURCE}")

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(shellui PRIVATE -Wno-unused-but-set-variable)
endif()
