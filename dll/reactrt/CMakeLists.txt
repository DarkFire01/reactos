# Windows Runtime components, one directory per DLL. The commented ones wait for functions the tree lacks

add_subdirectory(ReactRTCPP)
add_subdirectory(include)
#add_subdirectory(activationmanager) # needs kernel.appcore
#add_subdirectory(appexecutionalias) # needs kernel.appcore
add_subdirectory(appextension)
#add_subdirectory(appxdeploy) # needs kernel.appcore and AddMandatoryAce
#add_subdirectory(bcp47langs) # needs RtlIsMultiSessionSku
add_subdirectory(coremessaging)
add_subdirectory(coreuicomponents)
add_subdirectory(cryptowinrt)
add_subdirectory(graphicscapture)
add_subdirectory(iertutil)
add_subdirectory(immersiveshell)
#add_subdirectory(inputhost) # needs NtCreateCompositionInputSink
add_subdirectory(inputservice)
#add_subdirectory(kernel.appcore) # needs NtQuerySecurityAttributesToken
add_subdirectory(mrmcorer)
add_subdirectory(ninput)
add_subdirectory(onecoreuapcommonproxystub)
#add_subdirectory(rmclient) # needs GetProcessInformation
add_subdirectory(rometadata)
add_subdirectory(sihost)
#add_subdirectory(textinputframework) # needs the RtlWnf functions
add_subdirectory(textinputhost)
add_subdirectory(threadpoolwinrt)
#add_subdirectory(twinapi) # needs the RtlWnf functions and CreateWindowInBandEx
#add_subdirectory(twinapi.appcore) # needs the package functions in kernel32, GetWindowBand and RtlIsMultiSessionSku
#add_subdirectory(twinui) # needs the RtlWnf functions and GetApplicationUserModelId in kernel32
#add_subdirectory(twinui.pcshell) # needs the RtlWnf functions and GetApplicationUserModelId in kernel32
#add_subdirectory(windows.applicationmodel) # needs kernel.appcore and NtQuerySecurityAttributesToken
add_subdirectory(windows.applicationmodel.datatransfer)
add_subdirectory(windows.data.xml.dom)
#add_subdirectory(windows.energy) # needs PowerCreateRequest and GetCurrentPackageFamilyName in kernel32
add_subdirectory(windows.gaming.input)
add_subdirectory(windows.globalization)
add_subdirectory(windows.graphics)
#add_subdirectory(windows.networking.connectivity) # needs NotifyIpInterfaceChange
add_subdirectory(windows.storage)
#add_subdirectory(windows.storage.applicationdata) # needs kernel.appcore
add_subdirectory(windows.system.launcher)
add_subdirectory(windows.ui)
#add_subdirectory(windows.ui.core.textinput) # needs the RtlWnf functions
add_subdirectory(windows.ui.immersive)
add_subdirectory(windows.ui.xaml.phone)
add_subdirectory(windows.web)
add_subdirectory(windows.web.http)
add_subdirectory(winlangdb)
add_subdirectory(wintypes)
