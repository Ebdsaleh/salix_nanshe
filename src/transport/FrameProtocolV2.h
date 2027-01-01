// Adaptive checkpoint 06: proposed NSH2 v2.0 response-integrity framing (DOT Completion
// contract). STAGED ONLY: portable producer/consumer codecs and transcript validation with
// fixtures; NOT advertised on any endpoint and NOT used by VCCC. NSH1 v1 is unchanged.
// All integers little-endian. One request per connection, no pipelining.
#ifndef SALIX_NANSHE_FRAME_PROTOCOL_V2_H
#define SALIX_NANSHE_FRAME_PROTOCOL_V2_H
#include <core/GenerationOutcome.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nanshe::transport::v2 {

constexpr std::size_t HeaderBytes = 24;
constexpr std::uint16_t Version = 2;
constexpr std::uint32_t MaxPayloadBytes = 16384;
constexpr std::uint32_t MaxBodyCeiling = 65536;
constexpr std::uint32_t MaxPromptCeiling = 1024;
constexpr std::uint32_t MaxBodyFrames = 15;
constexpr std::size_t CapsBytes = 12;
constexpr std::size_t FinalBytes = 80;
constexpr std::uint64_t HandshakeRequestId = 1;
constexpr std::uint64_t PromptRequestId = 2;
constexpr std::uint32_t FeatureProgressive = 1u << 0;
constexpr std::uint32_t FeatureCancel = 1u << 1;
constexpr std::uint32_t KnownFeatures = FeatureProgressive | FeatureCancel;

enum class Type : std::uint16_t { Hello = 1, Caps = 2, Prompt = 3, Body = 4, Final = 5, Ack = 6, Cancel = 7 };
enum class Status {
    Ok, BadMagic, BadVersion, BadType, BadLength, BadRequestId, BadSequence, BadState,
    BadCaps, BadFinal, BodyOverflow, TooManyBodies, DigestMismatch, CountMismatch, BadUtf8, Truncated
};
const char* status_name(Status s) noexcept;

struct Header {
    Type type = Type::Hello;
    std::uint32_t payload_bytes = 0;
    std::uint64_t request_id = 0;
    std::uint32_t sequence = 0;
};
using HeaderBytesArray = std::array<std::uint8_t, HeaderBytes>;
bool encode_header(const Header& h, HeaderBytesArray& out) noexcept;
Status decode_header(const std::uint8_t* data, std::size_t size, Header& out) noexcept;

struct Caps {
    std::uint32_t max_body = 0, max_prompt = 0, features = 0;
};
bool encode_caps(const Caps& c, std::array<std::uint8_t, CapsBytes>& out) noexcept;
Status decode_caps(const std::uint8_t* data, std::size_t size, Caps& out) noexcept;
// Minima of the ceilings and intersection of the feature bits.
Caps negotiate(const Caps& client, const Caps& server) noexcept;

struct Final {
    std::uint8_t outcome = 0, stop = 0, check = 0, backend = 0;
    std::uint32_t prompt = 0, sampled = 0, accepted = 0, emitted = 0, context = 0, body_bytes = 0, slices = 0, diagnostic = 0, reserved = 0;
    std::uint64_t turn_id = 0;
    std::array<std::uint8_t, 32> digest{};
};
Final final_from_result(const nanshe::core::GenerationResult& r, std::uint64_t turn_id);
void encode_final(const Final& f, std::array<std::uint8_t, FinalBytes>& out) noexcept;
Status decode_final(const std::uint8_t* data, std::size_t size, Final& out) noexcept;
// Allowed outcome/stop/check combinations and counter order (decoder side).
Status validate_final(const Final& f) noexcept;

using Frame = std::vector<std::uint8_t>;   // header + payload
// Producer: Body frames (<= 16 KiB each) followed by exactly one Final for request ID 2.
// Refuses (false) a body larger than the negotiated cap: adaptive results never exceed it.
bool produce_response(const nanshe::core::GenerationResult& r, std::uint64_t turn_id, const Caps& negotiated,
                      std::vector<Frame>& frames, std::string& why);

