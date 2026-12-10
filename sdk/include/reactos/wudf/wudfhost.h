/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Interfaces between WUDFHost and the framework
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <unknwn.h>
#include <usbiodef.h>
#include "wudfmessage.h"

#include "wudfx_namespace_on.h"
#include "wudfx.h"
#include "wudfx_namespace_off.h"

/* Interfaces the host implements */
DEFINE_GUID(IID_IWudfDeviceStack, 0x5bfa2d7a, 0xf766, 0x4ad3, 0x95, 0x9e, 0xd8, 0xfe, 0x0f, 0x0e, 0x83, 0xe1);
DEFINE_GUID(IID_IWudfDeviceStack2, 0xf71f77d3, 0x9b3c, 0x4037, 0xa1, 0x0f, 0x44, 0xa4, 0xa2, 0x2e, 0x4d, 0x79);
DEFINE_GUID(IID_IWudfDevice, 0xa654da03, 0x79d2, 0x4600, 0xbf, 0xd0, 0xf0, 0x4d, 0x50, 0x69, 0x38, 0x17);
DEFINE_GUID(IID_IWudfDevice2, 0xf23b8610, 0xbf55, 0x42e2, 0x85, 0x74, 0xc9, 0x4e, 0x0c, 0x4b, 0x7b, 0x2f);
DEFINE_GUID(IID_IWudfFile, 0xe7dd6807, 0x4155, 0x4d61, 0xbf, 0x9d, 0x3f, 0xb8, 0xf9, 0x96, 0x56, 0x5e);
DEFINE_GUID(IID_IWudfFile2, 0xc2312ef7, 0xfa4a, 0x4679, 0x94, 0x70, 0xaf, 0xb8, 0xe2, 0xe0, 0xef, 0x85);
DEFINE_GUID(IID_IWudfIrp, 0x2fe7ac27, 0x2bb2, 0x420d, 0x8e, 0x38, 0x6b, 0x1a, 0x8c, 0x2e, 0xb1, 0xd7);
DEFINE_GUID(IID_IWudfIoIrp, 0xa04b21cf, 0x8a23, 0x45a9, 0x9b, 0xf4, 0x28, 0xec, 0x6c, 0x3a, 0x2a, 0x1e);
DEFINE_GUID(IID_IWudfIoIrp2, 0xe07872c5, 0xf8ac, 0x4abe, 0x90, 0x49, 0xa5, 0x7b, 0x06, 0x54, 0x97, 0x2e);
DEFINE_GUID(IID_IWudfPnpIrp, 0x52ae00b3, 0x4067, 0x40cb, 0xa6, 0x79, 0xf1, 0x81, 0x99, 0x92, 0x1b, 0xf7);
DEFINE_GUID(IID_IWudfHost, 0x2b3a5fa1, 0x727f, 0x4d7e, 0x89, 0x56, 0x68, 0x32, 0xcf, 0x3f, 0x74, 0x45);
DEFINE_GUID(IID_IWudfHost2, 0xe52d7af5, 0x7598, 0x4308, 0x98, 0x5d, 0x06, 0x15, 0x3f, 0xc4, 0x67, 0x30);
DEFINE_GUID(IID_IWudfIoDispatcher, 0xa635b3c3, 0xc9b8, 0x4fe1, 0x82, 0x9a, 0xaf, 0x50, 0x11, 0xab, 0x77, 0xda);
DEFINE_GUID(IID_IWudfRemoteDispatcher, 0xa3d0c16e, 0xab0b, 0x4da5, 0x91, 0xb2, 0xfd, 0x0a, 0x3f, 0x85, 0xc4, 0xc1);

/* Interfaces the framework implements */
DEFINE_GUID(IID_IFxMessageDispatch, 0x5a84c307, 0x3eaa, 0x4413, 0xa5, 0xdb, 0x72, 0xc8, 0xbb, 0x9c, 0x65, 0x86);
DEFINE_GUID(IID_IFxMessageDispatch2, 0x3b183190, 0xd4a2, 0x4f96, 0x93, 0x2d, 0xe9, 0xc1, 0x8e, 0x9a, 0x52, 0x22);
DEFINE_GUID(IID_IFxCompanionDispatch, 0xcccc851d, 0x7a84, 0x485d, 0xb6, 0x54, 0x46, 0x3e, 0x1c, 0x6e, 0xcd, 0x66);
DEFINE_GUID(IID_IWudfTargetCallbackDeviceChange, 0xa7bb7b10, 0xba8f, 0x4b32, 0x8a, 0x61, 0x93, 0x01, 0x2c, 0xdd, 0xdd, 0x09);

typedef enum _WUDF_BOOT_MODE
{
    WUDF_BOOT_MODE_NORMAL = 0,
    WUDF_BOOT_MODE_SAFE_MODE = 1,
    WUDF_BOOT_MODE_SAFE_MODE_WITH_NETWORKING = 2,
    WUDF_BOOT_MODE_SAFE_MODE_DSREPAIR = 3
} WUDF_BOOT_MODE;

typedef enum _WUDF_DISPATCHER_TYPE
{
    WUDF_DISPATCHER_DEFAULT = 0,
    WUDF_DISPATCHER_FILE_HANDLE = 1,
    WUDF_DISPATCHER_WINUSB = 2,
    WUDF_DISPATCHER_NATIVEUSB = 3
} WUDF_DISPATCHER_TYPE;

typedef enum _WUDFX_IRP_STACK_FLAGS
{
    WUDFX_IRP_STACK_FLAGS_NONE = 0,
    WUDFX_IRP_STACK_FLAGS_IMPERSONATE_CLIENT = 0x10000,
    WUDFX_IRP_STACK_FLAGS_IMPERSONATION_IGNORE_FAILURE = 0x20000
} WUDFX_IRP_STACK_FLAGS;

