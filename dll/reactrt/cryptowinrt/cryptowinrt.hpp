/*
 * PROJECT:     ReactOS Cryptography Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of cryptowinrt.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winnls.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>
#include <bcrypt.h>
#include <robuffer.h>

#include <windows.foundation.h>
#include <windows.storage.streams.h>
#include <windows.security.cryptography.h>
#include <windows.security.cryptography.core.h>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wss = ABI::Windows::Storage::Streams;
namespace wsc = ABI::Windows::Security::Cryptography;
namespace wscc = ABI::Windows::Security::Cryptography::Core;
using Windows::Storage::Streams::IBufferByteAccess;

/* CNG values the SDK headers here leave out */
#ifndef KDF_GENERIC_PARAMETER
#define KDF_GENERIC_PARAMETER 0x11
#endif
#ifndef BCRYPT_CAPI_AES_FLAG
#define BCRYPT_CAPI_AES_FLAG 0x00000010
#endif
#ifndef BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO_VERSION
#define BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO_VERSION 1
#endif

extern "C"
ULONG
NTAPI
RtlNtStatusToDosError(
    _In_ NTSTATUS Status);

/* What a key lets CryptographicEngine do with it */
enum CwKeyUse : ULONG
{
    CwUseEncrypt = 0x01,
    CwUseDecrypt = 0x02,
    CwUseDerive = 0x10,
    CwUseSealAuthenticated = 0x20,
    CwUseOpenAuthenticated = 0x40
};

/*
 * Private entry points CryptographicEngine reaches a key through. A key answers only the
 * operations it supports; the rest fail with E_NOINTERFACE like an interface it lacks.
 */
