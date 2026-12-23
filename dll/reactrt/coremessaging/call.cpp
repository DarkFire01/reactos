/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CoreUICall marshaling hosts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "call.hpp"

#include <intrin.h>
#include <cstdarg>
#include <cstring>
#include <cwchar>

namespace cm
{
    namespace
    {
        constexpr UINT32 MaxParams = 16;
        constexpr UINT32 HeaderSize = 8;
        constexpr UINT32 InlineSize = 256;
        constexpr UINT32 MaxParamLength = 0xFFFFFFFC;
        constexpr UINT32 MaxStringChars = 0x3FFFFFFE;
        constexpr UINT32 AllOnes32 = 0xFFFFFFFF;

        /* Slot value of a null entry in a string array */
        constexpr UINT64 NullSlot = ~0ull;

        /* Each parameter may add an element count after it */
        constexpr UINT32 ArgSlots = 2 * 256;

        /* The header counts DWORDs in its low 26 bits */
        constexpr UINT32 SizeFieldBits = 26;
        constexpr UINT32 SizeFieldShift = 2;

        /* Message call status codes, as 26100 numbers them */
        enum : UINT32
        {
            CodeBadBuffer = 2,
            CodeNoInterface = 3,
            CodeTooLarge = 4,
            CodeNoMethod = 5,
            CodeParamCount = 6,
            CodeBadLength = 7,
            CodeBadSizeField = 8,
            CodeNoMethodTable = 201,
            CodeBadFormat = 202,
            CodeTrailingFormat = 203,
            CodeTooManyParams = 204,
            CodeUnknownType = 205
        };

        /* 14393 used a different number for the message errors below 200 */
        UINT32
        CallCode(
            _In_ Gen Layout,
            _In_ UINT32 Code)
        {
            if (Layout == Gen::V2)
                return Code;

            switch (Code)
            {
                case CodeBadBuffer:
                    return 102;
                case CodeNoInterface:
                    return 103;
                case CodeNoMethod:
                    return 104;
                case CodeParamCount:
                    return 105;
                case CodeBadLength:
                    return 106;
            }
            return Code;
        }

        [[noreturn]] void
        CallFault()
        {
            FailFast(E_UNEXPECTED);
        }

        UINT32
        Align4(
            _In_ UINT32 Value)
        {
            return (Value + 3) & ~3u;
        }

        /* Wire size of a fixed size type, 0 for every other code */
        UINT32
        ScalarSize(
            _In_ BYTE Type)
        {
            switch (Type)
            {
                case FmtInt8:
                case FmtUInt8:
                case FmtBool:
                    return 1;
                case FmtInt16:
                case FmtUInt16:
                case FmtWChar:
                    return 2;
                case FmtInt32:
                case FmtUInt32:
                case FmtFloat:
                    return 4;
                case FmtInt64:
                case FmtUInt64:
                case FmtDouble:
                    return 8;
            }
            return 0;
        }

        /* Takes one scalar argument and returns the bits its wire slot holds */
        UINT64
        TakeScalar(
            _In_ BYTE Type,
            _Inout_ va_list *Args)
        {
            switch (Type)
            {
                case FmtFloat:
                {
                    const float Value = static_cast<float>(va_arg(*Args, double));
                    UINT32 Bits;
                    memcpy(&Bits, &Value, sizeof(Bits));
                    return Bits;
                }
                case FmtInt64:
                case FmtUInt64:
                case FmtDouble:
                    return va_arg(*Args, UINT64);
            }
            return va_arg(*Args, UINT32);
        }

        /* Character count without the terminator; false past what the wire allows */
        bool
        StringChars(
            _In_ PCWSTR Text,
            _Out_ UINT32 *Chars)
        {
            const SIZE_T Length = wcslen(Text);
            if (Length > MaxStringChars)
                return false;
            *Chars = static_cast<UINT32>(Length);
            return true;
        }

        /* Wire bytes of a string of Chars characters plus its terminator */
        bool
        StringBytes(
            _In_ UINT32 Chars,
            _Out_ UINT32 *Bytes)
        {
            const UINT64 Wide = 2ull * static_cast<UINT32>(Chars + 1);
            if (Wide > AllOnes32)
                return false;
            *Bytes = static_cast<UINT32>(Wide);
            return true;
        }

        /* Steps past one type descriptor */
        const BYTE *
        SkipType(
            _In_ const BYTE *Cursor)
        {
            if (*Cursor == FmtStruct)
                return Cursor + 3;
            if (*Cursor == FmtArray)
                return SkipType(Cursor + 1);
            return Cursor + 1;
        }

        void
        StartState(
            _Out_ CALL_STATE *State,
            _In_ IUnknown *Host,
            _In_ Gen Layout,
            _In_ USHORT InterfaceId,
            _In_ USHORT MethodId)
        {
            ZeroMemory(State, sizeof(*State));
            State->ParamIndex = AllOnes32;
            if (Layout == Gen::V1)
            {
                State->V1.Host = Host;
                State->V1.InterfaceId = InterfaceId;
                State->V1.MethodId = MethodId;
                return;
            }
            State->V2.SizeBits = SizeFieldBits;
            State->V2.SizeShift = SizeFieldShift;
            State->V2.Host = Host;
            State->V2.InterfaceId = InterfaceId;
            State->V2.MethodId = MethodId;
        }

