/*
 * PROJECT:     ReactOS Cryptography Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Core.KeyDerivationAlgorithmProvider and Core.KeyDerivationParameters
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cryptowinrt.hpp"

namespace
{
    class KdfParameters final
        : public rt::Object<KdfParameters, wscc::IKeyDerivationParameters, wscc::IKeyDerivationParameters2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.KeyDerivationParameters"; }

        KdfParameters(
            wss::IBuffer *Generic,
            UINT32 Iterations,
            wscc::Capi1KdfTargetAlgorithm Target) noexcept : m_Generic(Generic), m_Iterations(Iterations), m_Target(Target)
        {
        }

        STDMETHODIMP
        get_KdfGenericBinary(
            wss::IBuffer **Value) override
        {
            return m_Generic.CopyTo(Value);
        }

        STDMETHODIMP
        put_KdfGenericBinary(
            wss::IBuffer *Value) override
        {
            m_Generic = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_IterationCount(
            UINT32 *Value) override
        {
            *Value = m_Iterations;
            return S_OK;
        }

        STDMETHODIMP
        get_Capi1KdfTargetAlgorithm(
            wscc::Capi1KdfTargetAlgorithm *Value) override
        {
            *Value = m_Target;
            return S_OK;
        }

        STDMETHODIMP
        put_Capi1KdfTargetAlgorithm(
            wscc::Capi1KdfTargetAlgorithm Value) override
        {
            if (static_cast<UINT32>(Value) > wscc::Capi1KdfTargetAlgorithm_Aes)
                return E_INVALIDARG;
            m_Target = Value;
            return S_OK;
        }

    private:
        rt::ComPtr<wss::IBuffer> m_Generic;
        const UINT32 m_Iterations;
        wscc::Capi1KdfTargetAlgorithm m_Target;
    };

    HRESULT
    MakeParameters(
        _In_opt_ wss::IBuffer *Generic,
        _In_ UINT32 Iterations,
        _In_ wscc::Capi1KdfTargetAlgorithm Target,
        _Outptr_ wscc::IKeyDerivationParameters **Value)
    {
        return rt::MakeAs<wscc::IKeyDerivationParameters>(new (std::nothrow) KdfParameters(Generic, Iterations, Target), Value);
    }

    /* One piece of a concatenated parameter blob */
    struct Piece
    {
        BYTE *Data;
        UINT32 Size;
    };

    /* The pieces back to back in a new buffer; 0x80070216 when the total does not fit 32 bits */
    HRESULT
    JoinPieces(
        _In_reads_(Count) const Piece *Pieces,
        _In_ ULONG Count,
        _Outptr_ wss::IBuffer **Value)
    {
        UINT32 Total = 0;

        *Value = nullptr;
        for (ULONG Index = 0; Index < Count; Index++)
        {
            if (Total + Pieces[Index].Size < Total)
                return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
            Total += Pieces[Index].Size;
        }

        BYTE *Joined = static_cast<BYTE *>(CoTaskMemAlloc(Total));
        if (!Joined)
            return E_OUTOFMEMORY;

        BYTE *Cursor = Joined;
        for (ULONG Index = 0; Index < Count; Index++)
        {
            if (Pieces[Index].Size)
                CopyMemory(Cursor, Pieces[Index].Data, Pieces[Index].Size);
            Cursor += Pieces[Index].Size;
        }
        return CwWrapMemory(Joined, Total, Total, Value);
    }

    class KdfParametersFactory final
        : public rt::ActivationFactory<KdfParametersFactory, wscc::IKeyDerivationParametersStatics,
                                       wscc::IKeyDerivationParametersStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.KeyDerivationParameters"; }

        STDMETHODIMP
        BuildForPbkdf2(
            wss::IBuffer *Salt,
            UINT32 IterationCount,
            wscc::IKeyDerivationParameters **Value) override
        {
            *Value = nullptr;
            if (!Salt)
                return E_POINTER;
            return MakeParameters(Salt, IterationCount, wscc::Capi1KdfTargetAlgorithm_NotAes, Value);
        }

        /* Label, a zero byte, then the context */
        STDMETHODIMP
        BuildForSP800108(
            wss::IBuffer *Label,
            wss::IBuffer *Context,
            wscc::IKeyDerivationParameters **Value) override
        {
            static BYTE Separator = 0;
            Piece Pieces[3] = { {}, { &Separator, 1 }, {} };
            rt::ComPtr<wss::IBuffer> Joined;

            *Value = nullptr;
            if (!Label || !Context)
                return E_POINTER;

            HRESULT Status = CwReadBuffer(Label, &Pieces[0].Data, &Pieces[0].Size);
            if (SUCCEEDED(Status))
                Status = CwReadBuffer(Context, &Pieces[2].Data, &Pieces[2].Size);
            if (FAILED(Status))
                return Status;
            if (Pieces[0].Size == 0 || Pieces[2].Size == 0)
                return E_INVALIDARG;

            Status = JoinPieces(Pieces, ARRAYSIZE(Pieces), Joined.Put());
            if (FAILED(Status))
                return Status;
            return MakeParameters(Joined.Get(), 0, wscc::Capi1KdfTargetAlgorithm_NotAes, Value);
        }

        /* Algorithm id, party U and party V are required; the supplemental parts may be left out */
        STDMETHODIMP
        BuildForSP80056a(
            wss::IBuffer *AlgorithmId,
            wss::IBuffer *PartyUInfo,
            wss::IBuffer *PartyVInfo,
            wss::IBuffer *SuppPubInfo,
            wss::IBuffer *SuppPrivInfo,
            wscc::IKeyDerivationParameters **Value) override
        {
            wss::IBuffer *const Sources[] = { AlgorithmId, PartyUInfo, PartyVInfo, SuppPubInfo, SuppPrivInfo };
            Piece Pieces[ARRAYSIZE(Sources)] = {};
            rt::ComPtr<wss::IBuffer> Joined;
            HRESULT Status;

            *Value = nullptr;
            if (!AlgorithmId || !PartyUInfo || !PartyVInfo)
                return E_POINTER;

            for (ULONG Index = 0; Index < 3; Index++)
            {
                Status = CwReadBuffer(Sources[Index], &Pieces[Index].Data, &Pieces[Index].Size);
                if (FAILED(Status))
                    return Status;
            }
            if (Pieces[0].Size == 0 || Pieces[1].Size == 0 || Pieces[2].Size == 0)
                return E_INVALIDARG;

            for (ULONG Index = 3; Index < ARRAYSIZE(Sources); Index++)
            {
                Status = CwReadBuffer(Sources[Index], &Pieces[Index].Data, &Pieces[Index].Size);
                if (FAILED(Status))
                    return Status;
            }

            Status = JoinPieces(Pieces, ARRAYSIZE(Pieces), Joined.Put());
            if (FAILED(Status))
                return Status;
            return MakeParameters(Joined.Get(), 0, wscc::Capi1KdfTargetAlgorithm_NotAes, Value);
        }

        STDMETHODIMP
        BuildForCapi1Kdf(
            wscc::Capi1KdfTargetAlgorithm Target,
            wscc::IKeyDerivationParameters **Value) override
        {
            *Value = nullptr;
            return MakeParameters(nullptr, 0, Target, Value);
        }
    };

    /* A key the derivation algorithm runs on; it only derives */
    class KdfKey final : public rt::Object<KdfKey, wscc::ICryptographicKey, CwKeyOperations>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.KeyDerivationKey"; }

        KdfKey(
            IUnknown *Provider,
            PCWSTR HashName) noexcept : m_Provider(Provider), m_HashName(HashName)
        {
        }

        ~KdfKey()
        {
            if (m_Key)
                BCryptDestroyKey(m_Key);
        }

        HRESULT
        Generate(
            _In_ BCRYPT_ALG_HANDLE Algorithm,
            _In_opt_ wss::IBuffer *KeyMaterial) noexcept
        {
            BYTE *Secret;
            UINT32 SecretSize;

            const HRESULT Status = CwReadBuffer(KeyMaterial, &Secret, &SecretSize);
            if (FAILED(Status))
                return Status;

            m_Bits = SecretSize * 8;
            return CwFromStatus(BCryptGenerateSymmetricKey(Algorithm, &m_Key, nullptr, 0, Secret, SecretSize, 0));
        }

        STDMETHODIMP
        get_KeySize(
            UINT32 *Value) override
        {
            *Value = m_Bits;
            return S_OK;
        }

        /* Derivation keys never export, and leave the [out] value as it was */
        STDMETHODIMP
        ExportDefaultPrivateKeyBlobType(
            wss::IBuffer **Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        ExportPrivateKeyWithBlobType(
            wscc::CryptographicPrivateKeyBlobType BlobType,
            wss::IBuffer **Value) override
        {
            UNREFERENCED_PARAMETER(BlobType);
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        ExportDefaultPublicKeyBlobType(
            wss::IBuffer **Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        ExportPublicKeyWithBlobType(
            wscc::CryptographicPublicKeyBlobType BlobType,
            wss::IBuffer **Value) override
        {
            UNREFERENCED_PARAMETER(BlobType);
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        /*
         * Feeds CNG the hash, the generic parameter blob when there is one, and the iteration count
         * when it is not zero. A failure of the derivation itself comes back as the raw status.
         */
        STDMETHODIMP
        Derive(
            wscc::IKeyDerivationParameters *Parameters,
            UINT32 Size,
            wss::IBuffer **Result) override
        {
            rt::ComPtr<wss::IBuffer> Generic;
            rt::ComPtr<wscc::IKeyDerivationParameters2> Parameters2;
            BCryptBuffer Fields[3];
            BCryptBufferDesc List = {};
            BYTE *GenericData = nullptr;
            UINT32 GenericSize = 0;
            UINT32 Iterations = 0;
            ULONGLONG Rounds;
            ULONG Derived = 0;
            wscc::Capi1KdfTargetAlgorithm Target = wscc::Capi1KdfTargetAlgorithm_NotAes;

            *Result = nullptr;

            HRESULT Status = Parameters->get_KdfGenericBinary(Generic.Put());
            if (FAILED(Status))
                return Status;
            if (Generic)
            {
                Status = CwReadBuffer(Generic.Get(), &GenericData, &GenericSize);
                if (FAILED(Status))
                    return Status;
            }

            Status = Parameters->get_IterationCount(&Iterations);
            if (FAILED(Status))
                return Status;

            List.ulVersion = BCRYPTBUFFER_VERSION;
            List.pBuffers = Fields;
            Fields[List.cBuffers++] = { static_cast<ULONG>((wcslen(m_HashName) + 1) * sizeof(WCHAR)), KDF_HASH_ALGORITHM,
                                        const_cast<PWSTR>(m_HashName) };
            if (GenericData)
                Fields[List.cBuffers++] = { GenericSize, KDF_GENERIC_PARAMETER, GenericData };
            if (Iterations)
            {
                Rounds = Iterations;
                Fields[List.cBuffers++] = { sizeof(Rounds), KDF_ITERATION_COUNT, &Rounds };
            }

            BYTE *Output = static_cast<BYTE *>(CoTaskMemAlloc(Size));
            if (!Output)
                return E_OUTOFMEMORY;

            Status = Parameters->QueryInterface(__uuidof(wscc::IKeyDerivationParameters2), Parameters2.PutVoid());
            if (FAILED(Status))
            {
                rt::StringReference Where(L"QueryInterface");
                RoOriginateError(Status, Where.Get());
                CoTaskMemFree(Output);
                return Status;
            }

            Status = Parameters2->get_Capi1KdfTargetAlgorithm(&Target);
            if (FAILED(Status))
            {
                rt::StringReference Where(L"get_capiKdfAesFlag");
                RoOriginateError(Status, Where.Get());
                CoTaskMemFree(Output);
                return Status;
            }

            const NTSTATUS Outcome = BCryptKeyDerivation(m_Key, &List, Output, Size, &Derived,
                                                         Target == wscc::Capi1KdfTargetAlgorithm_Aes ? BCRYPT_CAPI_AES_FLAG : 0);
            if (Outcome < 0)
            {
                CoTaskMemFree(Output);
                return static_cast<HRESULT>(Outcome);
            }
            return CwWrapMemory(Output, Size, Size, Result);
        }

    private:
        const rt::ComPtr<IUnknown> m_Provider;
        const PCWSTR m_HashName;
        BCRYPT_KEY_HANDLE m_Key = nullptr;
        ULONG m_Bits = 0;
    };

    class KdfProvider final : public rt::Object<KdfProvider, wscc::IKeyDerivationAlgorithmProvider>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.KeyDerivationAlgorithmProvider"; }

        HRESULT
        Open(
            _In_opt_ HSTRING Name) noexcept
        {
            const CwAlgorithm *Entry = CwFindAlgorithm(CwFamily::Kdf, Name);
            if (!Entry)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

            const HRESULT Status = m_Algorithm.Open(Entry, Name);
            if (SUCCEEDED(Status))
                m_HashName = Entry->KdfHash;
            return Status;
        }

        STDMETHODIMP
        get_AlgorithmName(
            HSTRING *Value) override
        {
            return m_Algorithm.Name(Value);
        }

        STDMETHODIMP
        CreateKey(
            wss::IBuffer *KeyMaterial,
            wscc::ICryptographicKey **Key) override
        {
            *Key = nullptr;

            rt::ComPtr<KdfKey> Created = rt::Make<KdfKey>(Identity(), m_HashName);
            if (!Created)
                return E_OUTOFMEMORY;

            const HRESULT Status = Created->Generate(m_Algorithm.Handle(), KeyMaterial);
            if (FAILED(Status))
                return Status;
            *Key = Created.Detach();
            return S_OK;
        }

    private:
        CwOpenedAlgorithm m_Algorithm;
        PCWSTR m_HashName = nullptr;
    };

    class KdfProviderFactory final
        : public rt::ActivationFactory<KdfProviderFactory, wscc::IKeyDerivationAlgorithmProviderStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.KeyDerivationAlgorithmProvider"; }

        STDMETHODIMP
        OpenAlgorithm(
            HSTRING Algorithm,
            wscc::IKeyDerivationAlgorithmProvider **Provider) override
        {
            *Provider = nullptr;

            rt::ComPtr<KdfProvider> Created = rt::Make<KdfProvider>();
            if (!Created)
                return E_OUTOFMEMORY;

            const HRESULT Status = Created->Open(Algorithm);
            if (FAILED(Status))
                return Status;
            *Provider = Created.Detach();
            return S_OK;
        }
    };
}

HRESULT
CwCreateKdfProviderFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<KdfProviderFactory>(Factory);
}

HRESULT
CwCreateKdfParametersFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<KdfParametersFactory>(Factory);
}
