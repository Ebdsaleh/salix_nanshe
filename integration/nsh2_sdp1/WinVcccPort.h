#pragma once
// Optional pairing adapter. VCCC headers and client are consumed from a read-only checkout.
#include "WinLaunch.h"
#include "windows_nsh2_transport.hpp"

namespace interop::win {
class VcccPort final : public vccc_windows::nsh2::Port {
    using Read = vccc_windows::nsh2::Read;
    Child child;
    bool model, ended = false, ack = false, closed = false;

  public:
    explicit VcccPort(const Options &o) : child(o), model(!o.model.empty()) {}
    unsigned authenticated_pid() override {
        return child.connect(now() + (model ? 120000 : 5000)).identity();
    }
    bool send(const Bytes &b, Id limit) override {
        if (closed || ack || b.size() < 24 || ended != (readLE(b, 6, 2) == Ack))
            return false;
        if (ended && (b.size() != 24 || readLE(b, 12, 8) != 2))
            return false;
        child.link().raw(b, limit);
        ack = ended;
        return true;
    }
    Read receive(Bytes &b, Id limit) override {
        if (ended || now() >= limit)
            return Read::Error;
        if (!child.link().ready(2))
            return Read::Idle;
        b = child.link().message(limit, 24 + maxBody + textOverhead);
        if (!b.empty())
            return Read::Data;
        ended = true;
        return Read::ServerEnd;
    }
    bool finish_writes(Id limit) override {
        if (!ack || closed || now() >= limit)
            return false;
        child.link().finish();
        closed = true;
        return now() < limit;
    }
    bool retire(Bytes &saved, Id limit) override {
        if (!closed)
            return false;
        saved = child.retire(limit);
        return true;
    }
};
} // namespace interop::win