struct __declspec(uuid("6c0e2b1d-93a4-4f5e-8b71-2d4c9a0f3e58")) __declspec(novtable) ICwKeyOperations : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Encrypt(wss::IBuffer *Data, wss::IBuffer *Iv, wss::IBuffer **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE Decrypt(wss::IBuffer *Data, wss::IBuffer *Iv, wss::IBuffer **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE Seal(wss::IBuffer *Data, wss::IBuffer *Nonce, wss::IBuffer *AuthData,
                                           wscc::IEncryptedAndAuthenticatedData **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE Open(wss::IBuffer *Data, wss::IBuffer *Nonce, wss::IBuffer *Tag,
                                           wss::IBuffer *AuthData, wss::IBuffer **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE Sign(wss::IBuffer *Data, wss::IBuffer **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE Verify(wss::IBuffer *Data, wss::IBuffer *Signature, boolean *Valid) = 0;
    virtual HRESULT STDMETHODCALLTYPE Derive(wscc::IKeyDerivationParameters *Parameters, UINT32 Size,
                                             wss::IBuffer **Result) = 0;
};

/* Default answers of ICwKeyOperations, cloaked from GetIids; a key overrides what it supports */
struct CwKeyOperations : ICwKeyOperations
{
    using RtInterface = ICwKeyOperations;
    static constexpr bool RtCloaked = true;

    STDMETHODIMP Encrypt(wss::IBuffer *, wss::IBuffer *, wss::IBuffer **) override { return E_NOINTERFACE; }
    STDMETHODIMP Decrypt(wss::IBuffer *, wss::IBuffer *, wss::IBuffer **) override { return E_NOINTERFACE; }
    STDMETHODIMP Seal(wss::IBuffer *, wss::IBuffer *, wss::IBuffer *, wscc::IEncryptedAndAuthenticatedData **) override { return E_NOINTERFACE; }
    STDMETHODIMP Open(wss::IBuffer *, wss::IBuffer *, wss::IBuffer *, wss::IBuffer *, wss::IBuffer **) override { return E_NOINTERFACE; }
    STDMETHODIMP Sign(wss::IBuffer *, wss::IBuffer **) override { return E_NOINTERFACE; }
    STDMETHODIMP Verify(wss::IBuffer *, wss::IBuffer *, boolean *) override { return E_NOINTERFACE; }
    STDMETHODIMP Derive(wscc::IKeyDerivationParameters *, UINT32, wss::IBuffer **) override { return E_NOINTERFACE; }
};

/* Kinds of algorithm names the providers accept */
enum class CwFamily : UCHAR
{
    Cipher,
    Digest,
    Kdf
};

enum class CwChain : UCHAR
{
    None,
    Cbc,
    Ecb,
    Gcm,
    Ccm
};

/* One algorithm name and the CNG algorithm behind it */
struct CwAlgorithm
{
    PCWSTR Name;
    CwFamily Family;
    PCWSTR CngId;
    CwChain Chain;
    /* BCryptOpenAlgorithmProvider flags for digests, encrypt and decrypt flags for ciphers */
    ULONG Flags;
    /* Digests: keyed (HMAC, CMAC) rather than a plain hash. KDFs: the hash it runs on */
    bool Keyed;
    PCWSTR KdfHash;
};

/* The entry Family has for Name; names match exactly, case included */
const CwAlgorithm *
CwFindAlgorithm(
    _In_ CwFamily Family,
    _In_opt_ HSTRING Name);

/* An HRESULT for a CNG status the way the runtime reports it */
HRESULT
CwFromStatus(
    _In_ NTSTATUS Status);

/* The CNG provider a provider class opened, with the name it was opened by */
class CwOpenedAlgorithm
{
public:
    CwOpenedAlgorithm() noexcept = default;
    CwOpenedAlgorithm(const CwOpenedAlgorithm &) = delete;
    CwOpenedAlgorithm &operator=(const CwOpenedAlgorithm &) = delete;

    ~CwOpenedAlgorithm()
    {
        Close();
    }

    HRESULT
    Open(
        _In_ const CwAlgorithm *Entry,
        _In_opt_ HSTRING Name) noexcept
    {
        HRESULT Status = m_Name.Duplicate(Name);
        if (FAILED(Status))
            return Status;

        Status = CwFromStatus(BCryptOpenAlgorithmProvider(&m_Handle, Entry->CngId, nullptr,
                                                          Entry->Family == CwFamily::Digest ? Entry->Flags : 0));
        if (FAILED(Status))
            Close();
        return Status;
    }

    /* A DWORD property such as the hash or block length */
    HRESULT
    Query(
        _In_ PCWSTR Property,
        _Out_ ULONG *Value) const noexcept
    {
        ULONG Copied = 0;
        return CwFromStatus(BCryptGetProperty(m_Handle, Property, reinterpret_cast<PUCHAR>(Value), sizeof(*Value), &Copied, 0));
    }

    void
    Close() noexcept
    {
        if (m_Handle)
            BCryptCloseAlgorithmProvider(m_Handle, 0);
        m_Handle = nullptr;
    }

    BCRYPT_ALG_HANDLE Handle() const noexcept { return m_Handle; }
    HRESULT Name(HSTRING *Value) const noexcept { return WindowsDuplicateString(m_Name.Get(), Value); }

private:
    rt::String m_Name;
    BCRYPT_ALG_HANDLE m_Handle = nullptr;
};

/* Bytes and length of a buffer; a null buffer reads as no bytes */
HRESULT
CwReadBuffer(
    _In_opt_ wss::IBuffer *Buffer,
    _Outptr_result_maybenull_ BYTE **Data,
    _Out_ UINT32 *Size);

/* A buffer that owns Data, CoTaskMemAlloc memory freed with it; Data is freed when this fails */
HRESULT
CwWrapMemory(
    _In_opt_ BYTE *Data,
    _In_ UINT32 Capacity,
    _In_ UINT32 Length,
    _Outptr_ wss::IBuffer **Buffer);

/* A buffer holding a copy of Size bytes */
HRESULT
CwCopyToBuffer(
    _In_reads_bytes_opt_(Size) const BYTE *Data,
    _In_ UINT32 Size,
    _Outptr_ wss::IBuffer **Buffer);

/* The HMAC or CMAC key MacAlgorithmProvider.CreateKey hands out */
HRESULT
CwCreateMacKey(
    _In_ BCRYPT_ALG_HANDLE Algorithm,
    _In_ IUnknown *Provider,
    _In_ UINT32 MacLength,
    _In_opt_ wss::IBuffer *KeyMaterial,
    _Outptr_ wscc::ICryptographicKey **Key);

/* A CryptographicHash; KeyMaterial is kept by reference and keys every hash it starts */
HRESULT
CwCreateHashObject(
    _In_ BCRYPT_ALG_HANDLE Algorithm,
    _In_ IUnknown *Provider,
    _In_ UINT32 HashLength,
    _In_opt_ wss::IBuffer *KeyMaterial,
    _Outptr_ wscc::IHashComputation **Hash);

/* Factories, one per activatable class */
HRESULT CwCreateBufferFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateEngineFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateHashNamesFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateHashProviderFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateKdfNamesFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateKdfProviderFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateKdfParametersFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateMacNamesFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateMacProviderFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateSymmetricNamesFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateSymmetricProviderFactory(IActivationFactory **Factory) noexcept;
