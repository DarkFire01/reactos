/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Loaded module snapshots and version resources for IUMDFPlatformModule
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "platformp.h"

/* One captured module; the two names follow the record in the same block */
typedef struct _MODULE_RECORD
{
    LIST_ENTRY Links;
    WUDF_LOADED_MODULE Module;
} MODULE_RECORD, *PMODULE_RECORD;

typedef struct _MODULE_CAPTURE
{
    PlatformCore *Platform;
    PLIST_ENTRY Head;
    HRESULT Result;
} MODULE_CAPTURE, *PMODULE_CAPTURE;

/* Image name prefixes that belong to UMDF itself rather than to a driver */
static const PCWSTR g_UmdfImagePrefixes[] =
{
    L"wudfsvc.",
    L"wudfhost.",
    L"wudfx.",
    L"wudfx02000.",
    L"wudfplatform."
};

/* Code pages tried before the version resource translation table */
static const ULONG g_DefaultLanguages[] =
{
    MAKELONG(0x0000, 1200),
    MAKELONG(0x0409, 1200)
};

static
SIZE_T
CountedLength(
    _In_ PCUNICODE_STRING Name)
{
    SIZE_T Length = 0;

    if (Name->Buffer == NULL)
        return Name->MaximumLength / sizeof(WCHAR);

    if (FAILED(StringCchLengthW(Name->Buffer, Name->MaximumLength / sizeof(WCHAR), &Length)))
        return Name->MaximumLength / sizeof(WCHAR);

    return Length;
}

static
BOOL
IsUmdfImage(
    _In_ PMODULE_CAPTURE Capture,
    _In_ PCWSTR BaseName,
    _In_ SIZE_T BaseCch)
{
    SIZE_T PrefixCch;
    HRESULT Result;
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(g_UmdfImagePrefixes); Index++)
    {
        PrefixCch = 0;
        Result = StringCchLengthW(g_UmdfImagePrefixes[Index], STRSAFE_MAX_CCH, &PrefixCch);
        VERIFY_INTERNAL(Capture->Platform,
                        "Known Component list is invalid - string wastoo long or not property terminated",
                        SUCCEEDED(Result));

        if (_wcsnicmp(BaseName, g_UmdfImagePrefixes[Index], min(PrefixCch, BaseCch)) == 0)
            return TRUE;
    }

    return FALSE;
}

static
VOID
NTAPI
CaptureModuleCallback(
    _In_ PLDR_DATA_TABLE_ENTRY Entry,
    _In_opt_ PVOID Context,
    _Out_ BOOLEAN *Stop)
{
    PMODULE_CAPTURE Capture = (PMODULE_CAPTURE)Context;
    SIZE_T FullCch;
    SIZE_T BaseCch;
    SIZE_T Size;
    PMODULE_RECORD Record;
    PWSTR Names;

    FullCch = CountedLength(&Entry->FullDllName);
    BaseCch = CountedLength(&Entry->BaseDllName);

    Size = sizeof(MODULE_RECORD) + (FullCch + 1 + BaseCch + 1) * sizeof(WCHAR);
    Record = (PMODULE_RECORD)new BYTE[Size];
    if (Record == NULL)
    {
        Capture->Result = E_OUTOFMEMORY;
        *Stop = TRUE;
        return;
    }

    RtlZeroMemory(Record, Size);
    Names = (PWSTR)(Record + 1);

    Record->Module.DllBase = Entry->DllBase;
    Record->Module.EntryPoint = Entry->EntryPoint;
    Record->Module.SizeOfImage = Entry->SizeOfImage;
    Record->Module.ModuleHandle = (HMODULE)Entry->DllBase;
    Record->Module.FullModuleName = Names;
    Record->Module.BaseModuleName = Names + FullCch + 1;

    if (FullCch != 0)
        RtlCopyMemory(Record->Module.FullModuleName, Entry->FullDllName.Buffer, FullCch * sizeof(WCHAR));

    if (BaseCch != 0)
        RtlCopyMemory(Record->Module.BaseModuleName, Entry->BaseDllName.Buffer, BaseCch * sizeof(WCHAR));

    Record->Module.IsWudfComponent = IsUmdfImage(Capture, Record->Module.BaseModuleName, BaseCch);

    InsertTailList(Capture->Head, &Record->Links);
}

HRESULT
STDMETHODCALLTYPE
PlatformCore::CaptureLoadedModuleList(
    _Out_ WUDF_LOADED_MODULE_LIST *List)
{
    MODULE_CAPTURE Capture;
    NTSTATUS Status;

    Capture.Platform = this;
    Capture.Result = S_OK;
    Capture.Head = new LIST_ENTRY;
    if (Capture.Head == NULL)
        return E_OUTOFMEMORY;

    InitializeListHead(Capture.Head);

    Status = LdrEnumerateLoadedModules(0, CaptureModuleCallback, &Capture);
    if (!NT_SUCCESS(Status) || FAILED(Capture.Result))
    {
        ReleaseLoadedModuleList((WUDF_LOADED_MODULE_LIST)Capture.Head);

        if (FAILED(Capture.Result))
            return Capture.Result;

        return HRESULT_FROM_NT(Status);
    }

    *List = (WUDF_LOADED_MODULE_LIST)Capture.Head;
    return S_OK;
}

