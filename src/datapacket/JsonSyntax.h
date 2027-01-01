#pragma once
#include <cstdint>
#include <vector>
namespace salix::datapacket {
// Bounded syntax validation only. Does NOT interpret keys, follow links,
// execute JSON instructions, or replace a downstream schema-aware parser.
bool valid_json_syntax(const std::vector<std::uint8_t>& bytes) noexcept;
}