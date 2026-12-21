/*
 * COPYRIGHT: See COPYING in the top level directory
 * PROJECT  : ReactOS system libraries
 * MODULE   : kernel32.dll
 * FILE     : reactos/dll/win32/kernel32/misc/ldr.c
 * AUTHOR   : Aleksey Bragin <aleksey@reactos.org>
 */

#include <k32.h>

#define NDEBUG
#include <debug.h>

/* FUNCTIONS ****************************************************************/

NTSTATUS
WINAPI
BasepInitializeTermsrvFpns(VOID)
{
    UNIMPLEMENTED;
    return STATUS_NOT_IMPLEMENTED;
}

DWORD
WINAPI
BasepGetModuleHandleExParameterValidation(DWORD dwFlags,
                                          LPCWSTR lpwModuleName,
                                          HMODULE *phModule)
{
    /* Set phModule to 0 if it's not a NULL pointer */
    if (phModule) *phModule = 0;

    /* Check for invalid flags combination */
    if (dwFlags & ~(GET_MODULE_HANDLE_EX_FLAG_PIN |
                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT |
                    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) ||
        ((dwFlags & GET_MODULE_HANDLE_EX_FLAG_PIN) &&
         (dwFlags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT)) ||
         (!lpwModuleName && (dwFlags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS))
        )
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER_1);
        return BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_ERROR;
    }

    /* Check 2nd parameter */
    if (!phModule)
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER_2);
        return BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_ERROR;
    }

    /* Return what we have according to the module name */
    if (lpwModuleName)
    {
        return BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_CONTINUE;
    }

    /* No name given, so put ImageBaseAddress there */
    *phModule = (HMODULE)NtCurrentPeb()->ImageBaseAddress;

    return BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_SUCCESS;
}

PVOID
WINAPI
BasepMapModuleHandle(HMODULE hModule, BOOLEAN AsDataFile)
{
    /* If no handle is provided - use current image base address */
    if (!hModule) return NtCurrentPeb()->ImageBaseAddress;

    /* Check if it's a normal or a datafile one */
    if (LDR_IS_RESOURCE(hModule) && !AsDataFile)
        return NULL;

    /* It's a normal DLL, just return its handle */
    return hModule;
}

/*
 * @implemented
 */
BOOL
WINAPI
DisableThreadLibraryCalls(
    IN HMODULE hLibModule)
{
    NTSTATUS Status;

    /* Disable thread library calls */
    Status = LdrDisableThreadCalloutsForDll((PVOID)hLibModule);

    /* If it wasn't success - set last error and return failure */
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return FALSE;
    }

    /* Return success */
    return TRUE;
}


/*
 * @implemented
 */
HINSTANCE
WINAPI
DECLSPEC_HOTPATCH
LoadLibraryA(LPCSTR lpLibFileName)
{
    static const CHAR TwainDllName[] = "twain_32.dll";
    LPSTR PathBuffer;
    UINT Len;
    HINSTANCE Result;

    /* Treat twain_32.dll in a special way (what a surprise...) */
    if (lpLibFileName && !_strcmpi(lpLibFileName, TwainDllName))
    {
        /* Allocate space for the buffer */
        PathBuffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, MAX_PATH + sizeof(ANSI_NULL));
        if (PathBuffer)
        {
            /* Get windows dir in this buffer */
            Len = GetWindowsDirectoryA(PathBuffer, MAX_PATH);
            if ((Len != 0) && (Len < (MAX_PATH - sizeof(TwainDllName) - sizeof('\\'))))
            {
                /* We successfully got windows directory. Concatenate twain_32.dll to it */
                PathBuffer[Len] = '\\';
                strcpy(&PathBuffer[Len + 1], TwainDllName);

                /* And recursively call ourselves with a new string */
                Result = LoadLibraryA(PathBuffer);

                /* If it was successful -  free memory and return result */
                if (Result)
                {
                    RtlFreeHeap(RtlGetProcessHeap(), 0, PathBuffer);
                    return Result;
                }
            }

            /* Free allocated buffer */
            RtlFreeHeap(RtlGetProcessHeap(), 0, PathBuffer);
        }
    }

    /* Call the Ex version of the API */
    return LoadLibraryExA(lpLibFileName, NULL, 0);
}

/*
 * @implemented
 */
HINSTANCE
WINAPI
DECLSPEC_HOTPATCH
LoadLibraryExA(LPCSTR lpLibFileName,
               HANDLE hFile,
               DWORD dwFlags)
{
    PUNICODE_STRING FileNameW;

    /* Convert file name to unicode */
    if (!(FileNameW = Basep8BitStringToStaticUnicodeString(lpLibFileName)))
        return NULL;

    /* And call W version of the API */
    return LoadLibraryExW(FileNameW->Buffer, hFile, dwFlags);
}

/*
 * @implemented
 */
HINSTANCE
WINAPI
DECLSPEC_HOTPATCH
LoadLibraryW(LPCWSTR lpLibFileName)
{
    /* Call Ex version of the API */
    return LoadLibraryExW(lpLibFileName, NULL, 0);
}


/* The package graph folders a packaged process got as its DllPath, or NULL */
static
PCWSTR
BasepPackageDirectories(VOID)
{
    PUNICODE_STRING DllPath = &NtCurrentPeb()->ProcessParameters->DllPath;

    return (BasepIsPackagedProcess() && DllPath->Length) ? DllPath->Buffer : NULL;
}

/* Flags that load a module only to read it, never to run it */
#define BASEP_DATAFILE_FLAGS (LOAD_LIBRARY_AS_DATAFILE | \
                              LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | \
                              LOAD_LIBRARY_AS_IMAGE_RESOURCE)

/* Data files have no loader entry from which to locate their language resources. */
typedef struct _BASEP_DATAFILE_HANDLE
{
    LIST_ENTRY Link;
    HMODULE Module;
    HANDLE File;
    WCHAR Path[ANYSIZE_ARRAY];
} BASEP_DATAFILE_HANDLE, *PBASEP_DATAFILE_HANDLE;

static LIST_ENTRY BasepDataFileHandles = { &BasepDataFileHandles, &BasepDataFileHandles };
static RTL_SRWLOCK BasepDataFileLock = RTL_SRWLOCK_INIT;

VOID
BasepReleaseMuiResources(
    _In_ HMODULE Module);

BOOL
BasepGetResourceFileName(
    _In_ HMODULE Module,
    _Out_writes_(Capacity) PWSTR Buffer,
    _In_ DWORD Capacity)
{
    PLIST_ENTRY Entry;
    BOOL Found = FALSE;

    if (!LDR_IS_RESOURCE(Module))
    {
        DWORD Length = GetModuleFileNameW(Module, Buffer, Capacity);
        return Length && Length < Capacity;
    }

    RtlAcquireSRWLockShared(&BasepDataFileLock);
    for (Entry = BasepDataFileHandles.Flink; Entry != &BasepDataFileHandles; Entry = Entry->Flink)
    {
        PBASEP_DATAFILE_HANDLE Item = CONTAINING_RECORD(Entry, BASEP_DATAFILE_HANDLE, Link);
        if (Item->Module == Module)
        {
            SIZE_T Count = wcslen(Item->Path) + 1;
            if (Count <= Capacity)
            {
                RtlCopyMemory(Buffer, Item->Path, Count * sizeof(*Buffer));
                Found = TRUE;
            }
            break;
        }
    }
    RtlReleaseSRWLockShared(&BasepDataFileLock);
    return Found;
}

static
VOID
WINAPI
BasepReleaseDataFileHandle(
    _In_ HMODULE Module)
{
    PBASEP_DATAFILE_HANDLE Found = NULL;
    PLIST_ENTRY Entry;

    RtlAcquireSRWLockExclusive(&BasepDataFileLock);
    for (Entry = BasepDataFileHandles.Flink; Entry != &BasepDataFileHandles; Entry = Entry->Flink)
    {
        PBASEP_DATAFILE_HANDLE Item = CONTAINING_RECORD(Entry, BASEP_DATAFILE_HANDLE, Link);

        if (Item->Module == Module)
        {
            RemoveEntryList(&Item->Link);
            Found = Item;
            break;
        }
    }
    RtlReleaseSRWLockExclusive(&BasepDataFileLock);

    if (Found)
    {
        if (Found->File)
            NtClose(Found->File);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Found);
    }
}

