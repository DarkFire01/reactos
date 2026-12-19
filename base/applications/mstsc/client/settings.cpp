#include "settings.h"

static WCHAR
Lower(
    _In_ WCHAR Ch)
{
    return Ch >= L'A' && Ch <= L'Z' ? Ch + (L'a' - L'A') : Ch;
}

static bool
Equal(
    _In_z_ PCWSTR Left,
    _In_z_ PCWSTR Right)
{
    while (*Left && Lower(*Left) == Lower(*Right))
    {
        ++Left;
        ++Right;
    }
    return !*Left && !*Right;
}

static bool
CopyText(
    _Out_writes_(Capacity) PWSTR Target,
    _In_ ULONG Capacity,
    _In_z_ PCWSTR Text)
{
    ULONG Index = 0;
    for (; Text[Index]; ++Index)
    {
        if (Index + 1 >= Capacity)
            return false;
        Target[Index] = Text[Index];
    }
    Target[Index] = 0;
    return Index != 0;
}

bool
Number(
    _In_z_ PCWSTR Text,
    _In_ ULONG Minimum,
    _In_ ULONG Maximum,
    _Out_ ULONG &Value)
{
    ULONG Result = 0;
    if (!*Text)
        return false;
    while (*Text)
    {
        ULONG Digit = *Text++ - L'0';
        if (Digit > 9 || Digit > Maximum || Result > (Maximum - Digit) / 10)
            return false;
        Result = Result * 10 + Digit;
    }
    if (Result < Minimum)
        return false;
    Value = Result;
    return true;
}

bool
Address(
    _Inout_ Settings &Data,
    _In_z_ PCWSTR Text)
{
    bool Bracket = *Text == L'[';
    PCWSTR Start = Bracket ? Text + 1 : Text;
    PCWSTR End = Start;
    PCWSTR Colon = NULL;
    ULONG Colons = 0;
    while (*End && *End != L']')
    {
        WCHAR Ch = *End;
        if (Ch <= L' ' || Ch == L'/' || Ch == L'\\' || Ch == L'@' || Ch == L'[' ||
            Ch == L'"' || Ch == L'?' || Ch == L'#' || Ch == L',' || Ch == L';')
        {
            return false;
        }
        if (Ch == L':')
        {
            Colon = End;
            ++Colons;
        }
        ++End;
    }
    PCWSTR Service = NULL;
    if (Bracket)
    {
        if (*End != L']' || Colons < 2 || (End[1] && End[1] != L':'))
            return false;
        if (End[1])
            Service = End + 2;
    }
    else if (*End)
    {
        return false;
    }
    else if (Colons == 1)
    {
        End = Colon;
        Service = End + 1;
    }
    if (End == Start || (SIZE_T)(End - Start) >= ARRAYSIZE(Data.Host))
        return false;
    if (Service && !Number(Service, 1, 65535, Data.Port))
        return false;
    ULONG Index = 0;
    while (Start < End)
        Data.Host[Index++] = *Start++;
    Data.Host[Index] = 0;
    return true;
}

DWORD
ParseCommand(
    _In_ int Count,
    _In_reads_(Count) WCHAR **Args,
    _Out_ Command &Options)
{
    Options = {};
    Settings &Override = Options.Overrides;
    for (int Index = 1; Index < Count; ++Index)
    {
        PCWSTR Arg = Args[Index];
        if (*Arg != L'/' && *Arg != L'-')
        {
            if (*Options.Path || !CopyText(Options.Path, ARRAYSIZE(Options.Path), Arg))
                return ERROR_INVALID_PARAMETER;
            continue;
        }
        ++Arg;
        if (Equal(Arg, L"?") || Equal(Arg, L"help"))
            Options.Help = true;
        else if (Equal(Arg, L"l"))
            Options.List = true;
        else if (Equal(Arg, L"edit"))
            Options.Edit = true;
        else if (Equal(Arg, L"public"))
            Options.Public = true;
        else if (Equal(Arg, L"admin") || Equal(Arg, L"console"))
            Override.Admin = true;
        else if (Equal(Arg, L"f") || Equal(Arg, L"fullscreen"))
            Override.Full = true;
        else if (Equal(Arg, L"span"))
            Override.Span = Override.Full = true;
        else if (Equal(Arg, L"prompt"))
            continue;
        else if (*Arg && Arg[1] == L':')
        {
            switch (Lower(*Arg))
            {
                case L'v':
                    if (*Override.Host || !Address(Override, Arg + 2))
                        return ERROR_INVALID_PARAMETER;
                    break;
                case L'w':
                    if (!Number(Arg + 2, 200, 8192, Override.Width))
                        return ERROR_INVALID_PARAMETER;
                    break;
                case L'h':
                    if (!Number(Arg + 2, 200, 8192, Override.Height))
                        return ERROR_INVALID_PARAMETER;
                    break;
                default:
                    return ERROR_NOT_SUPPORTED;
            }
        }
        else
        {
            return ERROR_NOT_SUPPORTED;
        }
    }
    if (Options.Edit && (!*Options.Path || Options.Public))
        return ERROR_INVALID_PARAMETER;
    return ERROR_SUCCESS;
}

void
Apply(
    _Inout_ Settings &Data,
    _In_ const Command &Options)
{
    const Settings &Override = Options.Overrides;
    if (*Override.Host)
    {
        CopyText(Data.Host, ARRAYSIZE(Data.Host), Override.Host);
        Data.Port = Override.Port ? Override.Port : 3389;
    }
    if (Override.Width)
        Data.Width = Override.Width;
    if (Override.Height)
        Data.Height = Override.Height;
    if (Override.Width || Override.Height)
        Data.Full = Data.Span = false;
    if (Override.Full)
    {
        Data.Full = true;
        Data.Span = Override.Span;
    }
    if (Override.Admin)
        Data.Admin = true;
}

