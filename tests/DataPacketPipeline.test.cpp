#include <datapacket/RetrievalPipeline.h>
#include <datapacket/NetworkPolicy.h>
#include <datapacket/RestrictedFetchBudget.h>
#include "TestClock.h"
#include <iostream>
#include <limits>
#include <string>
#include <vector>
using namespace salix::datapacket;
namespace {
static_assert(MaxItemBytes == RestrictedMaxItemBytes,
              "Streaming guard and manifest item caps must remain aligned");
const std::string url="https://docs.example.org/research";
DataPacketManifest manifest() {
    DataPacketManifest m;m.id=101;m.correlation_id=303;
    m.items.push_back({7,url,"text/plain","research",1024});return m;
}
// Test transport: holds the authority and, like a real transport, signs what it
// "observed". The legacy claim fields below are the scripted observation.
ManualClock& test_clock() {
    static ManualClock c(5000);
    return c;
}
AttestationSigner& signer() {
    static AttestationSigner s(std::vector<std::uint8_t>(32,0x5a),test_clock());
    return s;
}
const HmacAttestationVerifier& verifier() {
    static HmacAttestationVerifier v(std::vector<std::uint8_t>(32,0x5a));
    return v;
}
struct Fetcher final : IRestrictedFetcher {
    FetchEvidence evidence;
    bool success=true;
    unsigned calls=0;
    Fetcher() {
        evidence.http_status=200;
        evidence.response_mime="text/plain";
        evidence.bytes={'h','e','l','l','o'};
        evidence.hops={{url,{"8.8.8.8"},"8.8.8.8",true,true}};
    }
    bool acquire(const FetchRequest& request,const std::atomic<bool>&,FetchEvidence& result) override {
        const ManifestItem& item=request.item;
        ++calls;
        if(!success)return false;
        result=evidence;
        TransportObservation o;
        o.manifest_id=101;o.correlation_id=303;o.item_id=item.id;
        for(const auto& h:evidence.hops) {
            AttestedHop a;
            a.url=h.url;a.resolved_ips=h.resolved_ips;a.connected_ip=h.connected_ip;
            // Legacy scripts: peer_pinned=false models a socket peer that differs
            // from the address the transport chose to dial.
            a.dialed_ip=h.peer_pinned?h.connected_ip:"1.1.1.1";
            a.tls_chain_validated=a.tls_hostname_validated=h.tls_verified;
            o.hops.push_back(a);
        }
        // The scripted legacy field is unsigned; the signed observation is uint16_t.
        // Refuse an out-of-range fixture value instead of truncating it into a
        // different, possibly valid-looking status.
        if(evidence.http_status>std::numeric_limits<std::uint16_t>::max())return false;
        o.http_status=static_cast<std::uint16_t>(evidence.http_status);
        o.response_mime=evidence.response_mime;
        o.complete=true;
        result.attested=signer().issue(o,evidence.bytes,result.attestation);
        return true;
    }
};
struct Store final : IQuarantineStore {
    std::vector<std::uint8_t> copy;
    bool corrupt=false,unavailable=false,staged=false;
    bool stage(const std::vector<std::uint8_t>& bytes,std::string& token) override {
        staged=true;
        copy=bytes;token="quarantine-token";return true;
    }
    bool read_immutable(const std::string&,std::vector<std::uint8_t>& out) override {
        if(unavailable)return false;
        out=copy;
        if(corrupt&&!out.empty())out.back()^=1;
        return true;
    }
};
struct Scanner final : IContentScanner {
    ScanResult status=ScanResult::Clean;
    unsigned calls=0;
    ScanEvidence scan(const std::vector<std::uint8_t>&) override {
        ++calls;return {status,"mock-scanner","fixture-v1"};
    }
};
struct Approver final : IAdmission {
    bool yes=true;
    unsigned calls=0;
    bool exact_hash_approved(std::uint64_t id,
                const Digest&,const std::string& mime) override {
        ++calls;
        return yes&&id==7&&(mime=="text/plain"||mime=="application/json");
    }
};
bool has_last(const PipelineOutcome& result,ItemState state) {
    const auto& events=result.report.events();
    return !events.empty()&&events.back().state==state;
}
bool run(const std::string& scenario) {
    Fetcher fetch;Store store;Scanner scanner;Approver approval;
    std::atomic<bool> cancel{false};
    if(scenario=="offline_default") {
        IRestrictedFetcher offline;
        FetchEvidence old;
        old.bytes={'s','t','a','l','e'};
        old.hops={{url,{"8.8.8.8"},"8.8.8.8",true,true}};
        if(offline.acquire(FetchRequest{101,303,manifest().items.front()},cancel,old) ||
           !old.bytes.empty() || !old.hops.empty() || old.http_status!=0)
            return false;
        NonceLedger ledger(test_clock(),ReplayPolicy{});
        RetrievalPipeline pipeline(offline,store,scanner,approval,verifier(),ledger);
        const auto result=pipeline.submit(manifest(),cancel).get();
        return result.valid && result.report.finished() &&
               result.admitted.empty() && has_last(result,ItemState::Rejected) &&
               fetch.calls==0 && scanner.calls==0 && approval.calls==0 &&
               !store.staged;
    }
    if(scenario=="no_scan"||scenario=="unscanned_cannot_deliver")scanner.status=ScanResult::Unavailable;
    else if(scenario=="scan_error")scanner.status=ScanResult::Error;
    else if(scenario=="malware")scanner.status=ScanResult::Malicious;
    else if(scenario=="no_operator")approval.yes=false;
    else if(scenario=="tampered_quarantine")store.corrupt=true;
    else if(scenario=="lost_quarantine")store.unavailable=true;
    else if(scenario=="fetch_failure")fetch.success=false;
    else if(scenario=="private_ip")fetch.evidence.hops[0].connected_ip="10.0.0.1";
    else if(scenario=="loopback_ip")fetch.evidence.hops[0].connected_ip="127.0.0.1";
    else if(scenario=="metadata_ip")fetch.evidence.hops[0].connected_ip="169.254.169.254";
    else if(scenario=="dns_rebind")fetch.evidence.hops[0].resolved_ips={"8.8.8.8"};
    else if(scenario=="dns_public_private_mix")
        fetch.evidence.hops[0].resolved_ips={"8.8.8.8","10.1.2.3"};
    else if(scenario=="dns_special_use") {
        fetch.evidence.hops[0].resolved_ips={"192.0.0.1"};
        fetch.evidence.hops[0].connected_ip="192.0.0.1";
    }
    else if(scenario=="excess_dns_addresses") {
        fetch.evidence.hops[0].resolved_ips=std::vector<std::string>(9,"8.8.8.8");
    }
    else if(scenario=="tls_missing")fetch.evidence.hops[0].tls_verified=false;
    else if(scenario=="unpinned")fetch.evidence.hops[0].peer_pinned=false;
    else if(scenario=="redirect_to_private")fetch.evidence.hops.push_back({
        "https://private.example.org/data",{"192.168.0.4"},"192.168.0.4",true,true});
    else if(scenario=="redirect_to_http")fetch.evidence.hops.push_back({
        "http://docs.example.org/insecure",{"8.8.8.8"},"8.8.8.8",true,true});
    else if(scenario=="redirect_tls_missing")fetch.evidence.hops.push_back({
        "https://public.example.org/redirect",{"8.8.4.4"},"8.8.4.4",false,true});
    else if(scenario=="redirect_peer_mismatch")fetch.evidence.hops.push_back({
        "https://public.example.org/redirect",{"8.8.8.8"},"8.8.4.4",true,true});
    else if(scenario=="redirect_over_limit")
        for(int n=0;n<5;++n)fetch.evidence.hops.push_back({
            "https://public.example.org/page"+std::to_string(n),
            {"8.8.4.4"},"8.8.4.4",true,true});
    else if(scenario=="status_302")fetch.evidence.http_status=302;
    else if(scenario=="status_65535")fetch.evidence.http_status=65535u;     // uint16_t maximum
    else if(scenario=="status_65536")fetch.evidence.http_status=65536u;     // would truncate to 0
    else if(scenario=="mime_mismatch")fetch.evidence.response_mime="image/png";
    else if(scenario=="header_lie")fetch.evidence.bytes={137,80,78,71,13,10,26,10,0};
    else if(scenario=="oversized")fetch.evidence.bytes.resize(1025,'x');
    else if(scenario=="unsupported_content")fetch.evidence.bytes={'%','P','D','F','-','1'};
    else if(scenario=="invalid_json") {
        fetch.evidence.response_mime="application/json";
        fetch.evidence.bytes={'{','b','a','d','}'};
    }
    else if(scenario=="valid_json") {
        fetch.evidence.response_mime="application/json";
        fetch.evidence.bytes={'{','"','o','k','"',':','t','r','u','e','}'};
    }
    else if(scenario=="cancelled")cancel=true;
    else if(scenario!="admitted"&&scenario!="roundtrip"&&
            scenario!="no_execute"&&scenario!="unscanned_cannot_deliver")
        return false;
    if(scenario=="dns_rebind")fetch.evidence.hops[0].connected_ip="8.8.4.4";
    NonceLedger ledger(test_clock(),ReplayPolicy{});
    RetrievalPipeline pipeline(fetch,store,scanner,approval,verifier(),ledger);
    auto request=manifest();
    if(scenario=="valid_json"||scenario=="invalid_json")
        request.items[0].expected_mime="application/json";
    auto outcome=pipeline.submit(request,cancel).get();
    const bool admitted=scenario=="admitted"||scenario=="roundtrip"||
                        scenario=="no_execute"||scenario=="valid_json";
    if(admitted) {
        if(!outcome.valid||!outcome.report.finished()||
           outcome.admitted.size()!=1||!has_last(outcome,ItemState::Admitted))
            return false;
        const auto& item=outcome.admitted[0];
        if(item.item_id!=7||item.packet.kind!=PacketKind::PassiveText||
           item.packet.mime!=(scenario=="valid_json"?"application/json":"text/plain")||
           item.packet.correlation_id!=303)
            return false;
        if(scenario=="roundtrip"){
            std::vector<std::uint8_t> serialized;
            Packet recovered;
            return encode_packet(item.packet,serialized)&&
                decode_packet(serialized,recovered)&&
                recovered.payload==fetch.evidence.bytes;
        }
        if(scenario=="no_execute")
            return item.packet.payload==fetch.evidence.bytes;
        return scanner.calls==1&&approval.calls==1&&store.staged;
    }
    if(!outcome.admitted.empty()||!outcome.report.finished())return false;
    if(scenario=="cancelled")return fetch.calls==0&&has_last(outcome,ItemState::Held);
    if(scenario=="no_scan"||scenario=="scan_error"||
       scenario=="no_operator"||scenario=="tampered_quarantine"||
       scenario=="lost_quarantine"||scenario=="unscanned_cannot_deliver")
        return has_last(outcome,ItemState::Held);
    return has_last(outcome,ItemState::Rejected);
}
}
int main(int argc,char** argv){
    if(argc!=2)return 2;
    const bool ok=run(argv[1]);
    if(!ok){std::cerr<<"FAIL pipeline "<<argv[1]<<'\n';return 1;}
    std::cout<<"PASS pipeline "<<argv[1]<<'\n';return 0;
}
