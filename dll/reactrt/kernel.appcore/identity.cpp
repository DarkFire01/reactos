/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Package names, package ids, application user model ids and package SIDs
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <bcrypt.h>
#include <string.h>
#include <wchar.h>

namespace
{
    /* PACKAGE_ID with the string width as a parameter; the A exports use the 8 bit form */
    template <typename TChar>
    struct IdentityRecord
    {
        UINT32 Reserved;
        UINT32 Architecture;
        PACKAGE_VERSION Version;
        TChar *Name;
        TChar *Publisher;
        TChar *ResourceId;
        TChar *PublisherId;
    };

    static_assert(sizeof(IdentityRecord<WCHAR>) == sizeof(PACKAGE_ID), "PACKAGE_ID layout");
    static_assert(sizeof(IdentityRecord<CHAR>) == sizeof(PACKAGE_ID), "PACKAGE_ID layout");

    const char PublisherIdAlphabet[] = "0123456789abcdefghjkmnpqrstvwxyz";
    const char PublisherOidMarker[] = "OID.2.25.311729368913984317654407730594956997722=1";
    const char RelativeIdForCheck[] = "abc_1234567890abc";

    struct ArchitectureName
    {
        UINT32 Value;
        const char *Text;
    };

    const ArchitectureName Architectures[] = {
        { PROCESSOR_ARCHITECTURE_INTEL, "x86" },
        { PROCESSOR_ARCHITECTURE_ARM, "arm" },
        { PROCESSOR_ARCHITECTURE_AMD64, "x64" },
        { PROCESSOR_ARCHITECTURE_NEUTRAL, "neutral" },
        { PROCESSOR_ARCHITECTURE_ARM64, "arm64" },
        { PROCESSOR_ARCHITECTURE_IA32_ON_ARM64, "x86a64" },
        { PROCESSOR_ARCHITECTURE_UNKNOWN, "unknown" },
    };

    inline ULONG
    Code(
        _In_ CHAR Char)
    {
        return (UCHAR)Char;
    }

    inline ULONG
    Code(
        _In_ WCHAR Char)
    {
        return Char;
    }

    inline ULONG
    LowerAscii(
        _In_ ULONG Char)
    {
        return (Char >= 'A' && Char <= 'Z') ? Char + ('a' - 'A') : Char;
    }

    inline BOOLEAN
    IsAsciiLetterOrDigit(
        _In_ ULONG Char)
    {
        return (Char >= 'a' && Char <= 'z') || (Char >= 'A' && Char <= 'Z') || (Char >= '0' && Char <= '9');
    }

    /* Package names and resource ids */
    inline BOOLEAN
    IsIdentityChar(
        _In_ ULONG Char)
    {
        return IsAsciiLetterOrDigit(Char) || Char == '.' || Char == '-';
    }

    /* Package relative application ids */
    inline BOOLEAN
    IsApplicationChar(
        _In_ ULONG Char)
    {
        return IsAsciiLetterOrDigit(Char) || Char == '.';
    }

    /* The base32 digits of a publisher id, accepted in either case */
    BOOLEAN
    IsPublisherIdChar(
        _In_ ULONG Char)
    {
        ULONG Lower = LowerAscii(Char);

        if (!IsAsciiLetterOrDigit(Char))
            return FALSE;
        return Lower != 'i' && Lower != 'l' && Lower != 'o' && Lower != 'u';
    }

    template <typename TChar>
    BOOLEAN
    MatchesAscii(
        _In_reads_(Length) const TChar *Text,
        _In_ const char *Ascii,
        _In_ ULONG Length)
    {
        for (ULONG Index = 0; Index < Length; Index++)
        {
            if (LowerAscii(Code(Text[Index])) != (UCHAR)Ascii[Index])
                return FALSE;
        }
        return TRUE;
    }

    /* CON, PRN, AUX, NUL, COM1-9 and LPT1-9 */
    template <typename TChar>
    ULONG
    DeviceNameLength(
        _In_reads_(Length) const TChar *Text,
        _In_ ULONG Length)
    {
        static const char *const Short[] = { "con", "prn", "aux", "nul" };

        if (Length >= 3)
        {
            for (const char *Name : Short)
            {
                if (MatchesAscii(Text, Name, 3))
                    return 3;
            }
        }
        if (Length >= 4 && (MatchesAscii(Text, "com", 3) || MatchesAscii(Text, "lpt", 3)) &&
            Text[3] >= '1' && Text[3] <= '9')
            return 4;
        return 0;
    }

    /* Names Windows will not use for a package name or resource id */
    template <typename TChar>
    BOOLEAN
    IsReservedText(
        _In_reads_(Length) const TChar *Text,
        _In_ ULONG Length)
    {
        ULONG Device = DeviceNameLength(Text, Length);

        if (Length && Text[Length - 1] == '.')
            return TRUE;
        if (Device && (Device == Length || Text[Device] == '.'))
            return TRUE;
        if (Length >= 4 && MatchesAscii(Text, "xn--", 4))
            return TRUE;
        for (ULONG Index = 0; Index + 5 <= Length; Index++)
        {
            if (MatchesAscii(Text + Index, ".xn--", 5))
                return TRUE;
        }
        return FALSE;
    }

    template <typename TChar>
    ULONG
    TextLength(
        _In_ const TChar *Text)
    {
        ULONG Length = 0;

        while (Text[Length])
            Length++;
        return Length;
    }

    template <typename TChar>
    TChar *
    CopyText(
        _Out_writes_(Length + 1) TChar *Out,
        _In_reads_(Length) const TChar *Text,
        _In_ ULONG Length)
    {
        RtlCopyMemory(Out, Text, Length * sizeof(TChar));
        Out[Length] = 0;
        return Out + Length + 1;
    }

    template <typename TChar>
    ULONG
    CopyAscii(
        _Out_ TChar *Out,
        _In_ const char *Text)
    {
        ULONG Length;

        for (Length = 0; Text[Length]; Length++)
            Out[Length] = (TChar)Text[Length];
        return Length;
    }

