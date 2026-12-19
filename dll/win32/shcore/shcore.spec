1 stdcall -noname SHCreateReadOnlySharedMemoryStream(ptr long ptr ptr)
@ stdcall CommandLineToArgvW(wstr ptr)
@ stdcall CreateRandomAccessStreamOnFile(wstr long ptr ptr)
@ stdcall CreateRandomAccessStreamOverStream(ptr long ptr ptr)
@ stdcall CreateStreamOverRandomAccessStream(ptr ptr ptr)
@ stdcall -private DllCanUnloadNow()
@ stdcall DllGetActivationFactory(ptr ptr)
@ stub -private DllGetClassObject
@ stdcall GetCurrentProcessExplicitAppUserModelID(ptr)
@ stdcall GetDpiForMonitor(long long ptr ptr)
@ stub GetDpiForShellUIComponent
@ stdcall GetFeatureEnabledState(long long)
@ stdcall GetFeatureVariant(long long ptr ptr)
@ stdcall GetProcessDpiAwareness(long ptr)
@ stdcall GetProcessReference(ptr)
@ stdcall GetScaleFactorForDevice(long)
@ stdcall GetScaleFactorForMonitor(long ptr)
@ stub IStream_Copy
@ stdcall IStream_Read(ptr ptr long) _IStream_Read
@ stub IStream_ReadStr
@ stdcall IStream_Reset(ptr)
@ stdcall IStream_Size(ptr ptr)
@ stdcall IStream_Write(ptr ptr long) _IStream_Write
@ stub IStream_WriteStr
@ stdcall IUnknown_AtomicRelease(ptr)
@ stdcall IUnknown_GetSite(ptr ptr ptr)
@ stdcall IUnknown_QueryService(ptr ptr ptr ptr)
@ stdcall IUnknown_Set(ptr ptr)
@ stdcall IUnknown_SetSite(ptr ptr)
@ stdcall IsOS(long)
# @ stub IsProcessInIsolatedContainer
# @ stub IsProcessInWDAGContainer
@ stdcall RecordFeatureError(long ptr)
@ stdcall RecordFeatureUsage(long long long str)
@ stdcall RegisterScaleChangeEvent(ptr ptr)
@ stdcall RegisterScaleChangeNotifications(long ptr long ptr)
@ stub RevokeScaleChangeNotifications
@ stdcall SHAnsiToAnsi(str ptr long)
@ stdcall SHAnsiToUnicode(str ptr long)
@ stdcall SHCopyKeyA(long str long long)
@ stdcall SHCopyKeyW(long wstr long long)
@ stdcall SHCreateMemStream(ptr long)
@ stdcall SHCreateStreamOnFileA(str long ptr)
@ stdcall SHCreateStreamOnFileEx(wstr long long long ptr ptr)
@ stdcall SHCreateStreamOnFileW(wstr long ptr)
@ stdcall SHCreateThread(ptr ptr long ptr)
@ stdcall SHCreateThreadRef(ptr ptr)
@ stub SHCreateThreadWithHandle
@ stdcall SHDeleteEmptyKeyA(long str)
@ stdcall SHDeleteEmptyKeyW(long wstr)
@ stdcall SHDeleteKeyA(long str)
@ stdcall SHDeleteKeyW(long wstr)
@ stdcall SHDeleteValueA(long str str)
@ stdcall SHDeleteValueW(long wstr wstr)
@ stdcall SHEnumKeyExA(long long str ptr)
@ stdcall SHEnumKeyExW(long long wstr ptr)
@ stdcall SHEnumValueA(long long str ptr ptr ptr ptr)
@ stdcall SHEnumValueW(long long wstr ptr ptr ptr ptr)
@ stdcall SHGetThreadRef(ptr)
@ stdcall SHGetValueA(long str str ptr ptr ptr)
@ stdcall SHGetValueW(long wstr wstr ptr ptr ptr)
@ stdcall SHOpenRegStream2A(long str str long)
@ stdcall SHOpenRegStream2W(long wstr wstr long)
@ stdcall SHOpenRegStreamA(long str str long)
@ stdcall SHOpenRegStreamW(long wstr wstr long)
@ stdcall SHQueryInfoKeyA(long ptr ptr ptr ptr)
@ stdcall SHQueryInfoKeyW(long ptr ptr ptr ptr)
@ stdcall SHQueryValueExA(long str ptr ptr ptr ptr)
@ stdcall SHQueryValueExW(long wstr ptr ptr ptr ptr)
@ stdcall SHRegDuplicateHKey(long)
@ stdcall SHRegGetIntW(ptr wstr long)
@ stdcall SHRegGetPathA(long str str ptr long)
@ stdcall SHRegGetPathW(long wstr wstr ptr long)
@ stdcall SHRegGetValueA(long str str long ptr ptr ptr) advapi32.RegGetValueA
@ stdcall SHRegGetValueW(long wstr wstr long ptr ptr ptr) advapi32.RegGetValueW
@ stdcall SHRegSetPathA(long str str str long)
@ stdcall SHRegSetPathW(long wstr wstr wstr long)
@ stdcall SHReleaseThreadRef()
@ stdcall SHSetThreadRef(ptr)
@ stdcall SHSetValueA(long str str long ptr long)
@ stdcall SHSetValueW(long wstr wstr long ptr long)
@ stdcall SHStrDupA(str ptr)
@ stdcall SHStrDupW(wstr ptr)
# @ stub SHTaskPoolAllowThreadReuse
# @ stub SHTaskPoolDoNotWaitForMoreTasks
# @ stub SHTaskPoolGetCurrentThreadLifetime
# @ stub SHTaskPoolGetUniqueContext
@ stdcall SHTaskPoolQueueTask(long long long long ptr ptr)
# @ stub SHTaskPoolSetThreadReuseAllowed
@ stdcall SHUnicodeToAnsi(wstr ptr ptr)
@ stdcall SHUnicodeToUnicode(wstr ptr long)
@ stdcall SetCurrentProcessExplicitAppUserModelID(wstr)
@ stdcall SetProcessDpiAwareness(long)
@ stdcall SetProcessReference(ptr)
@ stdcall SubscribeFeatureStateChangeNotification(ptr ptr ptr)
@ stub UnregisterScaleChangeEvent
@ stdcall UnsubscribeFeatureStateChangeNotification(ptr)

