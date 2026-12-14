/*
 * PROJECT:     ReactOS Management Infrastructure API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Destination, operation and subscription delivery options
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"
#include <ntsecapi.h>

/* TYPES **********************************************************************/

typedef enum _MIP_OPTION_KIND
{
    MipOptionNumber,
    MipOptionString,
    MipOptionDatetime,
    MipOptionInterval,
    MipOptionCredentials,
    MipOptionCustom,
    MipOptionChannels
} MIP_OPTION_KIND;

typedef struct _MIP_CHANNEL
{
    struct _MIP_CHANNEL *Next;
    MI_Uint32 Value;
} MIP_CHANNEL, *PMIP_CHANNEL;

typedef struct _MIP_OPTION
{
    struct _MIP_OPTION *Next;
    PWSTR Name;
    MIP_OPTION_KIND Kind;
    union
    {
        MI_Uint32 Number;
        PWSTR String;
        MI_Datetime Datetime;
        MI_Interval Interval;
        PMIP_CHANNEL Channels;
        struct
        {
            MI_Type Type;
            MI_Value Value;
            MI_Boolean MustComply;
        } Custom;
        struct
        {
            PWSTR AuthenticationType;
            PWSTR Domain;
            PWSTR UserName;
            PUCHAR Password;
            ULONG PasswordSize;
        } Credentials;
    } u;
} MIP_OPTION, *PMIP_OPTION;

typedef struct _MIP_OPTIONS
{
    LONG RefCount;
    PMIP_OPTION Head;
} MIP_OPTIONS, *PMIP_OPTIONS;

static const WCHAR MipChannelOption[] = L"__MI_OPERATIONOPTIONS_CHANNEL";
static const WCHAR MipDataLocaleOption[] = L"__MI_DESTINATIONOPTIONS_DATA_LOCALE";
static const WCHAR MipUiLocaleOption[] = L"__MI_DESTINATIONOPTIONS_UI_LOCALE";
static const WCHAR MipMaskedPassword[] = L"******";

#define MIP_OPTIONS_OF(Handle) ((PMIP_OPTIONS)(Handle)->reserved2)

/* CONTAINER ******************************************************************/

static
PMIP_OPTIONS
MipOptionsCreate(VOID)
{
    PMIP_OPTIONS Options = MipAlloc(sizeof(*Options));

    if (Options)
        Options->RefCount = 1;
    return Options;
}

static
VOID
MipOptionFree(
    _In_ PMIP_OPTION Option)
{
    PMIP_CHANNEL Channel;

    switch (Option->Kind)
    {
        case MipOptionString:
            MipFree(Option->u.String);
            break;

        case MipOptionChannels:
            while ((Channel = Option->u.Channels))
            {
                Option->u.Channels = Channel->Next;
                MipFree(Channel);
            }
            break;

        case MipOptionCustom:
            MipValueFree(&Option->u.Custom.Value, Option->u.Custom.Type);
            break;

        case MipOptionCredentials:
            MipFree(Option->u.Credentials.AuthenticationType);
            MipFree(Option->u.Credentials.Domain);
            MipFree(Option->u.Credentials.UserName);
            if (Option->u.Credentials.Password)
            {
                SecureZeroMemory(Option->u.Credentials.Password, Option->u.Credentials.PasswordSize);
                MipFree(Option->u.Credentials.Password);
            }
            break;

        default:
            break;
    }

    MipFree(Option->Name);
    MipFree(Option);
}

static
VOID
MipOptionsRelease(
    _In_opt_ PMIP_OPTIONS Options)
{
    PMIP_OPTION Option;

    if (!Options || InterlockedDecrement(&Options->RefCount))
        return;

    while ((Option = Options->Head))
    {
        Options->Head = Option->Next;
        MipOptionFree(Option);
    }

    MipFree(Options);
}

static
PMIP_OPTION
MipOptionsFind(
    _In_ PMIP_OPTIONS Options,
    _In_z_ PCWSTR Name)
{
    PMIP_OPTION Option;

    for (Option = Options->Head; Option; Option = Option->Next)
    {
        if (!wcscmp(Option->Name, Name))
            return Option;
    }

    return NULL;
}

static
PMIP_OPTION
MipOptionsFindAt(
    _In_ PMIP_OPTIONS Options,
    _In_ MI_Uint32 Index,
    _In_ BOOLEAN Credentials)
{
    PMIP_OPTION Option;

    for (Option = Options->Head; Option; Option = Option->Next)
    {
        if ((Option->Kind == MipOptionCredentials) != Credentials)
            continue;
        if (!Index--)
            return Option;
    }

    return NULL;
}

static
MI_Uint32
MipOptionsCount(
    _In_ PMIP_OPTIONS Options,
    _In_ BOOLEAN Credentials)
{
    PMIP_OPTION Option;
    MI_Uint32 Count = 0;

    for (Option = Options->Head; Option; Option = Option->Next)
    {
        if ((Option->Kind == MipOptionCredentials) == Credentials)
            Count++;
    }

    return Count;
}

static
PMIP_OPTION
MipOptionsAdd(
    _In_ PMIP_OPTIONS Options,
    _In_z_ PCWSTR Name,
    _In_ MIP_OPTION_KIND Kind)
{
    PMIP_OPTION Option = MipAlloc(sizeof(*Option));

    if (!Option)
        return NULL;

    Option->Name = MipStrDup(Name);
    if (!Option->Name)
    {
        MipFree(Option);
        return NULL;
    }

    Option->Kind = Kind;
    return Option;
}

static
VOID
MipOptionsLink(
    _In_ PMIP_OPTIONS Options,
    _In_ PMIP_OPTION Option)
{
    Option->Next = Options->Head;
    Options->Head = Option;
}

