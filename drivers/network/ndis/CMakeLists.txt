
include_directories(BEFORE include)
include_directories(xlate)
spec2def(ndis.sys ndis.spec ADD_IMPORTLIB)

add_definitions(
    -D_WIN32_WINNT=0x602
    -DNTDDI_VERSION=0x06020000
    -DNDIS_WRAPPER
    -DNDIS51
    -DNDIS51_MINIPORT
    -DNDIS_MINIPORT_DRIVER
    -DNDIS_LEGACY_DRIVER=1
    -DNDIS_LEGACY_MINIPORT=1
    -DNDIS_LEGACY_PROTOCOL=1)

list(APPEND SOURCE
    ndis/30stubs.c
    ndis/40stubs.c
    ndis/50stubs.c
    ndis/buffer.c
    ndis/cl.c
    ndis/cm.c
    ndis/co.c
    ndis/config.c
    ndis/control.c
    ndis/efilter.c
    ndis/guid.c
    ndis/hardware.c
    ndis/io.c
    ndis/main.c
    ndis/memory.c
    ndis/miniport.c
    ndis/miniport6.c
    ndis/misc.c
    ndis/mp5shim.c
    ndis/mpcore.c
    ndis/mpdata.c
    ndis/mpdma.c
    ndis/mphook.c
    ndis/mpif.c
    ndis/mpintr.c
    ndis/mpoid.c
    ndis/mpport.c
    ndis/mpsvc.c
    ndis/mpwdf.c
    ndis/mpwmi.c
    ndis/native80211.c
    ndis/nbl.c
    ndis/pro5shim.c
    ndis/pro6data.c
    ndis/protocol.c
    ndis/protocol6.c
    ndis/string.c
    ndis/time.c
    xlate/xlate.c
    include/ndissys.h)

add_library(ndis MODULE
    ${SOURCE}
    ndis.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ndis.def)

set_module_type(ndis kernelmodedriver)
add_importlibs(ndis ntoskrnl hal netio)
if(ARCH STREQUAL "i386")
    # The x86 kernel does not export memcmp
    target_link_libraries(ndis memcmp)
endif()
add_pch(ndis include/ndissys.h SOURCE)
add_cd_file(TARGET ndis DESTINATION reactos/system32/drivers FOR all)