    template <typename TChar>
    ULONG
    AppendNumber(
        _Out_writes_(5) TChar *Out,
        _In_ ULONG Value)
    {
        TChar Digits[5];
        ULONG Count = 0;

        do
        {
            Digits[Count++] = (TChar)('0' + Value % 10);
            Value /= 10;
        } while (Value);

        for (ULONG Index = 0; Index < Count; Index++)
            Out[Index] = Digits[Count - 1 - Index];
        return Count;
    }

    /* The package name rules: 3 to 50 identity characters, not a reserved name */
    template <typename TChar>
    BOOLEAN
    MeasureName(
        _In_opt_ const TChar *Name,
        _Out_ PULONG Length)
    {
        ULONG Count;

        *Length = 0;
        if (!Name)
            return FALSE;
        for (Count = 0; Name[Count]; Count++)
        {
            if (Count >= PACKAGE_NAME_MAX_LENGTH || !IsIdentityChar(Code(Name[Count])))
                return FALSE;
        }
        if (Count < PACKAGE_NAME_MIN_LENGTH || IsReservedText(Name, Count))
            return FALSE;
        *Length = Count;
        return TRUE;
    }

    /* Scans a name up to Stop with the package name rules */
    template <typename TChar>
    BOOLEAN
    MeasureNameUntil(
        _In_ const TChar *Text,
        _In_ TChar Stop,
        _Out_ PULONG Length)
    {
        ULONG Count;

        for (Count = 0; Text[Count] != Stop; Count++)
        {
            if (!Text[Count] || Count >= PACKAGE_NAME_MAX_LENGTH || !IsIdentityChar(Code(Text[Count])))
                return FALSE;
        }
        if (Count < PACKAGE_NAME_MIN_LENGTH || IsReservedText(Text, Count))
            return FALSE;
        *Length = Count;
        return TRUE;
    }

    /* Thirteen base32 digits up to Stop */
    template <typename TChar>
    BOOLEAN
    IsPublisherIdUntil(
        _In_ const TChar *Text,
        _In_ TChar Stop)
    {
        ULONG Count;

        for (Count = 0; Text[Count] != Stop; Count++)
        {
            if (!Text[Count] || Count >= PACKAGE_PUBLISHERID_MAX_LENGTH || !IsPublisherIdChar(Code(Text[Count])))
                return FALSE;
        }
        return Count == PACKAGE_PUBLISHERID_MAX_LENGTH;
    }

    template <typename TChar>
    BOOLEAN
    MeasurePublisher(
        _In_opt_ const TChar *Publisher,
        _Out_ PULONG Length)
    {
        ULONG Count;

        *Length = 0;
        if (!Publisher)
            return FALSE;
        for (Count = 0; Publisher[Count]; Count++)
        {
            if (Count >= PACKAGE_PUBLISHER_MAX_LENGTH)
                return FALSE;
        }
        *Length = Count;
        return Count >= PACKAGE_PUBLISHER_MIN_LENGTH;
    }

    /* A resource id is empty, the bundle marker "~", or up to 30 identity characters */
    template <typename TChar>
    BOOLEAN
    MeasureResourceId(
        _In_opt_ const TChar *ResourceId,
        _Out_ PULONG Length,
        _Out_ PBOOLEAN Bundle)
    {
        ULONG Count;

        *Length = 0;
        *Bundle = FALSE;
        if (!ResourceId || !ResourceId[0])
            return TRUE;
        if (ResourceId[0] == '~' && !ResourceId[1])
        {
            *Length = 1;
            *Bundle = TRUE;
            return TRUE;
        }
        for (Count = 0; ResourceId[Count]; Count++)
        {
            if (Count >= PACKAGE_RESOURCEID_MAX_LENGTH || !IsIdentityChar(Code(ResourceId[Count])))
                return FALSE;
        }
        if (IsReservedText(ResourceId, Count))
            return FALSE;
        *Length = Count;
        return TRUE;
    }

    template <typename TChar>
    BOOLEAN
    ParseArchitecture(
        _In_reads_(Length) const TChar *Text,
        _In_ ULONG Length,
        _Out_ PUINT32 Value)
    {
        for (const ArchitectureName &Entry : Architectures)
        {
            if (strlen(Entry.Text) == Length && MatchesAscii(Text, Entry.Text, Length))
            {
                *Value = Entry.Value;
                return TRUE;
            }
        }
        return FALSE;
    }

    const char *
    ArchitectureText(
        _In_ UINT32 Value)
    {
        for (const ArchitectureName &Entry : Architectures)
        {
            if (Entry.Value == Value)
                return Entry.Text;
        }
        return nullptr;
    }

    /* The pieces of a full name, Name_Version_Architecture_ResourceId_PublisherId */
    template <typename TChar>
    struct FullNameView
    {
        const TChar *Name;
        ULONG NameLength;
        const TChar *Version;
        const TChar *Architecture;
        ULONG ArchitectureLength;
        const TChar *ResourceId;
        ULONG ResourceIdLength;
        const TChar *PublisherId;
        BOOLEAN Bundle;
    };

    template <typename TChar>
    BOOLEAN
    TakeField(
        _Inout_ const TChar **Cursor,
        _In_ ULONG MaxLength,
        _Out_ PULONG Length)
    {
        const TChar *Text = *Cursor;
        ULONG Count;

        for (Count = 0; Text[Count] != '_'; Count++)
        {
            if (!Text[Count] || Count >= MaxLength)
                return FALSE;
        }
        *Length = Count;
        *Cursor = Text + Count + 1;
        return TRUE;
    }

    /*
     * The checks made before the buffer size is known: the name, the length of the version and
     * architecture fields and the resource id. The rest waits for DecodeFullName.
     */
    template <typename TChar>
    LONG
    SplitFullName(
        _In_ const TChar *FullName,
        _Out_ FullNameView<TChar> *View)
    {
        const TChar *Cursor = FullName;
        ULONG Unused;
        ULONG Count;

        if (!MeasureNameUntil(Cursor, (TChar)'_', &View->NameLength))
            return ERROR_INVALID_PARAMETER;
        View->Name = Cursor;
        Cursor += View->NameLength + 1;

        View->Version = Cursor;
        if (!TakeField(&Cursor, PACKAGE_VERSION_MAX_LENGTH, &Unused))
            return ERROR_INVALID_PARAMETER;
        View->Architecture = Cursor;
        if (!TakeField(&Cursor, PACKAGE_ARCHITECTURE_MAX_LENGTH, &View->ArchitectureLength))
            return ERROR_INVALID_PARAMETER;

        View->ResourceId = Cursor;
        View->Bundle = (Cursor[0] == '~');
        if (View->Bundle)
        {
            if (Cursor[1] != '_')
                return ERROR_INVALID_PARAMETER;
            Count = 1;
        }
        else
        {
            for (Count = 0; Cursor[Count] != '_'; Count++)
            {
                if (!Cursor[Count] || Count >= PACKAGE_RESOURCEID_MAX_LENGTH || !IsIdentityChar(Code(Cursor[Count])))
                    return ERROR_INVALID_PARAMETER;
            }
            if (Count && IsReservedText(Cursor, Count))
                return ERROR_INVALID_PARAMETER;
        }
        View->ResourceIdLength = Count;
        View->PublisherId = Cursor + Count + 1;
        return ERROR_SUCCESS;
    }