        /*
         * Sizes the parameters of a format string. When counting, no arguments are read and
         * strings and arrays take the given maximum sizes.
         */
        class Sizer
        {
        public:
            Sizer(
                _In_ Gen Layout,
                _In_ bool Counting,
                _In_ UINT32 Chars,
                _In_ UINT32 Elements,
                _Inout_ CALL_STATE *State) : m_Layout(Layout), m_Counting(Counting), m_Chars(Chars), m_Elements(Elements), m_State(State)
            {
            }

            HRESULT
            Message(
                _In_ const BYTE *Format,
                _Inout_opt_ va_list *Args,
                _Out_writes_(MaxParams) UINT32 *Lengths,
                _Out_ UINT32 *Total)
            {
                const UINT32 Count = Format[0];
                const BYTE *Cursor = Format + 1;
                UINT32 Sum = HeaderSize;

                *Total = 0;
                if (Count > MaxParams || (Count && !m_Counting && !Args))
                    return Fail(CodeTooManyParams);

                for (m_State->ParamIndex = 0; m_State->ParamIndex < Count; m_State->ParamIndex++)
                {
                    UINT32 Length;
                    HRESULT Status = Param(&Cursor, m_Counting ? nullptr : Args, &Length);
                    if (FAILED(Status))
                        return Status;

                    Lengths[m_State->ParamIndex] = Length;
                    if (Length > MaxParamLength)
                        return Fail(CodeBadLength);
                    const UINT32 Slot = Align4(Length) + 4;
                    if (Slot < 4 || Sum + Slot < Sum)
                        return Fail(CodeBadLength);
                    Sum += Slot;
                }

                if (*Cursor)
                    return Fail(CodeTrailingFormat);
                *Total = Sum;
                return S_OK;
            }

        private:
            HRESULT
            Fail(
                _In_ UINT32 Code)
            {
                m_State->Code = CallCode(m_Layout, Code);
                return E_INVALIDARG;
            }

            /* Args is null when the parameter is only counted */
            HRESULT
            Param(
                _Inout_ const BYTE **Cursor,
                _Inout_opt_ va_list *Args,
                _Out_ UINT32 *Length)
            {
                const BYTE Type = **Cursor;

                *Cursor += 1;
                *Length = 0;
                switch (Type)
                {
                    case FmtString:
                    {
                        UINT32 Chars = m_Chars;
                        if (Args)
                        {
                            PCWSTR Text = va_arg(*Args, PCWSTR);
                            if (!Text)
                                return S_OK;
                            if (!StringChars(Text, &Chars))
                                return Fail(CodeBadLength);
                        }
                        if (!StringBytes(Chars, Length))
                            return Fail(CodeBadLength);
                        return S_OK;
                    }

                    case FmtStruct:
                    {
                        if (Args && !va_arg(*Args, const void *))
                            return E_POINTER;
                        *Length = (*Cursor)[0] | ((*Cursor)[1] << 8);
                        *Cursor += 2;
                        return S_OK;
                    }

                    case FmtReserved:
                        CallFault();

                    case FmtArray:
                    {
                        if (m_Layout == Gen::V1)
                            CallFault();

                        const void *Items = nullptr;
                        UINT32 Count = 0;
                        if (Args)
                        {
                            Items = va_arg(*Args, const void *);
                            Count = va_arg(*Args, UINT32);
                        }
                        return Array(Cursor, Items, Count, !Args, Length);
                    }
                }

                *Length = ScalarSize(Type);
                if (!*Length)
                    return Fail(CodeUnknownType);
                if (Args)
                    TakeScalar(Type, Args);
                return S_OK;
            }

            HRESULT
            Array(
                _Inout_ const BYTE **Cursor,
                _In_opt_ const void *Items,
                _In_ UINT32 Count,
                _In_ bool Counting,
                _Out_ UINT32 *Length)
            {
                if (!Items && Count)
                    return Fail(CodeBadLength);

                const UINT32 Elements = Counting ? m_Elements : Count;
                if (**Cursor != FmtString)
                {
                    UINT32 Each;
                    HRESULT Status = Param(Cursor, nullptr, &Each);
                    if (FAILED(Status))
                        return Status;
                    const UINT64 Bytes = static_cast<UINT64>(Each) * Elements;
                    if (Bytes > AllOnes32)
                        return Fail(CodeBadLength);
                    *Length = static_cast<UINT32>(Bytes);
                    return S_OK;
                }

                *Cursor += 1;
                if (!Elements)
                    return S_OK;

                /* Counting treats every slot as a present string of the maximum length */
                const PCWSTR *Strings = static_cast<const PCWSTR *>(Items);
                UINT32 Text = 0;
                for (UINT32 Index = 0; Index < Elements; Index++)
                {
                    UINT32 Chars = m_Chars;
                    if (!Counting)
                    {
                        if (!Strings[Index])
                            continue;
                        if (!StringChars(Strings[Index], &Chars))
                            return Fail(CodeBadLength);
                    }

                    UINT32 Bytes;
                    if (!StringBytes(Chars, &Bytes) || Text + Align4(Bytes) < Text)
                        return Fail(CodeBadLength);
                    Text += Align4(Bytes);
                }

                /* Count, one 8 byte slot per string, then the strings; Windows does not check this sum */
                *Length = 4 + 8 * Elements + Text;
                return S_OK;
            }

