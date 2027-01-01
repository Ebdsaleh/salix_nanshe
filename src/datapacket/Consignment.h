#pragma once
#include <datapacket/Manifest.h>
#include <datapacket/Sha256.h>
#include <cstdint>
#include <string>
#include <vector>
namespace salix::datapacket {
enum class ItemState : std::uint8_t {
    Planned=1,Downloading=2,Quarantined=3,Scanning=4,
    Admitted=5,Rejected=6,Held=7,
    // Reading lane (M01): attested, validated UTF-8 text delivered to a reader for
    // display/summarising ONLY. It is NOT an admission: no file is staged, scanned or
    // approved, and the bytes confer no command, tool or filesystem authority.
    DeliveredForReading=8
};
enum class ScanResult : std::uint8_t {NotRun=0,Clean=1,Malicious=2,Error=3,Unavailable=4};
enum class Decision : std::uint8_t {
    Pending=0,Policy=1,FetchError=2,MimeMismatch=3,
    ScannerFailure=4,Malware=5,OperatorRefused=6,Approved=7,Cancelled=8,
    ReadingOnly=9   // the only decision allowed for DeliveredForReading
};
struct Provenance {
    std::string requested_url,final_url,declared_mime,detected_mime;
    std::vector<std::string> redirect_chain,resolved_ips,connected_ips;
    std::string requested_domain,final_domain,connected_ip;
    std::string scanner_provider,scanner_version;
    Digest digest{};
    std::uint32_t content_bytes=0;
    ScanResult scan=ScanResult::NotRun;
    bool exact_hash_approved=false;
};
// Immutable snapshots once appended. Current state is derived from the last
// event, never mutated in place or silently removed.
struct ConsignmentEvent {
    std::uint64_t item_id=0;
    ItemState state=ItemState::Planned;
    Decision decision=Decision::Pending;
    std::uint64_t timestamp_ms=0;
    std::uint64_t duration_ms=0;
    Provenance evidence;
};
class ConsignmentReport {
public:
    explicit ConsignmentReport(const DataPacketManifest& manifest);
    bool valid() const noexcept {return valid_;}
    bool transition(std::uint64_t item,ItemState to,Decision why,
                    std::uint64_t timestamp_ms,std::uint64_t duration_ms,
                    const Provenance& snapshot);
    bool finished() const noexcept;
    std::vector<Digest> admitted_hashes() const;
    // Canonical passive DPR1 audit serialization. Never execute or interpret
    // any URLs, source text or scanner messages found in this report.
    bool serialize(std::vector<std::uint8_t>& output) const;
    const std::vector<ConsignmentEvent>& events() const noexcept {return events_;}
private:
    bool valid_=false;
    std::uint64_t manifest_id_=0,correlation_id_=0;
    std::vector<std::uint64_t> ids_;
    std::vector<ConsignmentEvent> events_;
};
enum class Indicator : std::uint8_t {Hash=1,Url=2,Domain=3,Ip=4};
enum class Reputation : std::uint8_t {Neutral=0,Watch=1,Block=2};
struct ReputationDecision {
    Indicator indicator=Indicator::Hash;
    std::string exact_value;
    Reputation level=Reputation::Neutral;
    std::uint64_t time_ms=0;
};
class ReputationLedger {
public:
    // Explicit operator action ONLY; an automatic malware result does not
    // poison a shared CDN, IP or whole domain.
    bool operator_decide(Indicator type,const std::string& exact,
                         Reputation level,std::uint64_t time_ms);
    Reputation lookup(Indicator type,const std::string& exact) const noexcept;
    const std::vector<ReputationDecision>& history() const noexcept {return history_;}
private:
    std::vector<ReputationDecision> history_;
};
}