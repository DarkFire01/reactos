/*
 * PROJECT:     ReactOS Management Infrastructure API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Result mapping and CIM error instances
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"
#include "resource.h"

/* GLOBALS ********************************************************************/

typedef struct _MIP_CODE_MAP
{
    ULONG Code;
    UCHAR Value;
} MIP_CODE_MAP;

typedef struct _MIP_CODE_RANGE
{
    ULONG First;
    ULONG Last;
    UCHAR Category;
} MIP_CODE_RANGE;

static const MIP_CODE_MAP MipWbemResults[] =
{
    { 0x80041002, MI_RESULT_NOT_FOUND },
    { 0x80041003, MI_RESULT_ACCESS_DENIED },
    { 0x80041005, MI_RESULT_TYPE_MISMATCH },
    { 0x80041006, MI_RESULT_SERVER_LIMITS_EXCEEDED },
    { 0x80041007, MI_RESULT_INVALID_ENUMERATION_CONTEXT },
    { 0x80041008, MI_RESULT_INVALID_PARAMETER },
    { 0x8004100C, MI_RESULT_NOT_SUPPORTED },
    { 0x8004100D, MI_RESULT_INVALID_SUPERCLASS },
    { 0x8004100E, MI_RESULT_INVALID_NAMESPACE },
    { 0x80041010, MI_RESULT_INVALID_CLASS },
    { 0x80041017, MI_RESULT_INVALID_QUERY },
    { 0x80041018, MI_RESULT_QUERY_LANGUAGE_NOT_SUPPORTED },
    { 0x80041019, MI_RESULT_ALREADY_EXISTS },
    { 0x80041025, MI_RESULT_CLASS_HAS_CHILDREN },
    { 0x80041026, MI_RESULT_CLASS_HAS_INSTANCES },
    { 0x80041027, MI_RESULT_FILTERED_ENUMERATION_NOT_SUPPORTED },
    { 0x8004102E, MI_RESULT_METHOD_NOT_FOUND },
    { 0x80041031, MI_RESULT_NO_SUCH_PROPERTY },
    { 0x80041033, MI_RESULT_SERVER_IS_SHUTTING_DOWN },
    { 0x80041055, MI_RESULT_METHOD_NOT_AVAILABLE },
};

static const MIP_CODE_MAP MipWin32Results[] =
{
    { ERROR_FILE_NOT_FOUND, MI_RESULT_NOT_FOUND },
    { ERROR_PATH_NOT_FOUND, MI_RESULT_NOT_FOUND },
    { ERROR_ACCESS_DENIED, MI_RESULT_ACCESS_DENIED },
    { ERROR_INVALID_HANDLE, MI_RESULT_INVALID_PARAMETER },
    { ERROR_NOT_ENOUGH_MEMORY, MI_RESULT_SERVER_LIMITS_EXCEEDED },
    { ERROR_INVALID_DATA, MI_RESULT_INVALID_PARAMETER },
    { ERROR_NOT_SUPPORTED, MI_RESULT_NOT_SUPPORTED },
    { ERROR_INVALID_PARAMETER, MI_RESULT_INVALID_PARAMETER },
    { ERROR_INSUFFICIENT_BUFFER, MI_RESULT_INVALID_PARAMETER },
    { ERROR_PROC_NOT_FOUND, MI_RESULT_NOT_FOUND },
    { ERROR_BAD_PATHNAME, MI_RESULT_INVALID_PARAMETER },
    { ERROR_ALREADY_EXISTS, MI_RESULT_ALREADY_EXISTS },
    { ERROR_NO_DATA, MI_RESULT_NOT_FOUND },
    { 0x278, MI_RESULT_NOT_FOUND },
    { 0x2BA, MI_RESULT_ALREADY_EXISTS },
    { ERROR_SERVICE_DOES_NOT_EXIST, MI_RESULT_NOT_FOUND },
    { ERROR_NOT_FOUND, MI_RESULT_NOT_FOUND },
    { 0x525, MI_RESULT_NOT_FOUND },
    { 0x527, MI_RESULT_NOT_FOUND },
    { 0x232B, MI_RESULT_NOT_FOUND },
    { 0x251D, MI_RESULT_NOT_FOUND },
};

/* Category for each MI_Result, indexed by result */
static const UCHAR MipResultCategories[] =
{
    0, 0, 18, 10, 5, 10, 13, 11, 10, 10, 10, 20, 10, 9, 11, 5,
    10, 10, 0, 0, 10, 10, 5, 14, 2, 11, 11, 19, 21
};

