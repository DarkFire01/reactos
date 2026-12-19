/* ReactOS cache lifetime and I/O tests */

#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

ULONG
__cdecl
DbgPrint(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...);

#define BLOCK 4096
#define MIB (1024 * 1024)
#define ACCESS (GENERIC_READ | GENERIC_WRITE)
#define SHARE (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)

static PUCHAR Data, Buffer;
static FILE *Log;
static LARGE_INTEGER Frequency, Start;
static BOOL Failed;

static VOID
Begin(VOID)
{
    QueryPerformanceCounter(&Start);
}

static
VOID
NTAPI
ReportTicks(
    _In_ PCSTR Name,
    _In_ BOOL Success,
    _In_ ULONG Count,
    _In_ LONGLONG Ticks)
{
    CHAR Line[192];
    double Seconds;
    DWORD Error = GetLastError();

    Seconds = (double)Ticks / Frequency.QuadPart;
    sprintf(Line, "AUTOTEST: %s %s %.3f %.2f %lu\n", Name, Success ? "PASS" : "FAIL",
            Seconds * 1000, Seconds > 0 ? Count / Seconds : 0, Success ? 0 : Error);
    DbgPrint("%s", Line);
    fputs(Line, Log);
    fflush(Log);
    Failed |= !Success;
}

static
VOID
NTAPI
Report(
    _In_ PCSTR Name,
    _In_ BOOL Success,
    _In_ ULONG Count)
{
    LARGE_INTEGER End;

    QueryPerformanceCounter(&End);
    ReportTicks(Name, Success, Count, End.QuadPart - Start.QuadPart);
}

