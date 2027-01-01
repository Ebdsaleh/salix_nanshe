#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
namespace salix::datapacket {
// Offline redirect policy (portable ISO C++17). Pure functions: no DNS, socket, TLS
// or file I/O. The transport-side RedirectingStream and the verifying pipeline both
// call these on the same bytes, so they cannot disagree about what a redirect means.
//
// Supported Location forms (everything else fails closed):
//   * absolute https URL, scheme and host matched case-insensitively
//   * path-absolute reference ("/x?y"), resolved against the current hop's host
// Rejected: "http" (downgrade), any other scheme, network-path ("//host"), query-only,
// document-relative references, fragments, userinfo, explicit ports, control or
// non-ASCII bytes, empty or oversized values.
inline constexpr std::size_t MaxLocationBytes = 1024;

bool is_redirect_status(std::uint16_t status) noexcept;   // 301 302 303 307 308

// Canonical form used for loop detection and chain linkage: lower-case scheme and
// host, upper-case percent-escape hex, unreserved escapes decoded, dot segments
// removed, empty path "/". Result is always accepted by parse_https_url().
bool canonicalise_https_url(const std::string& raw, std::string& canonical) noexcept;

enum class LocationVerdict {
    Ok, Empty, TooLong, BadCharacters, SchemeNotHttps, Downgrade, Unsupported, Malformed
};
// `base` must already be canonical. On Ok, `next` is the canonical target.
LocationVerdict resolve_redirect_target(const std::string& base,
                                        const std::string& location,
                                        std::string& next) noexcept;
} // namespace salix::datapacket
