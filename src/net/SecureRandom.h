#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
namespace nanshe::net {
// Operating-system CSPRNG (getrandom/getentropy on POSIX, BCryptGenRandom on Windows).
// Returns false rather than falling back to a weak generator.
bool secure_random(std::vector<std::uint8_t>& out, std::size_t count) noexcept;
} // namespace nanshe::net
