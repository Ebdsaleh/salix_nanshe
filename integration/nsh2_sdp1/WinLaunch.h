#pragma once
#include "WinLocal.h"

namespace interop::win {
// Supervised launcher for the independent client. No packet supplies any option.
// A new, private, empty readback directory belongs to each launch.
struct Options {
    std::wstring executable;
    std::string key, pin = "new", route = "chat", network = "offline";
    std::wstring model;
};
class Child {
    std::string path, name, key;
    Handle child;
    std::unique_ptr<Link> channel;
    bool retired = false;

  public:
    explicit Child(const Options &options);
    Child(const Child &) = delete;
    ~Child();
    Link &connect(Id limit);
    Link &link();
    void disconnect();
    Bytes retire(Id limit, DWORD expectedExit = 0);
    HANDLE process() const { return child.get(); }
};
} // namespace interop::win
