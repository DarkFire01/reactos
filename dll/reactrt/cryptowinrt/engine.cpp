/*
 * PROJECT:     ReactOS Cryptography Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Core.CryptographicEngine
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cryptowinrt.hpp"

namespace
{
    /* The operations of a key this module made; any other key fails here with E_NOINTERFACE */
    HRESULT
    KeyOperations(
        _In_ wscc::ICryptographicKey *Key,
        _Out_ rt::ComPtr<ICwKeyOperations> &Operations)
    {
        return Key->QueryInterface(__uuidof(ICwKeyOperations), Operations.PutVoid());
    }

    /* Engine arguments are checked for null before the key is looked at */
    template <class... Arguments>
    bool
    AllPresent(
        Arguments... Present)
    {
        return ((Present != nullptr) && ...);
    }

    /*
     * Every engine call hands the work to the key. The asynchronous calls exist only for keys
     * persisted in a provider, which this module does not make.
     */
    class EngineFactory final
        : public rt::ActivationFactory<EngineFactory, wscc::ICryptographicEngineStatics, wscc::ICryptographicEngineStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.CryptographicEngine"; }

        STDMETHODIMP
        Encrypt(
            wscc::ICryptographicKey *Key,
            wss::IBuffer *Data,
            wss::IBuffer *Iv,
            wss::IBuffer **Value) override
        {
            rt::ComPtr<ICwKeyOperations> Operations;

            if (!AllPresent(Key, Data))
                return E_POINTER;
            HRESULT Status = KeyOperations(Key, Operations);
            if (SUCCEEDED(Status))
                Status = Operations->Encrypt(Data, Iv, Value);
            return Status;
        }

        STDMETHODIMP
        Decrypt(
            wscc::ICryptographicKey *Key,
            wss::IBuffer *Data,
            wss::IBuffer *Iv,
            wss::IBuffer **Value) override
        {
            rt::ComPtr<ICwKeyOperations> Operations;

            if (!AllPresent(Key, Data))
                return E_POINTER;
            HRESULT Status = KeyOperations(Key, Operations);
            if (SUCCEEDED(Status))
                Status = Operations->Decrypt(Data, Iv, Value);
            return Status;
        }

        STDMETHODIMP
        EncryptAndAuthenticate(
            wscc::ICryptographicKey *Key,
            wss::IBuffer *Data,
            wss::IBuffer *Nonce,
            wss::IBuffer *AuthenticatedData,
            wscc::IEncryptedAndAuthenticatedData **Value) override
        {
            rt::ComPtr<ICwKeyOperations> Operations;

            if (!AllPresent(Key, Data, Nonce))
                return E_POINTER;
            HRESULT Status = KeyOperations(Key, Operations);
            if (SUCCEEDED(Status))
                Status = Operations->Seal(Data, Nonce, AuthenticatedData, Value);
            return Status;
        }

        STDMETHODIMP
        DecryptAndAuthenticate(
            wscc::ICryptographicKey *Key,
            wss::IBuffer *Data,
            wss::IBuffer *Nonce,
            wss::IBuffer *AuthenticationTag,
            wss::IBuffer *AuthenticatedData,
            wss::IBuffer **Value) override
        {
            rt::ComPtr<ICwKeyOperations> Operations;

            if (!AllPresent(Key, Data, Nonce, AuthenticationTag))
                return E_POINTER;
            HRESULT Status = KeyOperations(Key, Operations);
            if (SUCCEEDED(Status))
                Status = Operations->Open(Data, Nonce, AuthenticationTag, AuthenticatedData, Value);
            return Status;
        }

        STDMETHODIMP
        Sign(
            wscc::ICryptographicKey *Key,
            wss::IBuffer *Data,
            wss::IBuffer **Value) override
        {
            return SignWith(Key, Data, Value);
        }

        STDMETHODIMP
        VerifySignature(
            wscc::ICryptographicKey *Key,
            wss::IBuffer *Data,
            wss::IBuffer *Signature,
            boolean *IsAuthenticated) override
        {
            return VerifyWith(Key, Data, Signature, IsAuthenticated);
        }

        STDMETHODIMP
        DeriveKeyMaterial(
            wscc::ICryptographicKey *Key,
            wscc::IKeyDerivationParameters *Parameters,
            UINT32 DesiredKeySize,
            wss::IBuffer **KeyMaterial) override
        {
            rt::ComPtr<ICwKeyOperations> Operations;

            if (!AllPresent(Key, Parameters))
                return E_POINTER;
            HRESULT Status = KeyOperations(Key, Operations);
            if (SUCCEEDED(Status))
                Status = Operations->Derive(Parameters, DesiredKeySize, KeyMaterial);
            return Status;
        }

        /* MAC keys sign the same way whether or not the data is already a hash */
        STDMETHODIMP
        SignHashedData(
            wscc::ICryptographicKey *Key,
            wss::IBuffer *Data,
            wss::IBuffer **Value) override
        {
            return SignWith(Key, Data, Value);
        }

        STDMETHODIMP
        VerifySignatureWithHashInput(
            wscc::ICryptographicKey *Key,
            wss::IBuffer *Data,
            wss::IBuffer *Signature,
            boolean *IsAuthenticated) override
        {
            return VerifyWith(Key, Data, Signature, IsAuthenticated);
        }

        STDMETHODIMP
        DecryptAsync(
            wscc::ICryptographicKey *Key,
            wss::IBuffer *Data,
            wss::IBuffer *Iv,
            wf::IAsyncOperation<wss::IBuffer *> **Value) override
        {
            UNREFERENCED_PARAMETER(Iv);
            UNREFERENCED_PARAMETER(Value);

            if (!AllPresent(Key, Data))
                return E_POINTER;
            return E_NOINTERFACE;
        }

        STDMETHODIMP
        SignAsync(
            wscc::ICryptographicKey *Key,
            wss::IBuffer *Data,
            wf::IAsyncOperation<wss::IBuffer *> **Value) override
        {
            UNREFERENCED_PARAMETER(Value);

            if (!AllPresent(Key, Data))
                return E_POINTER;
            return E_NOINTERFACE;
        }

        STDMETHODIMP
        SignHashedDataAsync(
            wscc::ICryptographicKey *Key,
            wss::IBuffer *Data,
            wf::IAsyncOperation<wss::IBuffer *> **Value) override
        {
            UNREFERENCED_PARAMETER(Value);

            if (!AllPresent(Key, Data))
                return E_POINTER;
            return E_NOINTERFACE;
        }

    private:
        static HRESULT
        SignWith(
            _In_opt_ wscc::ICryptographicKey *Key,
            _In_opt_ wss::IBuffer *Data,
            _Outptr_ wss::IBuffer **Value)
        {
            rt::ComPtr<ICwKeyOperations> Operations;

            if (!AllPresent(Key, Data))
                return E_POINTER;
            HRESULT Status = KeyOperations(Key, Operations);
            if (SUCCEEDED(Status))
                Status = Operations->Sign(Data, Value);
            return Status;
        }

        static HRESULT
        VerifyWith(
            _In_opt_ wscc::ICryptographicKey *Key,
            _In_opt_ wss::IBuffer *Data,
            _In_opt_ wss::IBuffer *Signature,
            _Out_ boolean *IsAuthenticated)
        {
            rt::ComPtr<ICwKeyOperations> Operations;

            if (!AllPresent(Key, Data, Signature))
                return E_POINTER;
            HRESULT Status = KeyOperations(Key, Operations);
            if (SUCCEEDED(Status))
                Status = Operations->Verify(Data, Signature, IsAuthenticated);
            return Status;
        }
    };
}

HRESULT
CwCreateEngineFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<EngineFactory>(Factory);
}
