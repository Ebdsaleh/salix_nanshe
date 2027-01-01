#pragma once
// Linux fixtures only. New ephemeral key or owned disposable test key.
#include "ScanSignature.h"
#include <cstring>
#include <memory>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>

namespace ap1 {
class ScanTestKey {
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key{
        nullptr, EVP_PKEY_free};
public:
    ScanTestKey() : ScanTestKey(EVP_EC_gen("prime256v1")) {}
    explicit ScanTestKey(EVP_PKEY* owned) : key(owned, EVP_PKEY_free) {
        if (!key || EVP_PKEY_is_a(key.get(), "EC") != 1 || EVP_PKEY_get_bits(key.get()) != 256) throw std::runtime_error("fixture key generation");
    }
    ScanPublicKey publicKey() const {
        unsigned char point[65];
        std::size_t n = 0;
        if (EVP_PKEY_get_octet_string_param(key.get(), OSSL_PKEY_PARAM_PUB_KEY, point,
                                            sizeof(point), &n) != 1 ||
            n != sizeof(point) || point[0] != 4)
            throw std::runtime_error("fixture public key");
        ScanPublicKey result{};
        std::memcpy(result.data(), point + 1, result.size());
        return result;
    }
    ScanSignature sign(const Bytes& message) const {
        std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> md(EVP_MD_CTX_new(), EVP_MD_CTX_free);
        unsigned char der[72];
        std::size_t size = sizeof(der);
        if (!md || EVP_DigestSignInit(md.get(), nullptr, EVP_sha256(), nullptr, key.get()) != 1 ||
            EVP_DigestSign(md.get(), der, &size, message.data(), message.size()) != 1 ||
            size > sizeof(der)) throw std::runtime_error("fixture signing");
        const unsigned char* cursor = der;
        std::unique_ptr<ECDSA_SIG, decltype(&ECDSA_SIG_free)> parsed(
            d2i_ECDSA_SIG(nullptr, &cursor, static_cast<long>(size)), ECDSA_SIG_free);
        ScanSignature result{};
        if (!parsed || cursor != der + size ||
            BN_bn2binpad(ECDSA_SIG_get0_r(parsed.get()), result.data(), 32) != 32 ||
            BN_bn2binpad(ECDSA_SIG_get0_s(parsed.get()), result.data() + 32, 32) != 32)
            throw std::runtime_error("fixture signature encoding");
        return result;
    }
};
} // namespace ap1
