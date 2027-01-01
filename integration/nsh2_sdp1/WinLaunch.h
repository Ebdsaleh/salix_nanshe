#pragma once
#include "Service.h"
#include "WinLocal.h"

namespace interop::win {
// Launch with an explicit single-handle inheritance list, including the
// crash-controller witness. The caller owns the inheritable handle.
Handle launchOne(const std::wstring &exe, std::wstring command, HANDLE inherited, HANDLE job = nullptr);

// Supervised launcher for the independent client. No packet supplies any
// option. A new, private, empty readback directory belongs to each launch.
struct Options {
    std::wstring executable;
    std::string key, pin = "new", route = "chat", network = "offline";
    std::wstring model;
    ModelPolicy policy{};
    bool supervised = false;
    bool report = false;
    std::string residentPath; // Local operator only. Never delete persistent history.
    bool attachments = false;
    bool requiredScan = false;
};
struct ModelSlot;
class Child {
    std::string path, name, key;
    Handle containment, child, permit;
    std::unique_ptr<ModelSlot> slot;
    ModelPolicy policy;
    Id startupLimit = 0;
    std::unique_ptr<Link> channel;
    bool retired = false, measure = false, persistent = false;
    std::string metrics;
    void collect(const Store &store) noexcept;

  public:
    explicit Child(const Options &options);
    Child(const Child &) = delete;
    ~Child();
    Link &connect(Id limit, const std::atomic<bool> *stop = nullptr);
    Link &link();
    void disconnect();
    Bytes retire(Id limit, DWORD expectedExit = 0);
    const std::string &resourceReport() const noexcept { return metrics; }
    HANDLE process() const { return child.get(); }
};
} // namespace interop::win
