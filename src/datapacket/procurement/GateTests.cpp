#include "Transfer.h"
#include <datapacket/Consignment.h>

#include <algorithm>
#include <iostream>
#include <utility>

namespace {
using namespace ap1;
const Policy allow{true,true};
const D offer = hash("test-offer");

void expectAt(int line, bool ok) {
    if (!ok) throw std::runtime_error("unexpected AP1 test result at line " + std::to_string(line));
}
#define expect(...) expectAt(__LINE__, (__VA_ARGS__))
template<class F> void refuse(const std::string& reason, F&& operation) {
    try { operation(); }
    catch (const Error& e) {
        if (e.reason == reason) return;
        throw std::runtime_error("expected " + reason + ", observed " + e.reason);
    }
    throw std::runtime_error("accepted case requiring " + reason);
}

Order manifest(const Snapshots& snapshots) {
    Order o;
    o.binding.epoch[0] = 1;
    o.binding.conversation[0] = 2;
    o.binding.previousJournalPin = hash("");
    o.binding.message[0] = 3;
    o.binding.correlation = 4;
    o.binding.order[0] = 5;
    o.binding.questionBytes = 1;
    o.binding.questionHash = hash("?");
    o.binding.profileHash = hash("caps");
    o.grant[0] = 6;
    for (const auto& data : snapshots) {
        Item item;
        item.id[0] = static_cast<std::uint8_t>(o.items.size()+1);
        item.source = "s" + std::to_string(item.id[0]);
        item.format = o.items.empty() ? "cpp" : "md";
        item.display = "file." + item.format;
        item.maxBytes = static_cast<std::uint32_t>(data.size());
        item.declaredSize = data.size();
        item.expectedHash = hash(data);
        o.items.push_back(item);
    }
    return o;
}
std::vector<Origin> attest(const Order& order) {
    std::vector<Origin> result;
    for (const auto& item : order.items)
        result.push_back({*item.expectedHash,true,true,true,false,false,hash(item.source)});
    return result;
}

void policy() {
    const Snapshots files{{'i','n','t',' ','x',';','\r','\n'}, {'#',' ',0xc3,0xa9}};
    const auto order = manifest(files);
    const auto origins = attest(order);
    const auto& i = order.items.front();
    const auto& b = files.front();
    for (std::size_t n = 0; n < files.size(); ++n) {
        senderGate(order.items[n], files[n], origins[n], allow);
        gate(order.items[n], files[n], allow);
    }
    refuse("POLICY", [&]{ gate(i,b,{}); });
    refuse("POLICY", [&]{ senderGate(i,b,origins.front(),{}); });
    refuse("UNAUTHORIZED", [&]{ gate(i,b,{true,false}); });
    refuse("UNAUTHORIZED", [&]{ senderGate(i,b,origins.front(),{true,false}); });
    for (auto field : {&Origin::local, &Origin::picker, &Origin::regular,
                       &Origin::downloaded, &Origin::restored}) {
        auto source = origins.front();
        source.*field = !(source.*field);
        refuse("UNAUTHORIZED", [&]{ senderGate(i,b,source,allow); });
    }
    auto stale = origins.front();
    stale.digest[0] ^= 1;
    refuse("STALE", [&]{ senderGate(i,b,stale,allow); });
    stale.evidence = {};
    refuse("UNAUTHORIZED", [&]{ senderGate(i,b,stale,allow); });

    auto altered = order;
    altered.policyVersion++;
    refuse("POLICY", [&]{ Receiver r(altered,offer,4096,allow); });
    for (auto copy : order.items) {
        copy.origin = 1;
        refuse("POLICY", [&]{ gate(copy,b,allow); });
    }
    for (auto name : {"note.exe", "note.md", "../sample.cpp", "NUL.cpp", "bad:stream.cpp"}) {
        auto copy = i;
        copy.display = name;
        refuse("UNSUPPORTED", [&]{ gate(copy,b,allow); });
    }
    auto bad = [](const Bytes& bytes, const std::string& expected) {
        auto o = manifest({bytes});
        auto& item = o.items.front();
        item.display = "data.txt";
        item.format = "txt";
        refuse(expected,[&]{ senderGate(item,bytes,attest(o).front(),allow); });
        refuse(expected,[&]{ gate(item,bytes,allow); });
    };
    bad({'P','K',3,4},"UNSUPPORTED");
    bad({'M','Z'},"UNSUPPORTED");
    bad({'%','P','D','F','-','1'},"UNSUPPORTED");
    bad({0xc0,0x80},"UTF8");
    bad({0xed,0xa0,0x80},"UTF8");
    bad({0xf0,0x90,0x80},"UTF8");
    bad({0},"CONTROL");
    bad({127},"CONTROL");
    bad({0xc2,0x85},"CONTROL");
    bad({0xe2,0x80,0xae},"CONTROL");
    bad({0xe2,0x81,0xa9},"CONTROL");
    bad({'<','|'},"TEMPLATE");
    bad({'x','\n','A','1',' ','9','\r','\n'},"TEMPLATE");
    bad({'Q',' ','2'},"TEMPLATE");

    // No scanner output can enable a production or fallback path in AP1.
    Report report;
    report.binding = order.binding;
    report.manifest = hash(encode(order));
    report.eventHead = hash("head");
    Row row;
    row.id = i.id;
    row.attempts = row.acquired = row.quarantine = row.decision = 1;
    row.observedMime = "text/plain";
    row.bytes = b.size();
    row.hash = hash(b);
    report.rows = {row};
    const auto approved = decodeReport(encode(report)).rows.front();
    expect(approved.decision == 1 && approved.verdict == 0 && !approved.malware_clearance &&
           !approved.scanner_executed && approved.scanner.empty() && approved.scannerVersion.empty());
    for (std::uint8_t v = 1; v <= 5; ++v) {
        report.rows.front().verdict = v;
        refuse("POLICY",[&]{ encode(report); });
    }
    report.rows.front() = row;
    report.rows.front().scannerVersion = "unknown";
    refuse("POLICY",[&]{ encode(report); });
    report.rows.front() = row;
    report.rows.front().decision = 2;
    refuse("POLICY",[&]{ encode(report); });
    auto mismatch = i;
    mismatch.expectedHash = hash("swapped");
    refuse("HASH",[&]{ gate(mismatch,b,allow); });
    int polls = 0;
    refuse("CANCEL",[&]{
        gate(i,b,{true,true,[&]{ if (++polls == 2) throw Error("CANCEL"); }});
    });
}

void transport() {
    Snapshots files(8,Bytes(131072,'x'));
    files[0].resize(262144,'a');
    files[1].resize(65536);
    files[2].resize(65536);
    const Bytes scalar{0xf0,0x9f,0x8c,0x8d};
    std::copy(scalar.begin(),scalar.end(),files[0].begin()+4095);
    const Order order = manifest(files);
    std::vector<Segment> frames;
    EndSet end;
    transmit(order,offer,files,attest(order),4096,allow,
             [&](const Segment& s){ frames.push_back(decodeSegment(encode(s))); },
             [&](const EndSet& e){ end = decodeEndSet(encode(e)); });
    expect(end.totalBytes == 1048576 && end.segmentCount == 257 && frames.size() == 257);
    expect(frames.front().chunk.size() == 4095 && frames[1].chunk.front() == 0xf0);
    Receiver r(order,offer,4096,allow);
    for (const auto& s : frames) r.accept(s);
    unsigned sealed = 0;
    auto admitted = r.finish(end,[&]{ ++sealed; });
    expect(sealed == 1 && admitted.consume(order.binding) == files);
    refuse("REPLAY",[&]{ admitted.consume(order.binding); });
    refuse("REPLAY",[&]{ r.finish(end); });
    refuse("REPLAY",[&]{ r.accept(frames.front()); });

    auto badSize = [](const Snapshots& f){
        refuse("SIZE",[&]{ Receiver bad(manifest(f),offer,4096,allow); });
    };
    badSize(Snapshots(9,Bytes{'x'}));
    badSize({Bytes(262145,'x')});
    badSize({Bytes{}});
    badSize({});
    files.back().push_back('x');
    badSize(files);
    refuse("SIZE",[&]{ Receiver bad(order,offer,4095,allow); });
    refuse("SIZE",[&]{ Receiver bad(order,offer,16385,allow); });

    auto wire = encode(frames.front());
    wire.back() ^= 1;
    refuse("HASH",[&]{ decodeSegment(wire); });
    auto first = frames.front();
    auto next = frames[1];
    auto reject = [&](std::string why, const auto& fault) {
        Receiver rx(order,offer,4096,allow);
        refuse(why,[&]{ fault(rx); });
        refuse("REPLAY",[&]{ rx.accept(first); });
        refuse("REPLAY",[&]{ rx.finish(end); });
    };
    reject("SEQUENCE",[&](Receiver& rx){ rx.accept(next); });
    reject("SEQUENCE",[&](Receiver& rx){ rx.accept(first); rx.accept(first); });
    reject("SEQUENCE",[&](Receiver& rx){ auto s=next; --s.offset; rx.accept(first); rx.accept(s); });
    reject("SEQUENCE",[&](Receiver& rx){ auto s=next; ++s.offset; rx.accept(first); rx.accept(s); });
    reject("SEQUENCE",[&](Receiver& rx){ auto s=first; s.id[0]++; rx.accept(s); });
    reject("SEQUENCE",[&](Receiver& rx){
        auto s=first;
        s.chunk.pop_back();
        rx.accept(s);
        auto t=next;
        --t.offset;
        t.chunk = Bytes(4096,'a');
        rx.accept(t); // first scalar would have fit in the prior frame
    });
    reject("UTF8",[&](Receiver& rx){ auto s=first; s.chunk.push_back(0xf0); rx.accept(s); });
    reject("SEQUENCE",[&](Receiver& rx){ for (const auto& s:frames) rx.accept(s); rx.accept(first); });
    reject("BINDING",[&](Receiver& rx){ auto s=first; s.binding.message[0]++; rx.accept(s); });
    reject("BINDING",[&](Receiver& rx){ auto s=first; s.offer[0]++; rx.accept(s); });
    reject("BINDING",[&](Receiver& rx){ auto s=first; s.manifest[0]++; rx.accept(s); });
    reject("SET_INCOMPLETE",[&](Receiver& rx){ rx.accept(first); rx.finish(end); });
    reject("SET_INCOMPLETE",[&](Receiver& rx){
        for (const auto& s:frames) rx.accept(s);
        auto e=end;
        --e.totalBytes;
        rx.finish(e);
    });
    reject("HASH",[&](Receiver& rx){
        auto s=first;
        s.chunk[0]^=1;
        rx.accept(s);
        for (std::size_t i=1;i<frames.size();++i) rx.accept(frames[i]);
        rx.finish(end,[&]{ ++sealed; });
    });
    expect(sealed == 1);
    bool cancel=false, expired=false;
    const Policy stopping{true,true,[&]{
        if (expired) throw Error("TIMEOUT");
        if (cancel) throw Error("CANCEL");
    }};
    Receiver interrupted(order,offer,4096,stopping);
    interrupted.accept(first);
    cancel = true;
    refuse("CANCEL",[&]{ interrupted.accept(next); });
    cancel = false;
    refuse("REPLAY",[&]{ interrupted.accept(next); });
    Receiver late(order,offer,4096,stopping);
    cancel = expired = true;
    refuse("TIMEOUT",[&]{ late.accept(first); });
    cancel = expired = false;
    files.back().pop_back();
    bool ended = false;
    unsigned sent = 0;
    refuse("CANCEL",[&]{
        transmit(order,offer,files,attest(order),4096,stopping,
                 [&](const Segment&){ ++sent; cancel=true; },[&](const EndSet&){ ended=true; });
    });
    expect(!ended && sent == 1);

    // Deliver a complete, hash-correct but forbidden item without the sender.
    const auto hostile = manifest({Bytes{'M','Z'}});
    const auto pin = hash(encode(hostile));
    Receiver guarded(hostile,offer,4096,allow);
    guarded.accept({hostile.binding,pin,offer,hostile.items[0].id,0,0,Bytes{'M','Z'}});
    refuse("UNSUPPORTED",[&]{ guarded.finish({hostile.binding,pin,offer,1,2}); });
}

// Scripted accounting only. Use the actual legacy DPM1/DPR1 transitions.
// No network, production scanner or local approval flows can be selected here.
void accounting() {
    const Snapshots data{{'a'},{'M','Z'}};
    auto o = manifest(data);
    int cargo = 0;
    refuse("UNSUPPORTED",[&]{
        transmit(o,offer,data,attest(o),4096,allow,[&](const Segment&){ ++cargo; },
                 [&](const EndSet&){ ++cargo; });
    });
    expect(!cargo);
    Report terminal;
    terminal.binding = o.binding;
    terminal.manifest = hash(encode(o));
    terminal.phase = 5;
    terminal.eventHead = hash("terminal");
    for (const auto& item:o.items) {
        Row r;
        r.id = item.id;
        r.acquired = r.quarantine = r.attempts = 1;
        r.bytes = item.declaredSize;
        r.hash = item.expectedHash;
        r.observedMime = item.expectedMime;
        try {
            gate(item,data[terminal.rows.size()],allow);
            r.decision = 1;
            r.outcome = 7;
            r.reason = "SET_INCOMPLETE";
        } catch (const Error& e) {
            r.decision = 3;
            r.outcome = 3;
            r.reason = e.reason;
        }
        terminal.rows.push_back(r);
    }
    const auto checked = decodeReport(encode(terminal));
    expect(checked.rows.size() == 2 && checked.rows[0].reason == "SET_INCOMPLETE" &&
           checked.rows[1].reason == "UNSUPPORTED" && checked.rows[1].outcome == 3);
    o.items[0].origin = 2;
    refuse("POLICY",[&]{ encode(o); }); // no independent derivative manifests in this profile

    using namespace salix::datapacket;
    DataPacketManifest m{10,20,{}};
    for (auto path : {"a", "missing", "risk", "opaque"})
        m.items.push_back({m.items.size()+1,std::string("https://fixture.invalid/")+path,
                           "text/plain","read-reference",65536});
    Bytes dpm, dpr;
    // DOT fixture.invalid is deliberately refused by legacy NetworkPolicy.
    // Use the reserved example.org domain solely as a codec-compatible alias.
    expect(!encode_manifest(m,dpm));
    for (auto& item : m.items) item.requested_url.replace(8,15,"fixture.example.org");
    expect(encode_manifest(m,dpm));
    DataPacketManifest decoded;
    expect(decode_manifest(dpm,decoded));
    ConsignmentReport report(decoded);
    expect(report.valid() && !report.finished());
    std::vector<std::string> outcomes;
    std::uint64_t tick = 1;
    for (const auto& item : decoded.items) {
        Provenance p;
        p.requested_url = item.requested_url;
        p.declared_mime = item.expected_mime;
        auto transition = [&](ItemState s, Decision why){
            expect(report.transition(item.id,s,why,tick++,1,p));
        };
        transition(ItemState::Downloading,Decision::Pending);
        if (item.id == 2) {
            transition(ItemState::Rejected,Decision::FetchError);
            outcomes.emplace_back("HTTP404");
        } else {
            p.detected_mime = p.declared_mime;
            p.content_bytes = 3;
            p.digest = hash(item.id == 1 ? "abc" : item.id == 3 ? "xyz" : "def");
            transition(ItemState::Quarantined, Decision::Pending);
            transition(ItemState::Scanning, Decision::Pending);
            p.scanner_provider = "fixture-only";
            p.scanner_version = "1";
            p.scan = item.id == 1 ? ScanResult::Clean :
                     item.id == 3 ? ScanResult::Malicious : ScanResult::Unavailable;
            if (p.scan == ScanResult::Clean) {
                p.exact_hash_approved = p.digest == hash("abc");
                transition(ItemState::Admitted,Decision::Approved);
                outcomes.emplace_back("Included");
            } else {
                expect(!report.transition(item.id,ItemState::Admitted,Decision::Approved,tick++,1,p));
                if (p.scan == ScanResult::Malicious) {
                    transition(ItemState::Rejected,Decision::Malware);
                    outcomes.emplace_back("MALWARE");
                } else {
                    transition(ItemState::Held,Decision::ScannerFailure);
                    outcomes.emplace_back("SCAN_UNAVAILABLE");
                }
            }
        }
        expect(!report.transition(item.id,ItemState::Downloading,Decision::Pending,tick++,1,p));
    }
    expect(report.finished() && report.serialize(dpr));
    expect(report.admitted_hashes() == std::vector<D>{hash("abc")});
    expect(outcomes == std::vector<std::string>{"Included","HTTP404","MALWARE","SCAN_UNAVAILABLE"});
    // The local sender must never route a web intent to any transport.
    o.items[0].origin = o.items[0].method = 1;
    refuse("POLICY",[&]{
        transmit(o,offer,data,attest(o),4096,allow,[&](const Segment&){ ++cargo; },
                 [&](const EndSet&){ ++cargo; });
    });
    expect(!cargo);
    std::cout << "offline partial-policy simulation: 4 intents, 1 included, "
                 "HTTP404/MALWARE/SCAN_UNAVAILABLE, local cargo=0\n";
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        const std::string name(argv[1]);
        if (name == "T03") policy();
        else if (name == "T04") transport();
        else if (name == "T06") accounting();
        else return 2;
        std::cout << "AP1 " << name << " PASS\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << argv[1] << " failure " << e.what() << '\n';
        return 1;
    }
}