// Consumer: validates one response transcript frame by frame. Body bytes are staged and only
// exposed after a Final whose totals, digest and enum combination agree.
class ResponseAssembler {
public:
    explicit ResponseAssembler(const Caps& negotiated) : caps_(negotiated) {}
    Status feed(const std::uint8_t* frame, std::size_t size);
    bool complete() const noexcept { return complete_; }
    const std::string& body() const noexcept { return body_; }   // valid only when complete()
    const Final& final_frame() const noexcept { return final_; }
    // Call after the peer closed: a transcript without a validated Final is Truncated
    // (DeliveryIncomplete), never a model truncation.
    Status finish() const noexcept { return complete_ ? Status::Ok : (failed_ ? last_ : Status::Truncated); }
private:
    Caps caps_;
    std::string body_;
    std::uint32_t next_sequence_ = 0, bodies_ = 0;
    bool complete_ = false, failed_ = false;
    Status last_ = Status::Ok;
    Final final_;
};

// Bounded legacy delivery for NSH1 v1 clients (e.g. the current VCCC 16,384-byte store):
// Completed within the limit -> Response(body). Partial or over-limit -> Response(body
// excerpt + visible marker), never a silent fragment. Refused/Failed/Cancelled -> Error
// with a fixed reason. The result always fits `limit` bytes and is valid UTF-8.
struct LegacyDelivery {
    bool is_error = false;
    std::string payload;
    bool marked = false;
};
LegacyDelivery legacy_v1_delivery(const nanshe::core::GenerationResult& r, std::size_t limit);
// NSH1 v1 reply for a typed worker result plus an optional verified-source footer that is
// NOT model output (e.g. "[Verified read-only source, NOT model-generated]" + evidence). The
// footer is kept whole; the answer part is bounded/marked so the WHOLE payload fits `limit`
// (VCCC's current complete store: 16,384 bytes including any footer).
LegacyDelivery compose_v1_reply(const nanshe::core::GenerationResult& r, std::string_view verified_footer,
                                std::size_t limit);

// Telemetry (D-B02-5 P1, edition-002): one body-free completion record for the NSH1 v1 Response
// bytes `delivered` INTENDED for `r` (as compose_v1_reply composed them). Fixed field order,
// printable ASCII, fewer than 512 bytes, no trailing newline, and never any prompt, body,
// footer, path or credential text:
//   nsh1-completion v=1 seq=N budget=legacy|adaptive outcome=.. stop=.. check=.. backend=..
//   delivery=frame|error marked=0|1 payload_bytes=N|unknown payload_sha256=HEX|unknown
//   body_bytes=N|unknown accepted=N|unknown fences_checked=N fences_unchecked=N
//   fences_unlabelled=N fences_unclosed=N   (fence counts are N|unknown)
// Enum values outside the known set print `unknown`. `delivery=frame` describes the intended
// composition, not successful pipe I/O. A composition error (`delivered.is_error`) prints
// delivery=error with unknown payload fields: the internal error string is never hashed. The
// payload SHA-256 is a correlation value, not authentication. No NSH1 wire change.
std::string v1_completion_record(const nanshe::core::GenerationResult& r, const LegacyDelivery& delivered,
                                 std::uint64_t seq, bool adaptive);
// The same record for an accepted ticket with no composed Response bytes. `typed` is null for
// an untyped engine result (outcome, stop, check, backend, counters and fences unknown);
// `frame` is true when the historical untyped reply is returned, false for an error ending.
// Payload fields are always unknown.
std::string v1_completion_record_without_payload(const nanshe::core::GenerationResult* typed, bool frame,
                                                 std::uint64_t seq, bool adaptive);

} // namespace nanshe::transport::v2
#endif