            Gen m_Layout;
            bool m_Counting;
            UINT32 m_Chars;
            UINT32 m_Elements;
            CALL_STATE *m_State;
        };

        /* String array: count, a slot per string (all ones when null), then the padded strings */
        void
        WriteStrings(
            _Out_ BYTE *Data,
            _In_reads_opt_(Count) const PCWSTR *Strings,
            _In_ UINT32 Count)
        {
            if (!Strings || !Count)
                return;

            memcpy(Data, &Count, sizeof(Count));
            BYTE *Slots = Data + sizeof(Count);
            BYTE *Text = Slots + 8ull * Count;
            for (UINT32 Index = 0; Index < Count; Index++)
            {
                const UINT64 Mark = Strings[Index] ? 0 : NullSlot;
                memcpy(Slots + 8ull * Index, &Mark, sizeof(Mark));
                if (!Strings[Index])
                    continue;

                UINT32 Chars;
                if (!StringChars(Strings[Index], &Chars))
                    CallFault();
                const UINT32 Bytes = 2 * Chars + 2;
                const UINT32 Room = Align4(Bytes);
                memcpy(Text, Strings[Index], Bytes);
                memset(Text + Bytes, 0, Room - Bytes);
                Text += Room;
            }
        }

        /* Fills a buffer the sizing pass planned */
        void
        WriteMessage(
            _Out_writes_bytes_(Total) BYTE *Buffer,
            _In_ UINT32 Total,
            _In_ USHORT InterfaceId,
            _In_ USHORT MethodId,
            _In_ const BYTE *Format,
            _In_reads_(MaxParams) const UINT32 *Lengths,
            _Inout_opt_ va_list *Args)
        {
            if (!Buffer || (Total & 3) || Total < HeaderSize)
                CallFault();

            const UINT32 SizeField = Total >> SizeFieldShift;
            const UINT32 Count = Format[0];
            const BYTE *Cursor = Format + 1;
            BYTE *Out = Buffer + HeaderSize;
            const BYTE *End = Buffer + Total;

            memcpy(Buffer, &SizeField, sizeof(SizeField));
            memcpy(Buffer + 4, &InterfaceId, sizeof(InterfaceId));
            memcpy(Buffer + 6, &MethodId, sizeof(MethodId));

            for (UINT32 Index = 0; Index < Count; Index++)
            {
                const UINT32 Length = Lengths[Index];
                const UINT32 Room = Align4(Length);
                if (static_cast<UINT64>(End - Out) < sizeof(UINT32) + static_cast<UINT64>(Room))
                    CallFault();

                memcpy(Out, &Length, sizeof(Length));
                BYTE *Data = Out + sizeof(Length);
                Out = Data + Room;

                const BYTE Type = *Cursor;
                Cursor += 1;
                switch (Type)
                {
                    case FmtString:
                    {
                        PCWSTR Text = va_arg(*Args, PCWSTR);
                        if (Text)
                            memcpy(Data, Text, Length);
                        break;
                    }

                    case FmtStruct:
                    {
                        memcpy(Data, va_arg(*Args, const void *), Length);
                        Cursor += 2;
                        break;
                    }

                    case FmtArray:
                    {
                        const void *Items = va_arg(*Args, const void *);
                        const UINT32 Elements = va_arg(*Args, UINT32);
                        if (*Cursor == FmtString)
                            WriteStrings(Data, static_cast<const PCWSTR *>(Items), Elements);
                        else if (Items)
                            memcpy(Data, Items, Length);
                        Cursor = SkipType(Cursor);
                        break;
                    }

                    default:
                    {
                        /* Narrow types still fill their whole 4 byte slot */
                        const UINT64 Bits = TakeScalar(Type, Args);
                        memcpy(Data, &Bits, Room);
                        continue;
                    }
                }
                memset(Data + Length, 0, Room - Length);
            }
        }

