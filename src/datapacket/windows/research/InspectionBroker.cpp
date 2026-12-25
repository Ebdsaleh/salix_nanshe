#ifdef _WIN32
#include "InspectionBroker.h"
#include <chrono>
#include <future>
#include <thread>

namespace nanshe::win_research {

const char* disposition_name(BrokerDisposition disposition) noexcept {
    switch (disposition) {
    case BrokerDisposition::Held: return "held";
    case BrokerDisposition::Rejected: return "rejected";
    case BrokerDisposition::CleanPendingApproval: return "clean-pending-approval";
    case BrokerDisposition::Admitted: return "admitted";
    }
    return "unknown";
}

FixtureScanner::FixtureScanner(salix::datapacket::ScanResult result, std::uint64_t delay_ms)
    : result_(result), delay_ms_(delay_ms) {}

salix::datapacket::ScanEvidence FixtureScanner::scan(const std::vector<std::uint8_t>& bytes) {
    ++calls_;
    if (delay_ms_ > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms_));
    }
    salix::datapacket::ScanEvidence evidence;
    evidence.provider = "nanshe.win_research.fixture";
    evidence.version = "fixture-v1";
    if (bytes.empty()) {
        evidence.result = salix::datapacket::ScanResult::Error;
        return evidence;
    }
    evidence.result = result_;
    return evidence;
}

InspectionBroker::InspectionBroker(PrivateQuarantine& store,
                                   salix::datapacket::IContentScanner& scanner,
                                   const salix::datapacket::IMonotonicClock& clock,
                                   std::uint64_t timeout_ms)
    : store_(store), scanner_(scanner), clock_(clock), timeout_ms_(timeout_ms) {}

BrokerOutcome InspectionBroker::inspect(const std::string& token, const std::atomic<bool>& cancelled) {
    BrokerOutcome out;
    last_ = BrokerOutcome{};
    last_token_.clear();
    clean_pending_ = false;
    if (cancelled.load()) {
        out.detail = "cancelled before scan";
        last_ = out;
        return out;
    }
    std::vector<std::uint8_t> bytes;
    if (!store_.read_immutable(token, bytes) || bytes.empty()) {
        out.detail = "exact readback failed";
        last_ = out;
        return out;
    }
    FileIdentity id;
    if (!store_.identity(token, id)) {
        out.detail = "identity unavailable";
        last_ = out;
        return out;
    }
    out.digest = id.digest;

    const std::uint64_t start = clock_.now_ms();
    std::atomic<bool> done{false};
    salix::datapacket::ScanEvidence evidence;
    std::thread worker([&] {
        evidence = scanner_.scan(bytes);
        done.store(true);
    });

    while (!done.load()) {
        if (cancelled.load() || (clock_.now_ms() > start + timeout_ms_)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (!done.load()) {
        worker.join();
        out.disposition = BrokerDisposition::Held;
        out.evidence.result = salix::datapacket::ScanResult::Unavailable;
        out.evidence.provider = "nanshe.win_research.fixture";
        out.detail = cancelled.load() ? "cancelled during scan" : "scan deadline exceeded";
        out.worker_retired = true;
        last_ = out;
        return out;
    }
    worker.join();
    out.worker_retired = true;
    out.evidence = evidence;
    switch (evidence.result) {
    case salix::datapacket::ScanResult::Clean:
        out.disposition = BrokerDisposition::CleanPendingApproval;
        out.detail = "clean scan is not admission";
        clean_pending_ = true;
        last_token_ = token;
        break;
    case salix::datapacket::ScanResult::Malicious:
        out.disposition = BrokerDisposition::Rejected;
        out.detail = "scanner reported malicious";
        break;
    case salix::datapacket::ScanResult::Unavailable:
    case salix::datapacket::ScanResult::Error:
    case salix::datapacket::ScanResult::NotRun:
    default:
        out.disposition = BrokerDisposition::Held;
        out.detail = "scanner unavailable, error or unknown";
        break;
    }
    last_ = out;
    return out;
}

BrokerOutcome InspectionBroker::approve_exact_hash(const std::string& token,
                                                   const salix::datapacket::Digest& digest) {
    BrokerOutcome out = last_;
    out.bytes.clear();
    if (!clean_pending_ || token != last_token_ ||
        !salix::datapacket::equal_digest(digest, last_.digest)) {
        out.disposition = BrokerDisposition::Held;
        out.detail = "exact-hash approval refused";
        last_ = out;
        return out;
    }
    std::vector<std::uint8_t> bytes;
    if (!store_.read_immutable(token, bytes)) {
        out.disposition = BrokerDisposition::Held;
        out.detail = "readback failed at approval";
        last_ = out;
        return out;
    }
    const auto now = salix::datapacket::sha256(bytes);
    if (!salix::datapacket::equal_digest(now, digest)) {
        out.disposition = BrokerDisposition::Held;
        out.detail = "hash changed before approval";
        last_ = out;
        return out;
    }
    out.disposition = BrokerDisposition::Admitted;
    out.bytes = std::move(bytes);
    out.detail = "operator exact-hash approval";
    clean_pending_ = false;
    last_ = out;
    return out;
}

} // namespace nanshe::win_research
#endif
