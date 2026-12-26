#pragma once
// The application implements the Journal and SDP1 report decoder. This port
// owns one authenticated process and permits exactly one directional receipt.
#ifdef B03_PROCESS_TEST
#include "DevProcess.h"
#else
#include "WinLaunch.h"
#endif
#include "windows_nsh2_transport.hpp"

namespace interop::win {
class VcccPort final : public vccc_windows::nsh2::Port {
    using Read = vccc_windows::nsh2::Read;
    enum class Phase {
        Fresh,
        Hello,
        Caps,
        Session,
        Context,
        Page,
        Prompt,
        Admission,
        Running,
        Source,
        Body,
        Terminal,
        End,
        Receipt,
        Closed,
        Retired,
        Broken
    };
    Child child;
    const bool model, context, page;
    Phase phase = Phase::Fresh;
    unsigned peer = 0, input = 1, output = 0;
    Id ticket = 0;
    Bytes nonce;
    bool cancelConfirmed = false;

#ifndef B03_PROCESS_TEST
    std::atomic<bool> startupStop{false};
#endif
    std::string diagnostic;
    // exchange() catches port exceptions. Keep only controlled locations and
    // numeric status, never arbitrary what() text or packet data.
    void failed() {
        broken();
        diagnostic = "NSH2 port rejected";
#ifndef B03_PROCESS_TEST
        try {
            throw;
        } catch (const LocalFailure &e) {
            diagnostic = e.what();
        } catch (...) {
        }
#endif
    }
    bool broken() {
        phase = Phase::Broken;
        child.disconnect();
        return false;
    }
    Phase afterContext() const { return page ? Phase::Page : Phase::Prompt; }
    Phase outbound(const Frame &f) {
        switch (phase) {
        case Phase::Hello:
            (void)negotiate(f);
            return Phase::Caps;
        case Phase::Context:
            require(f.type == Context && f.request == 1 && f.sequence == 1);
            return afterContext();
        case Phase::Page:
            require(f.type == Page && f.request == 1 && f.sequence == (context ? 2u : 1u));
            return Phase::Prompt;
        case Phase::Prompt:
            require(f.type == Prompt && f.request == 2 && !f.sequence);
            return Phase::Admission;
        case Phase::Running:
            require(input == 1); // this VCCC profile latches a single Stop
            validateCancel(f, nonce, ticket, input);
            ++input;
            return Phase::Running;
        case Phase::End:
            require(f.type == Ack && f.request == 2 && f.sequence == input && f.payload.empty());
            return Phase::Receipt;
        default:
            return Phase::Broken;
        }
    }
    Phase inbound(const Frame &f) {
        if (phase == Phase::Caps) {
            require(f.type == Caps && f.request == 1 && !f.sequence && f.payload.size() == 12 &&
                    readLE(f.payload, 8, 4) == features);
            return Phase::Session;
        }
        if (phase == Phase::Session) {
            require(f.type == Session && f.request == 1 && f.sequence == 1 && f.payload.size() == 48 &&
                    readLE(f.payload, 40, 4) == peer && readLE(f.payload, 32, 8) &&
                    !readLE(f.payload, 44, 4));
            nonce.assign(f.payload.begin() + 16, f.payload.begin() + 32);
            return context ? Phase::Context : afterContext();
        }
        require(f.request == 2 && f.sequence == output++);
        if (phase == Phase::Admission && f.type == Accepted) {
            require(f.payload.size() == 16 && readLE(f.payload, 8, 8) == (Id(1) << 32));
            ticket = readLE(f.payload, 0, 8);
            require(ticket != 0);
            return Phase::Running;
        }
        if (phase == Phase::Running && f.type == CancelAck) {
            require(
                input == 2 && !cancelConfirmed && f.payload.size() == 8 && !f.payload[3] &&
                readLE(f.payload, 4, 4) == 1 &&
                p1::cancel_ack_pair_valid(static_cast<std::uint16_t>(readLE(f.payload, 0, 2)), f.payload[2]));
            cancelConfirmed = true;
            return Phase::Running;
        }
        if (phase == Phase::Running && f.type == Source)
            return Phase::Source;
        if ((phase == Phase::Running || phase == Phase::Source) && f.type == Body)
            return Phase::Body;
        require((phase == Phase::Running || phase == Phase::Body || phase == Phase::Admission) &&
                f.type == Final && f.payload.size() == 80 && readLE(f.payload, 40, 8) == ticket);
        return Phase::Terminal;
    }

  public:
#ifndef B03_PROCESS_TEST
    // Optional local observations become available after child retirement.
    const std::string &resourceReport() const noexcept { return child.resourceReport(); }
    // Only during launch. After Accepted, use the ticket-bound NSH2 Stop.
    void requestStartupStop() noexcept { startupStop.store(true); }
#endif
    const std::string &failure() const { return diagnostic; }
    explicit VcccPort(const Options &o)
        : child(o), model(!o.model.empty()), context(o.pin != "new"), page(o.route == "page") {}
    unsigned authenticated_pid() override try {
        if (phase != Phase::Fresh) {
            broken();
            return 0;
        }
        phase = Phase::Broken;
        auto limit = now() + (model ? 120000 : 5000);
#ifdef B03_PROCESS_TEST
        peer = child.connect(limit).identity();
#else
        peer = child.connect(limit, model ? &startupStop : nullptr).identity();
#endif
        phase = Phase::Hello;
        return peer;
    } catch (...) {
        failed();
        throw;
    }
    bool send(const Bytes &b, Id limit) override {
        try {
            if (now() >= limit ||
                b.size() > (phase == Phase::Context ? 24 + 72 * 1024 + 88 : 24 + maxPrompt + textOverhead))
                return broken();
            const auto next = outbound(unpack(b));
            if (next == Phase::Broken)
                return broken();
            child.link().raw(b, limit);
            phase = next;
            return true;
        } catch (...) {
            failed();
            throw;
        }
    }
    Read receive(Bytes &b, Id limit) override {
        b.clear();
        try {
            const auto t = now();
            if (t >= limit || !(phase == Phase::Caps || phase == Phase::Session ||
                                phase == Phase::Admission || phase == Phase::Running ||
                                phase == Phase::Source || phase == Phase::Body || phase == Phase::Terminal)) {
                broken();
                return Read::Error;
            }
            if (!child.link().ready(limit - t > 1 ? 2 : 1))
                return Read::Idle;
            b = child.link().message(limit, 24 + maxBody + textOverhead);
            if (b.empty()) {
                require(phase == Phase::Terminal);
                phase = Phase::End;
                return Read::ServerEnd;
            }
            // Preserve the client's trailing-data observation. Never allow a
            // subsequent End to turn the violation into an eligible receipt.
            if (phase == Phase::Terminal)
                broken();
            else
                phase = inbound(unpack(b));
            return Read::Data;
        } catch (...) {
            failed();
            throw;
        }
    }
    bool finish_writes(Id limit) override try {
        if (phase != Phase::Receipt || now() >= limit)
            return broken();
        phase = Phase::Broken;
        child.link().finish();
        if (now() >= limit)
            return broken();
        phase = Phase::Closed;
        return true;
    } catch (...) {
        failed();
        throw;
    }
    bool retire(Bytes &saved, Id limit) override try {
        saved.clear();
        if (phase != Phase::Closed || now() >= limit)
            return broken();
        phase = Phase::Broken;
        saved = child.retire(limit);
        phase = Phase::Retired;
        return true;
    } catch (...) {
        failed();
        throw;
    }
};
} // namespace interop::win
