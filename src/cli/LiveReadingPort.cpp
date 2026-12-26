#include <cli/LiveReadingPort.h>
namespace nanshe::cli {
bool LiveReadingPort::bind_headers(const std::string& host, const std::vector<std::pair<std::string, std::string>>& headers) {
    nanshe::net::HeaderBinding b;
    b.host = host;
    b.headers = headers;
    const bool ok = fetcher_.bind_headers(std::move(b));
    return ok;
}
std::string LiveReadingPort::failure(std::uint64_t id, std::string& detail) {
    const auto d = fetcher_.diagnosis(id);
    detail = d.detail;
    for (const auto& h : d.hops)
        if (h.status != 0 && h.status != 200 && (h.status < 300 || h.status > 399)) detail += " http_status=" + std::to_string(h.status);
    return d.category;
}
std::vector<std::string> LiveReadingPort::hop_lines(std::uint64_t id) {
    std::vector<std::string> out;
    for (const auto& h : fetcher_.diagnosis(id).hops) {
        std::string l = h.host + " dialed=" + h.dialed_ip + " peer=" + h.peer_ip;
        if (!h.tls_version.empty()) l += " " + h.tls_version + " " + h.tls_cipher;
        l += std::string(" chain=") + (h.tls_chain_validated ? "verified" : "NOT-verified") +
             " hostname=" + (h.tls_hostname_validated ? "verified" : "NOT-verified");
        if (!h.verify_text.empty() && h.verify_code != 0) l += " (" + h.verify_text + ")";
        if (!h.cert_issuer.empty()) l += " issuer=" + h.cert_issuer;
        l += std::string(" request_sent=") + (h.request_sent ? "yes" : "no");
        if (h.status) l += " http=" + std::to_string(h.status);
        if (!h.mime.empty()) l += " type=" + h.mime + (h.charset.empty() ? "" : "; charset=" + h.charset);
        out.push_back(l);
    }
    return out;
}
} // namespace nanshe::cli
