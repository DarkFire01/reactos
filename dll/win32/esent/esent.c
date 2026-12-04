/*
 * PROJECT:     ReactOS Extensible Storage Engine
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Engine entry points that work without a running instance
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <windef.h>
#include <winbase.h>
#include <winnls.h>

typedef long JET_ERR;
typedef ULONG_PTR JET_API_PTR;
typedef JET_API_PTR JET_INSTANCE;
typedef JET_API_PTR JET_SESID;
typedef unsigned long JET_GRBIT;

#define JET_API __stdcall

#define JET_errSuccess              0
#define JET_errInvalidParameter     (-1003)
#define JET_errBufferTooSmall       (-1038)
#define JET_errInvalidSesid         (-1104)

/* How a system parameter is read back */
typedef enum _ESENT_PARAM_KIND
{
    EsentIllegal,
    EsentInteger,
    EsentDword,
    EsentString,
    EsentIgnored,
    EsentPrintFunction,
    EsentErrorString,
    EsentUnicodeIndex
} ESENT_PARAM_KIND;

typedef struct _ESENT_PARAM
{
    ESENT_PARAM_KIND Kind;
    ULONG_PTR Value;
    PCWSTR String;
} ESENT_PARAM;

/* Engine defaults, indexed by parameter id, as seen before any instance runs */
static const ESENT_PARAM EsentParams[] =
{
    /*   0 */ { EsentString, 0, L".\\" },
    /*   1 */ { EsentString, 0, L"tmp.edb" },
    /*   2 */ { EsentString, 0, L".\\" },
    /*   3 */ { EsentString, 0, L"edb" },
    /*   4 */ { EsentString, 0, L"" },
    /*   5 */ { EsentInteger, 0x10, NULL },
    /*   6 */ { EsentInteger, 0x12C, NULL },
    /*   7 */ { EsentInteger, 0x0, NULL },
    /*   8 */ { EsentInteger, 0x400, NULL },
    /*   9 */ { EsentInteger, 0x40, NULL },
    /*  10 */ { EsentInteger, 0x14, NULL },
    /*  11 */ { EsentInteger, 0x1400, NULL },
    /*  12 */ { EsentInteger, 0x7E, NULL },
    /*  13 */ { EsentInteger, 0x0, NULL },
    /*  14 */ { EsentInteger, 0x400, NULL },
    /*  15 */ { EsentInteger, 0x3, NULL },
    /*  16 */ { EsentDword, 0, NULL },
    /*  17 */ { EsentInteger, 0x0, NULL },
    /*  18 */ { EsentInteger, 0x100, NULL },
    /*  19 */ { EsentInteger, 0x0, NULL },
    /*  20 */ { EsentInteger, 0x8, NULL },
    /*  21 */ { EsentInteger, (ULONG_PTR)-1, NULL },
    /*  22 */ { EsentInteger, 0x100, NULL },
    /*  23 */ { EsentInteger, 0x77359400, NULL },
    /*  24 */ { EsentInteger, 0x1400000, NULL },
    /*  25 */ { EsentInteger, 0x1F400, NULL },
    /*  26 */ { EsentInteger, 0x186A0, NULL },
    /*  27 */ { EsentInteger, 0x2, NULL },
    /*  28 */ { EsentInteger, 0x64, NULL },
    /*  29 */ { EsentInteger, 0x0, NULL },
    /*  30 */ { EsentInteger, 0x400, NULL },
    /*  31 */ { EsentInteger, 0x1312D00, NULL },
    /*  32 */ { EsentInteger, 0x2625A00, NULL },
    /*  33 */ { EsentString, 0, L"" },
    /*  34 */ { EsentString, 0, L"on" },
    /*  35 */ { EsentInteger, 0xFFFF, NULL },
    /*  36 */ { EsentInteger, 0x40, NULL },
    /*  37 */ { EsentPrintFunction, 0, NULL },
    /*  38 */ { EsentIllegal, 0, NULL },
    /*  39 */ { EsentInteger, 0x0, NULL },
    /*  40 */ { EsentInteger, 0x0, NULL },
    /*  41 */ { EsentInteger, 0x0, NULL },
    /*  42 */ { EsentInteger, 0x1, NULL },
    /*  43 */ { EsentInteger, 0x1, NULL },
    /*  44 */ { EsentInteger, 0x1, NULL },
    /*  45 */ { EsentInteger, 0x1, NULL },
    /*  46 */ { EsentInteger, 0x1, NULL },
    /*  47 */ { EsentInteger, 0x0, NULL },
    /*  48 */ { EsentInteger, 0x0, NULL },
    /*  49 */ { EsentString, 0, L"" },
    /*  50 */ { EsentInteger, 0x0, NULL },
    /*  51 */ { EsentInteger, 0x64, NULL },
    /*  52 */ { EsentInteger, 0x0, NULL },
    /*  53 */ { EsentInteger, 0x2710, NULL },
    /*  54 */ { EsentInteger, 0x1, NULL },
    /*  55 */ { EsentInteger, 0x0, NULL },
    /*  56 */ { EsentInteger, 0x0, NULL },
    /*  57 */ { EsentInteger, 0x0, NULL },
    /*  58 */ { EsentInteger, 0x8, NULL },
    /*  59 */ { EsentInteger, 0x0, NULL },
    /*  60 */ { EsentInteger, 0x1, NULL },
    /*  61 */ { EsentString, 0, L"" },
    /*  62 */ { EsentInteger, 0x0, NULL },
    /*  63 */ { EsentInteger, 0x3A, NULL },
    /*  64 */ { EsentInteger, 0x1000, NULL },
    /*  65 */ { EsentInteger, 0x0, NULL },
    /*  66 */ { EsentInteger, 0x10, NULL },
    /*  67 */ { EsentInteger, 0x8, NULL },
    /*  68 */ { EsentInteger, 0x0, NULL },
    /*  69 */ { EsentInteger, 0x1, NULL },
    /*  70 */ { EsentErrorString, 0, NULL },
    /*  71 */ { EsentInteger, 0x0, NULL },
    /*  72 */ { EsentUnicodeIndex, 0, NULL },
    /*  73 */ { EsentInteger, 0x0, NULL },
    /*  74 */ { EsentInteger, 0x1, NULL },
    /*  75 */ { EsentInteger, 0x0, NULL },
    /*  76 */ { EsentInteger, 0x0, NULL },
    /*  77 */ { EsentInteger, 0x0, NULL },
    /*  78 */ { EsentInteger, 0x1, NULL },
    /*  79 */ { EsentIllegal, 0, NULL },
    /*  80 */ { EsentInteger, 0x2A300, NULL },
    /*  81 */ { EsentInteger, 0x40, NULL },
    /*  82 */ { EsentInteger, 0x11170, NULL },
    /*  83 */ { EsentInteger, 0x1, NULL },
    /*  84 */ { EsentInteger, 0x0, NULL },
    /*  85 */ { EsentInteger, 0x2, NULL },
    /*  86 */ { EsentInteger, 0x28, NULL },
    /*  87 */ { EsentInteger, 0xBB8, NULL },
    /*  88 */ { EsentInteger, 0x14, NULL },
    /*  89 */ { EsentInteger, 0x55, NULL },
    /*  90 */ { EsentInteger, 0x0, NULL },
    /*  91 */ { EsentInteger, 0xA8C0, NULL },
    /*  92 */ { EsentInteger, 0x3E8, NULL },
    /*  93 */ { EsentInteger, 0x0, NULL },
    /*  94 */ { EsentInteger, 0x64, NULL },
    /*  95 */ { EsentInteger, 0x96, NULL },
    /*  96 */ { EsentInteger, 0x93A80, NULL },
    /*  97 */ { EsentInteger, 0xE10, NULL },
    /*  98 */ { EsentInteger, 0x4, NULL },
    /*  99 */ { EsentInteger, 0x0, NULL },
    /* 100 */ { EsentInteger, 0x0, NULL },
    /* 101 */ { EsentInteger, 0x40000, NULL },
    /* 102 */ { EsentInteger, 0x0, NULL },
    /* 103 */ { EsentInteger, 0x7, NULL },
    /* 104 */ { EsentInteger, 0x10, NULL },
    /* 105 */ { EsentInteger, 0x4, NULL },
    /* 106 */ { EsentInteger, 0x0, NULL },
    /* 107 */ { EsentInteger, 0x0, NULL },
    /* 108 */ { EsentInteger, 0x0, NULL },
    /* 109 */ { EsentInteger, 0x0, NULL },
    /* 110 */ { EsentInteger, 0x3, NULL },
    /* 111 */ { EsentInteger, 0xA, NULL },
    /* 112 */ { EsentInteger, 0x7FFF, NULL },
    /* 113 */ { EsentString, 0, L"" },
    /* 114 */ { EsentInteger, 0x0, NULL },
    /* 115 */ { EsentInteger, 0x1, NULL },
    /* 116 */ { EsentInteger, 0x1, NULL },
    /* 117 */ { EsentInteger, 0x1, NULL },
    /* 118 */ { EsentInteger, 0x0, NULL },
    /* 119 */ { EsentInteger, 0x0, NULL },
    /* 120 */ { EsentInteger, 0x500, NULL },
    /* 121 */ { EsentIgnored, 0, NULL },
    /* 122 */ { EsentIgnored, 0, NULL },
    /* 123 */ { EsentIgnored, 0, NULL },
    /* 124 */ { EsentInteger, 0x100000, NULL },
    /* 125 */ { EsentInteger, 0x40, NULL },
    /* 126 */ { EsentInteger, 0x0, NULL },
    /* 127 */ { EsentInteger, 0x0, NULL },
    /* 128 */ { EsentInteger, 0x8000, NULL },
    /* 129 */ { EsentInteger, 0x1, NULL },
    /* 130 */ { EsentInteger, 0x1, NULL },
    /* 131 */ { EsentInteger, 0x13, NULL },
    /* 132 */ { EsentInteger, 0x1, NULL },
    /* 133 */ { EsentInteger, 0x0, NULL },
    /* 134 */ { EsentInteger, 0x3E8, NULL },
    /* 135 */ { EsentInteger, 0x1, NULL },
    /* 136 */ { EsentInteger, 0x3, NULL },
    /* 137 */ { EsentString, 0, L"TableClass1" },
    /* 138 */ { EsentString, 0, L"TableClass2" },
    /* 139 */ { EsentString, 0, L"TableClass3" },
    /* 140 */ { EsentString, 0, L"TableClass4" },
    /* 141 */ { EsentString, 0, L"TableClass5" },
    /* 142 */ { EsentString, 0, L"TableClass6" },
    /* 143 */ { EsentString, 0, L"TableClass7" },
    /* 144 */ { EsentString, 0, L"TableClass8" },
    /* 145 */ { EsentString, 0, L"TableClass9" },
    /* 146 */ { EsentString, 0, L"TableClass10" },
    /* 147 */ { EsentString, 0, L"TableClass11" },
    /* 148 */ { EsentString, 0, L"TableClass12" },
    /* 149 */ { EsentString, 0, L"TableClass13" },
    /* 150 */ { EsentString, 0, L"TableClass14" },
    /* 151 */ { EsentString, 0, L"TableClass15" },
    /* 152 */ { EsentInteger, 0x0, NULL },
    /* 153 */ { EsentInteger, 0x0, NULL },
    /* 154 */ { EsentInteger, 0x10000, NULL },
    /* 155 */ { EsentInteger, 0x0, NULL },
    /* 156 */ { EsentInteger, 0x0, NULL },
    /* 157 */ { EsentInteger, 0x0, NULL },
    /* 158 */ { EsentInteger, 0x0, NULL },
    /* 159 */ { EsentInteger, 0x0, NULL },
    /* 160 */ { EsentInteger, 0x1, NULL },
    /* 161 */ { EsentInteger, 0xA, NULL },
    /* 162 */ { EsentInteger, 0x64, NULL },
    /* 163 */ { EsentInteger, 0xFAE, NULL },
    /* 164 */ { EsentInteger, 0x80000, NULL },
    /* 165 */ { EsentInteger, 0x80000, NULL },
    /* 166 */ { EsentInteger, 0x80000, NULL },
    /* 167 */ { EsentInteger, 0x80000, NULL },
    /* 168 */ { EsentInteger, 0x0, NULL },
    /* 169 */ { EsentInteger, 0x0, NULL },
    /* 170 */ { EsentInteger, 0x14, NULL },
    /* 171 */ { EsentInteger, 0x15180, NULL },
    /* 172 */ { EsentInteger, 0x93A80, NULL },
    /* 173 */ { EsentInteger, 0x0, NULL },
    /* 174 */ { EsentInteger, 0x0, NULL },
    /* 175 */ { EsentInteger, 0x0, NULL },
    /* 176 */ { EsentInteger, 0x12C, NULL },
    /* 177 */ { EsentInteger, 0x64, NULL },
    /* 178 */ { EsentInteger, 0x64, NULL },
    /* 179 */ { EsentInteger, 0x8, NULL },
    /* 180 */ { EsentInteger, 0x0, NULL },
    /* 181 */ { EsentInteger, 0x7530, NULL },
    /* 182 */ { EsentInteger, 0x1, NULL },
    /* 183 */ { EsentInteger, 0x400, NULL },
    /* 184 */ { EsentInteger, 0x0, NULL },
    /* 185 */ { EsentInteger, 0x1, NULL },
    /* 186 */ { EsentString, 0, L"" },
    /* 187 */ { EsentInteger, 0x0, NULL },
    /* 188 */ { EsentInteger, 0x1, NULL },
    /* 189 */ { EsentString, 0, L"" },
    /* 190 */ { EsentInteger, 0x800000, NULL },
    /* 191 */ { EsentInteger, 0x0, NULL },
    /* 192 */ { EsentInteger, 0x0, NULL },
    /* 193 */ { EsentInteger, 0x5, NULL },
    /* 194 */ { EsentInteger, 0x2594, NULL },
    /* 195 */ { EsentInteger, 0x0, NULL },
    /* 196 */ { EsentString, 0, L"TableClass16" },
    /* 197 */ { EsentString, 0, L"TableClass17" },
    /* 198 */ { EsentString, 0, L"TableClass18" },
    /* 199 */ { EsentString, 0, L"TableClass19" },
    /* 200 */ { EsentString, 0, L"TableClass20" },
    /* 201 */ { EsentString, 0, L"TableClass21" },
    /* 202 */ { EsentString, 0, L"TableClass22" },
    /* 203 */ { EsentString, 0, L"TableClass23" },
    /* 204 */ { EsentString, 0, L"TableClass24" },
    /* 205 */ { EsentString, 0, L"TableClass25" },
    /* 206 */ { EsentString, 0, L"TableClass26" },
    /* 207 */ { EsentString, 0, L"TableClass27" },
    /* 208 */ { EsentString, 0, L"TableClass28" },
    /* 209 */ { EsentString, 0, L"TableClass29" },
    /* 210 */ { EsentString, 0, L"TableClass30" },
    /* 211 */ { EsentString, 0, L"TableClass31" },
    /* 212 */ { EsentInteger, 0x0, NULL },
    /* 213 */ { EsentInteger, 0xFD4, NULL },
    /* 214 */ { EsentInteger, 0x1, NULL },
    /* 215 */ { EsentInteger, 0x0, NULL },
    /* 216 */ { EsentString, 0, L".\\" },
    /* 217 */ { EsentInteger, 0x64, NULL },
    /* 218 */ { EsentInteger, 0x0, NULL },
    /* 219 */ { EsentInteger, 0x3E8, NULL },
    /* 220 */ { EsentInteger, 0x0, NULL },
    /* 221 */ { EsentIllegal, 0, NULL },
    /* 222 */ { EsentInteger, 0x1, NULL },
    /* 223 */ { EsentInteger, 0x0, NULL },
    /* 224 */ { EsentInteger, 0x0, NULL },
    /* 225 */ { EsentInteger, 0x0, NULL },
    /* 226 */ { EsentInteger, 0x1, NULL },
    /* 227 */ { EsentInteger, 0x0, NULL },
    /* 228 */ { EsentInteger, 0x0, NULL },
    /* 229 */ { EsentInteger, 0x64, NULL },
    /* 230 */ { EsentInteger, 0x12C, NULL },
    /* 231 */ { EsentInteger, 0x1, NULL },
    /* 232 */ { EsentIllegal, 0, NULL },
};

