
remove_definitions(-D_WIN32_WINNT=0x502)

set(NETCX_DIR ${CMAKE_CURRENT_SOURCE_DIR}/netcx)
set(NETCX_REACTOS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/reactos)

set(NETCX_DEFINITIONS
    _KERNEL_MODE
    NO_EXTRA_KERNEL_LIST_ENTRY_CHECKS
    NETCX_KMDF=1
    NDIS_MINIPORT_DRIVER=1
    NDIS689_MINIPORT=1
    NDIS_WDF=1
    NETCX_ADAPTER_2
    NET_VERSION_MAJOR=2
    NET_VERSION_MINOR=6
    NET_EVERYTHING_ALWAYS_AVAILABLE
    _WIN32_WINNT=0x0A00
    WINVER=0x0A00
    NTDDI_VERSION=0x0A000010
    POOL_NX_OPTIN=1
    WDF_DEVICE_NO_WDMSEC_H)

set(NETCX_INCLUDES
    ${NETCX_REACTOS_DIR}/inc
    ${NETCX_DIR}/inc/private
    ${NETCX_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/rtl/inc
    ${NETCX_DIR}/adapter
    ${NETCX_DIR}/adapter/ndisminiport
    ${NETCX_DIR}/adapter/statemachines
    ${NETCX_DIR}/ec/inc
    ${NETCX_DIR}/statistics
    ${NETCX_DIR}/translator
    ${NETCX_DIR}/translator/checksum
    ${NETCX_DIR}/translator/coalescing
    ${NETCX_DIR}/translator/framelayout
    ${NETCX_DIR}/translator/metadata
    ${NETCX_DIR}/translator/segmentation
    ${NETCX_DIR}/bm
    ${REACTOS_SOURCE_DIR}/sdk/include/ddk/netcx/kmdf/adapter/2.4
    ${REACTOS_SOURCE_DIR}/sdk/include/ddk/netcx/shared/1.0
    ${REACTOS_SOURCE_DIR}/sdk/include/wdf/kmdf/1.33
    ${REACTOS_SOURCE_DIR}/sdk/lib/drivers/wdf/shared/inc/private/common
    ${REACTOS_SOURCE_DIR}/sdk/lib/drivers/wdf/kmdf/inc/private
    ${REACTOS_SOURCE_DIR}/sdk/include/c++)

# Upstream code is C++17 and leans on a few MSVC defaults
function(netcx_setup TARGET)
    set_target_properties(${TARGET} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    target_compile_definitions(${TARGET} PRIVATE ${NETCX_DEFINITIONS})
    target_include_directories(${TARGET} BEFORE PRIVATE ${ARGN} ${NETCX_INCLUDES})
    if(MSVC)
        target_compile_options(${TARGET} PRIVATE /FInetcxreactos.h /Zc:__cplusplus /wd4189 /wd4312 /wd4005 /wd4065 /wd4146 /wd4267 /wd4302 /wd4310 /wd4389 /wd4456 /wd4457 /wd4458 /wd4459)
    endif()
    add_dependencies(${TARGET} bugcodes xdk)
endfunction()

list(APPEND ADAPTER_SOURCE
    ${NETCX_DIR}/adapter/adapterpnppower.cpp
    ${NETCX_DIR}/adapter/deviceinterfacenotification.cpp
    ${NETCX_DIR}/adapter/devicepnppower.cpp
    ${NETCX_DIR}/adapter/executioncontextwrapper.cpp
    ${NETCX_DIR}/adapter/nxadapter.cpp
    ${NETCX_DIR}/adapter/nxadapterapi.cpp
    ${NETCX_DIR}/adapter/nxadaptercollection.cpp
    ${NETCX_DIR}/adapter/nxadapterdriverapi.cpp
    ${NETCX_DIR}/adapter/nxadapterextension.cpp
    ${NETCX_DIR}/adapter/nxadapterextensionapi.cpp
    ${NETCX_DIR}/adapter/nxbufferqueue.cpp
    ${NETCX_DIR}/adapter/nxbufferqueueapi.cpp
    ${NETCX_DIR}/adapter/nxconfiguration.cpp
    ${NETCX_DIR}/adapter/nxconfigurationapi.cpp
    ${NETCX_DIR}/adapter/nxdefaultdatapath.cpp
    ${NETCX_DIR}/adapter/nxdevice.cpp
    ${NETCX_DIR}/adapter/nxdeviceapi.cpp
    ${NETCX_DIR}/adapter/nxdriver.cpp
    ${NETCX_DIR}/adapter/nxexecutioncontext.cpp
    ${NETCX_DIR}/adapter/nxexecutioncontextapi.cpp
    ${NETCX_DIR}/adapter/nxexecutioncontexttask.cpp
    ${NETCX_DIR}/adapter/nxextension.cpp
    ${NETCX_DIR}/adapter/nxmemoryapi.cpp
    ${NETCX_DIR}/adapter/nxoffload.cpp
    ${NETCX_DIR}/adapter/nxpowerpolicyapi.cpp
    ${NETCX_DIR}/adapter/nxqueue.cpp
    ${NETCX_DIR}/adapter/nxqueueapi.cpp
    ${NETCX_DIR}/adapter/nxqueueverifier.cpp
    ${NETCX_DIR}/adapter/nxutility.cpp
    ${NETCX_DIR}/adapter/resetinterface.cpp
    ${NETCX_DIR}/adapter/verifier.cpp
    ${NETCX_DIR}/adapter/version.cpp
    ${NETCX_DIR}/adapter/config/netclientdriverconfigurationimpl.cpp
    ${NETCX_DIR}/adapter/extension/nxextensionlayout.cpp
    ${NETCX_DIR}/adapter/idle/idlestatemachine.cpp
    ${NETCX_DIR}/adapter/idle/powerreferenceholder.cpp
    ${NETCX_DIR}/adapter/km/deviceinterfacenotificationkm.cpp
    ${NETCX_DIR}/adapter/km/nxadapterkm.cpp
    ${NETCX_DIR}/adapter/km/nxmemorykm.cpp
    ${NETCX_DIR}/adapter/km/resetinterfacekm.cpp
    ${NETCX_DIR}/adapter/monitor/nxpacketmonitor.cpp
    ${NETCX_DIR}/adapter/ndisminiport/nxndisminiport.cpp
    ${NETCX_DIR}/adapter/ndisminiport/nxndisminiportkm.cpp
    ${NETCX_DIR}/adapter/ndisminiport/km/ndisminiportcharacteristicskm.cpp
    ${NETCX_DIR}/adapter/ndisminiport/km/ndiswdfcharacteristicskm.cpp
    ${NETCX_DIR}/adapter/ndisminiport/km/nxndispnppowerkm.cpp
    ${NETCX_DIR}/adapter/powerpolicy/nxidlerestrictions.cpp
    ${NETCX_DIR}/adapter/powerpolicy/nxpowerentry.cpp
    ${NETCX_DIR}/adapter/powerpolicy/nxpowerlist.cpp
    ${NETCX_DIR}/adapter/powerpolicy/nxpoweroffload.cpp
    ${NETCX_DIR}/adapter/powerpolicy/nxpowerpolicy.cpp
    ${NETCX_DIR}/adapter/powerpolicy/nxpowerreference.cpp
    ${NETCX_DIR}/adapter/powerpolicy/nxwakereason.cpp
    ${NETCX_DIR}/adapter/powerpolicy/nxwakesource.cpp
    ${NETCX_DIR}/adapter/queue/queue.cpp
    ${NETCX_DIR}/adapter/rxscaling/nxrxscaling.cpp
    ${NETCX_DIR}/adapter/types/nxadapterextensiontypes.cpp
    ${NETCX_DIR}/adapter/types/nxadaptertypes.cpp
    reactos/irphandler.cpp
    reactos/kpushlock.cpp
    reactos/kregkey.cpp)

list(APPEND BM_SOURCE
    ${NETCX_DIR}/bm/buffermanager.cpp
    ${NETCX_DIR}/bm/bufferpool.cpp
    ${NETCX_DIR}/bm/commonbuffervector.cpp
    ${NETCX_DIR}/bm/dmaallocator.cpp
    ${NETCX_DIR}/bm/ibuffervector.cpp
    ${NETCX_DIR}/bm/netclientbufferimpl.cpp
    ${NETCX_DIR}/bm/nonpagedallocator.cpp
    ${NETCX_DIR}/bm/nonpagedbuffervector.cpp)

list(APPEND EC_SOURCE
    ${NETCX_DIR}/ec/lib/activelist.cpp
    ${NETCX_DIR}/ec/lib/activitytracker.cpp
    ${NETCX_DIR}/ec/lib/cpuknobs.cpp
    ${NETCX_DIR}/ec/lib/dispatcher.cpp
    ${NETCX_DIR}/ec/lib/dispatchersubsystem.cpp
    ${NETCX_DIR}/ec/lib/dispatcherworker.cpp
    ${NETCX_DIR}/ec/lib/dispatchtableeckm.cpp
    ${NETCX_DIR}/ec/lib/executioncontext.cpp
    ${NETCX_DIR}/ec/lib/executioncontextstatistics.cpp
    ${NETCX_DIR}/ec/lib/irqlcontroller.cpp
    ${NETCX_DIR}/ec/lib/notificationreserved.cpp
    ${NETCX_DIR}/ec/lib/passivelevelknobs.cpp
    ${NETCX_DIR}/ec/lib/pollreserved.cpp
    ${NETCX_DIR}/ec/lib/thread.cpp
    ${NETCX_DIR}/ec/lib/timebudget.cpp
    ${NETCX_DIR}/ec/lib/timebudgetwarninglogger.cpp
    ${NETCX_DIR}/statistics/histogram.cpp
    ${NETCX_DIR}/statistics/histogramapi.cpp
    ${NETCX_DIR}/statistics/histogramhub.cpp
    reactos/kloader.cpp)

list(APPEND TRANSLATOR_SOURCE
    ${NETCX_DIR}/translator/checksum/checksum.cpp
    ${NETCX_DIR}/translator/checksum/km/checksumkm.cpp
    ${NETCX_DIR}/translator/coalescing/km/coalescingkm.cpp
    ${NETCX_DIR}/translator/framelayout/layer2layout.cpp
    ${NETCX_DIR}/translator/framelayout/layer3layout.cpp
    ${NETCX_DIR}/translator/framelayout/layer4layout.cpp
    ${NETCX_DIR}/translator/framelayout/layoutparser.cpp
    ${NETCX_DIR}/translator/metadata/metadatatranslator.cpp
    ${NETCX_DIR}/translator/nxbouncebufferpool.cpp
    ${NETCX_DIR}/translator/nxdma.cpp
    ${NETCX_DIR}/translator/nxnbldatapath.cpp
    ${NETCX_DIR}/translator/nxnblqueue.cpp
    ${NETCX_DIR}/translator/nxnbltranslation.cpp
    ${NETCX_DIR}/translator/nxoffload.cpp
    ${NETCX_DIR}/translator/nxoffloadv1.cpp
    ${NETCX_DIR}/translator/nxpacketlayout.cpp
    ${NETCX_DIR}/translator/nxringbuffer.cpp
    ${NETCX_DIR}/translator/nxringcontext.cpp
    ${NETCX_DIR}/translator/nxrxxlat.cpp
    ${NETCX_DIR}/translator/nxstatistics.cpp
    ${NETCX_DIR}/translator/nxtranslationapp.cpp
    ${NETCX_DIR}/translator/nxtxdemux.cpp
    ${NETCX_DIR}/translator/nxtxxlat.cpp
    ${NETCX_DIR}/translator/queue.cpp
    ${NETCX_DIR}/translator/queuecontrol.cpp
    ${NETCX_DIR}/translator/rxscaling.cpp
    ${NETCX_DIR}/translator/segmentation/km/segmentationkm.cpp
    ${NETCX_DIR}/translator/segmentation/segmentation.cpp
    ${NETCX_DIR}/translator/txpeeraddressdemux.cpp
    ${NETCX_DIR}/translator/txpeerdemuxtable.cpp
    ${NETCX_DIR}/translator/txscaling.cpp
    ${NETCX_DIR}/translator/txuserprioritydemux.cpp
    ${NETCX_DIR}/translator/txwmminfodemux.cpp)

list(APPEND REACTOS_SOURCE
    reactos/ndisfallback.cpp
    reactos/netcxrt.cpp
    reactos/nxperftuner.cpp
    reactos/offloadlib.cpp
    reactos/smfx/smfx.cpp)

# No tracewpp here, so every trace header the sources pull in maps to one shim
set(NETCX_TMH_DIR ${CMAKE_CURRENT_BINARY_DIR}/tmh)
file(GLOB_RECURSE _tmh_users ${NETCX_DIR}/*.cpp ${NETCX_DIR}/*.hpp ${NETCX_DIR}/*.h)
foreach(_source ${_tmh_users})
    file(STRINGS ${_source} _tmh_lines REGEX "^#include \"[A-Za-z0-9_]+\\.tmh\"")
    foreach(_line ${_tmh_lines})
        string(REGEX REPLACE "^#include \"([A-Za-z0-9_]+\\.tmh)\".*" "\\1" _tmh "${_line}")
        if(NOT EXISTS ${NETCX_TMH_DIR}/${_tmh})
            file(WRITE ${NETCX_TMH_DIR}/${_tmh} "#include <netcxwpp.h>\n")
        endif()
    endforeach()
endforeach()
list(APPEND NETCX_INCLUDES ${NETCX_TMH_DIR})

# Each upstream component resolves its own "precompiled.hpp"
add_library(netcx_adapter STATIC ${ADAPTER_SOURCE})
netcx_setup(netcx_adapter ${NETCX_DIR}/adapter/ndisminiport/km)

add_library(netcx_bm STATIC ${BM_SOURCE})
netcx_setup(netcx_bm)

add_library(netcx_ec STATIC ${EC_SOURCE})
netcx_setup(netcx_ec ${NETCX_DIR}/ec/lib/km ${NETCX_DIR}/ec/lib)

add_library(netcx_translator STATIC ${TRANSLATOR_SOURCE})
netcx_setup(netcx_translator)

add_library(netcx_reactos STATIC ${REACTOS_SOURCE})
netcx_setup(netcx_reactos)

add_library(netadaptercx MODULE
    reactos/netadaptercx.rc)

set_module_type(netadaptercx kmdfdriver)
set_target_properties(netadaptercx PROPERTIES LINKER_LANGUAGE CXX)
target_link_libraries(netadaptercx
    netcx_adapter
    netcx_translator
    netcx_bm
    netcx_ec
    netcx_reactos
    ntoskrnl_vista
    libcntpr
    ${PSEH_LIB})
add_importlibs(netadaptercx ndis netio ntoskrnl hal)
add_cd_file(TARGET netadaptercx DESTINATION reactos/system32/drivers NO_CAB FOR all)
