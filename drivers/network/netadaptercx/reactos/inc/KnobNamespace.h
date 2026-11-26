/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Group of tunables sharing one registry location
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/*
 * NDIS reads knobs from the registry and can update them at run time. This
 * version applies the defaults only, which is what NDIS ends up with when
 * no knob is set in the registry.
 */

#include <KnobDescriptor.h>

typedef enum _CONFIG_KNOB_NAMESPACE_TYPE
{
    ConfigKnobNamespaceNdisGlobal = 0,
    ConfigKnobNamespaceNetworkInterface = 1,
    ConfigKnobNamespaceNetworkInterfaceProfile = 2,
    ConfigKnobNamespaceCpuExecutionContext = 3,
} CONFIG_KNOB_NAMESPACE_TYPE;

typedef struct _CONFIG_KNOB_NAMESPACE
{
    CONFIG_KNOB_NAMESPACE_TYPE NamespaceType;
    GUID ObjectId;
} CONFIG_KNOB_NAMESPACE;

typedef
BOOLEAN
KNOB_VALIDATE_ROUTINE(
    _In_ PVOID Context,
    _In_ KnobDescriptor const *Knob,
    _Inout_ ULONG64 &Value);

typedef
NTSTATUS
KNOB_UPDATE_ROUTINE(
    _In_ PVOID Context,
    _In_ KnobDescriptor const *Knob,
    _In_ ULONG64 NewValue);

class KnobNamespace
{
public:
    static
    VOID
    InitializeSubsystem(VOID)
    {
    }

    VOID
    Initialize(
        _In_opt_ PDRIVER_OBJECT DriverObject,
        _In_ CONFIG_KNOB_NAMESPACE const *Namespace)
    {
        m_driverObject = DriverObject;
        m_id = *Namespace;
    }

    NTSTATUS
    AddKnobCollection(
        _In_reads_(Count) KnobDescriptor const *Knobs,
        _In_ SIZE_T Count,
        _In_opt_ KNOB_VALIDATE_ROUTINE *ValidateRoutine,
        _In_opt_ KNOB_UPDATE_ROUTINE *UpdateRoutine,
        _In_opt_ PVOID Context)
    {
        SIZE_T index;

        UNREFERENCED_PARAMETER(ValidateRoutine);
        UNREFERENCED_PARAMETER(UpdateRoutine);
        UNREFERENCED_PARAMETER(Context);

        for (index = 0; index < Count; index++)
            Knobs[index].SetCurrentValue(Knobs[index].DefaultValue);

        return STATUS_SUCCESS;
    }

private:
    PDRIVER_OBJECT m_driverObject = nullptr;
    CONFIG_KNOB_NAMESPACE m_id = {};
};
