#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

// AP1 v1 local profile. Legacy DPM1 / DPR1 are separate contracts.
namespace ap1 {
// The wire profile is descriptive. Only the local scanner boundary can admit.
inline constexpr char scanPolicy[] = "local-scan-text-v1";
using Bytes = std::vector<std::uint8_t>;
using U = std::array<std::uint8_t, 16>;
using D = std::array<std::uint8_t, 32>;
struct Error : std::runtime_error {
    std::string reason;
    explicit Error(const std::string& code) : std::runtime_error(code), reason(code) {}
};
D hash(const Bytes&);
D hash(const std::string&);
struct Binding {
    U epoch{};
    D conversation{}, previousJournalPin{};
    U message{};
    std::uint64_t request = 2, correlation = 0;
    U order{};
    std::uint32_t questionBytes = 0;
    D questionHash{}, profileHash{};
};
bool operator==(const Binding&, const Binding&) noexcept;
inline bool operator!=(const Binding& a, const Binding& b) noexcept { return !(a == b); }
struct Caps {
    U clientNonce{};
    std::uint8_t count = 8;
    std::uint32_t file = 262144, total = 1048576, chunk = 16384;
    std::uint8_t mode = 0;
    std::uint32_t ttlMs = 30000;
};
struct Selection {
    Caps caps;
    U epoch{};
    D offerHash{}, policyDigest{};
};
struct Item {
    U id{};
    std::uint8_t origin = 0, method = 0;
    std::string source, display, expectedMime = "text/plain", format, purpose = "answer-question";
    std::optional<std::uint64_t> declaredSize;
    std::optional<D> expectedHash;
    std::uint32_t maxBytes = 0;
    // Parent and Web are forbidden and must be encoded as absent.
};
struct Order {
    Binding binding;
    std::string destination = "resident-context", policy = "local-dev-text-v1";
    std::uint32_t policyVersion = 1;
    U grant{};
    std::uint8_t permission = 0;
    std::uint32_t ttlMs = 30000;
    std::vector<Item> items;
};
struct Event {
    Binding binding;
    D manifest{};
    std::uint8_t actor = 0;
    std::uint64_t seq = 0;
    D prev{};
    std::uint64_t elapsedMs = 0;
    std::optional<U> item;
    std::uint16_t attempt = 0;
    std::string event, reason = "OK";
    std::optional<std::uint64_t> observedBytes;
    std::optional<D> digest, detail;
};
struct Row {
    U id{};
    std::uint16_t attempts = 0;
    std::uint8_t acquired = 0;
    std::optional<D> finalLocator;
    std::string observedMime;
    std::optional<std::uint64_t> bytes;
    std::optional<D> hash;
    std::uint8_t quarantine = 0;
    std::string scanner, scannerVersion;
    std::uint8_t verdict = 0, scanner_executed = 0, malware_clearance = 0;
    std::string policy = "local-dev-text-v1";
    std::uint8_t decision = 0, transport = 0;
    std::optional<D> representation;
    std::uint32_t includedBytes = 0;
    std::uint8_t outcome = 0;
    std::string reason = "OK";
};
struct Report {
    Binding binding;
    D manifest{};
    std::uint32_t revision = 1;
    std::optional<D> prior;
    std::uint8_t issuer = 0, phase = 0;
    D eventHead{};
    std::vector<Row> rows;
};
struct Proof {
    U call{};
    D modelDigest{}, stageDigest{};
    std::uint32_t formattedTokens = 0, evaluatedTokens = 0, effectiveOutput = 0;
    std::uint8_t backend = 0;
    D coverageMapDigest{};
};
struct ReceiptRow {
    U id{};
    std::uint32_t bytes = 0;
    std::optional<D> hash;
    std::string status = "Pending";
    std::uint32_t coverageStart = 0, coverageEnd = 0;
};
struct Receipt {
    Binding binding;
    D manifest{}, offer{}, report{};
    std::uint8_t phase = 0;
    D eventHead{};
    std::uint32_t receiptSeq = 0;
    D previous{};
    std::vector<ReceiptRow> rows;
    std::optional<Proof> proof;
};
struct Segment {
    Binding binding;
    D manifest{}, offer{};
    U id{};
    std::uint32_t index = 0, offset = 0;
    Bytes chunk; // size and digest derived on encoding, verified on decoding
};
struct EndSet {
    Binding binding;
    D manifest{}, offer{};
    std::uint32_t segmentCount = 0, totalBytes = 0;
};
struct Abort {
    Binding binding;
    D manifest{};
    std::string reason = "CANCEL";
};
Bytes encode(const Binding&);
Bytes encode(const Caps&);
Bytes encode(const Selection&);
Bytes encode(const Order&);
Bytes encode(const Event&);
Bytes encode(const Report&);
Bytes encode(const Receipt&);
Bytes encode(const Segment&);
Bytes encode(const EndSet&);
Bytes encode(const Abort&);
Binding decodeBinding(const Bytes&);
Caps decodeCaps(const Bytes&);
Selection decodeSelection(const Bytes&);
Order decodeOrder(const Bytes&);
Event decodeEvent(const Bytes&);
Report decodeReport(const Bytes&);
Receipt decodeReceipt(const Bytes&);
Segment decodeSegment(const Bytes&);
EndSet decodeEndSet(const Bytes&);
Abort decodeAbort(const Bytes&);
} // namespace ap1