/* Win32 and WinRM codes, everything outside these ranges is unspecified */
static const MIP_CODE_RANGE MipWin32Categories[] =
{
    { 0x2, 0x3, 13 },
    { 0x5, 0x5, 18 },
    { 0x6, 0x6, 6 },
    { 0x8, 0x8, 21 },
    { 0xD, 0xD, 6 },
    { 0x32, 0x32, 7 },
    { 0x40, 0x40, 21 },
    { 0x57, 0x57, 5 },
    { 0x7A, 0x7A, 21 },
    { 0x7F, 0x7F, 13 },
    { 0xA1, 0xA1, 6 },
    { 0xB7, 0xB7, 20 },
    { 0xE8, 0xE8, 13 },
    { 0xEA, 0xEA, 20 },
    { 0x102, 0x102, 15 },
    { 0x10A, 0x10A, 7 },
    { 0x1E7, 0x1E7, 6 },
    { 0x22A, 0x22A, 15 },
    { 0x278, 0x278, 13 },
    { 0x2BA, 0x2BA, 20 },
    { 0x3EB, 0x3EB, 7 },
    { 0x3F4, 0x3F4, 22 },
    { 0x3F5, 0x3F5, 7 },
    { 0x420, 0x420, 19 },
    { 0x422, 0x422, 21 },
    { 0x424, 0x424, 13 },
    { 0x425, 0x425, 19 },
    { 0x426, 0x426, 21 },
    { 0x435, 0x435, 21 },
    { 0x490, 0x490, 13 },
    { 0x4C7, 0x4C7, 14 },
    { 0x525, 0x525, 13 },
    { 0x527, 0x527, 13 },
    { 0x52E, 0x52E, 28 },
    { 0x5B4, 0x5B4, 15 },
    { 0x64A, 0x64A, 8 },
    { 0x232A, 0x232A, 14 },
    { 0x232B, 0x232B, 13 },
    { 0x251D, 0x251D, 13 },
    { 0x2550, 0x2550, 6 },
    { 0x80338000, 0x80338000, 13 },
    { 0x80338001, 0x80338001, 7 },
    { 0x80338002, 0x80338002, 5 },
    { 0x80338005, 0x80338005, 10 },
    { 0x80338006, 0x80338006, 26 },
    { 0x80338008, 0x80338009, 14 },
    { 0x8033800B, 0x8033800B, 14 },
    { 0x8033800D, 0x80338011, 26 },
    { 0x80338012, 0x80338012, 27 },
    { 0x80338013, 0x80338013, 7 },
    { 0x80338014, 0x80338014, 26 },
    { 0x80338015, 0x80338015, 6 },
    { 0x80338016, 0x80338016, 5 },
    { 0x80338018, 0x80338019, 11 },
    { 0x8033801A, 0x8033801A, 5 },
    { 0x8033801B, 0x8033801B, 26 },
    { 0x8033801C, 0x8033801C, 15 },
    { 0x8033801E, 0x8033801E, 11 },
    { 0x8033801F, 0x8033801F, 26 },
    { 0x80338020, 0x80338024, 11 },
    { 0x80338025, 0x80338027, 26 },
    { 0x80338029, 0x80338029, 15 },
    { 0x8033802C, 0x8033802C, 11 },
    { 0x8033802D, 0x8033802D, 29 },
    { 0x8033802F, 0x80338032, 26 },
    { 0x80338033, 0x80338033, 20 },
    { 0x80338034, 0x80338034, 14 },
    { 0x80338035, 0x80338035, 29 },
    { 0x80338038, 0x80338038, 6 },
    { 0x80338039, 0x8033803B, 5 },
    { 0x8033803D, 0x8033803D, 5 },
    { 0x8033803F, 0x8033803F, 30 },
    { 0x80338041, 0x80338041, 26 },
    { 0x80338042, 0x80338042, 11 },
    { 0x80338043, 0x80338043, 17 },
    { 0x80338047, 0x8033804B, 29 },
    { 0x8033804C, 0x8033804C, 11 },
    { 0x8033804D, 0x8033804D, 29 },
    { 0x8033804E, 0x8033804F, 11 },
    { 0x80338050, 0x80338050, 6 },
    { 0x80338051, 0x80338051, 11 },
    { 0x80338052, 0x80338053, 5 },
    { 0x80338054, 0x80338057, 6 },
    { 0x80338058, 0x80338058, 26 },
    { 0x80338059, 0x8033805D, 6 },
    { 0x8033805E, 0x8033805F, 26 },
    { 0x80338064, 0x80338073, 11 },
    { 0x80338074, 0x80338075, 27 },
    { 0x80338076, 0x80338077, 11 },
    { 0x8033807A, 0x8033807A, 16 },
    { 0x8033807B, 0x8033807B, 13 },
    { 0x8033807C, 0x8033807C, 5 },
    { 0x8033807D, 0x8033807D, 13 },
    { 0x8033807E, 0x8033807E, 5 },
    { 0x8033807F, 0x8033807F, 29 },
    { 0x80338081, 0x80338081, 26 },
    { 0x80338082, 0x80338082, 13 },
    { 0x80338086, 0x80338087, 11 },
    { 0x80338088, 0x80338088, 10 },
    { 0x80338089, 0x80338089, 6 },
    { 0x8033808A, 0x8033808A, 1 },
    { 0x8033808B, 0x8033808E, 26 },
    { 0x8033808F, 0x8033808F, 27 },
    { 0x80338090, 0x80338090, 11 },
    { 0x80338091, 0x80338094, 5 },
    { 0x80338095, 0x80338095, 27 },
    { 0x80338096, 0x80338097, 26 },
    { 0x80338098, 0x80338098, 5 },
    { 0x80338099, 0x80338099, 14 },
    { 0x8033809A, 0x8033809A, 1 },
    { 0x8033809B, 0x8033809C, 14 },
    { 0x8033809D, 0x8033809D, 28 },
    { 0x8033809E, 0x8033809E, 14 },
    { 0x8033809F, 0x8033809F, 5 },
    { 0x803380A0, 0x803380A5, 26 },
    { 0x803380A6, 0x803380A6, 11 },
    { 0x803380A7, 0x803380A7, 29 },
    { 0x803380A8, 0x803380A8, 26 },
    { 0x803380AA, 0x803380DD, 5 },
    { 0x803380DE, 0x803380E4, 31 },
    { 0x803380E5, 0x803380E7, 5 },
    { 0x803380E8, 0x803380E8, 10 },
    { 0x803380E9, 0x803380EC, 5 },
    { 0x803380ED, 0x803380ED, 6 },
    { 0x803380EE, 0x803380EE, 5 },
    { 0x803380EF, 0x803380F9, 26 },
    { 0x803380FA, 0x803380FB, 5 },
    { 0x803380FE, 0x803380FE, 26 },
    { 0x803380FF, 0x803380FF, 11 },
    { 0x80338100, 0x80338100, 29 },
    { 0x80338101, 0x80338102, 11 },
    { 0x80338103, 0x80338103, 22 },
    { 0x80338104, 0x80338106, 18 },
    { 0x80338107, 0x80338109, 5 },
    { 0x8033810A, 0x8033810A, 22 },
    { 0x8033810C, 0x8033810C, 28 },
    { 0x8033810D, 0x8033810D, 5 },
    { 0x8033810E, 0x8033810E, 28 },
    { 0x8033810F, 0x80338110, 27 },
    { 0x80338111, 0x80338111, 29 },
    { 0x80338112, 0x80338112, 19 },
    { 0x80338113, 0x80338113, 27 },
    { 0x80338114, 0x80338114, 26 },
    { 0x80338115, 0x80338115, 5 },
    { 0x80338116, 0x80338117, 31 },
    { 0x80338118, 0x80338118, 5 },
    { 0x80338119, 0x8033811C, 26 },
    { 0x8033811D, 0x8033811D, 11 },
    { 0x8033811E, 0x80338121, 5 },
    { 0x80338122, 0x80338122, 16 },
    { 0x80338123, 0x80338125, 5 },
    { 0x80338126, 0x80338126, 27 },
    { 0x80338128, 0x80338128, 26 },
    { 0x80338129, 0x80338136, 5 },
    { 0x80338137, 0x80338138, 11 },
    { 0x8033813A, 0x8033813B, 6 },
    { 0x8033813C, 0x8033813C, 28 },
    { 0x8033813D, 0x8033813E, 27 },
    { 0x8033813F, 0x8033813F, 6 },
    { 0x80338140, 0x80338140, 7 },
    { 0x80338143, 0x80338143, 26 },
    { 0x80338144, 0x80338150, 5 },
    { 0x80338151, 0x80338151, 11 },
    { 0x80338153, 0x80338153, 29 },
    { 0x80338154, 0x80338157, 6 },
    { 0x80338158, 0x8033815A, 5 },
    { 0x8033815C, 0x8033815C, 5 },
    { 0x8033815D, 0x8033815D, 11 },
    { 0x8033815E, 0x8033815E, 29 },
    { 0x8033815F, 0x80338167, 5 },
    { 0x80338168, 0x80338168, 26 },
    { 0x80338169, 0x80338169, 31 },
    { 0x8033816A, 0x8033816A, 29 },
    { 0x8033816B, 0x8033816C, 5 },
    { 0x8033816F, 0x8033816F, 5 },
    { 0x80338170, 0x80338171, 26 },
    { 0x80338172, 0x80338172, 5 },
    { 0x80338173, 0x80338173, 26 },
    { 0x80338174, 0x80338181, 5 },
    { 0x80338182, 0x80338182, 7 },
    { 0x80338183, 0x80338183, 26 },
    { 0x80338184, 0x80338184, 5 },
    { 0x80338185, 0x80338185, 26 },
    { 0x80338186, 0x8033818E, 5 },
    { 0x8033818F, 0x8033818F, 26 },
    { 0x80338190, 0x80338190, 10 },
    { 0x80338191, 0x80338191, 5 },
    { 0x80338192, 0x80338193, 10 },
    { 0x80338194, 0x80338198, 5 },
    { 0x8033819A, 0x803381A1, 5 },
    { 0x803381A2, 0x803381A4, 31 },
    { 0x803381A5, 0x803381A8, 30 },
    { 0x803381A9, 0x803381A9, 28 },
    { 0x803381AA, 0x803381AA, 7 },
    { 0x803381AB, 0x803381AB, 30 },
    { 0x803381AC, 0x803381AC, 31 },
    { 0x803381AD, 0x803381B4, 5 },
    { 0x803381B5, 0x803381B5, 26 },
    { 0x803381B6, 0x803381B6, 29 },
    { 0x803381B7, 0x803381B7, 26 },
    { 0x803381B8, 0x803381B8, 10 },
    { 0x803381B9, 0x803381BB, 27 },
    { 0x803381BC, 0x803381BD, 31 },
    { 0x803381BE, 0x803381C3, 5 },
    { 0x803381C4, 0x803381C4, 27 },
    { 0x803381C5, 0x803381C5, 11 },
    { 0x803381C6, 0x803381C6, 26 },
    { 0x803381C7, 0x803381CA, 5 },
    { 0x803381CB, 0x803381CB, 26 },
    { 0x803381CC, 0x803381CC, 14 },
    { 0x803381CD, 0x803381CD, 7 },
    { 0x803381CE, 0x803381CE, 14 },
    { 0x803381CF, 0x803381D0, 7 },
    { 0x803381D1, 0x803381D1, 3 },
    { 0x803381D2, 0x803381D2, 5 },
    { 0x803381D3, 0x803381D3, 7 },
    { 0x803381D4, 0x803381D5, 13 },
    { 0x803381D6, 0x803381D7, 20 },
    { 0x803381D8, 0x803381D8, 7 },
    { 0x803381D9, 0x803381DB, 5 },
    { 0x803381DC, 0x803381DC, 15 },
    { 0x803381DD, 0x803381DD, 31 },
    { 0x803381DE, 0x803381DE, 21 },
    { 0x803381DF, 0x803381E1, 10 },
    { 0x803381E2, 0x803381E2, 26 },
    { 0x803381E3, 0x803381E3, 31 },
    { 0x803381E4, 0x803381EA, 30 },
    { 0x803381EB, 0x803381EB, 29 },
    { 0x803381EC, 0x803381EC, 6 },
    { 0x803381ED, 0x803381ED, 27 },
    { 0x803381EE, 0x803381EE, 29 },
    { 0x803381EF, 0x803381EF, 6 },
    { 0x803381F0, 0x803381F0, 28 },
    { 0x803381F1, 0x803381F1, 11 },
    { 0x803381F2, 0x803381F2, 5 },
    { 0x803381F3, 0x803381F3, 11 },
    { 0x803381F4, 0x803381F6, 5 },
    { 0x803381F7, 0x803381F7, 26 },
    { 0x803381F8, 0x803381F8, 5 },
    { 0x803381F9, 0x803381F9, 11 },
    { 0x803381FA, 0x803381FA, 7 },
};

