/*
 * PROJECT:     ReactOS Cryptography Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Core.MacAlgorithmProvider and the keys it makes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cryptowinrt.hpp"

namespace
{
    /* A MAC key keeps its own copy of the key bytes and signs through the provider's algorithm */
    class MacKey final : public rt::Object<MacKey, wscc::ICryptographicKey, CwKeyOperations>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.MacKey"; }

        MacKey(
            BCRYPT_ALG_HANDLE Algorithm,
            IUnknown *Provider,
            ULONG MacLength) noexcept : m_Algorithm(Algorithm), m_Provider(Provider), m_MacLength(MacLength)
        {
        }

        HRESULT
        TakeKey(
            _In_opt_ wss::IBuffer *KeyMaterial) noexcept
        {
            BYTE *Bytes;
            UINT32 Size;

            if (!KeyMaterial)
                return S_OK;

            const HRESULT Status = CwReadBuffer(KeyMaterial, &Bytes, &Size);
            if (FAILED(Status) || Size == 0)
                return Status;
            return CwCopyToBuffer(Bytes, Size, m_Key.Put());
        }

        STDMETHODIMP
        get_KeySize(
            UINT32 *Value) override
        {
            *Value = 0;
            if (!m_Key)
                return S_OK;
            return m_Key->get_Length(Value);
        }

        STDMETHODIMP
        ExportDefaultPrivateKeyBlobType(
            wss::IBuffer **Value) override
        {
            *Value = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        ExportPrivateKeyWithBlobType(
            wscc::CryptographicPrivateKeyBlobType BlobType,
            wss::IBuffer **Value) override
        {
            UNREFERENCED_PARAMETER(BlobType);
            *Value = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        ExportDefaultPublicKeyBlobType(
            wss::IBuffer **Value) override
        {
            *Value = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        ExportPublicKeyWithBlobType(
            wscc::CryptographicPublicKeyBlobType BlobType,
            wss::IBuffer **Value) override
        {
            UNREFERENCED_PARAMETER(BlobType);
            *Value = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        Sign(
            wss::IBuffer *Data,
            wss::IBuffer **Result) override
        {
            BYTE *Mac;

            *Result = nullptr;

            const HRESULT Status = Compute(Data, &Mac);
            if (FAILED(Status))
                return Status;
            return CwWrapMemory(Mac, m_MacLength, m_MacLength, Result);
        }

        STDMETHODIMP
        Verify(
            wss::IBuffer *Data,
            wss::IBuffer *Signature,
            boolean *Valid) override
        {
            BYTE *Expected;
            UINT32 ExpectedSize;
            BYTE *Mac;

            *Valid = FALSE;

            HRESULT Status = CwReadBuffer(Signature, &Expected, &ExpectedSize);
            if (FAILED(Status) || ExpectedSize != m_MacLength)
                return Status;

            Status = Compute(Data, &Mac);
            if (FAILED(Status))
                return Status;

            *Valid = m_MacLength == 0 || memcmp(Mac, Expected, m_MacLength) == 0;
            CoTaskMemFree(Mac);
            return S_OK;
        }

    private:
        /* The MAC of Data in new CoTaskMemAlloc memory of m_MacLength bytes */
        HRESULT
        Compute(
            _In_opt_ wss::IBuffer *Data,
            _Outptr_ BYTE **Mac) noexcept
        {
            BCRYPT_HASH_HANDLE Hash = nullptr;
            BYTE *Secret = nullptr;
            UINT32 SecretSize = 0;
            BYTE *Input;
            UINT32 InputSize;
            BYTE *Output = nullptr;

            *Mac = nullptr;

            HRESULT Status = S_OK;
            if (m_Key)
                Status = CwReadBuffer(m_Key.Get(), &Secret, &SecretSize);
            if (SUCCEEDED(Status))
                Status = CwFromStatus(BCryptCreateHash(m_Algorithm, &Hash, nullptr, 0, Secret, SecretSize, 0));
            if (SUCCEEDED(Status))
                Status = CwReadBuffer(Data, &Input, &InputSize);
            if (SUCCEEDED(Status))
            {
                Output = static_cast<BYTE *>(CoTaskMemAlloc(m_MacLength));
                if (!Output)
                    Status = E_OUTOFMEMORY;
            }
            if (SUCCEEDED(Status))
                Status = CwFromStatus(BCryptHashData(Hash, Input, InputSize, 0));
            if (SUCCEEDED(Status))
                Status = CwFromStatus(BCryptFinishHash(Hash, Output, m_MacLength, 0));

            if (Hash)
                BCryptDestroyHash(Hash);
            if (FAILED(Status))
            {
                CoTaskMemFree(Output);
                return Status;
            }
            *Mac = Output;
            return S_OK;
        }

        const BCRYPT_ALG_HANDLE m_Algorithm;
        const rt::ComPtr<IUnknown> m_Provider;
        const ULONG m_MacLength;
        rt::ComPtr<wss::IBuffer> m_Key;
    };

    class MacProvider final
        : public rt::Object<MacProvider, wscc::IMacAlgorithmProvider, wscc::IMacAlgorithmProvider2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.MacAlgorithmProvider"; }

        HRESULT
        Open(
            _In_opt_ HSTRING Name) noexcept
        {
            const CwAlgorithm *Entry = CwFindAlgorithm(CwFamily::Digest, Name);
            if (!Entry)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            if (!Entry->Keyed)
                return E_NOTIMPL;

            HRESULT Status = m_Algorithm.Open(Entry, Name);
            if (SUCCEEDED(Status))
                Status = m_Algorithm.Query(BCRYPT_HASH_LENGTH, &m_MacLength);
            return Status;
        }

        STDMETHODIMP
        get_AlgorithmName(
            HSTRING *Value) override
        {
            return m_Algorithm.Name(Value);
        }

        STDMETHODIMP
        get_MacLength(
            UINT32 *Value) override
        {
            *Value = m_MacLength;
            return S_OK;
        }

        STDMETHODIMP
        CreateKey(
            wss::IBuffer *KeyMaterial,
            wscc::ICryptographicKey **Key) override
        {
            return CwCreateMacKey(m_Algorithm.Handle(), Identity(), m_MacLength, KeyMaterial, Key);
        }

        STDMETHODIMP
        CreateHash(
            wss::IBuffer *KeyMaterial,
            wscc::IHashComputation **Value) override
        {
            *Value = nullptr;
            if (!KeyMaterial)
                return E_INVALIDARG;
            return CwCreateHashObject(m_Algorithm.Handle(), Identity(), m_MacLength, KeyMaterial, Value);
        }

    private:
        CwOpenedAlgorithm m_Algorithm;
        ULONG m_MacLength = 0;
    };

    class MacProviderFactory final
        : public rt::ActivationFactory<MacProviderFactory, wscc::IMacAlgorithmProviderStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.MacAlgorithmProvider"; }

        STDMETHODIMP
        OpenAlgorithm(
            HSTRING Algorithm,
            wscc::IMacAlgorithmProvider **Provider) override
        {
            *Provider = nullptr;

            rt::ComPtr<MacProvider> Created = rt::Make<MacProvider>();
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
CwCreateMacKey(
    _In_ BCRYPT_ALG_HANDLE Algorithm,
    _In_ IUnknown *Provider,
    _In_ UINT32 MacLength,
    _In_opt_ wss::IBuffer *KeyMaterial,
    _Outptr_ wscc::ICryptographicKey **Key)
{
    *Key = nullptr;

    rt::ComPtr<MacKey> Created = rt::Make<MacKey>(Algorithm, Provider, MacLength);
    if (!Created)
        return E_OUTOFMEMORY;

    const HRESULT Status = Created->TakeKey(KeyMaterial);
    if (FAILED(Status))
        return Status;
    *Key = Created.Detach();
    return S_OK;
}

HRESULT
CwCreateMacProviderFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<MacProviderFactory>(Factory);
}