/* Unmaps a module LoadLibraryEx mapped only to be read */
static
NTSTATUS
WINAPI
BasepUnloadDataFile(
    _In_ HMODULE Module)
{
    PVOID Base = (PVOID)((ULONG_PTR)Module & ~(ULONG_PTR)3);
    NTSTATUS Status;

    if (!RtlImageNtHeader(Base))
        return STATUS_INVALID_IMAGE_FORMAT;

    BasepReleaseMuiResources(Module);
    Status = NtUnmapViewOfSection(NtCurrentProcess(), Base);
    LdrUnloadAlternateResourceModule(Module);
    BasepReleaseDataFileHandle(Module);
    return Status;
}

static
NTSTATUS
WINAPI
BasepLoadLibraryAsDatafile(
    _In_ PWSTR Path,
    _In_ LPCWSTR Name,
    _In_ DWORD Flags,
    _Out_ HMODULE *hModule)
{
    WCHAR FilenameW[MAX_PATH];
    HANDLE hFile = INVALID_HANDLE_VALUE;
    HANDLE hMapping;
    NTSTATUS Status;
    PVOID lpBaseAddress = NULL;
    SIZE_T ViewSize = 0;
    BOOLEAN AsImage = !!(Flags & LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    PBASEP_DATAFILE_HANDLE Tracked = NULL;
    //PUNICODE_STRING OriginalName;
    //UNICODE_STRING dotDLL = RTL_CONSTANT_STRING(L".DLL");

    /* Zero out handle value */
    *hModule = 0;

    DPRINT("BasepLoadLibraryAsDatafile(%S %S %lx %p)\n", Path, Name, Flags, hModule);

    /*Status = RtlDosApplyFileIsolationRedirection_Ustr(TRUE,
                                                      Name,
                                                      &dotDLL,
                                                      RedirName,
                                                      RedirName2,
                                                      &OriginalName2,
                                                      NULL,
                                                      NULL,
                                                      NULL);*/

    /* Try to search for it, in the package graph first like the loader does */
    if ((!BasepPackageDirectories() ||
         !SearchPathW(BasepPackageDirectories(), Name, L".DLL", _countof(FilenameW), FilenameW, NULL)) &&
        !SearchPathW(Path,
                     Name,
                     L".DLL",
                     sizeof(FilenameW) / sizeof(FilenameW[0]),
                     FilenameW,
                     NULL))
    {
        /* Return last status value directly */
        return NtCurrentTeb()->LastStatusValue;
    }

    /* An image resource is mapped like an image, so it needs execute access to the file */
    hFile = CreateFileW(FilenameW,
                        AsImage ? (GENERIC_READ | GENERIC_EXECUTE) : GENERIC_READ,
                        FILE_SHARE_READ | FILE_SHARE_DELETE,
                        NULL,
                        OPEN_EXISTING,
                        0,
                        0);

    /* If opening failed - return last status value */
    if (hFile == INVALID_HANDLE_VALUE) return NtCurrentTeb()->LastStatusValue;

    /* Images of any machine map this way, without running anything in them */
    Status = NtCreateSection(&hMapping,
                             SECTION_QUERY | SECTION_MAP_READ,
                             NULL,
                             NULL,
                             PAGE_READONLY,
                             AsImage ? SEC_IMAGE_NO_EXECUTE : SEC_COMMIT,
                             hFile);
    if (!NT_SUCCESS(Status))
    {
        NtClose(hFile);
        return Status;
    }

    Status = NtMapViewOfSection(hMapping,
                                NtCurrentProcess(),
                                &lpBaseAddress,
                                0,
                                0,
                                0,
                                &ViewSize,
                                ViewShare,
                                0,
                                PAGE_READONLY);
    NtClose(hMapping);

    if (!NT_SUCCESS(Status))
    {
        NtClose(hFile);
        return Status;
    }

    /* Make sure it's a valid PE file */
    if (!RtlImageNtHeader(lpBaseAddress))
    {
        NtUnmapViewOfSection(NtCurrentProcess(), lpBaseAddress);
        NtClose(hFile);
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    /* Bit 1 marks an image resource, bit 0 a plain data file */
    *hModule = (HMODULE)((ULONG_PTR)lpBaseAddress | (AsImage ? 2 : 1));

    Tracked = RtlAllocateHeap(RtlGetProcessHeap(), 0, sizeof(*Tracked) + wcslen(FilenameW) * sizeof(WCHAR));
    if (!Tracked)
    {
        NtUnmapViewOfSection(NtCurrentProcess(), lpBaseAddress);
        NtClose(hFile);
        *hModule = NULL;
        return STATUS_NO_MEMORY;
    }
    Tracked->Module = *hModule;
    Tracked->File = !AsImage && (Flags & LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE) ? hFile : NULL;
    wcscpy(Tracked->Path, FilenameW);
    if (!Tracked->File)
        NtClose(hFile);
    RtlAcquireSRWLockExclusive(&BasepDataFileLock);
    InsertHeadList(&BasepDataFileHandles, &Tracked->Link);
    RtlReleaseSRWLockExclusive(&BasepDataFileLock);

    return STATUS_SUCCESS;
}

/* LoadLibraryEx flag behind LoadPackagedLibrary: search the package graph only */
#define BASEP_LOAD_PACKAGED_LIBRARY 0x00000004

#define BASEP_SEARCH_FLAGS (LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | \
                            LOAD_LIBRARY_SEARCH_APPLICATION_DIR | \
                            LOAD_LIBRARY_SEARCH_USER_DIRS | \
                            LOAD_LIBRARY_SEARCH_SYSTEM32 | \
                            LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)

typedef struct _BASEP_DLL_DIRECTORY
{
    LIST_ENTRY Link;
    UNICODE_STRING Path;
} BASEP_DLL_DIRECTORY, *PBASEP_DLL_DIRECTORY;

/* Both are guarded by BaseDllDirectoryLock */
static LIST_ENTRY BasepUserDllDirectories = { &BasepUserDllDirectories, &BasepUserDllDirectories };
static DWORD BasepDefaultDllDirectories;

/**
 * @brief
 * Gets the directory part of a path.
 */
static
VOID
BasepGetDirectoryOfPath(
    _In_ PCUNICODE_STRING Path,
    _Out_ PUNICODE_STRING Directory)
{
    USHORT Length = Path->Length;

    while (Length >= sizeof(WCHAR) &&
           Path->Buffer[Length / sizeof(WCHAR) - 1] != L'\\' &&
           Path->Buffer[Length / sizeof(WCHAR) - 1] != L'/')
    {
        Length -= sizeof(WCHAR);
    }

    /* Keep the separator only for a root such as C:\ */
    if (Length > 3 * sizeof(WCHAR))
        Length -= sizeof(WCHAR);

    Directory->Buffer = Path->Buffer;
    Directory->Length = Length;
    Directory->MaximumLength = Length;
}

static
VOID
BasepAppendSearchDirectory(
    _Inout_ PWSTR *Cursor,
    _In_ PCUNICODE_STRING Directory)
{
    if (!Directory->Length)
        return;

    RtlCopyMemory(*Cursor, Directory->Buffer, Directory->Length);
    *Cursor += Directory->Length / sizeof(WCHAR);
    *(*Cursor)++ = L';';
}

/**
 * @brief
 * Builds the search path that LOAD_LIBRARY_SEARCH flags select.
 *
 * @param[in] DllName
 * The name passed to LoadLibraryEx. LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR needs it
 * to be a full path.
 *
 * @param[in] SearchFlags
 * The LOAD_LIBRARY_SEARCH flags.
 *
 * @param[out] SearchPath
 * Receives the path, from the process heap.
 */
static
NTSTATUS
BasepComputeSearchFlagsDllPath(
    _In_ PCUNICODE_STRING DllName,
    _In_ DWORD SearchFlags,
    _Out_ PWSTR *SearchPath)
{
    PUNICODE_STRING ImagePath = &NtCurrentPeb()->ProcessParameters->ImagePathName;
    UNICODE_STRING LoadDirectory = { 0 };
    UNICODE_STRING AppDirectory = { 0 };
    PBASEP_DLL_DIRECTORY Entry;
    PLIST_ENTRY Link;
    PWSTR Path, Cursor;
    SIZE_T Length;
    RTL_PATH_TYPE PathType;
    BOOLEAN UserDirectories = BasepPackageAllowsUserDirectories();

    /* A packaged process without full trust has no user directories to search */
    if ((SearchFlags & LOAD_LIBRARY_SEARCH_USER_DIRS) && !UserDirectories)
        return STATUS_INVALID_PARAMETER;

    if (SearchFlags & LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)
    {
        SearchFlags |= LOAD_LIBRARY_SEARCH_APPLICATION_DIR |
                       (UserDirectories ? LOAD_LIBRARY_SEARCH_USER_DIRS : 0) |
                       LOAD_LIBRARY_SEARCH_SYSTEM32;
    }

    if (SearchFlags & LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR)
    {
        PathType = RtlDetermineDosPathNameType_U(DllName->Buffer);
        if (PathType != RtlPathTypeUncAbsolute &&
            PathType != RtlPathTypeDriveAbsolute &&
            PathType != RtlPathTypeLocalDevice)
        {
            return STATUS_INVALID_PARAMETER;
        }

        BasepGetDirectoryOfPath(DllName, &LoadDirectory);
    }

    if (SearchFlags & LOAD_LIBRARY_SEARCH_APPLICATION_DIR)
        BasepGetDirectoryOfPath(ImagePath, &AppDirectory);

    RtlEnterCriticalSection(&BaseDllDirectoryLock);

    Length = LoadDirectory.Length + AppDirectory.Length + 4 * sizeof(WCHAR);

    if (SearchFlags & LOAD_LIBRARY_SEARCH_USER_DIRS)
    {
        for (Link = BasepUserDllDirectories.Flink; Link != &BasepUserDllDirectories; Link = Link->Flink)
        {
            Entry = CONTAINING_RECORD(Link, BASEP_DLL_DIRECTORY, Link);
            Length += Entry->Path.Length + sizeof(WCHAR);
        }

        Length += BaseDllDirectory.Length + sizeof(WCHAR);
    }

    if (SearchFlags & LOAD_LIBRARY_SEARCH_SYSTEM32)
        Length += BaseWindowsSystemDirectory.Length + sizeof(WCHAR);

    Path = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
    if (!Path)
    {
        RtlLeaveCriticalSection(&BaseDllDirectoryLock);
        return STATUS_NO_MEMORY;
    }

    Cursor = Path;
    BasepAppendSearchDirectory(&Cursor, &LoadDirectory);
    BasepAppendSearchDirectory(&Cursor, &AppDirectory);

    if (SearchFlags & LOAD_LIBRARY_SEARCH_USER_DIRS)
    {
        for (Link = BasepUserDllDirectories.Flink; Link != &BasepUserDllDirectories; Link = Link->Flink)
        {
            Entry = CONTAINING_RECORD(Link, BASEP_DLL_DIRECTORY, Link);
            BasepAppendSearchDirectory(&Cursor, &Entry->Path);
        }

        BasepAppendSearchDirectory(&Cursor, &BaseDllDirectory);
    }

    if (SearchFlags & LOAD_LIBRARY_SEARCH_SYSTEM32)
        BasepAppendSearchDirectory(&Cursor, &BaseWindowsSystemDirectory);

    RtlLeaveCriticalSection(&BaseDllDirectoryLock);

    /* Replace the last separator with the terminator */
    if (Cursor != Path)
        Cursor--;
    *Cursor = UNICODE_NULL;

    *SearchPath = Path;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Adds a directory that LOAD_LIBRARY_SEARCH_USER_DIRS searches.
 *
 * @return
 * A cookie for RemoveDllDirectory, or NULL when the path is not absolute or
 * does not exist.
 */
DLL_DIRECTORY_COOKIE
WINAPI
AddDllDirectory(
    _In_ PCWSTR NewDirectory)
{
    FILE_BASIC_INFORMATION BasicInformation;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING NtPath;
    PBASEP_DLL_DIRECTORY Entry;
    RTL_PATH_TYPE PathType;
    SIZE_T Length;
    NTSTATUS Status;

    PathType = RtlDetermineDosPathNameType_U(NewDirectory);
    if (!BasepPackageAllowsUserDirectories() ||
        PathType == RtlPathTypeUnknown ||
        PathType == RtlPathTypeDriveRelative ||
        PathType == RtlPathTypeRelative)
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return NULL;
    }

    if (!RtlDosPathNameToNtPathName_U(NewDirectory, &NtPath, NULL, NULL))
    {
        BaseSetLastNTError(STATUS_OBJECT_PATH_NOT_FOUND);
        return NULL;
    }

    InitializeObjectAttributes(&ObjectAttributes, &NtPath, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtQueryAttributesFile(&ObjectAttributes, &BasicInformation);
    RtlFreeHeap(RtlGetProcessHeap(), 0, NtPath.Buffer);
    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return NULL;
    }

    Length = wcslen(NewDirectory) * sizeof(WCHAR);
    if (Length > UNICODE_STRING_MAX_BYTES)
    {
        BaseSetLastNTError(STATUS_NAME_TOO_LONG);
        return NULL;
    }

    Entry = RtlAllocateHeap(RtlGetProcessHeap(), 0, sizeof(*Entry) + Length);
    if (!Entry)
    {
        BaseSetLastNTError(STATUS_NO_MEMORY);
        return NULL;
    }

    Entry->Path.Buffer = (PWSTR)(Entry + 1);
    Entry->Path.Length = (USHORT)Length;
    Entry->Path.MaximumLength = (USHORT)Length;
    RtlCopyMemory(Entry->Path.Buffer, NewDirectory, Length);

    RtlEnterCriticalSection(&BaseDllDirectoryLock);
    InsertHeadList(&BasepUserDllDirectories, &Entry->Link);
    RtlLeaveCriticalSection(&BaseDllDirectoryLock);

    return Entry;
}

/**
 * @brief
 * Removes a directory added by AddDllDirectory.
 */
BOOL
WINAPI
RemoveDllDirectory(
    _In_ DLL_DIRECTORY_COOKIE Cookie)
{
    PBASEP_DLL_DIRECTORY Entry = Cookie;

    if (!Entry || !BasepPackageAllowsUserDirectories())
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return FALSE;
    }

    RtlEnterCriticalSection(&BaseDllDirectoryLock);
    RemoveEntryList(&Entry->Link);
    RtlLeaveCriticalSection(&BaseDllDirectoryLock);

    RtlFreeHeap(RtlGetProcessHeap(), 0, Entry);
    return TRUE;
}

