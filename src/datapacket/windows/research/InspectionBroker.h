#pragma once
#ifdef _WIN32
// Supervises exact-byte scan of a quarantined object. A clean scanner label
// never admits bytes. Admission requires a later exact-hash operator decision.
#include "PrivateQuarantine.h"
#include <datapacket/MonotonicClock.h>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace nanshe::win_research {

enum class BrokerDisposition {
    Held = 0,
    Rejected,
    CleanPendingApproval,
    Admitted
};

struct BrokerOutcome {
    BrokerDisposition disposition = BrokerDisposition::Held;
    salix::datapacket::ScanEvidence evidence;
    salix::datapacket::Digest digest{};
    std::vector<std::uint8_t> bytes;
    std::string detail;
    bool worker_retired = true;
};

class FixtureScanner final : public salix::datapacket::IContentScanner {
public:
    explicit FixtureScanner(salix::datapacket::ScanResult result,
                            std::uint64_t delay_ms = 0);
    salix::datapacket::ScanEvidence scan(const std::vector<std::uint8_t>& bytes) override;
    int calls() const noexcept { return calls_; }

private:
    salix::datapacket::ScanResult result_;
    std::uint64_t delay_ms_ = 0;
    int calls_ = 0;
};

class InspectionBroker {
public:
    InspectionBroker(PrivateQuarantine& store,
                     salix::datapacket::IContentScanner& scanner,
                     const salix::datapacket::IMonotonicClock& clock,
                     std::uint64_t timeout_ms);

    BrokerOutcome inspect(const std::string& token, const std::atomic<bool>& cancelled);
    BrokerOutcome approve_exact_hash(const std::string& token,
                                     const salix::datapacket::Digest& digest);
    const BrokerOutcome& last() const noexcept { return last_; }

private:
    PrivateQuarantine& store_;
    salix::datapacket::IContentScanner& scanner_;
    const salix::datapacket::IMonotonicClock& clock_;
    std::uint64_t timeout_ms_ = 0;
    BrokerOutcome last_;
    std::string last_token_;
    bool clean_pending_ = false;
};

const char* disposition_name(BrokerDisposition disposition) noexcept;

} // namespace nanshe::win_research
#endif
