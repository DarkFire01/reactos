remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

# Package installation and registration, shared by appxreg and a future Windows.Management.Deployment.PackageManager
list(APPEND SOURCE
    activation.cpp
    alias.cpp
    capability.cpp
    container.cpp
    deploy.cpp
    identity.cpp
    manifest.cpp
    package.cpp
    store.cpp
    util.cpp)

add_library(appxdeploy STATIC ${SOURCE})
reactrtcpp_target(appxdeploy)
target_include_directories(appxdeploy PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(appxdeploy minizip zlib)
add_dependencies(appxdeploy psdk)

add_executable(appxreg appxreg.cpp appxreg.rc)
set_module_type(appxreg win32cui UNICODE)
reactrtcpp_target(appxreg)
target_link_libraries(appxreg appxdeploy)
add_importlibs(appxreg kernel.appcore advapi32 ole32 xmllite bcrypt msvcrt kernel32 ntdll)
add_cd_file(TARGET appxreg DESTINATION reactos/system32 FOR all)