/* MSFT_WmiError schema */

static const MI_Uint16 MipErrorSourceFormatDefault = 0;

#define MIP_ERROR_PROPERTY(Name, Type, Flags, Origin, Value) \
    { Flags, 0, Name, NULL, 0, Type, NULL, 0, 0, Origin, Origin, Value }

static const MI_PropertyDecl MipCimErrorProperties[] =
{
    MIP_ERROR_PROPERTY(L"ErrorType", MI_UINT16, MI_FLAG_PROPERTY, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"OtherErrorType", MI_STRING, MI_FLAG_PROPERTY, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"OwningEntity", MI_STRING, MI_FLAG_PROPERTY, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"MessageID", MI_STRING, MI_FLAG_PROPERTY | MI_FLAG_REQUIRED, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"Message", MI_STRING, MI_FLAG_PROPERTY, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"MessageArguments", MI_STRINGA, MI_FLAG_PROPERTY, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"PerceivedSeverity", MI_UINT16, MI_FLAG_PROPERTY, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"ProbableCause", MI_UINT16, MI_FLAG_PROPERTY, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"ProbableCauseDescription", MI_STRING, MI_FLAG_PROPERTY, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"RecommendedActions", MI_STRINGA, MI_FLAG_PROPERTY, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"ErrorSource", MI_STRING, MI_FLAG_PROPERTY, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"ErrorSourceFormat", MI_UINT16, MI_FLAG_PROPERTY, L"CIM_Error", &MipErrorSourceFormatDefault),
    MIP_ERROR_PROPERTY(L"OtherErrorSourceFormat", MI_STRING, MI_FLAG_PROPERTY, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"CIMStatusCode", MI_UINT32, MI_FLAG_PROPERTY, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"CIMStatusCodeDescription", MI_STRING, MI_FLAG_PROPERTY, L"CIM_Error", NULL),
    MIP_ERROR_PROPERTY(L"error_Code", MI_UINT32, MI_FLAG_PROPERTY | MI_FLAG_REQUIRED, L"MSFT_WmiError", NULL),
    MIP_ERROR_PROPERTY(L"error_Category", MI_UINT16, MI_FLAG_PROPERTY, L"MSFT_WmiError", NULL),
    MIP_ERROR_PROPERTY(L"error_Type", MI_STRING, MI_FLAG_PROPERTY, L"MSFT_WmiError", NULL),
    MIP_ERROR_PROPERTY(L"error_WindowsErrorMessage", MI_STRING, MI_FLAG_PROPERTY, L"MSFT_WmiError", NULL),
};

