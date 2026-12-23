/*
 * PROJECT:     ReactOS Cryptography Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Algorithm names and the CNG algorithms behind them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cryptowinrt.hpp"

namespace
{
    constexpr CwFamily Cipher = CwFamily::Cipher;
    constexpr CwFamily Digest = CwFamily::Digest;
    constexpr CwFamily Kdf = CwFamily::Kdf;

    const CwAlgorithm Algorithms[] = {
        { L"AES_CBC", Cipher, L"AES", CwChain::Cbc, 0, false, nullptr },
        { L"AES_ECB", Cipher, L"AES", CwChain::Ecb, 0, false, nullptr },
        { L"AES_GCM", Cipher, L"AES", CwChain::Gcm, 0, false, nullptr },
        { L"AES_CCM", Cipher, L"AES", CwChain::Ccm, 0, false, nullptr },
        { L"AES_CBC_PKCS7", Cipher, L"AES", CwChain::Cbc, BCRYPT_BLOCK_PADDING, false, nullptr },
        { L"AES_ECB_PKCS7", Cipher, L"AES", CwChain::Ecb, BCRYPT_BLOCK_PADDING, false, nullptr },
        { L"3DES_CBC", Cipher, L"3DES", CwChain::Cbc, 0, false, nullptr },
        { L"3DES_ECB", Cipher, L"3DES", CwChain::Ecb, 0, false, nullptr },
        { L"3DES_CBC_PKCS7", Cipher, L"3DES", CwChain::Cbc, BCRYPT_BLOCK_PADDING, false, nullptr },
        { L"3DES_ECB_PKCS7", Cipher, L"3DES", CwChain::Ecb, BCRYPT_BLOCK_PADDING, false, nullptr },
        { L"DES_CBC", Cipher, L"DES", CwChain::Cbc, 0, false, nullptr },
        { L"DES_ECB", Cipher, L"DES", CwChain::Ecb, 0, false, nullptr },
        { L"DES_CBC_PKCS7", Cipher, L"DES", CwChain::Cbc, BCRYPT_BLOCK_PADDING, false, nullptr },
        { L"DES_ECB_PKCS7", Cipher, L"DES", CwChain::Ecb, BCRYPT_BLOCK_PADDING, false, nullptr },
        { L"RC2_CBC", Cipher, L"RC2", CwChain::Cbc, 0, false, nullptr },
        { L"RC2_ECB", Cipher, L"RC2", CwChain::Ecb, 0, false, nullptr },
        { L"RC2_CBC_PKCS7", Cipher, L"RC2", CwChain::Cbc, BCRYPT_BLOCK_PADDING, false, nullptr },
        { L"RC2_ECB_PKCS7", Cipher, L"RC2", CwChain::Ecb, BCRYPT_BLOCK_PADDING, false, nullptr },
        { L"RC4", Cipher, L"RC4", CwChain::None, 0, false, nullptr },

        { L"SHA1", Digest, L"SHA1", CwChain::None, 0, false, nullptr },
        { L"SHA256", Digest, L"SHA256", CwChain::None, 0, false, nullptr },
        { L"SHA384", Digest, L"SHA384", CwChain::None, 0, false, nullptr },
        { L"SHA512", Digest, L"SHA512", CwChain::None, 0, false, nullptr },
        { L"MD5", Digest, L"MD5", CwChain::None, 0, false, nullptr },
        { L"HMAC_SHA1", Digest, L"SHA1", CwChain::None, BCRYPT_ALG_HANDLE_HMAC_FLAG, true, nullptr },
        { L"HMAC_SHA256", Digest, L"SHA256", CwChain::None, BCRYPT_ALG_HANDLE_HMAC_FLAG, true, nullptr },
        { L"HMAC_SHA384", Digest, L"SHA384", CwChain::None, BCRYPT_ALG_HANDLE_HMAC_FLAG, true, nullptr },
        { L"HMAC_SHA512", Digest, L"SHA512", CwChain::None, BCRYPT_ALG_HANDLE_HMAC_FLAG, true, nullptr },
        { L"HMAC_MD5", Digest, L"MD5", CwChain::None, BCRYPT_ALG_HANDLE_HMAC_FLAG, true, nullptr },
        { L"AES_CMAC", Digest, L"AES-CMAC", CwChain::None, 0, true, nullptr },

        { L"PBKDF2_SHA1", Kdf, L"PBKDF2", CwChain::None, 0, false, L"SHA1" },
        { L"PBKDF2_SHA256", Kdf, L"PBKDF2", CwChain::None, 0, false, L"SHA256" },
        { L"PBKDF2_SHA384", Kdf, L"PBKDF2", CwChain::None, 0, false, L"SHA384" },
        { L"PBKDF2_SHA512", Kdf, L"PBKDF2", CwChain::None, 0, false, L"SHA512" },
        { L"PBKDF2_MD5", Kdf, L"PBKDF2", CwChain::None, 0, false, L"MD5" },
        { L"SP800_108_CTR_HMAC_SHA1", Kdf, L"SP800_108_CTR_HMAC", CwChain::None, 0, false, L"SHA1" },
        { L"SP800_108_CTR_HMAC_SHA256", Kdf, L"SP800_108_CTR_HMAC", CwChain::None, 0, false, L"SHA256" },
        { L"SP800_108_CTR_HMAC_SHA384", Kdf, L"SP800_108_CTR_HMAC", CwChain::None, 0, false, L"SHA384" },
        { L"SP800_108_CTR_HMAC_SHA512", Kdf, L"SP800_108_CTR_HMAC", CwChain::None, 0, false, L"SHA512" },
        { L"SP800_108_CTR_HMAC_MD5", Kdf, L"SP800_108_CTR_HMAC", CwChain::None, 0, false, L"MD5" },
        { L"SP800_56A_CONCAT_SHA1", Kdf, L"SP800_56A_CONCAT", CwChain::None, 0, false, L"SHA1" },
        { L"SP800_56A_CONCAT_SHA256", Kdf, L"SP800_56A_CONCAT", CwChain::None, 0, false, L"SHA256" },
        { L"SP800_56A_CONCAT_SHA384", Kdf, L"SP800_56A_CONCAT", CwChain::None, 0, false, L"SHA384" },
        { L"SP800_56A_CONCAT_SHA512", Kdf, L"SP800_56A_CONCAT", CwChain::None, 0, false, L"SHA512" },
        { L"SP800_56A_CONCAT_MD5", Kdf, L"SP800_56A_CONCAT", CwChain::None, 0, false, L"MD5" },
        { L"CAPI_KDF_SHA1", Kdf, L"CAPI_KDF", CwChain::None, 0, false, L"SHA1" },
        { L"CAPI_KDF_SHA256", Kdf, L"CAPI_KDF", CwChain::None, 0, false, L"SHA256" },
        { L"CAPI_KDF_SHA384", Kdf, L"CAPI_KDF", CwChain::None, 0, false, L"SHA384" },
        { L"CAPI_KDF_SHA512", Kdf, L"CAPI_KDF", CwChain::None, 0, false, L"SHA512" },
        { L"CAPI_KDF_MD5", Kdf, L"CAPI_KDF", CwChain::None, 0, false, L"MD5" },
    };

    /* Names getters never fail; a string that cannot be made comes back null */
    HRESULT
    GiveName(
        _In_ PCWSTR Name,
        _Out_ HSTRING *Value)
    {
        HSTRING Made = nullptr;

        if (FAILED(WindowsCreateString(Name, static_cast<UINT32>(wcslen(Name)), &Made)))
            Made = nullptr;
        *Value = Made;
        return S_OK;
    }

    class HashNamesFactory final : public rt::ActivationFactory<HashNamesFactory, wscc::IHashAlgorithmNamesStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.HashAlgorithmNames"; }

        STDMETHODIMP get_Md5(HSTRING *Value) override { return GiveName(L"MD5", Value); }
        STDMETHODIMP get_Sha1(HSTRING *Value) override { return GiveName(L"SHA1", Value); }
        STDMETHODIMP get_Sha256(HSTRING *Value) override { return GiveName(L"SHA256", Value); }
        STDMETHODIMP get_Sha384(HSTRING *Value) override { return GiveName(L"SHA384", Value); }
        STDMETHODIMP get_Sha512(HSTRING *Value) override { return GiveName(L"SHA512", Value); }
    };

    class MacNamesFactory final : public rt::ActivationFactory<MacNamesFactory, wscc::IMacAlgorithmNamesStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.MacAlgorithmNames"; }

        STDMETHODIMP get_HmacMd5(HSTRING *Value) override { return GiveName(L"HMAC_MD5", Value); }
        STDMETHODIMP get_HmacSha1(HSTRING *Value) override { return GiveName(L"HMAC_SHA1", Value); }
        STDMETHODIMP get_HmacSha256(HSTRING *Value) override { return GiveName(L"HMAC_SHA256", Value); }
        STDMETHODIMP get_HmacSha384(HSTRING *Value) override { return GiveName(L"HMAC_SHA384", Value); }
        STDMETHODIMP get_HmacSha512(HSTRING *Value) override { return GiveName(L"HMAC_SHA512", Value); }
        STDMETHODIMP get_AesCmac(HSTRING *Value) override { return GiveName(L"AES_CMAC", Value); }
    };

    class SymmetricNamesFactory final
        : public rt::ActivationFactory<SymmetricNamesFactory, wscc::ISymmetricAlgorithmNamesStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.SymmetricAlgorithmNames"; }

        STDMETHODIMP get_DesCbc(HSTRING *Value) override { return GiveName(L"DES_CBC", Value); }
        STDMETHODIMP get_DesEcb(HSTRING *Value) override { return GiveName(L"DES_ECB", Value); }
        STDMETHODIMP get_TripleDesCbc(HSTRING *Value) override { return GiveName(L"3DES_CBC", Value); }
        STDMETHODIMP get_TripleDesEcb(HSTRING *Value) override { return GiveName(L"3DES_ECB", Value); }
        STDMETHODIMP get_Rc2Cbc(HSTRING *Value) override { return GiveName(L"RC2_CBC", Value); }
        STDMETHODIMP get_Rc2Ecb(HSTRING *Value) override { return GiveName(L"RC2_ECB", Value); }
        STDMETHODIMP get_AesCbc(HSTRING *Value) override { return GiveName(L"AES_CBC", Value); }
        STDMETHODIMP get_AesEcb(HSTRING *Value) override { return GiveName(L"AES_ECB", Value); }
        STDMETHODIMP get_AesGcm(HSTRING *Value) override { return GiveName(L"AES_GCM", Value); }
        STDMETHODIMP get_AesCcm(HSTRING *Value) override { return GiveName(L"AES_CCM", Value); }
        STDMETHODIMP get_AesCbcPkcs7(HSTRING *Value) override { return GiveName(L"AES_CBC_PKCS7", Value); }
        STDMETHODIMP get_AesEcbPkcs7(HSTRING *Value) override { return GiveName(L"AES_ECB_PKCS7", Value); }
        STDMETHODIMP get_DesCbcPkcs7(HSTRING *Value) override { return GiveName(L"DES_CBC_PKCS7", Value); }
        STDMETHODIMP get_DesEcbPkcs7(HSTRING *Value) override { return GiveName(L"DES_ECB_PKCS7", Value); }
        STDMETHODIMP get_TripleDesCbcPkcs7(HSTRING *Value) override { return GiveName(L"3DES_CBC_PKCS7", Value); }
        STDMETHODIMP get_TripleDesEcbPkcs7(HSTRING *Value) override { return GiveName(L"3DES_ECB_PKCS7", Value); }
        STDMETHODIMP get_Rc2CbcPkcs7(HSTRING *Value) override { return GiveName(L"RC2_CBC_PKCS7", Value); }
        STDMETHODIMP get_Rc2EcbPkcs7(HSTRING *Value) override { return GiveName(L"RC2_ECB_PKCS7", Value); }
        STDMETHODIMP get_Rc4(HSTRING *Value) override { return GiveName(L"RC4", Value); }
    };

    class KdfNamesFactory final
        : public rt::ActivationFactory<KdfNamesFactory, wscc::IKeyDerivationAlgorithmNamesStatics,
                                       wscc::IKeyDerivationAlgorithmNamesStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.Core.KeyDerivationAlgorithmNames"; }

        STDMETHODIMP get_Pbkdf2Md5(HSTRING *Value) override { return GiveName(L"PBKDF2_MD5", Value); }
        STDMETHODIMP get_Pbkdf2Sha1(HSTRING *Value) override { return GiveName(L"PBKDF2_SHA1", Value); }
        STDMETHODIMP get_Pbkdf2Sha256(HSTRING *Value) override { return GiveName(L"PBKDF2_SHA256", Value); }
        STDMETHODIMP get_Pbkdf2Sha384(HSTRING *Value) override { return GiveName(L"PBKDF2_SHA384", Value); }
        STDMETHODIMP get_Pbkdf2Sha512(HSTRING *Value) override { return GiveName(L"PBKDF2_SHA512", Value); }
        STDMETHODIMP get_Sp800108CtrHmacMd5(HSTRING *Value) override { return GiveName(L"SP800_108_CTR_HMAC_MD5", Value); }
        STDMETHODIMP get_Sp800108CtrHmacSha1(HSTRING *Value) override { return GiveName(L"SP800_108_CTR_HMAC_SHA1", Value); }
        STDMETHODIMP get_Sp800108CtrHmacSha256(HSTRING *Value) override { return GiveName(L"SP800_108_CTR_HMAC_SHA256", Value); }
        STDMETHODIMP get_Sp800108CtrHmacSha384(HSTRING *Value) override { return GiveName(L"SP800_108_CTR_HMAC_SHA384", Value); }
        STDMETHODIMP get_Sp800108CtrHmacSha512(HSTRING *Value) override { return GiveName(L"SP800_108_CTR_HMAC_SHA512", Value); }
        STDMETHODIMP get_Sp80056aConcatMd5(HSTRING *Value) override { return GiveName(L"SP800_56A_CONCAT_MD5", Value); }
        STDMETHODIMP get_Sp80056aConcatSha1(HSTRING *Value) override { return GiveName(L"SP800_56A_CONCAT_SHA1", Value); }
        STDMETHODIMP get_Sp80056aConcatSha256(HSTRING *Value) override { return GiveName(L"SP800_56A_CONCAT_SHA256", Value); }
        STDMETHODIMP get_Sp80056aConcatSha384(HSTRING *Value) override { return GiveName(L"SP800_56A_CONCAT_SHA384", Value); }
        STDMETHODIMP get_Sp80056aConcatSha512(HSTRING *Value) override { return GiveName(L"SP800_56A_CONCAT_SHA512", Value); }
        STDMETHODIMP get_CapiKdfMd5(HSTRING *Value) override { return GiveName(L"CAPI_KDF_MD5", Value); }
        STDMETHODIMP get_CapiKdfSha1(HSTRING *Value) override { return GiveName(L"CAPI_KDF_SHA1", Value); }
        STDMETHODIMP get_CapiKdfSha256(HSTRING *Value) override { return GiveName(L"CAPI_KDF_SHA256", Value); }
        STDMETHODIMP get_CapiKdfSha384(HSTRING *Value) override { return GiveName(L"CAPI_KDF_SHA384", Value); }
        STDMETHODIMP get_CapiKdfSha512(HSTRING *Value) override { return GiveName(L"CAPI_KDF_SHA512", Value); }
    };
}

const CwAlgorithm *
CwFindAlgorithm(
    _In_ CwFamily Family,
    _In_opt_ HSTRING Name)
{
    PCWSTR Text = WindowsGetStringRawBuffer(Name, nullptr);

    for (const CwAlgorithm &Entry : Algorithms)
    {
        if (Entry.Family == Family && wcscmp(Entry.Name, Text) == 0)
            return &Entry;
    }
    return nullptr;
}

HRESULT
CwCreateHashNamesFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<HashNamesFactory>(Factory);
}

HRESULT
CwCreateMacNamesFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<MacNamesFactory>(Factory);
}

HRESULT
CwCreateSymmetricNamesFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SymmetricNamesFactory>(Factory);
}

HRESULT
CwCreateKdfNamesFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<KdfNamesFactory>(Factory);
}
