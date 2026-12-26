#include <transport/FrameProtocolV2.h>
#include <datapacket/Sha256.h>
#include <algorithm>
#include <cstring>
#include <initializer_list>

namespace nanshe::transport::v2 {
using nanshe::core::GenerationResult;
using nanshe::core::StopReason;
using nanshe::core::TurnOutcome;

const char* status_name(Status s) noexcept {
    switch (s) {
    case Status::Ok: return "ok"; case Status::BadMagic: return "bad-magic"; case Status::BadVersion: return "bad-version";
    case Status::BadType: return "bad-type"; case Status::BadLength: return "bad-length"; case Status::BadRequestId: return "bad-request-id";
    case Status::BadSequence: return "bad-sequence"; case Status::BadState: return "bad-state"; case Status::BadCaps: return "bad-caps";
    case Status::BadFinal: return "bad-final"; case Status::BodyOverflow: return "body-overflow"; case Status::TooManyBodies: return "too-many-bodies";
    case Status::DigestMismatch: return "digest-mismatch"; case Status::CountMismatch: return "count-mismatch"; case Status::BadUtf8: return "bad-utf8";
    case Status::Truncated: return "truncated-delivery-incomplete";
    }
    return "unknown";
}

namespace {
void put16(std::uint8_t* p, std::uint16_t v) { p[0] = static_cast<std::uint8_t>(v); p[1] = static_cast<std::uint8_t>(v >> 8); }
void put32(std::uint8_t* p, std::uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i)); }
void put64(std::uint8_t* p, std::uint64_t v) { for (int i = 0; i < 8; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i)); }
std::uint16_t get16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
std::uint32_t get32(const std::uint8_t* p) { std::uint32_t v = 0; for (int i = 3; i >= 0; --i) v = (v << 8) | p[i]; return v; }
std::uint64_t get64(const std::uint8_t* p) { std::uint64_t v = 0; for (int i = 7; i >= 0; --i) v = (v << 8) | p[i]; return v; }
bool known_type(std::uint16_t t) { return t >= 1 && t <= 7; }
std::uint32_t type_limit(Type t) {
    switch (t) {
    case Type::Hello: case Type::Caps: return static_cast<std::uint32_t>(CapsBytes);
    case Type::Prompt: return MaxPromptCeiling;
    case Type::Body: return MaxPayloadBytes;
    case Type::Final: return static_cast<std::uint32_t>(FinalBytes);
    case Type::Ack: case Type::Cancel: return 0;
    }
    return 0;
}
} // namespace

bool encode_header(const Header& h, HeaderBytesArray& out) noexcept {
    if (!known_type(static_cast<std::uint16_t>(h.type)) || h.payload_bytes > type_limit(h.type) || h.request_id == 0) return false;
    out[0] = 'N'; out[1] = 'S'; out[2] = 'H'; out[3] = '2';
    put16(&out[4], Version);
    put16(&out[6], static_cast<std::uint16_t>(h.type));
    put32(&out[8], h.payload_bytes);
    put64(&out[12], h.request_id);
    put32(&out[20], h.sequence);
    return true;
}
Status decode_header(const std::uint8_t* d, std::size_t size, Header& out) noexcept {
    out = Header{};
    if (size < HeaderBytes) return Status::BadLength;
    if (std::memcmp(d, "NSH2", 4) != 0) return Status::BadMagic;
    if (get16(d + 4) != Version) return Status::BadVersion;
    const std::uint16_t t = get16(d + 6);
    if (!known_type(t)) return Status::BadType;
    out.type = static_cast<Type>(t);
    out.payload_bytes = get32(d + 8);
    out.request_id = get64(d + 12);
    out.sequence = get32(d + 20);
    if (out.payload_bytes > type_limit(out.type)) return Status::BadLength;
    if ((out.type == Type::Hello || out.type == Type::Caps || out.type == Type::Final) && out.payload_bytes != type_limit(out.type)) return Status::BadLength;
    if ((out.type == Type::Body || out.type == Type::Prompt) && out.payload_bytes == 0) return Status::BadLength;
    if (out.request_id == 0) return Status::BadRequestId;
    return Status::Ok;
}

