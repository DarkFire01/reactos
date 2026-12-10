/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     UMDF 1 types shared by the host and the framework
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * The framework includes this file between wudfx_namespace_on.h and
 * wudfx_namespace_off.h, so it must not pull in other headers.
 */

#ifndef _WUDFX_H_
#define _WUDFX_H_

typedef enum _WDF_REQUEST_TYPE
{
    WdfRequestUndefined = 0,
    WdfRequestCreate = 1,
    WdfRequestCleanup = 2,
    WdfRequestRead = 3,
    WdfRequestWrite = 4,
    WdfRequestDeviceIoControl = 5,
    WdfRequestClose = 6,
    WdfRequestUsb = 7,
    WdfRequestOther = 8,
    WdfRequestInternalIoctl = 9,
    WdfRequestTypeNoFormat = 10,
    WdfRequestFlushBuffers = 11,
    WdfRequestQueryInformation = 12,
    WdfRequestSetInformation = 13,
    WdfRequestMaximum = 14
} WDF_REQUEST_TYPE, *PWDF_REQUEST_TYPE;

typedef enum _WDF_PROPERTY_STORE_ROOT_CLASS
{
    WdfPropertyStoreRootClassHardwareKey = 0,
    WdfPropertyStoreRootClassSoftwareKey = 1,
    WdfPropertyStoreRootClassDeviceInterfaceKey = 2,
    WdfPropertyStoreRootClassLegacyHardwareKey = 3,
    WdfPropertyStoreRootDriverParametersKey = 4,
    WdfPropertyStoreRootDriverPersistentStateKey = 5,
    WdfPropertyStoreRootMaximum = 6
} WDF_PROPERTY_STORE_ROOT_CLASS, *PWDF_PROPERTY_STORE_ROOT_CLASS;

typedef struct _WDF_PROPERTY_STORE_ROOT
{
    ULONG LengthCb;
    WDF_PROPERTY_STORE_ROOT_CLASS RootClass;
    union
    {
        struct
        {
            PCWSTR ServiceName;
        } HardwareKey;
        struct
        {
            const GUID *InterfaceGUID;
            PCWSTR ReferenceString;
        } DeviceInterfaceKey;
        struct
        {
            PCWSTR LegacyMapName;
        } LegacyHardwareKey;
        struct
        {
            PCWSTR ServiceName;
        } ParametersKey;
    } Qualifier;
} WDF_PROPERTY_STORE_ROOT, *PWDF_PROPERTY_STORE_ROOT;

typedef enum _WDF_PROPERTY_STORE_RETRIEVE_FLAGS
{
    WdfPropertyStoreNormal = 0,
    WdfPropertyStoreCreateIfMissing = 1,
    WdfPropertyStoreCreateVolatile = 2,
    WdfPropertyStoreRetrieveFlagsMask = 3
} WDF_PROPERTY_STORE_RETRIEVE_FLAGS, *PWDF_PROPERTY_STORE_RETRIEVE_FLAGS;

typedef enum _WDF_PROPERTY_STORE_DISPOSITION
{
    CreatedNewStore = 1,
    OpenedExistingStore = 2
} WDF_PROPERTY_STORE_DISPOSITION, *PWDF_PROPERTY_STORE_DISPOSITION;

typedef enum _WDF_DEVICE_IO_BUFFER_RETRIEVAL
{
    WdfDeviceIoBufferRetrievalInvalid = 0,
    WdfDeviceIoBufferRetrievalCopyImmediately = 1,
    WdfDeviceIoBufferRetrievalDeferred = 2,
    WdfDeviceIoBufferRetrievalMaximum = 3
} WDF_DEVICE_IO_BUFFER_RETRIEVAL, *PWDF_DEVICE_IO_BUFFER_RETRIEVAL;

typedef enum _WDF_DEVICE_IO_TYPE
{
    WdfDeviceIoUndefined = 0,
    WdfDeviceIoNeither = 1,
    WdfDeviceIoBuffered = 2,
    WdfDeviceIoDirect = 3,
    WdfDeviceIoBufferedOrDirect = 4,
    WdfDeviceIoMaximum = 5
} WDF_DEVICE_IO_TYPE, *PWDF_DEVICE_IO_TYPE;