        HRESULT
        SendCall(
            _In_opt_ ICallSendHost *Host,
            _In_opt_ UINT64 *Address,
            _In_ UINT32 AddressType,
            _In_ USHORT InterfaceId,
            _In_ USHORT MethodId,
            _In_opt_ const BYTE *Format,
            _Inout_opt_ va_list *Args,
            _In_ Gen Layout)
        {
            if (!Host || !Format)
                return E_INVALIDARG;

            CALL_STATE State;
            UINT32 Lengths[MaxParams];
            UINT32 Total = 0;
            HRESULT Status;

            StartState(&State, Host, Layout, InterfaceId, MethodId);
            {
                Sizer Plan(Layout, false, 0, 0, &State);
                va_list Walk;
                if (Args)
                    va_copy(Walk, *Args);
                Status = Plan.Message(Format, Args ? &Walk : nullptr, Lengths, &Total);
                if (Args)
                    va_end(Walk);
            }

            /* The size field has to fit its 26 DWORD bits */
            if (SUCCEEDED(Status) && Layout == Gen::V2 && (Total >> (SizeFieldBits + SizeFieldShift)))
            {
                State.Code = CodeTooLarge;
                State.V2.SizeField = Total;
            }

            if (State.Code)
            {
                Status = Host->NotifyInvalid(&State);
                return SUCCEEDED(Status) ? E_INVALIDARG : Status;
            }
            if (FAILED(Status))
                return Status;

            void *Buffer = nullptr;
            Status = Host->AllocateBuffer(Address, AddressType, Total, &Buffer);
            if (SUCCEEDED(Status))
            {
                va_list Walk;
                if (Args)
                    va_copy(Walk, *Args);
                WriteMessage(static_cast<BYTE *>(Buffer), Total, InterfaceId, MethodId, Format, Lengths, Args ? &Walk : nullptr);
                if (Args)
                    va_end(Walk);

                Status = Host->SubmitBuffer(Address, AddressType, Buffer, Total);
                if (SUCCEEDED(Status))
                    return S_OK;
            }

            if (Buffer)
                Host->CancelBuffer(Address, AddressType, Buffer, Total);
            return Status;
        }

        /* Checks the parameters of a received message against a format string */
        class Unpacker
        {
        public:
            Unpacker(
                _In_ Gen Layout,
                _Inout_ CALL_STATE *State) : m_Layout(Layout), m_State(State)
            {
            }

            HRESULT
            Fail(
                _In_ UINT32 Code)
            {
                m_State->Code = CallCode(m_Layout, Code);
                return E_INVALIDARG;
            }

            void
            SetFormat(
                _In_ const BYTE *Format)
            {
                m_Format = Format;
            }

            /* Expected is 0 when the type has no fixed size */
            HRESULT
            Expect(
                _Inout_updates_bytes_opt_(Length) BYTE *Data,
                _In_ UINT32 Length,
                _Out_ UINT32 *Expected,
                _Out_ bool *IsArray,
                _Out_ UINT32 *Elements)
            {
                const BYTE Type = *m_Format;

                m_Format += 1;
                *Expected = 0;
                *IsArray = false;
                *Elements = 0;
                switch (Type)
                {
                    case FmtStruct:
                        *Expected = m_Format[0] | (m_Format[1] << 8);
                        m_Format += 2;
                        return S_OK;

                    case FmtString:
                        if (Data && ((Length & 1) || Data[Length - 2] || Data[Length - 1]))
                            return Fail(CodeBadFormat);
                        return S_OK;

                    case FmtReserved:
                        CallFault();

                    case FmtArray:
                        if (m_Layout == Gen::V1)
                            CallFault();
                        *IsArray = true;
                        return CountElements(Data, Length, Elements);
                }

                *Expected = ScalarSize(Type);
                if (!*Expected)
                    return Fail(CodeUnknownType);
                return S_OK;
            }

        private:
            HRESULT
            CountElements(
                _Inout_updates_bytes_opt_(Length) BYTE *Data,
                _In_ UINT32 Length,
                _Out_ UINT32 *Elements)
            {
                if (*m_Format == FmtString)
                {
                    m_Format += 1;
                    if (!Data)
                        return S_OK;
                    if (Length < sizeof(UINT32))
                        return Fail(CodeBadLength);
                    memcpy(Elements, Data, sizeof(*Elements));
                    if (!*Elements)
                        return Fail(CodeBadFormat);
                    return PointStrings(Data, Length, *Elements);
                }

                UINT32 Each;
                UINT32 Inner;
                bool Nested;
                HRESULT Status = Expect(Data, Length, &Each, &Nested, &Inner);
                if (FAILED(Status))
                    return Status;
                if (!Data)
                    return S_OK;
                if (!Each || Length % Each)
                    return Fail(CodeBadFormat);
                *Elements = Length / Each;
                return S_OK;
            }

            /* Turns the slot table into an array of string pointers in place */
            HRESULT
            PointStrings(
                _Inout_updates_bytes_(Length) BYTE *Data,
                _In_ UINT32 Length,
                _In_ UINT32 Count)
            {
                const UINT64 Table = 8ull * Count;
                if (Table > AllOnes32 || Table + sizeof(UINT32) > Length)
                    return Fail(CodeBadLength);

                UINT32 Used = static_cast<UINT32>(Table) + sizeof(UINT32);
                BYTE *Text = Data + Used;
                for (UINT32 Index = 0; Index < Count; Index++)
                {
                    UINT64 Mark;
                    PCWSTR Entry = nullptr;

                    memcpy(&Mark, Data + sizeof(UINT32) + 8ull * Index, sizeof(Mark));
                    if (Mark != NullSlot)
                    {
                        UINT32 Chars;
                        if (!FindEnd(Text, Length - Used, &Chars))
                            return Fail(CodeBadLength);
                        const UINT32 Room = Align4(2 * Chars + 2);
                        Used += Room;
                        if (Used > Length)
                            return Fail(CodeBadLength);
                        Entry = reinterpret_cast<PCWSTR>(Text);
                        Text += Room;
                    }

                    /* Slot Index was read above, so writing over its start is safe */
                    memcpy(Data + sizeof(PCWSTR) * Index, &Entry, sizeof(Entry));
                }

                if (Used != Length)
                    return Fail(CodeBadLength);
                return S_OK;
            }

