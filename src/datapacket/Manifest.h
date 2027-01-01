#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
namespace salix::datapacket {
constexpr std::size_t MaxManifestItems=16;
constexpr std::uint32_t MaxItemBytes=1024u*1024u;
constexpr std::uint64_t MaxConsignmentBytes=8ull*1024ull*1024ull;
struct ManifestItem {
    std::uint64_t id=0;
    std::string requested_url; // HTTPS URL; no authority to fetch by itself
    std::string expected_mime;
    std::string purpose; // passive, canonical tag
    std::uint32_t max_bytes=0;
};
struct DataPacketManifest {
    std::uint64_t id=0;
    std::uint64_t correlation_id=0;
    std::vector<ManifestItem> items;
};
// Canonical binary DPM1 manifest with explicit lengths and strict limits.
bool validate_manifest(const DataPacketManifest& manifest) noexcept;
bool encode_manifest(const DataPacketManifest& manifest,
                     std::vector<std::uint8_t>& output);
bool decode_manifest(const std::vector<std::uint8_t>& input,
                     DataPacketManifest& output);
}