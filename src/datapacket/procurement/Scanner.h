#pragma once
#include "ScanSignature.h"
#include <chrono>
#include <memory>

namespace ap1 {
// nanshe.scan/1. Local adapter contract only. No filenames or model instructions.
// All times in the signed protocol are Unix milliseconds.
enum class ScanVerdict : std::uint8_t {
    Clean = 1, Malicious = 2, Unavailable = 3, Error = 4, Suspicious = 5,
    Timeout = 6, Cancelled = 7
};
struct ScanRequest {
    D manifest{}, target{};
    U item{}, challenge{};
    std::uint64_t bytes = 0, issued = 0;
    std::uint8_t actor = 0;
};
struct ScanClaim {
    D requestHash{}, target{};
    std::uint64_t bytes = 0, started = 0, completed = 0, definitions = 0;
    std::string provider, engine, signatures;
    ScanVerdict verdict = ScanVerdict::Error;
    ScanSignature signature{};
};
Bytes scanRequestBytes(const ScanRequest&);
Bytes scanSigningBytes(const ScanClaim&);

// The trusted adapter owns the isolation boundary and worker lifetime. All
// calls must be nonblocking. No references into the resident may escape.
// poll returns nullopt while pending. Destruction cancels and retires work.
class ScanJob {
public:
    virtual ~ScanJob() = default;
    virtual std::optional<ScanClaim> poll() = 0;
};
using Deadline = std::chrono::steady_clock::time_point;
using StartScan = std::unique_ptr<ScanJob>(ScanRequest, std::shared_ptr<const Bytes>, Deadline);
// Supplied by a separately built, locally trusted adapter target only.
StartScan beginProviderScan;

struct ScanTrust {
    std::string provider;
    ScanPublicKey key{};
    StartScan* begin = nullptr;
};
// Fixed at link time in both actors. Never derived from an order or claim.
ScanTrust installedScanTrust();
} // namespace ap1
