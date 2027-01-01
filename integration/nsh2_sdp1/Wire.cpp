#include "Wire.h"
#include <algorithm>
#include <engine/llama/Granite33TextChat.h>
#include <limits>

namespace interop {
Id readLE(const Bytes &b, std::size_t at, unsigned width) {
    require(width <= 8 && at <= b.size() && width <= b.size() - at);
    Id value = 0;
    for (unsigned i = 0; i < width; ++i)
        value |= Id(b[at + i]) << (8 * i);
    return value;
}
void put(Bytes &b, Id v, unsigned width) {
    require(width <= 8);
    for (unsigned i = 0; i < width; ++i) {
        b.push_back(static_cast<std::uint8_t>(v));
        v >>= 8;
    }
    require(!v);
}
Bytes pack(unsigned type, Id request, unsigned sequence, const Bytes &payload) {
    Bytes b{'N', 'S', 'H', '2', 2, 0};
    put(b, type, 2);
    put(b, payload.size(), 4);
    put(b, request, 8);
    put(b, sequence, 4);
    b.insert(b.end(), payload.begin(), payload.end());
    return b;
}
Frame unpack(const Bytes &b) {
    require(b.size() >= 24 && b.size() <= 24 + 72 * 1024 + 88 && readLE(b, 0, 6) == 0x023248534eULL &&
            readLE(b, 8, 4) == b.size() - 24);
    return {unsigned(readLE(b, 6, 2)), readLE(b, 12, 8), unsigned(readLE(b, 20, 4)),
            Bytes(b.begin() + 24, b.end())};
}
Limits negotiate(const Frame &f) {
    require(f.type == Hello && f.request == 1 && !f.sequence && f.payload.size() == 12 &&
            readLE(f.payload, 8, 4) == features);
    Limits limits{unsigned(readLE(f.payload, 0, 4)), unsigned(readLE(f.payload, 4, 4))};
    // Only the exact expanded pair opts in. Old and mixed offers cannot silently upgrade.
    require((limits.body == maxBody && limits.prompt == maxPrompt) ||
            (limits.body && limits.body <= legacyBody && limits.prompt && limits.prompt <= legacyPrompt));
    return limits;
}
bool literal(const std::string &s) {
    return core::valid_utf8(s) && nanshe::engine::llama::chat::safe_literal_text(s) &&
           std::none_of(s.begin(), s.end(), [](unsigned char c) {
               return (c < 32 && c != '\t' && c != '\n' && c != '\r') || c == 127;
           });
}
Bytes packet(Id id, const std::string &s) {
    require(literal(s) && s.size() <= maxBody);
    dp::Packet p;
    p.kind = dp::PacketKind::PassiveText;
    p.correlation_id = id;
    p.mime = "text/plain";
    p.payload.assign(s.begin(), s.end());
    p.content_sha256 = dp::sha256(p.payload);
    Bytes encoded;
    require(dp::encode_packet(p, encoded));
    return encoded;
}
static std::string decode(const Bytes &bytes, Id id, unsigned limit) {
    dp::Packet p;
    require(limit <= maxBody && bytes.size() <= limit + textOverhead && dp::decode_packet(bytes, p) &&
            p.kind == dp::PacketKind::PassiveText && p.mime == "text/plain" && p.correlation_id == id &&
            p.payload.size() <= limit);
    std::string s(p.payload.begin(), p.payload.end());
    require(!s.empty() && core::valid_utf8(s));
    return s;
}
std::string text(const Bytes &bytes, Id id, unsigned limit) {
    auto s = decode(bytes, id, limit);
    require(literal(s));
    return s;
}
Admission admitPrompt(const Bytes &bytes, Id id, unsigned limit) {
    const auto s = decode(bytes, id, limit);
    auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos || s.compare(0, 3, "\xef\xbb\xbf") == 0 ||
        std::any_of(s.begin(), s.end(), [](unsigned char c) {
            return (c < 32 && c != '\t' && c != '\n' && c != '\r') || c == 127;
        }))
        return {{}, 2};
    if (s[first] == '/')
        return {{}, 4};
    require(literal(s));
    return {s, 0};
}
Bytes refusal(unsigned diagnostic) {
    require(diagnostic == 2 || diagnostic == 4);
    Bytes b{3, 13, 2, 3};
    b.resize(32, 0);
    put(b, diagnostic, 4);
    b.resize(48, 0);
    const auto empty = dp::sha256(Bytes{});
    b.insert(b.end(), empty.begin(), empty.end());
    return b;
}
Id correlate(const Bytes &session, const std::string &conversation, unsigned route) {
    require(session.size() == 48 && conversation.size() == 32 && route <= 2);
    Bytes b(session.begin(), session.begin() + 32);
    b.insert(b.end(), conversation.begin(), conversation.end());
    put(b, route, 1);
    auto digest = dp::sha256(b);
    auto id = readLE(Bytes(digest.begin(), digest.end()), 0, 8);
    require(id != 0);
    return id;
}
void validateCancel(const Frame &f, const Bytes &nonce, Id ticket, unsigned next) {
    require(f.request == 2 && f.type == Cancel && next >= 1 && next <= 8 && f.sequence == next &&
            nonce.size() == 16 && f.payload.size() == 24 && ticket &&
            std::equal(nonce.begin(), nonce.end(), f.payload.begin()) && readLE(f.payload, 16, 8) == ticket);
}
Bytes cancelReply(const Worker::CancelObservation &o, unsigned sequence) {
    using C = Worker::CancelResult;
    using P = Worker::RequestPhase;
    std::uint16_t status = 0;
    switch (o.result) {
    case C::CancelRequested:
        status = 1;
        break;
    case C::AlreadyRequested:
        status = 2;
        break;
    case C::CancelledBeforeStart:
        status = 3;
        break;
    case C::AlreadyFinished:
        status = 4;
        break;
    default:
        require(false);
    }
    std::uint8_t phase = o.phase == P::Queued     ? 1
                         : o.phase == P::Running  ? 2
                         : o.phase == P::Finished ? 3
                                                  : 0;
    require(p1::cancel_ack_pair_valid(status, phase));
    Bytes b;
    put(b, status, 2);
    put(b, phase, 1);
    put(b, 0, 1);
    put(b, sequence, 4);
    return b;
}
} // namespace interop