static
MI_Result
MipOptionsSetString(
    _In_ PMIP_OPTIONS Options,
    _In_z_ PCWSTR Name,
    _In_z_ PCWSTR Value)
{
    PMIP_OPTION Option = MipOptionsFind(Options, Name);
    PWSTR Copy;

    if (Option)
    {
        if (Option->Kind != MipOptionString)
            return MI_RESULT_FAILED;
        if (!wcscmp(Option->u.String, Value))
            return MI_RESULT_OK;

        Copy = MipStrDup(Value);
        if (!Copy)
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;

        MipFree(Option->u.String);
        Option->u.String = Copy;
        return MI_RESULT_OK;
    }

    Option = MipOptionsAdd(Options, Name, MipOptionString);
    if (!Option)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    Option->u.String = MipStrDup(Value);
    if (!Option->u.String)
    {
        MipOptionFree(Option);
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    MipOptionsLink(Options, Option);
    return MI_RESULT_OK;
}

static
MI_Result
MipOptionsSetNumber(
    _In_ PMIP_OPTIONS Options,
    _In_z_ PCWSTR Name,
    _In_ MI_Uint32 Value,
    _In_ MI_Uint32 Flags)
{
    PMIP_OPTION Option = MipOptionsFind(Options, Name);
    PMIP_CHANNEL *Link;
    PMIP_CHANNEL Channel;

    if (Option && Option->Kind == MipOptionNumber)
    {
        Option->u.Number = Value;
        return MI_RESULT_OK;
    }

    if (Option && Option->Kind == MipOptionChannels)
    {
        /* Flag 0 enables a channel, flag 1 disables it */
        if (Flags > 1)
            return MI_RESULT_FAILED;

        for (Link = &Option->u.Channels; *Link; Link = &(*Link)->Next)
        {
            if ((*Link)->Value != Value)
                continue;

            if (Flags == 1)
            {
                Channel = *Link;
                *Link = Channel->Next;
                MipFree(Channel);
            }
            return MI_RESULT_OK;
        }

        if (Flags == 1)
            return MI_RESULT_INVALID_PARAMETER;

        Channel = MipAlloc(sizeof(*Channel));
        if (!Channel)
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;

        Channel->Value = Value;
        *Link = Channel;
        return MI_RESULT_OK;
    }

    if (Option || Flags == 1)
        return MI_RESULT_FAILED;

    if (!wcscmp(Name, MipChannelOption))
    {
        Option = MipOptionsAdd(Options, Name, MipOptionChannels);
        if (!Option)
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;

        Option->u.Channels = MipAlloc(sizeof(MIP_CHANNEL));
        if (!Option->u.Channels)
        {
            MipOptionFree(Option);
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;
        }
        Option->u.Channels->Value = Value;
    }
    else
    {
        Option = MipOptionsAdd(Options, Name, MipOptionNumber);
        if (!Option)
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;
        Option->u.Number = Value;
    }

    MipOptionsLink(Options, Option);
    return MI_RESULT_OK;
}

static
MI_Result
MipOptionsSetTime(
    _In_ PMIP_OPTIONS Options,
    _In_z_ PCWSTR Name,
    _In_ MIP_OPTION_KIND Kind,
    _In_ const VOID *Value)
{
    PMIP_OPTION Option = MipOptionsFind(Options, Name);

    if (Option && Option->Kind != Kind)
        return MI_RESULT_FAILED;

    if (!Option)
    {
        Option = MipOptionsAdd(Options, Name, Kind);
        if (!Option)
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;
        MipOptionsLink(Options, Option);
    }

    if (Kind == MipOptionInterval)
        Option->u.Interval = *(const MI_Interval *)Value;
    else
        Option->u.Datetime = *(const MI_Datetime *)Value;

    return MI_RESULT_OK;
}

static
MI_Result
MipOptionsSetCustom(
    _In_ PMIP_OPTIONS Options,
    _In_z_ PCWSTR Name,
    _In_ MI_Type Type,
    _In_ const MI_Value *Value,
    _In_ MI_Boolean MustComply)
{
    PMIP_OPTION Option = MipOptionsFind(Options, Name);
    MI_Value Copy;
    MI_Result Result;

    if (Option)
    {
        if (Option->Kind != MipOptionCustom || Option->u.Custom.Type != Type)
            return MI_RESULT_FAILED;

        Result = MipValueCopy(&Copy, Value, Type);
        if (Result != MI_RESULT_OK)
            return Result;

        MipValueFree(&Option->u.Custom.Value, Type);
        Option->u.Custom.Value = Copy;
        return MI_RESULT_OK;
    }

    Option = MipOptionsAdd(Options, Name, MipOptionCustom);
    if (!Option)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    Option->u.Custom.Type = Type;
    Option->u.Custom.MustComply = MustComply;

    Result = MipValueCopy(&Option->u.Custom.Value, Value, Type);
    if (Result != MI_RESULT_OK)
    {
        Option->Kind = MipOptionNumber;
        MipOptionFree(Option);
        return Result;
    }

    MipOptionsLink(Options, Option);
    return MI_RESULT_OK;
}

static
MI_Result
MipOptionsAddCredentials(
    _In_ PMIP_OPTIONS Options,
    _In_z_ PCWSTR Name,
    _In_ const MI_UserCredentials *Credentials)
{
    const MI_UsernamePasswordCreds *Creds = &Credentials->credentials.usernamePassword;
    PMIP_OPTION Option;
    SIZE_T Length;

    if (MipOptionsFind(Options, Name))
        return MI_RESULT_FAILED;

    Option = MipOptionsAdd(Options, Name, MipOptionCredentials);
    if (!Option)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    Option->u.Credentials.AuthenticationType = MipStrDup(Credentials->authenticationType);
    Option->u.Credentials.Domain = MipStrDup(Creds->domain);
    Option->u.Credentials.UserName = MipStrDup(Creds->username);

    if (!Option->u.Credentials.AuthenticationType ||
        (Creds->domain && !Option->u.Credentials.Domain) ||
        (Creds->username && !Option->u.Credentials.UserName))
    {
        MipOptionFree(Option);
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    if (Creds->username && Creds->password)
    {
        /* Whole encryption blocks, always one past the terminator */
        Length = (wcslen(Creds->password) + 1) * sizeof(WCHAR);
        Option->u.Credentials.PasswordSize = (ULONG)((Length & ~(SIZE_T)0xF) + 0x10);
        Option->u.Credentials.Password = MipAlloc(Option->u.Credentials.PasswordSize);
        if (!Option->u.Credentials.Password)
        {
            MipOptionFree(Option);
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;
        }

        CopyMemory(Option->u.Credentials.Password, Creds->password, Length);
        if (RtlEncryptMemory(Option->u.Credentials.Password, Option->u.Credentials.PasswordSize, 0) < 0)
        {
            MipOptionFree(Option);
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;
        }
    }

    MipOptionsLink(Options, Option);
    return MI_RESULT_OK;
}

static
MI_Result
MipOptionValue(
    _In_ PMIP_OPTION Option,
    _Out_ MI_Value *Value,
    _Out_ MI_Type *Type)
{
    ZeroMemory(Value, sizeof(*Value));

    switch (Option->Kind)
    {
        case MipOptionNumber:
            *Type = MI_UINT32;
            Value->uint32 = Option->u.Number;
            return MI_RESULT_OK;

        case MipOptionString:
            *Type = MI_STRING;
            Value->string = Option->u.String;
            return MI_RESULT_OK;

        case MipOptionDatetime:
            *Type = MI_DATETIME;
            Value->datetime = Option->u.Datetime;
            return MI_RESULT_OK;

        case MipOptionInterval:
            *Type = MI_DATETIME;
            Value->datetime.isTimestamp = MI_FALSE;
            Value->datetime.u.interval = Option->u.Interval;
            return MI_RESULT_OK;

        case MipOptionCustom:
            *Type = Option->u.Custom.Type;
            *Value = Option->u.Custom.Value;
            return MI_RESULT_OK;

        case MipOptionChannels:
            *Type = MI_UINT32A;
            return MI_RESULT_OK;

        default:
            return MI_RESULT_INVALID_PARAMETER;
    }
}

static
MI_Result
MipOptionsGet(
    _In_ PMIP_OPTIONS Options,
    _In_z_ PCWSTR Name,
    _Out_ MI_Value *Value,
    _Out_ MI_Type *Type,
    _Out_opt_ MI_Uint32 *Index,
    _Out_opt_ MI_Uint32 *Flags)
{
    PMIP_OPTION Option;
    MI_Uint32 Position = 0;

    if (Flags)
        *Flags = 0;

    for (Option = Options->Head; Option; Option = Option->Next)
    {
        if (!wcscmp(Option->Name, Name))
            break;
        if (Option->Kind != MipOptionCredentials)
            Position++;
    }

    if (!Option || Option->Kind == MipOptionCredentials)
    {
        if (Index)
            *Index = (MI_Uint32)-1;
        return MI_RESULT_NOT_FOUND;
    }

    if (Index)
        *Index = Position;

    return MipOptionValue(Option, Value, Type);
}

static
MI_Result
MipOptionsGetAt(
    _In_ PMIP_OPTIONS Options,
    _In_ MI_Uint32 Index,
    _Outptr_opt_result_z_ const MI_Char **Name,
    _Out_ MI_Value *Value,
    _Out_ MI_Type *Type,
    _Out_opt_ MI_Uint32 *Flags)
{
    PMIP_OPTION Option;

    if (Flags)
        *Flags = 0;

    Option = MipOptionsFindAt(Options, Index, FALSE);
    if (!Option)
        return MI_RESULT_NOT_FOUND;

    if (Name)
        *Name = Option->Name;
    return MipOptionValue(Option, Value, Type);
}

static
MI_Result
MipOptionsGetCredentialsAt(
    _In_ PMIP_OPTIONS Options,
    _In_ MI_Uint32 Index,
    _Outptr_opt_result_z_ const MI_Char **Name,
    _Out_ MI_UserCredentials *Credentials,
    _Out_opt_ MI_Uint32 *Flags)
{
    PMIP_OPTION Option;

    if (Flags)
        *Flags = 0;

    Option = MipOptionsFindAt(Options, Index, TRUE);
    if (!Option)
        return MI_RESULT_NOT_FOUND;

    if (Name)
        *Name = Option->Name;

    Credentials->authenticationType = Option->u.Credentials.AuthenticationType;
    Credentials->credentials.usernamePassword.domain = Option->u.Credentials.Domain;
    Credentials->credentials.usernamePassword.username = Option->u.Credentials.UserName;
    Credentials->credentials.usernamePassword.password = MipMaskedPassword;
    return MI_RESULT_OK;
}

static
MI_Result
MipOptionsGetPasswordAt(
    _In_ PMIP_OPTIONS Options,
    _In_ MI_Uint32 Index,
    _Outptr_opt_result_z_ const MI_Char **Name,
    _Out_writes_to_opt_(BufferLength, *PasswordLength) MI_Char *Password,
    _In_ MI_Uint32 BufferLength,
    _Out_ MI_Uint32 *PasswordLength,
    _Out_opt_ MI_Uint32 *Flags)
{
    PMIP_OPTION Option;
    PWSTR Plain;
    MI_Result Result = MI_RESULT_OK;

    if (Flags)
        *Flags = 0;

    Option = MipOptionsFindAt(Options, Index, TRUE);
    if (!Option)
        return MI_RESULT_NOT_FOUND;

    *PasswordLength = 0;
    if (Name)
        *Name = Option->Name;

    if (!Option->u.Credentials.Password)
        return MI_RESULT_FAILED;

    Plain = MipAlloc(Option->u.Credentials.PasswordSize);
    if (!Plain)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    CopyMemory(Plain, Option->u.Credentials.Password, Option->u.Credentials.PasswordSize);
    if (RtlDecryptMemory(Plain, Option->u.Credentials.PasswordSize, 0) < 0)
    {
        Result = MI_RESULT_FAILED;
    }
    else
    {
        *PasswordLength = (MI_Uint32)wcslen(Plain) + 1;
        if (BufferLength < *PasswordLength)
            Result = MI_RESULT_FAILED;
        else if (Password)
            CopyMemory(Password, Plain, *PasswordLength * sizeof(WCHAR));
    }

    SecureZeroMemory(Plain, Option->u.Credentials.PasswordSize);
    MipFree(Plain);
    return Result;
}

static
MI_Result
MipOptionsGetTyped(
    _In_ PMIP_OPTIONS Options,
    _In_z_ PCWSTR Name,
    _Out_ MI_Value *Value,
    _In_ MI_Type Wanted,
    _Out_opt_ MI_Uint32 *Index,
    _Out_opt_ MI_Uint32 *Flags)
{
    MI_Type Type;
    MI_Result Result;

    Result = MipOptionsGet(Options, Name, Value, &Type, Index, Flags);
    if (Result != MI_RESULT_OK)
        return Result;

    return (Type == Wanted) ? MI_RESULT_OK : MI_RESULT_TYPE_MISMATCH;
}

/* SHARED ENTRY POINTS, the three option tables use the same handle layout ****/

#define MIP_DEFINE_OPTION_GETTERS(Prefix, HandleType)                                         \
static MI_Result MI_CALL Prefix##GetString(                                                   \
    _In_ HandleType *Options, _In_z_ const MI_Char *Name, _Outptr_result_z_ const MI_Char **Value, \
    _Out_opt_ MI_Uint32 *Index, _Out_opt_ MI_Uint32 *Flags)                                   \
{                                                                                             \
    MI_Value Data;                                                                            \
    MI_Result Result;                                                                         \
    if (!Options || !Name || !Value)                                                          \
        return MI_RESULT_INVALID_PARAMETER;                                                   \
    Result = MipOptionsGetTyped(MIP_OPTIONS_OF(Options), Name, &Data, MI_STRING, Index, Flags); \
    if (Result == MI_RESULT_OK)                                                               \
        *Value = Data.string;                                                                 \
    return Result;                                                                            \
}                                                                                             \
static MI_Result MI_CALL Prefix##GetOptionCount(                                              \
    _In_ HandleType *Options, _Out_opt_ MI_Uint32 *Count)                                     \
{                                                                                             \
    if (!Options || !Count)                                                                   \
        return MI_RESULT_INVALID_PARAMETER;                                                   \
    *Count = MipOptionsCount(MIP_OPTIONS_OF(Options), FALSE);                                 \
    return MI_RESULT_OK;                                                                      \
}                                                                                             \
static MI_Result MI_CALL Prefix##GetOptionAt(                                                 \
    _In_ HandleType *Options, MI_Uint32 Index, _Outptr_result_z_ const MI_Char **Name,        \
    _Out_ MI_Value *Value, _Out_ MI_Type *Type, _Out_opt_ MI_Uint32 *Flags)                   \
{                                                                                             \
    if (!Options || !Name || !Value || !Type)                                                 \
        return MI_RESULT_INVALID_PARAMETER;                                                   \
    return MipOptionsGetAt(MIP_OPTIONS_OF(Options), Index, Name, Value, Type, Flags);         \
}                                                                                             \
static MI_Result MI_CALL Prefix##GetOption(                                                   \
    _In_ HandleType *Options, _In_z_ const MI_Char *Name, _Out_ MI_Value *Value,              \
    _Out_ MI_Type *Type, _Out_opt_ MI_Uint32 *Index, _Out_opt_ MI_Uint32 *Flags)              \
{                                                                                             \
    if (!Options || !Name || !Value || !Type)                                                 \
        return MI_RESULT_INVALID_PARAMETER;                                                   \
    return MipOptionsGet(MIP_OPTIONS_OF(Options), Name, Value, Type, Index, Flags);           \
}                                                                                             \
static MI_Result MI_CALL Prefix##GetInterval(                                                 \
    _In_ HandleType *Options, _In_z_ const MI_Char *Name, _Out_ MI_Interval *Value,           \
    _Out_opt_ MI_Uint32 *Index, _Out_opt_ MI_Uint32 *Flags)                                   \
{                                                                                             \
    MI_Value Data;                                                                            \
    MI_Result Result;                                                                         \
    if (!Options || !Name || !Value)                                                          \
        return MI_RESULT_INVALID_PARAMETER;                                                   \
    Result = MipOptionsGetTyped(MIP_OPTIONS_OF(Options), Name, &Data, MI_DATETIME, Index, Flags); \
    if (Result != MI_RESULT_OK)                                                               \
        return Result;                                                                        \
    if (Data.datetime.isTimestamp)                                                            \
        return MI_RESULT_TYPE_MISMATCH;                                                       \
    *Value = Data.datetime.u.interval;                                                        \
    return MI_RESULT_OK;                                                                      \
}                                                                                             \
static MI_Result MI_CALL Prefix##SetString(                                                   \
    _Inout_ HandleType *Options, _In_z_ const MI_Char *Name, _In_z_ const MI_Char *Value,     \
    MI_Uint32 Flags)                                                                          \
{                                                                                             \
    if (!Options || !Name || !Value || Flags)                                                 \
        return MI_RESULT_INVALID_PARAMETER;                                                   \
    return MipOptionsSetString(MIP_OPTIONS_OF(Options), Name, Value);                         \
}

