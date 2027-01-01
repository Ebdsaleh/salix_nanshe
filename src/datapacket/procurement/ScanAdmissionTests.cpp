// Linux only. The fixture key and provider live in this test executable.
#include "ScanAdmission.h"
#include "ScanTestKey.h"
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <utility>

namespace {
using namespace ap1;
using namespace std::chrono;
constexpr char provider[] = "ap1.fixture";

void check(bool value, int line) {
    if (!value) throw std::runtime_error("scan assertion line " + std::to_string(line));
}
#define expect(...) check((__VA_ARGS__), __LINE__)

template<class Operation>
void refused(Operation op, const std::string& expected = {}) {
    try { op(); }
    catch (const Error& e) {
        if (expected.empty() || expected == e.reason) return;
        throw std::runtime_error("expected " + expected + ", saw " + e.reason);
    }
    throw std::runtime_error("unexpected scan grant, expected refusal " + expected);
}

enum class Case {
    Clean, Malicious, Suspicious, Unavailable, Error, Timeout, Cancelled,
    NoProvider, ThrowStart, ThrowPoll, Pending, Stop,
    WrongKey, WrongSignature, WrongProvider, WrongSize, WrongTarget,
    WrongChallenge, OldClaim, StaleDefinitions, FutureDefinitions, BeforeIssue,
    ReverseTimes, FutureEnd, BadEngine, EmptySignatures, BadOutcome
};

struct Fixture {
    Case scenario = Case::Clean;
    unsigned starts = 0, polls = 0, retired = 0;
    ScanRequest request{};
    Deadline limit{};
    std::weak_ptr<const Bytes> snapshot;
    std::optional<ScanClaim> claim;
} fixture;

const ScanTestKey& key() {
    static ScanTestKey one;
    return one;
}

struct Job final : ScanJob {
    ScanRequest request;
    std::shared_ptr<const Bytes> target;
    Job(ScanRequest r, std::shared_ptr<const Bytes> b) : request(r), target(std::move(b)) {}
    ~Job() override { ++fixture.retired; }

