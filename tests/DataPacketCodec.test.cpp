#include <datapacket/DataPacket.h>
#include <datapacket/Manifest.h>
#include <datapacket/NetworkPolicy.h>
#include <datapacket/Consignment.h>
#include <iostream>
#include <string>
#include <vector>
using namespace salix::datapacket;
namespace {
std::string hex(const Digest& d) {
    static constexpr char h[]="0123456789abcdef";
    std::string s;for(auto v:d){s.push_back(h[v>>4]);s.push_back(h[v&15]);}return s;
}
Packet packet() {
    Packet p;p.kind=PacketKind::PassiveText;p.correlation_id=17;
    p.mime="text/plain";p.payload={'h','e','l','l','o'};
    p.content_sha256=sha256(p.payload);return p;
}
DataPacketManifest manifest() {
    DataPacketManifest m;m.id=11;m.correlation_id=17;
    m.items.push_back({1,"https://docs.example.org/article","text/plain",
                       "research",1024});return m;
}
bool advance(ConsignmentReport& r,Provenance& p) {
    return r.transition(1,ItemState::Downloading,Decision::Pending,1,1,p)&&
           r.transition(1,ItemState::Quarantined,Decision::Pending,2,1,p)&&
           r.transition(1,ItemState::Scanning,Decision::Pending,3,1,p);
}
bool run(std::string scenario) {
    auto p=packet();auto m=manifest();
    if(scenario=="sha_empty")return hex(sha256(nullptr,0))==
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
    if(scenario=="sha_abc"){const std::string s="abc";return hex(sha256(
        reinterpret_cast<const std::uint8_t*>(s.data()),s.size()))==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";}
    if(scenario=="sha_million"){std::vector<std::uint8_t> b(1000000,'a');return hex(sha256(b))==
        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0";}
    std::vector<std::uint8_t> encoded;
    if(scenario.rfind("packet_",0)==0){
        if(!encode_packet(p,encoded))return false;
        Packet out;
        if(scenario=="packet_roundtrip")
            return decode_packet(encoded,out)&&out.correlation_id==17&&
                out.payload==p.payload&&out.mime==p.mime;
        if(scenario=="packet_hash")encoded.back()^=1;
        else if(scenario=="packet_header")encoded[0]=0;
        else if(scenario=="packet_length")encoded[20]=255;
        else if(scenario=="packet_flags")encoded[8]=1;
        else if(scenario=="packet_version")encoded[4]=2;
        else if(scenario=="packet_type")encoded[6]=255;
        else if(scenario=="packet_trailing")encoded.push_back(0);
        else if(scenario=="packet_reserved")encoded[60]=1;
        else if(scenario=="packet_mime")encoded[64]='X';
        else if(scenario=="packet_atomic"){encoded[0]=0;out=packet();}
        else if(scenario=="packet_oversize"){p.payload.resize(MaxPacketPayload+1);p.content_sha256=sha256(p.payload);
            return !encode_packet(p,encoded);}
        else return false;
        if(scenario=="packet_atomic")
            return !decode_packet(encoded,out)&&out.payload==packet().payload;
        return !decode_packet(encoded,out);
    }
    if(scenario.rfind("manifest_",0)==0){
        if(scenario=="manifest_duplicate_id")m.items.push_back({1,"https://docs.example.org/new","text/plain","research",200});
        if(scenario=="manifest_duplicate_url")m.items.push_back({2,m.items[0].requested_url,"text/plain","research",200});
        if(scenario=="manifest_budget")for(int i=2;i<11;++i)m.items.push_back({
            static_cast<std::uint64_t>(i),"https://docs.example.org/"+std::to_string(i),
            "text/plain","research",MaxItemBytes});
        if(scenario=="manifest_zero")m.id=0;
        if(scenario=="manifest_http")m.items[0].requested_url="http://docs.example.org/a";
        if(scenario=="manifest_overlong")m.items[0].purpose=std::string(65,'x');
        if(scenario=="manifest_duplicate_id"||scenario=="manifest_duplicate_url"||
           scenario=="manifest_budget"||scenario=="manifest_zero"||
           scenario=="manifest_http"||scenario=="manifest_overlong")
            return !encode_manifest(m,encoded);
        if(!encode_manifest(m,encoded))return false;
        DataPacketManifest out;
        if(scenario=="manifest_roundtrip")
            return decode_manifest(encoded,out)&&out.id==m.id&&
                   out.items.size()==1&&out.items[0].requested_url==m.items[0].requested_url;
        if(scenario=="manifest_corrupt")encoded[0]=0;
        else if(scenario=="manifest_trailing")encoded.push_back(0);
        else if(scenario=="manifest_bad_reserved")encoded[44]=1;
        else if(scenario=="manifest_truncated")encoded.pop_back();
        else if(scenario=="manifest_atomic"){encoded[0]=0;out=m;}
        else return false;
        if(scenario=="manifest_atomic")
            return !decode_manifest(encoded,out)&&out.items.size()==m.items.size();
        return !decode_manifest(encoded,out);
    }
    std::string host;
    if(scenario=="url_https")return parse_https_url("https://docs.example.org/a?x=1",host)&&host=="docs.example.org";
    if(scenario=="url_userinfo")return !parse_https_url("https://user@docs.example.org/a",host);
    if(scenario=="url_loopback")return !parse_https_url("https://127.0.0.1/file",host);
    if(scenario=="url_private")return !public_ip("10.0.0.1")&&!public_ip("169.254.169.254")&&!public_ip("172.16.0.1");
    if(scenario=="url_ipv6")return !public_ip("2001:4860:4860::8888")&&!parse_https_url("https://[::1]/",host);
    if(scenario=="url_bad_dns")return !public_ip("192.0.2.1")&&!public_ip("100.64.0.1")&&public_ip("8.8.8.8");
    if(scenario=="url_special_use")return !public_ip("192.0.0.1")&&
        !public_ip("192.0.0.9")&&public_ip("8.8.4.4");
    if(scenario=="url_redirect")return !approved_endpoint({"8.8.8.8"},"8.8.4.4")&&approved_endpoint({"8.8.8.8"},"8.8.8.8");
    if(scenario.rfind("state_",0)==0 || scenario.rfind("report_",0)==0) {
        ConsignmentReport r(m);
        Provenance evidence;
        evidence.requested_url=m.items[0].requested_url;
        evidence.declared_mime="text/plain";
        if(scenario=="state_invalid")
            return !r.transition(1,ItemState::Admitted,Decision::Approved,1,0,evidence);
        if(!advance(r,evidence))return false;
        if(scenario=="state_scan_gate")
            return !r.transition(1,ItemState::Admitted,Decision::Approved,4,1,evidence);
        evidence.scan=ScanResult::Clean;evidence.exact_hash_approved=true;
        evidence.digest=p.content_sha256;evidence.content_bytes=5;
        evidence.detected_mime="text/plain";
        evidence.scanner_provider="fixture";
        evidence.scanner_version="v1";
        if(scenario=="state_reject")
            return r.transition(1,ItemState::Rejected,Decision::Malware,4,1,evidence)&&
                   !r.transition(1,ItemState::Admitted,Decision::Approved,5,1,evidence);
        if(!r.transition(1,ItemState::Admitted,Decision::Approved,4,1,evidence))return false;
        if(scenario=="state_path")
            return r.finished()&&r.admitted_hashes().size()==1&&
                   equal_digest(r.admitted_hashes()[0],p.content_sha256);
        if(scenario=="report_immutable") {
            const auto earlier=r.events()[1].evidence;
            evidence.requested_url="https://other.example.org/a";
            return earlier.requested_url==m.items[0].requested_url &&
                   !r.transition(1,ItemState::Admitted,Decision::Approved,5,1,evidence);
        }
        if(scenario=="report_deterministic"){
            std::vector<std::uint8_t> a,b;
            return r.serialize(a)&&r.serialize(b)&&a==b&&a.size()>24;
        }
        return false;
    }
    if(scenario=="reputation_reversible"){
        ReputationLedger ledger;
        return ledger.operator_decide(Indicator::Hash,"deadbeef",Reputation::Block,1)&&
               ledger.lookup(Indicator::Hash,"deadbeef")==Reputation::Block&&
               ledger.lookup(Indicator::Ip,"8.8.8.8")==Reputation::Neutral&&
               ledger.operator_decide(Indicator::Hash,"deadbeef",Reputation::Neutral,2)&&
               ledger.lookup(Indicator::Hash,"deadbeef")==Reputation::Neutral&&
               ledger.history().size()==2;
    }
    return false;
}
}
int main(int argc,char** argv){
    if(argc!=2)return 2;
    const bool ok=run(argv[1]);
    if(!ok){std::cerr<<"FAIL datapacket "<<argv[1]<<'\n';return 1;}
    std::cout<<"PASS datapacket "<<argv[1]<<'\n';
    return 0;
}
