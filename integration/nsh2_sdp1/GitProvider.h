#pragma once
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace interop {
bool gitStop();
namespace git_provider {
using Clock = std::chrono::steady_clock;
inline constexpr std::size_t maxBytes = 65536;
struct Budget {
    Clock::time_point deadline;
    bool (*stopped)();
    bool live() const { return !stopped() && Clock::now() < deadline; }
};
// One provider object per invocation. Arguments are policy-approved Git
// subcommands only. No registry, model, result publication or shell interface.
struct Session {
    virtual ~Session() = default;
    virtual bool read(const std::filesystem::path& root,
                      const std::vector<std::string>& arguments,
                      Budget budget, std::string& bytes, int& exitCode) = 0;
};
bool available() noexcept;
std::unique_ptr<Session> openSession();
}
}
