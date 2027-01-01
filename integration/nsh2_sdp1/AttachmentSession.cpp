#include "AttachmentSession.h"
#include <algorithm>
#include <limits>
#include <utility>

namespace ap1 {
namespace {
using namespace std::chrono;
void insist(bool ok, const char *why = "BINDING") {
    if (!ok)
        throw Error(why);
}
const char *const status[] = {"Pending", "Included",  "Missing",  "Rejected", "Held",
                              "Failed",  "Cancelled", "Excluded", "Unknown"};
const char *const phases[] = {"Received", "Quarantined", "Admitted", "Transported",
                              "Included", "Refused",     "Cancelled"};
D profile(Bytes a, const Bytes &b) {
    a.insert(a.end(), b.begin(), b.end());
    return hash(a);
}
Row observed(const Item &i) {
    Row r;
    r.id = i.id;
    r.attempts = 1;
    r.acquired = 1;
    r.observedMime = "text/plain";
    r.bytes = i.declaredSize;
    r.hash = i.expectedHash;
    return r;
}
void advance(Row &r, unsigned p) {
    if (p >= 1)
        r.quarantine = 1;
    if (p >= 2)
        r.decision = 1;
    if (p >= 3)
        r.transport = 2;
    if (p == 4) {
        r.representation = r.hash;
        r.includedBytes = static_cast<uint32_t>(*r.bytes);
        r.outcome = 1;
    }
}
Receipt receipt(const Report &r, unsigned phase, const D &offer, unsigned seq, const D &prior,
                const std::optional<Proof> &proof) {
    Receipt a;
    a.binding = r.binding;
    a.manifest = r.manifest;
    a.offer = offer;
    a.report = hash(encode(r));
    a.phase = static_cast<uint8_t>(phase);
    a.eventHead = r.eventHead;
    a.receiptSeq = seq;
    a.previous = prior;
    a.proof = proof;
    for (const auto &row : r.rows)
        a.rows.push_back({row.id, static_cast<uint32_t>(row.bytes.value_or(0)), row.hash, status[row.outcome],
                          0, row.includedBytes});
    return a;
}
void preflight(const Order &o, const Caps &c) {
    auto n = o.binding.questionBytes;
    insist(n > 0 && n <= interop::maxPrompt && o.items.size() <= c.count && o.ttlMs <= c.ttlMs, "SIZE");
    std::size_t size = n + 4 + std::to_string(n).size(), total = 0;
    for (const auto &i : o.items) {
        insist(i.maxBytes <= c.file && i.maxBytes <= c.total - total, "SIZE");
        total += i.maxBytes;
        size += 5 + std::to_string(i.maxBytes).size() + i.maxBytes;
    }
    insist(size <= 4096, "BUDGET");
}
} // namespace

D priorPin(std::string expected) {
    if (expected == "new")
        return hash(Bytes{});
    if (expected.compare(0, 7, "supply:") == 0)
        expected.erase(0, 7);
    insist(expected.size() == 64);
    D d{};
    for (std::size_t i = 0; i < 64; ++i) {
        const auto digit = std::string("0123456789abcdef").find(expected[i]);
        insist(digit < 16);
        d[i / 2] = static_cast<uint8_t>(d[i / 2] * 16 + digit);
    }
    return d;
}
U callId(const Bytes &session, const D &manifest, uint64_t ticket) {
    insist(session.size() == 48 && ticket);
    Bytes b = session;
    b.insert(b.end(), manifest.begin(), manifest.end());
    interop::put(b, ticket, 8);
    auto d = hash(b);
    U u{};
    std::copy_n(d.begin(), 16, u.begin());
    return u;
}
Exchange::Exchange(Channel channel, Peer p, bool receiver)
    : io(std::move(channel)), peer(std::move(p)), server(receiver),
      cid(interop::correlate(peer.session, peer.conversation, 0)), expiry(steady_clock::now() + seconds(30)) {
    insist(peer.conversation.find_first_not_of("0123456789abcdef") == std::string::npos &&
           peer.conversation != std::string(32, '0') && interop::readLE(peer.session, 32, 8) &&
           interop::readLE(peer.session, 40, 4) && !interop::readLE(peer.session, 44, 4));
    poll();
}
void Exchange::poll() const {
    if (intake) {
        insist(steady_clock::now() < expiry, "TIMEOUT");
        io.policy.poll();
    }
}
void Exchange::send(unsigned type, const Bytes &body) {
    namespace dp = interop::dp;
    if (type != 39 && type != 35 && type != 37)
        poll();
    insist(outbound < 300 && (type == 36 || body.size() <= 16384), "SIZE");
    dp::Packet p;
    p.kind = dp::PacketKind::PassiveBinary;
    p.correlation_id = cid;
    p.mime = "application/octet-stream";
    p.payload = body;
    p.content_sha256 = hash(body);
    Bytes b;
    insist(dp::encode_packet(p, b) && b.size() <= 32768, "SIZE");
    io.send({type, 2, outbound++, std::move(b)});
}
Bytes Exchange::read(unsigned type) {
    namespace dp = interop::dp;
    poll();
    auto f = io.receive();
    poll();
    insist(inbound < 300 && f.request == 2 && f.sequence == inbound++, "SEQUENCE");
    dp::Packet p;
    insist(f.payload.size() <= 32768 && dp::decode_packet(f.payload, p) && p.correlation_id == cid &&
           p.kind == dp::PacketKind::PassiveBinary && p.mime == "application/octet-stream" &&
           (f.type == 36 || p.payload.size() <= 16384));
    if (server && intake && journal && f.type == 39) {
        auto abort = decodeAbort(p.payload);
        insist(abort.binding == order_.binding && abort.manifest == manifest);
        throw Error(abort.reason);
    }
    insist(f.type == type, "SEQUENCE");
    return p.payload;
}
void Exchange::start() {
    manifest = hash(encode(order_));
    journal = std::make_unique<Journal>(peer.directory, order_.binding, manifest, static_cast<std::uint8_t>(server));
    if (io.policy.requiredScan)
        scans = std::make_unique<ScanBatch>(order_, static_cast<std::uint8_t>(server), *journal);
    journal->add("Freeze", "OK", {}, {}, manifest, hash(peer.session));
    journal->add("Consent", "OK", {}, {}, hash(Bytes(order_.grant.begin(), order_.grant.end())));
}
void Exchange::beginSend(Order o, Snapshots files, std::vector<Origin> origins, const std::string &q) {
    insist(!server && !spent && !q.empty() && q.size() <= interop::maxPrompt &&
               o.items.size() == files.size() && origins.size() == files.size(),
           "SIZE");
    spent = true;
    Caps c;
    c.clientNonce = io.fresh();
    insist((o.policy == scanPolicy) == io.policy.requiredScan, "POLICY");
    c.mode = static_cast<std::uint8_t>(io.policy.requiredScan ? 2 : 1);
    auto admitted = interop::admitPrompt(interop::packet(cid, q), cid, interop::maxPrompt);
    insist(admitted.user == q && !admitted.diagnostic, "CONTROL");
    auto raw = encode(c);
    send(32, raw);
    auto reply = read(33);
    auto sel = decodeSelection(reply);
    insist(encode(sel.caps) == raw && sel.offerHash == hash(raw) && sel.policyDigest == hash(o.policy));
    auto &b = o.binding;
    b.epoch = sel.epoch;
    b.correlation = cid;
    b.previousJournalPin = peer.previous;
    b.questionBytes = static_cast<uint32_t>(q.size());
    b.questionHash = hash(q);
    b.profileHash = profile(raw, reply);
    std::copy(peer.conversation.begin(), peer.conversation.end(), b.conversation.begin());
    order_ = decodeOrder(encode(o));
    expiry -= milliseconds(30000 - o.ttlMs);
    latest.binding = b;
    latest.manifest = hash(encode(o));
    try {
        start();
        preflight(order_, c);
        for (std::size_t k = 0; k < files.size(); ++k) {
            failed = k;
            auto &i = o.items[k];
            journal->add("Attempt", "OK", i.id, {}, {}, origins[k].evidence);
            poll();
            journal->add("Obtained", "OK", i.id, files[k].size(), hash(files[k]));
            senderGate(i, files[k], origins[k], io.policy);
            for (auto event : {"Verified", "Quarantined"})
                journal->add(event, "OK", i.id, files[k].size(), i.expectedHash);
            auto r = observed(i);
            r.policy = o.policy;
            advance(r, scans ? 1u : 2u);
            latest.rows.push_back(r);
            if (scans) {
                scans->inspect(o, k, files[k], {true, true, [this] { poll(); }, true});
                scans->project(latest.rows);
            } else {
                for (auto event : {"Scan", "Decision"})
                    journal->add(event, "OK", i.id, files[k].size(), i.expectedHash);
            }
        }
        failed = SIZE_MAX;
        plan = compose(o, files, q);
        latest.eventHead = journal->add("Offer");
        auto reportBytes = encode(latest);
        offer = hash(reportBytes);
        send(34, encode(o));
        poll();
        send(35, reportBytes);
        transmit(
            o, offer, std::move(files), origins, c.chunk, io.policy,
            [&](const Segment &segment) {
                auto x = encode(segment);
                journal->add("Segment", "OK", segment.id, segment.chunk.size(), hash(segment.chunk), hash(x));
                send(36, x);
            },
            [&](const EndSet &end) {
                auto x = encode(end);
                journal->add("EndSet", "OK", {}, end.totalBytes, hash(x));
                send(38, x);
            }, scans.get());
        for (unsigned p = 0; p < 4; ++p)
            accept(p);
        poll();
    } catch (const Error &e) {
        if (intake && e.reason == "CANCEL" && outbound >= 3 && !settled) {
            abort();
        }
        if (!settled)
            close(e.reason);
        throw;
    }
}
void Exchange::abort() {
    insist(intake && !server && !settled && journal && outbound >= 3, "SEQUENCE");
    send(39, encode(Abort{order_.binding, manifest, "CANCEL"}));
    intake = false;
    if (sequence == 4) {
        accept(4);
        for (const auto &row : latest.rows)
            insist(row.outcome == 6 && row.reason == "CANCEL");
    }
    close("CANCEL");
}
namespace {
// Peer observations may describe a scan, but only local ScanBatch::consume
// can admit bytes. Carry the same provider through transport and inclusion.
void copyObservation(Row &row, const Row &source) {
    row.scanner = source.scanner;
    row.scannerVersion = source.scannerVersion;
    row.verdict = source.verdict;
    row.scanner_executed = source.scanner_executed;
    row.malware_clearance = source.malware_clearance;
    row.decision = source.decision;
}
Report projection(const Order &o, const Report &before, unsigned phase, const D &head) {
    Report r;
    r.binding = o.binding;
    r.manifest = before.manifest;
    r.revision = before.revision + 1;
    r.prior = hash(encode(before));
    r.issuer = 1;
    r.eventHead = head;
    r.phase = static_cast<uint8_t>(phase == 0 ? 1 : std::min(phase, 4u));
    for (const auto &i : o.items) {
        auto row = observed(i);
        row.policy = o.policy;
        advance(row, phase);
        if (o.policy == scanPolicy && phase >= 3)
            copyObservation(row, before.rows.at(r.rows.size()));
        r.rows.push_back(row);
    }
    return r;
}
void reject(Report &r, const Order &o, std::size_t failed, const std::string &reason) {
    for (std::size_t k = 0; k < o.items.size(); ++k) {
        const bool untouched = k >= r.rows.size();
        if (untouched) {
            Row pending;
            pending.id = o.items[k].id;
            pending.policy = o.policy;
            r.rows.push_back(pending);
        }
        auto &row = r.rows[k];
        if (row.outcome)
            continue;
        if (reason == "UNKNOWN" || reason == "DISCONNECT") {
            row.outcome = 8;
            row.reason = reason;
        } else if (reason == "CANCEL") {
            row.outcome = 6;
            row.reason = reason;
        } else if (failed != SIZE_MAX && k != failed) {
            row.outcome = 7;
            row.reason = (untouched || (o.policy == scanPolicy && k > failed))
                             ? "NOT_ATTEMPTED" : "SET_INCOMPLETE";
        } else {
            const bool denied = reason == "UNSUPPORTED" || reason == "HASH" || reason == "POLICY" ||
                                reason == "CONTROL" || reason == "UTF8" || reason == "MIME" ||
                                reason == "UNAUTHORIZED";
            if (denied && !row.malware_clearance)
                row.decision = 3;
            row.outcome = denied ? 3 : 5;
            row.reason = reason;
        }
    }
}
} // namespace
void Exchange::receive() {
    insist(server && !spent);
    spent = true;
    auto raw = read(32);
    auto c = decodeCaps(raw);
    const auto begin = expiry - seconds(30);
    expiry = begin + milliseconds(c.ttlMs);
    insist(c.mode == (io.policy.requiredScan ? 2 : 1), "POLICY");
    const std::string policyName = io.policy.requiredScan ? scanPolicy : "local-dev-text-v1";
    Selection sel{c, io.fresh(), hash(raw), hash(policyName)};
    auto reply = encode(sel);
    send(33, reply);
    order_ = decodeOrder(read(34));
    insist(order_.policy == policyName, "POLICY");
    const auto &b = order_.binding;
    insist(b.correlation == cid && b.epoch == sel.epoch && b.profileHash == profile(raw, reply) &&
           b.previousJournalPin == peer.previous &&
           std::equal(b.conversation.begin(), b.conversation.end(), peer.conversation.begin()));
    auto offerBytes = read(35);
    auto report = decodeReport(offerBytes);
    latest.binding = b;
    latest.manifest = hash(encode(order_));
    latest.eventHead = report.eventHead;
    insist(report.rows.size() == order_.items.size(), "SET_INCOMPLETE");
    for (const auto &i : order_.items) {
        auto r = observed(i);
        r.policy = order_.policy;
        advance(r, 2);
        if (io.policy.requiredScan)
            copyObservation(r, report.rows[latest.rows.size()]);
        latest.rows.push_back(r);
    }
    insist(encode(latest) == offerBytes);
    offer = hash(offerBytes);
    start();
    expiry = std::min(expiry, begin + milliseconds(order_.ttlMs));
    Receiver receiver(order_, offer, c.chunk, {true, true, [this] {
        poll();
        if (scans && sequence == 2 && io.controlPending && io.controlPending()) {
            // read authenticates request, order, sequence and abort reason.
            (void)read(39);
            throw Error("SEQUENCE");
        }
    }, io.policy.requiredScan});
    try {
        preflight(order_, c);
        for (const auto &i : order_.items) {
            journal->add("Attempt", "OK", i.id);
            std::size_t received = 0;
            while (received < i.maxBytes) {
                auto x = read(36);
                auto s = decodeSegment(x);
                receiver.accept(s);
                received += s.chunk.size();
                journal->add("Segment", "OK", s.id, s.chunk.size(), hash(s.chunk), hash(x));
            }
        }
        auto end = decodeEndSet(read(38));
        auto admitted = receiver.finish(end, [&] {
            journal->add("EndSet", "OK", {}, end.totalBytes, hash(encode(end)));
            for (const auto &i : order_.items) {
                journal->add("Obtained", "OK", i.id, i.maxBytes, i.expectedHash);
                journal->add("Verified", "OK", i.id, i.maxBytes, i.expectedHash);
            }
            publish(0);
            publish(1);
        }, scans.get());
        data = admitted.consume(b);
        if (!scans) {
            for (const auto &i : order_.items) {
                journal->add("Scan", "OK", i.id, i.maxBytes, i.expectedHash);
                journal->add("Decision", "OK", i.id, i.maxBytes, i.expectedHash);
            }
        }
        publish(2);
        publish(3);
    } catch (const Error &e) {
        failed = receiver.current() < order_.items.size() ? receiver.current() : SIZE_MAX;
        if (e.reason != "BINDING" && e.reason != "REPLAY")
            publish(e.reason == "CANCEL" ? 6 : 5, e.reason);
        close(e.reason);
        throw;
    }
}
void Exchange::publish(unsigned p, const std::string &reason) {
    if (p < 5)
        poll();
    const auto head =
        journal->add(phases[p], reason, {}, {}, p == 4 ? std::optional<D>(proof->stageDigest) : std::nullopt);
    auto next = projection(order_, latest, std::min(p, 4u), head);
    if (scans && p == 2) scans->project(next.rows);
    if (p > 4) {
        next.rows = sequence ? latest.rows : std::vector<Row>{};
        if (scans && sequence == 2) scans->project(next.rows);
        reject(next, order_, failed, reason);
    }
    auto a = receipt(next, p, offer, ++sequence, previous, proof);
    latest = next;
    auto bytes = encode(a);
    previous = hash(bytes);
    send(35, encode(next));
    send(37, bytes);
}
void Exchange::accept(unsigned phase, uint64_t ticket, const Model *model) {
    auto raw = read(35);
    auto r = decodeReport(raw);
    auto reply = read(37);
    auto a = decodeReceipt(reply);
    insist(r.eventHead != latest.eventHead && r.rows.size() == order_.items.size() &&
           r.prior == hash(encode(latest)) && r.manifest == manifest && r.binding == order_.binding &&
           r.revision == latest.revision + 1 && r.issuer == 1);
    insist(encode(receipt(r, a.phase, offer, sequence + 1, previous, a.proof)) == reply);
    for (std::size_t k = 0; k < r.rows.size(); ++k) {
        const auto &row = r.rows[k];
        const auto &item = order_.items[k];
        insist(row.policy == order_.policy && row.id == item.id &&
               (!row.hash || row.hash == item.expectedHash) &&
               (!row.bytes || row.bytes == item.declaredSize), "BINDING");
    }
    if (a.phase >= 5) {
        insist(r.phase == 4);
        for (std::size_t j = 0; j < r.rows.size(); ++j)
            insist(r.rows[j].id == order_.items[j].id && r.rows[j].outcome > 1 && r.rows[j].reason != "OK");
        latest = r;
        auto reason = r.rows.front().reason;
        for (const auto &row : r.rows)
            if (row.outcome != 7) {
                reason = row.reason;
                break;
            }
        cause = reason;
        journal->add(phases[a.phase], reason, {}, {}, hash(raw), hash(reply));
        previous = hash(reply);
        ++sequence;
        if (phase != 4) {
            close(reason);
            throw Error(reason);
        }
        return;
    }
    auto expected = projection(order_, latest, phase, r.eventHead);
    if (scans && phase == 2)
        for (std::size_t i = 0; i < r.rows.size(); ++i)
            copyObservation(expected.rows[i], r.rows[i]);
    insist(a.phase == phase && encode(expected) == raw);
    if (phase == 4) {
        insist(model && a.proof && a.proof->backend == static_cast<uint8_t>(model->cuda));
        verifyProof(plan, *a.proof, callId(peer.session, manifest, ticket), model->digest, model->context,
                    model->ceiling, false);
        proof = a.proof;
    }
    previous = hash(reply);
    ++sequence;
    latest = r;
    journal->add(phases[phase], "OK", {}, {}, hash(raw), previous);
}
void Exchange::verifyAnswer(uint64_t ticket, const Model &m) {
    insist(!server && !settled && sequence == 4 && ticket && intake);
    workerTicket = ticket;
    intake = false;
    accept(4, ticket, &m);
}
void Exchange::stopBeforePrompt(const interop::Frame &frame) {
    insist(server && intake && sequence == 4 && frame.type == 39);
    io.receive = [&] { return frame; };
    try {
        (void)read(39);
    } catch (const Error &e) {
        if (e.reason != "CANCEL")
            throw;
        publish(6, "CANCEL");
        close("CANCEL");
    }
}
void Exchange::prompt(const std::string &q) {
    insist(server && sequence == 4 && intake && journal);
    poll();
    insist(q.size() == order_.binding.questionBytes && hash(q) == order_.binding.questionHash);
    try {
        plan = compose(order_, data, q);
    } catch (const Error &e) {
        publish(5, e.reason);
        close(e.reason);
        throw;
    }
    data.clear();
    journal->add("Plan", "OK", {}, plan.text.size(), stageDigest(plan), plan.coverage);
    poll();
    intake = false;
}
void Exchange::beforeModel() {
    insist(server && !intake && !plan.text.empty() && !evaluating && !settled && sequence == 4);
    evaluating = true;
    journal->add("Evaluate", "OK", {}, plan.text.size(), stageDigest(plan));
}
void Exchange::evaluated(Proof p, const Model &model, bool uncertain) {
    insist(server && evaluating && !settled && sequence == 4 && !proof && !uncertain &&
               p.backend == static_cast<uint8_t>(model.cuda),
           "EVALUATION");
    proof = p;
    loaded = model;
}
void Exchange::failedCall(const std::string &why) {
    cause = why;
}
void Exchange::deliver(uint64_t ticket, bool completed, bool cancelled) {
    insist(server && !intake && sequence == 4 && !settled && ticket);
    workerTicket = ticket;
    if (proof) {
        proof->call = callId(peer.session, manifest, ticket);
        verifyProof(plan, *proof, proof->call, loaded.digest, loaded.context, loaded.ceiling, false);
        publish(4);
    } else {
        insist(!completed, "EVALUATION");
        publish(cancelled ? 6 : 5, cancelled ? "CANCEL" : cause);
    }
}
void Exchange::output(const Bytes &final) {
    insist(!settled && !outputSeen && journal && sequence == 5 && final.size() == 80 && workerTicket &&
           interop::readLE(final, 40, 8) == workerTicket);
    // The ordinary Profile 1 state machine still owns body/Final validation.
    // Additionally tie the terminal ticket, backend and counters to this call.
    const auto body = interop::readLE(final, 24, 4);
    const auto flags = interop::readLE(final, 36, 4);
    insist(final[0] >= 1 && final[0] <= 5 && body <= interop::maxBody && !(flags & 2));
    if (proof) {
        insist(proof->formattedTokens == interop::readLE(final, 4, 4) && proof->backend + 1 == final[3] &&
                   interop::readLE(final, 12, 4) <= proof->effectiveOutput,
               "EVALUATION");
    } else
        insist(!body && final[0] >= 3, "EVALUATION");
    canCommit = proof && final[0] == 1 && (final[1] == 1 || final[1] == 2) && body && !flags;
    if (final[0] == 1)
        insist(canCommit, "EVALUATION");
    outputSeen = true;
    journal->add("Output", "OK", {}, interop::readLE(final, 24, 4), hash(final),
                 hash(Bytes{final[0], final[1]}));
}
void Exchange::ack() {
    insist(outputSeen && !settled && !ackSeen, "SEQUENCE");
    journal->add("Ack");
    ackSeen = true;
}
void Exchange::finish(bool committed) {
    insist(!settled && journal && ackSeen && sequence == 5 && (!committed || canCommit));
    journal->add(committed ? "Commit" : "NoCommit");
    close("OK");
}
void Exchange::close(const std::string &why) {
    if (!journal || settled)
        return;
    settled = true;
    if (why != "OK")
        journal->add(why == "DISCONNECT" ? "Disconnect" : "Error", why);
    auto r = latest;
    if (r.eventHead != D{} && r.rows.size() == order_.items.size()) {
        r.prior = hash(encode(latest));
        ++r.revision;
    }
    if (!r.phase && server)
        r.rows.clear();
    if (scans && !r.phase && !server) scans->project(r.rows);
    if (scans && server && sequence == 2) scans->project(r.rows);
    r.phase = 5;
    r.issuer = static_cast<std::uint8_t>(server);
    reject(r, order_, failed, why == "OK" ? "UNKNOWN" : why);
    data.clear();
    plan = {};
    journal->add("Terminal", why, {}, {}, previous == D{} ? std::nullopt : std::optional<D>(previous));
    r.eventHead = journal->add("Purge", why);
    journal->seal(encode(r));
    latest = r;
}
Exchange::~Exchange() {
    try {
        close("DISCONNECT");
    } catch (...) {
    }
}
} // namespace ap1
