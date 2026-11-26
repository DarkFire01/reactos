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

/* A file kept open for a LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE module until it is freed */
typedef struct _BASEP_DATAFILE_HANDLE
{
    LIST_ENTRY Link;
    HMODULE Module;
    HANDLE File;
} BASEP_DATAFILE_HANDLE, *PBASEP_DATAFILE_HANDLE;

static LIST_ENTRY BasepDataFileHandles = { &BasepDataFileHandles, &BasepDataFileHandles };
static RTL_SRWLOCK BasepDataFileLock = RTL_SRWLOCK_INIT;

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

    /* An exclusive data file stays open, so nobody writes it while it is mapped */
    if (!AsImage && (Flags & LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE))
    {
        Tracked = RtlAllocateHeap(RtlGetProcessHeap(), 0, sizeof(*Tracked));
        if (!Tracked)
        {
            NtUnmapViewOfSection(NtCurrentProcess(), lpBaseAddress);
            NtClose(hFile);
            *hModule = 0;
            return STATUS_NO_MEMORY;
        }

        Tracked->Module = *hModule;
        Tracked->File = hFile;
        RtlAcquireSRWLockExclusive(&BasepDataFileLock);
        InsertHeadList(&BasepDataFileHandles, &Tracked->Link);
        RtlReleaseSRWLockExclusive(&BasepDataFileLock);
    }
    else
    {
        NtClose(hFile);
    }

    /* Load alternate resource module */
    //LdrLoadAlternateResourceModule(*hModule, FilenameW);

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

    /* There are no fallback stubs, so every failure is reported to the caller */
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
