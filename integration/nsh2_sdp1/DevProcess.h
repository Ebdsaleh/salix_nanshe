#pragma once
// Linux developer harness only. Bind the same WinPair, WinWitness and VcccPort
// sources to the existing --inherited endpoint. Never a Windows fallback.
#if !defined(__linux__) || !defined(B03_PROCESS_TEST) || defined(_WIN32)
#error Only the standalone Linux contract tests may use this adapter
#endif
#include "Service.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace interop::win {
#define NSH_LOCAL_CHECK(x)                                                                                   \
    do {                                                                                                     \
        if (!(x))                                                                                            \
            throw std::runtime_error("process contract rejected at line " + std::to_string(__LINE__));       \
    } while (false)
inline Id now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
struct Options {
    std::wstring executable, model;
    ModelPolicy policy{};
    bool supervised = false;
    std::string key, pin = "new", route = "chat", network = "offline";
};
struct File {
    int fd = -1;
    File() = default;
    File(const File &) = delete;
    ~File() { close_fd(); }
    void close_fd() {
        if (fd >= 0)
            close(fd);
        fd = -1;
    }
};
struct Link {
    File socket, held;
    pid_t pid = -1;
    unsigned identity() const {
        pollfd p{held.fd, POLLIN, 0};
        NSH_LOCAL_CHECK(pid > 1 && held.fd >= 0 && !poll(&p, 1, 0));
        return static_cast<unsigned>(pid);
    }
    bool ready(int ms) const {
        identity();
        pollfd fds[] = {{socket.fd, POLLIN, 0}, {held.fd, POLLIN, 0}};
        auto n = poll(fds, 2, ms);
        NSH_LOCAL_CHECK(n >= 0 && !fds[1].revents);
        return n != 0;
    }
    void raw(const Bytes &b, Id limit) const {
        identity();
        NSH_LOCAL_CHECK(!b.empty() && b.size() <= 73840 && now() < limit &&
                        send(socket.fd, b.data(), b.size(), MSG_DONTWAIT | MSG_NOSIGNAL) ==
                            static_cast<ssize_t>(b.size()) &&
                        now() < limit);
    }
    void write(unsigned kind, Id request, unsigned seq, const Bytes &payload, Id limit) const {
        raw(pack(kind, request, seq, payload), limit);
    }
    Bytes message(Id limit, unsigned capacity) const {
        while (!ready(2))
            require(now() < limit);
        Bytes b(capacity);
        iovec data{b.data(), b.size()};
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(ucred))]{};
        msghdr msg{};
        msg.msg_iov = &data;
        msg.msg_iovlen = 1;
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
        auto n = recvmsg(socket.fd, &msg, MSG_CMSG_CLOEXEC | MSG_DONTWAIT);
        NSH_LOCAL_CHECK(now() < limit && n >= 0 && !(msg.msg_flags & (MSG_CTRUNC | MSG_TRUNC)));
        identity();
        auto *h = CMSG_FIRSTHDR(&msg);
        if (!n && !h)
            return {};
        NSH_LOCAL_CHECK(n && h && h->cmsg_level == SOL_SOCKET && h->cmsg_type == SCM_CREDENTIALS &&
                        h->cmsg_len == CMSG_LEN(sizeof(ucred)) && !CMSG_NXTHDR(&msg, h));
        ucred u{};
        memcpy(&u, CMSG_DATA(h), sizeof u);
        NSH_LOCAL_CHECK(u.pid == pid && u.uid == getuid() && u.gid == getgid());
        b.resize(n);
        return b;
    }
    void finish() const {
        identity();
        NSH_LOCAL_CHECK(!shutdown(socket.fd, SHUT_WR));
    }
};
class Child {
    Link io;
    std::string dir, key;
    bool connected = false;

  public:
    explicit Child(const Options &o) : key(o.key) {
        NSH_LOCAL_CHECK(o.network != "online" && key.size() == 32 &&
                        key.find_first_not_of("0123456789abcdef") == key.npos);
        auto exe = std::filesystem::path(o.executable).string();
        auto pin = o.pin == "new" ? o.pin : "supply:" + o.pin;
        const auto model = std::filesystem::path(o.model).string();
        std::vector<std::string> backend;
        if (model.empty()) {
            require(!o.supervised);
            backend.emplace_back("fixture");
        } else {
            require(o.supervised && std::filesystem::path(model).is_absolute() && o.route == "chat" &&
                    o.network == "offline");
            backend = {o.policy.qwen ? "qwen4" : "granite", model, "--startup-v1"};
            for (const auto &arg : o.policy.arguments(false))
                backend.push_back(arg);
        }
        int s[2], yes = 1;
        NSH_LOCAL_CHECK(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, s));
        io.socket.fd = s[0];
        File other;
        other.fd = s[1];
        for (int fd : s)
            require(!setsockopt(fd, SOL_SOCKET, SO_PASSCRED, &yes, sizeof yes));
        char tmp[] = "/tmp/nanshe-b03-XXXXXX";
        NSH_LOCAL_CHECK(mkdtemp(tmp));
        dir = tmp;
        std::vector<std::string> args = {exe, "--inherited", dir, key, pin, o.route, o.network};
        args.insert(args.end(), backend.begin(), backend.end());
        std::vector<char *> argv;
        for (auto &arg : args)
            argv.push_back(arg.data());
        argv.push_back(nullptr);
        io.pid = fork();
        NSH_LOCAL_CHECK(io.pid >= 0);
        if (!io.pid) {
            if (dup2(other.fd, STDIN_FILENO) < 0)
                _exit(126);
            execv(exe.c_str(), argv.data());
            _exit(127);
        }
        io.held.fd = static_cast<int>(syscall(SYS_pidfd_open, io.pid, 0));
        require(io.held.fd >= 0);
    }
    Link &connect(Id limit) {
        NSH_LOCAL_CHECK(!connected && io.message(limit, 1) == Bytes{0});
        connected = true;
        return io;
    }
    Link &link() {
        require(connected);
        return io;
    }
    void disconnect() { io.socket.close_fd(); }
    Bytes retire(Id limit, unsigned expected = 0) {
        pollfd p{io.held.fd, POLLIN, 0};
        while (now() < limit && poll(&p, 1, 5) == 0) {
        }
        int code = 0;
        NSH_LOCAL_CHECK(io.pid > 1 && now() < limit && waitpid(io.pid, &code, WNOHANG) == io.pid);
        io.pid = -1;
        NSH_LOCAL_CHECK(WIFEXITED(code) && WEXITSTATUS(code) == static_cast<int>(expected));
        disconnect();
        auto file = dir + "/" + key + ".sdp";
        File saved;
        saved.fd = open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        Bytes b;
        if (saved.fd >= 0) {
            struct stat st{};
            require(!fstat(saved.fd, &st) && S_ISREG(st.st_mode) && st.st_uid == getuid() &&
                    !(st.st_mode & 0077) && st.st_nlink == 1 && st.st_size > 0 && st.st_size <= 72 * 1024);
            b.resize(st.st_size);
            require(read(saved.fd, b.data(), b.size()) == st.st_size && !unlink(file.c_str()));
        } else
            require(errno == ENOENT);
        require(!rmdir(dir.c_str()));
        return b;
    }
    ~Child() {
        disconnect();
        if (io.pid > 0) {
            pollfd p{io.held.fd, POLLIN, 0};
            if (poll(&p, 1, 1000) > 0)
                waitpid(io.pid, nullptr, WNOHANG);
            rmdir(dir.c_str());
        }
    }
};
} // namespace interop::win
