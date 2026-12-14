/*
 * PROJECT:     ReactOS AppModel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     App execution alias interface between kernelbase and apisethost.appexecutionalias
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifndef IO_REPARSE_TAG_APPEXECLINK
#define IO_REPARSE_TAG_APPEXECLINK (0x8000001BL)
#endif

/* Application types an alias names */
#define APPEXEC_ALIAS_TYPE_DESKTOP    0
#define APPEXEC_ALIAS_TYPE_UWP        1

/* What LoadAppExecutionAliasInfoEx returns, laid out the way CreateProcessInternalW reads it */
typedef struct _APPEXEC_ALIAS_INFO
{
    PCWSTR PackageFullName;
    PCWSTR Executable;
    HANDLE ActivationToken;
    PCWSTR ApplicationUserModelId;
    ULONG ApplicationType;
    ULONG Reserved1;
    PVOID Reserved2;
    PCWSTR BnoIsolationPrefix;
    ULONG64 HostId;
    PCWSTR HostParameters;
} APPEXEC_ALIAS_INFO, *PAPPEXEC_ALIAS_INFO;

/* These return an NTSTATUS */
typedef LONG (WINAPI *PFN_LOAD_APPEXEC_ALIAS_INFO)(PCWSTR, HANDLE, PAPPEXEC_ALIAS_INFO *);
typedef VOID (WINAPI *PFN_FREE_APPEXEC_ALIAS_INFO)(PAPPEXEC_ALIAS_INFO);
typedef LONG (WINAPI *PFN_COMPLETE_APPEXEC_ALIAS_CREATION)(HANDLE, HANDLE, ULONG, PCWSTR, PCWSTR, PVOID, PULONG);

/*
 * Volumes without reparse points hold a copy of the alias launcher instead,
 * with the link data and this trailer appended past its image.
 */
#define APPEXEC_LAUNCHER_MAGIC "RosAxLnk"

typedef struct _APPEXEC_LAUNCHER_TRAILER
{
    ULONG Length;
    ULONG Tag;
    CHAR Magic[8];
} APPEXEC_LAUNCHER_TRAILER, *PAPPEXEC_LAUNCHER_TRAILER;
