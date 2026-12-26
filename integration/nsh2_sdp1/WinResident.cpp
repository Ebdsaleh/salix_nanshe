// Private, synchronous x64 Python binding. The controller owns exactly one
// child. Only local CLI options reach CreateProcess, never a frame payload.
#include "WinLaunch.h"
#include <algorithm>
#include <cstdio>

namespace {
using namespace interop;
using namespace interop::win;
struct Operator {
    std::string path, file;
    Child child;
    std::unique_ptr<Link> turn;
    explicit Operator(const Options &o)
        : path(o.residentPath), file(o.key + ".sdp"), child(o) {
        child.connect(now() + o.policy.loadMs);
    }
};
template<class F> int checked(F f) noexcept {
    try {
        return f();
    } catch (const LocalFailure &e) {
        std::fprintf(stderr, "Windows resident transport: %s\n", e.what());
    } catch (...) {
        std::fputs("Windows resident operation refused\n", stderr);
    }
    return -1;
}
}
#define API_FN extern "C" __declspec(dllexport) int __cdecl
API_FN resident_start(Operator **out, const wchar_t *exe, const wchar_t *path, const char *key,
                      const char *pin, const wchar_t *model, unsigned qwen, unsigned threads,
                      unsigned tokens, unsigned pool, DWORD *pid) noexcept {
    return checked([&] {
        NSH_LOCAL_CHECK(out && !*out && exe && path && *path && key && pin && model && pid && qwen <= 1);
        Options o;
        o.executable = exe;
        o.residentPath = utf8(path);
        o.key = key;
        o.pin = pin;
        o.model = model;
        o.supervised = true;
        o.policy.qwen = qwen != 0;
        o.policy.threads = threads;
        o.policy.tokens = tokens;
        o.policy.poolMiB = pool;
        o.policy.poolWaitMs = pool ? 5000 : 0;
        auto instance = std::make_unique<Operator>(o);
        *pid = instance->child.link().identity();
        *out = instance.release();
        return 0;
    });
}
// Buffer length is either input length or output capacity. Never share
// ownership of a C++ object or a pending kernel buffer with Python.
API_FN resident_io(Operator *op, char action, unsigned char *data, unsigned size, unsigned ms) noexcept {
    return checked([&]() -> int {
        NSH_LOCAL_CHECK(op && data && size && size <= maxMessage && ms && ms <= 250000);
        auto &control = op->child.link();
        const Id limit = now() + ms;
        auto deliver = [&](const Bytes &b) {
            NSH_LOCAL_CHECK(b.size() <= size);
            std::copy(b.begin(), b.end(), data);
            return static_cast<int>(b.size());
        };
        switch (action) {
        case 'I': control.identity(); return 0;
        case 'C': return control.ready(0) ? 1 : 0;
        case 'R': return deliver(control.message(limit, size));
        case 'H': return deliver(Store::snapshot(op->path, op->file));
        case 'M':
        case 'N': {
            NSH_LOCAL_CHECK(!op->turn);
            NSH_LOCAL_CHECK(action == 'N' || (size == 2 && data[0] == 'N'));
            control.raw(action == 'N' ? Bytes{'N'} : Bytes(data, data + size), limit);
            auto b = control.message(limit, 32);
            op->turn = std::make_unique<Link>(control.copyPeer(), std::string(b.begin(), b.end()),
                                              false, limit);
            return 0;
        }
        case 'Q': control.raw(Bytes{'Q'}, limit); return 0;
        case 'D': op->turn.reset(); control.raw(Bytes{'R'}, limit); return 0;
        default: break;
        }
        NSH_LOCAL_CHECK(op->turn);
        auto &link = *op->turn;
        switch (action) {
        case 'P': return link.ready(static_cast<int>(std::min(ms, 5u))) ? 1 : 0;
        case 'W': link.raw(Bytes(data, data + size), limit); return static_cast<int>(size);
        case 'B': return deliver(link.message(limit, size));
        case 'F': link.finish(); return 0;
        default: throw LocalFailure("invalid resident operation");
        }
    });
}
API_FN resident_close(Operator *op) noexcept {
    std::unique_ptr<Operator> owner(op);
    return checked([&] {
        NSH_LOCAL_CHECK(op);
        op->turn.reset();
        op->child.disconnect();
        op->child.retire(now() + 12000);
        return 0;
    });
}