            static bool
            FindEnd(
                _In_reads_bytes_(Bytes) const BYTE *Text,
                _In_ UINT32 Bytes,
                _Out_ UINT32 *Chars)
            {
                for (UINT32 Index = 0; Bytes >= 2; Index++, Bytes -= 2)
                {
                    if (!Text[2 * Index] && !Text[2 * Index + 1])
                    {
                        *Chars = Index;
                        return true;
                    }
                    if (Index + 1 > MaxStringChars)
                        return false;
                }
                return false;
            }

            Gen m_Layout;
            CALL_STATE *m_State;
            const BYTE *m_Format = nullptr;
        };

        /* Validates a received message and collects the handler arguments */
        HRESULT
        Decode(
            _In_ Gen Layout,
            _In_ const CALL_TYPES *Types,
            _In_reads_bytes_(FormatSize) const BYTE *Formats,
            _In_ UINT32 FormatSize,
            _Inout_updates_bytes_(Size) BYTE *Buffer,
            _In_ UINT32 Size,
            _Inout_ CALL_STATE *State,
            _Out_writes_(ArgSlots) void **Args,
            _Out_ const CALL_METHOD **Found)
        {
            Unpacker Reader(Layout, State);
            UINT32 SizeField;
            USHORT InterfaceId;
            USHORT MethodId;

            *Found = nullptr;
            if ((Size & 3) || Size < HeaderSize)
                return Reader.Fail(CodeBadBuffer);

            memcpy(&SizeField, Buffer, sizeof(SizeField));
            memcpy(&InterfaceId, Buffer + 4, sizeof(InterfaceId));
            memcpy(&MethodId, Buffer + 6, sizeof(MethodId));

            /* 14393 senders wrote a byte count, so only an upper bound holds for them */
            if (Layout == Gen::V2)
            {
                if (SizeField >> SizeFieldBits)
                    return Reader.Fail(CodeBadSizeField);
                if ((SizeField << SizeFieldShift) > Size)
                    return Reader.Fail(CodeBadBuffer);
            }
            else if (SizeField > Size)
            {
                return Reader.Fail(CodeBadBuffer);
            }

            const CALL_INTERFACE *Target = nullptr;
            for (UINT32 Index = 0; Index < Types->InterfaceCount; Index++)
            {
                if (Types->Interfaces[Index].InterfaceId == InterfaceId)
                {
                    Target = &Types->Interfaces[Index];
                    break;
                }
            }
            if (!Target)
                return Reader.Fail(CodeNoInterface);
            if (MethodId >= Target->MethodCount)
                return Reader.Fail(CodeNoMethod);
            if (!Target->Methods)
                return Reader.Fail(CodeNoMethodTable);

            const CALL_METHOD *Method = &Target->Methods[MethodId];
            const UINT32 Count = Method->ParamCount;
            BYTE *Cursor = Buffer + HeaderSize;
            BYTE *End = Buffer + Size;
            UINT32 Slot = 0;

            *Found = Method;
            if (Count)
            {
                if (Method->FormatOffset >= FormatSize)
                    return Reader.Fail(CodeBadFormat);
                const BYTE *Format = Formats + Method->FormatOffset;
                if (*Format != Count)
                    return Reader.Fail(CodeParamCount);
                Reader.SetFormat(Format + 1);

                for (State->ParamIndex = 0; State->ParamIndex < Count; State->ParamIndex++)
                {
                    UINT32 Length;
                    BYTE *Data = nullptr;

                    if (static_cast<SIZE_T>(End - Cursor) < sizeof(Length))
                        return Reader.Fail(CodeParamCount);
                    memcpy(&Length, Cursor, sizeof(Length));
                    Cursor += sizeof(Length);
                    if (Length > MaxParamLength)
                        return Reader.Fail(CodeBadLength);
                    if (Length)
                    {
                        if (static_cast<UINT64>(End - Cursor) < Align4(Length))
                            return Reader.Fail(CodeBadBuffer);
                        Data = Cursor;
                        Cursor += Align4(Length);
                    }

                    UINT32 Expected;
                    bool IsArray;
                    UINT32 Elements;
                    HRESULT Status = Reader.Expect(Data, Length, &Expected, &IsArray, &Elements);
                    if (FAILED(Status))
                        return Status;
                    if (Expected && Expected != Length)
                        return Reader.Fail(CodeBadLength);

                    Args[Slot] = Data;
                    Slot += 1;
                    if (IsArray)
                    {
                        Args[Slot] = reinterpret_cast<void *>(static_cast<ULONG_PTR>(Elements));
                        Slot += 1;
                    }
                }
            }

            if (Cursor != End)
                return Reader.Fail(CodeBadLength);
            return S_OK;
        }

