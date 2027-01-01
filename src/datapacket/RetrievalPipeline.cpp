#include <datapacket/DnsPinning.h>
#include <datapacket/RetrievalPipeline.h>
#include <datapacket/NetworkPolicy.h>
#include <datapacket/RedirectPolicy.h>
#include <datapacket/JsonSyntax.h>
#include <algorithm>
#include <chrono>
#include <utility>
namespace salix::datapacket {
namespace {
std::uint64_t ticks() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<
        std::chrono::milliseconds>(std::chrono::steady_clock::now()
        .time_since_epoch()).count());
}
std::uint64_t utc_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<
        std::chrono::milliseconds>(std::chrono::system_clock::now()
        .time_since_epoch()).count());
}
bool utf8(const std::vector<std::uint8_t>& v) noexcept {
    for(std::size_t i=0;i<v.size();){
        const auto b=v[i++];
        if(b==0)return false;
        if(b<0x20&&b!='\n'&&b!='\r'&&b!='\t')return false;
        if(b<0x80)continue;
        unsigned rest=b>=0xC2&&b<=0xDF?1:b>=0xE0&&b<=0xEF?2:
                      b>=0xF0&&b<=0xF4?3:0;
        if(rest==0||rest>v.size()-i)return false;
        const auto first=v[i];
        if((b==0xE0&&first<0xA0)||(b==0xED&&first>0x9F)||
           (b==0xF0&&first<0x90)||(b==0xF4&&first>0x8F))return false;
        while(rest--)if((v[i++]&0xC0)!=0x80)return false;
    }
    return true;
}
// Re-applies policy to the VERIFIED, signed observation. Legacy claim fields of
// FetchEvidence are deliberately never read.
bool attested_evidence(const DataPacketManifest& m,const ManifestItem& item,
                       const FetchEvidence& e,const IAttestationVerifier& verifier,
                       NonceLedger& ledger,Provenance& p) {
    if(!e.attested)return false;
    const auto& a=e.attestation;
    const auto& o=a.observed;
    if(!verifier.verify(a))return false;
    if(o.manifest_id!=m.id||o.correlation_id!=m.correlation_id||
       o.item_id!=item.id)return false;
    if(o.hops.empty()||o.hops.size()>MaxAttestedHops||o.http_status!=200||
       !o.complete)return false;
    if(o.hops.front().url!=item.requested_url)return false;
    if(a.content_size!=e.bytes.size()||
       !equal_digest(a.content_sha256,sha256(e.bytes)))return false;
    // Redirect chain (CP7). Every hop must canonicalise; later hops must already be
    // canonical; no canonical-equivalent revisit; and each hop's signed redirect status
    // and Location must, under the shared policy, resolve to exactly the next hop's URL.
    std::vector<std::string> canon;
    canon.reserve(o.hops.size());
    for(std::size_t i=0;i<o.hops.size();++i) {
        std::string c;
        if(!canonicalise_https_url(o.hops[i].url,c)||(i>0&&o.hops[i].url!=c))return false;
        for(const auto& earlier:canon)
            if(earlier==c)return false; // redirect loop / canonical-equivalent revisit
        canon.push_back(std::move(c));
    }
    for(std::size_t i=0;i<o.hops.size();++i) {
        const auto& hop=o.hops[i];
        if(i+1<o.hops.size()) {
            std::string next;
            if(!is_redirect_status(hop.redirect_status)||
               resolve_redirect_target(canon[i],hop.location,next)!=LocationVerdict::Ok||
               next!=canon[i+1])return false;
        } else if(hop.redirect_status!=0||!hop.location.empty())return false;
        std::string domain;
        if(!parse_https_url(hop.url,domain)||!hop.tls_chain_validated||
           !hop.tls_hostname_validated||hop.connected_ip!=hop.dialed_ip||
           !approved_endpoint(hop.resolved_ips,hop.connected_ip))return false;
        // DNS pinning contract (CP6): the whole answer set is valid and the transport
        // dialed exactly the first answer; the connected peer equals the dialed address
        // (checked above). Resolution evidence must be fresh and ordered per hop.
        if(validate_answers(hop.resolved_ips)!=PinVerdict::Pinned||
           hop.dialed_ip!=hop.resolved_ips.front())return false;
        if(hop.resolved_at_ms>hop.dialed_at_ms||
           hop.dialed_at_ms-hop.resolved_at_ms>MaxResolutionAgeMs||
           hop.dialed_at_ms>a.issued_at_ms||
           a.issued_at_ms-hop.dialed_at_ms>MaxDialToIssueMs)return false;
        if(i>0&&hop.resolved_at_ms<o.hops[i-1].dialed_at_ms)return false; // re-resolve per hop
        if(i==0)p.requested_domain=domain;
        else p.redirect_chain.push_back(hop.url);
        p.final_domain=domain;
        p.resolved_ips.insert(p.resolved_ips.end(),
                              hop.resolved_ips.begin(),hop.resolved_ips.end());
        p.connected_ips.push_back(hop.connected_ip);
        p.connected_ip=hop.connected_ip;
    }
    if(p.resolved_ips.size()>8)return false;
    p.final_url=o.hops.back().url;
    // Last, so only fully valid evidence consumes a nonce. Bounded and fail closed.
    return ledger.consume(a.nonce,a.issued_at_ms)==ReplayVerdict::Accepted;
}
}
bool verify_attested_fetch(const DataPacketManifest& manifest,const ManifestItem& item,
                           const FetchEvidence& evidence,const IAttestationVerifier& verifier,
                           NonceLedger& ledger,Provenance& provenance) {
    return attested_evidence(manifest,item,evidence,verifier,ledger,provenance);
}
bool passive_utf8_text(const std::vector<std::uint8_t>& bytes) noexcept {
    return !bytes.empty()&&utf8(bytes);
}
bool detect_passive_mime(const std::vector<std::uint8_t>& bytes,
                         std::string& mime) noexcept {
    if(bytes.empty()||bytes.size()>MaxItemBytes)return false;
    if(bytes.size()>=8 && bytes[0]==137&&bytes[1]==80&&bytes[2]==78&&
       bytes[3]==71&&bytes[4]==13&&bytes[5]==10&&bytes[6]==26&&bytes[7]==10) {
        mime="image/png";return true;
    }
    if(bytes.size()>=3&&bytes[0]==255&&bytes[1]==216&&bytes[2]==255) {
        mime="image/jpeg";return true;
    }
    if(bytes.size()>=5&&bytes[0]=='%'&&bytes[1]=='P'&&bytes[2]=='D'&&
       bytes[3]=='F'&&bytes[4]=='-') {
        // PDF can contain active content; v1 deliberately holds it.
        return false;
    }
    if(!utf8(bytes))return false;
    std::size_t at=0,finish=bytes.size();
    while(at<finish&&(bytes[at]==' '||bytes[at]=='\n'||bytes[at]=='\t'||bytes[at]=='\r'))++at;
    while(finish>at&&(bytes[finish-1]==' '||bytes[finish-1]=='\n'||
          bytes[finish-1]=='\t'||bytes[finish-1]=='\r'))--finish;
    if(at<finish && (bytes[at]=='{'||bytes[at]=='[')) {
        if(!valid_json_syntax(bytes))return false;
        mime="application/json";return true;
    }
    mime="text/plain";return true;
}
std::future<PipelineOutcome> RetrievalPipeline::submit(
    DataPacketManifest manifest,std::atomic<bool>& cancelled) {
    if(busy_.exchange(true)) {
        std::promise<PipelineOutcome> rejected;
        rejected.set_value(PipelineOutcome(manifest)); // valid=false
        return rejected.get_future();
    }
    try {
        return std::async(std::launch::async,
             [this,manifest=std::move(manifest),&cancelled]() {
                struct Guard {
                    std::atomic<bool>& busy;
                    ~Guard(){busy.store(false);}
                } guard{busy_};
                return execute(manifest,cancelled);
             });
    } catch(...) {
        busy_.store(false);
        throw;
    }
}
PipelineOutcome RetrievalPipeline::execute(
    const DataPacketManifest& m,std::atomic<bool>& cancelled) {
    PipelineOutcome result(m);
    if(!result.report.valid())return result;
    result.valid=true;
    for(const auto& item:m.items) {
        const auto start=ticks();
        Provenance p;
        p.requested_url=item.requested_url;
        p.declared_mime=item.expected_mime;
        auto step=[&](ItemState state,Decision reason) {
            const auto duration=ticks()-start;
            return result.report.transition(item.id,state,reason,utc_ms(),
                                              duration,p);
        };
        if(cancelled.load()){step(ItemState::Held,Decision::Cancelled);continue;}
        if(!step(ItemState::Downloading,Decision::Pending)){result.valid=false;break;}
        FetchEvidence e;
        if(!fetcher_.acquire(FetchRequest{m.id,m.correlation_id,item},cancelled,e)){
            step(ItemState::Rejected,Decision::FetchError);continue;
        }
        if(cancelled.load()){step(ItemState::Held,Decision::Cancelled);continue;}
        if(e.bytes.empty()||e.bytes.size()>item.max_bytes||
           e.bytes.size()>MaxItemBytes||
           !attested_evidence(m,item,e,verifier_,ledger_,p)) {
            step(ItemState::Rejected,Decision::Policy);continue;
        }
        p.content_bytes=static_cast<std::uint32_t>(e.bytes.size());
        p.digest=sha256(e.bytes);
        if(!canonical_mime(e.attestation.observed.response_mime)||
           e.attestation.observed.response_mime!=item.expected_mime ||
           !detect_passive_mime(e.bytes,p.detected_mime)||
           p.detected_mime!=item.expected_mime) {
            step(ItemState::Rejected,Decision::MimeMismatch);continue;
        }
        std::string token;
        if(!quarantine_.stage(e.bytes,token)||token.empty()) {
            step(ItemState::Held,Decision::Policy);continue;
        }
        if(!step(ItemState::Quarantined,Decision::Pending)){result.valid=false;break;}
        std::vector<std::uint8_t> bytes;
        if(!quarantine_.read_immutable(token,bytes)||bytes.size()!=e.bytes.size()||
           !equal_digest(sha256(bytes),p.digest)){
            step(ItemState::Held,Decision::Policy);continue;
        }
        if(!step(ItemState::Scanning,Decision::Pending)){result.valid=false;break;}
        if(cancelled.load()){step(ItemState::Held,Decision::Cancelled);continue;}
        const auto scanned=scanner_.scan(bytes);
        p.scan=scanned.result;
        p.scanner_provider=scanned.provider;
        p.scanner_version=scanned.version;
        if(p.scan==ScanResult::Malicious){
            step(ItemState::Rejected,Decision::Malware);continue;
        }
        if(p.scan!=ScanResult::Clean||p.scanner_provider.empty()||
           p.scanner_version.empty()){
            step(ItemState::Held,Decision::ScannerFailure);continue;
        }
        if(cancelled.load()){step(ItemState::Held,Decision::Cancelled);continue;}
        p.exact_hash_approved=admission_.exact_hash_approved(
            item.id,p.digest,p.detected_mime);
        if(!p.exact_hash_approved){
            step(ItemState::Held,Decision::OperatorRefused);continue;
        }
        Packet packet;
        packet.kind=p.detected_mime=="text/plain"||p.detected_mime=="application/json"
            ? PacketKind::PassiveText : PacketKind::PassiveBinary;
        packet.correlation_id=m.correlation_id;
        packet.mime=p.detected_mime;
        packet.payload=std::move(bytes);
        packet.content_sha256=p.digest;
        std::vector<std::uint8_t> encoded;
        if(!encode_packet(packet,encoded)){
            step(ItemState::Held,Decision::Policy);continue;
        }
        if(!step(ItemState::Admitted,Decision::Approved)){result.valid=false;break;}
        result.admitted.push_back({item.id,std::move(packet)});
    }
    if(!result.report.finished())result.valid=false;
    return result;
}
}