    std::optional<ScanClaim> poll() override {
        ++fixture.polls;
        if (fixture.scenario == Case::ThrowPoll) throw std::runtime_error("provider stopped");
        if (fixture.scenario == Case::Pending || fixture.scenario == Case::Stop) return {};
        if (fixture.scenario == Case::OldClaim) return fixture.claim.value();
        ScanClaim c;
        c.requestHash = hash(scanRequestBytes(request));
        c.target = hash(*target);
        c.bytes = target->size();
        c.started = c.completed = request.issued;
        c.definitions = request.issued - 500;
        c.provider = provider;
        c.engine = "1.2.3";
        c.signatures = "set-42";
        c.verdict = ScanVerdict::Clean;
        switch (fixture.scenario) {
        case Case::Malicious: c.verdict = ScanVerdict::Malicious; break;
        case Case::Suspicious: c.verdict = ScanVerdict::Suspicious; break;
        case Case::Unavailable: c.verdict = ScanVerdict::Unavailable; break;
        case Case::Error: c.verdict = ScanVerdict::Error; break;
        case Case::Timeout: c.verdict = ScanVerdict::Timeout; break;
        case Case::Cancelled: c.verdict = ScanVerdict::Cancelled; break;
        case Case::WrongProvider: c.provider = "other.fixture"; break;
        case Case::WrongTarget: c.target[0] ^= 1; break;
        case Case::WrongSize: ++c.bytes; break;
        case Case::WrongChallenge: c.requestHash[0] ^= 1; break;
        case Case::StaleDefinitions: c.definitions = request.issued - 86400001; break;
        case Case::FutureDefinitions: c.definitions = request.issued + 60000; break;
        case Case::BeforeIssue: --c.started; break;
        case Case::ReverseTimes: --c.completed; break;
        case Case::FutureEnd: c.completed += 60000; break;
        case Case::BadEngine: c.engine = "not allowed"; break;
        case Case::EmptySignatures: c.signatures.clear(); break;
        case Case::BadOutcome: c.verdict = static_cast<ScanVerdict>(255); break;
        default: break;
        }
        // Bind malformed *but signed* provider statements wherever encodable.
        const auto transcript = scanSigningBytes(c);
        c.signature = fixture.scenario == Case::WrongKey ? ScanTestKey().sign(transcript)
                                                        : key().sign(transcript);
        if (fixture.scenario == Case::WrongSignature) c.signature.back() ^= 1;
        fixture.claim = c;
        return c;
    }
};

std::unique_ptr<ScanJob> begin(ScanRequest r, std::shared_ptr<const Bytes> b, Deadline d) {
    ++fixture.starts;
    fixture.request = r;
    fixture.limit = d;
    fixture.snapshot = b;
    if (fixture.scenario == Case::ThrowStart) throw std::runtime_error("provider unavailable");
    return std::make_unique<Job>(r, std::move(b));
}

struct Temp {
    char path[32] = "/tmp/ap1-scan-XXXXXX";
    Temp() { expect(::mkdtemp(path) != nullptr); }
    ~Temp() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

Order manifest(const Snapshots& files) {
    Order o;
    o.binding.epoch[0] = 1;
    o.binding.conversation = hash("conversation");
    o.binding.previousJournalPin = hash("");
    o.binding.message[0] = 2;
    o.binding.correlation = 3;
    o.binding.order[0] = 4;
    o.binding.questionBytes = 1;
    o.binding.questionHash = hash("?");
    o.binding.profileHash = hash("caps");
    o.grant[0] = 5;
    o.policy = scanPolicy;
    for (const auto& data : files) {
        Item item;
        item.id[0] = static_cast<std::uint8_t>(o.items.size() + 1);
        item.source = "s" + std::to_string(item.id[0]);
        item.format = "txt";
        item.display = item.source + ".txt";
        item.maxBytes = static_cast<std::uint32_t>(data.size());
        item.declaredSize = data.size();
        item.expectedHash = hash(data);
        o.items.push_back(item);
    }
    return o;
}

struct Run {
    Temp temp;
    Snapshots files;
    Order order;
    Journal journal;
    ScanBatch batch;
    explicit Run(Snapshots input = {{'a','b','c'}})
        : files(std::move(input)), order(manifest(files)),
          journal(temp.path, order.binding, hash(encode(order)), 1),
          batch(order, 1, journal) {}
    void inspect(std::size_t index = 0) {
        Policy p{true, true, [] {
            if (fixture.scenario == Case::Stop && fixture.polls) throw Error("CANCEL");
        }, true};
        batch.inspect(order, index, files[index], p);
    }
    void consume() { batch.consume(order, files, 1); }
    std::vector<Row> rows() const {
        std::vector<Row> result;
        for (const auto& i : order.items) {
            Row r;
            r.id = i.id;
            r.policy = scanPolicy;
            result.push_back(r);
        }
        batch.project(result);
        return result;
    }
};

void rejection(Case which, const std::string& reason, int verdict) {
    fixture = {};
    fixture.scenario = which;
    Run run;
    const auto then = steady_clock::now();
    refused([&]{ run.inspect(); }, reason);
    const auto elapsed = steady_clock::now() - then;
    if (which == Case::Pending) expect(elapsed >= milliseconds(2900) && elapsed < seconds(6));
    if (which == Case::Stop) expect(fixture.polls && elapsed < seconds(2));
    expect(fixture.starts == (which == Case::NoProvider ? 0u : 1u));
    expect(fixture.snapshot.expired());
    expect(fixture.retired == (which == Case::ThrowStart ? 0u : fixture.starts));
    const auto row = run.rows().at(0);
    expect(row.verdict == verdict && !row.malware_clearance && !row.includedBytes);
    expect(row.decision == (which == Case::Malicious ? 3 : 4));
    expect(row.scanner_executed == (which == Case::Malicious || which == Case::Suspicious));
    refused([&]{ run.consume(); });
}

void controls() {
    fixture = {};
    Run run;
    refused([&]{ ScanBatch wrongActor(run.order, 0, run.journal); }, "BINDING");
    auto otherOrder = run.order;
    otherOrder.items.front().expectedHash = hash("xyz");
    refused([&]{ ScanBatch wrongManifest(otherOrder, 1, run.journal); }, "BINDING");
    expect(!fixture.starts);
    const auto then = steady_clock::now();
    run.inspect();
    const auto request = fixture.request;
    expect(request.manifest == hash(encode(run.order)) && request.item == run.order.items[0].id);
    expect(request.actor == 1 && request.challenge != U{} && request.issued > 0);
    expect(request.bytes == 3 && request.target == hash(run.files[0]));
    expect(fixture.limit > then && fixture.limit <= steady_clock::now() + seconds(3));
    expect(fixture.retired == 1 && fixture.snapshot.expired());
    const auto row = run.rows().at(0);
    expect(row.scanner == provider && row.scannerVersion == "1.2.3+set-42");
    expect(row.verdict == 1 && row.scanner_executed == 1 && row.malware_clearance == 1);
    expect(row.decision == 2 && !row.transport && !row.includedBytes);
    run.consume();
    refused([&]{ run.consume(); });

    // Identical order and bytes in a fresh local attempt, different challenge.
    Run retry;
    fixture.scenario = Case::OldClaim;
    refused([&]{ retry.inspect(); }, "SCAN_ERROR");
    expect(fixture.request.challenge != request.challenge);
    refused([&]{ retry.consume(); });

    fixture = {};
    Run changed;
    changed.inspect();
    changed.files[0][0] ^= 1;
    refused([&]{ changed.consume(); }, "HASH");
    changed.files[0][0] ^= 1;
    refused([&]{ changed.consume(); });

    Run duplicate;
    duplicate.inspect();
    const auto count = fixture.starts;
    refused([&]{ duplicate.inspect(); }, "REPLAY");
    expect(fixture.starts == count);

    Run wrongActor;
    wrongActor.inspect();
    refused([&]{ wrongActor.batch.consume(wrongActor.order, wrongActor.files, 0); });
    Run incomplete({{'a','b'}, {'c','d'}});
    incomplete.inspect();
    refused([&]{ incomplete.consume(); });
}
} // namespace

namespace ap1 {
ScanTrust installedScanTrust() {
    if (fixture.scenario == Case::NoProvider) return {};
    return {provider, key().publicKey(), begin};
}
} // namespace ap1

int main() {
    try {
        controls();
        rejection(Case::Malicious, "MALWARE", 2);
        rejection(Case::Suspicious, "SCAN_ERROR", 5);
        rejection(Case::Unavailable, "SCAN_UNAVAILABLE", 3);
        rejection(Case::NoProvider, "SCAN_UNAVAILABLE", 3);
        rejection(Case::Timeout, "TIMEOUT", 4);
        rejection(Case::Cancelled, "CANCEL", 4);
        rejection(Case::Stop, "CANCEL", 4);
        for (auto which : {Case::Error, Case::ThrowStart, Case::ThrowPoll, Case::WrongKey,
                           Case::WrongSignature, Case::WrongProvider, Case::WrongSize,
                           Case::WrongTarget, Case::WrongChallenge, Case::StaleDefinitions,
                           Case::FutureDefinitions, Case::BeforeIssue, Case::ReverseTimes,
                           Case::FutureEnd, Case::BadEngine, Case::EmptySignatures, Case::BadOutcome})
            rejection(which, "SCAN_ERROR", 4);
        rejection(Case::Pending, "TIMEOUT", 4);
        std::cout << "PASS signed fixture only: evidence, freshness, identity, single use, "
                     "worker retirement, Stop and real scan deadline\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Scan admission failure case " << static_cast<int>(fixture.scenario)
                  << ": " << e.what() << '\n';
        return 1;
    }
}