typedef enum _WUDF_DRIVER_TYPE
{
    WUDF_DRIVER_TYPE_UMDF = 0,
    WUDF_DRIVER_TYPE_COMPANION = 1
} WUDF_DRIVER_TYPE;

typedef struct _UMDF_VERSION_DATA
{
    ULONG MajorNumber;
    ULONG MinorNumber;
    ULONG ServiceNumber;
} UMDF_VERSION_DATA, *PUMDF_VERSION_DATA;

/* Registration cookie for target device notifications, zero when unused */
typedef ULONG64 WUDF_TARGET_CONTEXT;
#define WUDF_TARGET_CONTEXT_INVALID 0

typedef enum _WDF_DIRECT_HARDWARE_ACCESS_TYPE
{
    WdfRejectDirectHardwareAccess = 0,
    WdfAllowDirectHardwareAccess,
    WdfAllowDirectHardwareAccessAndDma,
    WdfDirectHardwareAccessMax
} WDF_DIRECT_HARDWARE_ACCESS_TYPE;

typedef enum _WDF_REGISTER_ACCESS_MODE_TYPE
{
    WdfRegisterAccessUsingSystemCall = 0,
    WdfRegisterAccessUsingUserModeMapping,
    WdfRegisterAccessMax
} WDF_REGISTER_ACCESS_MODE_TYPE;

typedef enum _WDF_FILE_OBJECT_POLICY_TYPE
{
    WdfRejectNullAndUnknownFileObjects = 0,
    WdfAllowNullAndUnknownFileObjects,
    WdfFileObjectPolicyMax
} WDF_FILE_OBJECT_POLICY_TYPE;

typedef enum _WDF_PROCESS_SHARING_TYPE
{
    WdfProcessSharingDisabled = 0,
    WdfProcessSharingEnabled,
    WdfProcessSharingMax
} WDF_PROCESS_SHARING_TYPE;

typedef enum _WDF_KERNEL_MODE_CLIENT_POLICY_TYPE
{
    WdfRejectKernelModeClients = 0,
    WdfAllowKernelModeClients,
    WdfKernelModeClientPolicyMax
} WDF_KERNEL_MODE_CLIENT_POLICY_TYPE;

typedef enum _WDF_METHOD_NEITHER_ACTION_TYPE
{
    WdfMethodNeitherAction_Reject = 0,
    WdfMethodNeitherAction_Copy,
    WdfMethodNeitherAction_Max
} WDF_METHOD_NEITHER_ACTION_TYPE;

/* Hardware key root used when the driver does not ask for its own subkey */
#define WDF_PROPERTY_STORE_HARDWARE_KEY_ROOT L"\\"

typedef enum _WDF_FS_CONTEXT_USE_POLICY_TYPE
{
    WdfCanUseFsContext = 0,
    WdfCanUseFsContext2,
    WdfCannotUseFsContexts,
    WdfFsContextUsePolicyMax,
    WdfDefaultFsContextUsePolicy = 4
} WDF_FS_CONTEXT_USE_POLICY_TYPE;

/* Saved by SwapCurrentBuffer so RestoreCurrentBuffer can put the original buffers back */
typedef struct _WUDFX_IRP_BUFFER_INFO
{
    BOOL Valid;
    struct
    {
        PVOID Address;
        SIZE_T LengthCb;
    } Input;
    struct
    {
        PVOID Address;
        SIZE_T LengthCb;
    } Output;
} WUDFX_IRP_BUFFER_INFO, *PWUDFX_IRP_BUFFER_INFO;

typedef struct _WUDFX_TASK_INFO WUDFX_TASK_INFO, *PWUDFX_TASK_INFO;
typedef struct _DMA_INPUT_PARAMS DMA_INPUT_PARAMS, *PDMA_INPUT_PARAMS;
typedef struct _DMA_OUTPUT_PARAMS DMA_OUTPUT_PARAMS, *PDMA_OUTPUT_PARAMS;

#ifdef __cplusplus

/* The framework gets these from the UMDF 2 headers */
typedef enum _WDF_EVENT_TYPE WDF_EVENT_TYPE;
typedef enum _WDF_FILE_INFORMATION_CLASS WDF_FILE_INFORMATION_CLASS;
typedef enum _WDF_DMA_PROFILE WDF_DMA_PROFILE;
typedef enum _WDF_DMA_DIRECTION WDF_DMA_DIRECTION;
typedef struct _WDF_INTERRUPT_INFO *PWDF_INTERRUPT_INFO;
typedef enum _WDF_INTERRUPT_POLICY WDF_INTERRUPT_POLICY;
typedef enum _WDF_INTERRUPT_PRIORITY WDF_INTERRUPT_PRIORITY;
struct _WDF_COMMON_BUFFER_CONFIG;
struct _INTERFACE;

struct IWudfDevice;
struct IWudfDevice2;
struct IWudfDeviceStack;
struct IWudfDeviceStack2;
struct IWudfIrp;
struct IWudfIoIrp;
struct IWudfFile;
struct IWudfIoDispatcher;
struct IWudfRemoteDispatcher;
struct IWudfTargetCallbackDeviceChange;
struct IWudfDmaEnabler;
struct IWudfCommonBuffer;
struct IFxMessageDispatch;
struct IFxCompanionDispatch;

typedef
NTSTATUS
(NTAPI *PFN_WUDF_COMPLETION_ROUTINE)(
    _In_ IWudfDevice *Device,
    _In_ IWudfIrp *Irp,
    _In_opt_ PVOID Context);

typedef
VOID
(NTAPI *PFN_WUDF_CANCEL_ROUTINE)(
    _In_ IWudfDevice *Device,
    _In_ IWudfIrp *Irp);

typedef
VOID
(NTAPI *PFN_WUDF_POWER_COMPLETION)(
    _In_ IWudfDevice *Device,
    _In_ UCHAR MinorFunction,
    _In_ POWER_STATE PowerState,
    _In_opt_ PVOID Context,
    _In_ PIO_STATUS_BLOCK IoStatus);

