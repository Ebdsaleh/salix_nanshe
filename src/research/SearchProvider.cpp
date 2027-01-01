#include <research/SearchProvider.h>
#include <research/HtmlText.h>
#include <research/Json.h>
#include <datapacket/NetworkPolicy.h>
#include <datapacket/RedirectPolicy.h>
#include <cstdlib>
#include <fstream>
namespace nanshe::research {
namespace {
bool url_fetchable(const std::string& url) {
    std::string host, canonical;
    return url.size() <= 1024 && salix::datapacket::parse_https_url(url, host) &&
           salix::datapacket::canonicalise_https_url(url, canonical);
}
std::string clean(const std::string& s, std::size_t cap) {
    return utf8_prefix(html_to_text(s, cap * 2).text, cap);    // snippets may carry <span>/<strong>
}
class Wikipedia final : public ISearchProvider {
public:
    explicit Wikipedia(std::string lang) : lang_(std::move(lang)) {}
    std::string id() const override { return "wikipedia"; }
    std::string display_name() const override { return "Wikipedia (" + lang_ + ", MediaWiki search API, keyless)"; }
    bool configured(std::string& why) const override {
        for (const char c : lang_) if (!(c >= 'a' && c <= 'z') && c != '-') { why = "invalid language code"; return false; }
        if (lang_.empty() || lang_.size() > 12) { why = "invalid language code"; return false; }
        why.clear(); return true;
    }
    bool build_request(const std::string& q, unsigned count, ProviderRequest& out, std::string& why) const override {
        if (!configured(why)) return false;
        if (!query_acceptable(q)) { why = "query must be 1-200 bytes of text"; return false; }
        if (count == 0 || count > 10) count = 5;
        out = ProviderRequest{};
        out.url = "https://" + lang_ + ".wikipedia.org/w/api.php?action=query&list=search&format=json&formatversion=2&utf8=1&srprop=snippet&srlimit=" +
                  std::to_string(count) + "&srsearch=" + url_encode(q);
        return true;
    }
    bool parse_results(const std::string& json, std::vector<SearchResult>& out, std::string& why) const override {
        out.clear();
        JsonValue v;
        if (!parse_json(json, v, why)) return false;
        const JsonValue* err = v.get("error");
        if (err) { const std::string* info = err->str("info"); why = "provider error: " + (info ? utf8_prefix(*info, 160) : std::string("unspecified")); return false; }
        const JsonValue* query = v.get("query");
        const JsonValue* search = query ? query->get("search") : nullptr;
        if (!search || search->type != JsonValue::Type::Array) { why = "response has no query.search array"; return false; }
        for (const auto& item : search->items) {
            if (out.size() >= 10) break;
            const std::string* title = item.str("title");
            if (!title || title->empty() || title->size() > 255) continue;
            std::string path;
            for (const char c : *title) path.push_back(c == ' ' ? '_' : c);
            SearchResult r;
            r.title = utf8_prefix(*title, 200);
            r.url = "https://" + lang_ + ".wikipedia.org/wiki/" + url_encode(path);
            const std::string* snip = item.str("snippet");
            r.snippet = snip ? clean(*snip, 300) : std::string();
            r.fetchable = url_fetchable(r.url);
            out.push_back(std::move(r));
        }
        why.clear();
        return true;
    }
private:
    std::string lang_;
};
class Brave final : public ISearchProvider {
public:
    explicit Brave(std::string key) : key_(std::move(key)) {}
    ~Brave() override { for (char& c : key_) c = '\0'; }
    std::string id() const override { return "brave"; }
    std::string display_name() const override { return "Brave Search Web API (subscription token required)"; }
    bool configured(std::string& why) const override {
        if (key_.empty()) { why = "no Brave Search API token configured (set NANSHE_BRAVE_API_KEY or NANSHE_BRAVE_API_KEY_FILE)"; return false; }
        if (key_.size() > 200) { why = "API token is too long"; return false; }
        for (const unsigned char c : key_) if (c < 0x21 || c > 0x7e) { why = "API token contains invalid characters"; return false; }
        why.clear(); return true;
    }
    bool build_request(const std::string& q, unsigned count, ProviderRequest& out, std::string& why) const override {
        if (!configured(why)) return false;
        if (!query_acceptable(q)) { why = "query must be 1-200 bytes of text"; return false; }
        if (count == 0 || count > 20) count = 5;
        out = ProviderRequest{};
        out.url = "https://api.search.brave.com/res/v1/web/search?q=" + url_encode(q) + "&count=" + std::to_string(count) +
                  "&text_decorations=false&extra_snippets=false&safesearch=moderate";
        out.header_host = "api.search.brave.com";
        out.headers = {{"Accept", "application/json"}, {"X-Subscription-Token", key_}};
        return true;
    }
    bool parse_results(const std::string& json, std::vector<SearchResult>& out, std::string& why) const override {
        out.clear();
        JsonValue v;
        if (!parse_json(json, v, why)) return false;
        const JsonValue* web = v.get("web");
        const JsonValue* results = web ? web->get("results") : nullptr;
        if (!results) {
            const JsonValue* type = v.get("type");
            if (type && type->type == JsonValue::Type::String && type->text == "ErrorResponse") { why = "provider returned an ErrorResponse"; return false; }
            why.clear();
            return true;                        // valid response, no web results
        }
        if (results->type != JsonValue::Type::Array) { why = "web.results is not an array"; return false; }
        for (const auto& item : results->items) {
            if (out.size() >= 20) break;
            const std::string* title = item.str("title");
            const std::string* url = item.str("url");
            if (!title || !url || url->empty() || url->size() > 1024) continue;
            SearchResult r;
            r.title = clean(*title, 200);
            r.url = *url;
            const std::string* d = item.str("description");
            r.snippet = d ? clean(*d, 300) : std::string();
            r.fetchable = url_fetchable(r.url);
            out.push_back(std::move(r));
        }
        why.clear();
        return true;
    }
private:
    std::string key_;
};
} // namespace

std::string url_encode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~') out.push_back(static_cast<char>(c));
        else { out.push_back('%'); out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]); }
    }
    return out;
}
bool query_acceptable(const std::string& q) noexcept {
    if (q.empty() || q.size() > 200) return false;
    bool visible = false;
    for (const unsigned char c : q) { if (c < 0x20 || c == 0x7f) return false; if (c != ' ') visible = true; }
    return visible;
}
namespace {
std::string env_value(const char* name) {
#if defined(_MSC_VER)
    char* v = nullptr;
    std::size_t n = 0;
    std::string out;
    if (_dupenv_s(&v, &n, name) == 0 && v) { out = v; for (std::size_t i = 0; i < n && v[i]; ++i) v[i] = '\0'; std::free(v); }
    return out;
#else
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
#endif
}
} // namespace
std::string load_brave_api_key(std::string& source) {
    source.clear();
    {
        std::string k = env_value("NANSHE_BRAVE_API_KEY");
        if (!k.empty()) { source = "environment NANSHE_BRAVE_API_KEY"; return k; }
    }
    const std::string f = env_value("NANSHE_BRAVE_API_KEY_FILE");
    if (!f.empty()) {
        std::ifstream in(f, std::ios::binary);
        std::string line;
        if (in && std::getline(in, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!line.empty()) { source = "key file named by NANSHE_BRAVE_API_KEY_FILE"; return line; }
        }
    }
    return std::string();
}
std::unique_ptr<ISearchProvider> make_wikipedia_provider(const std::string& language) { return std::make_unique<Wikipedia>(language); }
std::unique_ptr<ISearchProvider> make_brave_provider(std::string api_key) { return std::make_unique<Brave>(std::move(api_key)); }
} // namespace nanshe::research
