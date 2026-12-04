
add_subdirectory(afd)
add_subdirectory(dd)
add_subdirectory(ndis)
add_subdirectory(ndisuio)
if(ARCH STREQUAL "amd64" OR ARCH STREQUAL "arm64")
    add_subdirectory(netadaptercx)
endif()
add_subdirectory(netio)
add_subdirectory(tcpip)
add_subdirectory(tdi)

add_subdirectory(wdiwifi)
add_subdirectory(wificx)