/**
 * @brief
 * Sets the LOAD_LIBRARY_SEARCH flags used when LoadLibraryEx gets none.
 */
BOOL
WINAPI
SetDefaultDllDirectories(
    _In_ DWORD DirectoryFlags)
{
    if (!DirectoryFlags ||
        (DirectoryFlags & ~(BASEP_SEARCH_FLAGS & ~LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR)))
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return FALSE;
    }

    RtlEnterCriticalSection(&BaseDllDirectoryLock);
    BasepDefaultDllDirectories = DirectoryFlags;
    RtlLeaveCriticalSection(&BaseDllDirectoryLock);

    return TRUE;
}

/*
 * @implemented
 */
HINSTANCE
WINAPI
DECLSPEC_HOTPATCH
LoadLibraryExW(LPCWSTR lpLibFileName,
               HANDLE hFile,
               DWORD dwFlags)
{
    UNICODE_STRING DllName;
    HINSTANCE hInst;
    NTSTATUS Status;
    PWSTR SearchPath;
    ULONG DllCharacteristics = 0;
    BOOL FreeString = FALSE;
    DWORD SearchFlags = dwFlags & BASEP_SEARCH_FLAGS;

    /* The altered search path and the search flags pick different paths */
    if (SearchFlags && (dwFlags & LOAD_WITH_ALTERED_SEARCH_PATH))
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return NULL;
    }

    if (!SearchFlags && !(dwFlags & LOAD_WITH_ALTERED_SEARCH_PATH))
    {
        RtlEnterCriticalSection(&BaseDllDirectoryLock);
        SearchFlags = BasepDefaultDllDirectories;
        RtlLeaveCriticalSection(&BaseDllDirectoryLock);

        /* A packaged process starts out with the default directories */
        if (!SearchFlags && BasepIsPackagedProcess())
            SearchFlags = LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
    }
    else if (!SearchFlags && BasepIsPackagedProcess())
    {
        /* There the altered search puts the DLL's own folder in front, so the name needs one */
        SearchFlags = LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR;
    }

    /* Check for any flags LdrLoadDll might be interested in */
    if (dwFlags & DONT_RESOLVE_DLL_REFERENCES)
    {
        /* Tell LDR to treat it as an EXE */
        DllCharacteristics = IMAGE_FILE_EXECUTABLE_IMAGE;
    }

    /* Build up a unicode dll name from null-terminated string */
    RtlInitUnicodeString(&DllName, (LPWSTR)lpLibFileName);

    /* Lazy-initialize BasepExeLdrEntry */
    if (!BasepExeLdrEntry)
        LdrEnumerateLoadedModules(0, BasepLocateExeLdrEntry, NtCurrentPeb()->ImageBaseAddress);

    /* Check if that module is our exe*/
    if (BasepExeLdrEntry && !(dwFlags & BASEP_DATAFILE_FLAGS) &&
        DllName.Length == BasepExeLdrEntry->FullDllName.Length)
    {
        /* Lengths match and it's not a datafile, so perform name comparison */
        if (RtlEqualUnicodeString(&DllName, &BasepExeLdrEntry->FullDllName, TRUE))
        {
            /* That's us! */
            return BasepExeLdrEntry->DllBase;
        }
    }

    /* Check for trailing spaces and remove them if necessary */
    if (DllName.Buffer[DllName.Length/sizeof(WCHAR) - 1] == L' ')
    {
        RtlCreateUnicodeString(&DllName, (LPWSTR)lpLibFileName);
        while (DllName.Length > sizeof(WCHAR) &&
            DllName.Buffer[DllName.Length/sizeof(WCHAR) - 1] == L' ')
        {
            DllName.Length -= sizeof(WCHAR);
        }
        DllName.Buffer[DllName.Length/sizeof(WCHAR)] = UNICODE_NULL;
        FreeString = TRUE;
    }

    /* Compute the load path */
    if (dwFlags & BASEP_LOAD_PACKAGED_LIBRARY)
    {
        if (!BasepPackageDirectories())
        {
            SetLastError(APPMODEL_ERROR_NO_PACKAGE);
            if (FreeString)
                RtlFreeUnicodeString(&DllName);
            return NULL;
        }

        /* The loader puts the package graph in front of any path, so this one adds nothing else */
        SearchPath = RtlAllocateHeap(RtlGetProcessHeap(), 0, (wcslen(BasepPackageDirectories()) + 1) * sizeof(WCHAR));
        if (SearchPath)
            wcscpy(SearchPath, BasepPackageDirectories());
    }
    else if (SearchFlags)
    {
        Status = BasepComputeSearchFlagsDllPath(&DllName, SearchFlags, &SearchPath);
        if (!NT_SUCCESS(Status))
        {
            BaseSetLastNTError(Status);
            if (FreeString) RtlFreeUnicodeString(&DllName);
            return NULL;
        }
    }
    else
    {
        SearchPath = BaseComputeProcessDllPath((dwFlags & LOAD_WITH_ALTERED_SEARCH_PATH) ?
                                               DllName.Buffer : NULL,
                                               NULL);
    }

    if (!SearchPath)
    {
        /* Getting DLL path failed, so set last error, free mem and return */
        BaseSetLastNTError(STATUS_NO_MEMORY);
        if (FreeString) RtlFreeUnicodeString(&DllName);
        return NULL;
    }

    _SEH2_TRY
    {
        if (dwFlags & BASEP_DATAFILE_FLAGS)
        {
            /* If the image is loaded as a datafile, try to get its handle */
            Status = LdrGetDllHandleEx(0, SearchPath, NULL, &DllName, (PVOID*)&hInst);
            if (!NT_SUCCESS(Status))
            {
                /* It's not loaded yet - so load it up */
                Status = BasepLoadLibraryAsDatafile(SearchPath, DllName.Buffer, dwFlags, &hInst);
            }
            _SEH2_YIELD(goto done;)
        }

        /* Call the API Properly */
        Status = LdrLoadDll(SearchPath,
                            &DllCharacteristics,
                            &DllName,
                            (PVOID*)&hInst);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    } _SEH2_END;