        /* 26100 reports everything as a protocol violation; 14393 splits by code range */
        HRESULT
        ReportBadMessage(
            _In_ ICallReceiveHost *Host,
            _Inout_ CALL_STATE *State,
            _In_ Gen Layout)
        {
            const UINT32 Code = State->Code;
            HRESULT Status;

            if (Layout == Gen::V1 && Code >= 200 && Code < 300)
            {
                Status = Host->NotifyInvalid(State);
                return SUCCEEDED(Status) ? E_INVALIDARG : Status;
            }
            if (Layout == Gen::V1 && (Code < 100 || Code >= 200))
                CallFault();

            Status = Host->NotifyProtocolViolation(State);
            return SUCCEEDED(Status) ? Result(RProtocol) : Status;
        }

        /* Disconnects whoever sent the message being delivered */
        template <class SESSION, class INFO, class SENDER_INFO>
        HRESULT
        DropSender(
            _In_ SESSION *Session)
        {
            INFO *Info = nullptr;
            SENDER_INFO Sender = {};

            HRESULT Status = Session->GetMessageInfo(&Info);
            if (SUCCEEDED(Status))
                Status = Info->GetCurrentSenderInfo(&Sender);
            if (SUCCEEDED(Status))
                Status = Session->DisconnectClient(Sender.ProcessId, Sender.ThreadId);
            if (Info)
                Info->Release();
            return SUCCEEDED(Status) ? S_OK : Status;
        }

        /*
         * Send and receive host over a session endpoint or a conversation. The 14393 endpoint host
         * writes straight into the session's send buffer; every other host stages the message in
         * its inline buffer or on the heap.
         */
        class CallHost final : public ICallSendHost, public ICallReceiveHost
        {
        public:
            CallHost(
                _In_ IUnknown *Session,
                _In_opt_ IUnknown *Conversation,
                _In_ UINT32 Priority,
                _In_ Gen Layout) : m_Session(Session), m_Conversation(Conversation), m_Priority(Priority), m_Layout(Layout)
            {
                m_Session->AddRef();
                if (m_Conversation)
                    m_Conversation->AddRef();
            }

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_CallSendHost))
                    *Out = static_cast<ICallSendHost *>(this);
                else if (IsEqualIID(Iid, IID_CallReceiveHost))
                    *Out = static_cast<ICallReceiveHost *>(this);
                else
                    return E_NOINTERFACE;
                AddRef();
                return S_OK;
            }

            ULONG STDMETHODCALLTYPE
            AddRef() override
            {
                return static_cast<ULONG>(InterlockedIncrement(&m_Refs));
            }

            ULONG STDMETHODCALLTYPE
            Release() override
            {
                const LONG Left = InterlockedDecrement(&m_Refs);
                if (Left == 0)
                    delete this;
                return static_cast<ULONG>(Left);
            }

            HRESULT STDMETHODCALLTYPE
            AllocateBuffer(
                _In_ UINT64 *Address,
                _In_ UINT32 AddressType,
                _In_ UINT32 Size,
                _Outptr_ void **Buffer) override
            {
                if (!DirectEndpoint())
                    return Borrow(Size, Buffer);

                if (AddressType != AddressEndpoint)
                    CallFault();
                return SessionV1()->SendInPlaceWithPriority(static_cast<UINT32>(AddressAt(Address, 0)), m_Priority, Size, Buffer);
            }

            HRESULT STDMETHODCALLTYPE
            SubmitBuffer(
                _In_ UINT64 *Address,
                _In_ UINT32 AddressType,
                _In_ void *Buffer,
                _In_ UINT32 Size) override
            {
                HRESULT Status;

                /* The in-place message is already queued */
                if (DirectEndpoint())
                    return S_OK;

                if (m_Conversation)
                {
                    if (AddressType != AddressConversation)
                        CallFault();
                    const UINT32 Peer = static_cast<UINT32>(AddressAt(Address, 0));
                    const UINT32 Item = static_cast<UINT32>(AddressAt(Address, 1));
                    if (m_Layout == Gen::V1)
                        Status = static_cast<IConversationV1 *>(m_Conversation)->Send(Peer, Item, Buffer, Size);
                    else
                        Status = static_cast<IConversation *>(m_Conversation)->Send(Peer, Item, Buffer, Size);
                }
                else
                {
                    if (AddressType != AddressEndpoint)
                        CallFault();
                    Status = static_cast<ISession *>(m_Session)->SendWithPriority(*Address, m_Priority, Buffer, Size);
                }

                if (FAILED(Status))
                    return Status;
                GiveBack(Buffer);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            CancelBuffer(
                _In_ UINT64 *Address,
                _In_ UINT32 AddressType,
                _In_ void *Buffer,
                _In_ UINT32 Size) override
            {
                UNREFERENCED_PARAMETER(Address);
                UNREFERENCED_PARAMETER(AddressType);
                UNREFERENCED_PARAMETER(Size);

                if (DirectEndpoint())
                    return SessionV1()->CancelSendInPlace(Buffer);
                GiveBack(Buffer);
                return S_OK;
            }

            /* Codes from 200 up mean the caller's own format tables are broken */
            HRESULT STDMETHODCALLTYPE
            NotifyInvalid(
                _In_ CALL_STATE *State) override
            {
                if (State->Code >= 200 && State->Code < 300)
                    CallFault();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            NotifyProtocolViolation(
                _In_ CALL_STATE *State) override
            {
                UNREFERENCED_PARAMETER(State);

                if (m_Layout == Gen::V1)
                    return DropSender<ISessionV1, IInfoV1, SENDER_V1>(SessionV1());
                return DropSender<ISession, IInfo, SENDER>(static_cast<ISession *>(m_Session));
            }

        private:
            ~CallHost()
            {
                if (m_Conversation)
                    m_Conversation->Release();
                m_Session->Release();
            }

            bool DirectEndpoint() const { return m_Layout == Gen::V1 && !m_Conversation; }
            ISessionV1 *SessionV1() const { return static_cast<ISessionV1 *>(m_Session); }

            /* 14393 addresses are pointer sized, 26100 ones are 64 bit */
            UINT64
            AddressAt(
                _In_ const UINT64 *Address,
                _In_ ULONG Index) const
            {
                if (m_Layout == Gen::V1)
                    return reinterpret_cast<const ULONG_PTR *>(Address)[Index];
                return Address[Index];
            }

            HRESULT
            Borrow(
                _In_ UINT32 Size,
                _Outptr_ void **Buffer)
            {
                if (Size < InlineSize && !InterlockedExchange(&m_InlineBusy, 1))
                {
                    *Buffer = m_Inline;
                    return S_OK;
                }

                void *Block = HeapAlloc(GetProcessHeap(), 0, Size);
                if (!Block)
                    return E_OUTOFMEMORY;
                *Buffer = Block;
                return S_OK;
            }

            void
            GiveBack(
                _In_ void *Buffer)
            {
                if (Buffer == m_Inline)
                    InterlockedExchange(&m_InlineBusy, 0);
                else
                    HeapFree(GetProcessHeap(), 0, Buffer);
            }

            /* Same offsets as the 26100 host up to the inline buffer */
            IUnknown *m_Session;
            volatile LONG m_Refs = 0;
            volatile LONG m_InlineBusy = 0;
            alignas(8) BYTE m_Inline[InlineSize];
            IUnknown *m_Conversation;
            UINT32 m_Priority;
            Gen m_Layout;
        };

        HRESULT
        MakeHost(
            _In_ IUnknown *Session,
            _In_opt_ IUnknown *Conversation,
            _In_ UINT32 Priority,
            _In_ Gen CallerLayout,
            _Outptr_opt_ ICallSendHost **SendHost,
            _Outptr_opt_ ICallReceiveHost **ReceiveHost)
        {
            Context *Owner;
            Gen Layout;

            /* A session of this module knows its layout; anything else is taken as the caller's */
            if (!SessionFromFace(Session, &Owner, &Layout))
                Layout = CallerLayout;

            CallHost *Made = new (std::nothrow) CallHost(Session, Conversation, Priority, Layout);
            if (!Made)
                return E_OUTOFMEMORY;

            if (SendHost)
            {
                Made->AddRef();
                *SendHost = Made;
            }
            if (ReceiveHost)
            {
                Made->AddRef();
                *ReceiveHost = Made;
            }
            return S_OK;
        }

        HRESULT
        CreateEndpointHost(
            _In_opt_ IUnknown *Session,
            _In_ UINT32 Priority,
            _In_ Gen CallerLayout,
            _Outptr_opt_ ICallSendHost **SendHost,
            _Outptr_opt_ ICallReceiveHost **ReceiveHost)
        {
            if (!Session || (!SendHost && !ReceiveHost))
                return E_POINTER;
            return MakeHost(Session, nullptr, Priority, CallerLayout, SendHost, ReceiveHost);
        }
    }
}