#define MIP_CIM_ERROR_BASE_COUNT 15

static PMIP_CLASSDECL MipWmiErrorDecl;

/* FUNCTIONS ******************************************************************/

static
UCHAR
MipLookupCode(
    _In_reads_(Count) const MIP_CODE_MAP *Map,
    _In_ ULONG Count,
    _In_ ULONG Code,
    _In_ UCHAR Default)
{
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (Map[Index].Code == Code)
            return Map[Index].Value;
    }

    return Default;
}

MI_Result
MipResultFromHresult(
    _In_ HRESULT Status)
{
    if (Status == 0x40004)
        return MI_RESULT_FAILED;
    if (Status >= 0)
        return MI_RESULT_OK;

    return (MI_Result)MipLookupCode(MipWbemResults, ARRAYSIZE(MipWbemResults), (ULONG)Status, MI_RESULT_FAILED);
}

static
MI_Result
MipResultFromWin32(
    _In_ ULONG Error)
{
    return (MI_Result)MipLookupCode(MipWin32Results, ARRAYSIZE(MipWin32Results), Error, MI_RESULT_FAILED);
}

static
MI_ErrorCategory
MipCategoryFromResult(
    _In_ ULONG Result)
{
    if (Result >= ARRAYSIZE(MipResultCategories))
        return MI_ERRORCATEGORY_NOT_SPECIFIED;

    return (MI_ErrorCategory)MipResultCategories[Result];
}

