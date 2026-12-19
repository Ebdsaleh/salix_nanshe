// Portable, versioned byte-stream framing. All wire integers are little-endian.
#ifndef SALIX_NANSHE_FRAME_PROTOCOL_H
#define SALIX_NANSHE_FRAME_PROTOCOL_H

#include <array>
#include <cstddef>
#include <cstdint>

namespace nanshe::transport {

constexpr std::size_t HeaderBytes = 12;
constexpr std::uint16_t ProtocolVersion = 1;
constexpr std::uint32_t MaxPromptBytes = 1024;
constexpr std::uint32_t MaxResponseBytes = 65536;

enum class FrameType : std::uint16_t {
    Prompt = 1,
    Response = 2,
    Error = 3
};

enum class FrameStatus {
    Ok,
    InvalidMagic,
    UnsupportedVersion,
    InvalidType,
    InvalidLength
};

struct FrameHeader {
    FrameType type = FrameType::Prompt;
    std::uint32_t length = 0;
};

using FrameBytes = std::array<std::uint8_t, HeaderBytes>;

// Rejects unknown types and payloads larger than the per-type limit.
bool encode_header(FrameType type, std::uint32_t length, FrameBytes& output) noexcept;

// Validates the magic, version, known type, declared length and expected type.
FrameStatus decode_header(const FrameBytes& data, FrameType expected,
                          FrameHeader& output) noexcept;

} // namespace nanshe::transport

#endif
