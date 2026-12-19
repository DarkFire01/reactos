#pragma once

#include <windows.h>

struct Settings
{
    WCHAR Host[256];
    ULONG Port;
    ULONG Width;
    ULONG Height;
    ULONG Depth;
    bool Full;
    bool Span;
    bool Admin;
    bool Other;
    bool RequireAuthentication;
};

struct Command
{
    Settings Overrides;
    WCHAR Path[MAX_PATH];
    bool Edit;
    bool Public;
    bool Help;
    bool List;
};

bool
Number(
    _In_z_ PCWSTR Text,
    _In_ ULONG Minimum,
    _In_ ULONG Maximum,
    _Out_ ULONG &Value);

bool
Address(
    _Inout_ Settings &Data,
    _In_z_ PCWSTR Text);

DWORD
ParseCommand(
    _In_ int Count,
    _In_reads_(Count) WCHAR **Args,
    _Out_ Command &Options);

void
Apply(
    _Inout_ Settings &Data,
    _In_ const Command &Options);

DWORD
ParseRecords(
    _Inout_ Settings &Data,
    _Inout_z_ PWSTR Text);

DWORD
LoadSettings(
    _In_z_ PCWSTR Path,
    _Inout_ Settings &Data);

DWORD
SaveSettings(
    _In_z_ PCWSTR Path,
    _In_ const Settings &Data);

HRESULT
FormatAddress(
    _In_ const Settings &Data,
    _Out_writes_(Count) PWSTR Text,
    _In_ SIZE_T Count);
