#pragma once
#ifdef _WIN32
// Isolated M03 PDF broker. Scanner first, exact-hash approval second, parser
// last. Shared WindowsInspection, NSH2 and VCCC are not used.
#include "InspectionBroker.h"
#include "PdfPolicy.h"
#include "PrivateQuarantine.h"
#include <datapacket/MonotonicClock.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace nanshe::win_research {

enum class PdfDisposition {
    Held = 0,
    Rejected,
    Derived
};

struct PdfAttestation {
    bool attested = false;
    std::string declared_mime;
    salix::datapacket::Digest digest{};
};

struct PdfOutcome {
    PdfDisposition disposition = PdfDisposition::Held;
    PdfError error = PdfError::None;
    PdfCompleteness completeness = PdfCompleteness::Unknown;
    std::string detail;
    std::vector<std::uint8_t> text;
    std::vector<PdfPage> pages;
    std::vector<std::uint8_t> sdp1;
    salix::datapacket::Digest source_digest{};
    salix::datapacket::Digest approval_digest{};
    salix::datapacket::Digest derived_digest{};
    std::uint64_t approval_epoch = 0;
    bool worker_retired = true;
    int launches = 0;
};

struct PdfLaunchRequest {
    std::vector<std::uint8_t> bytes;
    std::array<std::uint8_t, kPdfChallengeBytes> challenge{};
    std::uint64_t timeout_ms = kPdfWallMs;
};

struct PdfLaunchResult {
    bool retired = false;
    bool timed_out = false;
    bool cancelled = false;
    std::vector<std::uint8_t> frame;
    std::string detail;
};

class IPdfWorker {
public:
    virtual ~IPdfWorker() = default;
    virtual bool launch(const PdfLaunchRequest& request,
                        const std::atomic<bool>& cancelled,
                        PdfLaunchResult& result) = 0;
    virtual int launches() const noexcept = 0;
};

class ISandboxGate {
public:
    virtual ~ISandboxGate() = default;
    virtual bool prove(std::string& detail) = 0;
};

class UnavailableSandbox final : public ISandboxGate {
public:
    bool prove(std::string& detail) override;
};

class ProvenSandboxForTest final : public ISandboxGate {
public:
    bool prove(std::string& detail) override;
};

enum class FakePdfMode {
    Good = 0,
    Malformed,
    Slow,
    OverBudget,
    AuthorityText,
    Crash
};

class FakePdfWorker final : public IPdfWorker {
public:
    explicit FakePdfWorker(FakePdfMode mode, std::uint64_t delay_ms = 0);
    bool launch(const PdfLaunchRequest& request,
                const std::atomic<bool>& cancelled,
                PdfLaunchResult& result) override;
    int launches() const noexcept override { return launches_.load(); }

private:
    FakePdfMode mode_;
    std::uint64_t delay_ms_ = 0;
    std::atomic<int> launches_{0};
};

class AppContainerSandbox final : public ISandboxGate {
public:
    bool prove(std::string& detail) override;
};

class ProcessPdfWorker final : public IPdfWorker {
public:
    explicit ProcessPdfWorker(std::wstring helper_path);
    bool launch(const PdfLaunchRequest& request,
                const std::atomic<bool>& cancelled,
                PdfLaunchResult& result) override;
    int launches() const noexcept override { return launches_; }

private:
    std::wstring helper_path_;
    int launches_ = 0;
};

class PdfBroker {
public:
    PdfBroker(PrivateQuarantine& store,
              InspectionBroker& inspection,
              IPdfWorker& worker,
              ISandboxGate& sandbox,
              const salix::datapacket::IMonotonicClock& clock,
              std::uint64_t timeout_ms);

    PdfOutcome extract(const std::string& token,
                       const PdfAttestation& attestation,
                       const salix::datapacket::Digest* approval_digest,
                       const std::atomic<bool>& cancelled);
    PdfOutcome extract(const std::string& token,
                       const PdfAttestation& attestation,
                       const salix::datapacket::Digest* approval_digest,
                       const std::atomic<bool>& cancelled,
                       std::uint64_t approval_epoch);
    std::uint64_t approval_epoch() const noexcept { return approval_epoch_; }

private:
    PrivateQuarantine& store_;
    InspectionBroker& inspection_;
    IPdfWorker& worker_;
    ISandboxGate& sandbox_;
    const salix::datapacket::IMonotonicClock& clock_;
    std::uint64_t timeout_ms_ = 0;
    mutable std::mutex mu_;
    std::uint64_t approval_epoch_ = 1;
    std::string cached_token_;
    salix::datapacket::Digest cached_source_{};
    PdfOutcome cached_;
    bool have_cache_ = false;
};

const char* pdf_disposition_name(PdfDisposition disposition) noexcept;
const char* pdf_error_name(PdfError error) noexcept;
const char* pdf_completeness_name(PdfCompleteness completeness) noexcept;
std::uint64_t pdf_correlation_id(const salix::datapacket::Digest& source) noexcept;

} // namespace nanshe::win_research
#endif