/* Text the engine gives for an error it has no description of */
static const WCHAR EsentUnknownError[] = L"Unknown Error, Unknown Error";

static
VOID
__cdecl
EsentDefaultPrint(
    _In_ const char *Text)
{
    UNREFERENCED_PARAMETER(Text);
}

/* Copies a string into a byte counted buffer, truncating like the engine does */
static
JET_ERR
EsentCopyString(
    _Out_writes_bytes_(BufferSize) PWSTR Buffer,
    _In_ ULONG BufferSize,
    _In_ PCWSTR String)
{
    SIZE_T Capacity = BufferSize / sizeof(WCHAR);
    SIZE_T Length = lstrlenW(String);

    if (!Capacity)
        return JET_errInvalidParameter;

    if (Length < Capacity)
    {
        CopyMemory(Buffer, String, (Length + 1) * sizeof(WCHAR));
        return JET_errSuccess;
    }

    CopyMemory(Buffer, String, (Capacity - 1) * sizeof(WCHAR));
    Buffer[Capacity - 1] = UNICODE_NULL;
    return JET_errBufferTooSmall;
}

/**
 * @brief Reads a system parameter.
 *
 * No instance can be started here, so every call reads the global defaults.
 */
JET_ERR
JET_API
JetGetSystemParameterW(
    _In_ JET_INSTANCE Instance,
    _In_opt_ JET_SESID Sesid,
    _In_ unsigned long ParamId,
    _Inout_opt_ JET_API_PTR *Param,
    _Out_writes_bytes_opt_(BufferSize) PWSTR Buffer,
    _In_ unsigned long BufferSize)
{
    const ESENT_PARAM *Entry;
    PULONG Index;

    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Sesid);

    if (ParamId >= ARRAYSIZE(EsentParams))
        return JET_errInvalidParameter;

    Entry = &EsentParams[ParamId];
    switch (Entry->Kind)
    {
        case EsentInteger:
            if (!Param)
                return JET_errInvalidParameter;
            *Param = Entry->Value;
            return JET_errSuccess;

        case EsentDword:
            if (!Param)
                return JET_errInvalidParameter;
            *(PULONG)Param = (ULONG)Entry->Value;
            return JET_errSuccess;

        case EsentPrintFunction:
            if (!Param)
                return JET_errInvalidParameter;
            *Param = (JET_API_PTR)EsentDefaultPrint;
            return JET_errSuccess;

        case EsentString:
            if (!Buffer || !BufferSize)
                return JET_errInvalidParameter;
            return EsentCopyString(Buffer, BufferSize, Entry->String);

        case EsentErrorString:
            /* The error to describe comes in through Param */
            if (!Param || !Buffer || !BufferSize)
                return JET_errInvalidParameter;
            return EsentCopyString(Buffer, BufferSize, EsentUnknownError);

        case EsentUnicodeIndex:
            if (!Param)
                return JET_errInvalidParameter;
            if (BufferSize < 2 * sizeof(ULONG))
                return JET_errBufferTooSmall;
            Index = (PULONG)Param;
            Index[0] = MAKELCID(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), SORT_DEFAULT);
            Index[1] = LCMAP_SORTKEY | NORM_IGNORECASE | NORM_IGNOREKANATYPE | NORM_IGNOREWIDTH;
            return JET_errSuccess;

        case EsentIgnored:
            return JET_errSuccess;

        case EsentIllegal:
        default:
            return JET_errInvalidParameter;
    }
}

/**
 * @brief Detaches a database from a session.
 *
 * Sessions are never handed out here, so no session handle is valid.
 */
JET_ERR
JET_API
JetDetachDatabase2W(
    _In_ JET_SESID Sesid,
    _In_opt_ PCWSTR FileName,
    _In_ JET_GRBIT Flags)
{
    UNREFERENCED_PARAMETER(Sesid);
    UNREFERENCED_PARAMETER(FileName);
    UNREFERENCED_PARAMETER(Flags);

    return JET_errInvalidSesid;
}
