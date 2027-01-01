#include "Records.h"
#include <datapacket/DataPacket.h>
#include <datapacket/Consignment.h>
#include <algorithm>
#include <fstream>
#include <iostream>

namespace {
using namespace ap1;
namespace dp = salix::datapacket;
void check(bool ok) { if (!ok) throw std::runtime_error("T02 mismatch"); }
template<class F> void refuse(F f, const std::string& expected = {}) {
    std::string first;
    for (unsigned i=0; i<2; ++i) {
        try { f(); throw std::runtime_error("T02 unexpected acceptance"); }
        catch (const Error& e) {
            check(!e.reason.empty() && (!i || first == e.reason));
            if (!expected.empty()) check(e.reason == expected);
            first = e.reason;
        }
    }
}

template<class T> T exact(const Bytes& b, T (*parse)(const Bytes&)) {
    auto value = parse(b);
    check(encode(value) == b && encode(value) == b);
    for (std::size_t n=0; n<b.size(); ++n)
        refuse([&]{ parse(Bytes(b.begin(),b.begin()+n)); });
    Bytes extra = b;
    extra.push_back(0);
    refuse([&]{ parse(extra); });
    return value;
}
std::uint64_t le(const Bytes& b, unsigned at, unsigned width) {
    std::uint64_t result = 0;
    while (width) result = 256*result + b.at(at + --width);
    return result;
}
Bytes line(std::istream& vectors, const std::string& name) {
    std::string key, hex;
    check(bool(vectors >> key >> hex) && key == name && hex.size()%2 == 0 && hex.size()<=65584);
    Bytes bytes;
    const std::string digits = "0123456789abcdef";
    for (std::size_t i=0; i<hex.size(); i+=2) {
        auto hi = digits.find(hex[i]), lo = digits.find(hex[i+1]);
        check(hi < 16 && lo < 16);
        bytes.push_back(static_cast<std::uint8_t>(hi*16+lo));
    }
    return bytes;
}

// Golden.txt was packed independently using Python struct little endian and
// hashlib. Each line is a complete NSH2 frame except the private JEV1 example.
// Event heads after Freeze and counters are fixtures, never inference evidence.
struct Vectors {
    std::ifstream in;
    std::uint64_t correlation = 0;
    Bytes frame(const std::string& name, unsigned type, unsigned seq) {
        const Bytes b = line(in,name);
        check(le(b,0,6)==0x023248534eULL && le(b,6,2)==type && le(b,8,4)==b.size()-24 &&
              le(b,12,8)==2 && le(b,20,4)==seq && le(b,44,4)==b.size()-112 && le(b,48,4)==24);
        Bytes wire(b.begin()+24,b.end()), again;
        dp::Packet p;
        check(dp::decode_packet(wire,p) && dp::encode_packet(p,again) && again==wire &&
              p.kind==dp::PacketKind::PassiveBinary && p.mime=="application/octet-stream" &&
              p.correlation_id==correlation);
        for (unsigned pos : {4u,8u,20u,28u,60u,static_cast<unsigned>(wire.size()-1)}) {
            auto bad = wire;
            bad[pos]^=1;
            dp::Packet other;
            check(!dp::decode_packet(bad,other));
        }
        return p.payload;
    }
};

void legacy(const Bytes& order, const Bytes& report) {
    dp::DataPacketManifest m{1,2,{{3,"https://example.com/a","text/plain","read-reference",64}}};
    Bytes packet;
    check(dp::encode_manifest(m,packet));
    dp::DataPacketManifest target;
    check(dp::decode_manifest(packet,target) && !dp::decode_manifest(order,target));
    auto local = m;
    local.items.front().requested_url = "note.txt";
    check(!dp::validate_manifest(local));
    dp::ConsignmentReport audit(m);
    dp::Provenance p;
    p.requested_url = m.items.front().requested_url;
    p.declared_mime = p.detected_mime = "text/plain";
    p.content_bytes = 3; p.digest = hash("abc"); p.exact_hash_approved = true;
    p.scanner_provider = "fixture"; p.scanner_version = "1";
    for (auto state : {dp::ItemState::Downloading,dp::ItemState::Quarantined,dp::ItemState::Scanning})
        check(audit.transition(3,state,dp::Decision::Pending,1,0,p));
    auto admit = [&] { return audit.transition(3,dp::ItemState::Admitted,dp::Decision::Approved,2,0,p); };
    check(!admit() && audit.admitted_hashes().empty());
    p.scan = dp::ScanResult::Clean; // test double, legacy gate only
    check(admit() && audit.admitted_hashes().size()==1 && audit.serialize(packet));
    check(packet != report && std::string(packet.begin(),packet.begin()+4)=="DPR1");
}
void faults(const Bytes& one, const Bytes& offer, const Bytes& segment, const Bytes& included) {
    auto o = decodeOrder(one);
    auto r = decodeReport(offer);
    auto a = decodeReceipt(included);
    // Offsets follow the independently frozen APM1 fixture, not a struct layout.
    constexpr unsigned count = 6+196+2+16+2+17+4+16+1+4+1;
    check(one.at(count)==1 && le(one,202,2)==16 && le(one,220,2)==17);
    for (unsigned pos : {0u,4u,5u,count-1,count,count+17,count+18,
                         static_cast<unsigned>(one.size()-48),static_cast<unsigned>(one.size()-39),
                         static_cast<unsigned>(one.size()-1)}) {
        auto bad=one; bad[pos]^=1;
        refuse([&]{decodeOrder(bad);});
    }
    auto corrupt=segment;
    corrupt.back()^=1;
    refuse([&]{decodeSegment(corrupt);},"HASH");
    auto base = o.items.at(0);
    for (const char* bad : {"bad\n.md","../note.md","\xed\xa0\x80.md","\xe2\x80\xae.md",
                            "\xc0\x80.md","\xf4\x90\x80\x80.md"}) {
        auto badOrder=o; badOrder.items.front().display=bad;
        refuse([&]{encode(badOrder);});
    }
    auto forged=r; forged.rows.front().malware_clearance=1;
    refuse([&]{encode(forged);},"POLICY");
    forged=r; forged.rows.front().scanner_executed=2;
    refuse([&]{encode(forged);},"POLICY");
    for (std::uint8_t i=7; i<=13; ++i) {
        Item next=base; next.id.fill(i); next.source="s"+std::to_string(i);
        o.items.push_back(next);
        auto row=r.rows.front(); row.id=next.id; r.rows.push_back(row);
        auto ack=a.rows.front(); ack.id=next.id; a.rows.push_back(ack);
    }
    const auto manifest=hash(encode(o));
    check(decodeOrder(encode(o)).items.size()==8 && decodeReport(encode(r)).rows.size()==8 &&
          decodeReceipt(encode(a)).rows.size()==8);
    std::swap(o.items[0],o.items[1]);
    check(hash(encode(o))!=manifest); // ordered binding checked against the frozen manifest
    std::swap(o.items[0],o.items[1]);
    o.items[0].expectedHash.reset();
    refuse([&]{encode(o);},"HASH");
    o.items[0] = base; o.items[1].id=base.id;
    refuse([&]{encode(o);},"REPLAY");
    o.items.push_back(base);
    refuse([&]{encode(o);},"SIZE");
    auto witness=decodeReceipt(included);
    --witness.proof->evaluatedTokens;
    refuse([&]{encode(witness);},"EVALUATION");
    witness.proof.reset();
    refuse([&]{encode(witness);},"EVALUATION");
}
// Record semantics only. No serialized report is local scan authority.
void scanRecords(Selection selected, Order order, Event event, Report offer) {
    selected.caps.mode = 2;
    auto caps = encode(selected.caps);
    selected.offerHash = hash(caps);
    selected.policyDigest = hash(scanPolicy);
    auto reply = encode(selected);
    check(decodeSelection(reply).caps.mode == 2);
    selected.caps.mode = 3;
    refuse([&] { encode(selected); }, "POLICY");
    caps.insert(caps.end(), reply.begin(), reply.end());
    order.binding.profileHash = hash(caps);
    order.policy = scanPolicy;
    check(decodeOrder(encode(order)).policy == scanPolicy);
    auto invalid = order;
    ++invalid.policyVersion;
    refuse([&] { encode(invalid); }, "POLICY");

    event.binding = offer.binding = order.binding;
    event.manifest = offer.manifest = hash(encode(order));
    event.event = "ScanStart";
    event.item = order.items.front().id;
    event.attempt = 1;
    event.observedBytes = order.items.front().declaredSize;
    event.digest = order.items.front().expectedHash;
    event.detail = hash("fixture-challenge");
    check(decodeEvent(encode(event)).detail == event.detail);
    offer.eventHead = hash(encode(event));
    event.detail.reset();
    refuse([&] { encode(event); }, "BINDING");

    auto& row = offer.rows.front();
    row.policy = scanPolicy;
    refuse([&] { encode(offer); }, "POLICY"); // relabelled development offer
    row.scanner = "test.provider";
    row.scannerVersion = "v1.2+def.34";
    row.verdict = row.scanner_executed = row.malware_clearance = 1;
    row.decision = 2;
    const auto valid = encode(offer);
    check(decodeReport(valid).rows.front().decision == 2);
    auto position = std::search(valid.begin(), valid.end(), row.scannerVersion.begin(), row.scannerVersion.end());
    check(position != valid.end());
    const auto flags = static_cast<std::size_t>(position - valid.begin()) + row.scannerVersion.size();
    for (std::size_t i = 0; i < 3; ++i) {
        auto forged = valid;
        forged.at(flags + i) = 0;
        refuse([&] { decodeReport(forged); }, "POLICY");
        forged.at(flags + i) = 2;
        refuse([&] { decodeReport(forged); }, "POLICY");
    }
    auto bad = offer;
    bad.rows.front().scanner = "not/a/provider";
    refuse([&] { encode(bad); }, "POLICY");
    bad = offer;
    bad.rows.front().scannerVersion = "engineOnly";
    refuse([&] { encode(bad); }, "POLICY");
    bad = offer;
    bad.rows.front().policy = "local-dev-text-v1";
    refuse([&] { encode(bad); }, "POLICY");

    auto report = offer;
    report.prior = hash(valid);
    report.revision = 2;
    report.issuer = report.phase = 1;
    refuse([&] { encode(report); }, "POLICY"); // custody cannot imply admission
    report.phase = 2;
    check(decodeReport(encode(report)).phase == 2);
    report.phase = 3;
    refuse([&] { encode(report); }, "POLICY"); // admission cannot imply transport
    report.phase = 5;
    auto& failed = report.rows.front();
    failed.verdict = 2;
    failed.malware_clearance = 0;
    failed.outcome = failed.decision = 3;
    failed.reason = "MALWARE";
    check(decodeReport(encode(report)).rows.front().outcome == 3);
    failed.verdict = 5;
    refuse([&] { encode(report); }, "POLICY");
    failed.reason = "SCAN_ERROR";
    failed.outcome = failed.decision = 4;
    check(decodeReport(encode(report)).rows.front().verdict == 5);
    failed.verdict = 4;
    refuse([&] { encode(report); }, "POLICY");
    failed.scanner.clear();
    failed.scannerVersion.clear();
    failed.scanner_executed = 0;
    failed.reason = "TIMEOUT";
    check(decodeReport(encode(report)).rows.front().outcome == 4);
    failed.reason = "CANCEL";
    failed.outcome = 6;
    check(decodeReport(encode(report)).rows.front().outcome == 6);
    failed.verdict = 3;
    failed.reason = "SCAN_UNAVAILABLE";
    failed.outcome = 4;
    Row peer = row;
    ++peer.id[0];
    peer.outcome = 7;
    peer.reason = "SET_INCOMPLETE";
    report.rows.push_back(peer);
    check(decodeReport(encode(report)).rows.size() == 2);
    report.rows.back().policy = "local-dev-text-v1";
    refuse([&] { encode(report); }, "POLICY");
    peer.outcome = 1;
    peer.reason = "OK";
    peer.transport = 2;
    peer.includedBytes = static_cast<std::uint32_t>(*peer.bytes);
    peer.representation = peer.hash;
    report.rows.back() = peer;
    refuse([&] { encode(report); }, "SET_INCOMPLETE"); // no partial inclusion
    report.rows.erase(report.rows.begin());
    check(decodeReport(encode(report)).rows.front().outcome == 1);
}

void run(const char* path) {
    Vectors v{std::ifstream(path)};
    Bytes entropy;
    for (std::uint8_t i=0;i<32;++i) entropy.push_back(i);
    const std::string conversation="0123456789abcdef0123456789abcdef";
    entropy.insert(entropy.end(), conversation.begin(), conversation.end());
    entropy.push_back(0);
    auto seed=hash(entropy);
    v.correlation=le(Bytes(seed.begin(),seed.end()),0,8);
    auto c=v.frame("OfferCaps",32,0), s=v.frame("SelectCaps",33,0);
    check(exact(c,decodeCaps).chunk==16384);
    auto selected=exact(s,decodeSelection);
    check(selected.offerHash==hash(c) && selected.policyDigest==hash("local-dev-text-v1"));
    c.insert(c.end(),s.begin(),s.end());
    auto manifest=v.frame("Order",34,1);
    auto order=exact(manifest,decodeOrder);
    auto b=exact(encode(order.binding),decodeBinding);
    check(b.profileHash==hash(c) && b.epoch==selected.epoch && b.correlation==v.correlation &&
          b.previousJournalPin==hash(Bytes{}) && b.questionHash==hash("Quote the marker from A1") &&
          b.questionBytes==24 && std::equal(b.conversation.begin(),b.conversation.end(),conversation.begin()));
    auto item=order.items.at(0);
    check(item.display=="caf\xc3\xa9.md" && item.declaredSize==5 && item.expectedHash==hash("abc\r\n"));
    auto event=exact(line(v.in,"Journal"),decodeEvent);
    check(event.binding==b && event.manifest==hash(manifest) && event.event=="Freeze");
    auto offer=v.frame("Offer",35,2);
    auto sender=exact(offer,decodeReport);
    check(sender.binding==b && sender.manifest==hash(manifest) && !sender.phase && sender.rows.at(0).id==item.id);
    auto seg=v.frame("Segment",36,3);
    auto chunk=exact(seg,decodeSegment);
    check(chunk.offer==hash(offer) && chunk.binding==b && chunk.manifest==hash(manifest) &&
          chunk.id==item.id && !chunk.index && !chunk.offset && chunk.chunk==Bytes({'a','b','c',13,10}));
    auto end=exact(v.frame("EndSet",38,4),decodeEndSet);
    check(end.segmentCount==1 && end.totalBytes==5 && end.offer==hash(offer) && end.binding==b);
    D prior=hash(offer), previous{};
    unsigned i=0;
    Bytes ack;
    for (std::string name : {"Received","Quarantined","Admitted","Transported","Included"}) {
        auto raw=v.frame(name+"Report",35,2*i+1);
        auto r=exact(raw,decodeReport);
        check(r.binding==b && r.manifest==hash(manifest) && r.prior==prior && r.revision==i+2 &&
              r.issuer==1 && r.phase==std::max(1u,i) && r.rows.at(0).id==item.id);
        ack=v.frame(name,37,2*i+2);
        auto a=exact(ack,decodeReceipt);
        check(a.binding==b && a.eventHead==r.eventHead && a.manifest==hash(manifest) &&
              a.phase==i && a.offer==hash(offer) && a.report==hash(raw) && a.receiptSeq==i+1 &&
              a.previous==previous && a.rows.at(0).id==item.id && a.rows.at(0).hash==item.expectedHash &&
              a.rows.at(0).coverageEnd==(i==4?5u:0u) && bool(a.proof)==(i==4));
        previous=hash(ack); prior=hash(raw); ++i;
    }
    auto abort=exact(v.frame("AbortInsteadOfSegment",39,3),decodeAbort);
    check(abort.binding==b && abort.reason=="CANCEL" && abort.manifest==hash(manifest));
    std::string trailing;
    check(!(v.in>>trailing) && v.in.eof());
    faults(manifest,offer,seg,ack);
    legacy(manifest,offer);
    scanRecords(selected,order,event,sender);
}
} // namespace

int main(int argc,char** argv) try {
    check(argc==2);
    run(argv[1]);
    std::cout << "T02 PASS 17 NSH2/SDP1 frames, JEV1, canonical records, mutations, legacy gates, scan profile\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "T02 failure " << e.what() << '\n';
    return 1;
}
