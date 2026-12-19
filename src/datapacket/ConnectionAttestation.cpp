#include <datapacket/ConnectionAttestation.h>
#include <datapacket/RedirectPolicy.h>
#include <array>
#include <utility>
namespace salix::datapacket {
namespace {
constexpr std::size_t MaxContentBytes = 1024u * 1024u;
constexpr std::size_t MaxUrlBytes = 2048;
constexpr std::size_t MaxIpBytes = 45;
constexpr std::size_t MaxMimeBytes = 96;
void u8(std::vector<std::uint8_t>& o, std::uint8_t v) { o.push_back(v); }
void u16(std::vector<std::uint8_t>& o, std::uint16_t v) {
    for (unsigned i = 0; i < 2; ++i) o.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
void u32(std::vector<std::uint8_t>& o, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) o.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
void u64(std::vector<std::uint8_t>& o, std::uint64_t v) {
    for (unsigned i = 0; i < 8; ++i) o.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
bool str16(std::vector<std::uint8_t>& o, const std::string& s, std::size_t max) {
    if (s.size() > max) return false;
    u16(o, static_cast<std::uint16_t>(s.size()));
    o.insert(o.end(), s.begin(), s.end());
    return true;
}
void wipe(std::vector<std::uint8_t>& bytes) noexcept {
    volatile std::uint8_t* p = bytes.data(); // best effort; not a guarantee
    for (std::size_t i = 0; i < bytes.size(); ++i) p[i] = 0;
}
bool ct_equal(const Digest& a, const Digest& b) noexcept {
    std::uint8_t diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        diff = static_cast<std::uint8_t>(diff | (a[i] ^ b[i]));
    return diff == 0;
}
} // namespace

Digest hmac_sha256(const std::vector<std::uint8_t>& key,
                   const std::vector<std::uint8_t>& message) {
    std::array<std::uint8_t, 64> k{};
    if (key.size() > k.size()) {
        const Digest d = sha256(key);
        for (std::size_t i = 0; i < d.size(); ++i) k[i] = d[i];
    } else {
        for (std::size_t i = 0; i < key.size(); ++i) k[i] = key[i];
    }
    std::vector<std::uint8_t> inner(k.size());
    for (std::size_t i = 0; i < k.size(); ++i) inner[i] = static_cast<std::uint8_t>(k[i] ^ 0x36);
    inner.insert(inner.end(), message.begin(), message.end());
    const Digest ih = sha256(inner);
    std::vector<std::uint8_t> outer(k.size());
    for (std::size_t i = 0; i < k.size(); ++i) outer[i] = static_cast<std::uint8_t>(k[i] ^ 0x5c);
    outer.insert(outer.end(), ih.begin(), ih.end());
    return sha256(outer);
}

bool encode_attestation_body(const ConnectionAttestation& a, std::vector<std::uint8_t>& out) {
    out.clear();
    const auto& o = a.observed;
    if (o.hops.empty() || o.hops.size() > MaxAttestedHops || a.content_size > MaxContentBytes)
        return false;
    out.insert(out.end(), {'N', 'A', 'T', '1'});
    u16(out, 4); // body version (2 added issued_at_ms; 3 per-hop resolved/dialed times; 4 per-hop redirect status and Location)
    u16(out, static_cast<std::uint16_t>(o.hops.size()));
    u64(out, o.manifest_id); u64(out, o.correlation_id); u64(out, o.item_id);
    u64(out, a.nonce);
    u64(out, a.issued_at_ms);
    u16(out, o.http_status);
    u8(out, o.complete ? 1 : 0);
    u8(out, 0); // reserved
    u32(out, a.content_size);
    out.insert(out.end(), a.content_sha256.begin(), a.content_sha256.end());
    if (!str16(out, o.response_mime, MaxMimeBytes)) return false;
    for (const auto& h : o.hops) {
        if (!str16(out, h.url, MaxUrlBytes) || h.resolved_ips.size() > MaxAttestedAddresses)
            return false;
        u8(out, static_cast<std::uint8_t>(h.resolved_ips.size()));
        for (const auto& ip : h.resolved_ips)
            if (!str16(out, ip, MaxIpBytes)) return false;
        if (!str16(out, h.dialed_ip, MaxIpBytes) || !str16(out, h.connected_ip, MaxIpBytes))
            return false;
        u8(out, static_cast<std::uint8_t>((h.tls_chain_validated ? 1 : 0) |
                                          (h.tls_hostname_validated ? 2 : 0)));
        u64(out, h.resolved_at_ms);
        u64(out, h.dialed_at_ms);
        u16(out, h.redirect_status);
        if (!str16(out, h.location, MaxLocationBytes)) return false;
    }
    return true;
}

AttestationSigner::~AttestationSigner() { wipe(key_); }
HmacAttestationVerifier::~HmacAttestationVerifier() { wipe(key_); }

bool AttestationSigner::issue(const TransportObservation& observed,
                                 const std::vector<std::uint8_t>& content,
                                 ConnectionAttestation& out) {
    out = ConnectionAttestation{};
    if (!valid() || content.size() > MaxContentBytes) return false;
    ConnectionAttestation a;
    a.observed = observed;
    a.nonce = nonce_.fetch_add(1);
    a.issued_at_ms = clock_.now_ms();
    a.content_size = static_cast<std::uint32_t>(content.size());
    a.content_sha256 = sha256(content);
    std::vector<std::uint8_t> body;
    if (a.nonce == 0 || !encode_attestation_body(a, body)) return false;
    a.tag = hmac_sha256(key_, body);
    out = std::move(a);
    return true;
}

bool HmacAttestationVerifier::verify(const ConnectionAttestation& a) const {
    if (!valid() || a.nonce == 0) return false;
    std::vector<std::uint8_t> body;
    if (!encode_attestation_body(a, body)) return false;
    return ct_equal(hmac_sha256(key_, body), a.tag);
}
} // namespace salix::datapacket