#define MIP_DEFINE_CREDENTIAL_ENTRIES(Prefix, HandleType)                                     \
static MI_Result MI_CALL Prefix##AddCredentials(                                              \
    _Inout_ HandleType *Options, _In_z_ const MI_Char *Name,                                  \
    _In_ const MI_UserCredentials *Credentials, MI_Uint32 Flags)                              \
{                                                                                             \
    if (!Options || !Name || !Credentials || !Credentials->authenticationType || Flags)       \
        return MI_RESULT_INVALID_PARAMETER;                                                   \
    if (!Credentials->credentials.usernamePassword.username &&                                \
        Credentials->credentials.usernamePassword.password)                                   \
        return MI_RESULT_INVALID_PARAMETER;                                                   \
    return MipOptionsAddCredentials(MIP_OPTIONS_OF(Options), Name, Credentials);              \
}                                                                                             \
static MI_Result MI_CALL Prefix##GetCredentialsCount(                                         \
    _In_ HandleType *Options, _Out_ MI_Uint32 *Count)                                         \
{                                                                                             \
    if (!Options || !Count)                                                                   \
        return MI_RESULT_INVALID_PARAMETER;                                                   \
    *Count = MipOptionsCount(MIP_OPTIONS_OF(Options), TRUE);                                  \
    return MI_RESULT_OK;                                                                      \
}                                                                                             \
static MI_Result MI_CALL Prefix##GetCredentialsAt(                                            \
    _In_ HandleType *Options, MI_Uint32 Index, _Outptr_result_z_ const MI_Char **Name,        \
    _Out_ MI_UserCredentials *Credentials, _Out_opt_ MI_Uint32 *Flags)                        \
{                                                                                             \
    if (!Options || !Name || !Credentials)                                                    \
        return MI_RESULT_INVALID_PARAMETER;                                                   \
    return MipOptionsGetCredentialsAt(MIP_OPTIONS_OF(Options), Index, Name, Credentials, Flags); \
}                                                                                             \
static MI_Result MI_CALL Prefix##GetCredentialsPasswordAt(                                    \
    _In_ HandleType *Options, MI_Uint32 Index, _Outptr_result_z_ const MI_Char **Name,        \
    _Out_writes_to_opt_(BufferLength, *PasswordLength) MI_Char *Password,                     \
    MI_Uint32 BufferLength, _Out_ MI_Uint32 *PasswordLength, _Out_opt_ MI_Uint32 *Flags)      \
{                                                                                             \
    if (!Options || !Name || !PasswordLength)                                                 \
        return MI_RESULT_INVALID_PARAMETER;                                                   \
    return MipOptionsGetPasswordAt(MIP_OPTIONS_OF(Options), Index, Name, Password,            \
                                   BufferLength, PasswordLength, Flags);                      \
}