bool encode_caps(const Caps& c, std::array<std::uint8_t, CapsBytes>& out) noexcept {
    if (c.max_body == 0 || c.max_body > MaxBodyCeiling || c.max_prompt == 0 || c.max_prompt > MaxPromptCeiling || (c.features & ~KnownFeatures)) return false;
    put32(&out[0], c.max_body); put32(&out[4], c.max_prompt); put32(&out[8], c.features);
    return true;
}
Status decode_caps(const std::uint8_t* d, std::size_t size, Caps& out) noexcept {
    out = Caps{};
    if (size != CapsBytes) return Status::BadLength;
    Caps c{get32(d), get32(d + 4), get32(d + 8)};
    if (c.max_body == 0 || c.max_body > MaxBodyCeiling || c.max_prompt == 0 || c.max_prompt > MaxPromptCeiling || (c.features & ~KnownFeatures)) return Status::BadCaps;
    out = c;
    return Status::Ok;
}
Caps negotiate(const Caps& a, const Caps& b) noexcept {
    return Caps{std::min(a.max_body, b.max_body), std::min(a.max_prompt, b.max_prompt), a.features & b.features & KnownFeatures};
}

Final final_from_result(const GenerationResult& r, std::uint64_t turn_id) {
    Final f;
    f.outcome = static_cast<std::uint8_t>(r.outcome);
    f.stop = static_cast<std::uint8_t>(r.stop);
    f.check = static_cast<std::uint8_t>(r.check);
    f.backend = static_cast<std::uint8_t>(r.backend);
    f.prompt = r.counters.prompt_tokens;
    f.sampled = r.counters.sampled;
    f.accepted = r.counters.accepted;
    f.emitted = r.counters.emitted;
    f.context = r.counters.context_tokens;
    f.body_bytes = static_cast<std::uint32_t>(r.body.size());
    f.slices = r.counters.slices;
    f.diagnostic = static_cast<std::uint32_t>(r.diagnostic);
    f.turn_id = turn_id;
    f.digest = salix::datapacket::sha256(reinterpret_cast<const std::uint8_t*>(r.body.data()), r.body.size());
    return f;
}
void encode_final(const Final& f, std::array<std::uint8_t, FinalBytes>& o) noexcept {
    o[0] = f.outcome; o[1] = f.stop; o[2] = f.check; o[3] = f.backend;
    const std::uint32_t v[9] = {f.prompt, f.sampled, f.accepted, f.emitted, f.context, f.body_bytes, f.slices, f.diagnostic, f.reserved};
    for (int i = 0; i < 9; ++i) put32(&o[4 + 4 * static_cast<std::size_t>(i)], v[i]);
    put64(&o[40], f.turn_id);
    std::memcpy(&o[48], f.digest.data(), 32);
}
Status decode_final(const std::uint8_t* d, std::size_t size, Final& f) noexcept {
    f = Final{};
    if (size != FinalBytes) return Status::BadLength;
    f.outcome = d[0]; f.stop = d[1]; f.check = d[2]; f.backend = d[3];
    std::uint32_t* v[9] = {&f.prompt, &f.sampled, &f.accepted, &f.emitted, &f.context, &f.body_bytes, &f.slices, &f.diagnostic, &f.reserved};
    for (int i = 0; i < 9; ++i) *v[i] = get32(d + 4 + 4 * i);
    f.turn_id = get64(d + 40);
    std::memcpy(f.digest.data(), d + 48, 32);
    return validate_final(f);
}
Status validate_final(const Final& f) noexcept {
    if (f.outcome < 1 || f.outcome > 5 || f.stop < 1 || f.stop > 13 || f.stop == 3 || f.check < 1 || f.check > 5 ||
        f.backend < 1 || f.backend > 4 || f.reserved != 0 || f.turn_id == 0 || f.diagnostic > 8) return Status::BadFinal;
    if (f.emitted > f.accepted || f.accepted > f.sampled) return Status::BadFinal;
    const bool normal = f.stop == 1 || f.stop == 2;
    switch (static_cast<TurnOutcome>(f.outcome)) {
    case TurnOutcome::Refused:
        return (f.stop == 13 && !f.sampled && !f.accepted && !f.emitted && !f.body_bytes && !f.slices) ? Status::Ok : Status::BadFinal;
    case TurnOutcome::Completed:
        return (normal && (f.check == 1 || f.check == 3) && f.body_bytes > 0) ? Status::Ok : Status::BadFinal;
    case TurnOutcome::Partial:
        return (f.body_bytes > 0 && f.stop != 13 && f.stop != 8 && f.stop != 11) ? Status::Ok : Status::BadFinal;
    case TurnOutcome::Failed:
        return (f.body_bytes == 0 && f.stop != 13) ? Status::Ok : Status::BadFinal;
    case TurnOutcome::Cancelled:
        return f.stop == 8 ? Status::Ok : Status::BadFinal;
    }
    return Status::BadFinal;
}

