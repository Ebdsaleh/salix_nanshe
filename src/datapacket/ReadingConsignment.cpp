#include <datapacket/ReadingConsignment.h>
#include <chrono>
#include <utility>
namespace salix::datapacket {
namespace {
std::uint64_t ticks() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
std::uint64_t utc_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}
} // namespace

bool reading_mime_accepts(const std::string& expected,const std::string& response) noexcept {
    if(!canonical_mime(expected)||!canonical_mime(response))return false;
    if(expected=="text/html")
        return response=="text/html"||response=="application/xhtml+xml"||response=="text/plain";
    if(expected=="text/plain")return response=="text/plain";
    if(expected=="application/json")return response=="application/json";
    return false;
}

ReadingOutcome ReadingConsignment::run(const DataPacketManifest& m,const std::atomic<bool>& cancelled) {
    ReadingOutcome result(m);
    if(!result.report.valid())return result;
    result.valid=true;
    for(const auto& item:m.items) {
        const auto start=ticks();
        Provenance p;
        p.requested_url=item.requested_url;
        p.declared_mime=item.expected_mime;
        auto step=[&](ItemState state,Decision reason) {
            return result.report.transition(item.id,state,reason,utc_ms(),ticks()-start,p);
        };
        if(cancelled.load()){step(ItemState::Held,Decision::Cancelled);continue;}
        if(!reading_mime_accepts(item.expected_mime,item.expected_mime)) {
            step(ItemState::Rejected,Decision::Policy);continue;      // not a reading request
        }
        if(!step(ItemState::Downloading,Decision::Pending)){result.valid=false;break;}
        FetchEvidence e;
        if(!fetcher_.acquire(FetchRequest{m.id,m.correlation_id,item},cancelled,e)) {
            step(cancelled.load()?ItemState::Held:ItemState::Rejected,
                 cancelled.load()?Decision::Cancelled:Decision::FetchError);
            continue;
        }
        if(cancelled.load()){step(ItemState::Held,Decision::Cancelled);continue;}
        if(e.bytes.empty()||e.bytes.size()>item.max_bytes||e.bytes.size()>MaxItemBytes||
           !verify_attested_fetch(m,item,e,verifier_,ledger_,p)) {
            step(ItemState::Rejected,Decision::Policy);continue;
        }
        p.content_bytes=static_cast<std::uint32_t>(e.bytes.size());
        p.digest=sha256(e.bytes);
        const std::string& mime=e.attestation.observed.response_mime;   // signed, not claimed
        if(!reading_mime_accepts(item.expected_mime,mime)||!passive_utf8_text(e.bytes)) {
            p.detected_mime=canonical_mime(mime)?mime:std::string();
            step(ItemState::Rejected,Decision::MimeMismatch);continue;
        }
        p.detected_mime=mime;
        Packet packet;
        packet.kind=PacketKind::PassiveText;
        packet.correlation_id=m.correlation_id;
        packet.mime=mime;
        packet.payload=std::move(e.bytes);
        packet.content_sha256=p.digest;
        std::vector<std::uint8_t> encoded;
        Packet check;
        // Deliver exactly what a separate consumer would decode: encode, then re-decode
        // (hash, kind, lengths) before reporting delivery.
        if(!encode_packet(packet,encoded)||!decode_packet(encoded,check)||
           check.kind!=PacketKind::PassiveText||!equal_digest(check.content_sha256,p.digest)) {
            step(ItemState::Rejected,Decision::Policy);continue;
        }
        if(!step(ItemState::DeliveredForReading,Decision::ReadingOnly)){result.valid=false;break;}
        result.delivered.push_back({item.id,std::move(check),p});
        result.encoded_packets.push_back(std::move(encoded));
    }
    if(!result.report.finished())result.valid=false;
    return result;
}
} // namespace salix::datapacket