struct DECLSPEC_NOVTABLE IFxMessageDispatch : public IUnknown
{
    virtual VOID STDMETHODCALLTYPE DispatchPnP(_In_ IWudfIrp *Irp) = 0;
    virtual VOID STDMETHODCALLTYPE CreateFile(_In_ IWudfIoIrp *CreateIrp) = 0;
    virtual VOID STDMETHODCALLTYPE DeviceControl(_In_ IWudfIoIrp *Irp, _In_opt_ IUnknown *FxContext) = 0;
    virtual VOID STDMETHODCALLTYPE ReadFile(_In_ IWudfIoIrp *Irp, _In_opt_ IUnknown *FxContext) = 0;
    virtual VOID STDMETHODCALLTYPE WriteFile(_In_ IWudfIoIrp *Irp, _In_opt_ IUnknown *FxContext) = 0;
    virtual VOID STDMETHODCALLTYPE CleanupFile(_In_ IWudfIoIrp *Irp, _In_ IUnknown *FxContext) = 0;
    virtual VOID STDMETHODCALLTYPE CloseFile(_In_ IWudfIoIrp *Irp, _In_ IUnknown *FxContext) = 0;
    virtual VOID STDMETHODCALLTYPE GetPreferredTransferMode(_Out_ UMINT::WDF_DEVICE_IO_BUFFER_RETRIEVAL *RetrievalMode,
                                                            _Out_ UMINT::WDF_DEVICE_IO_TYPE *ReadWritePreference,
                                                            _Out_ UMINT::WDF_DEVICE_IO_TYPE *IoctlPreference) = 0;
    virtual VOID STDMETHODCALLTYPE FlushBuffers(_In_ IWudfIoIrp *Irp, _In_opt_ IUnknown *FxContext) = 0;
    virtual VOID STDMETHODCALLTYPE QueryInformationFile(_In_ IWudfIoIrp *Irp, _In_opt_ IUnknown *FxContext) = 0;
    virtual VOID STDMETHODCALLTYPE SetInformationFile(_In_ IWudfIoIrp *Irp, _In_opt_ IUnknown *FxContext) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE ProcessWmiPowerQueryOrSetData(_In_ RdWmiPowerAction Action,
                                                                    _Out_ BOOLEAN *QueryResult) = 0;
    virtual ULONG64 STDMETHODCALLTYPE RemoteInterfaceArrival(_In_ LPCGUID InterfaceGuid,
                                                             _In_ PCWSTR SymbolicLink) = 0;
    virtual VOID STDMETHODCALLTYPE RemoteInterfaceRemoval(_In_ ULONG64 RemoteInterfaceId) = 0;
    virtual BOOL STDMETHODCALLTYPE TransportQueryID(_In_ ULONG Id,
                                                    _In_ PVOID DataBuffer,
                                                    _In_ SIZE_T DataBufferCb) = 0;
};