bool produce_response(const GenerationResult& r, std::uint64_t turn_id, const Caps& caps, std::vector<Frame>& frames, std::string& why) {
    frames.clear();
    const Final f = final_from_result(r, turn_id);
    if (validate_final(f) != Status::Ok) { why = "result violates the v2 Final contract"; return false; }
    if (r.body.size() > caps.max_body || r.body.size() > MaxBodyCeiling) { why = "body exceeds the negotiated cap"; return false; }
    std::uint32_t seq = 0;
    auto push = [&](Type t, const std::uint8_t* payload, std::size_t n) {
        Header h{t, static_cast<std::uint32_t>(n), PromptRequestId, seq++};
        HeaderBytesArray hb{};
        if (!encode_header(h, hb)) return false;
        Frame fr(hb.begin(), hb.end());
        fr.insert(fr.end(), payload, payload + n);
        frames.push_back(std::move(fr));
        return true;
    };
    const auto* b = reinterpret_cast<const std::uint8_t*>(r.body.data());
    for (std::size_t off = 0; off < r.body.size(); off += MaxPayloadBytes)
        if (!push(Type::Body, b + off, std::min<std::size_t>(MaxPayloadBytes, r.body.size() - off))) { why = "body framing failed"; return false; }
    std::array<std::uint8_t, FinalBytes> fb{};
    encode_final(f, fb);
    if (!push(Type::Final, fb.data(), fb.size())) { why = "final framing failed"; return false; }
    return true;
}

Status ResponseAssembler::feed(const std::uint8_t* frame, std::size_t size) {
    auto fail = [&](Status s) { failed_ = true; last_ = s; return s; };
    if (failed_) return last_;
    if (complete_) return fail(Status::BadState);
    Header h;
    const Status hs = decode_header(frame, size, h);
    if (hs != Status::Ok) return fail(hs);
    if (size != HeaderBytes + h.payload_bytes) return fail(Status::BadLength);
    if (h.request_id != PromptRequestId) return fail(Status::BadRequestId);
    if (h.sequence != next_sequence_) return fail(Status::BadSequence);
    ++next_sequence_;
    const std::uint8_t* p = frame + HeaderBytes;
    if (h.type == Type::Body) {
        if (++bodies_ > MaxBodyFrames) return fail(Status::TooManyBodies);
        if (body_.size() + h.payload_bytes > caps_.max_body) return fail(Status::BodyOverflow);
        body_.append(reinterpret_cast<const char*>(p), h.payload_bytes);
        return Status::Ok;
    }
    if (h.type != Type::Final) return fail(Status::BadState);
    Final f;
    const Status fs = decode_final(p, h.payload_bytes, f);
    if (fs != Status::Ok) return fail(fs);
    if (f.body_bytes != body_.size()) return fail(Status::CountMismatch);
    const auto d = salix::datapacket::sha256(reinterpret_cast<const std::uint8_t*>(body_.data()), body_.size());
    if (!std::equal(d.begin(), d.end(), f.digest.begin())) return fail(Status::DigestMismatch);
    if (!nanshe::core::valid_utf8(body_)) return fail(Status::BadUtf8);
    final_ = f;
    complete_ = true;
    return Status::Ok;
}

