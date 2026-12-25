#pragma once
#include "Wire.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <memory>
#include <utility>

namespace interop::win {
// Report a source location without including any argument, content or storage path.
[[noreturn]] inline void fail(const char *file, int line, DWORD status) {
    std::string source(file);
    throw std::runtime_error(source.substr(source.find_last_of("/\\") + 1) + "(" + std::to_string(line) +
                             ") rejected, last Win32 status " + std::to_string(status));
}
#define NSH_LOCAL_CHECK(condition)                                                                           \
    do {                                                                                                     \
        if (!(condition))                                                                                    \
            ::interop::win::fail(__FILE__, __LINE__, GetLastError());                                        \
    } while (false)

class Handle {
    HANDLE h = nullptr;

  public:
    explicit Handle(HANDLE value = nullptr) : h(value) {}
    ~Handle() {
        if (*this)
            CloseHandle(h);
    }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    Handle(Handle &&other) noexcept : h(std::exchange(other.h, nullptr)) {}
    Handle &operator=(Handle &&other) noexcept {
        std::swap(h, other.h);
        return *this;
    }
    HANDLE get() const { return h; }
    explicit operator bool() const { return h && h != INVALID_HANDLE_VALUE; }
};
Id now();
Bytes random16();
std::wstring wide(const std::string &);
std::string utf8(const std::wstring &);
std::string token();
Handle launcher(const std::string &decimal);
void authenticate(HANDLE peer, DWORD pid);
constexpr DWORD accessMask = 0x00100083;
constexpr DWORD maxMessage = 24 + 72 * 1024 + 88;

// One single-use pipe per receiving direction. No duplicable write handles are
// inherited by the other process. The two streams carry one NSH2 transcript.
class Link {
    Handle peer;
    mutable Handle rx;
    mutable Handle tx;
    DWORD pid;
    void alive() const;

  public:
    Link(Handle process, const std::string &name, bool endpoint, Id limit);
    DWORD identity() const {
        alive();
        return pid;
    }
    bool ready(int timeout) const;
    void raw(const Bytes &, Id limit) const;
    Bytes message(Id limit, DWORD capacity) const; // empty only for positive directional close
    void write(unsigned type, Id id, unsigned sequence, const Bytes &payload, Id limit) const;
    Frame read(Id limit, bool end = false, bool context = false) const;
    void finish() const;
    void abandon() const;
};
class Store {
    std::vector<Handle> pinned;
    std::wstring directory;
    Handle lock;

  public:
    explicit Store(const std::string &path, bool create = false);
    Bytes load(const std::string &name) const;
    void publish(const std::string &name, Id id, const Bytes &bytes) const;
};
} // namespace interop::win
