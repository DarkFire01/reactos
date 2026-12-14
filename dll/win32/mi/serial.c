/*
 * PROJECT:     ReactOS Management Infrastructure API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Serializer, deserializer and hosted provider entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(mi);

/* FUNCTIONS ******************************************************************/

MI_Result
MI_CALL
MipSerializerCreate(
    _In_ MI_Application *Application,
    _In_ MI_Uint32 Flags,
    _In_ MI_Char *Format,
    _Out_ MI_Serializer *Serializer)
{
    if (!MipApplicationFromHandle(Application) || !Format || !Serializer || Flags)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Serializer, sizeof(*Serializer));
    FIXME("Serializer format %S is not supported\n", Format);
    return MI_RESULT_NOT_SUPPORTED;
}

MI_Result
MI_CALL
MipDeserializerCreate(
    _In_ MI_Application *Application,
    _In_ MI_Uint32 Flags,
    _In_ MI_Char *Format,
    _Out_ MI_Deserializer *Deserializer)
{
    if (!MipApplicationFromHandle(Application) || !Format || !Deserializer || Flags)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Deserializer, sizeof(*Deserializer));
    FIXME("Deserializer format %S is not supported\n", Format);
    return MI_RESULT_NOT_SUPPORTED;
}

static
MI_Result
MI_CALL
MipSerializerClose(
    _Inout_ MI_Serializer *Serializer)
{
    if (!Serializer)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Serializer, sizeof(*Serializer));
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipSerializeClass(
    _Inout_ MI_Serializer *Serializer,
    _In_ MI_Uint32 Flags,
    _In_ const MI_Class *ClassObject,
    _Out_writes_bytes_opt_(ClientBufferLength) MI_Uint8 *ClientBuffer,
    _In_ MI_Uint32 ClientBufferLength,
    _Out_ MI_Uint32 *ClientBufferNeeded)
{
    if (!Serializer || !ClassObject || !ClientBufferNeeded)
        return MI_RESULT_INVALID_PARAMETER;

    *ClientBufferNeeded = 0;
    return MI_RESULT_NOT_SUPPORTED;
}

static
MI_Result
MI_CALL
MipSerializeInstance(
    _Inout_ MI_Serializer *Serializer,
    _In_ MI_Uint32 Flags,
    _In_ const MI_Instance *InstanceObject,
    _Out_writes_bytes_opt_(ClientBufferLength) MI_Uint8 *ClientBuffer,
    _In_ MI_Uint32 ClientBufferLength,
    _Out_ MI_Uint32 *ClientBufferNeeded)
{
    if (!Serializer || !InstanceObject || !ClientBufferNeeded)
        return MI_RESULT_INVALID_PARAMETER;

    *ClientBufferNeeded = 0;
    return MI_RESULT_NOT_SUPPORTED;
}

const MI_SerializerFT MipSerializerFT =
{
    MipSerializerClose,
    MipSerializeClass,
    MipSerializeInstance
};

static
MI_Result
MI_CALL
MipDeserializerClose(
    _Inout_ MI_Deserializer *Deserializer)
{
    if (!Deserializer)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Deserializer, sizeof(*Deserializer));
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipDeserializeClass(
    _Inout_ MI_Deserializer *Deserializer,
    _In_ MI_Uint32 Flags,
    _In_reads_(SerializedBufferLength) MI_Uint8 *SerializedBuffer,
    _In_ MI_Uint32 SerializedBufferLength,
    _In_opt_ MI_Class *ParentClass,
    _In_opt_z_ const MI_Char *ServerName,
    _In_opt_z_ const MI_Char *NamespaceName,
    _In_opt_ MI_Deserializer_ClassObjectNeeded ClassObjectNeeded,
    _In_opt_ void *ClassObjectNeededContext,
    _Out_opt_ MI_Uint32 *SerializedBufferRead,
    _Outptr_ MI_Class **ClassObject,
    _Outptr_opt_result_maybenull_ MI_Instance **CimErrorDetails)
{
    if (SerializedBufferRead)
        *SerializedBufferRead = 0;
    if (CimErrorDetails)
        *CimErrorDetails = NULL;
    if (!Deserializer || !SerializedBuffer || !ClassObject)
        return MI_RESULT_INVALID_PARAMETER;

    *ClassObject = NULL;
    return MI_RESULT_NOT_SUPPORTED;
}

static
MI_Result
MI_CALL
MipDeserializerGetClassName(
    _Inout_ MI_Deserializer *Deserializer,
    _In_reads_(SerializedBufferLength) MI_Uint8 *SerializedBuffer,
    _In_ MI_Uint32 SerializedBufferLength,
    _Out_writes_opt_(*ClassNameLength) MI_Char *ClassName,
    _Inout_ MI_Uint32 *ClassNameLength,
    _Outptr_opt_result_maybenull_ MI_Instance **CimErrorDetails)
{
    if (CimErrorDetails)
        *CimErrorDetails = NULL;
    if (!Deserializer || !SerializedBuffer || !ClassNameLength)
        return MI_RESULT_INVALID_PARAMETER;

    return MI_RESULT_NOT_SUPPORTED;
}

static
MI_Result
MI_CALL
MipDeserializeInstance(
    _Inout_ MI_Deserializer *Deserializer,
    _In_ MI_Uint32 Flags,
    _In_reads_(SerializedBufferLength) MI_Uint8 *SerializedBuffer,
    _In_ MI_Uint32 SerializedBufferLength,
    _In_reads_opt_(NumberClassObjects) MI_Class **ClassObjects,
    _In_ MI_Uint32 NumberClassObjects,
    _In_opt_ MI_Deserializer_ClassObjectNeeded ClassObjectNeeded,
    _In_opt_ void *ClassObjectNeededContext,
    _Out_opt_ MI_Uint32 *SerializedBufferRead,
    _Outptr_ MI_Instance **InstanceObject,
    _Outptr_opt_result_maybenull_ MI_Instance **CimErrorDetails)
{
    if (SerializedBufferRead)
        *SerializedBufferRead = 0;
    if (CimErrorDetails)
        *CimErrorDetails = NULL;
    if (!Deserializer || !SerializedBuffer || !InstanceObject)
        return MI_RESULT_INVALID_PARAMETER;

    *InstanceObject = NULL;
    return MI_RESULT_NOT_SUPPORTED;
}

/* The class and instance name readers share one entry, as the host does */
const MI_DeserializerFT MipDeserializerFT =
{
    MipDeserializerClose,
    MipDeserializeClass,
    MipDeserializerGetClassName,
    MipDeserializerGetClassName,
    MipDeserializeInstance,
    MipDeserializerGetClassName
};

/* Hosted providers *********************************************************/

static
MI_Result
MI_CALL
MipHostedProviderClose(
    _Inout_ MI_HostedProvider *Provider)
{
    if (!Provider)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Provider, sizeof(*Provider));
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipHostedProviderGetApplication(
    _In_ MI_HostedProvider *Provider,
    _Out_ MI_Application *Application)
{
    if (Application)
        ZeroMemory(Application, sizeof(*Application));

    return MI_RESULT_INVALID_PARAMETER;
}

const MI_HostedProviderFT MipHostedProviderFT =
{
    MipHostedProviderClose,
    MipHostedProviderGetApplication
};
