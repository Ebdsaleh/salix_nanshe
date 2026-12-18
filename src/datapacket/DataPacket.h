#pragma once
#include <datapacket/Sha256.h>
#include <cstdint>
#include <string>
#include <vector>
namespace salix::datapacket {
constexpr std::uint16_t WireVersion=1;
constexpr std::size_t PacketHeaderBytes=64;
constexpr std::size_t MaxPacketPayload=1024u*1024u;
constexpr std::size_t MaxMimeLength=96;
enum class PacketKind : std::uint16_t {
    PassiveText=1, PassiveBinary=2, Manifest=3, ConsignmentReport=4
};
struct Packet {
    PacketKind kind=PacketKind::PassiveBinary;
    std::uint64_t correlation_id=0;
    std::string mime;
    std::vector<std::uint8_t> payload;
    Digest content_sha256{};
};
bool canonical_mime(const std::string& mime) noexcept;
// Format SDP1: explicit 64-byte little-endian header, MIME descriptor, bytes.
// The packet contains no commands, callbacks, executable names or file paths.
bool encode_packet(const Packet& packet,std::vector<std::uint8_t>& output);
bool decode_packet(const std::vector<std::uint8_t>& input,Packet& output);
}