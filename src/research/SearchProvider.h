#pragma once
// User-initiated web search providers (M01). A provider only BUILDS a bounded HTTPS request
// description and PARSES an untrusted JSON response; all network I/O goes through the
// DataPacket reading lane and the native fetcher. Results are data: titles, URLs and snippets
// never become tool calls. No fabricated endpoints and no embedded credentials:
//   wikipedia  keyless MediaWiki Action API search (https://<lang>.wikipedia.org/w/api.php)
//   brave      Brave Search Web API (https://api.search.brave.com/res/v1/web/search); needs a
//              private subscription token supplied by the operator (environment variable or
//              a private key file), sent only to api.search.brave.com.
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>
namespace nanshe::research {
struct SearchResult {
    std::string title, url, snippet;
    bool fetchable = false;          // url satisfies the DataPacket v1 https URL policy
};
struct ProviderRequest {
    std::string url;
    std::string expected_mime = "application/json";
    std::uint32_t max_bytes = 512u * 1024u;
    std::string header_host;                                     // credential binding host
    std::vector<std::pair<std::string, std::string>> headers;   // never logged
};
class ISearchProvider {
public:
    virtual ~ISearchProvider() = default;
    virtual std::string id() const = 0;
    virtual std::string display_name() const = 0;
    virtual bool configured(std::string& why) const = 0;
    virtual bool build_request(const std::string& query, unsigned count, ProviderRequest& out, std::string& why) const = 0;
    virtual bool parse_results(const std::string& json, std::vector<SearchResult>& out, std::string& why) const = 0;
};
std::unique_ptr<ISearchProvider> make_wikipedia_provider(const std::string& language = "en");
// Empty key: provider reports itself unconfigured (no request is built).
std::unique_ptr<ISearchProvider> make_brave_provider(std::string api_key);
// Percent-encodes everything outside RFC 3986 unreserved characters.
std::string url_encode(const std::string& s);
// Query policy: 1..200 bytes of UTF-8 text without control characters.
bool query_acceptable(const std::string& q) noexcept;
// Reads the Brave token from NANSHE_BRAVE_API_KEY, or from the file named by
// NANSHE_BRAVE_API_KEY_FILE (first line). Never prints it. Empty when absent.
std::string load_brave_api_key(std::string& source_label);
} // namespace nanshe::research