LegacyDelivery legacy_v1_delivery(const GenerationResult& r, std::size_t limit) {
    LegacyDelivery out;
    const bool has_body = !r.body.empty() &&
        (r.outcome == TurnOutcome::Completed || r.outcome == TurnOutcome::Partial || r.outcome == TurnOutcome::Cancelled);
    if (!has_body) {
        out.is_error = true;
        std::string e = std::string("Nanshe: no answer (outcome=") + nanshe::core::outcome_name(r.outcome) +
                        ", stop=" + nanshe::core::stop_reason_name(r.stop);
        if (r.diagnostic != nanshe::core::DiagnosticCode::None) e += std::string(", diagnostic=") + nanshe::core::diagnostic_name(r.diagnostic);
        e += ")";
        out.payload = e.substr(0, nanshe::core::utf8_floor(e, limit));
        return out;
    }
    if (r.outcome == TurnOutcome::Completed && r.body.size() <= limit) { out.payload = r.body; return out; }
    std::string reason = r.outcome == TurnOutcome::Completed
        ? std::string("response exceeds this client's limit")
        : std::string("response incomplete: ") + nanshe::core::outcome_name(r.outcome) + ", stop=" + nanshe::core::stop_reason_name(r.stop);
    auto marker = [&](std::size_t shown) {
        return "\n\n[Nanshe: " + reason + "; " + std::to_string(shown) + " of " + std::to_string(r.body.size()) + " bytes shown]";
    };
    const std::string worst = marker(r.body.size());
    out.marked = true;
    if (worst.size() >= limit) { out.is_error = true; out.payload = worst.substr(0, nanshe::core::utf8_floor(worst, limit)); return out; }
    const std::size_t keep = nanshe::core::utf8_floor(r.body, limit - worst.size());
    out.payload = r.body.substr(0, keep) + marker(keep);
    return out;
}

LegacyDelivery compose_v1_reply(const GenerationResult& r, std::string_view footer, std::size_t limit) {
    // A footer that would leave no useful room for the answer is dropped, never truncated:
    // a partial evidence block could misattribute a citation.
    const bool keep_footer = !footer.empty() && footer.size() + 256 <= limit;
    LegacyDelivery d = legacy_v1_delivery(r, keep_footer ? limit - footer.size() : limit);
    if (!d.is_error && keep_footer) d.payload.append(footer.data(), footer.size());
    return d;
}

