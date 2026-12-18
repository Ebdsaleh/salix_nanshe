#pragma once
#include <string>
#include <vector>
namespace salix::datapacket {
// Parses and canonicalises a narrow HTTPS URL. Never performs DNS or IO.
// IPv6 and literal-IP URL hosts are intentionally unsupported in v1.
bool parse_https_url(const std::string& url,std::string& host) noexcept;
// Only public canonical IPv4 addresses are accepted in v1. IPv6 fails closed.
bool public_ip(const std::string& address) noexcept;
// All resolved addresses and the actual connected address must pass policy.
bool approved_endpoint(const std::vector<std::string>& resolved,
                       const std::string& connected) noexcept;
}