MIP_DEFINE_OPTION_GETTERS(MipDest, MI_DestinationOptions)
MIP_DEFINE_CREDENTIAL_ENTRIES(MipDest, MI_DestinationOptions)
MIP_DEFINE_OPTION_GETTERS(MipOper, MI_OperationOptions)
MIP_DEFINE_OPTION_GETTERS(MipSub, MI_SubscriptionDeliveryOptions)
MIP_DEFINE_CREDENTIAL_ENTRIES(MipSub, MI_SubscriptionDeliveryOptions)

/* DESTINATION OPTIONS ********************************************************/

static
MI_Result
MipSetDefaultLocales(
    _Inout_ MI_DestinationOptions *Options)
{
    WCHAR Languages[256];
    WCHAR Locale[LOCALE_NAME_MAX_LENGTH];
    ULONG Count = 0;
    ULONG Size = ARRAYSIZE(Languages);
    PCWSTR Chosen = L"en-US";
    MI_Result Result;

    if (GetThreadPreferredUILanguages(MUI_LANGUAGE_NAME, &Count, Languages, &Size) && Count && Languages[0])
    {
        if (wcslen(Languages) >= 128)
            return MI_RESULT_INVALID_PARAMETER;
        Chosen = Languages;
    }
    else if (GetUserDefaultLocaleName(Locale, ARRAYSIZE(Locale)))
    {
        Chosen = Locale;
    }

    Result = Options->ft->SetString(Options, MipDataLocaleOption, Chosen, 0);
    if (Result == MI_RESULT_OK)
        Result = Options->ft->SetString(Options, MipUiLocaleOption, Chosen, 0);

    return Result;
}

