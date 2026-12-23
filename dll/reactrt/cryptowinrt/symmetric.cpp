/*
 * PROJECT:     ReactOS Cryptography Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Core.SymmetricKeyAlgorithmProvider and symmetric keys
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cryptowinrt.hpp"

namespace
{
    /* Result of EncryptAndAuthenticate: the cipher text and the tag, either of which may be null */
    class SealedData final : public rt::Object<SealedData, wscc::IEncryptedAndAuthenticatedData>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.EncryptedAndAuthenticatedData"; }

        SealedData(
            wss::IBuffer *Encrypted,
            wss::IBuffer *Tag) noexcept : m_Encrypted(Encrypted), m_Tag(Tag)
        {
        }

        STDMETHODIMP
        get_EncryptedData(
            wss::IBuffer **Value) override
        {
            return m_Encrypted.CopyTo(Value);
        }

        STDMETHODIMP
        get_AuthenticationTag(
            wss::IBuffer **Value) override
        {
            return m_Tag.CopyTo(Value);
        }

    private:
        const rt::ComPtr<wss::IBuffer> m_Encrypted;
        const rt::ComPtr<wss::IBuffer> m_Tag;
    };

    /* Bytes of an optional buffer in the types the CNG mode info uses */
    HRESULT
    ReadAuthField(
        _In_opt_ wss::IBuffer *Buffer,
        _Outptr_result_maybenull_ PUCHAR *Data,
        _Out_ ULONG *Size)
    {
        UINT32 Length;

        const HRESULT Status = CwReadBuffer(Buffer, Data, &Length);
        *Size = Length;
        return Status;
    }

    /* Mode info for GCM and CCM with the version set and nothing else filled in */
    VOID
    InitAuthInfo(
        _Out_ BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO *Info)
    {
        ZeroMemory(Info, sizeof(*Info));
        Info->cbSize = sizeof(*Info);
        Info->dwInfoVersion = BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO_VERSION;
    }

    /* Encrypt or decrypt as CNG does: ask for the size, then run into memory of that size */
    template <class Operation>
    HRESULT
    RunCipher(
        _In_ Operation Run,
        _Outptr_ wss::IBuffer **Value)
    {
        ULONG Needed = 0;
        ULONG Produced = 0;

        HRESULT Status = CwFromStatus(Run(nullptr, 0, &Needed));
        if (FAILED(Status))
            return Status;

        BYTE *Output = static_cast<BYTE *>(CoTaskMemAlloc(Needed));
        if (!Output)
            return E_OUTOFMEMORY;

        Status = CwFromStatus(Run(Output, Needed, &Produced));
        if (FAILED(Status))
        {
            CoTaskMemFree(Output);
            return Status;
        }
        return CwWrapMemory(Output, Needed, Produced, Value);
    }

    class SymmetricKey final : public rt::Object<SymmetricKey, wscc::ICryptographicKey, CwKeyOperations>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.SymmetricKey"; }

        SymmetricKey(
            IUnknown *Provider,
            ULONG Flags,
            ULONG TagLength,
            ULONG Uses) noexcept : m_Provider(Provider), m_Flags(Flags), m_TagLength(TagLength), m_Uses(Uses)
        {
        }

        ~SymmetricKey()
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

        /* Symmetric keys never export, and leave the [out] value as it was */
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

        STDMETHODIMP
        Encrypt(
            wss::IBuffer *Data,
            wss::IBuffer *Iv,
            wss::IBuffer **Result) override
        {
            return Transform(true, Data, Iv, Result);
        }

        STDMETHODIMP
        Decrypt(
            wss::IBuffer *Data,
            wss::IBuffer *Iv,
            wss::IBuffer **Result) override
        {
            return Transform(false, Data, Iv, Result);
        }

        STDMETHODIMP
        Seal(
            wss::IBuffer *Data,
            wss::IBuffer *Nonce,
            wss::IBuffer *AuthData,
            wscc::IEncryptedAndAuthenticatedData **Result) override
        {
            BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO Info;
            rt::ComPtr<wss::IBuffer> Tag;
            rt::ComPtr<wss::IBuffer> Encrypted;
            BYTE *Input;
            UINT32 InputSize;

            *Result = nullptr;
            if (!(m_Uses & CwUseSealAuthenticated))
                return E_NOTIMPL;

            HRESULT Status = CwReadBuffer(Data, &Input, &InputSize);
            if (FAILED(Status))
                return Status;
            if (m_TagLength == 0)
                return E_UNEXPECTED;

            /* CNG writes the tag straight into the buffer handed back */
            BYTE *TagBytes = static_cast<BYTE *>(CoTaskMemAlloc(m_TagLength));
            if (!TagBytes)
                return E_OUTOFMEMORY;
            Status = CwWrapMemory(TagBytes, m_TagLength, m_TagLength, Tag.Put());
            if (FAILED(Status))
                return Status;

            InitAuthInfo(&Info);
            Status = ReadAuthField(Nonce, &Info.pbNonce, &Info.cbNonce);
            if (SUCCEEDED(Status))
                Status = ReadAuthField(AuthData, &Info.pbAuthData, &Info.cbAuthData);
            if (FAILED(Status))
                return Status;
            Info.pbTag = TagBytes;
            Info.cbTag = m_TagLength;

            Status = RunCipher(
                [&](PUCHAR Output, ULONG OutputSize, ULONG *Size)
                {
                    return BCryptEncrypt(m_Key, Input, InputSize, &Info, nullptr, 0, Output, OutputSize, Size, m_Flags);
                },
                Encrypted.Put());
            if (FAILED(Status))
                return Status;

            return rt::MakeAs<wscc::IEncryptedAndAuthenticatedData>(new (std::nothrow) SealedData(Encrypted.Get(), Tag.Get()),
                                                                    Result);
        }

        STDMETHODIMP
        Open(
            wss::IBuffer *Data,
            wss::IBuffer *Nonce,
            wss::IBuffer *Tag,
            wss::IBuffer *AuthData,
            wss::IBuffer **Result) override
        {
            BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO Info;
            BYTE *Input;
            UINT32 InputSize;

            *Result = nullptr;
            if (!(m_Uses & CwUseOpenAuthenticated))
                return E_NOTIMPL;

            HRESULT Status = CwReadBuffer(Data, &Input, &InputSize);
            if (FAILED(Status))
                return Status;

            InitAuthInfo(&Info);
            Status = ReadAuthField(Nonce, &Info.pbNonce, &Info.cbNonce);
            if (SUCCEEDED(Status))
                Status = ReadAuthField(Tag, &Info.pbTag, &Info.cbTag);
            if (FAILED(Status))
                return Status;
            if (Info.cbTag != m_TagLength)
                return E_INVALIDARG;

            Status = ReadAuthField(AuthData, &Info.pbAuthData, &Info.cbAuthData);
            if (FAILED(Status))
                return Status;

            return RunCipher(
                [&](PUCHAR Output, ULONG OutputSize, ULONG *Size)
                {
                    return BCryptDecrypt(m_Key, Input, InputSize, &Info, nullptr, 0, Output, OutputSize, Size, m_Flags);
                },
                Result);
        }

    private:
        HRESULT
        Transform(
            _In_ bool Encrypting,
            _In_opt_ wss::IBuffer *Data,
            _In_opt_ wss::IBuffer *Iv,
            _Outptr_ wss::IBuffer **Result) noexcept
        {
            BYTE *Input;
            UINT32 InputSize;
            BYTE *IvBytes = nullptr;
            UINT32 IvSize = 0;
            BYTE *IvCopy = nullptr;

            *Result = nullptr;
            if (!(m_Uses & (Encrypting ? CwUseEncrypt : CwUseDecrypt)))
                return E_NOTIMPL;

            HRESULT Status = CwReadBuffer(Data, &Input, &InputSize);
            if (FAILED(Status))
                return Status;

            /* CNG updates the IV it is given, so it works on a copy of the caller's */
            if (Iv)
            {
                Status = CwReadBuffer(Iv, &IvBytes, &IvSize);
                if (FAILED(Status))
                    return Status;
                if (IvSize)
                {
                    IvCopy = static_cast<BYTE *>(CoTaskMemAlloc(IvSize));
                    if (!IvCopy)
                        return E_OUTOFMEMORY;
                    CopyMemory(IvCopy, IvBytes, IvSize);
                }
            }

            Status = RunCipher(
                [&](PUCHAR Output, ULONG OutputSize, ULONG *Size)
                {
                    if (Encrypting)
                        return BCryptEncrypt(m_Key, Input, InputSize, nullptr, IvCopy, IvSize, Output, OutputSize, Size, m_Flags);
                    return BCryptDecrypt(m_Key, Input, InputSize, nullptr, IvCopy, IvSize, Output, OutputSize, Size, m_Flags);
                },
                Result);

            CoTaskMemFree(IvCopy);
            return Status;
        }

        const rt::ComPtr<IUnknown> m_Provider;
        const ULONG m_Flags;
        const ULONG m_TagLength;
        const ULONG m_Uses;
        BCRYPT_KEY_HANDLE m_Key = nullptr;
        ULONG m_Bits = 0;
    };

    class SymmetricProvider final : public rt::Object<SymmetricProvider, wscc::ISymmetricKeyAlgorithmProvider>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.SymmetricKeyAlgorithmProvider"; }

        HRESULT
        Open(
            _In_opt_ HSTRING Name) noexcept
        {
            const CwAlgorithm *Entry = CwFindAlgorithm(CwFamily::Cipher, Name);
            if (!Entry)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

            HRESULT Status = m_Algorithm.Open(Entry, Name);
            if (FAILED(Status))
                return Status;
            m_Entry = Entry;

            if (Entry->Chain != CwChain::None)
            {
                PCWSTR Mode = ChainName(Entry->Chain);
                Status = CwFromStatus(BCryptSetProperty(m_Algorithm.Handle(), BCRYPT_CHAINING_MODE,
                                                        reinterpret_cast<PUCHAR>(const_cast<PWSTR>(Mode)),
                                                        static_cast<ULONG>((wcslen(Mode) + 1) * sizeof(WCHAR)), 0));
                if (FAILED(Status))
                    return Status;
            }

            Status = m_Algorithm.Query(BCRYPT_BLOCK_LENGTH, &m_BlockLength);
            if (FAILED(Status) || !Authenticated())
                return Status;

            BCRYPT_AUTH_TAG_LENGTHS_STRUCT Lengths = {};
            ULONG Copied = 0;
            Status = CwFromStatus(BCryptGetProperty(m_Algorithm.Handle(), BCRYPT_AUTH_TAG_LENGTH,
                                                    reinterpret_cast<PUCHAR>(&Lengths), sizeof(Lengths), &Copied, 0));
            if (SUCCEEDED(Status))
                m_TagLength = Lengths.dwMaxLength;
            return Status;
        }

        STDMETHODIMP
        get_AlgorithmName(
            HSTRING *Value) override
        {
            return m_Algorithm.Name(Value);
        }

        STDMETHODIMP
        get_BlockLength(
            UINT32 *Value) override
        {
            *Value = m_BlockLength;
            return S_OK;
        }

        STDMETHODIMP
        CreateSymmetricKey(
            wss::IBuffer *KeyMaterial,
            wscc::ICryptographicKey **Key) override
        {
            *Key = nullptr;

            const ULONG Uses = Authenticated() ? (CwUseSealAuthenticated | CwUseOpenAuthenticated) : (CwUseEncrypt | CwUseDecrypt);
            rt::ComPtr<SymmetricKey> Created = rt::Make<SymmetricKey>(Identity(), m_Entry->Flags, m_TagLength, Uses);
            if (!Created)
                return E_OUTOFMEMORY;

            const HRESULT Status = Created->Generate(m_Algorithm.Handle(), KeyMaterial);
            if (FAILED(Status))
                return Status;
            *Key = Created.Detach();
            return S_OK;
        }

    private:
        static PCWSTR
        ChainName(
            _In_ CwChain Chain)
        {
            switch (Chain)
            {
                case CwChain::Cbc:
                    return BCRYPT_CHAIN_MODE_CBC;
                case CwChain::Ecb:
                    return BCRYPT_CHAIN_MODE_ECB;
                case CwChain::Gcm:
                    return BCRYPT_CHAIN_MODE_GCM;
                case CwChain::Ccm:
                    return BCRYPT_CHAIN_MODE_CCM;
                default:
                    return BCRYPT_CHAIN_MODE_NA;
            }
        }

        bool Authenticated() const noexcept { return m_Entry->Chain == CwChain::Gcm || m_Entry->Chain == CwChain::Ccm; }

        CwOpenedAlgorithm m_Algorithm;
        const CwAlgorithm *m_Entry = nullptr;
        ULONG m_BlockLength = 0;
        ULONG m_TagLength = 0;
    };

    class SymmetricProviderFactory final
        : public rt::ActivationFactory<SymmetricProviderFactory, wscc::ISymmetricKeyAlgorithmProviderStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.SymmetricKeyAlgorithmProvider"; }

        STDMETHODIMP
        OpenAlgorithm(
            HSTRING Algorithm,
            wscc::ISymmetricKeyAlgorithmProvider **Provider) override
        {
            *Provider = nullptr;

            rt::ComPtr<SymmetricProvider> Created = rt::Make<SymmetricProvider>();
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
CwCreateSymmetricProviderFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SymmetricProviderFactory>(Factory);
}
