// Test-only C ABI for loading the peer's native SDP1 codec in the controller.
#include <algorithm>
#include <vccc/research_consignment/datapacket.hpp>
namespace peer = vccc::research_consignment;
extern "C" int transcode(int operation, std::uint64_t id, const unsigned char *data, unsigned size,
                         unsigned char *output, unsigned capacity) noexcept {
    try {
        if (!id || !data || !output || size > 74000)
            return -1;
        std::string error;
        std::vector<std::uint8_t> bytes(data, data + size);
        peer::Packet p;
        if (operation) {
            p.kind = operation == 2 ? peer::PacketKind::PassiveBinary : peer::PacketKind::PassiveText;
            p.mime = operation == 2 ? "application/octet-stream" : "text/plain";
            p.correlation = id;
            p.payload = bytes;
            if (!peer::encode_sdp1(p, bytes, error))
                return -1;
        } else {
            if (!peer::decode_sdp1(bytes, p, error) || p.kind != peer::PacketKind::PassiveText ||
                p.correlation != id || p.mime != "text/plain")
                return -1;
            bytes = p.payload;
        }
        if (bytes.empty() || bytes.size() > capacity)
            return -1;
        std::copy(bytes.begin(), bytes.end(), output);
        return static_cast<int>(bytes.size());
    } catch (...) {
        return -1;
    }
}
