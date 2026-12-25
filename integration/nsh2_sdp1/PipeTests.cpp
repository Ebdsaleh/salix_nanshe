// Exercise the real completion state machine. Model kernel responses only.
// No substitution is compiled into the endpoint or the controller.
#include "PipeTransfer.h"
#include <iostream>

namespace {
using namespace interop;
using pipe::Action;
using pipe::State;

struct Script {
    State issued, result;
    unsigned bytes, waits = 0, results = 0, deferred = 0, destroyed = 0;
    bool signal = true, peerGone = false;
};
struct Kernel {
    Script &s;
    Bytes bytes = Bytes(4, 7);
    unsigned count = 0;
    explicit Kernel(Script &script) : s(script) {}
    ~Kernel() { ++s.destroyed; }
    State start(Action) { return s.issued; }
    bool signalled(unsigned) {
        ++s.waits;
        require(!s.peerGone);
        return s.signal;
    }
    State result() {
        ++s.results;
        count = s.bytes;
        return s.result;
    }
    [[noreturn]] void fail() { throw std::runtime_error("I/O failure"); }
    [[noreturn]] void timeout() { throw std::runtime_error("I/O timeout"); }
    static void defer(Kernel *k) {
        ++k->s.deferred;
        delete k; // stand-in for a later completion callback
    }
};
using Op = pipe::Transfer<Kernel>;
template <class F> void reject(F fn) {
    try {
        fn();
    } catch (const std::runtime_error &) {
        return;
    }
    throw std::logic_error("unaccepted completion was delivered");
}
} // namespace

void pipeTests() {
    for (auto issue : {State::Immediate, State::Pending}) {
        Script read{issue, State::Done, 3};
        {
            Op op(Action::Read, read);
            if (issue == State::Pending) {
                read.signal = false;
                require(!op.poll(0) && !op.poll(2) && !read.results && !read.deferred);
                read.signal = true;
            }
            require(op.poll(1) && op.read(2, 4) == Bytes(3, 7));
            require(read.results == 1 && read.waits == (issue == State::Pending ? 3u : 0u));
            reject([&] { op.read(5, 4); });
        }
        require(!read.deferred && read.destroyed == 1);
        Script write{issue, State::Done, 4};
        Op(Action::Write, write).finish(2);
        require(write.results == 1 && !write.deferred);
        Script shortWrite{issue, State::Done, 2};
        reject([&] { Op(Action::Write, shortWrite).finish(2); });
        Script empty{issue, State::Done, 0};
        reject([&] { Op(Action::Read, empty).read(2, 4); });
        Script extra{issue, State::Done, 2};
        reject([&] { Op(Action::Read, extra).read(2, 1); });
        Script broken{issue, State::Broken, 0};
        require(Op(Action::Read, broken).read(2, 1).empty());
        Script partial{issue, State::Broken, 1};
        reject([&] { Op(Action::Read, partial).read(2, 1); });
        Script failed{issue, State::Failed, 0};
        reject([&] { Op(Action::Read, failed).read(2, 4); });
    }
    for (auto state : {State::Connected, State::Pending, State::Done}) {
        Script connect{state, State::Done, 0};
        Op(Action::Connect, connect).finish(2);
        require(connect.destroyed == 1 && !connect.deferred);
    }
    for (auto action : {Action::Connect, Action::Read, Action::Write}) {
        for (unsigned fault = 0; fault != 3; ++fault) {
            Script delayed{State::Pending, State::Pending, 0};
            delayed.signal = fault != 0;
            delayed.peerGone = fault == 1;
            reject([&] {
                Op t(action, delayed);
                if (action == Action::Read)
                    t.read(1, 4);
                else
                    t.finish(1);
            });
            require(delayed.deferred == 1 && delayed.destroyed == 1);
        }
    }
    Script idle{State::Pending, State::Done, 1};
    idle.signal = false;
    {
        Op op(Action::Read, idle);
        require(!op.poll(0));
    }
    require(idle.deferred == 1 && idle.destroyed == 1);
    Script end{State::Broken, State::Broken, 0};
    require(Op(Action::Read, end).read(1, 1).empty());
    reject([&] { Op(Action::Write, end).finish(1); });
    std::cout << "PASS immediate and pending completion, idle, cancellation, peer loss, directional End and "
                 "count bounds\n";
}