static
MI_ErrorCategory
MipCategoryFromWin32(
    _In_ ULONG Error)
{
    ULONG Low = 0;
    ULONG High = ARRAYSIZE(MipWin32Categories);
    ULONG Middle;

    while (Low < High)
    {
        Middle = (Low + High) / 2;
        if (Error < MipWin32Categories[Middle].First)
            High = Middle;
        else if (Error > MipWin32Categories[Middle].Last)
            Low = Middle + 1;
        else
            return (MI_ErrorCategory)MipWin32Categories[Middle].Category;
    }

    return MI_ERRORCATEGORY_NOT_SPECIFIED;
}

MI_ErrorCategory
MI_CALL
MipMapErrorToCategory(
    _In_opt_z_ MI_Char *ErrorType,
    _In_ MI_Uint32 Error)
{
    ULONG Facility;

    if (!ErrorType)
        return MI_ERRORCATEGORY_NOT_SPECIFIED;

    if (!_wcsicmp(ErrorType, MI_RESULT_TYPE_MI))
        return MipCategoryFromResult(Error);

    if (!_wcsicmp(ErrorType, MI_RESULT_TYPE_WIN32))
        return MipCategoryFromWin32(Error);

    if (_wcsicmp(ErrorType, MI_RESULT_TYPE_HRESULT))
        return MI_ERRORCATEGORY_NOT_SPECIFIED;

    Facility = (Error >> 16) & 0x1FFF;
    if (Facility == FACILITY_ITF)
        return MipCategoryFromResult(MipResultFromHresult((HRESULT)Error));
    if (Facility == FACILITY_WIN32)
        return MipCategoryFromWin32(Error & 0xFFFF);

    return MipCategoryFromWin32(Error);
}