    /* Four dot separated numbers of up to five digits, each no larger than 65535 */
    template <typename TChar>
    BOOLEAN
    ParseVersion(
        _In_ const TChar *Text,
        _Out_ PUINT64 Version)
    {
        UINT64 Packed = 0;

        for (ULONG Part = 0; Part < 4; Part++)
        {
            TChar End = (Part == 3) ? '_' : '.';
            ULONG Value = 0;
            ULONG Digits;

            for (Digits = 0; Text[Digits] != End; Digits++)
            {
                if (Digits >= 5 || Text[Digits] < '0' || Text[Digits] > '9')
                    return FALSE;
                Value = Value * 10 + (Text[Digits] - '0');
            }
            if (Value > 0xFFFF)
                return FALSE;
            Packed = (Packed << 16) | Value;
            Text += Digits + 1;
        }
        *Version = Packed;
        return TRUE;
    }

    template <typename TChar>
    LONG
    DecodeFullName(
        _In_ const FullNameView<TChar> *View,
        _Out_ PUINT64 Version,
        _Out_ PUINT32 Architecture)
    {
        if (!ParseVersion(View->Version, Version))
            return ERROR_INVALID_PARAMETER;
        if (!ParseArchitecture(View->Architecture, View->ArchitectureLength, Architecture))
            return ERROR_INVALID_PARAMETER;
        if (View->Bundle && *Architecture != PROCESSOR_ARCHITECTURE_NEUTRAL)
            return ERROR_INVALID_PARAMETER;
        if (!IsPublisherIdUntil(View->PublisherId, (TChar)0))
            return ERROR_INVALID_PARAMETER;
        return ERROR_SUCCESS;
    }

    template <typename TChar>
    LONG
    ParseFullName(
        _In_ const TChar *FullName,
        _Out_ FullNameView<TChar> *View,
        _Out_ PUINT64 Version,
        _Out_ PUINT32 Architecture)
    {
        LONG Status = SplitFullName(FullName, View);
        if (Status != ERROR_SUCCESS)
            return Status;
        return DecodeFullName(View, Version, Architecture);
    }

    /* The basic PACKAGE_ID of a full name: the record, then name, resource id and publisher id */
    template <typename TChar>
    LONG
    IdFromFullName(
        _In_opt_ const TChar *FullName,
        _Inout_opt_ UINT32 *BufferLength,
        _Out_writes_bytes_opt_(*BufferLength) BYTE *Buffer)
    {
        IdentityRecord<TChar> *Record = (IdentityRecord<TChar> *)Buffer;
        FullNameView<TChar> View;
        UINT32 Architecture;
        UINT64 Version;
        UINT32 Needed;
        TChar *Strings;
        LONG Status;

        if (!FullName || !BufferLength || (*BufferLength && !Buffer))
            return ERROR_INVALID_PARAMETER;

        Status = SplitFullName(FullName, &View);
        if (Status != ERROR_SUCCESS)
            return Status;

        Needed = sizeof(*Record) + (View.NameLength + View.ResourceIdLength + 2 + PACKAGE_PUBLISHERID_MAX_LENGTH + 1) * sizeof(TChar);
        if (*BufferLength < Needed)
        {
            *BufferLength = Needed;
            return ERROR_INSUFFICIENT_BUFFER;
        }

        Status = DecodeFullName(&View, &Version, &Architecture);
        if (Status != ERROR_SUCCESS)
            return Status;

        Strings = (TChar *)(Record + 1);
        Record->Reserved = 0;
        Record->Architecture = Architecture;
        Record->Version.Version = Version;
        Record->Publisher = nullptr;
        Record->Name = Strings;
        Strings = CopyText(Strings, View.Name, View.NameLength);
        Record->ResourceId = Strings;
        Strings = CopyText(Strings, View.ResourceId, View.ResourceIdLength);
        Record->PublisherId = Strings;
        CopyText(Strings, View.PublisherId, PACKAGE_PUBLISHERID_MAX_LENGTH);

        *BufferLength = Needed;
        return ERROR_SUCCESS;
    }

    /* Checks the publisher id, or the publisher it is derived from */
    template <typename TChar>
    BOOLEAN
    HasPublisherIdentity(
        _In_ const IdentityRecord<TChar> *Id)
    {
        ULONG Length;

        if (Id->PublisherId)
            return IsPublisherIdUntil(Id->PublisherId, (TChar)0);
        return MeasurePublisher(Id->Publisher, &Length);
    }

    LONG
    WritePublisherId(
        _In_ const IdentityRecord<WCHAR> *Id,
        _Out_writes_(PACKAGE_PUBLISHERID_MAX_LENGTH) PWCH Out)
    {
        if (Id->PublisherId)
        {
            RtlCopyMemory(Out, Id->PublisherId, PACKAGE_PUBLISHERID_MAX_LENGTH * sizeof(WCHAR));
            return ERROR_SUCCESS;
        }
        return AcHashPublisher(Id->Publisher, TextLength(Id->Publisher), Out);
    }

    /* The 8 bit forms only copy a publisher id; deriving one from a publisher is not offered */
    LONG
    WritePublisherId(
        _In_ const IdentityRecord<CHAR> *Id,
        _Out_writes_(PACKAGE_PUBLISHERID_MAX_LENGTH) PCH Out)
    {
        if (!Id->PublisherId)
            return ERROR_NOT_SUPPORTED;
        RtlCopyMemory(Out, Id->PublisherId, PACKAGE_PUBLISHERID_MAX_LENGTH);
        return ERROR_SUCCESS;
    }

