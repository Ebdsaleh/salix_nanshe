#pragma once
#include <cstdint>

namespace interop::win {
// Exact FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE.
// This is a client transport request, never a server-creation capability.
constexpr std::uint32_t clientRights = 0x00100083;
constexpr bool clientRequest(std::uint32_t rights) noexcept {
    return rights == clientRights;
}
enum class Retirement { Pending, Clean, Failed };
constexpr Retirement accounting(std::uint32_t total, std::uint32_t active, bool expired) noexcept {
    if (total == 2 && !active)
        return Retirement::Clean;
    if (total > 2 || active > total || expired)
        return Retirement::Failed;
    return Retirement::Pending;
}
}