const WUDF_LOADED_MODULE *
STDMETHODCALLTYPE
PlatformCore::FindLoadedModule(
    _In_ WUDF_LOADED_MODULE_LIST List,
    _In_ PVOID Address)
{
    PLIST_ENTRY Head = (PLIST_ENTRY)List;
    PLIST_ENTRY Link;
    PMODULE_RECORD Record;
    ULONG_PTR Base;

    for (Link = Head->Flink; Link != Head; Link = Link->Flink)
    {
        Record = CONTAINING_RECORD(Link, MODULE_RECORD, Links);
        Base = (ULONG_PTR)Record->Module.DllBase;

        if ((ULONG_PTR)Address >= Base && (ULONG_PTR)Address < Base + Record->Module.SizeOfImage)
            return &Record->Module;
    }

    return NULL;
}

/* Walks the DDI frames newest first and returns the first caller outside UMDF */
const WUDF_LOADED_MODULE *
STDMETHODCALLTYPE
PlatformCore::FindDriverModule(
    _In_ WUDF_LOADED_MODULE_LIST List,
    _In_opt_ PWDF_ACTIVATION_FRAME Start,
    _Out_opt_ PWDF_ACTIVATION_FRAME *Found)
{
    const WUDF_LOADED_MODULE *Module;
    PWDF_ACTIVATION_FRAME *Head;
    PWDF_ACTIVATION_FRAME Frame = Start;

    if (Frame == NULL)
    {
        Head = GetActivationListHead();
        if (Head == NULL)
            return NULL;

        Frame = *Head;
    }

    for (; Frame != NULL; Frame = Frame->NextFrame)
    {
        Module = FindLoadedModule(List, Frame->Caller);
        if (Module == NULL || Module->IsWudfComponent)
            continue;

        if (Found != NULL)
            *Found = Frame;

        return Module;
    }

    return NULL;
}

/* Both lists are in load order, so one pass reports the differences */
VOID
STDMETHODCALLTYPE
PlatformCore::CompareLoadedModuleLists(
    _In_ WUDF_LOADED_MODULE_LIST Old,
    _In_ WUDF_LOADED_MODULE_LIST New,
    _In_ PFN_WUDF_MODULE_CHANGE Callback,
    _In_opt_ PVOID Context)
{
    PLIST_ENTRY OldHead = (PLIST_ENTRY)Old;
    PLIST_ENTRY NewHead = (PLIST_ENTRY)New;
    PLIST_ENTRY OldLink;
    PLIST_ENTRY NewLink;
    PMODULE_RECORD OldRecord;
    PMODULE_RECORD NewRecord;

    VERIFY_INTERNAL(this, "Old module list should not be empty.", !IsListEmpty(OldHead));
    VERIFY_INTERNAL(this, "New module list should not be empty.", !IsListEmpty(NewHead));

    OldLink = OldHead->Flink;
    NewLink = NewHead->Flink;

    while (OldLink != OldHead || NewLink != NewHead)
    {
        if (OldLink == OldHead)
        {
            NewRecord = CONTAINING_RECORD(NewLink, MODULE_RECORD, Links);
            Callback(Context, &NewRecord->Module, ModuleLoaded);
            NewLink = NewLink->Flink;
            continue;
        }

        OldRecord = CONTAINING_RECORD(OldLink, MODULE_RECORD, Links);
        OldLink = OldLink->Flink;

        if (NewLink != NewHead)
        {
            NewRecord = CONTAINING_RECORD(NewLink, MODULE_RECORD, Links);
            if (OldRecord->Module.DllBase == NewRecord->Module.DllBase &&
                wcscmp(OldRecord->Module.FullModuleName, NewRecord->Module.FullModuleName) == 0)
            {
                NewLink = NewLink->Flink;
                continue;
            }
        }

        Callback(Context, &OldRecord->Module, ModuleUnloaded);
    }
}

VOID
STDMETHODCALLTYPE
PlatformCore::ReleaseLoadedModuleList(
    _In_ WUDF_LOADED_MODULE_LIST List)
{
    PLIST_ENTRY Head = (PLIST_ENTRY)List;
    PLIST_ENTRY Link;

    if (Head == NULL)
        return;

    while (!IsListEmpty(Head))
    {
        Link = RemoveHeadList(Head);
        delete[] (PBYTE)CONTAINING_RECORD(Link, MODULE_RECORD, Links);
    }

    delete Head;
}

PWDF_ACTIVATION_FRAME *
STDMETHODCALLTYPE
PlatformCore::GetActivationListHead(VOID)
{
    return (PWDF_ACTIVATION_FRAME *)TlsGetValue(g_ThreadDataIndex);
}