using namespace cm;

extern "C"
HRESULT
WINAPI
CoreUICallCreateEndpointHostWithSendPriority(
    _In_opt_ IUnknown *Session,
    _In_ UINT32 Priority,
    _Outptr_opt_ ICallSendHost **SendHost,
    _Outptr_opt_ ICallReceiveHost **ReceiveHost)
{
    return CreateEndpointHost(Session, Priority, Gen::V2, SendHost, ReceiveHost);
}

extern "C"
HRESULT
WINAPI
CoreUICallCreateEndpointHost(
    _In_opt_ IUnknown *Session,
    _Outptr_opt_ ICallSendHost **SendHost,
    _Outptr_opt_ ICallReceiveHost **ReceiveHost)
{
    return CreateEndpointHost(Session, PriorityNormal, CallerGeneration(_ReturnAddress()), SendHost, ReceiveHost);
}

extern "C"
HRESULT
WINAPI
CoreUICallCreateConversationHost(
    _In_opt_ IUnknown *Session,
    _In_opt_ IUnknown *Conversation,
    _Outptr_opt_ ICallSendHost **SendHost,
    _Outptr_opt_ ICallReceiveHost **ReceiveHost)
{
    if (!Session || !Conversation || (!SendHost && !ReceiveHost))
        return E_POINTER;
    return MakeHost(Session, Conversation, 0, CallerGeneration(_ReturnAddress()), SendHost, ReceiveHost);
}

