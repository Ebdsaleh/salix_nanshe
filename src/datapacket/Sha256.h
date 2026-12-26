#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
namespace salix::datapacket {
using Digest = std::array<std::uint8_t,32>;
Digest sha256(const std::uint8_t* data, std::size_t size) noexcept;
inline Digest sha256(const std::vector<std::uint8_t>& bytes) noexcept {
    return sha256(bytes.data(),bytes.size());
}
bool equal_digest(const Digest& a,const Digest& b) noexcept;
}