struct DECLSPEC_NOVTABLE IFxMessageDispatch2 : public IFxMessageDispatch
{
    virtual ULONG STDMETHODCALLTYPE GetDirectTransferThreshold(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE PoFxDevicePowerNotRequired(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE PoFxDevicePowerRequired(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE PoFxDirectedPowerUp(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE PoFxDirectedPowerDown(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IFxCompanionDispatch : public IUnknown
{
    virtual NTSTATUS STDMETHODCALLTYPE DispatchTask(_In_ PWUDFX_TASK_INFO TaskInfo, _In_ USHORT QueueId) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE DispatchPrepareHardware(_In_ PCM_RESOURCE_LIST Raw,
                                                               _In_ PCM_RESOURCE_LIST Translated) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE DispatchReleaseHardware(VOID) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE DispatchD0Entry(_In_ ULONG PreviousState) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE DispatchD0Exit(_In_ ULONG TargetState) = 0;
};

struct DECLSPEC_NOVTABLE IWudfTargetCallbackDeviceChange : public IUnknown
{
    virtual BOOL STDMETHODCALLTYPE OnQueryRemove(_In_ WUDF_TARGET_CONTEXT Context) = 0;
    virtual VOID STDMETHODCALLTYPE OnRemoveCanceled(_In_ WUDF_TARGET_CONTEXT Context) = 0;
    virtual VOID STDMETHODCALLTYPE OnRemoveComplete(_In_ WUDF_TARGET_CONTEXT Context) = 0;
    virtual VOID STDMETHODCALLTYPE OnCustomEvent(_In_ WUDF_TARGET_CONTEXT Context,
                                                 _In_ REFGUID Event,
                                                 _In_reads_bytes_(DataSize) PUCHAR Data,
                                                 _In_ ULONG DataSize,
                                                 _In_ ULONG NameBufferOffset) = 0;
};

struct DECLSPEC_NOVTABLE IWudfDevice : public IUnknown
{
    virtual ULONG STDMETHODCALLTYPE GetDriverID(VOID) = 0;
    virtual ULONG STDMETHODCALLTYPE GetStackSize(VOID) = 0;
    virtual IFxMessageDispatch * STDMETHODCALLTYPE GetMessageDispatch(VOID) = 0;
    virtual IWudfDevice * STDMETHODCALLTYPE GetAttachedDevice(VOID) = 0;
    virtual IWudfDeviceStack * STDMETHODCALLTYPE GetDeviceStackInterface(VOID) = 0;
    virtual ULONG STDMETHODCALLTYPE GetDeviceObjectWdmFlags(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IWudfDevice2 : public IWudfDevice
{
    virtual VOID STDMETHODCALLTYPE SetContext(_In_opt_ PVOID Context) = 0;
    virtual PVOID STDMETHODCALLTYPE GetContext(VOID) = 0;
    virtual ULONG STDMETHODCALLTYPE GetStackSize2(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetStackSize2(_In_ ULONG StackSize) = 0;
    virtual PVOID STDMETHODCALLTYPE GetDeviceExtension(VOID) = 0;
    virtual BOOL STDMETHODCALLTYPE InitializeEventForRemoveLock(_Out_ HANDLE *Event) = 0;
    virtual IWudfDeviceStack2 * STDMETHODCALLTYPE GetDeviceStack2Interface(VOID) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateDmaEnabler(_In_ WDF_DMA_PROFILE Profile,
                                                       _In_ SIZE_T MaximumLength,
                                                       _In_ ULONG AddressWidthOverride,
                                                       _In_ ULONG Flags,
                                                       _Out_ BOOL *IsAvailable,
                                                       _Out_ IWudfDmaEnabler **Enabler) = 0;
};

struct DECLSPEC_NOVTABLE IWudfFile : public IUnknown
{
    virtual PCWSTR STDMETHODCALLTYPE GetName(VOID) = 0;
    virtual PVOID STDMETHODCALLTYPE GetCreateContext(VOID) = 0;
    virtual BOOL STDMETHODCALLTYPE IsDriverCreated(VOID) = 0;
    virtual ULONG STDMETHODCALLTYPE GetInitiatorProcessId(VOID) = 0;
    virtual PCWSTR STDMETHODCALLTYPE GetCountedName(_Out_ PULONG NameCch) = 0;
};

struct DECLSPEC_NOVTABLE IWudfFile2 : public IWudfFile
{
    virtual PVOID STDMETHODCALLTYPE GetWeakRefHandle(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IWudfIrp : public IUnknown
{
    virtual VOID STDMETHODCALLTYPE CompleteRequest(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE Complete(_In_ HRESULT Status, _In_ ULONG_PTR Information) = 0;
    virtual VOID STDMETHODCALLTYPE Forward(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE ForwardEx(_In_ IWudfDevice *Device) = 0;
    virtual VOID STDMETHODCALLTYPE SetCompletionRoutine(_In_ PFN_WUDF_COMPLETION_ROUTINE Routine,
                                                        _In_opt_ PVOID Context) = 0;
    virtual VOID STDMETHODCALLTYPE CopyCurrentIrpStackLocationToNext(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SkipCurrentIrpStackLocation(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetCsqContext(_In_opt_ PVOID Context) = 0;
    virtual PVOID STDMETHODCALLTYPE GetCsqContext(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetNextIrpStackLocation(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetStatus(_In_ NTSTATUS Status) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE GetStatus(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetStatusHr(_In_ HRESULT Status) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStatusHr(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetInformation(_In_ ULONG_PTR Information) = 0;
    virtual ULONG_PTR STDMETHODCALLTYPE GetInformation(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE MarkIrpPending(VOID) = 0;
    virtual BOOLEAN STDMETHODCALLTYPE PendingReturned(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE PropagatePendingReturned(VOID) = 0;
    virtual ULONG STDMETHODCALLTYPE GetRequestorProcessId(VOID) = 0;
    virtual PFN_WUDF_CANCEL_ROUTINE STDMETHODCALLTYPE SetCancelRoutine(_In_opt_ PFN_WUDF_CANCEL_ROUTINE Routine) = 0;
    virtual ULONG64 STDMETHODCALLTYPE GetId(VOID) = 0;
    virtual BOOL STDMETHODCALLTYPE IsCanceled(VOID) = 0;
    virtual HRESULT STDMETHODCALLTYPE ImpersonateRequestorProcess(_In_ SECURITY_IMPERSONATION_LEVEL Level) = 0;
    virtual VOID STDMETHODCALLTYPE RevertImpersonation(VOID) = 0;
    virtual BOOL STDMETHODCALLTYPE Cancel(VOID) = 0;
    virtual PVOID STDMETHODCALLTYPE GetContext(_In_ ULONG Index) = 0;
    virtual VOID STDMETHODCALLTYPE SetContext(_In_ ULONG Index, _In_opt_ PVOID Context) = 0;
    virtual PLIST_ENTRY STDMETHODCALLTYPE GetListEntry(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE ClearNextStackLocation(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IWudfIoIrp : public IWudfIrp
{
    virtual VOID STDMETHODCALLTYPE Deallocate(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetFileForNextIrpStackLocation(_In_opt_ IWudfFile *File) = 0;
    virtual VOID STDMETHODCALLTYPE SetFrameworkFileObjectContext(_In_ IWudfDevice *Device,
                                                                 _In_opt_ IUnknown *Context) = 0;
    virtual UMINT::WDF_REQUEST_TYPE STDMETHODCALLTYPE GetType(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetTypeForNextStackLocation(_In_ UMINT::WDF_REQUEST_TYPE Type) = 0;
    virtual IWudfFile * STDMETHODCALLTYPE GetFile(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE GetCreateParameters(_Out_opt_ PULONG Options,
                                                       _Out_opt_ PUSHORT FileAttributes,
                                                       _Out_opt_ PUSHORT ShareAccess,
                                                       _Out_opt_ PULONG DesiredAccess) = 0;
    virtual VOID STDMETHODCALLTYPE GetOtherParameters(_Out_opt_ PVOID *Argument1,
                                                      _Out_opt_ PVOID *Argument2,
                                                      _Out_opt_ PVOID *Argument3,
                                                      _Out_opt_ PVOID *Argument4) = 0;
    virtual VOID STDMETHODCALLTYPE SetOtherParametersForNextStackLocation(_In_opt_ PVOID *Argument1,
                                                                          _In_opt_ PVOID *Argument2,
                                                                          _In_opt_ PVOID *Argument3,
                                                                          _In_opt_ PVOID *Argument4) = 0;
    virtual VOID STDMETHODCALLTYPE GetDeviceIoControlParameters(_Out_opt_ PULONG IoControlCode,
                                                                _Out_opt_ PULONG InputBufferLength,
                                                                _Out_opt_ PULONG OutputBufferLength) = 0;
    virtual VOID STDMETHODCALLTYPE SetDeviceIoControlParametersForNextStackLocation(_In_ ULONG IoControlCode,
                                                                                    _In_ ULONG InputBufferLength,
                                                                                    _In_ ULONG OutputBufferLength) = 0;
    virtual VOID STDMETHODCALLTYPE GetReadParameters(_Out_opt_ PULONG Length,
                                                     _Out_opt_ PLONGLONG ByteOffset,
                                                     _Out_opt_ PULONG Key) = 0;
    virtual VOID STDMETHODCALLTYPE SetReadParametersForNextStackLocation(_In_ ULONG Length,
                                                                         _In_opt_ PLONGLONG ByteOffset,
                                                                         _In_ ULONG Key) = 0;
    virtual VOID STDMETHODCALLTYPE GetWriteParameters(_Out_opt_ PULONG Length,
                                                      _Out_opt_ PLONGLONG ByteOffset,
                                                      _Out_opt_ PULONG Key) = 0;
    virtual VOID STDMETHODCALLTYPE SetWriteParametersForNextStackLocation(_In_ ULONG Length,
                                                                          _In_opt_ PLONGLONG ByteOffset,
                                                                          _In_ ULONG Key) = 0;
    virtual HRESULT STDMETHODCALLTYPE RetrieveBuffers(_Out_opt_ SIZE_T *InputBufferCb,
                                                      _Out_opt_ PVOID *InputBuffer,
                                                      _Out_opt_ SIZE_T *OutputBufferCb,
                                                      _Out_opt_ PVOID *OutputBuffer) = 0;
    virtual VOID STDMETHODCALLTYPE SwapCurrentBuffer(_In_ BOOL IsInputBuffer,
                                                     _In_ ULONG NewInputBufferCb,
                                                     _In_opt_ PVOID NewInputBuffer,
                                                     _In_ ULONG NewOutputBufferCb,
                                                     _In_opt_ PVOID NewOutputBuffer,
                                                     _Out_ PWUDFX_IRP_BUFFER_INFO OriginalBufferInfo) = 0;
    virtual VOID STDMETHODCALLTYPE RestoreCurrentBuffer(_In_ PWUDFX_IRP_BUFFER_INFO OriginalBufferInfo) = 0;
    virtual BOOL STDMETHODCALLTYPE IsFrom32BitProcess(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE Reuse(_In_ HRESULT Status) = 0;
    virtual VOID STDMETHODCALLTYPE GetFrameworkRelatedFileObjectContext(_In_ IWudfDevice *Device,
                                                                        _Out_ IUnknown **Context) = 0;
    virtual KPROCESSOR_MODE STDMETHODCALLTYPE GetRequestorMode(VOID) = 0;
    virtual BOOL STDMETHODCALLTYPE IsDriverCreated(VOID) = 0;
    virtual UMINT::WDF_DEVICE_IO_TYPE STDMETHODCALLTYPE GetTransferMode(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetFlagsForNextStackLocation(_In_ WUDFX_IRP_STACK_FLAGS Flags) = 0;
    virtual VOID STDMETHODCALLTYPE GetQuerySetInformationParameters(_Out_opt_ WDF_FILE_INFORMATION_CLASS *InformationClass,
                                                                    _Out_opt_ PULONG Length) = 0;
    virtual VOID STDMETHODCALLTYPE SetQuerySetInformationParametersForNextStackLocation(_In_ WDF_FILE_INFORMATION_CLASS InformationClass,
                                                                                        _In_ ULONG Length) = 0;
    virtual BOOL STDMETHODCALLTYPE GetUserModeDriverInitiatedIo(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetUserModeDriverInitiatedIo(_In_ BOOL IsUserModeDriverInitiated) = 0;
    virtual BOOL STDMETHODCALLTYPE IsActivityIdSet(VOID) = 0;
    virtual LPCGUID STDMETHODCALLTYPE GetActivityId(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetActivityId(_In_ LPCGUID ActivityId) = 0;
};

struct DECLSPEC_NOVTABLE IWudfIoIrp2 : public IWudfIoIrp
{
    virtual VOID STDMETHODCALLTYPE PrepareToForwardToSelf(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE GetCreateParameters2(_Out_opt_ PULONG Options,
                                                        _Out_opt_ PUSHORT FileAttributes,
                                                        _Out_opt_ PUSHORT ShareAccess,
                                                        _Out_opt_ PIO_SECURITY_CONTEXT *SecurityContext) = 0;
};

struct DECLSPEC_NOVTABLE IWudfPnpIrp : public IWudfIrp
{
    virtual UCHAR STDMETHODCALLTYPE GetMinorFunction(VOID) = 0;
    virtual UCHAR STDMETHODCALLTYPE GetMajorFunction(VOID) = 0;
    virtual POWER_STATE_TYPE STDMETHODCALLTYPE GetPowerType(VOID) = 0;
    virtual POWER_STATE STDMETHODCALLTYPE GetPowerState(VOID) = 0;
    virtual POWER_ACTION STDMETHODCALLTYPE GetPowerAction(VOID) = 0;
    virtual PDEVICE_CAPABILITIES STDMETHODCALLTYPE GetDeviceCapabilities(VOID) = 0;
    virtual SYSTEM_POWER_STATE STDMETHODCALLTYPE GetPowerStateSystemState(VOID) = 0;
    virtual DEVICE_POWER_STATE STDMETHODCALLTYPE GetPowerStateDeviceState(VOID) = 0;
    virtual ULONG STDMETHODCALLTYPE GetSystemPowerStateContext(VOID) = 0;
    virtual PCM_RESOURCE_LIST STDMETHODCALLTYPE GetParameterAllocatedResources(VOID) = 0;
    virtual PCM_RESOURCE_LIST STDMETHODCALLTYPE GetParameterAllocatedResourcesTranslated(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IWudfIoDispatcher : public IUnknown
{
    virtual VOID STDMETHODCALLTYPE Dispatch(_In_ IWudfIoIrp *Irp, _In_opt_ PVOID Context) = 0;
};

struct DECLSPEC_NOVTABLE IWudfRemoteDispatcher : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE BindToHandle(_In_ HANDLE Handle) = 0;
    virtual VOID STDMETHODCALLTYPE CloseHandle(VOID) = 0;
    virtual HANDLE STDMETHODCALLTYPE GetHandle(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IWudfDmaEnabler : public IUnknown
{
    virtual SIZE_T STDMETHODCALLTYPE GetFragmentLength(_In_ WDF_DMA_DIRECTION Direction) = 0;
    virtual SIZE_T STDMETHODCALLTYPE GetMaximumLength(VOID) = 0;
    virtual SIZE_T STDMETHODCALLTYPE GetMaximumScatterGatherElements(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetMaximumScatterGatherElements(_In_ SIZE_T MaximumElements) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCommonBuffer(_In_ SIZE_T Length,
                                                         _In_opt_ struct _WDF_COMMON_BUFFER_CONFIG *Config,
                                                         _Out_ IWudfCommonBuffer **CommonBuffer) = 0;
};

struct DECLSPEC_NOVTABLE IWudfDeviceStack : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE CreateDevice(_In_ ULONG DriverId,
                                                   _In_ IFxMessageDispatch *Dispatch,
                                                   _Out_ IWudfDevice **Device) = 0;
    virtual HRESULT STDMETHODCALLTYPE AttachDevice(_In_ IWudfDevice *Device,
                                                   _Out_ IWudfDevice **AttachedTo) = 0;
    virtual HRESULT STDMETHODCALLTYPE DetachDevice(_In_ IWudfDevice *Device) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateWdfFile(_In_ IWudfDevice *Device,
                                                    _In_ IWudfDevice *RelatedDevice,
                                                    _In_opt_ PCWSTR FileName,
                                                    _Out_ IWudfFile **File) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateWdfFileForOpenHandle(_In_ IWudfDevice *Device,
                                                                 _In_ IWudfDevice *RelatedDevice,
                                                                 _In_ HANDLE Handle,
                                                                 _Out_ IWudfFile **File) = 0;
    virtual VOID STDMETHODCALLTYPE CloseFile(_In_ IWudfFile *File) = 0;
    virtual HRESULT STDMETHODCALLTYPE AllocateIoIrp(_In_ IWudfDevice *Device,
                                                    _In_ ULONG StackSize,
                                                    _Out_ IWudfIoIrp **Irp) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateDeviceInterface(_In_ LPCGUID InterfaceGuid,
                                                            _In_opt_ PCWSTR ReferenceString) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceInterfaceState(_In_ LPCGUID InterfaceGuid,
                                                              _In_opt_ PCWSTR ReferenceString,
                                                              _In_ BOOL Enable) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateSymbolicLink(_In_ PCWSTR SymbolicLink,
                                                         _In_opt_ PCWSTR ReferenceString) = 0;
    virtual VOID STDMETHODCALLTYPE RegisterMultiTransportDispatcher(_In_ IFxMessageDispatch *Dispatch) = 0;
    virtual HRESULT STDMETHODCALLTYPE RegisterRemoteInterfaceNotification(_In_ IFxMessageDispatch *Dispatch,
                                                                          _In_ LPCGUID InterfaceGuid,
                                                                          _In_ BOOL IncludeExisting) = 0;
    virtual HRESULT STDMETHODCALLTYPE PostEvent(_In_ REFGUID EventGuid,
                                                _In_ WDF_EVENT_TYPE EventType,
                                                _In_reads_bytes_opt_(DataCb) PUCHAR Data,
                                                _In_ ULONG DataCb) = 0;
    virtual VOID STDMETHODCALLTYPE InvalidateDeviceState(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetPowerState(_In_ ULONG PowerStateType,
                                                 _In_ ULONG PowerState,
                                                 _Out_opt_ PULONG PreviousState) = 0;
    virtual HRESULT STDMETHODCALLTYPE RequestPowerIrp(_In_ UCHAR MinorFunction,
                                                      _In_ POWER_STATE PowerState,
                                                      _In_ PFN_WUDF_POWER_COMPLETION Completion,
                                                      _In_opt_ PVOID Context) = 0;
    virtual WUDF_DISPATCHER_TYPE STDMETHODCALLTYPE GetDispatcherType(VOID) = 0;
    virtual HRESULT STDMETHODCALLTYPE SaveIdleState(_In_ BOOL Enabled) = 0;
    virtual HRESULT STDMETHODCALLTYPE RetrieveIdleState(_Out_ BOOL *Enabled) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateRegistryEntry(_In_ UMINT::PWDF_PROPERTY_STORE_ROOT Root,
                                                          _In_ UMINT::WDF_PROPERTY_STORE_RETRIEVE_FLAGS Flags,
                                                          _In_ REGSAM DesiredAccess,
                                                          _In_opt_ PCWSTR SubkeyPath,
                                                          _Out_ HKEY *Key,
                                                          _Out_opt_ UMINT::WDF_PROPERTY_STORE_DISPOSITION *Disposition) = 0;
    virtual VOID STDMETHODCALLTYPE GetDeviceStackPreferredTransferMode(_Out_ UMINT::WDF_DEVICE_IO_BUFFER_RETRIEVAL *RetrievalMode,
                                                                       _Out_ UMINT::WDF_DEVICE_IO_TYPE *ReadWritePreference,
                                                                       _Out_ UMINT::WDF_DEVICE_IO_TYPE *IoctlPreference) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStackCapabilities(_Out_ PSTACK_DEVICE_CAPABILITIES Capabilities) = 0;
    virtual VOID STDMETHODCALLTYPE SetD3ColdSupport(_In_ BOOLEAN Enable) = 0;
    virtual BOOL STDMETHODCALLTYPE InitializeUsbSS(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SubmitUsbIdleNotification(_In_ PUSB_IDLE_CALLBACK_INFO CallbackInfo,
                                                             _In_ PFN_WUDF_COMPLETION_ROUTINE Completion,
                                                             _In_opt_ PVOID Context) = 0;
    virtual VOID STDMETHODCALLTYPE CancelUsbSS(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SignalUsbSSCallbackProcessingComplete(VOID) = 0;
    virtual BOOL STDMETHODCALLTYPE UpdateIdleWakeWmiInstance(_In_ WmiIdleWakeInstanceUpdate Update) = 0;
    virtual HKEY STDMETHODCALLTYPE GetDeviceRegistryKey(VOID) = 0;
    virtual IWudfDevice * STDMETHODCALLTYPE GetPPO(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetPPO(_In_opt_ IWudfDevice *Device) = 0;
    virtual HRESULT STDMETHODCALLTYPE RegisterTargetDeviceNotification(_In_ IWudfTargetCallbackDeviceChange *Callback,
                                                                       _In_ HANDLE Target,
                                                                       _Out_ PULONG64 Context) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnregisterTargetDeviceNotification(_In_ ULONG64 Context) = 0;
    virtual ULONG64 STDMETHODCALLTYPE GetNextRemoteInterfaceID(VOID) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateRemoteDispatcher(_Out_ IWudfIoDispatcher **IoDispatcher,
                                                             _Out_ IWudfRemoteDispatcher **RemoteDispatcher) = 0;
    virtual PUMDF_VERSION_DATA STDMETHODCALLTYPE GetMinDriverVersion(VOID) = 0;
    virtual BOOL STDMETHODCALLTYPE ShouldPreserveIrpCompletionStatusCompatibility(VOID) = 0;
    virtual BOOL STDMETHODCALLTYPE IsNullFileObjectSupportEnabled(VOID) = 0;
    virtual HRESULT STDMETHODCALLTYPE MapIoSpace(_In_ PHYSICAL_ADDRESS PhysicalAddress,
                                                 _In_ SIZE_T NumberOfBytes,
                                                 _In_ MEMORY_CACHING_TYPE CacheType,
                                                 _Out_ PVOID *PseudoBaseAddress,
                                                 _Out_ PVOID *UsermodeBaseAddress) = 0;
    virtual VOID STDMETHODCALLTYPE UnmapIoSpace(_In_ PVOID PseudoBaseAddress, _In_ SIZE_T NumberOfBytes) = 0;
    virtual VOID STDMETHODCALLTYPE ReadFromHardware(_In_ UMINT::WDF_DEVICE_HWACCESS_TARGET_TYPE Type,
                                                    _In_ UMINT::WDF_DEVICE_HWACCESS_TARGET_SIZE Size,
                                                    _In_ PVOID Register,
                                                    _Out_opt_ PULONG64 Value,
                                                    _Out_opt_ PVOID Buffer,
                                                    _In_ ULONG Count) = 0;
    virtual VOID STDMETHODCALLTYPE WriteToHardware(_In_ UMINT::WDF_DEVICE_HWACCESS_TARGET_TYPE Type,
                                                   _In_ UMINT::WDF_DEVICE_HWACCESS_TARGET_SIZE Size,
                                                   _In_ PVOID Register,
                                                   _In_ ULONG64 Value,
                                                   _In_opt_ PVOID Buffer,
                                                   _In_ ULONG Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeInterrupt(_In_ WUDF_INTERRUPT_CONTEXT InterruptContext,
                                                          _In_ HANDLE Event,
                                                          _In_ CM_SHARE_DISPOSITION ShareVector,
                                                          _Out_ RD_INTERRUPT_CONTEXT *RdInterruptContext) = 0;
    virtual HRESULT STDMETHODCALLTYPE ControlInterrupt(_In_ RD_INTERRUPT_CONTEXT RdInterruptContext,
                                                       _In_ InterruptControlType ControlType) = 0;
    virtual HRESULT STDMETHODCALLTYPE AssignInterruptResources(_In_ RD_INTERRUPT_CONTEXT RdInterruptContext,
                                                               _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR Raw,
                                                               _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR Translated,
                                                               _In_ PWDF_INTERRUPT_INFO InterruptInfo,
                                                               _In_ BOOLEAN PassiveHandling) = 0;
    virtual HRESULT STDMETHODCALLTYPE AcknowledgeInterrupt(_In_ RD_INTERRUPT_CONTEXT RdInterruptContext,
                                                           _In_ BOOLEAN Claimed) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetInterruptPolicy(_In_ RD_INTERRUPT_CONTEXT RdInterruptContext,
                                                         _In_ WDF_INTERRUPT_POLICY Policy,
                                                         _In_ WDF_INTERRUPT_PRIORITY Priority,
                                                         _In_ PGROUP_AFFINITY TargetProcessorSet) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetUnifiedPropertyData(_In_ UMINT::PWDF_PROPERTY_STORE_ROOT Root,
                                                             _In_ const DEVPROPKEY *PropertyKey,
                                                             _In_ LCID Lcid,
                                                             _In_ ULONG Flags,
                                                             _In_ DEVPROPTYPE Type,
                                                             _In_ ULONG BufferCb,
                                                             _In_opt_ PVOID Buffer) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetUnifiedPropertyData(_In_ UMINT::PWDF_PROPERTY_STORE_ROOT Root,
                                                             _In_ const DEVPROPKEY *PropertyKey,
                                                             _In_ LCID Lcid,
                                                             _In_ ULONG Flags,
                                                             _In_ ULONG BufferCb,
                                                             _Out_ DEVPROPTYPE *Type,
                                                             _Out_ PULONG RequiredCb,
                                                             _Out_opt_ PVOID Buffer) = 0;
    virtual VOID STDMETHODCALLTYPE SetHidInterfaceSupport(VOID) = 0;
    virtual HRESULT STDMETHODCALLTYPE HidNotifyPresence(_In_ BOOLEAN IsPresent) = 0;
    virtual VOID STDMETHODCALLTYPE GetPdoProperties(_Out_opt_ PCWSTR *DeviceInstanceId,
                                                    _Out_opt_ PCWSTR *HardwareIds,
                                                    _Out_opt_ PCWSTR *CompatibleIds,
                                                    _Out_opt_ PCWSTR *DriverKeyName) = 0;
};

struct DECLSPEC_NOVTABLE IWudfDeviceStack2 : public IWudfDeviceStack
{
    virtual HRESULT STDMETHODCALLTYPE GetInterfaceSymbolicLink(_In_ LPCGUID InterfaceGuid,
                                                               _In_opt_ PCWSTR ReferenceString,
                                                               _Out_ PCWSTR *SymbolicLink) = 0;
    virtual HRESULT STDMETHODCALLTYPE PoFxRegisterDevice(_In_ ULONG64 DeviceFlags,
                                                         _In_ BOOLEAN DirectedPowerTransitionEnabled) = 0;
    virtual VOID STDMETHODCALLTYPE PoFxUnregisterDevice(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE PoFxStartDevicePowerManagement(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE PoFxIdleComponent(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE PoFxActivateComponent(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE PoFxCompleteDevicePowerNotRequired(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE PoFxReportDevicePoweredOn(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE PoFxSetDeviceIdleTimeout(_In_ ULONG64 IdleTimeout) = 0;
    virtual VOID STDMETHODCALLTYPE PoFxSimulateDevicePowerRequiredInReflector(VOID) = 0;
    virtual HRESULT STDMETHODCALLTYPE AllocateIfrMemory(_In_ PCWSTR ServiceName,
                                                        _In_ ULONG BufferSizeInPages,
                                                        _In_ BOOL IsDriverIfr,
                                                        _In_ BOOL ReuseExisting,
                                                        _Out_ PVOID *Buffer,
                                                        _Out_ PULONG BufferCb) = 0;
    virtual HRESULT STDMETHODCALLTYPE OpenUSBCommunicationChannel(_In_ IWudfDevice *Device,
                                                                  _In_ IWudfDevice *RelatedDevice,
                                                                  _Out_ IWudfFile **File) = 0;
    virtual HRESULT STDMETHODCALLTYPE UpdateProcessKeepAliveCount(_In_ IWudfFile *File, _In_ BOOL Increment) = 0;
    virtual HRESULT STDMETHODCALLTYPE ReenumerateSelf(VOID) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateDevice2(_In_ ULONG DriverId,
                                                    _In_ IFxMessageDispatch *Dispatch,
                                                    _In_ ULONG DeviceExtensionSize,
                                                    _Out_ IWudfDevice2 **Device) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConnectInterrupt(_In_ RD_INTERRUPT_CONTEXT RdInterruptContext,
                                                       _Out_ PBOOLEAN IsConnectingOrConnected) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceDirectory(_Out_ PCWSTR *Directory) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDriverDataDirectory(_In_ PCWSTR ServiceName, _Out_ PCWSTR *Directory) = 0;
    virtual VOID STDMETHODCALLTYPE PoFxCompleteDirectedPowerDown(VOID) = 0;
    virtual HRESULT STDMETHODCALLTYPE DmaAction(_In_ PDMA_INPUT_PARAMS Input, _Out_ PDMA_OUTPUT_PARAMS Output) = 0;
    virtual VOID STDMETHODCALLTYPE SetAlignmentRequirement(_In_ ULONG AlignmentRequirement) = 0;
    virtual ULONG STDMETHODCALLTYPE GetAlignmentRequirement(VOID) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryForInterface(_In_ ULONG InterfaceType,
                                                        _In_opt_ PVOID InterfaceSpecificData,
                                                        _In_ ULONG InterfaceSize,
                                                        _Inout_ struct _INTERFACE *Interface) = 0;
};

struct DECLSPEC_NOVTABLE IWudfHost : public IUnknown
{
    virtual BOOL STDMETHODCALLTYPE IsCurrentThreadImpersonated(VOID) = 0;
    virtual LPCGUID STDMETHODCALLTYPE GetLifetimeId(VOID) = 0;
    virtual WUDF_BOOT_MODE STDMETHODCALLTYPE GetUmdfBootMode(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IWudfHost2 : public IWudfHost
{
    virtual IWudfIrp * STDMETHODCALLTYPE GetIrpFromListEntry(_In_ PLIST_ENTRY ListEntry) = 0;
};

struct DECLSPEC_NOVTABLE IWudfCompanion : public IUnknown
{
    virtual NTSTATUS STDMETHODCALLTYPE CreateDevice(_In_ IFxCompanionDispatch *Dispatch) = 0;
    virtual VOID STDMETHODCALLTYPE SetContext(_In_opt_ PVOID Context) = 0;
    virtual PVOID STDMETHODCALLTYPE GetContext(VOID) = 0;
    virtual HANDLE STDMETHODCALLTYPE GetSecureDeviceHandle(VOID) = 0;
    virtual PUMDF_VERSION_DATA STDMETHODCALLTYPE GetDriverVersion(VOID) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE AllocateIfrMemory(_In_ PCWSTR ServiceName,
                                                         _In_ ULONG BufferSizeInPages,
                                                         _In_ BOOL IsDriverIfr,
                                                         _In_ BOOL ReuseExisting,
                                                         _Out_ PVOID *Buffer,
                                                         _Out_ PULONG BufferCb) = 0;
};

/* Handed to the driver's AddDevice; the union member depends on DriverType */
typedef struct _WUDF_DRIVER_LOAD_CONTEXT
{
    WUDF_DRIVER_TYPE DriverType;
    union
    {
        IWudfDeviceStack *DeviceStack;
        IWudfCompanion *Companion;
    };
} WUDF_DRIVER_LOAD_CONTEXT, *PWUDF_DRIVER_LOAD_CONTEXT;

#endif /* __cplusplus */