done:
    /* Free SearchPath buffer */
    RtlFreeHeap(RtlGetProcessHeap(), 0, SearchPath);

    /* Free DllName string if it was dynamically allocated */
    if (FreeString) RtlFreeUnicodeString(&DllName);

    /* Set last error in failure case */
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("LoadLibraryExW(%ls) failing with status %lx\n", lpLibFileName, Status);
        BaseSetLastNTError(Status);
        return NULL;
    }

    /* Return loaded module handle */
    return hInst;
}

/*
 * @implemented
 */
HMODULE
WINAPI
LoadPackagedLibrary(
    _In_ LPCWSTR lpwLibFileName,
    _Reserved_ DWORD Reserved)
{
    PCWSTR Part;

    /* Only names relative to the package, and none that climb out of it */
    if (Reserved || RtlDetermineDosPathNameType_U(lpwLibFileName) != RtlPathTypeRelative)
    {
        BaseSetLastNTError(STATUS_INVALID_PARAMETER);
        return NULL;
    }
    Part = lpwLibFileName;
    while (Part)
    {
        if (Part[0] == L'.' && Part[1] == L'.' && (Part[2] == L'\\' || Part[2] == L'/'))
        {
            BaseSetLastNTError(STATUS_INVALID_PARAMETER);
            return NULL;
        }

        Part = wcspbrk(Part, L"\\/");
        if (Part)
            Part++;
    }

    return LoadLibraryExW(lpwLibFileName, NULL, BASEP_LOAD_PACKAGED_LIBRARY);
}


/*
 * @implemented
 */
