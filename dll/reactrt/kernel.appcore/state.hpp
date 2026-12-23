/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private declarations of the app state space, containers, atoms and locks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "appcore.hpp"

/* Buckets of a state space, the folders under the package root */
#define AC_BUCKET_LOCAL         1
#define AC_BUCKET_ROAMING       2
#define AC_BUCKET_TEMP          3
#define AC_BUCKET_CACHE         4

/* Dispositions of CreateStateContainer and CreateStateSubcontainer */
#define AC_DISPOSITION_CREATE   1
#define AC_DISPOSITION_OPEN     2

/* Deepest container path below a locality */
#define AC_MAX_DEPTH            32

/* Longest container or setting name */
#define AC_MAX_NAME             255

/* Largest plain setting and largest composite setting, both without the timestamp */
#define AC_MAX_VALUE            0x2000
#define AC_MAX_COMPOSITE        0x10000

/* Value types of settings and the type of composite settings */
#define AC_TYPE_FIRST           1
#define AC_TYPE_STRING          12
#define AC_TYPE_COMPOSITE       13
#define AC_TYPE_HOLE            32
#define AC_TYPE_LAST            38
#define AC_TYPE_INVALID         39

/* Registry types start here; the state type is added on top */
#define AC_REG_TYPE_BASE        100000000

/* Every stored setting ends with the FILETIME of its last write */
#define AC_STAMP_SIZE           sizeof(FILETIME)

/* One cached path and the length the state space keeps for it */
typedef struct _AC_STATE_PATH
{
    PWSTR Buffer;
    ULONG Length;
} AC_STATE_PATH, *PAC_STATE_PATH;

/* What OpenState and friends hand out */
typedef struct _AC_STATE_SPACE
{
    BOOLEAN ChildContainer;
    PWSTR Moniker;
    PWSTR UserSid;
    ULONG UserSidLength;
    PWSTR Family;
    ULONG FamilyLength;
    PWSTR PublisherId;
    ULONG PublisherIdLength;
    AC_STATE_PATH SystemAppDataKey;
    AC_STATE_PATH Root;
    AC_STATE_PATH SecureRoot;
    AC_STATE_PATH RootBase;
    AC_STATE_PATH PublisherRoot;
    AC_STATE_PATH Metadata;
    HKEY LocalHive;
    HKEY RoamingHive;
    SRWLOCK Lock;
} AC_STATE_SPACE, *PAC_STATE_SPACE;

/* A registry key inside a settings hive */
typedef struct _AC_STATE_CONTAINER
{
    HKEY Key;
    ULONG Depth;
    BOOLEAN CreatedNew;
} AC_STATE_CONTAINER, *PAC_STATE_CONTAINER;

/* What the enumerators fill, a chain of items with the names stored behind them */
typedef struct _AC_STATE_ITEM
{
    DWORD ItemType;
    PWSTR Name;
    struct _AC_STATE_ITEM *Next;
} AC_STATE_ITEM, *PAC_STATE_ITEM;

/* What QueryStateContainerItemInfo fills */
typedef struct _AC_STATE_ITEM_INFO
{
    DWORD ItemType;
    DWORD ValueType;
    FILETIME LastModified;
} AC_STATE_ITEM_INFO, *PAC_STATE_ITEM_INFO;

/* Item types of the enumerators */
#define AC_ITEM_UNKNOWN         0
#define AC_ITEM_CONTAINER       1
#define AC_ITEM_SETTING         2
#define AC_ITEM_COMPOSITE       3

/* HKLM relative path, moved under OSDATA on a state separated system; free with AcFree */
_Must_inspect_result_
_Ret_maybenull_
PWSTR
AcStateMachinePath(
    _In_ PCWSTR Path);

_Must_inspect_result_
HRESULT
AcStateError(
    _In_ HRESULT Result,
    _In_ HRESULT Fallback);

_Must_inspect_result_
HRESULT
AcStateGetHive(
    _In_ PAC_STATE_SPACE State,
    _In_ ULONG Persist,
    _Out_ PHKEY Locality);

_Must_inspect_result_
HRESULT
AcStateSettingsFolder(
    _In_ PAC_STATE_SPACE State,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length);

_Must_inspect_result_
HRESULT
AcStateOpenRoamingKey(
    _In_ PAC_STATE_SPACE State,
    _In_ REGSAM Access,
    _Out_ PHKEY Key);

_Must_inspect_result_
HRESULT
AcStateCreateRoamingKey(
    _In_ PAC_STATE_SPACE State,
    _Out_ PHKEY Key);

/* Exports other parts of the module call */
extern "C"
BOOL
WINAPI
GetStateFolder(
    _In_ PAC_STATE_SPACE State,
    _In_ DWORD Bucket,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length);

extern "C"
PAC_STATE_CONTAINER
WINAPI
CreateStateContainer(
    _In_ PAC_STATE_SPACE State,
    _In_ DWORD Persist,
    _In_opt_ PCWSTR Name,
    _In_ DWORD Disposition);

extern "C"
HRESULT
WINAPI
AppContainerLookupMoniker(
    _In_ PSID Sid,
    _Outptr_ PWSTR *Moniker);

extern "C"
HRESULT
WINAPI
AppContainerDeriveSidFromMoniker(
    _In_ PCWSTR Moniker,
    _Outptr_ PSID *Sid);
