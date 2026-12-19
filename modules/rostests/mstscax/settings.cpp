#include "settings.h"
#include <stdio.h>

#define CHECK(Expression) do { if (!(Expression)) return __LINE__; } while (0)

extern "C" __declspec(dllexport) int SettingsTests()
{
    Settings Data = {{}, 3389, 1024, 768, 32};
    WCHAR Records[] = L"full address:s:[2001:db8::5]:3391\r\nDesktopWidth:i:1280\n"
                      L"desktopheight:i:720\rscreen mode id:i:2\r\nsession bpp:i:16\r\n"
                      L"opaque:b:0102\r\nadministrative session:i:1\r\n";
    CHECK(!ParseRecords(Data, Records));
    CHECK(Data.Host[0] == L'2' && Data.Host[10] == L'5' && Data.Port == 3391);
    CHECK(Data.Width == 1280 && Data.Height == 720 && Data.Depth == 16);
    CHECK(Data.Full && Data.Other && Data.Admin);
    WCHAR Strict[] = L"authentication level:i:1";
    WCHAR Warn[] = L"authentication level:i:2";
    WCHAR InvalidLevel[] = L"authentication level:i:4";
    CHECK(!ParseRecords(Data, Strict) && Data.RequireAuthentication);
    CHECK(ParseRecords(Data, InvalidLevel) == ERROR_INVALID_DATA && Data.RequireAuthentication);
    CHECK(!ParseRecords(Data, Warn) && !Data.RequireAuthentication);
    WCHAR Bad[] = L"desktopwidth:i:800\nserver port:i:65536\n";
    CHECK(ParseRecords(Data, Bad) == ERROR_INVALID_DATA && Data.Width == 1280);
    WCHAR Remote[] = L"remoteapplicationmode:i:1";
    CHECK(ParseRecords(Data, Remote) == ERROR_NOT_SUPPORTED);
    WCHAR Broken[] = L"opaque:b:001";
    CHECK(ParseRecords(Data, Broken) == ERROR_INVALID_DATA);
    WCHAR Wrong[] = L"session bpp:s:32";
    CHECK(ParseRecords(Data, Wrong) == ERROR_INVALID_DATA);
    WCHAR Flags[] = L"span monitors:i:0\nscreen mode id:i:1\nserver port:i:3389";
    CHECK(!ParseRecords(Data, Flags) && !Data.Full && Data.Port == 3389);
    CHECK(!Address(Data, L"server:0"));
    CHECK(!Address(Data, L"server:4294967297"));
    CHECK(!Address(Data, L"server:11x"));
    CHECK(!Address(Data, L"server\r\nport"));
    CHECK(!Address(Data, L"[::1"));
    CHECK(Address(Data, L"::1") && Data.Port == 3389);

    WCHAR Program[] = L"mstsc";
    WCHAR Target[] = L"/V:example.test:3399";
    WCHAR Width[] = L"/w:1600";
    WCHAR Height[] = L"/H:900";
    WCHAR Path[] = L"C:\\Connection Files\\Test.rdp";
    WCHAR Edit[] = L"/edit";
    WCHAR Public[] = L"/public";
    WCHAR Span[] = L"/span";
    WCHAR Unsupported[] = L"/remoteGuard";
    WCHAR BadWidth[] = L"/w:199";
    WCHAR *Args[] = {Program, Target, Width, Height, Edit, Path};
    Command Options;
    CHECK(!ParseCommand(ARRAYSIZE(Args), Args, Options) && Options.Edit);
    Apply(Data, Options);
    CHECK(Data.Port == 3399 && Data.Host[0] == L'e' && Data.Width == 1600 && Data.Height == 900);
    CHECK(!Data.Full && Options.Path[0] == L'C');
    Args[5] = Public;
    CHECK(ParseCommand(ARRAYSIZE(Args), Args, Options) == ERROR_INVALID_PARAMETER);
    Args[4] = Span;
    CHECK(!ParseCommand(ARRAYSIZE(Args), Args, Options) && Options.Public);
    Apply(Data, Options);
    CHECK(Data.Full && Data.Span);
    Args[1] = Unsupported;
    CHECK(ParseCommand(2, Args, Options) == ERROR_NOT_SUPPORTED);
    Args[1] = BadWidth;
    CHECK(ParseCommand(2, Args, Options) == ERROR_INVALID_PARAMETER);
    return 0;
}

extern "C" __declspec(dllexport) int FileTests()
{
    WCHAR Folder[MAX_PATH], Path[MAX_PATH];
    DWORD Count = GetTempPathW(ARRAYSIZE(Folder), Folder);
    CHECK(Count && Count < ARRAYSIZE(Folder));
    CHECK(GetTempFileNameW(Folder, L"rdt", 0, Path));
    Settings Source = {L"2001:db8::1", 3399, 1600, 900, 24, true, false, true};
    Settings Loaded = {};
    Source.RequireAuthentication = true;
    DWORD Error = SaveSettings(Path, Source);
    if (!Error)
        Error = LoadSettings(Path, Loaded);
    CHECK(DeleteFileW(Path));
    CHECK(!Error);
    CHECK(Loaded.Width == Source.Width && Loaded.Height == Source.Height);
    CHECK(Loaded.Admin && Loaded.Full && Loaded.Depth == Source.Depth && !Loaded.Other);
    CHECK(Loaded.RequireAuthentication);
    CHECK(Loaded.Port == Source.Port && Loaded.Host[10] == L'1');
    return 0;
}

int wmain()
{
    int Line = SettingsTests();
    if (!Line)
        Line = FileTests();
    printf("mstsc_settings line %d\n", Line);
    return Line;
}