static
PWSTR
MipLoadOwnString(
    _In_ UINT Id)
{
    HRSRC Block;
    HGLOBAL Loaded;
    PCWSTR Entry;
    PWSTR Text;
    UINT Index;
    ULONG Length;

    /* String tables hold 16 counted strings per resource block */
    Block = FindResourceW(MipModule, MAKEINTRESOURCEW((Id >> 4) + 1), (LPCWSTR)RT_STRING);
    if (!Block)
        return NULL;

    Loaded = LoadResource(MipModule, Block);
    Entry = Loaded ? LockResource(Loaded) : NULL;
    if (!Entry)
        return NULL;

    for (Index = 0; Index < (Id & 0xF); Index++)
        Entry += *Entry + 1;

    Length = *Entry;
    if (!Length)
        return NULL;

    Text = LocalAlloc(LPTR, (Length + 1) * sizeof(WCHAR));
    if (Text)
        CopyMemory(Text, Entry + 1, Length * sizeof(WCHAR));
    return Text;
}

static
PWSTR
MipFormatFromModule(
    _In_z_ PCWSTR ModuleName,
    _In_ ULONG Code)
{
    HMODULE Module;
    BOOLEAN Loaded = FALSE;
    PWSTR Text = NULL;

    Module = GetModuleHandleW(ModuleName);
    if (!Module)
    {
        Module = LoadLibraryExW(ModuleName, NULL, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        Loaded = (Module != NULL);
    }

    if (Module)
    {
        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE |
                       FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_MAX_WIDTH_MASK,
                       Module, Code, 0, (PWSTR)&Text, 1, NULL);
        if (Loaded)
            FreeLibrary(Module);
    }

    return Text;
}

static
BOOLEAN
MipFacilityListed(
    _In_reads_bytes_(Size) PCWSTR List,
    _In_ ULONG Size,
    _In_ ULONG Facility)
{
    PCWSTR End = List + Size / sizeof(WCHAR);

    while (List < End && *List)
    {
        if ((ULONG)_wtoi(List) == Facility)
            return TRUE;
        List += wcslen(List) + 1;
    }

    return FALSE;
}

/* Walks the registered error resource modules that claim the facility */
static
PWSTR
MipSearchErrorResources(
    _In_ ULONG Code,
    _Out_ PBOOLEAN Tried)
{
    static const WCHAR KeyPath[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Management Infrastructure\\ErrorResources";
    WCHAR Name[MAX_PATH];
    WCHAR Facilities[256];
    ULONG Facility = (Code >> 16) & 0x1FFF;
    ULONG Index;
    DWORD NameLength;
    DWORD Size;
    HKEY Root;
    HKEY Sub;
    LONG Status;
    PWSTR Text = NULL;

    *Tried = FALSE;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, KEY_READ, &Root) != ERROR_SUCCESS)
        return NULL;

    for (Index = 0; !Text; Index++)
    {
        NameLength = ARRAYSIZE(Name);
        Status = RegEnumKeyExW(Root, Index, Name, &NameLength, NULL, NULL, NULL, NULL);
        if (Status == ERROR_NO_MORE_ITEMS)
            break;
        if (Status != ERROR_SUCCESS)
            continue;

        if (RegOpenKeyExW(Root, Name, 0, KEY_READ, &Sub) != ERROR_SUCCESS)
            continue;

        Size = sizeof(Facilities) - sizeof(WCHAR);
        ZeroMemory(Facilities, sizeof(Facilities));
        Status = RegQueryValueExW(Sub, L"FACILITIES", NULL, NULL, (PBYTE)Facilities, &Size);
        RegCloseKey(Sub);

        if (Status == ERROR_SUCCESS && !MipFacilityListed(Facilities, Size, Facility))
            continue;
        if (Status != ERROR_SUCCESS && Status != ERROR_FILE_NOT_FOUND)
            continue;

        *Tried = TRUE;
        Text = MipFormatFromModule(Name, Code);
    }

    RegCloseKey(Root);
    return Text;
}

