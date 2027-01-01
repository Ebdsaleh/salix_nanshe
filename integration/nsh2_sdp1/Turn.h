#pragma once
#include "History.h"
#include "Reservations.h"
#ifdef NANSHE_DEV_LOCAL_TEXT
#include "AttachmentSession.h"
#endif
namespace interop {
enum class Mode : unsigned { Chat, SearchAndOpenFirst, OpenPage };
struct Turn {
#ifdef NANSHE_DEV_LOCAL_TEXT
    std::string apRoot, apPin, apTemplate;
    bool requiredScan = false;
    ap1::D apModel{};
    std::shared_ptr<ap1::Exchange> attachments;
#endif
    std::function<void(const std::string &)> researchStatus;
    std::function<void(const std::string &)> diagnostic;
    void report(const std::string &row) const {
        if (diagnostic) diagnostic(row);
    }
    unsigned permissions = 0;
    std::string extensionDir;
    std::string researchSession;
    std::function<void(std::string_view)> preview;
    Id correlation = 0;
    bool resident = false;
    Mode mode = Mode::Chat;
    ModelPolicy policy;
    Startup startup{};
    Ledger ledger;
    Reservation reservation;
    // Sequential ownership passes between startup, worker and idle controller.
    std::function<DeviceSample()> deviceProbe;
    bool renew(const HostUse &u) {
        if (ledger.limit != Limit::None)
            return false;
        if (policy.cudaKey && ledger.buffers.device) {
            try {
                const auto device = deviceProbe();
                if (device.key != policy.cudaKey || device.key != ledger.deviceKey ||
                    device.total != ledger.buffers.total_vram ||
                    !ledger.deviceRoom(policy, device.available, device.total, false))
                    ledger.blocked(Limit::Device);
                else
                    ledger.buffers.free_vram = device.available;
            } catch (...) {
                ledger.blocked(Limit::Device);
            }
            if (ledger.limit != Limit::None) {
                reservation.withdraw(u, ledger.buffers);
                return false;
            }
        }
        const auto why = reservation.sample(policy, u, ledger);
        if (why == Limit::None)
            return true;
        ledger.blocked(why);
        return false;
    }
    void admit(const HostUse &u) {
        if (!renew(u))
            throw StartupError{ledger.limit == Limit::Device    ? Start::DeviceBudget
                               : ledger.limit == Limit::Unknown ? Start::Telemetry
                               : ledger.limit == Limit::Buffers ? Start::Reservation
                                                                : Start::Pressure};
    }
    bool fixture = false, online = false, scriptedWeb = false;
    std::string model, url;
    // Written by the worker, read by the connection owner only after settlement.
    std::string source;
};
std::unique_ptr<core::IEngine> makeEngine(Turn &, const History &);
bool ground(Turn &, const std::string &question, const std::atomic<bool> &cancel, std::string &input);
} // namespace interop

namespace interop {
enum class Route { Chat, List, Search, Research, Inspect, Overview, Lookup, Read, Status, Log, Summary, Failures, Review, Detailed };
struct Workflow {
    std::string context, appendix;
};
Workflow executeWorkflow(const Turn &, Route, const std::string &, const std::atomic<bool> &);
const char *routeName(Route route);
Route plan(unsigned, const std::string &);
bool uncertain(const std::string &);
std::string dispatchRoute(const Turn &, Route, const std::string &, const std::atomic<bool> &);
void registerResearch(Turn &);
void describeExtensions(const std::string &);
}