static PWSTR
Trim(
    _Inout_z_ PWSTR Text)
{
    while (*Text == L' ' || *Text == L'\t')
        ++Text;
    PWSTR End = Text;
    while (*End)
        ++End;
    while (End != Text && (End[-1] == L' ' || End[-1] == L'\t'))
        End -= 1;
    *End = 0;
    return Text;
}

static DWORD
Record(
    _Inout_ Settings &Data,
    _Inout_z_ PWSTR Line)
{
    Line = Trim(Line);
    if (!*Line || *Line == L';' || *Line == L'#')
        return ERROR_SUCCESS;
    PWSTR Type = Line;
    while (*Type && *Type != L':')
        ++Type;
    if (!*Type || !Type[1] || Type[2] != L':')
        return ERROR_INVALID_DATA;
    *Type++ = 0;
    PCWSTR Key = Trim(Line);
    PCWSTR Value = Trim(Type + 2);
    WCHAR Kind = Lower(*Type);
    if (Kind != L'i' && Kind != L's' && Kind != L'b')
        return ERROR_INVALID_DATA;
    if (!*Key)
        return ERROR_INVALID_DATA;
    if (Kind == L'b')
    {
        ULONG Digits = 0;
        while (Value[Digits])
        {
            WCHAR Ch = Lower(Value[Digits]);
            if ((Ch < L'0' || Ch > L'9') && (Ch < L'a' || Ch > L'f'))
                return ERROR_INVALID_DATA;
            ++Digits;
        }
        if (Digits & 1)
            return ERROR_INVALID_DATA;
    }
    if (Equal(Key, L"full address"))
    {
        if (Kind != L's')
            return ERROR_INVALID_DATA;
        if (!*Value)
            *Data.Host = 0;
        else if (!Address(Data, Value))
            return ERROR_INVALID_DATA;
        return ERROR_SUCCESS;
    }
    if (Equal(Key, L"server port"))
        return Kind == L'i' && Number(Value, 1, 65535, Data.Port) ? 0 : ERROR_INVALID_DATA;
    if (Equal(Key, L"desktopwidth") || Equal(Key, L"desktopheight"))
    {
        ULONG &Dimension = Equal(Key, L"desktopwidth") ? Data.Width : Data.Height;
        return Kind == L'i' && Number(Value, 200, 8192, Dimension) ? 0 : ERROR_INVALID_DATA;
    }
    if (Equal(Key, L"session bpp"))
    {
        if (Kind != L'i' || !Number(Value, 8, 32, Data.Depth) ||
            (Data.Depth != 8 && Data.Depth != 15 && Data.Depth != 16 &&
             Data.Depth != 24 && Data.Depth != 32))
        {
            return ERROR_INVALID_DATA;
        }
        return ERROR_SUCCESS;
    }
    ULONG Flag;
    if (Equal(Key, L"authentication level"))
    {
        if (Kind != L'i' || !Number(Value, 0, 3, Flag))
            return ERROR_INVALID_DATA;
        if (Flag != 1 && Flag != 2)
            return ERROR_NOT_SUPPORTED;
        Data.RequireAuthentication = Flag == 1;
        return ERROR_SUCCESS;
    }
    if (Equal(Key, L"screen mode id"))
    {
        if (Kind != L'i' || !Number(Value, 1, 2, Flag))
            return ERROR_INVALID_DATA;
        Data.Full = Flag == 2;
        return ERROR_SUCCESS;
    }
    if (Equal(Key, L"administrative session") || Equal(Key, L"connect to console") ||
        Equal(Key, L"span monitors"))
    {
        if (Kind != L'i' || !Number(Value, 0, 1, Flag))
            return ERROR_INVALID_DATA;
        if (Equal(Key, L"span monitors"))
            Data.Span = Flag != 0;
        else
            Data.Admin = Flag != 0;
        return ERROR_SUCCESS;
    }
    if (Equal(Key, L"prompt for credentials") && Kind == L'i' && Equal(Value, L"1"))
        return ERROR_SUCCESS;
    if ((Equal(Key, L"gatewayhostname") || Equal(Key, L"loadbalanceinfo") ||
         Equal(Key, L"signature")) && *Value)
    {
        return ERROR_NOT_SUPPORTED;
    }
    if ((Equal(Key, L"remoteapplicationmode") || Equal(Key, L"use multimon") ||
         Equal(Key, L"restricted admin mode") || Equal(Key, L"redirected authentication")) &&
        !Equal(Value, L"0"))
    {
        return ERROR_NOT_SUPPORTED;
    }
    Data.Other = true;
    return ERROR_SUCCESS;
}

DWORD
ParseRecords(
    _Inout_ Settings &Data,
    _Inout_z_ PWSTR Text)
{
    Settings Parsed = Data;
    while (*Text)
    {
        PWSTR Line = Text;
        while (*Text && *Text != L'\r' && *Text != L'\n')
            ++Text;
        if (*Text)
            *Text++ = 0;
        DWORD Error = Record(Parsed, Line);
        if (Error)
            return Error;
    }
    if (Parsed.Span)
        Parsed.Full = true;
    Data = Parsed;
    return ERROR_SUCCESS;
}