static
PMIP_CLASSDECL
MipGetWmiErrorDecl(VOID)
{
    MI_ClassDecl CimError = { 0 };
    MI_ClassDecl WmiError = { 0 };
    const MI_PropertyDecl *Pointers[ARRAYSIZE(MipCimErrorProperties)];
    PMIP_CLASSDECL Decl;
    ULONG Index;

    if (MipWmiErrorDecl)
        return MipWmiErrorDecl;

    for (Index = 0; Index < ARRAYSIZE(MipCimErrorProperties); Index++)
        Pointers[Index] = &MipCimErrorProperties[Index];

    CimError.flags = MI_FLAG_CLASS | MI_FLAG_INDICATION;
    CimError.name = L"CIM_Error";
    CimError.properties = Pointers;
    CimError.numProperties = MIP_CIM_ERROR_BASE_COUNT;

    WmiError.flags = MI_FLAG_CLASS | MI_FLAG_INDICATION;
    WmiError.name = L"MSFT_WmiError";
    WmiError.properties = Pointers;
    WmiError.numProperties = ARRAYSIZE(MipCimErrorProperties);
    WmiError.superClass = L"CIM_Error";
    WmiError.superClassDecl = &CimError;

    Decl = MipDeclClone(&WmiError);
    if (!Decl)
        return NULL;

    /* Fill in the feature codes the static table leaves at zero */
    for (Index = 0; Index < Decl->Decl.numProperties; Index++)
        ((MI_PropertyDecl *)Decl->Decl.properties[Index])->code = MipFeatureCode(Decl->Decl.properties[Index]->name);
    Decl->Decl.code = MipFeatureCode(Decl->Decl.name);
    Decl->Parent->Decl.code = MipFeatureCode(Decl->Parent->Decl.name);
    for (Index = 0; Index < Decl->Parent->Decl.numProperties; Index++)
        ((MI_PropertyDecl *)Decl->Parent->Decl.properties[Index])->code = MipFeatureCode(Decl->Parent->Decl.properties[Index]->name);

    if (InterlockedCompareExchangePointer((PVOID *)&MipWmiErrorDecl, Decl, NULL) != NULL)
        MipDeclRelease(Decl);

    return MipWmiErrorDecl;
}

static
MI_Result
MipSetErrorString(
    _Inout_ MI_Instance *Instance,
    _In_z_ PCWSTR Name,
    _In_z_ PCWSTR Text)
{
    MI_Value Value;

    Value.string = (MI_Char *)Text;
    return Instance->ft->SetElement(Instance, Name, &Value, MI_STRING, 0);
}

static
MI_Result
MipSetErrorNumber(
    _Inout_ MI_Instance *Instance,
    _In_z_ PCWSTR Name,
    _In_ MI_Type Type,
    _In_ MI_Uint32 Number)
{
    MI_Value Value;

    ZeroMemory(&Value, sizeof(Value));
    if (Type == MI_UINT16)
        Value.uint16 = (MI_Uint16)Number;
    else
        Value.uint32 = Number;

    return Instance->ft->SetElement(Instance, Name, &Value, Type, 0);
}

