#pragma once
// Salix DataPacket v1 reading lane (M01). Passive and portable: no network, OS, model,
// provider or NSH1 dependency. It carries a user-approved DPM1 request through an
// injected IRestrictedFetcher, verifies the signed transport observation with the same
// policy as RetrievalPipeline (verify_attested_fetch), accepts only strict UTF-8 text in
// a small set of reading MIME types, records every step in a DPR1 ConsignmentReport and
// delivers SDP1 PassiveText packets for READING ONLY.
//
// This is deliberately NOT file admission: nothing is staged, scanned or approved, and a
// delivered packet grants no command, tool, path or callback authority. Binary or
// executable content is refused here; it can only use RetrievalPipeline (quarantine,
// scanner, exact-hash operator approval). Payload SHA-256 is integrity metadata, not
// authentication of the source.
#include <datapacket/RetrievalPipeline.h>
#include <atomic>
#include <string>
#include <vector>
namespace salix::datapacket {
// Reading MIME families. A manifest item declares one of the canonical expectations
// below; the attested response MIME must belong to the same family.
//   text/html        accepts text/html, application/xhtml+xml, text/plain
//   text/plain       accepts text/plain
//   application/json accepts application/json
bool reading_mime_accepts(const std::string& expected,const std::string& response) noexcept;
struct ReadItem {
    std::uint64_t item_id=0;
    Packet packet;            // SDP1 PassiveText, digest-verified by re-decoding
    Provenance provenance;    // from the VERIFIED observation (final URL, chain, IPs)
};
struct ReadingOutcome {
    bool valid=false;
    ConsignmentReport report;
    std::vector<ReadItem> delivered;
    std::vector<std::vector<std::uint8_t>> encoded_packets;   // exact SDP1 bytes delivered
    explicit ReadingOutcome(const DataPacketManifest& m):report(m){}
};
class ReadingConsignment final {
public:
    ReadingConsignment(IRestrictedFetcher& fetcher,const IAttestationVerifier& verifier,
                       NonceLedger& ledger)
        :fetcher_(fetcher),verifier_(verifier),ledger_(ledger){}
    // Synchronous; items are processed in manifest order. Cancellation is checked
    // before and after every fetch; a cancelled item ends Held/Cancelled.
    ReadingOutcome run(const DataPacketManifest& manifest,const std::atomic<bool>& cancelled);
private:
    IRestrictedFetcher& fetcher_;
    const IAttestationVerifier& verifier_;
    NonceLedger& ledger_;
};
} // namespace salix::datapacket
