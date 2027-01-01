#pragma once
#include "Wire.h"
#include <memory>
#include <utility>

namespace interop::pipe {
// Each operation owns the event, OVERLAPPED and buffer until completion.
// Idle keeps the same read outstanding. Only a completed broken read is End.
enum class Action { Connect, Read, Write };
enum class State { Pending, Immediate, Done, Connected, Broken, Failed };

template <typename Kernel> class Transfer {
    const Action action;
    std::unique_ptr<Kernel> op;
    State state;
    bool consumed = false;

  public:
    template <typename... Args>
    Transfer(Action kind, Args &&...args)
        : action(kind), op(std::make_unique<Kernel>(std::forward<Args>(args)...)), state(op->start(action)) {}
    Transfer(const Transfer &) = delete;
    ~Transfer() {
        if (state == State::Pending)
            Kernel::defer(op.release());
    }
    bool poll(unsigned ms) {
        require(!consumed);
        if (state == State::Immediate || state == State::Pending) {
            if (state == State::Pending && !op->signalled(ms))
                return false;
            state = op->result();
            // A still-pending result must retain its buffer through cancellation.
            require(state != State::Pending);
        }
        if (state == State::Failed)
            op->fail();
        return true;
    }
    void finish(unsigned ms) {
        require(action != Action::Read);
        if (!poll(ms))
            op->timeout();
        consumed = true;
        if (action == Action::Connect)
            require(state == State::Connected || state == State::Done);
        else
            require(state == State::Done && op->count && op->count == op->bytes.size());
    }
    Bytes read(unsigned ms, unsigned capacity) {
        require(action == Action::Read && capacity && capacity <= op->bytes.size());
        if (!poll(ms))
            op->timeout();
        consumed = true;
        if (state == State::Broken && !op->count)
            return {};
        require(state == State::Done && op->count && op->count <= capacity);
        op->bytes.resize(op->count);
        return std::move(op->bytes);
    }
};
} // namespace interop::pipe