100 stub -noname SHManagedCreateStreamOnFile
101 stub -noname SHManagedCreateFile
102 stdcall -noname SHIsEmptyStream(ptr)
103 stub -noname MapWin32ErrorToSTG
104 stub -noname ModeToCreateFileFlags
105 stub -noname CreateTempStreamName
106 stub -noname StreamCopyTo
107 stub -noname IStream_ReadStrLong
108 stub -noname IStream_WriteStrLong
109 stdcall -noname SHCreateStreamOnModuleResourceW(ptr wstr wstr ptr)
110 stub -noname SHCreateStreamOnDllResourceW
111 stub -noname CreateWritableSharedMemoryStream
115 stub -noname CreateRandomAccessStreamOnFileWithOptions
116 stub -noname RandomAccessStreamCopyAsync
117 stub -noname CreateRandomAccessStreamOnPlaceholderFile
120 stdcall -noname SHRegGetCLSIDKey(ptr wstr long long long ptr)
121 stdcall -noname SHRegSetValue(ptr wstr wstr long long ptr long)
122 stdcall SHRegGetValueFromHKCUHKLM(wstr wstr long ptr ptr ptr)
123 stdcall -noname SHRegGetBoolValueFromHKCUHKLM(wstr wstr long)
124 stdcall -noname SHGetValueGoodBootA(ptr str str ptr ptr ptr)
125 stdcall -noname SHGetValueGoodBootW(ptr wstr wstr ptr ptr ptr)
126 stdcall -noname SHLoadRegUIStringW(ptr wstr ptr long)
127 stub -noname QuerySourceCreateFromKeyEx
130 stdcall -noname SHGlobalCounterGetValue(long)
131 stdcall -noname SHGlobalCounterIncrement(long)
132 stdcall -noname SHGlobalCounterDecrement(long)
133 stdcall -noname SHGlobalCounterSetValue(long long)
140 stdcall -noname IUnknown_ProfferService(ptr ptr ptr ptr)
141 stdcall -noname IUnknown_RemoveBackReferences(ptr)
142 stdcall -noname IUnknown_GetClassID(ptr ptr)
143 stdcall -noname StrRetToStrW(ptr ptr ptr)
144 stub -noname StrRetToBSTR
145 stdcall -noname StrRetToBufW(ptr ptr ptr long)
150 stub -noname SHAnsiToUnicodeCP
151 stub -noname SHUnicodeToAnsiCP
152 stub -noname SHUnicodeToAnsiCPAlloc
153 stub -noname SHAnsiToUnicodeCPAlloc
160 stub -noname SHWaitForSendMessageThread
161 stub -noname SHWaitForThreadWithWakeMask
162 stdcall -noname SHQueueUserWorkItem(ptr ptr long ptr ptr str long)
170 stdcall -noname PathIsNetworkPathW(wstr)
171 stub -noname PathIsNetworkPathA
172 stdcall -noname PathBuildRootW(ptr long)
173 stub -noname PathBuildRootA
174 stdcall -noname DriveType(long)
175 stdcall -noname IsNetDrive(long)
181 stdcall -noname SHMapHandle(ptr long long long long)
182 stdcall -noname SHAllocShared(ptr long long)
183 stdcall -noname SHLockSharedEx(ptr long long)
184 stdcall -noname SHLockShared(ptr long)
185 stdcall -noname SHGetSizeShared(ptr)
186 stdcall -noname SHUnlockShared(ptr)
187 stdcall -noname SHFreeShared(ptr long)
188 stdcall -noname SHCreateWorkerWindowW(ptr ptr long long ptr long)
189 stub -noname SHCreateOplockProvider
190 stdcall -noname SHWindowsPolicy(ptr)
191 stdcall -noname SHWindowsPolicyGetValue(ptr ptr ptr)
192 stdcall -noname IsAppCompatModeEnabled(long)
193 stdcall -noname SHGetObjectCompatFlags(ptr ptr)
200 stdcall -noname GUIDFromStringW(wstr ptr)
210 stdcall -noname ualstrcpynW(ptr wstr long)
211 stdcall -noname ualstrcmpiW(wstr wstr)
212 stdcall -noname ualstrcmpW(wstr wstr)
213 stdcall -noname ualstrlenW(wstr)
220 stub -noname GetPhysicalDpiForDevice
222 stub -noname ScaleRelativePixelsForDevice
223 stub -noname PhysicalRectFromScaledRect
224 stub -noname ScaleAndMapRelativeRectForDevice
225 stub -noname CanOverrideScaleFactor
226 stub -noname GetScalingOverride
227 stub -noname RegisterScaleChangeSink
228 stub -noname SetDesignModeScaleFactor
229 stub -noname GetProposedScaleFactorForWindow
230 stub -noname SHSetWindowSubclass
231 stub -noname SHGetWindowSubclassData
232 stub -noname SHRemoveWindowSubclass
233 stub -noname SHDefSubclassProc
234 stub -noname SHRegisterClassW
240 stdcall -noname RegisterScaleChangeSinkForWindow(ptr ptr ptr)
241 stub -noname ScaleAndMapRelativeRect
242 stub -noname RelativeRectFromPhysicalRectWithScale
244 stdcall -noname GetScaleFactorForWindow(ptr ptr)
245 stdcall -noname RegisterScaleChangeNotificationsForWindow(ptr ptr long ptr)
246 stdcall -noname RevokeScaleChangeNotificationsForWindow(ptr long)
247 stub -noname GetOverrideScaleFactorForWindow
248 stub -noname GetSystemScaleFactorForWindow
249 stub -noname UpdateScalingInfoCache
250 stub -noname RegisterCurrentWindowChangeListener
251 stub -noname RegisterWindowMonitorChangeListener
252 stub -noname UnregisterCurrentWindowChangeListener
253 stub -noname UnregisterWindowMonitorChangeListener
254 stub -noname AddCurrentWindowCandidate
255 stub -noname GetCurrentWindow
260 stdcall -noname PhysicalRectFromRelativeRectWithScales(long long ptr ptr)
261 stdcall -noname RelativeRectFromPhysicalRectWithScales(long long ptr ptr)
262 stdcall -noname GetMonitorSizeOverride(ptr)
263 stdcall -noname GetLegacyModernScaleFactor(long)
264 stdcall -noname GetScaleFactorForMonitor_Uncached(ptr ptr)
265 stdcall -noname GetScaleFactorForCoreWindow(ptr ptr)
270 stub -noname SHCreateMemoryStreamOnSharedBuffer
280 stub -noname _CreateDirectoryHelper
281 stub -noname Win32CreateDirectory
282 stdcall -noname SuspendSHNotify()
283 stdcall -noname ResumeSHNotify()
284 stdcall -noname IsNotifySuspended()
290 stdcall -noname SHCreateDirectoryExW(ptr wstr ptr)
291 stub -noname SHCreateDirectoryExA
292 stdcall -noname SHCreateDirectory(ptr wstr)