MI_Result
MI_CALL
MipDestinationOptionsCreate(
    _In_ MI_Application *Application,
    _Out_ MI_DestinationOptions *Options)
{
    PMIP_OPTIONS Container;
    MI_Result Result;

    if (!Application || !Options)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Options, sizeof(*Options));

    Container = MipOptionsCreate();
    if (!Container)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    Options->reserved2 = (ptrdiff_t)Container;
    Options->ft = &MipDestinationOptionsFT;

    Result = MipSetDefaultLocales(Options);
    if (Result != MI_RESULT_OK)
    {
        MipOptionsRelease(Container);
        Options->reserved2 = 0;
        Options->ft = NULL;
    }

    return Result;
}

static
VOID
MI_CALL
MipDestDelete(
    _Inout_ MI_DestinationOptions *Options)
{
    if (Options && Options->reserved2)
        MipOptionsRelease(MIP_OPTIONS_OF(Options));
}

static
MI_Result
MI_CALL
MipDestSetNumber(
    _Inout_ MI_DestinationOptions *Options,
    _In_z_ const MI_Char *Name,
    _In_ MI_Uint32 Value,
    _In_ MI_Uint32 Flags)
{
    if (!Options || !Name || Flags)
        return MI_RESULT_INVALID_PARAMETER;

    return MipOptionsSetNumber(MIP_OPTIONS_OF(Options), Name, Value, 0);
}