typedef enum _WDF_DEVICE_HWACCESS_TARGET_TYPE
{
    WdfDeviceHwAccessTargetTypeInvalid = 0,
    WdfDeviceHwAccessTargetTypeRegister = 1,
    WdfDeviceHwAccessTargetTypeRegisterBuffer = 2,
    WdfDeviceHwAccessTargetTypePort = 3,
    WdfDeviceHwAccessTargetTypePortBuffer = 4,
    WdfDeviceHwAccessTargetTypeMaximum = 5
} WDF_DEVICE_HWACCESS_TARGET_TYPE, *PWDF_DEVICE_HWACCESS_TARGET_TYPE;

typedef enum _WDF_DEVICE_HWACCESS_TARGET_SIZE
{
    WdfDeviceHwAccessTargetSizeInvalid = 0,
    WdfDeviceHwAccessTargetSizeUchar = 1,
    WdfDeviceHwAccessTargetSizeUshort = 2,
    WdfDeviceHwAccessTargetSizeUlong = 3,
    WdfDeviceHwAccessTargetSizeUlong64 = 4,
    WdfDeviceHwAccessTargetSizeMaximum = 5
} WDF_DEVICE_HWACCESS_TARGET_SIZE, *PWDF_DEVICE_HWACCESS_TARGET_SIZE;

typedef enum _WDF_FILE_INFORMATION_CLASS
{
    WdfFileInformationDirectory = 1,
    WdfFileInformationFullDirectory,
    WdfFileInformationBothDirectory,
    WdfFileInformationBasic,
    WdfFileInformationStandard,
    WdfFileInformationInternal,
    WdfFileInformationEa,
    WdfFileInformationAccess,
    WdfFileInformationName,
    WdfFileInformationRename,
    WdfFileInformationLink,
    WdfFileInformationNames,
    WdfFileInformationDisposition,
    WdfFileInformationPosition,
    WdfFileInformationFullEa,
    WdfFileInformationMode,
    WdfFileInformationAlignment,
    WdfFileInformationAll,
    WdfFileInformationAllocation,
    WdfFileInformationEndOfFile,
    WdfFileInformationAlternateName,
    WdfFileInformationStream,
    WdfFileInformationPipe,
    WdfFileInformationPipeLocal,
    WdfFileInformationPipeRemote,
    WdfFileInformationMailslotQuery,
    WdfFileInformationMailslotSet,
    WdfFileInformationCompression,
    WdfFileInformationObjectId,
    WdfFileInformationCompletion,
    WdfFileInformationMoveCluster,
    WdfFileInformationQuota,
    WdfFileInformationReparsePoint,
    WdfFileInformationNetworkOpen,
    WdfFileInformationAttributeTag,
    WdfFileInformationTracking,
    WdfFileInformationIdBothDirectory,
    WdfFileInformationIdFullDirectory,
    WdfFileInformationValidDataLength,
    WdfFileInformationShortName,
    WdfFileInformationIoCompletionNotification,
    WdfFileInformationIoStatusBlockRange,
    WdfFileInformationIoPriorityHint,
    WdfFileInformationSfioReserve,
    WdfFileInformationSfioVolume,
    WdfFileInformationHardLink,
    WdfFileInformationProcessIdsUsingFile,
    WdfFileInformationNormalizedName,
    WdfFileInformationNetworkPhysicalName,
    WdfFileInformationIdGlobalTxDirectory,
    WdfFileInformationIsRemoteDevice,
    WdfFileInformationAttributeCache,
    WdfFileInformationMaximum
} WDF_FILE_INFORMATION_CLASS, *PWDF_FILE_INFORMATION_CLASS;

typedef enum _WDF_EVENT_TYPE
{
    WdfEventReserved = 0,
    WdfEventBroadcast = 1,
    WdfEventMaximum = 2
} WDF_EVENT_TYPE, *PWDF_EVENT_TYPE;

typedef enum _WUDF_TRI_STATE
{
    WudfUseDefault = 0,
    WudfFalse = 1,
    WudfTrue = 2
} WUDF_TRI_STATE, *PWUDF_TRI_STATE;

typedef struct _WUDFMEMORY_OFFSET
{
    SIZE_T BufferOffset;
    SIZE_T BufferLength;
} WUDFMEMORY_OFFSET, *PWUDFMEMORY_OFFSET;

#endif /* _WUDFX_H_ */
