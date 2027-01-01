#pragma once
#include <datapacket/Consignment.h>
#include <datapacket/ConnectionAttestation.h>
#include <datapacket/ReplayLedger.h>
#include <datapacket/DataPacket.h>
#include <atomic>
#include <future>
#include <string>
#include <vector>
namespace salix::datapacket {
// UNTRUSTED CLAIMS. NetworkHop and the claim fields of FetchEvidence are kept only
// as inert diagnostics for existing callers. The pipeline never consults them for
// any decision; trust comes solely from a verified ConnectionAttestation.
struct NetworkHop {
    std::string url;
    std::vector<std::string> resolved_ips;
    std::string connected_ip;
    bool tls_verified=false;
    bool peer_pinned=false;
};
struct FetchEvidence {
    std::vector<NetworkHop> hops;   // UNTRUSTED claim, ignored by the pipeline
    std::string response_mime;      // UNTRUSTED claim, ignored by the pipeline
    std::vector<std::uint8_t> bytes;
    unsigned http_status=0;         // UNTRUSTED claim, ignored by the pipeline
    // Transport-produced evidence. Absent (attested=false) => fail closed.
    bool attested=false;
    ConnectionAttestation attestation;
};
// A production adapter MUST enforce HTTPS/TLS and pinned DNS peer IPs during
// the connection, including every redirect, and then obtain a
// ConnectionAttestation for the exact bytes from its AttestationSigner.
// Flags or fields a fetcher merely asserts are not authentication. No live
// network adapter is enabled by this library.
// Authoritative request context. The PIPELINE builds it from the validated manifest;
// a fetcher or driver must pass these identifiers through unchanged and must never
// invent or replace them. The pipeline re-checks them against the signed observation.
struct FetchRequest {
    std::uint64_t manifest_id=0;
    std::uint64_t correlation_id=0;
    const ManifestItem& item;
};
class IRestrictedFetcher {
public:
    virtual ~IRestrictedFetcher()=default;
    // Safe default: explicit transport injection is required for any I/O.
    // Clear stale candidate evidence on failure; never imply a successful fetch.
    virtual bool acquire(const FetchRequest&,const std::atomic<bool>&,
                         FetchEvidence& result) {
        result=FetchEvidence{};
        return false;
    }
};
class IQuarantineStore {
public:
    virtual ~IQuarantineStore()=default;
    // Opaque owner-held token. Only store can resolve it to an isolated file.
    virtual bool stage(const std::vector<std::uint8_t>&,
                       std::string& token)=0;
    virtual bool read_immutable(const std::string& token,
                       std::vector<std::uint8_t>& bytes)=0;
};
struct ScanEvidence {
    ScanResult result=ScanResult::Unavailable;
    std::string provider,version;
};
class IContentScanner {
public:
    virtual ~IContentScanner()=default;
    virtual ScanEvidence scan(const std::vector<std::uint8_t>&)=0;
};
class IAdmission {
public:
    virtual ~IAdmission()=default;
    // Must represent a specific operator decision for THIS item and hash.
    virtual bool exact_hash_approved(std::uint64_t item,
            const Digest&,const std::string& mime)=0;
};
struct AdmittedContent {
    std::uint64_t item_id=0;
    Packet packet; // passive, digest verified; no source URL execution
};
struct PipelineOutcome {
    bool valid=false;
    ConsignmentReport report;
    std::vector<AdmittedContent> admitted;
    explicit PipelineOutcome(const DataPacketManifest& m):report(m){}
};
class RetrievalPipeline {
public:
    // The verifier and the replay ledger are mandatory: there is no default trust
    // path. An invalid verifier or ledger rejects every consignment. The ledger may
    // be shared by several pipelines; it must outlive them.
    RetrievalPipeline(IRestrictedFetcher& fetcher,IQuarantineStore& quarantine,
                      IContentScanner& scanner,IAdmission& admission,
                      const IAttestationVerifier& verifier,NonceLedger& ledger)
        :fetcher_(fetcher),quarantine_(quarantine),scanner_(scanner),
         admission_(admission),verifier_(verifier),ledger_(ledger){}
    // At most one running consignment per instance. Owner must retain
    // injected adapters and pipeline until future has completed.
    std::future<PipelineOutcome> submit(DataPacketManifest manifest,
                                        std::atomic<bool>& cancelled);
private:
    PipelineOutcome execute(const DataPacketManifest& manifest,
                             std::atomic<bool>& cancelled);
    IRestrictedFetcher& fetcher_;
    IQuarantineStore& quarantine_;
    IContentScanner& scanner_;
    IAdmission& admission_;
    const IAttestationVerifier& verifier_;
    NonceLedger& ledger_;
    std::atomic<bool> busy_{false};
};
bool detect_passive_mime(const std::vector<std::uint8_t>& bytes,
                         std::string& mime) noexcept;
// Shared by RetrievalPipeline and ReadingConsignment (M01): verifies the attestation
// MAC, re-applies the URL/redirect/DNS-pin/peer/TLS/ID/size/hash policy to the SIGNED
// observation (never the untrusted claim fields), fills provenance and consumes the
// nonce last. False on any failure.
bool verify_attested_fetch(const DataPacketManifest& manifest,const ManifestItem& item,
                           const FetchEvidence& evidence,const IAttestationVerifier& verifier,
                           NonceLedger& ledger,Provenance& provenance);
// Strict UTF-8 text with only TAB/LF/CR controls and no NUL.
bool passive_utf8_text(const std::vector<std::uint8_t>& bytes) noexcept;
}