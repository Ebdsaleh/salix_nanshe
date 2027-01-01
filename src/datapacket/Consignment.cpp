#include <datapacket/Consignment.h>
#include <datapacket/DataPacket.h>
#include <algorithm>
namespace salix::datapacket {
namespace {
bool terminal(ItemState s) noexcept {
    return s==ItemState::Admitted||s==ItemState::Rejected||s==ItemState::Held||
           s==ItemState::DeliveredForReading;
}
bool next(ItemState from,ItemState to) noexcept {
    if(terminal(from))return false;
    if(from==ItemState::Planned)
        return to==ItemState::Downloading||to==ItemState::Rejected||to==ItemState::Held;
    if(from==ItemState::Downloading)
        return to==ItemState::Quarantined||to==ItemState::Rejected||to==ItemState::Held||
               to==ItemState::DeliveredForReading;
    if(from==ItemState::Quarantined)
        return to==ItemState::Scanning||to==ItemState::Rejected||to==ItemState::Held;
    if(from==ItemState::Scanning)
        return to==ItemState::Admitted||to==ItemState::Rejected||to==ItemState::Held;
    return false;
}
void put(std::vector<std::uint8_t>& out,std::uint64_t v,unsigned bytes) {
    for(unsigned i=0;i<bytes;++i)out.push_back(static_cast<std::uint8_t>(v>>(i*8)));
}
bool put_text(std::vector<std::uint8_t>& out,const std::string& s,std::size_t cap) {
    if(s.size()>cap)return false;
    put(out,s.size(),2);out.insert(out.end(),s.begin(),s.end());
    return true;
}
}
ConsignmentReport::ConsignmentReport(const DataPacketManifest& manifest)
    :valid_(validate_manifest(manifest)),manifest_id_(manifest.id),
     correlation_id_(manifest.correlation_id) {
    if(!valid_)return;
    for(const auto& item:manifest.items){
        ids_.push_back(item.id);
        ConsignmentEvent event;
        event.item_id=item.id;
        event.evidence.requested_url=item.requested_url;
        event.evidence.declared_mime=item.expected_mime;
        events_.push_back(std::move(event));
    }
}
bool ConsignmentReport::transition(std::uint64_t id,ItemState to,Decision reason,
                                  std::uint64_t time,std::uint64_t duration,
                                  const Provenance& snapshot) {
    if(!valid_||events_.size()>=512||id==0||
       std::find(ids_.begin(),ids_.end(),id)==ids_.end())return false;
    const ConsignmentEvent* last=nullptr;
    for(const auto& event:events_)if(event.item_id==id)last=&event;
    if(!last||!next(last->state,to)||time<last->timestamp_ms)return false;
    if(snapshot.requested_url!=last->evidence.requested_url||
       snapshot.declared_mime!=last->evidence.declared_mime)return false;
    if(to==ItemState::Admitted) {
        if(last->state!=ItemState::Scanning||snapshot.scan!=ScanResult::Clean||
           !snapshot.exact_hash_approved||snapshot.content_bytes==0||
           snapshot.detected_mime!=snapshot.declared_mime||
           snapshot.scanner_provider.empty()||snapshot.scanner_version.empty()||
           reason!=Decision::Approved||
           std::all_of(snapshot.digest.begin(),snapshot.digest.end(),
                       [](std::uint8_t b){return b==0;}))return false;
    } else if(reason==Decision::Approved)return false;
    if(to==ItemState::DeliveredForReading) {
        // Reading-only delivery: attested bytes with an identified text MIME and digest,
        // never scanned/approved (that would be an admission) and never a file.
        if(reason!=Decision::ReadingOnly||snapshot.scan!=ScanResult::NotRun||
           snapshot.exact_hash_approved||snapshot.content_bytes==0||
           snapshot.detected_mime.empty()||snapshot.final_url.empty()||
           std::all_of(snapshot.digest.begin(),snapshot.digest.end(),
                       [](std::uint8_t b){return b==0;}))return false;
    } else if(reason==Decision::ReadingOnly)return false;
    if(to==ItemState::Rejected && reason==Decision::Pending)return false;
    if(to==ItemState::Scanning && last->state!=ItemState::Quarantined)
        return false;
    // Validate bounded evidence before inserting an immutable snapshot.
    if(snapshot.requested_url.size()>1024||snapshot.final_url.size()>1024||
       snapshot.declared_mime.size()>96||snapshot.detected_mime.size()>96||
       snapshot.scanner_provider.size()>96||snapshot.scanner_version.size()>96||
       snapshot.connected_ip.size()>64||snapshot.redirect_chain.size()>4||
       snapshot.resolved_ips.size()>8||snapshot.connected_ips.size()>5||
       snapshot.requested_domain.size()>253||snapshot.final_domain.size()>253||
       snapshot.content_bytes>MaxItemBytes)return false;
    for(const auto& u:snapshot.redirect_chain)if(u.size()>1024)return false;
    for(const auto& ip:snapshot.resolved_ips)if(ip.size()>64)return false;
    for(const auto& ip:snapshot.connected_ips)if(ip.size()>64)return false;
    events_.push_back({id,to,reason,time,duration,snapshot});return true;
}
bool ConsignmentReport::finished() const noexcept {
    if(!valid_)return false;
    for(const auto id:ids_){ItemState state=ItemState::Planned;
        for(const auto& event:events_)if(event.item_id==id)state=event.state;
        if(!terminal(state))return false;}
    return true;
}
std::vector<Digest> ConsignmentReport::admitted_hashes() const {
    std::vector<Digest> result;
    if(!finished())return result;
    for(const auto id:ids_) {
        for(auto it=events_.rbegin();it!=events_.rend();++it) {
            if(it->item_id!=id)continue;
            if(it->state==ItemState::Admitted)
                result.push_back(it->evidence.digest);
            break;
        }
    }
    return result;
}
bool ConsignmentReport::serialize(std::vector<std::uint8_t>& output) const {
    if(!valid_||events_.size()>512)return false;
    std::vector<std::uint8_t> encoded{'D','P','R','1'};
    put(encoded,1,2);put(encoded,events_.size(),2);
    put(encoded,manifest_id_,8);put(encoded,correlation_id_,8);
    for(const auto& e:events_) {
        put(encoded,e.item_id,8);
        put(encoded,static_cast<std::uint8_t>(e.state),1);
        put(encoded,static_cast<std::uint8_t>(e.decision),1);
        put(encoded,static_cast<std::uint8_t>(e.evidence.scan),1);
        put(encoded,e.evidence.exact_hash_approved?1:0,1);
        put(encoded,e.timestamp_ms,8);put(encoded,e.duration_ms,8);
        put(encoded,e.evidence.content_bytes,4);
        encoded.insert(encoded.end(),e.evidence.digest.begin(),e.evidence.digest.end());
        const auto& p=e.evidence;
        if(!put_text(encoded,p.requested_url,1024)||
           !put_text(encoded,p.final_url,1024)||
           !put_text(encoded,p.declared_mime,96)||
           !put_text(encoded,p.detected_mime,96)||
           !put_text(encoded,p.connected_ip,64)||
           !put_text(encoded,p.scanner_provider,96)||
           !put_text(encoded,p.scanner_version,96)||
           !put_text(encoded,p.requested_domain,253)||
           !put_text(encoded,p.final_domain,253))return false;
        put(encoded,p.redirect_chain.size(),1);
        for(const auto& s:p.redirect_chain)
            if(!put_text(encoded,s,1024))return false;
        put(encoded,p.resolved_ips.size(),1);
        for(const auto& s:p.resolved_ips)if(!put_text(encoded,s,64))return false;
        put(encoded,p.connected_ips.size(),1);
        for(const auto& s:p.connected_ips)if(!put_text(encoded,s,64))return false;
        if(encoded.size()>1024u*1024u)return false;
    }
    output=std::move(encoded);return true;
}
bool ReputationLedger::operator_decide(Indicator kind,const std::string& key,
                                        Reputation level,std::uint64_t time) {
    if(history_.size()>=128||key.empty()||key.size()>1024||
       static_cast<unsigned>(kind)<1||static_cast<unsigned>(kind)>4||
       static_cast<unsigned>(level)>2||
       (!history_.empty()&&time<history_.back().time_ms))return false;
    for(unsigned char c:key)if(c<=0x20||c>=0x7f)return false;
    history_.push_back({kind,key,level,time});return true;
}
Reputation ReputationLedger::lookup(Indicator kind,const std::string& key) const noexcept {
    for(auto it=history_.rbegin();it!=history_.rend();++it)
        if(it->indicator==kind&&it->exact_value==key)return it->level;
    return Reputation::Neutral;
}
}