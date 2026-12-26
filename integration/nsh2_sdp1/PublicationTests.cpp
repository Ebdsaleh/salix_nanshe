// Faults exist only in this Linux test binary. Link the actual History implementation.
#include "History.h"
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
using namespace interop;
namespace fs = std::filesystem;
enum class Fault { None, Denied, Before, After };
static Fault fault = Fault::None;
extern "C" int __real_renameat(int, const char *, int, const char *);
extern "C" int __wrap_renameat(int oldfd, const char *from, int newfd, const char *to) {
    if (fault == Fault::Denied) {
        errno = EIO;
        return -1;
    }
    if (fault == Fault::Before)
        raise(SIGKILL);
    int rc = __real_renameat(oldfd, from, newfd, to);
    if (!rc && fault == Fault::After)
        raise(SIGKILL);
    return rc;
}
static std::string pin(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    Bytes bytes(std::istreambuf_iterator<char>{in}, {});
    require(!bytes.empty());
    std::string s;
    for (auto x : dp::sha256(bytes)) {
        s += "0123456789abcdef"[x >> 4];
        s += "0123456789abcdef"[x & 15];
    }
    return s;
}
template<class F> void rejected(F fn) {
    try { fn(); } catch (const std::runtime_error &) { return; }
    throw std::runtime_error("expected publication refusal");
}
int main() {
    char temp[] = "/tmp/nanshe-history-XXXXXX";
    require(mkdtemp(temp) != nullptr);
    const std::string key(32, 'a');
    const auto file = fs::path(temp) / (key + ".sdp");
    const auto pending = file.string() + ".pending";
    Bytes final(80);
    final[0] = final[1] = final[2] = final[8] = final[12] = final[16] = final[40] = 1;
    final[3] = 4;
    final[24] = 2;
    const auto hash = dp::sha256(Bytes{'o','k'});
    std::copy(hash.begin(), hash.end(), final.begin() + 48);
    {
        History h(temp, key, "new", true);
        h.commit(1, "first", "ok", final, 1, [] { return true; });
    }
    const auto original = pin(file);
    for (bool allow : {false, true}) {
        History h(temp, key, original, true);
        fault = Fault::Denied;
        int calls = 0;
        auto publish = [&] { h.commit(2, "second", "ok", final, 1, [&] { ++calls; return allow; }); };
        rejected(publish);
        fault = Fault::None;
        rejected(publish);
        require(calls == 1 && !fs::exists(pending) && pin(file) == original &&
                h.context().snapshot().size() == 2);
    }
    {
        History h(temp, key, original, true);
        rejected([&] { h.commit(2, "second", "ok", final, 1, [] { return true; }, 0); });
        require(!fs::exists(pending) && pin(file) == original);
    }
    // Interleave storage changes with the final receipt check. The writer
    // must neither publish nor clean up a replacement it did not create.
    for (bool swap : {true, false}) {
        History h(temp, key, original, true);
        const auto displaced = pending + ".displaced";
        rejected([&] {
            h.commit(2, "second", "ok", final, 1, [&] {
                if (swap)
                    fs::rename(pending, displaced);
                std::ofstream(pending, std::ios::binary) << "changed";
                return true;
            });
        });
        require(pin(file) == original && fs::exists(pending) == swap);
        if (swap) {
            fs::remove(pending);
            fs::remove(displaced);
        }
    }
    // Neither a stale writer nor a non-regular staging path may win.
    {
        History h(temp, key, original, true);
        const auto moved = file.string() + ".moved";
        fs::rename(file, moved);
        bool authorized = false;
        rejected([&] { h.commit(2, "second", "ok", final, 1, [&] { authorized = true; return true; }); });
        require(!authorized && !fs::exists(file) && !fs::exists(pending));
        fs::rename(moved, file);
    }
    fs::create_symlink(file, pending);
    rejected([&] { History unsafe(temp, key, original, true); });
    require(fs::is_symlink(pending) && pin(file) == original);
    fs::remove(pending);
    for (auto point : {Fault::Before, Fault::After}) {
        const auto pid = fork();
        require(pid >= 0);
        if (pid == 0) {
            fault = point;
            History h(temp, key, original, true);
            h.commit(2, "second", "ok", final, 1, [] { return true; });
            _exit(3);
        }
        int status = 0;
        require(waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
        if (point == Fault::Before) {
            require(fs::exists(pending) && pin(file) == original);
            History restart(temp, key, original, true);
            require(!fs::exists(pending) && restart.context().snapshot().size() == 2);
        } else {
            require(!fs::exists(pending) && pin(file) != original);
            rejected([&] { History uncertain(temp, key, original, true); });
            rejected([&] { History fresh(temp, key, "new", true); });
        }
    }
    fs::remove_all(temp);
    std::cout << "PASS veto, failed replacement, single attempt, SIGKILL before/after rename, stale pins\n";
}
