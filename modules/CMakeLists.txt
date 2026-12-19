
option(ENABLE_ROSAPPS "Enable building the ReactOS extra applications" OFF)
option(ENABLE_ROSTESTS "Enable building the ReactOS test suite" OFF)
add_subdirectory(rostests/mstscax EXCLUDE_FROM_ALL)
option(ENABLE_WALLPAPERS "Integrate wallpapers into the built ISOs" OFF)

if(ENABLE_ROSAPPS)
    add_subdirectory(rosapps)
endif()

if(ENABLE_ROSTESTS)
    add_subdirectory(rostests)
elseif(CC_AUTOTEST)
    add_subdirectory(rostests/ccbench)
    add_subdirectory(rostests/kmtests)
endif()

if(ENABLE_WALLPAPERS)
    add_subdirectory(wallpapers)
endif()

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/AHK_Tests/)
    add_subdirectory(AHK_Tests)
endif()
#
## Extra files for the Boot/Live CD. You need to put them under "[boot|live]cd_extras"
## using the same layout as you want them to be in the CD.
## If you change the content of any of the following folders later on,
## run "cmake ." before compiling.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/bootcd_extras/)
    file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/bootcd_extras/ ${CMAKE_CURRENT_SOURCE_DIR}/bootcd_extras/*)
    foreach(item ${EXTRA_FILES})
        add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/bootcd_extras/${item} DESTINATION extras NO_CAB NAME_ON_CD ${item} FOR bootcd regtest)
    endforeach(item)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/livecd_extras/)
    file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/livecd_extras/ ${CMAKE_CURRENT_SOURCE_DIR}/livecd_extras/*)
    foreach(item ${EXTRA_FILES})
        add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/livecd_extras/${item} DESTINATION extras NO_CAB NAME_ON_CD ${item} FOR livecd)
    endforeach(item)
endif()#
#
## Extra files which you need existing on the hard drive after the installation.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/)
    file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/ ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/*)
    foreach(item ${EXTRA_FILES})
        add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/${item} DESTINATION reactos/3rdParty NAME_ON_CD ${item} FOR bootcd)
    endforeach(item)
endif()
##
# Add font file DroidSansFallback.ttf for LiveCD
# See also boot/bootdata/packages/reactos.dff.in
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/optional/DroidSansFallback.ttf)
    add_cd_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/optional/DroidSansFallback.ttf" DESTINATION reactos/Fonts FOR livecd)
endif()

if(ARCH STREQUAL "i386")
    ## Slipstreaming drivers x86
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/x86/drivers/)
        file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/x86/drivers/ ${CMAKE_CURRENT_SOURCE_DIR}/x86/drivers/*)
        foreach(item ${EXTRA_FILES})
            add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/x86/drivers/${item} DESTINATION reactos/system32/drivers NO_CAB NAME_ON_CD ${item} FOR all)
        endforeach(item)
    endif()
    ## Slipstreaming system32 x86
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/x86/system32/)
        file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/x86/system32/ ${CMAKE_CURRENT_SOURCE_DIR}/x86/system32/*)
        foreach(item ${EXTRA_FILES})
            add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/x86/system32/${item} DESTINATION reactos/system32 NO_CAB NAME_ON_CD ${item} FOR all)
        endforeach(item)#
    endif()##
elseif(ARCH STREQUAL "amd64") 
    ## Slipstreaming drivers amd64
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/x64/drivers/)
        file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/x64/drivers/ ${CMAKE_CURRENT_SOURCE_DIR}/x64/drivers/*)
        foreach(item ${EXTRA_FILES})
            add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/x64/drivers/${item} DESTINATION reactos/system32/drivers NO_CAB NAME_ON_CD ${item} FOR all)
        endforeach(item)
    endif()
    ## The WDDM basic drivers also live in their driver store packages, where hivesys.inf points their services
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/x64/drivers/BasicDisplay.sys)
        add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/x64/drivers/BasicDisplay.sys
                    DESTINATION reactos/system32/DriverStore/FileRepository/basicdisplay.inf_amd64_0cf5104750ea764f
                    NO_CAB NAME_ON_CD BasicDisplay.sys FOR all)
    endif()
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/x64/drivers/BasicRender.sys)
        add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/x64/drivers/BasicRender.sys
                    DESTINATION reactos/system32/DriverStore/FileRepository/basicrender.inf_amd64_3eac46e4653cf014
                    NO_CAB NAME_ON_CD BasicRender.sys FOR all)
    endif()
    ## Slipstreaming system32 amd64
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/x64/system32/)
        file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/x64/system32/ ${CMAKE_CURRENT_SOURCE_DIR}/x64/system32/*)
        foreach(item ${EXTRA_FILES})
            add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/x64/system32/${item} DESTINATION reactos/system32 NO_CAB NAME_ON_CD ${item} FOR all)
        endforeach(item)
    endif()
    ## Slipstreaming anything under the system root amd64, kept in its own folders (themes, cursors, wallpapers)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/x64/root/)
        file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/x64/root/ ${CMAKE_CURRENT_SOURCE_DIR}/x64/root/*)
        foreach(item ${EXTRA_FILES})
            get_filename_component(_dir ${item} DIRECTORY)
            get_filename_component(_name ${item} NAME)
            add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/x64/root/${item} DESTINATION reactos/${_dir} NO_CAB NAME_ON_CD ${_name} FOR all)
        endforeach(item)
    endif()
elseif(ARCH STREQUAL "arm64")
    ## Slipstreaming drivers arm64
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/arm64/drivers/)
        file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/arm64/drivers/ ${CMAKE_CURRENT_SOURCE_DIR}/arm64/drivers/*)
        foreach(item ${EXTRA_FILES})
            add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/arm64/drivers/${item} DESTINATION reactos/system32/drivers NO_CAB NAME_ON_CD ${item} FOR all)
        endforeach(item)
    endif()
    ## Slipstreaming system32 arm64
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/arm64/system32/)
        file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/arm64/system32/ ${CMAKE_CURRENT_SOURCE_DIR}/arm64/system32/*)
        foreach(item ${EXTRA_FILES})
            add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/arm64/system32/${item} DESTINATION reactos/system32 NO_CAB NAME_ON_CD ${item} FOR all)
        endforeach(item)
    endif()
    ## Slipstreaming anything under the system root arm64, kept in its own folders (themes, cursors, wallpapers)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/arm64/root/)
        file(GLOB_RECURSE EXTRA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/arm64/root/ ${CMAKE_CURRENT_SOURCE_DIR}/arm64/root/*)
        foreach(item ${EXTRA_FILES})
            get_filename_component(_dir ${item} DIRECTORY)
            get_filename_component(_name ${item} NAME)
            add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/arm64/root/${item} DESTINATION reactos/${_dir} NO_CAB NAME_ON_CD ${_name} FOR all)
        endforeach(item)
    endif()
endif()