FARPROC
WINAPI
GetProcAddress(HMODULE hModule, LPCSTR lpProcName)
{
    ANSI_STRING ProcedureName, *ProcNamePtr = NULL;
    FARPROC fnExp = NULL;
    NTSTATUS Status;
    PVOID hMapped;
    ULONG Ordinal = 0;

    if ((ULONG_PTR)lpProcName > MAXUSHORT)
    {
        /* Look up by name */
        RtlInitAnsiString(&ProcedureName, (LPSTR)lpProcName);
        ProcNamePtr = &ProcedureName;
    }
    else
    {
        /* Look up by ordinal */
        Ordinal = PtrToUlong(lpProcName);
    }

    /* Map provided handle */
    hMapped = BasepMapModuleHandle(hModule, FALSE);

    /* Get the proc address */
    Status = LdrGetProcedureAddress(hMapped,
                                    ProcNamePtr,
                                    Ordinal,
                                    (PVOID*)&fnExp);

    if (!NT_SUCCESS(Status))
    {
        BaseSetLastNTError(Status);
        return NULL;
    }

    /* Check for a special case when returned pointer is
       the same as image's base address */
    if (fnExp == hMapped)
    {
        /* Set correct error code */
        if (HIWORD(lpProcName) != 0)
            BaseSetLastNTError(STATUS_ENTRYPOINT_NOT_FOUND);
        else
            BaseSetLastNTError(STATUS_ORDINAL_NOT_FOUND);

        return NULL;
    }

    /* All good, return procedure pointer */
    return fnExp;
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
FreeLibrary(HINSTANCE hLibModule)
{
    NTSTATUS Status;

    if (LDR_IS_RESOURCE(hLibModule))
    {
        Status = BasepUnloadDataFile(hLibModule);
    }
    else
    {
        /* Just unload it */
        Status = LdrUnloadDll((PVOID)hLibModule);
    }

    /* Check what kind of status we got */
    if (!NT_SUCCESS(Status))
    {
        /* Set last error */
        BaseSetLastNTError(Status);

        /* Return failure */
        return FALSE;
    }

    /* Return success */
    return TRUE;
}


/*
 * @implemented
 */
VOID
WINAPI
FreeLibraryAndExitThread(HMODULE hLibModule,
                         DWORD dwExitCode)
{

    if (LDR_IS_RESOURCE(hLibModule))
    {
        BasepUnloadDataFile(hLibModule);
    }
    else
    {
        /* Just unload it */
        LdrUnloadDll((PVOID)hLibModule);
    }

    /* Exit thread */
    ExitThread(dwExitCode);
}


/*
 * @implemented
 */
DWORD
WINAPI
GetModuleFileNameA(HINSTANCE hModule,
                   LPSTR lpFilename,
                   DWORD nSize)
{
    UNICODE_STRING FilenameW;
    ANSI_STRING FilenameA;
    NTSTATUS Status;
    DWORD Length = 0, LengthToCopy;

    /* Allocate a unicode buffer */
    FilenameW.Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, nSize * sizeof(WCHAR));
    if (!FilenameW.Buffer)
    {
        BaseSetLastNTError(STATUS_NO_MEMORY);
        return 0;
    }

    /* Call unicode API */
    FilenameW.Length = (USHORT)GetModuleFileNameW(hModule, FilenameW.Buffer, nSize) * sizeof(WCHAR);
    FilenameW.MaximumLength = FilenameW.Length + sizeof(WCHAR);

    if (FilenameW.Length)
    {
        /* Convert to ansi string */
        Status = BasepUnicodeStringTo8BitString(&FilenameA, &FilenameW, TRUE);
        if (!NT_SUCCESS(Status))
        {
            /* Set last error, free string and return failure */
            BaseSetLastNTError(Status);
            RtlFreeUnicodeString(&FilenameW);
            return 0;
        }

        /* Calculate size to copy */
        Length = min(nSize, FilenameA.Length);

        /* Include terminating zero */
        if (nSize > Length)
            LengthToCopy = Length + 1;
        else
            LengthToCopy = nSize;

        /* Now copy back to the caller amount he asked */
        RtlMoveMemory(lpFilename, FilenameA.Buffer, LengthToCopy);

        /* Free ansi filename */
        RtlFreeAnsiString(&FilenameA);
    }

    /* Free unicode filename */
    RtlFreeHeap(RtlGetProcessHeap(), 0, FilenameW.Buffer);

    /* Return length copied */
    return Length;
}

/*
 * @implemented
 */