extern "C"
HRESULT
__cdecl
CoreUICallSend(
    _In_opt_ ICallSendHost *Host,
    _In_opt_ UINT64 *Address,
    _In_ UINT32 AddressType,
    _In_ USHORT InterfaceId,
    _In_ USHORT MethodId,
    _In_opt_ const BYTE *Format,
    ...)
{
    va_list Args;
    HRESULT Status;

    va_start(Args, Format);
    Status = SendCall(Host, Address, AddressType, InterfaceId, MethodId, Format, &Args, CallerGeneration(_ReturnAddress()));
    va_end(Args);
    return Status;
}

extern "C"
HRESULT
WINAPI
CoreUICallSendVaList(
    _In_opt_ ICallSendHost *Host,
    _In_opt_ UINT64 *Address,
    _In_ UINT32 AddressType,
    _In_ USHORT InterfaceId,
    _In_ USHORT MethodId,
    _In_opt_ const BYTE *Format,
    _In_opt_ va_list Args)
{
    return SendCall(Host, Address, AddressType, InterfaceId, MethodId, Format, Args ? &Args : nullptr, Gen::V2);
}

extern "C"
HRESULT
WINAPI
CoreUICallComputeMaximumMessageSize(
    _In_opt_ ICallSendHost *Host,
    _In_reads_opt_(FormatCount) const BYTE **Formats,
    _In_ UINT32 FormatCount,
    _In_ UINT32 MaxStringChars,
    _In_ UINT32 MaxArrayElements,
    _In_ UINT32 Reserved,
    _Out_opt_ UINT32 *MaxSize)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (!Host || !Formats || !MaxSize)
        return E_INVALIDARG;

    *MaxSize = 0;
    for (UINT32 Index = 0; Index < FormatCount; Index++)
    {
        CALL_STATE State;
        UINT32 Lengths[MaxParams];
        UINT32 Total;

        StartState(&State, Host, Gen::V2, 0, 0);
        Sizer Plan(Gen::V2, true, MaxStringChars, MaxArrayElements, &State);
        HRESULT Status = Plan.Message(Formats[Index], nullptr, Lengths, &Total);
        if (State.Code)
        {
            Status = Host->NotifyInvalid(&State);
            return SUCCEEDED(Status) ? E_INVALIDARG : Status;
        }
        if (FAILED(Status))
            return Status;
        if (Total > *MaxSize)
            *MaxSize = Total;
    }
    return S_OK;
}

extern "C"
HRESULT
WINAPI
CoreUICallGetAddressOfParameterInBuffer(
    _In_ const void *Buffer,
    _In_ UINT32 Size,
    _In_ UINT32 ParamIndex,
    _Outptr_ void **ParamData)
{
    const ULONG_PTR End = reinterpret_cast<ULONG_PTR>(Buffer) + Size;
    ULONG_PTR Cursor = reinterpret_cast<ULONG_PTR>(Buffer) + HeaderSize;

    if (Cursor > End)
        return E_INVALIDARG;

    /* Like Windows, the bound on the wanted parameter leaves out its length prefix */
    for (UINT32 Index = 0; ; Index++)
    {
        UINT32 Length;
        memcpy(&Length, reinterpret_cast<const void *>(Cursor), sizeof(Length));
        const UINT32 Room = (Length + 3) & ~3u;
        if (Index == ParamIndex)
        {
            if (Cursor + Room - 1 > End)
                return E_INVALIDARG;
            break;
        }
        Cursor += Room;
        Cursor += sizeof(Length);
        if (Cursor > End)
            return E_INVALIDARG;
    }

    *ParamData = reinterpret_cast<void *>(Cursor + sizeof(UINT32));
    return S_OK;
}

extern "C"
HRESULT
WINAPI
CoreUICallReceive(
    _In_opt_ ICallReceiveHost *Host,
    _In_opt_ const CALL_TYPES *Types,
    _In_reads_bytes_opt_(FormatSize) const BYTE *Formats,
    _In_ UINT32 FormatSize,
    _In_opt_ void *Context,
    _In_reads_bytes_opt_(Size) const void *Buffer,
    _In_ UINT32 Size)
{
    const Gen Layout = CallerGeneration(_ReturnAddress());

    if (!Host || !Types || !Types->InterfaceCount || !Formats)
        return E_INVALIDARG;
    /* 14393 ignores an empty message; 26100 reports it as a short buffer */
    if (!Size && Layout == Gen::V1)
        return S_OK;
    if (Size && !Buffer)
        return E_INVALIDARG;

    CALL_STATE State;
    void *Args[ArgSlots];
    const CALL_METHOD *Method;

    StartState(&State, Host, Layout, 0, 0);

    /* String arrays are rewritten into pointer arrays inside the caller's buffer */
    HRESULT Status = Decode(Layout,
                            Types,
                            Formats,
                            FormatSize,
                            static_cast<BYTE *>(const_cast<void *>(Buffer)),
                            Size,
                            &State,
                            Args,
                            &Method);
    if (State.Code)
        return ReportBadMessage(Host, &State, Layout);
    if (FAILED(Status))
        return Status;

    Status = Method->Handler(Context, Method->ParamCount ? Args : nullptr);
    return SUCCEEDED(Status) ? S_OK : Status;
}
