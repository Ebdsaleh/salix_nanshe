#pragma once
#include <datapacket/Consignment.h>
#include <datapacket/DataPacket.h>
#include <atomic>
#include <future>
#include <string>
#include <vector>
namespace salix::datapacket {
struct NetworkHop {
    std::string url;
    std::vector<std::string> resolved_ips;
    std::string connected_ip;
    bool tls_verified=false;
    bool peer_pinned=false;
};
struct FetchEvidence {
    std::vector<NetworkHop> hops;
    std::string response_mime;
    std::vector<std::uint8_t> bytes;
    unsigned http_status=0;
};
// A production adapter MUST enforce HTTPS/TLS and pinned DNS peer IPs during
// the connection, including every redirect. An after-the-fact claim is not
// authentication. No live network adapter is enabled by this library.
class IRestrictedFetcher {
public:
    virtual ~IRestrictedFetcher()=default;
    // Safe default: explicit transport injection is required for any I/O.
    // Clear stale candidate evidence on failure; never imply a successful fetch.
    virtual bool acquire(const ManifestItem&,const std::atomic<bool>&,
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
    RetrievalPipeline(IRestrictedFetcher& fetcher,IQuarantineStore& quarantine,
                      IContentScanner& scanner,IAdmission& admission)
        :fetcher_(fetcher),quarantine_(quarantine),scanner_(scanner),
         admission_(admission){}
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
    std::atomic<bool> busy_{false};
};
bool detect_passive_mime(const std::vector<std::uint8_t>& bytes,
                         std::string& mime) noexcept;
}