static
MI_Result
MipFillCimError(
    _Inout_ MI_Instance *Instance,
    _In_ MI_Uint32 Error,
    _In_opt_z_ PCWSTR ErrorType,
    _In_opt_z_ PCWSTR ErrorMessage)
{
    WCHAR Label[MAX_PATH] = L"";
    WCHAR MessageId[MAX_PATH];
    PWSTR Text = NULL;
    MI_Uint32 CimStatus = 0;
    BOOLEAN Tried;
    MI_Result Result = MI_RESULT_OK;

    if (ErrorType && !_wcsicmp(ErrorType, MI_RESULT_TYPE_MI))
    {
        Text = MipLoadOwnString(IDS_MI_RESULT_BASE + Error);
        StringCchCopyW(Label, ARRAYSIZE(Label), L"MI RESULT");
        CimStatus = Error;
    }
    else if (ErrorType && !_wcsicmp(ErrorType, MI_RESULT_TYPE_HRESULT))
    {
        Text = MipSearchErrorResources(Error, &Tried);
        if (Text)
        {
            CimStatus = (((Error >> 16) & 0x1FFF) == FACILITY_ITF) ? MipResultFromHresult((HRESULT)Error) :
                                                                     MipResultFromWin32(Error);
        }
        else if (((Error >> 16) & 0x1FFF) == FACILITY_ITF &&
                 (Text = MipLoadOwnString(IDS_WBEM_ERROR_BASE + (Error & 0xFFF))) != NULL)
        {
            CimStatus = MipResultFromHresult((HRESULT)Error);
        }
        else if (Tried)
        {
            CimStatus = MipResultFromWin32(((Error >> 16) & 0x1FFF) == FACILITY_WIN32 ? (Error & 0xFFFF) : Error);
        }

        StringCchCopyW(Label, ARRAYSIZE(Label), L"HRESULT");
        if (!Text)
        {
            FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                           FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_MAX_WIDTH_MASK,
                           NULL, Error, 0, (PWSTR)&Text, 1, NULL);
        }
    }
    else if (ErrorType && !_wcsicmp(ErrorType, MI_RESULT_TYPE_WIN32))
    {
        if (!FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                            FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_MAX_WIDTH_MASK,
                            NULL, Error, 0, (PWSTR)&Text, 1, NULL) || !Text)
        {
            return MipResultFromWin32(GetLastError());
        }

        StringCchCopyW(Label, ARRAYSIZE(Label), L"Windows System Error");
        CimStatus = MipResultFromWin32(Error);
    }
    else if (ErrorType)
    {
        if (FAILED(StringCchCopyW(Label, ARRAYSIZE(Label), ErrorType)))
            return MI_RESULT_FAILED;
    }

    if (Text)
        Result = MipSetErrorString(Instance, L"error_WindowsErrorMessage", Text);

    if (Result == MI_RESULT_OK && (ErrorMessage || Text))
        Result = MipSetErrorString(Instance, L"Message", ErrorMessage ? ErrorMessage : Text);

    if (Result == MI_RESULT_OK)
    {
        StringCchPrintfW(MessageId, ARRAYSIZE(MessageId),
                         (ErrorType && !_wcsicmp(ErrorType, MI_RESULT_TYPE_HRESULT)) ? L"%s 0x%x" : L"%s %d",
                         Label, Error);
        Result = MipSetErrorString(Instance, L"MessageID", MessageId);
    }

    if (Result == MI_RESULT_OK)
        Result = MipSetErrorNumber(Instance, L"error_Category", MI_UINT16, MipMapErrorToCategory((MI_Char *)ErrorType, Error));

    if (Result == MI_RESULT_OK)
        Result = MipSetErrorNumber(Instance, L"error_Code", MI_UINT32, Error);

    if (Result == MI_RESULT_OK && ErrorType)
        Result = MipSetErrorString(Instance, L"error_Type", ErrorType);

    if (Result == MI_RESULT_OK)
        Result = MipSetErrorNumber(Instance, L"CIMStatusCode", MI_UINT32, CimStatus ? CimStatus : MI_RESULT_FAILED);

    if (Text)
        LocalFree(Text);

    return Result;
}

MI_Result
MI_CALL
MipCimErrorFromErrorCode(
    _In_ MI_Uint32 Error,
    _In_opt_z_ const MI_Char *ErrorType,
    _In_opt_z_ const MI_Char *ErrorMessage,
    _Outptr_ MI_Instance **CimError)
{
    PMIP_CLASSDECL Decl;
    MI_Result Result;

    if (!CimError)
        return MI_RESULT_INVALID_PARAMETER;

    *CimError = NULL;

    Decl = MipGetWmiErrorDecl();
    if (!Decl)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    Result = MipInstanceCreate(Decl, FALSE, NULL, NULL, CimError);
    if (Result != MI_RESULT_OK)
        return Result;

    Result = MipFillCimError(*CimError, Error, ErrorType, ErrorMessage);
    if (Result != MI_RESULT_OK)
    {
        MipInstanceDelete(*CimError);
        *CimError = NULL;
    }

    return Result;
}

static
MI_Result
MI_CALL
MipUtilCimErrorFromErrorCode(
    _In_ MI_Uint32 Error,
    _In_z_ const MI_Char *ErrorType,
    _In_z_ const MI_Char *ErrorMessage,
    _Outptr_ MI_Instance **CimError)
{
    return MipCimErrorFromErrorCode(Error, ErrorType, ErrorMessage, CimError);
}

static
MI_ErrorCategory
MI_CALL
MipUtilMapErrorToCategory(
    _In_z_ MI_Char *ErrorType,
    _In_ MI_Uint32 Error)
{
    return MipMapErrorToCategory(ErrorType, Error);
}

VOID
MipErrorCleanup(VOID)
{
    MipDeclRelease(InterlockedExchangePointer((PVOID *)&MipWmiErrorDecl, NULL));
}

const MI_UtilitiesFT MipUtilitiesFT =
{
    MipUtilMapErrorToCategory,
    MipUtilCimErrorFromErrorCode
};
