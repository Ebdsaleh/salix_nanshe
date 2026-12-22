#pragma once
// Glue between the portable research session and the native live fetcher (M01).
#include <net/LiveFetcher.h>
#include <research/ResearchSession.h>
namespace nanshe::cli {
class LiveReadingPort final : public nanshe::research::IReadingPort {
public:
    LiveReadingPort(nanshe::net::OnlineGate& gate, nanshe::net::LiveReadingFetcher& fetcher) : gate_(gate), fetcher_(fetcher) {}
    bool online() const override { return gate_.online(); }
    salix::datapacket::IRestrictedFetcher& fetcher() override { return fetcher_; }
    bool bind_headers(const std::string& host, const std::vector<std::pair<std::string, std::string>>& headers) override;
    void clear_headers() override { fetcher_.clear_headers(); }
    std::string failure(std::uint64_t item_id, std::string& detail) override;
    std::vector<std::string> hop_lines(std::uint64_t item_id) override;
private:
    nanshe::net::OnlineGate& gate_;
    nanshe::net::LiveReadingFetcher& fetcher_;
};
} // namespace nanshe::cli
