/*
 * PROJECT:     ReactOS WDI upper edge
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Adapter registry settings
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wdiwifi.h"

#define NDEBUG
#include <debug.h>

/* Adapter registry keywords, with their defaults and limits */
typedef struct _WDI_KNOB
{
    PCWSTR Keyword;
    ULONG Default;
    ULONG Minimum;
    ULONG Maximum;
    SIZE_T Offset;
    BOOLEAN IsBoolean;
} WDI_KNOB;

static const WDI_KNOB WdiKnobs[] =
{
    { L"TaskTimeout", 30000, 10000, 60000, FIELD_OFFSET(WDI_ADAPTER, TaskTimeout), FALSE },
    { L"CommandTimeout", 10000, 250, 30000, FIELD_OFFSET(WDI_ADAPTER, CommandTimeout), FALSE },
    { L"UnreachableThreshold", 3000, 500, 10000, FIELD_OFFSET(WDI_ADAPTER, UnreachableThreshold), FALSE },
    { L"SoftwareRadioOff", 0, 0, 1, FIELD_OFFSET(WDI_ADAPTER, SoftwareRadioOff), TRUE }
};

static
NDIS_STATUS
WdiOpenConfiguration(
    _In_ PWDI_ADAPTER Adapter,
    _Out_ PNDIS_HANDLE ConfigurationHandle)
{
    NDIS_CONFIGURATION_OBJECT Object;

    RtlZeroMemory(&Object, sizeof(Object));
    Object.Header.Type = NDIS_OBJECT_TYPE_CONFIGURATION_OBJECT;
    Object.Header.Revision = NDIS_CONFIGURATION_OBJECT_REVISION_1;
    Object.Header.Size = NDIS_SIZEOF_CONFIGURATION_OBJECT_REVISION_1;
    Object.NdisHandle = Adapter->MiniportAdapterHandle;

    return NdisOpenConfigurationEx(&Object, ConfigurationHandle);
}

_Use_decl_annotations_
VOID
NTAPI
WdiReadKnobs(
    PWDI_ADAPTER Adapter)
{
    PNDIS_CONFIGURATION_PARAMETER Parameter;
    NDIS_HANDLE Configuration = NULL;
    NDIS_STRING Keyword;
    NDIS_STATUS Status;
    ULONG Value;
    ULONG i;

    if (WdiOpenConfiguration(Adapter, &Configuration) != NDIS_STATUS_SUCCESS)
        Configuration = NULL;

    for (i = 0; i < RTL_NUMBER_OF(WdiKnobs); i++)
    {
        Value = WdiKnobs[i].Default;

        if (Configuration != NULL)
        {
            RtlInitUnicodeString(&Keyword, WdiKnobs[i].Keyword);
            NdisReadConfiguration(&Status, &Parameter, Configuration, &Keyword, NdisParameterHexInteger);
            if (Status == NDIS_STATUS_SUCCESS &&
                Parameter->ParameterData.IntegerData >= WdiKnobs[i].Minimum &&
                Parameter->ParameterData.IntegerData <= WdiKnobs[i].Maximum)
            {
                Value = Parameter->ParameterData.IntegerData;
            }
        }

        if (WdiKnobs[i].IsBoolean)
            *(PBOOLEAN)((PUCHAR)Adapter + WdiKnobs[i].Offset) = (BOOLEAN)Value;
        else
            *(PULONG)((PUCHAR)Adapter + WdiKnobs[i].Offset) = Value;
    }

    if (Configuration != NULL)
        NdisCloseConfiguration(Configuration);
}

/* A NetworkAddress override only counts when it is a locally administered unicast address */
_Use_decl_annotations_
BOOLEAN
NTAPI
WdiReadConfiguredAddress(
    PWDI_ADAPTER Adapter,
    PWDI_MAC_ADDRESS Address)
{
    static const UCHAR Zero[6] = { 0 };
    NDIS_HANDLE Configuration;
    NDIS_STATUS Status;
    PUCHAR NetworkAddress;
    UINT Length;
    BOOLEAN Valid = FALSE;

    if (WdiOpenConfiguration(Adapter, &Configuration) != NDIS_STATUS_SUCCESS)
        return FALSE;

    NdisReadNetworkAddress(&Status, (PVOID *)&NetworkAddress, &Length, Configuration);
    if (Status == NDIS_STATUS_SUCCESS &&
        Length == sizeof(Address->Address) &&
        (NetworkAddress[0] & 0x03) == 0x02 &&
        RtlCompareMemory(NetworkAddress, Zero, sizeof(Zero)) != sizeof(Zero))
    {
        RtlCopyMemory(Address->Address, NetworkAddress, sizeof(Address->Address));
        Valid = TRUE;
    }

    NdisCloseConfiguration(Configuration);
    return Valid;
}
