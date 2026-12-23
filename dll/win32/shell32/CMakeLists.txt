PROJECT(SHELL)

add_subdirectory(evalcmd)
add_subdirectory(shelldesktop)
add_subdirectory(shellmenu)
add_subdirectory(shellrecyclebin)
add_subdirectory(shellui)

spec2def(shell32.dll shell32.spec ADD_IMPORTLIB)

include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl)
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/appinfo.idl)

remove_definitions(-D_WIN32_WINNT=0x502)
add_definitions(-D_WIN32_WINNT=0x600)

add_definitions(
    -D_SHELL32_
    -D_WINE)

if(DBG)
    add_definitions(-D_DEBUG=1) # CORE-17505
endif()

list(APPEND SOURCE
    brfolder.cpp
    CActiveDesktop.cpp
    CActiveDesktop.h
    CAssocRegistration.cpp
    CIDLDataObj.cpp
    CQueryAssociations.cpp
    assocclasses.cpp
    changenotify.cpp
    debughlp.cpp
    dialogs/dialogs.cpp
    dialogs/orbitfile.cpp
    dialogs/orbitprop.cpp
    dialogs/drive.cpp
    dialogs/drvdefext.cpp
    dialogs/filedefext.cpp
    dialogs/filetypes.cpp
    dialogs/folder_options.cpp
    dialogs/item_prop.cpp
    dialogs/general.cpp
    dialogs/recycler_prop.cpp
    dialogs/view.cpp
    CDropTargetHelper.cpp
    CEnumIDListBase.cpp
    CExtractIcon.cpp
    CRecycleBinCleaner.cpp
    folders.cpp
    iconcache.cpp
    openfolder.cpp
    propsheet.cpp
    shell32.cpp
    utils.cpp
    CShellItem.cpp
    CShellItemArray.cpp
    CShellItemProperties.cpp
    CShellLink.cpp
    CWindowPropertyStore.cpp
    CFolderOptions.cpp
    folders/CDesktopFolder.cpp
    folders/CFSFolder.cpp
    folders/CDrivesFolder.cpp
    folders/CMyDocsFolder.cpp
    folders/CPrinterFolder.cpp
    folders/CAdminToolsFolder.cpp
    folders/CFavoritesFolder.cpp
    folders/CNetFolder.cpp
    folders/CFontsFolder.cpp
    folders/CControlPanelFolder.cpp
    folders/PanelCatalog.cpp
    folders/PanelTasks.cpp
    folders/PanelView.cpp
    folders/DesktopPages.cpp
    folders/NetworkPage.cpp
    folders/NetworkAdapters.cpp
    folders/SystemPage.cpp
    folders/PowerPage.cpp
    folders/AccountsPage.cpp
    folders/Personalization.cpp
    folders/ScreenResolution.cpp
    folders/CRecycleBin.cpp
    folders/CRecycleBinFolderViewCB.cpp
    folders/CRegFolder.cpp
    folders/CSearchFolder.cpp
    droptargets/CexeDropHandler.cpp
    droptargets/CFSDropTarget.cpp
    droptargets/CRecyclerDropTarget.cpp
    prop.cpp
    shldataobject.cpp
    shlexec.cpp
    shlfileop.cpp
    shlfolder.cpp
    CFileSysBindData.cpp
    CDefView.cpp
    CDefViewUtil.cpp
    CDefViewDual.cpp
    CDefViewBckgrndMenu.cpp
    stubs.cpp
    systray.cpp
    CUserEventTimer.cpp
    CUserEventTimer.h
    CShellTaskScheduler.cpp
    CShellTaskScheduler.h
    CBrowserProgressAggregator.cpp
    hiddenid.cpp
    comcatcache.cpp
    foldertypedesc.cpp
    foldertypedetect.cpp
    iconexp.cpp
    shellexp.cpp
    topviewsave.cpp
    tryharder.cpp
    netaddr.cpp
    hiddenid.h
    pinning/CAppResolver.cpp
    pinning/CAppResolver.h
    pinning/CPinnedList.cpp
    pinning/CPinnedList.h
    pinning/CPinStore.cpp
    pinning/pinning.h
    pinning/pinutil.cpp
    jumplist/CApplicationLists.cpp
    jumplist/CApplicationLists.h
    jumplist/CAutomaticDestinationList.cpp
    jumplist/CAutomaticDestinationList.h
    jumplist/CDestinationList.cpp
    jumplist/CDestinationList.h
    jumplist/CEnumerableObjectCollection.cpp
    jumplist/CEnumerableObjectCollection.h
    jumplist/destexports.cpp
    jumplist/destutil.cpp
    jumplist/jumplist.h
    jumplist/recentdocs.cpp
    mergedfolder/CMergedFldrObjects.cpp
    mergedfolder/CMergedShellFolder.cpp
    mergedfolder/CPersonalStartMenu.cpp
    mergedfolder/mergedfolder.h
    CBrowserProgressAggregator.h
    CDUIViewFrame.h
    CUserNotification.cpp
    CDefaultContextMenu.cpp
    COpenWithMenu.cpp
    CNewMenu.cpp
    CSendToMenu.cpp
    CCopyMoveToMenu.cpp
    CCopyAsPathMenu.cpp
    CShellDispatch.cpp
    CShellLibrary.cpp
    CShellLibrary.h
    CShellFolderSet.cpp
    CShellFolderSet.h
    CShellUrl.cpp
    CShellUrl.h
    CShellTravelLog.cpp
    CShellTravelLog.h
    CExplorerBrowser.cpp
    CExplorerBrowser.h
    CFolder.cpp
    CFolderItems.cpp
    CFolderItemVerbs.cpp)