static
MI_Result
MI_CALL
MipDestGetNumber(
    _In_ MI_DestinationOptions *Options,
    _In_z_ const MI_Char *Name,
    _Out_ MI_Uint32 *Value,
    _Out_opt_ MI_Uint32 *Index,
    _Out_opt_ MI_Uint32 *Flags)
{
    MI_Value Data;
    MI_Result Result;

    if (!Options || !Name || !Value)
        return MI_RESULT_INVALID_PARAMETER;

    Result = MipOptionsGetTyped(MIP_OPTIONS_OF(Options), Name, &Data, MI_UINT32, Index, Flags);
    if (Result == MI_RESULT_OK)
        *Value = Data.uint32;
    return Result;
}

static
MI_Result
MI_CALL
MipDestSetInterval(
    _Inout_ MI_DestinationOptions *Options,
    _In_z_ const MI_Char *Name,
    _In_ const MI_Interval *Value,
    _In_ MI_Uint32 Flags)
{
    if (!Options || !Name || !Value || Flags)
        return MI_RESULT_INVALID_PARAMETER;

    return MipOptionsSetTime(MIP_OPTIONS_OF(Options), Name, MipOptionInterval, Value);
}

static
MI_Result
MipMigrateOption(
    _In_ PMIP_OPTION Option,
    _Inout_ PMIP_OPTIONS Target)
{
    MI_UserCredentials Credentials;
    PWSTR Plain = NULL;
    MI_Result Result;

    switch (Option->Kind)
    {
        case MipOptionNumber:
            return MipOptionsSetNumber(Target, Option->Name, Option->u.Number, 0);

        case MipOptionString:
            return MipOptionsSetString(Target, Option->Name, Option->u.String);

        case MipOptionInterval:
            return MipOptionsSetTime(Target, Option->Name, MipOptionInterval, &Option->u.Interval);

        case MipOptionDatetime:
            return MipOptionsSetTime(Target, Option->Name, MipOptionDatetime, &Option->u.Datetime);

        case MipOptionCredentials:
            if (Option->u.Credentials.Password)
            {
                Plain = MipAlloc(Option->u.Credentials.PasswordSize);
                if (!Plain)
                    return MI_RESULT_SERVER_LIMITS_EXCEEDED;
                CopyMemory(Plain, Option->u.Credentials.Password, Option->u.Credentials.PasswordSize);
                RtlDecryptMemory(Plain, Option->u.Credentials.PasswordSize, 0);
            }

            Credentials.authenticationType = Option->u.Credentials.AuthenticationType;
            Credentials.credentials.usernamePassword.domain = Option->u.Credentials.Domain;
            Credentials.credentials.usernamePassword.username = Option->u.Credentials.UserName;
            Credentials.credentials.usernamePassword.password = Plain;
            Result = MipOptionsAddCredentials(Target, Option->Name, &Credentials);

            if (Plain)
            {
                SecureZeroMemory(Plain, Option->u.Credentials.PasswordSize);
                MipFree(Plain);
            }
            return Result;

        default:
            return MI_RESULT_OK;
    }
}

static
MI_Result
MI_CALL
MipDestClone(
    _In_ const MI_DestinationOptions *Source,
    _Out_ MI_DestinationOptions *Target)
{
    MI_Application Dummy = { 0 };
    PMIP_OPTION Option;
    MI_Result Result;

    if (!Source || !Target)
        return MI_RESULT_INVALID_PARAMETER;

    Result = MipDestinationOptionsCreate(&Dummy, Target);
    if (Result != MI_RESULT_OK || !Source->reserved2)
        return Result;

    for (Option = MIP_OPTIONS_OF(Source)->Head; Option; Option = Option->Next)
    {
        if (Option->Kind == MipOptionDatetime)
            continue;

        Result = MipMigrateOption(Option, MIP_OPTIONS_OF(Target));
        if (Result != MI_RESULT_OK)
            return Result;
    }

    return MI_RESULT_OK;
}

const MI_DestinationOptionsFT MipDestinationOptionsFT =
{
    MipDestDelete,
    MipDestSetString,
    MipDestSetNumber,
    MipDestAddCredentials,
    MipDestGetString,
    MipDestGetNumber,
    MipDestGetOptionCount,
    MipDestGetOptionAt,
    MipDestGetOption,
    MipDestGetCredentialsCount,
    MipDestGetCredentialsAt,
    MipDestGetCredentialsPasswordAt,
    MipDestClone,
    MipDestSetInterval,
    MipDestGetInterval
};

/* OPERATION OPTIONS **********************************************************/

MI_Result
MI_CALL
MipOperationOptionsCreate(
    _In_ MI_Application *Application,
    _In_ MI_Boolean MustUnderstand,
    _Out_ MI_OperationOptions *Options)
{
    PMIP_OPTIONS Container;
    MI_Uint32 Channel;

    if (!Application || !Options)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Options, sizeof(*Options));

    Container = MipOptionsCreate();
    if (!Container)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    /* Warning, verbose and debug start enabled */
    for (Channel = MI_WRITEMESSAGE_CHANNEL_WARNING; Channel <= MI_WRITEMESSAGE_CHANNEL_DEBUG; Channel++)
    {
        if (MipOptionsSetNumber(Container, MipChannelOption, Channel, 0) != MI_RESULT_OK)
        {
            MipOptionsRelease(Container);
            return MI_RESULT_FAILED;
        }
    }

    Options->reserved1 = MustUnderstand;
    Options->reserved2 = (ptrdiff_t)Container;
    Options->ft = &MipOperationOptionsFT;
    return MI_RESULT_OK;
}

static
VOID
MI_CALL
MipOperDelete(
    _Inout_ MI_OperationOptions *Options)
{
    if (Options && Options->reserved2)
        MipOptionsRelease(MIP_OPTIONS_OF(Options));
}

static
MI_Result
MI_CALL
MipOperSetNumber(
    _Inout_ MI_OperationOptions *Options,
    _In_z_ const MI_Char *Name,
    _In_ MI_Uint32 Value,
    _In_ MI_Uint32 Flags)
{
    if (!Options || !Name || Flags > 1)
        return MI_RESULT_INVALID_PARAMETER;

    return MipOptionsSetNumber(MIP_OPTIONS_OF(Options), Name, Value, Flags);
}