DWORD
WINAPI
GetModuleFileNameW(HINSTANCE hModule,
                   LPWSTR lpFilename,
                   DWORD nSize)
{
    PLIST_ENTRY ModuleListHead, Entry;
    PLDR_DATA_TABLE_ENTRY Module;
    ULONG Length = 0;
    ULONG_PTR Cookie;
    PPEB Peb;

    hModule = BasepMapModuleHandle(hModule, FALSE);

    /* Upscale nSize from chars to bytes */
    nSize *= sizeof(WCHAR);

    _SEH2_TRY
    {
        /* We don't use per-thread cur dir now */
        //PRTL_PERTHREAD_CURDIR PerThreadCurdir = (PRTL_PERTHREAD_CURDIR)teb->NtTib.SubSystemTib;

        Peb = NtCurrentPeb ();

        /* Acquire a loader lock */
        LdrLockLoaderLock(LDR_LOCK_LOADER_LOCK_FLAG_RAISE_ON_ERRORS, NULL, &Cookie);

        /* Traverse the module list */
        ModuleListHead = &Peb->Ldr->InLoadOrderModuleList;
        Entry = ModuleListHead->Flink;
        while (Entry != ModuleListHead)
        {
            Module = CONTAINING_RECORD(Entry, LDR_DATA_TABLE_ENTRY, InLoadOrderLinks);

            /* Check if this is the requested module */
            if (Module->DllBase == (PVOID)hModule)
            {
                /* Calculate size to copy */
                Length = min(nSize, Module->FullDllName.MaximumLength);

                /* Copy contents */
                RtlMoveMemory(lpFilename, Module->FullDllName.Buffer, Length);

                /* Subtract a terminating zero */
                if (Length == Module->FullDllName.MaximumLength)
                    Length -= sizeof(WCHAR);

                /* Break out of the loop */
                break;
            }

            /* Advance to the next entry */
            Entry = Entry->Flink;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        BaseSetLastNTError(_SEH2_GetExceptionCode());
        Length = 0;
    } _SEH2_END

    /* Release the loader lock */
    LdrUnlockLoaderLock(LDR_UNLOCK_LOADER_LOCK_FLAG_RAISE_ON_ERRORS, Cookie);

    return Length / sizeof(WCHAR);
}

HMODULE
WINAPI
GetModuleHandleForUnicodeString(PUNICODE_STRING ModuleName)
{
    NTSTATUS Status;
    PVOID Module;
    LPWSTR DllPath;

    /* Try to get a handle with a magic value of 1 for DllPath */
    Status = LdrGetDllHandle((LPWSTR)1, NULL, ModuleName, &Module);

    /* If that succeeded - we're done */
    if (NT_SUCCESS(Status)) return Module;

    /* If not, then the path should be computed */
    DllPath = BaseComputeProcessDllPath(NULL, NULL);
    if (!DllPath)
    {
        Status = STATUS_NO_MEMORY;
    }
    else
    {
        _SEH2_TRY
        {
            Status = LdrGetDllHandle(DllPath, NULL, ModuleName, &Module);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Fail with the SEH error */
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    /* Free the DllPath */
    RtlFreeHeap(RtlGetProcessHeap(), 0, DllPath);

    /* In case of error set last win32 error and return NULL */
    if (!NT_SUCCESS(Status))
    {
        DPRINT("Failure acquiring DLL module '%wZ' handle, Status 0x%08X\n", ModuleName, Status);
        BaseSetLastNTError(Status);
        Module = 0;
    }

    /* Return module */
    return (HMODULE)Module;
}

BOOLEAN
WINAPI
BasepGetModuleHandleExW(BOOLEAN NoLock, DWORD dwPublicFlags, LPCWSTR lpwModuleName, HMODULE *phModule)
{
    ULONG_PTR Cookie;
    NTSTATUS Status = STATUS_SUCCESS, Status2;
    HANDLE hModule = NULL;
    UNICODE_STRING ModuleNameU;
    DWORD dwValid;
    BOOLEAN Redirected = FALSE; // FIXME

    /* Validate parameters */
    dwValid = BasepGetModuleHandleExParameterValidation(dwPublicFlags, lpwModuleName, phModule);
    ASSERT(dwValid == BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_CONTINUE);

    /* Acquire lock if necessary */
    if (!NoLock)
    {
        Status = LdrLockLoaderLock(0, NULL, &Cookie);
        if (!NT_SUCCESS(Status))
        {
            /* Fail */
            BaseSetLastNTError(Status);
            if (phModule) *phModule = NULL;
            return NT_SUCCESS(Status);
        }
    }

    if (!(dwPublicFlags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS))
    {
        /* Create a unicode string out of module name */
        RtlInitUnicodeString(&ModuleNameU, lpwModuleName);

        // FIXME: Do some redirected DLL stuff?
        if (Redirected)
        {
            UNIMPLEMENTED;
        }

        if (!hModule)
        {
            hModule = GetModuleHandleForUnicodeString(&ModuleNameU);
            if (!hModule)
            {
                /* Last error is already set, so just return failure by setting status */
                Status = STATUS_DLL_NOT_FOUND;
                goto quickie;
            }
        }
    }
    else
    {
        /* Perform Pc to file header to get module instance */
        hModule = (HMODULE)RtlPcToFileHeader((PVOID)lpwModuleName,
                                             (PVOID*)&hModule);

        /* Check if it succeeded */
        if (!hModule)
        {
            /* Set "dll not found" status and quit */
            Status = STATUS_DLL_NOT_FOUND;
            goto quickie;
        }
    }

    /* Check if changing reference is not forbidden */
    if (!(dwPublicFlags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT))
    {
        /* Add reference to this DLL */
        Status = LdrAddRefDll((dwPublicFlags & GET_MODULE_HANDLE_EX_FLAG_PIN) ? LDR_ADDREF_DLL_PIN : 0,
                              hModule);
    }

quickie:
    /* Set last error in case of failure */
    if (!NT_SUCCESS(Status))
        BaseSetLastNTError(Status);

    /* Unlock loader lock if it was acquired */
    if (!NoLock)
    {
        Status2 = LdrUnlockLoaderLock(0, Cookie);
        ASSERT(NT_SUCCESS(Status2));
    }

    /* Set the module handle to the caller */
    if (phModule) *phModule = hModule;

    /* Return TRUE on success and FALSE otherwise */
    return NT_SUCCESS(Status);
}

/*
 * @implemented
 */
HMODULE
WINAPI
DECLSPEC_HOTPATCH
GetModuleHandleA(LPCSTR lpModuleName)
{
    PUNICODE_STRING ModuleNameW;
    PTEB pTeb = NtCurrentTeb();

    /* Check if we have no name to convert */
    if (!lpModuleName)
        return ((HMODULE)pTeb->ProcessEnvironmentBlock->ImageBaseAddress);

    /* Convert module name to unicode */
    ModuleNameW = Basep8BitStringToStaticUnicodeString(lpModuleName);

    /* Call W version if conversion was successful */
    if (ModuleNameW)
        return GetModuleHandleW(ModuleNameW->Buffer);

    /* Return failure */
    return 0;
}


/*
 * @implemented
 */
HMODULE
WINAPI
GetModuleHandleW(LPCWSTR lpModuleName)
{
    HMODULE hModule;
    BOOLEAN Success;

    /* If current module is requested - return it right away */
    if (!lpModuleName)
        return ((HMODULE)NtCurrentPeb()->ImageBaseAddress);

    /* Use common helper routine */
    Success = BasepGetModuleHandleExW(TRUE,
                                      GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                      lpModuleName,
                                      &hModule);

    /* If it wasn't successful - return NULL */
    if (!Success) hModule = NULL;

    /* Return the handle */
    return hModule;
}


/*
 * @implemented
 */
BOOL
WINAPI
GetModuleHandleExW(IN DWORD dwFlags,
                   IN LPCWSTR lpwModuleName  OPTIONAL,
                   OUT HMODULE* phModule)
{
    DWORD dwValid;
    BOOL Ret;

    /* Validate parameters */
    dwValid = BasepGetModuleHandleExParameterValidation(dwFlags, lpwModuleName, phModule);

    /* If result is invalid parameter - return failure */
    if (dwValid == BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_ERROR) return FALSE;

    /* If result is 2, there is no need to do anything - return success. */
    if (dwValid == BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_SUCCESS) return TRUE;

    /* Use common helper routine */
    Ret = BasepGetModuleHandleExW(FALSE,
                                  dwFlags,
                                  lpwModuleName,
                                  phModule);

    return Ret;
}

/*
 * @implemented
 */
BOOL
WINAPI
GetModuleHandleExA(IN DWORD dwFlags,
                   IN LPCSTR lpModuleName OPTIONAL,
                   OUT HMODULE* phModule)
{
    PUNICODE_STRING lpModuleNameW;
    DWORD dwValid;
    BOOL Ret;

    /* Validate parameters */
    dwValid = BasepGetModuleHandleExParameterValidation(dwFlags, (LPCWSTR)lpModuleName, phModule);

    /* If result is invalid parameter - return failure */
    if (dwValid == BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_ERROR) return FALSE;

    /* If result is 2, there is no need to do anything - return success. */
    if (dwValid == BASEP_GET_MODULE_HANDLE_EX_PARAMETER_VALIDATION_SUCCESS) return TRUE;

    /* Check if we don't need to convert the name */
    if (dwFlags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS)
    {
        /* Call the extended version of the API without conversion */
        Ret = BasepGetModuleHandleExW(FALSE,
                                      dwFlags,
                                      (LPCWSTR)lpModuleName,
                                      phModule);
    }
    else
    {
        /* Convert module name to unicode */
        lpModuleNameW = Basep8BitStringToStaticUnicodeString(lpModuleName);

        /* Return FALSE if conversion failed */
        if (!lpModuleNameW) return FALSE;

        /* Call the extended version of the API */
        Ret = BasepGetModuleHandleExW(FALSE,
                                      dwFlags,
                                      lpModuleNameW->Buffer,
                                      phModule);
    }

    /* Return result */
    return Ret;
}

#ifdef _WIN64

/* Replacement entry for one export of a module that could not be delay loaded */
typedef struct _KBP_FALLBACK_PROC
{
    PCSTR Name;
    USHORT Ordinal;
    FARPROC Routine;
} KBP_FALLBACK_PROC, *PKBP_FALLBACK_PROC;

typedef struct _KBP_FALLBACK_MODULE
{
    PCSTR DllName;
    const KBP_FALLBACK_PROC *Procs;
    ULONG ProcCount;
} KBP_FALLBACK_MODULE, *PKBP_FALLBACK_MODULE;

/* The callers clean their own stack on 64 bit, so one replacement can stand in for any signature */

static
LONG
WINAPI
KbpFallbackNotImplemented(VOID)
{
    SetLastError(ERROR_PROC_NOT_FOUND);
    return E_NOTIMPL;
}

static
LONG
WINAPI
KbpFallbackFailed(VOID)
{
    SetLastError(ERROR_PROC_NOT_FOUND);
    return E_FAIL;
}

static
LONG
WINAPI
KbpFallbackNotSupported(VOID)
{
    SetLastError(ERROR_PROC_NOT_FOUND);
    return STATUS_NOT_SUPPORTED;
}

static
LONG_PTR
WINAPI
KbpFallbackZero(VOID)
{
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

static
VOID
WINAPI
KbpFallbackVoid(VOID)
{
    SetLastError(ERROR_PROC_NOT_FOUND);
}

static
LONG
WINAPI
KbpFallbackProcNotFound(VOID)
{
    return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
}

static
LONG
WINAPI
KbpFallbackDelayLoadFailed(VOID)
{
    SetLastError(ERROR_PROC_NOT_FOUND);
    return HRESULT_FROM_WIN32(ERROR_DELAY_LOAD_FAILED);
}

static
LONG
WINAPI
KbpFallbackPreferredFont(
    _In_ ULONG Category,
    _In_opt_ PCWSTR LanguageTag,
    _Out_opt_ PVOID PreferredFont)
{
    UNREFERENCED_PARAMETER(Category);
    UNREFERENCED_PARAMETER(LanguageTag);

    if (!PreferredFont)
        return E_INVALIDARG;

    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

static const KBP_FALLBACK_PROC KbpExtMsWinXamlPalL110Procs[] =
{
    { "ConfigureStatusBarDefaults", 0, (FARPROC)KbpFallbackNotImplemented },
    { "CreatePhoneAppBarProxy", 0, (FARPROC)KbpFallbackNotImplemented },
    { "GetGlyphRunBounds", 0, (FARPROC)KbpFallbackNotImplemented },
    { "GetSessionNameFromNavigationClient", 0, (FARPROC)KbpFallbackNotImplemented },
    { "GetStatusBarVisibility", 0, (FARPROC)KbpFallbackNotImplemented },
    { "GetThemeServices", 0, (FARPROC)KbpFallbackNotImplemented },
    { "OnXamlSetCoreWindow", 0, (FARPROC)KbpFallbackNotImplemented },
    { "RasterizeGlyphRun", 0, (FARPROC)KbpFallbackNotImplemented },
    { "SetStatusBarOpacity", 0, (FARPROC)KbpFallbackNotImplemented },
    { "SetStatusBarVisibility", 0, (FARPROC)KbpFallbackNotImplemented },
    { "ShowCustomSelectionUI", 0, (FARPROC)KbpFallbackNotImplemented },
    { "XamlBehaviorEnabled", 0, (FARPROC)KbpFallbackZero },
    { "XamlPalUninitialize", 0, (FARPROC)KbpFallbackNotImplemented },
};

static const KBP_FALLBACK_PROC KbpApiMsWinRtcoreNavigationL110Procs[] =
{
    { "GetNavigationWindowVisual", 0, (FARPROC)KbpFallbackNotSupported },
    { "RegisterNavigationWindowHandle", 0, (FARPROC)KbpFallbackNotSupported },
    { "UnregisterNavigationWindowHandle", 0, (FARPROC)KbpFallbackNotSupported },
};

static const KBP_FALLBACK_PROC KbpExtMsWinAudioSpatialSystemsoundL110Procs[] =
{
    { "PlaySystemSound", 0, (FARPROC)KbpFallbackNotImplemented },
    { "PlaySystemSoundAtPosition", 0, (FARPROC)KbpFallbackNotImplemented },
};

static const KBP_FALLBACK_PROC KbpExtMsWinRtcoreMinuserPrivateExtL110Procs[] =
{
    { "ActivateHost", 0, (FARPROC)KbpFallbackVoid },
    { "ActivateHostEx", 0, (FARPROC)KbpFallbackVoid },
    { "ConfigureDesktop", 0, (FARPROC)KbpFallbackZero },
    { "RequestViewHitTest", 0, (FARPROC)KbpFallbackZero },
    { "SetClassScope", 0, (FARPROC)KbpFallbackZero },
};

static const KBP_FALLBACK_PROC KbpExtMsWinSysmainPfsapiL110Procs[] =
{
    { "PfsForceCrash", 0, (FARPROC)KbpFallbackVoid },
    { "PfsGetPageCount", 0, (FARPROC)KbpFallbackZero },
    { "PfsOfferMemory", 0, (FARPROC)KbpFallbackVoid },
    { "PfsOfferableHeapAlloc", 0, (FARPROC)KbpFallbackZero },
    { "PfsOfferableHeapCleanup", 0, (FARPROC)KbpFallbackVoid },
    { "PfsOfferableHeapFree", 0, (FARPROC)KbpFallbackVoid },
    { "PfsOfferableHeapInitialize", 0, (FARPROC)KbpFallbackVoid },
    { "PfsOfferableHeapOffer", 0, (FARPROC)KbpFallbackVoid },
    { "PfsOfferableHeapReclaim", 0, (FARPROC)KbpFallbackZero },
    { "PfsOfferableHeapStart", 0, (FARPROC)KbpFallbackZero },
    { "PfsSwCtxCleanup", 0, (FARPROC)KbpFallbackVoid },
    { "PfsSwCtxCommitSnapshot", 0, (FARPROC)KbpFallbackVoid },
    { "PfsSwCtxInitialize", 0, (FARPROC)KbpFallbackVoid },
    { "PfsSwCtxStart", 0, (FARPROC)KbpFallbackZero },
    { "PfsSwCtxUpdateSnapshot", 0, (FARPROC)KbpFallbackZero },
    { "PfsSwGetAverageValue", 0, (FARPROC)KbpFallbackZero },
    { "PfsSwGetDeltaValue", 0, (FARPROC)KbpFallbackZero },
    { "PfsVaMgrAlloc", 0, (FARPROC)KbpFallbackZero },
    { "PfsVaMgrCleanup", 0, (FARPROC)KbpFallbackVoid },
    { "PfsVaMgrFree", 0, (FARPROC)KbpFallbackVoid },
    { "PfsVaMgrInitialize", 0, (FARPROC)KbpFallbackVoid },
    { "PfsVaMgrVerify", 0, (FARPROC)KbpFallbackZero },
    { "SmuCacheHitsControl", 0, (FARPROC)KbpFallbackNotSupported },
    { "SmuGetControlDeviceHandle", 0, (FARPROC)KbpFallbackNotSupported },
};

static const KBP_FALLBACK_PROC KbpExtMsWinElsElscoreL110Procs[] =
{
    { "MappingFreePropertyBag", 0, (FARPROC)KbpFallbackNotImplemented },
    { "MappingFreeServices", 0, (FARPROC)KbpFallbackNotImplemented },
    { "MappingGetServices", 0, (FARPROC)KbpFallbackNotImplemented },
    { "MappingRecognizeText", 0, (FARPROC)KbpFallbackNotImplemented },
};

static const KBP_FALLBACK_PROC KbpElscoreProcs[] =
{
    { "MappingDoAction", 0, (FARPROC)KbpFallbackDelayLoadFailed },
    { "MappingFreePropertyBag", 0, (FARPROC)KbpFallbackDelayLoadFailed },
    { "MappingFreeServices", 0, (FARPROC)KbpFallbackDelayLoadFailed },
    { "MappingGetServices", 0, (FARPROC)KbpFallbackDelayLoadFailed },
    { "MappingRecognizeText", 0, (FARPROC)KbpFallbackDelayLoadFailed },
};

static const KBP_FALLBACK_PROC KbpExtMsWinRtcoreNtuserControllernavigationL110Ordinals[] =
{
    { NULL, 2601, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2602, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2603, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2604, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2605, (FARPROC)KbpFallbackNotImplemented },
};

static const KBP_FALLBACK_PROC KbpExtMsWinRtcoreNtuserControllernavigationL111Ordinals[] =
{
    { NULL, 2601, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2602, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2603, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2604, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2605, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2606, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2607, (FARPROC)KbpFallbackNotImplemented },
};

static const KBP_FALLBACK_PROC KbpExtMsWinRtcoreNtuserControllernavigationL112Ordinals[] =
{
    { NULL, 2601, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2602, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2603, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2604, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2605, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2606, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2607, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2608, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2609, (FARPROC)KbpFallbackNotImplemented },
    { NULL, 2610, (FARPROC)KbpFallbackNotImplemented },
};

static const KBP_FALLBACK_PROC KbpExtMsWinSessionUsermgrL110Procs[] =
{
    { "UMgrChangeSessionActiveShellUser", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrChangeSessionUserToken", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrClearDefaultSignInAccount", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrConnectLocalUser", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrDisconnectLocalUser", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrEnumerateSessionUsers", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrFreeSessionUsers", 0, (FARPROC)KbpFallbackVoid },
    { "UMgrFreeUserCredentials", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrGetCachedCredentials", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrGetConstrainedUserToken", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrGetDefaultSignInAccount", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrGetImpersonationTokenForContext", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrGetSessionActiveShellUserToken", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrInformFlags", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrInformSecondaryUserLogoff", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrInformSecondaryUserLogon", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrInformUserLogoff", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrInformUserLogon", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrIsAllowedToActivateAsUser", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrLaunchShell", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrLaunchShellInfrastructureHost", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrLogonUser", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrOpenProcessHandleForAccess", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrOpenProcessTokenForQuery", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrQueryDefaultAccountToken", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrQuerySessionUserToken", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrQuerySessionVirtualAccountToken", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrQueryUserContext", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrQueryUserContextFromName", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrQueryUserContextFromSid", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrQueryUserToken", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrQueryUserTokenFromName", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrQueryUserTokenFromSid", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrSetCachedCredentials", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrSetShellInformation", 0, (FARPROC)KbpFallbackFailed },
    { "UMgrpGetRegistryLocation", 0, (FARPROC)KbpFallbackFailed },
};

static const KBP_FALLBACK_PROC KbpExtMsWinXamlControlsL110Procs[] =
{
    { "CreateApplicationBarProxy", 0, (FARPROC)KbpFallbackNotImplemented },
    { "XamlControlsCalculateFlyoutPlacement", 0, (FARPROC)KbpFallbackNotImplemented },
    { "XamlControlsGetDatePickerSelection", 0, (FARPROC)KbpFallbackNotImplemented },
    { "XamlControlsGetListPickerSelection", 0, (FARPROC)KbpFallbackNotImplemented },
    { "XamlControlsGetPlatformMetadataProvider", 0, (FARPROC)KbpFallbackNotImplemented },
    { "XamlControlsGetPlatformResourcesModuleHandle", 0, (FARPROC)KbpFallbackNotImplemented },
    { "XamlControlsGetTimePickerSelection", 0, (FARPROC)KbpFallbackNotImplemented },
    { "XamlControlsTestHookCreateLoopingSelector", 0, (FARPROC)KbpFallbackNotImplemented },
};

static const KBP_FALLBACK_PROC KbpWindowmanagementapiProcs[] =
{
    { "CreateAndSetCoreAppModel", 0, (FARPROC)KbpFallbackProcNotFound },
    { "CreateWindowInformation", 0, (FARPROC)KbpFallbackProcNotFound },
    { "CreateWindowLayout", 0, (FARPROC)KbpFallbackProcNotFound },
};

static const KBP_FALLBACK_PROC KbpWindowsGlobalizationFontgroupsProcs[] =
{
    { "GetPreferredFont", 0, (FARPROC)KbpFallbackPreferredFont },
};

static const KBP_FALLBACK_MODULE KbpFallbackModules[] =
{
    { "ext-ms-win-xaml-pal-l1-1-0.dll", KbpExtMsWinXamlPalL110Procs, ARRAYSIZE(KbpExtMsWinXamlPalL110Procs) },
    { "api-ms-win-rtcore-navigation-l1-1-0.dll", KbpApiMsWinRtcoreNavigationL110Procs, ARRAYSIZE(KbpApiMsWinRtcoreNavigationL110Procs) },
    { "ext-ms-win-audio-spatial-systemsound-l1-1-0.dll", KbpExtMsWinAudioSpatialSystemsoundL110Procs, ARRAYSIZE(KbpExtMsWinAudioSpatialSystemsoundL110Procs) },
    { "ext-ms-win-rtcore-minuser-private-ext-l1-1-0.dll", KbpExtMsWinRtcoreMinuserPrivateExtL110Procs, ARRAYSIZE(KbpExtMsWinRtcoreMinuserPrivateExtL110Procs) },
    { "ext-ms-win-sysmain-pfsapi-l1-1-0.dll", KbpExtMsWinSysmainPfsapiL110Procs, ARRAYSIZE(KbpExtMsWinSysmainPfsapiL110Procs) },
    { "ext-ms-win-els-elscore-l1-1-0.dll", KbpExtMsWinElsElscoreL110Procs, ARRAYSIZE(KbpExtMsWinElsElscoreL110Procs) },
    { "elscore.dll", KbpElscoreProcs, ARRAYSIZE(KbpElscoreProcs) },
    { "ext-ms-win-rtcore-ntuser-controllernavigation-l1-1-0.dll", KbpExtMsWinRtcoreNtuserControllernavigationL110Ordinals, ARRAYSIZE(KbpExtMsWinRtcoreNtuserControllernavigationL110Ordinals) },
    { "ext-ms-win-rtcore-ntuser-controllernavigation-l1-1-1.dll", KbpExtMsWinRtcoreNtuserControllernavigationL111Ordinals, ARRAYSIZE(KbpExtMsWinRtcoreNtuserControllernavigationL111Ordinals) },
    { "ext-ms-win-rtcore-ntuser-controllernavigation-l1-1-2.dll", KbpExtMsWinRtcoreNtuserControllernavigationL112Ordinals, ARRAYSIZE(KbpExtMsWinRtcoreNtuserControllernavigationL112Ordinals) },
    { "ext-ms-win-session-usermgr-l1-1-0.dll", KbpExtMsWinSessionUsermgrL110Procs, ARRAYSIZE(KbpExtMsWinSessionUsermgrL110Procs) },
    { "ext-ms-win-xaml-controls-l1-1-0.dll", KbpExtMsWinXamlControlsL110Procs, ARRAYSIZE(KbpExtMsWinXamlControlsL110Procs) },
    { "windowmanagementapi.dll", KbpWindowmanagementapiProcs, ARRAYSIZE(KbpWindowmanagementapiProcs) },
    { "windows.globalization.fontgroups.dll", KbpWindowsGlobalizationFontgroupsProcs, ARRAYSIZE(KbpWindowsGlobalizationFontgroupsProcs) },
};

/* Finds the replacement Windows hands out for a failed delay load, NULL when there is none */
static
FARPROC
KbpFindFallback(
    _In_ LPCSTR DllName,
    _In_ LPCSTR ProcName)
{
    const KBP_FALLBACK_MODULE *Module = NULL;
    const KBP_FALLBACK_PROC *Proc;
    BOOLEAN ByName = ((ULONG_PTR)ProcName > MAXUSHORT);
    ULONG i;

    if (!DllName || strlen(DllName) > MAX_PATH)
        return NULL;

    for (i = 0; i < ARRAYSIZE(KbpFallbackModules); i++)
    {
        if (!_stricmp(DllName, KbpFallbackModules[i].DllName))
        {
            Module = &KbpFallbackModules[i];
            break;
        }
    }

    if (!Module)
        return NULL;

    for (i = 0; i < Module->ProcCount; i++)
    {
        Proc = &Module->Procs[i];
        if (ByName && Proc->Name)
        {
            if (!strcmp(ProcName, Proc->Name))
                return Proc->Routine;
        }
        else if (!ByName && !Proc->Name && Proc->Ordinal == (ULONG_PTR)ProcName)
        {
            return Proc->Routine;
        }
    }

    return NULL;
}

#endif /* _WIN64 */

/*
 * @implemented
 */
FARPROC
WINAPI
DelayLoadFailureHook(
    _In_ LPCSTR pszDllName,
    _In_ LPCSTR pszProcName)
{
    ULONG_PTR Arguments[2];
#ifdef _WIN64
    FARPROC Fallback;

    Fallback = KbpFindFallback(pszDllName, pszProcName);
    if (Fallback)
        return Fallback;
#endif

    /* Without a replacement the failure is reported to the caller */
    Arguments[0] = (ULONG_PTR)pszDllName;
    Arguments[1] = (ULONG_PTR)pszProcName;
    RaiseException(ERROR_DELAY_LOAD_FAILED, EXCEPTION_NONCONTINUABLE, 2, Arguments);
    return NULL;
}

/*
 * @unimplemented
 */
BOOL
WINAPI
BaseQueryModuleData(IN LPSTR ModuleName,
                    IN LPSTR Unknown,
                    IN PVOID Unknown2,
                    IN PVOID Unknown3,
                    IN PVOID Unknown4)
{
    DPRINT1("BaseQueryModuleData called: %s %s %p %p %p\n",
            ModuleName,
            Unknown,
            Unknown2,
            Unknown3,
            Unknown4);
    return FALSE;
}

/*
 * @implemented
 */
NTSTATUS
WINAPI
BaseProcessInitPostImport(VOID)
{
    DPRINT("Post-init called\n");

    /* Check if this is a terminal server */
    if (SharedUserData->SuiteMask & VER_SUITE_TERMINAL)
    {
        /* Initialize TS pointers */
        return BasepInitializeTermsrvFpns();
    }

    /* FIXME: Initialize TS pointers */
    return STATUS_SUCCESS;
}

/* EOF */
