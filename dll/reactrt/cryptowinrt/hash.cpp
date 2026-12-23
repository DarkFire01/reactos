/*
 * PROJECT:     ReactOS Cryptography Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Core.HashAlgorithmProvider and Core.CryptographicHash
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cryptowinrt.hpp"

namespace
{
    /* A CNG hash, keyed with the bytes of KeyMaterial when there is one */
    HRESULT
    StartHash(
        _In_ BCRYPT_ALG_HANDLE Algorithm,
        _In_opt_ wss::IBuffer *KeyMaterial,
        _Out_ BCRYPT_HASH_HANDLE *Hash)
    {
        BYTE *Secret = nullptr;
        UINT32 SecretSize = 0;

        if (KeyMaterial)
        {
            const HRESULT Status = CwReadBuffer(KeyMaterial, &Secret, &SecretSize);
            if (FAILED(Status))
                return Status;
        }
        return CwFromStatus(BCryptCreateHash(Algorithm, Hash, nullptr, 0, Secret, SecretSize, 0));
    }

    /* Finishes Hash into a new buffer of Length bytes */
    HRESULT
    FinishToBuffer(
        _In_ BCRYPT_HASH_HANDLE Hash,
        _In_ ULONG Length,
        _Outptr_ wss::IBuffer **Value)
    {
        BYTE *Digest = static_cast<BYTE *>(CoTaskMemAlloc(Length));
        if (!Digest)
            return E_OUTOFMEMORY;

        const HRESULT Status = CwFromStatus(BCryptFinishHash(Hash, Digest, Length, 0));
        if (FAILED(Status))
        {
            CoTaskMemFree(Digest);
            return Status;
        }
        return CwWrapMemory(Digest, Length, Length, Value);
    }

    /*
     * Running hash. The CNG hash is dropped by every GetValueAndReset and started again, keyed the
     * same way, by the next call that needs one.
     */
    class HashObject final : public rt::Object<HashObject, wscc::IHashComputation>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.CryptographicHash"; }

        HashObject(
            BCRYPT_ALG_HANDLE Algorithm,
            IUnknown *Provider,
            ULONG Length,
            wss::IBuffer *KeyMaterial) noexcept
            : m_Algorithm(Algorithm), m_Provider(Provider), m_Length(Length), m_KeyMaterial(KeyMaterial)
        {
        }

        ~HashObject()
        {
            Drop();
        }

        HRESULT
        Begin() noexcept
        {
            return StartHash(m_Algorithm, m_KeyMaterial.Get(), &m_Hash);
        }

        STDMETHODIMP
        Append(
            wss::IBuffer *Data) override
        {
            BYTE *Bytes;
            UINT32 Size;

            HRESULT Status = CwReadBuffer(Data, &Bytes, &Size);
            if (FAILED(Status))
                return Status;
            if (!m_Hash)
            {
                Status = Begin();
                if (FAILED(Status))
                    return Status;
            }
            return CwFromStatus(BCryptHashData(m_Hash, Bytes, Size, 0));
        }

        STDMETHODIMP
        GetValueAndReset(
            wss::IBuffer **Value) override
        {
            HRESULT Status = S_OK;

            *Value = nullptr;
            if (!m_Hash)
            {
                Status = Begin();
                if (SUCCEEDED(Status))
                    Status = CwFromStatus(BCryptHashData(m_Hash, nullptr, 0, 0));
            }
            if (SUCCEEDED(Status))
                Status = FinishToBuffer(m_Hash, m_Length, Value);

            Drop();
            return Status;
        }

    private:
        void
        Drop() noexcept
        {
            if (m_Hash)
                BCryptDestroyHash(m_Hash);
            m_Hash = nullptr;
        }

        const BCRYPT_ALG_HANDLE m_Algorithm;
        const rt::ComPtr<IUnknown> m_Provider;
        const ULONG m_Length;
        const rt::ComPtr<wss::IBuffer> m_KeyMaterial;
        BCRYPT_HASH_HANDLE m_Hash = nullptr;
    };

    class HashProvider final : public rt::Object<HashProvider, wscc::IHashAlgorithmProvider>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.HashAlgorithmProvider"; }

        HRESULT
        Open(
            _In_opt_ HSTRING Name) noexcept
        {
            const CwAlgorithm *Entry = CwFindAlgorithm(CwFamily::Digest, Name);
            if (!Entry)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            if (Entry->Keyed)
                return E_NOTIMPL;

            HRESULT Status = m_Algorithm.Open(Entry, Name);
            if (SUCCEEDED(Status))
                Status = m_Algorithm.Query(BCRYPT_HASH_LENGTH, &m_Length);
            if (FAILED(Status))
                m_Algorithm.Close();
            return Status;
        }

        STDMETHODIMP
        get_AlgorithmName(
            HSTRING *Value) override
        {
            return m_Algorithm.Name(Value);
        }

        STDMETHODIMP
        get_HashLength(
            UINT32 *Value) override
        {
            *Value = m_Length;
            return S_OK;
        }

        STDMETHODIMP
        HashData(
            wss::IBuffer *Data,
            wss::IBuffer **Value) override
        {
            BCRYPT_HASH_HANDLE Hash = nullptr;
            BYTE *Bytes;
            UINT32 Size;

            *Value = nullptr;

            HRESULT Status = CwReadBuffer(Data, &Bytes, &Size);
            if (SUCCEEDED(Status))
                Status = StartHash(m_Algorithm.Handle(), nullptr, &Hash);
            if (SUCCEEDED(Status))
                Status = CwFromStatus(BCryptHashData(Hash, Bytes, Size, 0));
            if (SUCCEEDED(Status))
                Status = FinishToBuffer(Hash, m_Length, Value);

            if (Hash)
                BCryptDestroyHash(Hash);
            return Status;
        }

        STDMETHODIMP
        CreateHash(
            wscc::IHashComputation **Value) override
        {
            *Value = nullptr;
            return CwCreateHashObject(m_Algorithm.Handle(), Identity(), m_Length, nullptr, Value);
        }

    private:
        CwOpenedAlgorithm m_Algorithm;
        ULONG m_Length = 0;
    };

    class HashProviderFactory final
        : public rt::ActivationFactory<HashProviderFactory, wscc::IHashAlgorithmProviderStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.HashAlgorithmProvider"; }

        STDMETHODIMP
        OpenAlgorithm(
            HSTRING Algorithm,
            wscc::IHashAlgorithmProvider **Provider) override
        {
            *Provider = nullptr;

            rt::ComPtr<HashProvider> Created = rt::Make<HashProvider>();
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
CwCreateHashObject(
    _In_ BCRYPT_ALG_HANDLE Algorithm,
    _In_ IUnknown *Provider,
    _In_ UINT32 HashLength,
    _In_opt_ wss::IBuffer *KeyMaterial,
    _Outptr_ wscc::IHashComputation **Hash)
{
    *Hash = nullptr;

    rt::ComPtr<HashObject> Created = rt::Make<HashObject>(Algorithm, Provider, HashLength, KeyMaterial);
    if (!Created)
        return E_OUTOFMEMORY;

    const HRESULT Status = Created->Begin();
    if (FAILED(Status))
        return Status;
    *Hash = Created.Detach();
    return S_OK;
}

HRESULT
CwCreateHashProviderFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<HashProviderFactory>(Factory);
}