    template <typename TChar>
    LONG
    FullNameFromId(
        _In_opt_ const IdentityRecord<TChar> *Id,
        _Inout_opt_ UINT32 *Length,
        _Out_writes_opt_(*Length) TChar *FullName)
    {
        TChar Text[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
        const char *Architecture;
        ULONG ResourceLength;
        ULONG NameLength;
        BOOLEAN Bundle;
        ULONG Used;
        LONG Status;

        if (!Id || !Length || (*Length && !FullName))
            return ERROR_INVALID_PARAMETER;
        if (!MeasureName(Id->Name, &NameLength))
            return ERROR_INVALID_PARAMETER;
        Used = NameLength;
        RtlCopyMemory(Text, Id->Name, NameLength * sizeof(TChar));
        Text[Used++] = '_';

        for (ULONG Part = 0; Part < 4; Part++)
        {
            Used += AppendNumber(Text + Used, (ULONG)(Id->Version.Version >> (48 - 16 * Part)) & 0xFFFF);
            Text[Used++] = (Part == 3) ? '_' : '.';
        }

        Architecture = (Id->Architecture <= 0xFFFF) ? ArchitectureText(Id->Architecture) : nullptr;
        if (!Architecture)
            return ERROR_INVALID_PARAMETER;
        Used += CopyAscii(Text + Used, Architecture);
        Text[Used++] = '_';

        if (!MeasureResourceId(Id->ResourceId, &ResourceLength, &Bundle))
            return ERROR_INVALID_PARAMETER;
        if (Bundle && Id->Architecture != PROCESSOR_ARCHITECTURE_NEUTRAL)
            return ERROR_INVALID_PARAMETER;
        RtlCopyMemory(Text + Used, Id->ResourceId, ResourceLength * sizeof(TChar));
        Used += ResourceLength;
        Text[Used++] = '_';

        if (!HasPublisherIdentity(Id))
            return ERROR_INVALID_PARAMETER;
        if (*Length < Used + PACKAGE_PUBLISHERID_MAX_LENGTH + 1)
        {
            *Length = Used + PACKAGE_PUBLISHERID_MAX_LENGTH + 1;
            return ERROR_INSUFFICIENT_BUFFER;
        }

        Status = WritePublisherId(Id, Text + Used);
        if (Status != ERROR_SUCCESS)
            return Status;
        Used += PACKAGE_PUBLISHERID_MAX_LENGTH;
        CopyText(FullName, Text, Used);
        *Length = Used + 1;
        return ERROR_SUCCESS;
    }

    template <typename TChar>
    LONG
    FamilyNameFromId(
        _In_opt_ const IdentityRecord<TChar> *Id,
        _Inout_opt_ UINT32 *Length,
        _Out_writes_opt_(*Length) TChar *FamilyName)
    {
        TChar PublisherId[PACKAGE_PUBLISHERID_MAX_LENGTH];
        ULONG NameLength;
        UINT32 Needed;
        LONG Status;

        if (!Id || !Length || (*Length && !FamilyName))
            return ERROR_INVALID_PARAMETER;
        if (!MeasureName(Id->Name, &NameLength) || !HasPublisherIdentity(Id))
            return ERROR_INVALID_PARAMETER;

        Needed = NameLength + 1 + PACKAGE_PUBLISHERID_MAX_LENGTH + 1;
        if (*Length < Needed)
        {
            *Length = Needed;
            return ERROR_INSUFFICIENT_BUFFER;
        }

        Status = WritePublisherId(Id, PublisherId);
        if (Status != ERROR_SUCCESS)
            return Status;
        RtlCopyMemory(FamilyName, Id->Name, NameLength * sizeof(TChar));
        FamilyName[NameLength] = '_';
        CopyText(FamilyName + NameLength + 1, PublisherId, PACKAGE_PUBLISHERID_MAX_LENGTH);
        *Length = Needed;
        return ERROR_SUCCESS;
    }

    template <typename TChar>
    LONG
    FamilyNameFromFullName(
        _In_opt_ const TChar *FullName,
        _Inout_opt_ UINT32 *Length,
        _Out_writes_opt_(*Length) TChar *FamilyName)
    {
        FullNameView<TChar> View;
        UINT32 Architecture;
        UINT64 Version;
        UINT32 Needed;
        LONG Status;

        if (!FullName)
            return ERROR_INVALID_PARAMETER;
        Status = ParseFullName(FullName, &View, &Version, &Architecture);
        if (Status != ERROR_SUCCESS)
            return Status;
        if (!Length || (*Length && !FamilyName))
            return ERROR_INVALID_PARAMETER;

        Needed = View.NameLength + 1 + PACKAGE_PUBLISHERID_MAX_LENGTH + 1;
        if (*Length < Needed)
        {
            *Length = Needed;
            return ERROR_INSUFFICIENT_BUFFER;
        }
        RtlCopyMemory(FamilyName, View.Name, View.NameLength * sizeof(TChar));
        FamilyName[View.NameLength] = '_';
        CopyText(FamilyName + View.NameLength + 1, View.PublisherId, PACKAGE_PUBLISHERID_MAX_LENGTH);
        *Length = Needed;
        return ERROR_SUCCESS;
    }

    template <typename TChar>
    LONG
    SplitFamilyName(
        _In_opt_ const TChar *FamilyName,
        _Inout_opt_ UINT32 *NameLength,
        _Out_writes_opt_(*NameLength) TChar *Name,
        _Inout_opt_ UINT32 *PublisherIdLength,
        _Out_writes_opt_(*PublisherIdLength) TChar *PublisherId)
    {
        ULONG Length;

        if (!FamilyName || !NameLength || (*NameLength && !Name) ||
            !PublisherIdLength || (*PublisherIdLength && !PublisherId))
            return ERROR_INVALID_PARAMETER;
        if (!MeasureNameUntil(FamilyName, (TChar)'_', &Length) ||
            !IsPublisherIdUntil(FamilyName + Length + 1, (TChar)0))
            return ERROR_INVALID_PARAMETER;

        if (*NameLength < Length + 1 || *PublisherIdLength < PACKAGE_PUBLISHERID_MAX_LENGTH + 1)
        {
            *NameLength = Length + 1;
            *PublisherIdLength = PACKAGE_PUBLISHERID_MAX_LENGTH + 1;
            return ERROR_INSUFFICIENT_BUFFER;
        }
        CopyText(Name, FamilyName, Length);
        CopyText(PublisherId, FamilyName + Length + 1, PACKAGE_PUBLISHERID_MAX_LENGTH);
        *NameLength = Length + 1;
        *PublisherIdLength = PACKAGE_PUBLISHERID_MAX_LENGTH + 1;
        return ERROR_SUCCESS;
    }

    template <typename TChar>
    LONG
    VerifyFamilyName(
        _In_opt_ const TChar *FamilyName)
    {
        UINT32 NameLength = 0;
        UINT32 IdLength = 0;
        LONG Status;

        if (!FamilyName)
            return ERROR_INVALID_PARAMETER;
        Status = SplitFamilyName(FamilyName, &NameLength, (TChar *)nullptr, &IdLength, (TChar *)nullptr);
        return (Status == ERROR_INSUFFICIENT_BUFFER) ? ERROR_SUCCESS : Status;
    }

    /*
     * Windows inverts the character test here, so only a name made of characters a package name
     * may not hold passes. Callers see the same answers from us.
     */
    template <typename TChar>
    LONG
    VerifyName(
        _In_opt_ const TChar *Name)
    {
        ULONG Count;

        if (!Name)
            return ERROR_INVALID_PARAMETER;
        for (Count = 0; Name[Count]; Count++)
        {
            if (Count >= PACKAGE_NAME_MAX_LENGTH || IsIdentityChar(Code(Name[Count])))
                return ERROR_INVALID_PARAMETER;
        }
        if (Count < PACKAGE_NAME_MIN_LENGTH || IsReservedText(Name, Count))
            return ERROR_INVALID_PARAMETER;
        return ERROR_SUCCESS;
    }

    template <typename TChar>
    BOOLEAN
    ContainsAscii(
        _In_ const TChar *Text,
        _In_ ULONG Length,
        _In_ const char *Ascii)
    {
        ULONG AsciiLength = (ULONG)strlen(Ascii);

        for (ULONG Start = 0; Start + AsciiLength <= Length; Start++)
        {
            ULONG Index;

            for (Index = 0; Index < AsciiLength; Index++)
            {
                if (Code(Text[Start + Index]) != (UCHAR)Ascii[Index])
                    break;
            }
            if (Index == AsciiLength)
                return TRUE;
        }
        return FALSE;
    }

    /* Kind 2 marks a publisher carrying the unsigned namespace OID, 1 any other */
    template <typename TChar>
    LONG
    VerifyPublisher(
        _In_opt_ const TChar *Publisher,
        _Out_opt_ UINT32 *Kind)
    {
        ULONG Length;

        if (!MeasurePublisher(Publisher, &Length))
            return ERROR_INVALID_PARAMETER;
        if (Kind)
            *Kind = ContainsAscii(Publisher, Length, PublisherOidMarker) ? 2 : 1;
        return ERROR_SUCCESS;
    }

    template <typename TChar>
    LONG
    ParseAumid(
        _In_opt_ const TChar *Aumid,
        _Inout_opt_ UINT32 *FamilyLength,
        _Out_writes_opt_(*FamilyLength) TChar *Family,
        _Inout_opt_ UINT32 *ApplicationLength,
        _Out_writes_opt_(*ApplicationLength) TChar *Application)
    {
        const TChar *Relative;
        ULONG NameLength;
        ULONG Count;
        ULONG Total;

        if (!Aumid || !FamilyLength || (*FamilyLength && !Family) ||
            !ApplicationLength || (*ApplicationLength && !Application))
            return ERROR_INVALID_PARAMETER;
        if (!MeasureNameUntil(Aumid, (TChar)'_', &NameLength) ||
            !IsPublisherIdUntil(Aumid + NameLength + 1, (TChar)'!'))
            return ERROR_INVALID_PARAMETER;

        Total = NameLength + 1 + PACKAGE_PUBLISHERID_MAX_LENGTH;
        Relative = Aumid + Total + 1;
        for (Count = 0; Relative[Count]; Count++)
        {
            if (Count >= PACKAGE_RELATIVE_APPLICATION_ID_MAX_LENGTH - 1 || !IsApplicationChar(Code(Relative[Count])))
                return ERROR_INVALID_PARAMETER;
        }
        if (!Count)
            return ERROR_INVALID_PARAMETER;

        if (*FamilyLength < Total + 1 || *ApplicationLength < Count + 1)
        {
            *FamilyLength = Total + 1;
            *ApplicationLength = Count + 1;
            return ERROR_INSUFFICIENT_BUFFER;
        }
        CopyText(Family, Aumid, Total);
        *FamilyLength = Total + 1;
        CopyText(Application, Relative, Count);
        *ApplicationLength = Count + 1;
        return ERROR_SUCCESS;
    }

    template <typename TChar>
    LONG
    FormatAumid(
        _In_opt_ const TChar *FamilyName,
        _In_opt_ const TChar *Relative,
        _Inout_opt_ UINT32 *Length,
        _Out_writes_opt_(*Length) TChar *Aumid)
    {
        ULONG NameLength;
        ULONG Count;
        ULONG Family;

        if (!FamilyName || !Relative || !Length || (*Length && !Aumid))
            return ERROR_INVALID_PARAMETER;
        if (!MeasureNameUntil(FamilyName, (TChar)'_', &NameLength) ||
            !IsPublisherIdUntil(FamilyName + NameLength + 1, (TChar)0))
            return ERROR_INVALID_PARAMETER;
        for (Count = 0; Relative[Count]; Count++)
        {
            if (Count >= PACKAGE_RELATIVE_APPLICATION_ID_MAX_LENGTH - 1 || !IsApplicationChar(Code(Relative[Count])))
                return ERROR_INVALID_PARAMETER;
        }
        if (!Count)
            return ERROR_INVALID_PARAMETER;

        Family = NameLength + 1 + PACKAGE_PUBLISHERID_MAX_LENGTH;
        if (*Length < Family + 1 + Count + 1)
        {
            *Length = Family + 1 + Count + 1;
            return ERROR_INSUFFICIENT_BUFFER;
        }
        RtlCopyMemory(Aumid, FamilyName, Family * sizeof(TChar));
        Aumid[Family] = '!';
        CopyText(Aumid + Family + 1, Relative, Count);
        *Length = Family + 1 + Count + 1;
        return ERROR_SUCCESS;
    }

    template <typename TChar>
    LONG
    VerifyAumid(
        _In_opt_ const TChar *Aumid)
    {
        UINT32 FamilyLength = 0;
        UINT32 ApplicationLength = 0;
        LONG Status;

        if (!Aumid)
            return ERROR_INVALID_PARAMETER;
        Status = ParseAumid(Aumid, &FamilyLength, (TChar *)nullptr, &ApplicationLength, (TChar *)nullptr);
        return (Status == ERROR_INSUFFICIENT_BUFFER) ? ERROR_SUCCESS : Status;
    }

    template <typename TChar>
    LONG
    VerifyRelativeId(
        _In_opt_ const TChar *Relative)
    {
        TChar Family[sizeof(RelativeIdForCheck)];
        UINT32 Length = 0;
        LONG Status;

        if (!Relative)
            return ERROR_INVALID_PARAMETER;
        CopyAscii(Family, RelativeIdForCheck);
        Family[sizeof(RelativeIdForCheck) - 1] = 0;
        Status = FormatAumid((const TChar *)Family, Relative, &Length, (TChar *)nullptr);
        return (Status == ERROR_INSUFFICIENT_BUFFER) ? ERROR_SUCCESS : Status;
    }

    /* SHA-256 through bcrypt, loaded the first time a publisher or moniker needs hashing */
    typedef NTSTATUS (WINAPI *PFN_OPEN_PROVIDER)(BCRYPT_ALG_HANDLE *, LPCWSTR, LPCWSTR, ULONG);
    typedef NTSTATUS (WINAPI *PFN_HASH)(BCRYPT_ALG_HANDLE, PUCHAR, ULONG, PUCHAR, ULONG, PUCHAR, ULONG);

    BCRYPT_ALG_HANDLE Sha256Provider;
    PFN_HASH Sha256Hash;
    INIT_ONCE Sha256Once = INIT_ONCE_STATIC_INIT;

    BOOL
    CALLBACK
    LoadSha256(
        _Inout_ PINIT_ONCE InitOnce,
        _Inout_opt_ PVOID Parameter,
        _Outptr_opt_result_maybenull_ PVOID *Context)
    {
        HMODULE Library = LoadLibraryW(L"bcrypt.dll");
        PFN_OPEN_PROVIDER Open;

        UNREFERENCED_PARAMETER(InitOnce);
        UNREFERENCED_PARAMETER(Parameter);
        UNREFERENCED_PARAMETER(Context);

        if (!Library)
            return TRUE;
        Open = (PFN_OPEN_PROVIDER)GetProcAddress(Library, "BCryptOpenAlgorithmProvider");
        Sha256Hash = (PFN_HASH)GetProcAddress(Library, "BCryptHash");
        if (!Open || !Sha256Hash || !NT_SUCCESS(Open(&Sha256Provider, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
            Sha256Provider = nullptr;
        return TRUE;
    }

    LONG
    Sha256(
        _In_reads_bytes_(Size) const VOID *Data,
        _In_ ULONG Size,
        _Out_writes_bytes_(32) PUCHAR Digest)
    {
        NTSTATUS Status;

        InitOnceExecuteOnce(&Sha256Once, LoadSha256, nullptr, nullptr);
        if (!Sha256Provider)
            return ERROR_NOT_SUPPORTED;
        Status = Sha256Hash(Sha256Provider, nullptr, 0, (PUCHAR)Data, Size, Digest, 32);
        return NT_SUCCESS(Status) ? ERROR_SUCCESS : (LONG)RtlNtStatusToDosError(Status);
    }

    /* S-1-15-2 followed by the first 28 bytes of the hash of the lowercased name */
    LONG
    SidFromName(
        _In_ PCWSTR Name,
        _Out_ PSID *Sid)
    {
        static SID_IDENTIFIER_AUTHORITY AppPackageAuthority = SECURITY_APP_PACKAGE_AUTHORITY;
        UNICODE_STRING Source;
        UNICODE_STRING Lower;
        ULONG SubAuthority[7];
        UCHAR Digest[32];
        NTSTATUS Status;
        LONG Error;

        RtlInitUnicodeString(&Source, Name);
        Status = RtlDowncaseUnicodeString(&Lower, &Source, TRUE);
        if (!NT_SUCCESS(Status))
            return (LONG)RtlNtStatusToDosError(Status);

        Error = Sha256(Lower.Buffer, Lower.Length, Digest);
        RtlFreeUnicodeString(&Lower);
        if (Error != ERROR_SUCCESS)
            return Error;

        RtlCopyMemory(SubAuthority, Digest, sizeof(SubAuthority));
        Status = RtlAllocateAndInitializeSid(&AppPackageAuthority, 8, SECURITY_APP_PACKAGE_BASE_RID,
                                             SubAuthority[0], SubAuthority[1], SubAuthority[2],
                                             SubAuthority[3], SubAuthority[4], SubAuthority[5],
                                             SubAuthority[6], Sid);
        return NT_SUCCESS(Status) ? ERROR_SUCCESS : (LONG)RtlNtStatusToDosError(Status);
    }
}

LONG
AcHashPublisher(
    _In_reads_(Length) PCWCH Publisher,
    _In_ ULONG Length,
    _Out_writes_(13) PWCH PublisherId)
{
    UCHAR Digest[32];
    UINT64 Bits = 0;
    LONG Status;

    Status = Sha256(Publisher, Length * sizeof(WCHAR), Digest);
    if (Status != ERROR_SUCCESS)
        return Status;

    /* The first 64 bits of the hash, five at a time, the last group padded with a zero bit */
    for (ULONG Index = 0; Index < 8; Index++)
        Bits = (Bits << 8) | Digest[Index];
    for (ULONG Index = 0; Index < PACKAGE_PUBLISHERID_MAX_LENGTH - 1; Index++)
        PublisherId[Index] = PublisherIdAlphabet[(Bits >> (59 - 5 * Index)) & 0x1F];
    PublisherId[PACKAGE_PUBLISHERID_MAX_LENGTH - 1] = PublisherIdAlphabet[(Bits << 1) & 0x1F];
    return ERROR_SUCCESS;
}

LONG
AcParseFullName(
    _In_ PCWSTR FullName,
    _Out_ PAC_FULL_NAME Parts)
{
    FullNameView<WCHAR> View;
    LONG Status;

    Status = ParseFullName(FullName, &View, &Parts->Version, &Parts->Architecture);
    if (Status != ERROR_SUCCESS)
        return Status;
    Parts->Name = View.Name;
    Parts->NameLength = View.NameLength;
    Parts->ResourceId = View.ResourceId;
    Parts->ResourceIdLength = View.ResourceIdLength;
    Parts->PublisherId = View.PublisherId;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
PackageIdFromFullName(
    _In_ PCWSTR packageFullName,
    _In_ const UINT32 flags,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) BYTE *buffer)
{
    if (flags & PACKAGE_INFORMATION_FULL)
    {
        if (!packageFullName || !bufferLength || (*bufferLength && !buffer))
            return ERROR_INVALID_PARAMETER;
        return AcFullPackageId(packageFullName, bufferLength, buffer);
    }
    return IdFromFullName(packageFullName, bufferLength, buffer);
}

extern "C"
LONG
WINAPI
PackageIdFromFullNameA(
    _In_ PCSTR packageFullName,
    _In_ const UINT32 flags,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) BYTE *buffer)
{
    if (flags & PACKAGE_INFORMATION_FULL)
        return ERROR_NOT_SUPPORTED;
    return IdFromFullName(packageFullName, bufferLength, buffer);
}

extern "C"
LONG
WINAPI
PackageFullNameFromId(
    _In_ const PACKAGE_ID *packageId,
    _Inout_ UINT32 *packageFullNameLength,
    _Out_writes_opt_(*packageFullNameLength) PWSTR packageFullName)
{
    return FullNameFromId((const IdentityRecord<WCHAR> *)packageId, packageFullNameLength, packageFullName);
}

extern "C"
LONG
WINAPI
PackageFullNameFromIdA(
    _In_ const PACKAGE_ID *packageId,
    _Inout_ UINT32 *packageFullNameLength,
    _Out_writes_opt_(*packageFullNameLength) PSTR packageFullName)
{
    return FullNameFromId((const IdentityRecord<CHAR> *)packageId, packageFullNameLength, packageFullName);
}

extern "C"
LONG
WINAPI
PackageFamilyNameFromId(
    _In_ const PACKAGE_ID *packageId,
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_writes_opt_(*packageFamilyNameLength) PWSTR packageFamilyName)
{
    return FamilyNameFromId((const IdentityRecord<WCHAR> *)packageId, packageFamilyNameLength, packageFamilyName);
}

extern "C"
LONG
WINAPI
PackageFamilyNameFromIdA(
    _In_ const PACKAGE_ID *packageId,
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_writes_opt_(*packageFamilyNameLength) PSTR packageFamilyName)
{
    return FamilyNameFromId((const IdentityRecord<CHAR> *)packageId, packageFamilyNameLength, packageFamilyName);
}

extern "C"
LONG
WINAPI
PackageFamilyNameFromFullName(
    _In_ PCWSTR packageFullName,
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_writes_opt_(*packageFamilyNameLength) PWSTR packageFamilyName)
{
    return FamilyNameFromFullName(packageFullName, packageFamilyNameLength, packageFamilyName);
}

extern "C"
LONG
WINAPI
PackageFamilyNameFromFullNameA(
    _In_ PCSTR packageFullName,
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_writes_opt_(*packageFamilyNameLength) PSTR packageFamilyName)
{
    return FamilyNameFromFullName(packageFullName, packageFamilyNameLength, packageFamilyName);
}

extern "C"
LONG
WINAPI
PackageNameAndPublisherIdFromFamilyName(
    _In_ PCWSTR packageFamilyName,
    _Inout_ UINT32 *packageNameLength,
    _Out_writes_opt_(*packageNameLength) PWSTR packageName,
    _Inout_ UINT32 *packagePublisherIdLength,
    _Out_writes_opt_(*packagePublisherIdLength) PWSTR packagePublisherId)
{
    return SplitFamilyName(packageFamilyName, packageNameLength, packageName, packagePublisherIdLength, packagePublisherId);
}

extern "C"
LONG
WINAPI
PackageNameAndPublisherIdFromFamilyNameA(
    _In_ PCSTR packageFamilyName,
    _Inout_ UINT32 *packageNameLength,
    _Out_writes_opt_(*packageNameLength) PSTR packageName,
    _Inout_ UINT32 *packagePublisherIdLength,
    _Out_writes_opt_(*packagePublisherIdLength) PSTR packagePublisherId)
{
    return SplitFamilyName(packageFamilyName, packageNameLength, packageName, packagePublisherIdLength, packagePublisherId);
}

extern "C"
LONG
WINAPI
PackagePublisherIdFromPublisher(
    _In_ PCWSTR publisher,
    _Inout_ UINT32 *publisherIdLength,
    _Out_writes_opt_(*publisherIdLength) PWSTR publisherId)
{
    ULONG Length;
    LONG Status;

    if (!MeasurePublisher(publisher, &Length) || !publisherIdLength || (*publisherIdLength && !publisherId))
        return ERROR_INVALID_PARAMETER;
    if (*publisherIdLength < PACKAGE_PUBLISHERID_MAX_LENGTH + 1)
    {
        *publisherIdLength = PACKAGE_PUBLISHERID_MAX_LENGTH + 1;
        return ERROR_INSUFFICIENT_BUFFER;
    }

    Status = AcHashPublisher(publisher, Length, publisherId);
    if (Status != ERROR_SUCCESS)
        return Status;
    publisherId[PACKAGE_PUBLISHERID_MAX_LENGTH] = UNICODE_NULL;
    *publisherIdLength = PACKAGE_PUBLISHERID_MAX_LENGTH + 1;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
VerifyPackageFullName(
    _In_ PCWSTR packageFullName)
{
    FullNameView<WCHAR> View;
    UINT32 Architecture;
    UINT64 Version;

    if (!packageFullName)
        return ERROR_INVALID_PARAMETER;
    return ParseFullName(packageFullName, &View, &Version, &Architecture);
}

extern "C"
LONG
WINAPI
VerifyPackageFullNameA(
    _In_ PCSTR packageFullName)
{
    FullNameView<CHAR> View;
    UINT32 Architecture;
    UINT64 Version;

    if (!packageFullName)
        return ERROR_INVALID_PARAMETER;
    return ParseFullName(packageFullName, &View, &Version, &Architecture);
}

extern "C"
LONG
WINAPI
VerifyPackageFamilyName(
    _In_ PCWSTR packageFamilyName)
{
    return VerifyFamilyName(packageFamilyName);
}

extern "C"
LONG
WINAPI
VerifyPackageFamilyNameA(
    _In_ PCSTR packageFamilyName)
{
    return VerifyFamilyName(packageFamilyName);
}

extern "C"
LONG
WINAPI
VerifyPackageId(
    _In_ const PACKAGE_ID *packageId)
{
    WCHAR FullName[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    UINT32 Length = RTL_NUMBER_OF(FullName);

    if (!packageId)
        return ERROR_INVALID_PARAMETER;
    return PackageFullNameFromId(packageId, &Length, FullName);
}

extern "C"
LONG
WINAPI
VerifyPackageIdA(
    _In_ const PACKAGE_ID *packageId)
{
    CHAR FullName[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    UINT32 Length = RTL_NUMBER_OF(FullName);

    if (!packageId)
        return ERROR_INVALID_PARAMETER;
    return PackageFullNameFromIdA(packageId, &Length, FullName);
}

extern "C"
LONG
WINAPI
VerifyPackageName(
    _In_ PCWSTR packageName)
{
    return VerifyName(packageName);
}

extern "C"
LONG
WINAPI
VerifyPackageNameA(
    _In_ PCSTR packageName)
{
    return VerifyName(packageName);
}

extern "C"
LONG
WINAPI
VerifyPackagePublisher(
    _In_ PCWSTR publisher,
    _Out_opt_ UINT32 *kind)
{
    return VerifyPublisher(publisher, kind);
}

extern "C"
LONG
WINAPI
VerifyPackagePublisherA(
    _In_ PCSTR publisher,
    _Out_opt_ UINT32 *kind)
{
    return VerifyPublisher(publisher, kind);
}

extern "C"
LONG
WINAPI
VerifyApplicationUserModelId(
    _In_ PCWSTR applicationUserModelId)
{
    return VerifyAumid(applicationUserModelId);
}

extern "C"
LONG
WINAPI
VerifyApplicationUserModelIdA(
    _In_ PCSTR applicationUserModelId)
{
    return VerifyAumid(applicationUserModelId);
}

extern "C"
LONG
WINAPI
VerifyPackageRelativeApplicationId(
    _In_ PCWSTR packageRelativeApplicationId)
{
    return VerifyRelativeId(packageRelativeApplicationId);
}

extern "C"
LONG
WINAPI
VerifyPackageRelativeApplicationIdA(
    _In_ PCSTR packageRelativeApplicationId)
{
    return VerifyRelativeId(packageRelativeApplicationId);
}

extern "C"
LONG
WINAPI
FormatApplicationUserModelId(
    _In_ PCWSTR packageFamilyName,
    _In_ PCWSTR packageRelativeApplicationId,
    _Inout_ UINT32 *applicationUserModelIdLength,
    _Out_writes_opt_(*applicationUserModelIdLength) PWSTR applicationUserModelId)
{
    return FormatAumid(packageFamilyName, packageRelativeApplicationId, applicationUserModelIdLength, applicationUserModelId);
}

extern "C"
LONG
WINAPI
FormatApplicationUserModelIdA(
    _In_ PCSTR packageFamilyName,
    _In_ PCSTR packageRelativeApplicationId,
    _Inout_ UINT32 *applicationUserModelIdLength,
    _Out_writes_opt_(*applicationUserModelIdLength) PSTR applicationUserModelId)
{
    return FormatAumid(packageFamilyName, packageRelativeApplicationId, applicationUserModelIdLength, applicationUserModelId);
}

extern "C"
LONG
WINAPI
ParseApplicationUserModelId(
    _In_ PCWSTR applicationUserModelId,
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_writes_opt_(*packageFamilyNameLength) PWSTR packageFamilyName,
    _Inout_ UINT32 *packageRelativeApplicationIdLength,
    _Out_writes_opt_(*packageRelativeApplicationIdLength) PWSTR packageRelativeApplicationId)
{
    return ParseAumid(applicationUserModelId, packageFamilyNameLength, packageFamilyName,
                      packageRelativeApplicationIdLength, packageRelativeApplicationId);
}

extern "C"
LONG
WINAPI
ParseApplicationUserModelIdA(
    _In_ PCSTR applicationUserModelId,
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_writes_opt_(*packageFamilyNameLength) PSTR packageFamilyName,
    _Inout_ UINT32 *packageRelativeApplicationIdLength,
    _Out_writes_opt_(*packageRelativeApplicationIdLength) PSTR packageRelativeApplicationId)
{
    return ParseAumid(applicationUserModelId, packageFamilyNameLength, packageFamilyName,
                      packageRelativeApplicationIdLength, packageRelativeApplicationId);
}

extern "C"
LONG
WINAPI
PackageSidFromFamilyName(
    _In_ PCWSTR packageFamilyName,
    _Outptr_ PSID *packageSid)
{
    if (!packageFamilyName || VerifyFamilyName(packageFamilyName) != ERROR_SUCCESS || !packageSid)
        return ERROR_INVALID_PARAMETER;
    return SidFromName(packageFamilyName, packageSid);
}

extern "C"
HRESULT
WINAPI
AppContainerDeriveSidFromMoniker(
    _In_ PCWSTR moniker,
    _Outptr_ PSID *appContainerSid)
{
    LONG Status;

    if (!moniker || !appContainerSid || wcsnlen(moniker, 0x10000) > 0xFFFF)
        return E_INVALIDARG;
    Status = SidFromName(moniker, appContainerSid);
    return HRESULT_FROM_WIN32(Status);
}
