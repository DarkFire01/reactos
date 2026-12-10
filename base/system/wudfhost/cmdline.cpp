/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver host command line
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

/*
 * The driver manager starts the host as
 * "WUDFHost.exe" -HostGUID:{guid} -IoEventPortName:<port> -SystemEventPortName:<port>
 *   -IoCancelEventPortName:<port> -NonStateChangingEventPortName:<port> -LifetimeId:{guid}
 *   -DeviceGroupId:<group> -HostArg:<n>
 * Names are matched case sensitively, -ImagePath: and -HostArg: are not.
 */

typedef enum _HOST_SWITCH_VALUE
{
    HostSwitchIoEventPort,
    HostSwitchSystemEventPort,
    HostSwitchIoCancelEventPort,
    HostSwitchNonStateChangingEventPort,
    HostSwitchHostGuid,
    HostSwitchLifetimeId,
    HostSwitchDeviceGroupId,
    HostSwitchImagePath,
    HostSwitchHostArg
} HOST_SWITCH_VALUE;

typedef struct _HOST_SWITCH
{
    PCWSTR Prefix;
    BOOLEAN IgnoreCase;
    HOST_SWITCH_VALUE Value;
} HOST_SWITCH;

static const HOST_SWITCH HostSwitches[] =
{
    { L"-IoEventPortName:", FALSE, HostSwitchIoEventPort },
    { L"-SystemEventPortName:", FALSE, HostSwitchSystemEventPort },
    { L"-IoCancelEventPortName:", FALSE, HostSwitchIoCancelEventPort },
    { L"-NonStateChangingEventPortName:", FALSE, HostSwitchNonStateChangingEventPort },
    { L"-HostGUID:", FALSE, HostSwitchHostGuid },
    { L"-LifetimeId:", FALSE, HostSwitchLifetimeId },
    { L"-DeviceGroupId:", FALSE, HostSwitchDeviceGroupId },
    { L"-ImagePath:", TRUE, HostSwitchImagePath },
    { L"-HostArg:", TRUE, HostSwitchHostArg },
};

/* Low nibble: unhandled exception mode, next nibble: dump mode */
#define HOST_ARG_EXCEPTION_MODE(Args) ((ULONG)((Args) & 0xF))
#define HOST_ARG_DUMP_MODE(Args) ((ULONG)(((Args) >> 4) & 0xF))

static
ULONG64
HostSanitizeHostArgs(
    _In_ ULONG64 Args)
{
    if (HOST_ARG_EXCEPTION_MODE(Args) >= WdfHostUnhandledExceptionModeMax)
    {
        HOST_TRACE("WUDFHost: unhandled exception mode %lu out of range\n", HOST_ARG_EXCEPTION_MODE(Args));
        Args &= ~(ULONG64)0xF;
    }

    if (HOST_ARG_DUMP_MODE(Args) >= WdfHostDumpModeHeapMax)
    {
        HOST_TRACE("WUDFHost: dump mode %lu out of range\n", HOST_ARG_DUMP_MODE(Args));
        Args &= ~(ULONG64)0xF0;
    }

    return Args;
}

static
VOID
HostStoreSwitch(
    _Inout_ PHOST_COMMAND_LINE CommandLine,
    _In_ HOST_SWITCH_VALUE Value,
    _In_ PWSTR Text)
{
    switch (Value)
    {
        case HostSwitchIoEventPort:
            CommandLine->IoEventPortName = Text;
            break;

        case HostSwitchSystemEventPort:
            CommandLine->SystemEventPortName = Text;
            break;

        case HostSwitchIoCancelEventPort:
            CommandLine->IoCancelEventPortName = Text;
            break;

        case HostSwitchNonStateChangingEventPort:
            CommandLine->NonStateChangingEventPortName = Text;
            break;

        case HostSwitchHostGuid:
            CommandLine->HostGuid = Text;
            break;

        case HostSwitchLifetimeId:
            CommandLine->LifetimeId = Text;
            break;

        case HostSwitchDeviceGroupId:
            CommandLine->DeviceGroupId = Text;
            break;

        case HostSwitchImagePath:
            CommandLine->ImagePath = Text;
            break;

        case HostSwitchHostArg:
            CommandLine->HostArgs = HostSanitizeHostArgs(wcstoul(Text, NULL, 10));
            break;
    }
}

VOID
NTAPI
HostParseCommandLine(
    _Out_ PHOST_COMMAND_LINE CommandLine,
    _In_ INT Argc,
    _In_reads_(Argc) PWSTR *Argv)
{
    const HOST_SWITCH *Switch;
    SIZE_T PrefixCch;
    INT Index;
    ULONG Entry;
    INT Different;

    ZeroMemory(CommandLine, sizeof(*CommandLine));

    for (Index = 0; Index < Argc; Index++)
    {
        for (Entry = 0; Entry < RTL_NUMBER_OF(HostSwitches); Entry++)
        {
            Switch = &HostSwitches[Entry];
            PrefixCch = wcslen(Switch->Prefix);

            if (Switch->IgnoreCase)
                Different = _wcsnicmp(Argv[Index], Switch->Prefix, PrefixCch);
            else
                Different = wcsncmp(Argv[Index], Switch->Prefix, PrefixCch);

            if (Different == 0)
            {
                HostStoreSwitch(CommandLine, Switch->Value, Argv[Index] + PrefixCch);
                break;
            }
        }
    }

    HOST_TRACE("WUDFHost: %d args, host %S io %S system %S cancel %S non state changing %S lifetime %S group %S image %S\n",
               Argc,
               CommandLine->HostGuid,
               CommandLine->IoEventPortName,
               CommandLine->SystemEventPortName,
               CommandLine->IoCancelEventPortName,
               CommandLine->NonStateChangingEventPortName,
               CommandLine->LifetimeId,
               CommandLine->DeviceGroupId,
               CommandLine->ImagePath);
}

VOID
NTAPI
HostGetCustomPoolOptions(
    _In_ const HOST_COMMAND_LINE *CommandLine,
    _Out_ PWDF_CUSTOMPOOL_OPTIONS Options)
{
    ZeroMemory(Options, sizeof(*Options));

    if (CommandLine->HostArgs == 0)
        return;

    Options->UnhandledExceptionMode = (WDF_HOST_UNHANDLED_EXCEPTION_MODE)HOST_ARG_EXCEPTION_MODE(CommandLine->HostArgs);
    Options->DumpMode = (WDF_HOST_DUMP_MODE)HOST_ARG_DUMP_MODE(CommandLine->HostArgs);
}

BOOLEAN
NTAPI
HostIsDevicePoolingEnabled(VOID)
{
    PCWSTR Group = g_CommandLine.DeviceGroupId;

    return (Group != NULL && Group[0] != UNICODE_NULL);
}