namespace {
// Allowlisted enum names: a value outside the declared set prints "unknown".
const char* known(TurnOutcome o) noexcept {
    switch (o) {
    case TurnOutcome::Completed: case TurnOutcome::Partial: case TurnOutcome::Refused:
    case TurnOutcome::Failed: case TurnOutcome::Cancelled: return nanshe::core::outcome_name(o);
    }
    return "unknown";
}
const char* known(StopReason s) noexcept {
    switch (s) {
    case StopReason::None: case StopReason::ModelEog: case StopReason::ConfiguredStop: case StopReason::StepBudget:
    case StopReason::TotalTokens: case StopReason::Context: case StopReason::OutputBytes: case StopReason::Deadline:
    case StopReason::Cancelled: case StopReason::ResourcePressure: case StopReason::DecodeError:
    case StopReason::InvalidOutput: case StopReason::UnknownLegacy: case StopReason::AdmissionRefused:
        return nanshe::core::stop_reason_name(s);
    }
    return "unknown";
}
const char* known(nanshe::core::StructureCheck c) noexcept {
    using nanshe::core::StructureCheck;
    switch (c) {
    case StructureCheck::NotApplicable: case StructureCheck::NotRun: case StructureCheck::Passed:
    case StructureCheck::Incomplete: case StructureCheck::Invalid: return nanshe::core::structure_check_name(c);
    }
    return "unknown";
}
const char* known(nanshe::core::BackendKind b) noexcept {
    using nanshe::core::BackendKind;
    switch (b) {
    case BackendKind::Cpu: case BackendKind::VerifiedCuda: case BackendKind::Unverified:
    case BackendKind::Mock: return nanshe::core::backend_kind_name(b);
    }
    return "unknown";
}
// Locale-free decimal.
void put_dec(std::string& out, std::uint64_t v) {
    char buf[20];
    std::size_t n = 0;
    do { buf[n++] = static_cast<char>('0' + v % 10); v /= 10; } while (v != 0);
    while (n > 0) out.push_back(buf[--n]);
}
void field(std::string& out, const char* key, const char* value) {
    out.push_back(' ');
    out += key;
    out.push_back('=');
    out += value;
}
void field(std::string& out, const char* key, std::uint64_t value) {
    out.push_back(' ');
    out += key;
    out.push_back('=');
    put_dec(out, value);
}
// The single formatter. `payload` is non-null only for composed (non-error) Response bytes.
std::string completion_record(const GenerationResult* r, const LegacyDelivery* payload, bool frame,
                              std::uint64_t seq, bool adaptive) {
    std::string out = "nsh1-completion v=1";
    out.reserve(512);
    field(out, "seq", seq);
    field(out, "budget", adaptive ? "adaptive" : "legacy");
    field(out, "outcome", r ? known(r->outcome) : "unknown");
    field(out, "stop", r ? known(r->stop) : "unknown");
    field(out, "check", r ? known(r->check) : "unknown");
    field(out, "backend", r ? known(r->backend) : "unknown");
    field(out, "delivery", frame ? "frame" : "error");
    field(out, "marked", payload && payload->marked ? "1" : "0");
    if (payload) {
        field(out, "payload_bytes", static_cast<std::uint64_t>(payload->payload.size()));
        const auto d = salix::datapacket::sha256(reinterpret_cast<const std::uint8_t*>(payload->payload.data()),
                                                 payload->payload.size());
        static const char hex[] = "0123456789abcdef";
        std::string h;
        h.reserve(64);
        for (const std::uint8_t b : d) { h.push_back(hex[b >> 4]); h.push_back(hex[b & 15]); }
        field(out, "payload_sha256", h.c_str());
    } else {
        field(out, "payload_bytes", "unknown");
        field(out, "payload_sha256", "unknown");
    }
    if (r) {
        field(out, "body_bytes", static_cast<std::uint64_t>(r->body.size()));
        field(out, "accepted", static_cast<std::uint64_t>(r->counters.accepted));
        const nanshe::core::FenceCoverage fc = nanshe::core::fence_coverage(r->body);
        field(out, "fences_checked", static_cast<std::uint64_t>(fc.checked));
        field(out, "fences_unchecked", static_cast<std::uint64_t>(fc.unchecked));
        field(out, "fences_unlabelled", static_cast<std::uint64_t>(fc.unlabelled));
        field(out, "fences_unclosed", static_cast<std::uint64_t>(fc.unclosed));
    } else {
        for (const char* k : {"body_bytes", "accepted", "fences_checked", "fences_unchecked", "fences_unlabelled",
                              "fences_unclosed"})
            field(out, k, "unknown");
    }
    return out;
}
} // namespace

std::string v1_completion_record(const GenerationResult& r, const LegacyDelivery& delivered, std::uint64_t seq,
                                 bool adaptive) {
    return completion_record(&r, delivered.is_error ? nullptr : &delivered, !delivered.is_error, seq, adaptive);
}

std::string v1_completion_record_without_payload(const GenerationResult* typed, bool frame, std::uint64_t seq,
                                                 bool adaptive) {
    return completion_record(typed, nullptr, frame, seq, adaptive);
}

} // namespace nanshe::transport::v2
