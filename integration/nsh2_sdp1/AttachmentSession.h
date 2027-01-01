#pragma once
#include "Wire.h"
#include <chrono>
#include <datapacket/procurement/Ledger.h>
#include <datapacket/procurement/Stage.h>
#include <datapacket/procurement/Transfer.h>
#include <memory>

namespace ap1 {
// The controller supplies authenticated, verified Session and private storage.
// Each call consumes a new exchange. The transport retains the NSH2 clock,
// credentials, and exclusive write ownership. Never multiplex two orders.
struct Channel {
    std::function<interop::Frame()> receive;
    std::function<void(const interop::Frame &)> send;
    std::function<U()> fresh;
    Policy policy;
    std::function<bool()> controlPending{}; // receiver, after EndSet only
};
struct Peer {
    Bytes session;
    std::string conversation, directory;
    D previous;
};
struct Model {
    D digest{};
    std::uint32_t context = 0, ceiling = 0;
    bool cuda = false;
};
D priorPin(std::string expected);
U callId(const Bytes &session, const D &manifest, std::uint64_t ticket);
class Exchange {
    Channel io;
    Peer peer;
    bool server;
    std::uint64_t cid;
    std::uint32_t inbound = 0, outbound = 0, sequence = 0;
    std::uint64_t workerTicket = 0;
    bool outputSeen = false, ackSeen = false, canCommit = false, evaluating = false;
    std::chrono::steady_clock::time_point expiry;
    bool intake = true, settled = false, spent = false;
    std::unique_ptr<Journal> journal;
    std::unique_ptr<ScanBatch> scans;
    Order order_;
    D manifest{}, offer{}, previous{};
    Report latest;
    Snapshots data;
    Stage plan;
    std::optional<Proof> proof;
    Model loaded{};
    std::string cause = "EVALUATION";
    std::size_t failed = SIZE_MAX;
    void poll() const;
    void send(unsigned, const Bytes &);
    Bytes read(unsigned);
    void start();
    void publish(unsigned, const std::string & = "OK");
    void accept(unsigned, std::uint64_t = 0, const Model * = nullptr);
    void close(const std::string &);

  public:
    Exchange(Channel, Peer, bool receiver);
    Exchange(const Exchange &) = delete;
    ~Exchange();
    const Order &order() const { return order_; }
    const Report &report() const { return latest; }
    const std::optional<Proof> &evidence() const { return proof; }
    // Sender. Fill items, fresh grant and message/order IDs. beginSend binds
    // them to this session and exact question. No path or URL interface.
    void beginSend(Order, Snapshots, std::vector<Origin>, const std::string &);
    void abort();
    void verifyAnswer(std::uint64_t ticket, const Model &);
    // Receiver. All authentication and I/O stays on the endpoint thread.
    void receive();
    void stopBeforePrompt(const interop::Frame &);
    void prompt(const std::string &);
    void beforeModel();
    const Stage &stage() const { return plan; }
    void evaluated(Proof, const Model &, bool uncertain);
    void failedCall(const std::string &);
    void deliver(std::uint64_t ticket, bool completed, bool cancelled);
    // Both sides. Only after verifying Final, ACK and positive retirement.
    void output(const Bytes &final);
    void ack();
    void finish(bool committed);
};
} // namespace ap1
