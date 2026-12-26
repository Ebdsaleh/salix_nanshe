#pragma once
#include <functional>
#include "Wire.h"
#include <core/ConversationHistory.h>
#include <deque>
#ifdef _WIN32
#include "WinLocal.h"
#endif

namespace interop {
// A controller supplies a private store, conversation and expected previous digest.
// One writer holds the directory lock throughout this single-use session.
#ifndef _WIN32
struct Fd {
    int value = -1;
    explicit Fd(int fd = -1) : value(fd) {}
    ~Fd();
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
};
#endif
class History {
    struct Pair {
        Id id;
        std::string user, answer;
        Bytes final;
        unsigned ack;
    };
#ifdef _WIN32
    win::Store dir;
#else
    Fd dir;
#endif
    std::string key, name;
    bool scripted;
    std::string pending;
    Bytes baseline;
    bool attempted = false, published = false;
    Bytes current() const;
    void publish(Id, const std::string &, const std::string &, const Bytes &, unsigned,
                 const std::function<bool()> &, Id);
    void restore(const Bytes &, const std::string &);
    std::deque<Pair> rows;
    void validate(const Pair &) const;

  public:
    History(const std::string &directory, const std::string &conversation, const std::string &expected,
            bool fixture);
#ifdef _WIN32
    void resourceReport(const std::string &data) const { dir.publishReport(data); }
    bool startupHeld() const { return dir.startupHeld(); }
#endif
    // Only after successful publication and positive ticket retirement.
    void nextTurn();
    bool supplied() const { return !pending.empty(); }
    void receive(const Frame &, Id);
    core::ConversationHistory context() const;
    void commit(Id id, const std::string &user, const std::string &answer, const Bytes &final, unsigned ack,
                const std::function<bool()> &authorize, Id deadline = UINT64_MAX);
};
} // namespace interop
