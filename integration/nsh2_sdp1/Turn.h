#pragma once
#include "History.h"
#include "Resources.h"
namespace interop {
enum class Mode : unsigned { Chat, SearchAndOpenFirst, OpenPage };
struct Turn {
    Mode mode = Mode::Chat;
    ModelPolicy policy;
    Startup startup{};
    Ledger ledger;
    bool fixture = false, online = false, scriptedWeb = false;
    std::string model, url;
    // Written by the worker, read by the connection owner only after settlement.
    std::string source;
};
std::unique_ptr<core::IEngine> makeEngine(Turn &, const History &);
bool ground(Turn &, const std::string &question, const std::atomic<bool> &cancel, std::string &input);
} // namespace interop