HRESULT
STDMETHODCALLTYPE
PlatformCore::GetModuleVersionData(
    _In_ PCWSTR Path,
    _Out_ WUDF_MODULE_VERSION_DATA *Data)
{
    DWORD Handle = 0;
    DWORD Size;
    PBYTE Buffer;

    Size = GetFileVersionInfoSizeExW(FILE_VER_GET_LOCALISED, Path, &Handle);
    if (Size == 0)
        return HresultFromLastError();

    Buffer = new BYTE[Size];
    if (Buffer == NULL)
        return E_OUTOFMEMORY;

    if (!GetFileVersionInfoExW(FILE_VER_GET_LOCALISED, Path, 0, Size, Buffer))
    {
        delete[] Buffer;
        return HresultFromLastError();
    }

    *Data = (WUDF_MODULE_VERSION_DATA)Buffer;
    return S_OK;
}

VS_FIXEDFILEINFO *
STDMETHODCALLTYPE
PlatformCore::QueryVersionFixedFileInfo(
    _In_ WUDF_MODULE_VERSION_DATA Data)
{
    PVOID Value = NULL;
    UINT ValueCb = 0;

    if (!VerQueryValueW(Data, L"\\", &Value, &ValueCb))
        return NULL;

    return (VS_FIXEDFILEINFO *)Value;
}

HRESULT
STDMETHODCALLTYPE
PlatformCore::QueryVersionValue(
    _In_ WUDF_MODULE_VERSION_DATA Data,
    _In_ PCWSTR Name,
    _Out_ PVOID *Value,
    _Out_ PULONG ValueCb)
{
    UINT Length = 0;

    if (!VerQueryValueW(Data, Name, Value, &Length))
        return E_FAIL;

    *ValueCb = Length;
    return S_OK;
}

static
PCWSTR
QueryExactString(
    _In_ WUDF_MODULE_VERSION_DATA Data,
    _In_ PCWSTR Path)
{
    PVOID Value = NULL;
    UINT ValueCch = 0;

    if (!VerQueryValueW(Data, Path, &Value, &ValueCch))
        return NULL;

    return (PCWSTR)Value;
}

/* Tries each language and code page pair until the string table has the value */
PCWSTR
PlatformCore::FindVersionString(
    _In_ WUDF_MODULE_VERSION_DATA Data,
    _In_ PCWSTR ValueName,
    _In_reads_(LanguageCount) const ULONG *Languages,
    _In_ ULONG LanguageCount,
    _In_ BOOLEAN UnicodeOnly,
    _Out_writes_(BufferCch) PWSTR Buffer,
    _In_ SIZE_T BufferCch)
{
    PCWSTR Found;
    ULONG Index;

    for (Index = 0; Index < LanguageCount; Index++)
    {
        if (UnicodeOnly && HIWORD(Languages[Index]) != 1200)
            continue;

        if (FAILED(StringCchPrintfW(Buffer, BufferCch, L"\\StringFileInfo\\%04x%04x\\%s",
                                    LOWORD(Languages[Index]), HIWORD(Languages[Index]), ValueName)))
        {
            break;
        }

        Found = QueryExactString(Data, Buffer);
        if (Found != NULL)
            return Found;
    }

    return NULL;
}

PCWSTR
STDMETHODCALLTYPE
PlatformCore::QueryVersionString(
    _In_ WUDF_MODULE_VERSION_DATA Data,
    _In_ PCWSTR ValueName,
    _In_opt_ PCWSTR NotFoundValue)
{
    PULONG Translations = NULL;
    ULONG TranslationsCb = 0;
    SIZE_T NameCch = 0;
    SIZE_T BufferCch;
    PWSTR Buffer;
    PCWSTR Found;

    /* A full path into the resource is used as given */
    if (ValueName[0] == L'\\')
    {
        Found = QueryExactString(Data, ValueName);
        return (Found != NULL) ? Found : NotFoundValue;
    }

    if (FAILED(StringCchLengthW(ValueName, STRSAFE_MAX_CCH, &NameCch)))
        return NotFoundValue;

    /* Room for "\StringFileInfo\", eight hex digits, the slash and the terminator */
    BufferCch = NameCch + 26;
    if (BufferCch < NameCch)
        return NotFoundValue;

    Buffer = new WCHAR[BufferCch];
    if (Buffer == NULL)
        return NotFoundValue;

    Found = FindVersionString(Data, ValueName, g_DefaultLanguages, RTL_NUMBER_OF(g_DefaultLanguages),
                              FALSE, Buffer, BufferCch);
    if (Found == NULL)
    {
        if (FAILED(QueryVersionValue(Data, L"\\VarFileInfo\\Translation", (PVOID *)&Translations,
                                     &TranslationsCb)))
        {
            delete[] Buffer;
            return NotFoundValue;
        }

        Found = FindVersionString(Data, ValueName, Translations, TranslationsCb / sizeof(ULONG),
                                  TRUE, Buffer, BufferCch);
    }

    delete[] Buffer;
    return (Found != NULL) ? Found : NotFoundValue;
}

VOID
STDMETHODCALLTYPE
PlatformCore::ReleaseModuleVersionData(
    _In_ WUDF_MODULE_VERSION_DATA Data)
{
    delete[] (PBYTE)Data;
}