static
BOOL
NTAPI
Transfer(
    _In_ PCSTR Path,
    _In_ BOOL Write,
    _In_ DWORD Flags,
    _In_ DWORD Size,
    _In_ ULONG Blocks,
    _In_ BOOL Flush)
{
    HANDLE File;
    DWORD Done;
    ULONG Index;
    BOOL Ok = TRUE;

    File = CreateFileA(Path, Write ? ACCESS : GENERIC_READ, SHARE, NULL,
                       Write ? CREATE_ALWAYS : OPEN_EXISTING, Flags, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;

    for (Index = 0; Ok && Index < Blocks; Index++)
    {
        if (Write)
            Ok = WriteFile(File, Data, Size, &Done, NULL) && Done == Size;
        else
            Ok = ReadFile(File, Buffer, Size, &Done, NULL) && Done == Size &&
                 !memcmp(Buffer, Data, Size);
    }
    if (Ok && Flush)
        Ok = FlushFileBuffers(File);
    return CloseHandle(File) && Ok;
}

static
BOOL
NTAPI
Page(
    _In_ PCSTR Path,
    _In_ BOOL Write)
{
    return Transfer(Path, Write, 0, BLOCK, 1, FALSE);
}

static BOOL
Mapped(VOID)
{
    HANDLE File, Mapping;
    PUCHAR View;
    BOOL Ok;

    File = CreateFileA("map", ACCESS, SHARE, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    Mapping = CreateFileMappingA(File, NULL, PAGE_READWRITE, 0, 0, NULL);
    CloseHandle(File);
    if (!Mapping)
        return FALSE;
    View = MapViewOfFile(Mapping, FILE_MAP_WRITE, 0, 0, BLOCK);
    CloseHandle(Mapping);
    if (!View)
        return FALSE;
    Ok = !memcmp(View, Data, BLOCK);
    Data[3] ^= 0x55;
    View[3] = Data[3];
    Ok = Page("map", FALSE) && Ok;
    return UnmapViewOfFile(View) && Ok && Page("map", FALSE);
}

static
BOOL
NTAPI
Resize(
    _In_ DWORD Size,
    _In_ DWORD Keep)
{
    HANDLE File;
    BOOL Ok;
    DWORD Index, Done = 0;

    FillMemory(Data, Size, 0xa7);
    if (!Transfer("resize", TRUE, 0, Size, 1, FALSE))
        return FALSE;
    File = CreateFileA("resize", ACCESS, SHARE, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    Ok = SetFilePointer(File, Keep, NULL, FILE_BEGIN) == Keep && SetEndOfFile(File);
    if (!Ok || GetFileSize(File, NULL) != Keep)
    {
        DbgPrint("Resize shrink failed, error %lu\n", GetLastError());
        CloseHandle(File);
        return FALSE;
    }
    Ok = SetFilePointer(File, Size, NULL, FILE_BEGIN) == Size && SetEndOfFile(File);
    if (!Ok || GetFileSize(File, NULL) != Size)
    {
        DbgPrint("Resize extension failed, error %lu\n", GetLastError());
        CloseHandle(File);
        return FALSE;
    }
    CloseHandle(File);
    File = CreateFileA("resize", GENERIC_READ, SHARE, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    Ok = ReadFile(File, Buffer, Size, &Done, NULL);
    CloseHandle(File);
    if (!Ok || Done != Size)
    {
        DbgPrint("Resize read returned %lu bytes\n", Done);
        return FALSE;
    }
    ZeroMemory(Data + Keep, Size - Keep);
    for (Index = 0; Index < Size; Index++)
    {
        if (Buffer[Index] != Data[Index])
        {
            DbgPrint("Resize byte %lu expected %02x got %02x\n",
                     Index, Data[Index], Buffer[Index]);
            SetLastError(ERROR_INVALID_DATA);
            return FALSE;
        }
    }
    return TRUE;
}

static
BOOL
NTAPI
Enumerate(
    _In_ ULONG Count)
{
    WIN32_FIND_DATAA Entry;
    HANDLE Search;
    ULONG Found = 0;
    DWORD Error;

    Search = FindFirstFileA("f*.dat", &Entry);
    if (Search == INVALID_HANDLE_VALUE)
        return FALSE;
    do
    {
        Found++;
    } while (FindNextFileA(Search, &Entry));
    Error = GetLastError();
    FindClose(Search);
    return Error == ERROR_NO_MORE_FILES && Found == Count;
}

static
BOOL
NTAPI
Files(
    _In_ ULONG Count,
    _In_ CHAR Operation)
{
    CHAR Path[32];
    ULONG Index;
    HANDLE File;

    for (Index = 0; Index < Count; Index++)
    {
        sprintf(Path, "f%05lu.dat", Index);
        if (Operation == 'm')
        {
            Path[0] = 'q';
            File = CreateFileA(Path, GENERIC_READ, SHARE, NULL, OPEN_EXISTING, 0, NULL);
            if (File != INVALID_HANDLE_VALUE)
            {
                CloseHandle(File);
                return FALSE;
            }
            if (GetLastError() != ERROR_FILE_NOT_FOUND)
                return FALSE;
        }
        else if (Operation == 'd')
        {
            if (!DeleteFileA(Path))
                return FALSE;
        }
        else
        {
            memcpy(Data, &Index, sizeof(Index));
            if (!Transfer(Path, Operation != 'r', 0, Operation == 'p' ? MIB : BLOCK, 1, FALSE))
                return FALSE;
        }
    }
    return TRUE;
}

static
BOOL
NTAPI
CopyTree(
    _In_ PCSTR Source,
    _In_ PCSTR Target,
    _Inout_ PULONG Count)
{
    WIN32_FIND_DATAA Entry;
    CHAR From[MAX_PATH], To[MAX_PATH];
    HANDLE Search;
    BOOL Ok = TRUE;

    if (strlen(Source) + 3 >= MAX_PATH || !CreateDirectoryA(Target, NULL))
        return FALSE;
    sprintf(From, "%s\\*", Source);
    Search = FindFirstFileA(From, &Entry);
    if (Search == INVALID_HANDLE_VALUE)
        return FALSE;
    do
    {
        if (!strcmp(Entry.cFileName, ".") || !strcmp(Entry.cFileName, ".."))
            continue;
        if (strlen(Source) + strlen(Entry.cFileName) + 2 > MAX_PATH ||
            strlen(Target) + strlen(Entry.cFileName) + 2 > MAX_PATH)
        {
            Ok = FALSE;
            break;
        }
        sprintf(From, "%s\\%s", Source, Entry.cFileName);
        sprintf(To, "%s\\%s", Target, Entry.cFileName);
        if (Entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            Ok = CopyTree(From, To, Count);
        else
        {
            Ok = CopyFileA(From, To, TRUE);
            if (Ok)
                (*Count)++;
        }
        if (!Ok)
            break;
    } while (FindNextFileA(Search, &Entry));
    Ok = Ok && GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(Search);
    return Ok;
}

static
BOOL
NTAPI
Dismount(
    _In_ CHAR Drive)
{
    CHAR Device[] = "\\\\.\\C:";
    CHAR Path[] = "C:\\ccbench.lock";
    HANDLE Volume;
    DWORD Bytes;
    BOOL Ok;

    Path[0] = Drive;
    if (!Page(Path, TRUE))
        return FALSE;
    Device[4] = Drive;
    Volume = CreateFileA(Device, ACCESS, SHARE, NULL, OPEN_EXISTING, 0, NULL);
    if (Volume == INVALID_HANDLE_VALUE)
        return FALSE;
    Ok = DeviceIoControl(Volume, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
    if (Ok)
        Ok = DeviceIoControl(Volume, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
    else
        DbgPrint("Volume lock failed with %lu\n", GetLastError());
    CloseHandle(Volume);
    return Ok;
}

static VOID
TestResize(VOID)
{
    Begin();
    Report("truncate", Resize(BLOCK, 512), 1);
    Begin();
    Report("longresize", Resize(MIB, 17 * BLOCK + 512), 1);
    Begin();
    Report("alignedresize", Resize(MIB, 17 * BLOCK), 1);
}

static
int
__cdecl
CompareTicks(
    _In_ const void *Left,
    _In_ const void *Right)
{
    LONGLONG A = *(const LONGLONG *)Left;
    LONGLONG B = *(const LONGLONG *)Right;

    return (A > B) - (A < B);
}

static
VOID
NTAPI
ReportLatency(
    _In_ PCSTR Name,
    _Inout_updates_(Count) PLONGLONG Samples,
    _In_ ULONG Count)
{
    ULONG Index, Slow = 0;
    LONGLONG SlowTicks = 0;
    double Scale = 1000000.0 / Frequency.QuadPart;
    CHAR Line[192];

    qsort(Samples, Count, sizeof(*Samples), CompareTicks);
    for (Index = 0; Index < Count; Index++)
    {
        if (Samples[Index] * 100 >= Frequency.QuadPart)
        {
            Slow++;
            SlowTicks += Samples[Index];
        }
    }
    sprintf(Line, "LATENCY %s us median %.1f p99 %.1f max %.1f at_least_10ms %lu slow_us %.1f\n",
            Name, Samples[Count / 2] * Scale, Samples[(Count * 99 - 1) / 100] * Scale,
            Samples[Count - 1] * Scale, Slow, SlowTicks * Scale);
    DbgPrint("%s", Line);
    fputs(Line, Log);
}

static
VOID
NTAPI
ProfileReads(
    _In_ ULONG Count)
{
    LARGE_INTEGER Before, Opened, Read, Verified, Closed;
    LONGLONG OpenTicks = 0, ReadTicks = 0, VerifyTicks = 0, CloseTicks = 0;
    CHAR Path[32];
    DWORD Done;
    ULONG Index;
    HANDLE File;
    BOOL Ok = TRUE;
    PLONGLONG Samples = calloc(3 * Count, sizeof(*Samples));

    Begin();
    for (Index = 0; Ok && Index < Count; Index++)
    {
        sprintf(Path, "f%05lu.dat", Index);
        memcpy(Data, &Index, sizeof(Index));
        QueryPerformanceCounter(&Before);
        File = CreateFileA(Path, GENERIC_READ, SHARE, NULL, OPEN_EXISTING, 0, NULL);
        QueryPerformanceCounter(&Opened);
        if (File == INVALID_HANDLE_VALUE)
        {
            Ok = FALSE;
            break;
        }
        Ok = ReadFile(File, Buffer, BLOCK, &Done, NULL) && Done == BLOCK;
        QueryPerformanceCounter(&Read);
        Ok = Ok && !memcmp(Buffer, Data, BLOCK);
        QueryPerformanceCounter(&Verified);
        Ok = CloseHandle(File) && Ok;
        QueryPerformanceCounter(&Closed);
        OpenTicks += Opened.QuadPart - Before.QuadPart;
        ReadTicks += Read.QuadPart - Opened.QuadPart;
        VerifyTicks += Verified.QuadPart - Read.QuadPart;
        CloseTicks += Closed.QuadPart - Verified.QuadPart;
        if (Samples)
        {
            Samples[Index] = Opened.QuadPart - Before.QuadPart;
            Samples[Count + Index] = Read.QuadPart - Opened.QuadPart;
            Samples[2 * Count + Index] = Closed.QuadPart - Verified.QuadPart;
        }
    }
    Report("read", Ok, Index);
    ReportTicks("open", Ok, Index, OpenTicks);
    ReportTicks("readfile", Ok, Index, ReadTicks);
    ReportTicks("verify", Ok, Index, VerifyTicks);
    ReportTicks("close", Ok, Index, CloseTicks);
    if (Samples && Ok && Count)
    {
        ReportLatency("open", Samples, Count);
        ReportLatency("readfile", Samples + Count, Count);
        ReportLatency("close", Samples + 2 * Count, Count);
    }
    free(Samples);
}

static
VOID
NTAPI
Suite(
    _In_ BOOL Profile)
{
    BOOL Ok;
    HANDLE Second;
    ULONG Count = 0;

    Begin();
    Ok = Page("map", TRUE);
    Second = CreateFileA("map", GENERIC_READ, SHARE, NULL, OPEN_EXISTING, 0, NULL);
    Ok = Ok && Second != INVALID_HANDLE_VALUE && Page("map", FALSE);
    if (Second != INVALID_HANDLE_VALUE)
        CloseHandle(Second);
    Report("reopen", Ok, 1);
    Begin();
    Report("noncached", Page("direct", TRUE) &&
           Transfer("direct", FALSE, FILE_FLAG_NO_BUFFERING, BLOCK, 1, FALSE), 1);
    Begin();
    Report("mapped", Mapped(), 1);
    TestResize();
    Begin();
    Ok = Page("old", TRUE) && DeleteFileA("old");
    FillMemory(Data, MIB, 0x38);
    Ok = Ok && Page("new", TRUE);
    Sleep(5000);
    Report("reuse", Ok && Page("new", FALSE), 1);
    Begin();
    Report("move", CreateDirectoryA("sub", NULL) && Page("move", TRUE) &&
           MoveFileA("move", "sub\\renamed") && Page("sub\\renamed", FALSE), 1);
    Begin();
    Report("create", Files(5000, 'w'), 5000);
    if (Profile)
    {
        ProfileReads(5000);
        return;
    }
    Begin();
    Report("read", Files(5000, 'r'), 5000);
    Begin();
    Report("missing", Files(10000, 'm'), 10000);
    Begin();
    Report("enumerate", Enumerate(5000), 5000);
    Begin();
    Report("delete", Files(5000, 'd'), 5000);
    Begin();
    Report("seqwrite", Transfer("large", TRUE, 0, MIB, 1024, FALSE), 1024);
    Begin();
    Report("seqread", Transfer("large", FALSE, 0, MIB, 1024, FALSE), 1024);
    Begin();
    Report("reread", Transfer("large", FALSE, 0, MIB, 1024, FALSE), 1024);
    Begin();
    Ok = CreateDirectoryA("tree", NULL) && CopyFileA("map", "tree\\map", TRUE) &&
         CopyFileA("direct", "tree\\direct", TRUE) && CreateDirectoryA("tree\\sub", NULL) &&
         CopyFileA("large", "tree\\sub\\large", TRUE);
    Begin();
    Ok = Ok && CopyTree("tree", "copy", &Count);
    Report("copy", Ok && Count == 3, Count);
    Begin();
    Report("pressure", Files(1024, 'p'), 1024);
    Begin();
    Report("pressure_cleanup", Files(1024, 'd'), 1024);
    Begin();
    Report("stress", Files(20000, 'w') && Enumerate(20000) && Files(20000, 'd'), 20000);
}

int
main(
    _In_ int Argc,
    _In_reads_(Argc) char **Argv)
{
    CHAR Fs[32];
    CHAR Root[] = "C:\\";
    CHAR Directory[] = "C:\\ccbench";
    PCSTR Mode;
    BOOL Ok;

    if (Argc == 5 && !strcmp(Argv[4], "E"))
        Root[0] = 'E';
    else if (Argc != 4)
        return 2;
    Mode = Argv[1];
    Log = fopen(Argv[2], "a");
    Data = VirtualAlloc(NULL, MIB, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    Buffer = VirtualAlloc(NULL, MIB, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!Log || !Data || !Buffer || !QueryPerformanceFrequency(&Frequency))
        return 2;
    FillMemory(Data, MIB, 0xa7);
    Begin();
    Ok = GetVolumeInformationA(Root, NULL, 0, NULL, NULL, NULL, Fs, sizeof(Fs)) &&
         !_strnicmp(Fs, Argv[3], strlen(Argv[3]));
    if (!Ok && !strcmp(Mode, "lock") && !strcmp(Argv[3], "btrfs"))
    {
        DWORD Drives = GetLogicalDrives();

        for (Root[0] = 'E'; Root[0] <= 'Z'; Root[0]++)
        {
            if (!(Drives & (1UL << (Root[0] - 'A'))))
                continue;
            if (GetVolumeInformationA(Root, NULL, 0, NULL, NULL, NULL, Fs, sizeof(Fs)) &&
                !_stricmp(Fs, "btrfs"))
            {
                Ok = TRUE;
                break;
            }
        }
        DbgPrint("Live drive mask %lx, btrfs found %d\n", Drives, Ok);
    }
    Report("filesystem", Ok, 1);
    if (!Ok)
        return 1;
    if (!strcmp(Mode, "install"))
        return 0;
    if (strcmp(Mode, "lock"))
    {
        Directory[0] = Root[0];
        CreateDirectoryA(Directory, NULL);
        if (!SetCurrentDirectoryA(Directory))
            return 2;
    }
    Begin();
    if (!strcmp(Mode, "suite") || !strcmp(Mode, "profile"))
        Suite(!strcmp(Mode, "profile"));
    else if (!strcmp(Mode, "truncate"))
        TestResize();
    else if (!strcmp(Mode, "lock"))
        Report(Mode, Dismount(Root[0]), 1);
    else if (!strcmp(Mode, "shutdown"))
        Report(Mode, Files(512, 'w'), 512);
    else if (!strcmp(Mode, "verifyshutdown"))
        Report(Mode, Files(512, 'r'), 512);
    else if (!strcmp(Mode, "verifyflush"))
        Report(Mode, Page("durable", FALSE), 1);
    else if (!strcmp(Mode, "verifycut"))
        Report(Mode, Page("probe", TRUE) && Page("probe", FALSE) && DeleteFileA("probe"), 1);
    else if (!strcmp(Mode, "flush") || !strcmp(Mode, "cut"))
    {
        Ok = Transfer("durable", TRUE, 0, BLOCK, 1, !strcmp(Mode, "flush"));
        if (Ok)
        {
            DbgPrint("AUTOTEST: CUT\n");
            Sleep(INFINITE);
        }
        Report(Mode, FALSE, 1);
    }
    else
        return 2;
    fclose(Log);
    return Failed ? 1 : 0;
}
