#include "ScanSignature.h"
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <memory>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/params.h>
#endif

namespace ap1 {
bool verifyScanSignature(const ScanPublicKey& pin, const Bytes& transcript,
                         const ScanSignature& signature) noexcept {
    constexpr std::size_t limit = 2048;
    if (transcript.empty() || transcript.size() > limit) return false;
#ifdef _WIN32
    struct Handles {
        BCRYPT_ALG_HANDLE sha{}, ec{};
        BCRYPT_HASH_HANDLE hash{};
        BCRYPT_KEY_HANDLE key{};
        ~Handles() {
            if (key) BCryptDestroyKey(key);
            if (hash) BCryptDestroyHash(hash);
            if (ec) BCryptCloseAlgorithmProvider(ec, 0);
            if (sha) BCryptCloseAlgorithmProvider(sha, 0);
        }
    } h;
    struct Blob {
        BCRYPT_ECCKEY_BLOB header;
        ScanPublicKey point;
    } blob{{BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32}, pin};
    static_assert(sizeof(Blob) == sizeof(BCRYPT_ECCKEY_BLOB) + 64);
    // BCrypt takes writable pointers even for its input buffers.
    std::array<UCHAR, limit> input;
    std::memcpy(input.data(), transcript.data(), transcript.size());
    auto sig = signature;
    D digest{};
    return BCryptOpenAlgorithmProvider(&h.sha, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
           BCryptCreateHash(h.sha, &h.hash, nullptr, 0, nullptr, 0, 0) >= 0 &&
           BCryptHashData(h.hash, input.data(), static_cast<ULONG>(transcript.size()), 0) >= 0 &&
           BCryptFinishHash(h.hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0 &&
           BCryptOpenAlgorithmProvider(&h.ec, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) >= 0 &&
           BCryptImportKeyPair(h.ec, nullptr, BCRYPT_ECCPUBLIC_BLOB, &h.key,
                               reinterpret_cast<PUCHAR>(&blob), static_cast<ULONG>(sizeof(blob)), 0) >= 0 &&
           BCryptVerifySignature(h.key, nullptr, digest.data(), static_cast<ULONG>(digest.size()),
                                 sig.data(), static_cast<ULONG>(sig.size()), 0) == 0;
#else
    using Context = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;
    Context importer(EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr), EVP_PKEY_CTX_free);
    if (!importer || EVP_PKEY_fromdata_init(importer.get()) != 1) return false;
    char curve[] = "prime256v1";
    unsigned char point[65] = {4}; // SEC1 uncompressed point
    std::memcpy(point + 1, pin.data(), pin.size());
    OSSL_PARAM params[] = {
        OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME, curve, 0),
        OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY, point, sizeof(point)),
        OSSL_PARAM_construct_end()
    };
    EVP_PKEY* raw = nullptr;
    int status = EVP_PKEY_fromdata(importer.get(), &raw, EVP_PKEY_PUBLIC_KEY, params);
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(raw, EVP_PKEY_free);
    if (status != 1 || !key) return false;
    Context check(EVP_PKEY_CTX_new_from_pkey(nullptr, key.get(), nullptr), EVP_PKEY_CTX_free);
    if (!check || EVP_PKEY_public_check(check.get()) != 1) return false;

    // EVP expects DER. Delegate both the conversion and verification to OpenSSL.
    std::unique_ptr<ECDSA_SIG, decltype(&ECDSA_SIG_free)> sig(ECDSA_SIG_new(), ECDSA_SIG_free);
    using Number = std::unique_ptr<BIGNUM, decltype(&BN_free)>;
    Number r(BN_bin2bn(signature.data(), 32, nullptr), BN_free);
    Number s(BN_bin2bn(signature.data() + 32, 32, nullptr), BN_free);
    if (!sig || !r || !s || ECDSA_SIG_set0(sig.get(), r.get(), s.get()) != 1) return false;
    r.release();
    s.release();
    unsigned char der[72];
    const int size = i2d_ECDSA_SIG(sig.get(), nullptr);
    if (size <= 0 || size > static_cast<int>(sizeof(der))) return false;
    unsigned char* out = der;
    if (i2d_ECDSA_SIG(sig.get(), &out) != size) return false;
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> md(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    return md && EVP_DigestVerifyInit(md.get(), nullptr, EVP_sha256(), nullptr, key.get()) == 1 &&
           EVP_DigestVerify(md.get(), der, static_cast<std::size_t>(size),
                            transcript.data(), transcript.size()) == 1;
#endif
}
} // namespace ap1