list(APPEND WINE_SOURCE
    appbar.c
    wine/classes.c
    wine/clipboard.c
    wine/control.c
    wine/pidl.c
    wine/shell32_main.c
    wine/shellole.c
    wine/shellord.c
    wine/shellpath.c
    wine/shellreg.c
    wine/shellstring.c
    wine/shlmenu.c
    wine/shpolicy.c)

set_source_files_properties(${WINE_SOURCE} PROPERTIES COMPILE_DEFINITIONS CONST_VTABLE)

list(APPEND PCH_SKIP_SOURCE
    ${WINE_SOURCE}
    aiclaunch.c
    ${CMAKE_CURRENT_BINARY_DIR}/appinfo_c.c
    vista.c
    ${CMAKE_CURRENT_BINARY_DIR}/shell32_stubs.c)

file(GLOB_RECURSE shell32_rc_deps res/*.* duiframe/res/*.* shellui/*.rc dialogs/orbitfile.rc dialogs/orbitfile_res.h dialogs/orbitprop.rc dialogs/orbitprop_res.h dialogs/orbitopen.rc dialogs/orbitopen_res.h)
list(APPEND shell32_rc_deps ${CMAKE_CURRENT_BINARY_DIR}/shell32_shldisp.tlb
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../DarkFiresReactOSModules/themes/Orbit/Orbit.ico)
add_rc_deps(shell32.rc ${shell32_rc_deps})

add_library(shell32 MODULE
    ${SOURCE}
    ${PCH_SKIP_SOURCE}
    shell32.rc
    ${CMAKE_CURRENT_BINARY_DIR}/shell32.def)

if(MSVC)
    # error C4311: 'type cast': pointer truncation from 'HANDLE' to 'INT'
    remove_target_compile_option(shell32 "/we4311")
endif()

add_typelib(shell32_shldisp.idl)
set_source_files_properties(shell32.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/shell32_shldisp.tlb)

set_module_type(shell32 win32dll UNICODE)
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    # FIXME: This is some ATL related nonsense that triggers GCC 13+ warnings
    target_compile_options(shell32 PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Wno-overloaded-virtual>")
endif()
target_link_libraries(shell32 shellmenu shelldesktop shellui wine uuid recyclebin cpprt atl_classes oldnames appdark)
if(DLL_EXPORT_VERSION GREATER_EQUAL 0x600)
    target_link_libraries(shell32 evalcmd)
endif()
add_delay_importlibs(shell32 powrprof shdocvw devmgr winspool.drv winmm mpr uxtheme ole32 oleaut32 userenv version fmifs netapi32 secur32 propsys rpcrt4 xmllite iphlpapi wlanapi netshell)
add_importlibs(shell32 advapi32 gdi32 user32 comctl32 comdlg32 shlwapi shcore msvcrt kernel32 ntdll)
add_dependencies(shell32 stdole2) # shell32_shldisp.tlb needs stdole2.tlb
add_pch(shell32 precomp.h "${PCH_SKIP_SOURCE}")
add_cd_file(TARGET shell32 DESTINATION reactos/system32 FOR all)

# The live image builds its registry from inf files and never runs DllRegisterServer
add_registry_inf(mergedfolder/startmenu_reg.inf explorerbrowser_reg.inf foldertypes_reg.inf search_reg.inf shellui/shellui_reg.inf shellnav_reg.inf controlpanel_reg.inf)
