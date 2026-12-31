#pragma once
#include <datapacket/DataPacket.h>
#include <stdexcept>
#include <string>
#include <transport/Nsh2Profile1.h>
#include <vector>

namespace interop {
namespace dp = salix::datapacket;
namespace p1 = nanshe::transport::nsh2p1;
namespace core = nanshe::core;
using Worker = core::InferenceWorker;
using Bytes = std::vector<std::uint8_t>;
using Id = std::uint64_t;
constexpr unsigned legacyPrompt = 1024, legacyBody = 16384, textOverhead = 74;
constexpr unsigned maxPrompt = 4082, maxBody = 65536;
constexpr unsigned snapshotBytes = 72 * 1024;
static_assert(maxBody + textOverhead <= snapshotBytes + 88);
constexpr unsigned features = 0x30; // Experimental. Never interpret plain Profile 1 as packet mode.
enum Type : unsigned {
    Hello = 1,
    Caps,
    Prompt,
    Body,
    Final,
    Ack,
    Cancel,
    Session,
    Accepted,
    CancelAck,
    Page = 12,
    Source = 13,
    Context = 14
};
struct Frame {
    unsigned type;
    Id request;
    unsigned sequence;
    Bytes payload;
};
inline void require(bool ok) {
    if (!ok)
        throw std::runtime_error("exchange refused");
}
Id readLE(const Bytes &, std::size_t at, unsigned width);
void put(Bytes &, Id value, unsigned width);
Bytes pack(unsigned type, Id request, unsigned sequence, const Bytes &payload);
Frame unpack(const Bytes &);
struct Limits {
    unsigned body, prompt;
};
Limits negotiate(const Frame &);
bool literal(const std::string &);
Bytes packet(Id correlation, const std::string &value);
std::string text(const Bytes &, Id correlation, unsigned limit);
struct Admission {
    std::string user;
    unsigned diagnostic;
};
Admission admitPrompt(const Bytes &, Id, unsigned);
Bytes refusal(unsigned diagnostic);
Id correlate(const Bytes &session, const std::string &conversation, unsigned route);
Bytes cancelReply(const Worker::CancelObservation &, unsigned sequence);
void validateCancel(const Frame &, const Bytes &nonce, Id ticket, unsigned next);
} // namespace interop