static
MI_Result
MI_CALL
MipOperGetNumber(
    _In_ MI_OperationOptions *Options,
    _In_z_ const MI_Char *Name,
    _Out_ MI_Uint32 *Value,
    _Out_opt_ MI_Uint32 *Index,
    _Out_opt_ MI_Uint32 *Flags)
{
    MI_Value Data;
    MI_Type Type;
    MI_Result Result;

    if (!Options || !Name || !Value)
        return MI_RESULT_INVALID_PARAMETER;

    Result = MipOptionsGet(MIP_OPTIONS_OF(Options), Name, &Data, &Type, Index, Flags);
    if (Result != MI_RESULT_OK)
        return Result;

    if (Type == MI_UINT32)
        *Value = Data.uint32;
    else if (Type == MI_BOOLEAN)
        *Value = Data.boolean ? 1 : 0;
    else
        return MI_RESULT_TYPE_MISMATCH;

    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipOperSetCustomOption(
    _Inout_ MI_OperationOptions *Options,
    _In_z_ const MI_Char *Name,
    _In_ MI_Type Type,
    _In_ const MI_Value *Value,
    _In_ MI_Boolean MustComply,
    _In_ MI_Uint32 Flags)
{
    WCHAR Marker[256];
    MI_Value One;
    MI_Result Result;

    if (!Options || !Name || !Value || Flags)
        return MI_RESULT_INVALID_PARAMETER;

    Result = MipOptionsSetCustom(MIP_OPTIONS_OF(Options), Name, Type, Value, MustComply);
    if (Result != MI_RESULT_OK || (Type != MI_UINT16 && Type != MI_UINT32))
        return Result;

    /* Unsigned values carry a marker so the provider side keeps the width */
    if (FAILED(StringCchPrintfW(Marker, ARRAYSIZE(Marker), L"%s%s",
                                Type == MI_UINT16 ? L"__UINT16_" : L"__UINT32_", Name)))
    {
        return MI_RESULT_FAILED;
    }

    if (MipOptionsFind(MIP_OPTIONS_OF(Options), Marker))
        return MI_RESULT_OK;

    ZeroMemory(&One, sizeof(One));
    One.sint8 = 1;
    return MipOptionsSetCustom(MIP_OPTIONS_OF(Options), Marker, MI_SINT8, &One, MI_FALSE);
}

static
MI_Result
MI_CALL
MipOperGetEnabledChannels(
    _In_ MI_OperationOptions *Options,
    _In_z_ const MI_Char *Name,
    _Out_writes_to_opt_(BufferLength, *ChannelCount) MI_Uint32 *Channels,
    _In_ MI_Uint32 BufferLength,
    _Out_ MI_Uint32 *ChannelCount,
    _Out_opt_ MI_Uint32 *Flags)
{
    PMIP_OPTION Option;
    PMIP_CHANNEL Channel;
    MI_Uint32 Count = 0;

    if (!Options || !Name || !ChannelCount)
        return MI_RESULT_INVALID_PARAMETER;

    if (Flags)
        *Flags = 0;

    Option = MipOptionsFind(MIP_OPTIONS_OF(Options), Name);
    if (!Option)
        return MI_RESULT_NOT_FOUND;
    if (Option->Kind != MipOptionChannels)
        return MI_RESULT_TYPE_MISMATCH;

    for (Channel = Option->u.Channels; Channel; Channel = Channel->Next)
        Count++;
    *ChannelCount = Count;

    if (!Channels)
        return MI_RESULT_OK;

    ZeroMemory(Channels, sizeof(*Channels) * BufferLength);
    if (BufferLength < Count)
        return MI_RESULT_FAILED;

    for (Channel = Option->u.Channels; Channel; Channel = Channel->Next)
        *Channels++ = Channel->Value;

    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipOperClone(
    _In_ const MI_OperationOptions *Source,
    _Out_ MI_OperationOptions *Target)
{
    PMIP_OPTIONS Container;
    PMIP_OPTION Option;
    PMIP_CHANNEL Channel;
    MI_Result Result = MI_RESULT_OK;

    if (!Source || !Target)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Target, sizeof(*Target));

    Container = MipOptionsCreate();
    if (!Container)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    Target->reserved1 = (MI_Uint8)Source->reserved1;
    Target->reserved2 = (ptrdiff_t)Container;
    Target->ft = &MipOperationOptionsFT;

    for (Option = MIP_OPTIONS_OF(Source)->Head; Option && Result == MI_RESULT_OK; Option = Option->Next)
    {
        switch (Option->Kind)
        {
            case MipOptionNumber:
                Result = MipOperSetNumber(Target, Option->Name, Option->u.Number, 0);
                break;

            case MipOptionString:
                Result = MipOperSetString(Target, Option->Name, Option->u.String, 0);
                break;

            case MipOptionCustom:
                Result = MipOperSetCustomOption(Target, Option->Name, Option->u.Custom.Type,
                                                &Option->u.Custom.Value, Option->u.Custom.MustComply, 0);
                break;

            case MipOptionChannels:
                for (Channel = Option->u.Channels; Channel && Result == MI_RESULT_OK; Channel = Channel->Next)
                    Result = MipOperSetNumber(Target, MipChannelOption, Channel->Value, 0);
                break;

            default:
                break;
        }
    }

    return Result;
}

static
MI_Result
MI_CALL
MipOperSetInterval(
    _Inout_ MI_OperationOptions *Options,
    _In_z_ const MI_Char *Name,
    _In_ const MI_Interval *Value,
    _In_ MI_Uint32 Flags)
{
    if (!Options || !Name || !Value || Flags)
        return MI_RESULT_INVALID_PARAMETER;

    return MipOptionsSetTime(MIP_OPTIONS_OF(Options), Name, MipOptionInterval, Value);
}

const MI_OperationOptionsFT MipOperationOptionsFT =
{
    MipOperDelete,
    MipOperSetString,
    MipOperSetNumber,
    MipOperSetCustomOption,
    MipOperGetString,
    MipOperGetNumber,
    MipOperGetOptionCount,
    MipOperGetOptionAt,
    MipOperGetOption,
    MipOperGetEnabledChannels,
    MipOperClone,
    MipOperSetInterval,
    MipOperGetInterval
};

/* SUBSCRIPTION DELIVERY OPTIONS **********************************************/

MI_Result
MI_CALL
MipSubscriptionOptionsCreate(
    _In_ MI_Application *Application,
    _In_ MI_SubscriptionDeliveryType DeliveryType,
    _Out_ MI_SubscriptionDeliveryOptions *Options)
{
    PMIP_OPTIONS Container;

    if (!Application || !Options)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Options, sizeof(*Options));
    Options->reserved1 = (MI_Uint64)(LONG_PTR)(INT)DeliveryType;

    Container = MipOptionsCreate();
    if (!Container)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    Options->reserved2 = (ptrdiff_t)Container;
    Options->ft = &MipSubscriptionOptionsFT;
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipSubSetNumber(
    _Inout_ MI_SubscriptionDeliveryOptions *Options,
    _In_z_ const MI_Char *Name,
    _In_ MI_Uint32 Value,
    _In_ MI_Uint32 Flags)
{
    if (!Options || !Name || Flags)
        return MI_RESULT_INVALID_PARAMETER;

    return MipOptionsSetNumber(MIP_OPTIONS_OF(Options), Name, Value, 0);
}

static
MI_Result
MI_CALL
MipSubSetDateTime(
    _Inout_ MI_SubscriptionDeliveryOptions *Options,
    _In_z_ const MI_Char *Name,
    _In_ const MI_Datetime *Value,
    _In_ MI_Uint32 Flags)
{
    if (!Options || !Name || !Value || Flags)
        return MI_RESULT_INVALID_PARAMETER;

    return MipOptionsSetTime(MIP_OPTIONS_OF(Options), Name, MipOptionDatetime, Value);
}

static
MI_Result
MI_CALL
MipSubSetInterval(
    _Inout_ MI_SubscriptionDeliveryOptions *Options,
    _In_z_ const MI_Char *Name,
    _In_ const MI_Interval *Value,
    _In_ MI_Uint32 Flags)
{
    if (!Options || !Name || !Value || Flags)
        return MI_RESULT_INVALID_PARAMETER;

    return MipOptionsSetTime(MIP_OPTIONS_OF(Options), Name, MipOptionInterval, Value);
}

static
MI_Result
MI_CALL
MipSubDelete(
    _Inout_ MI_SubscriptionDeliveryOptions *Options)
{
    if (!Options)
        return MI_RESULT_INVALID_PARAMETER;

    MipOptionsRelease(MIP_OPTIONS_OF(Options));
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipSubGetNumber(
    _In_ MI_SubscriptionDeliveryOptions *Options,
    _In_z_ const MI_Char *Name,
    _Out_ MI_Uint32 *Value,
    _Out_opt_ MI_Uint32 *Index,
    _Out_opt_ MI_Uint32 *Flags)
{
    MI_Value Data;
    MI_Result Result;

    if (!Options || !Name || !Value)
        return MI_RESULT_INVALID_PARAMETER;

    Result = MipOptionsGetTyped(MIP_OPTIONS_OF(Options), Name, &Data, MI_UINT32, Index, Flags);
    if (Result == MI_RESULT_OK)
        *Value = Data.uint32;
    return Result;
}

static
MI_Result
MI_CALL
MipSubGetDateTime(
    _In_ MI_SubscriptionDeliveryOptions *Options,
    _In_z_ const MI_Char *Name,
    _Out_ MI_Datetime *Value,
    _Out_opt_ MI_Uint32 *Index,
    _Out_opt_ MI_Uint32 *Flags)
{
    MI_Value Data;
    MI_Result Result;

    if (!Options || !Name || !Value)
        return MI_RESULT_INVALID_PARAMETER;

    Result = MipOptionsGetTyped(MIP_OPTIONS_OF(Options), Name, &Data, MI_DATETIME, Index, Flags);
    if (Result == MI_RESULT_OK)
        *Value = Data.datetime;
    return Result;
}

static
MI_Result
MI_CALL
MipSubClone(
    _In_ const MI_SubscriptionDeliveryOptions *Source,
    _Out_ MI_SubscriptionDeliveryOptions *Target)
{
    MI_Application Dummy = { 0 };
    PMIP_OPTION Option;
    MI_Result Result;

    if (!Source || !Target)
        return MI_RESULT_INVALID_PARAMETER;

    Result = MipSubscriptionOptionsCreate(&Dummy, (MI_SubscriptionDeliveryType)(INT)Source->reserved1, Target);
    if (Result != MI_RESULT_OK)
        return Result;

    for (Option = MIP_OPTIONS_OF(Source)->Head; Option; Option = Option->Next)
    {
        Result = MipMigrateOption(Option, MIP_OPTIONS_OF(Target));
        if (Result != MI_RESULT_OK)
            return Result;
    }

    return MI_RESULT_OK;
}

const MI_SubscriptionDeliveryOptionsFT MipSubscriptionOptionsFT =
{
    MipSubSetString,
    MipSubSetNumber,
    MipSubSetDateTime,
    MipSubSetInterval,
    MipSubAddCredentials,
    MipSubDelete,
    MipSubGetString,
    MipSubGetNumber,
    MipSubGetDateTime,
    MipSubGetInterval,
    MipSubGetOptionCount,
    MipSubGetOptionAt,
    MipSubGetOption,
    MipSubGetCredentialsCount,
    MipSubGetCredentialsAt,
    MipSubGetCredentialsPasswordAt,
    MipSubClone
};
