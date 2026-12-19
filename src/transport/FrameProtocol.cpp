#include <transport/FrameProtocol.h>

namespace nanshe::transport {
namespace {

std::uint16_t load16(const FrameBytes& data, std::size_t offset) noexcept {
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(data[offset]) |
        (static_cast<std::uint16_t>(data[offset + 1]) << 8));
}

std::uint32_t load32(const FrameBytes& data, std::size_t offset) noexcept {
    return static_cast<std::uint32_t>(data[offset]) |
           (static_cast<std::uint32_t>(data[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(data[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(data[offset + 3]) << 24);
}

void store16(FrameBytes& data, std::size_t offset, std::uint16_t value) noexcept {
    data[offset] = static_cast<std::uint8_t>(value & 0xffU);
    data[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xffU);
}

void store32(FrameBytes& data, std::size_t offset, std::uint32_t value) noexcept {
    data[offset] = static_cast<std::uint8_t>(value & 0xffU);
    data[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xffU);
    data[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xffU);
    data[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xffU);
}

bool valid_type(FrameType type) noexcept {
    return type == FrameType::Prompt ||
           type == FrameType::Response ||
           type == FrameType::Error;
}

std::uint32_t size_limit(FrameType type) noexcept {
    return type == FrameType::Prompt ? MaxPromptBytes : MaxResponseBytes;
}

} // namespace

bool encode_header(FrameType type, std::uint32_t length, FrameBytes& output) noexcept {
    if (!valid_type(type) || length > size_limit(type)) return false;
    FrameBytes result{};
    result[0] = 'N';
    result[1] = 'S';
    result[2] = 'H';
    result[3] = '1';
    store16(result, 4, ProtocolVersion);
    store16(result, 6, static_cast<std::uint16_t>(type));
    store32(result, 8, length);
    output = result;
    return true;
}

FrameStatus decode_header(const FrameBytes& data, FrameType expected,
                          FrameHeader& output) noexcept {
    if (data[0] != 'N' || data[1] != 'S' ||
        data[2] != 'H' || data[3] != '1') {
        return FrameStatus::InvalidMagic;
    }
    if (load16(data, 4) != ProtocolVersion) {
        return FrameStatus::UnsupportedVersion;
    }
    const auto type = static_cast<FrameType>(load16(data, 6));
    if (!valid_type(type) || type != expected) {
        return FrameStatus::InvalidType;
    }
    const auto length = load32(data, 8);
    if (length > size_limit(type)) {
        return FrameStatus::InvalidLength;
    }
    output = {type, length};
    return FrameStatus::Ok;
}

} // namespace nanshe::transport
