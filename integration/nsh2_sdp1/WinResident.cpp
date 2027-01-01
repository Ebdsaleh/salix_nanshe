// Private, synchronous x64 Python binding. The controller owns exactly one
// child. Only local CLI options reach CreateProcess, never a frame payload.
#include "WinLaunch.h"
#include <algorithm>
#include <cstdio>
#include <future>

namespace {
using namespace interop;
using namespace interop::win;
struct Operator {
    std::string path, file;
    Child child;
    std::unique_ptr<Link> turn;
    std::atomic<bool> stopping{false};
    bool attachments = false;
    bool startupFailed = false;
    std::future<void> connecting;
    Operator(const Options &o, bool defer)
        : path(o.residentPath), file(o.key + ".sdp"), child(o), attachments(o.attachments) {
        const auto limit = now() + o.policy.loadMs;
        if (defer) {
            connecting = std::async(std::launch::async, [this, limit] {
                child.connect(limit, &stopping);
            });
        } else {
            child.connect(limit);
        }
    }
    void settle() {
        if (!connecting.valid()) return;
        try {
            connecting.get();
        } catch (...) {
            startupFailed = true;
            throw;
        }
    }
    ~Operator() {
        stopping.store(true);
        if (connecting.valid()) connecting.wait();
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
static int start(bool defer, Operator **out, const wchar_t *exe, const wchar_t *path, const char *key,
                      const char *pin, const wchar_t *model, unsigned qwen, unsigned threads,
                      unsigned tokens, unsigned pool, DWORD *pid, unsigned layers = 0,
                      unsigned pci = 0, unsigned vram = 0, unsigned context = 2048, unsigned wall = 0, bool attachments = false, bool requiredScan = false) noexcept {
    return checked([&] {
        NSH_LOCAL_CHECK(out && !*out && exe && path && *path && key && pin && model && pid && qwen <= 1);
        Options o;
        o.executable = exe;
        o.attachments = attachments;
        o.requiredScan = requiredScan;
        o.residentPath = utf8(path);
        o.key = key;
        o.pin = pin;
        o.model = model;
        o.supervised = true;
        o.policy.qwen = qwen != 0;
        o.policy.threads = threads;
        o.policy.tokens = tokens;
        o.policy.context = context;
        o.policy.generationMs = wall;
        o.policy.gpuLayers = layers;
        o.policy.cudaKey = pci;
        o.policy.poolVramMiB = vram;
        o.policy.poolMiB = pool;
        o.policy.poolWaitMs = pool ? 5000 : 0;
        auto instance = std::make_unique<Operator>(o, defer);
        *pid = defer ? GetProcessId(instance->child.process()) : instance->child.link().identity();
        *out = instance.release();
        return 0;
    });
}
API_FN resident_start(Operator **out, const wchar_t *exe, const wchar_t *path, const char *key,
                      const char *pin, const wchar_t *model, unsigned qwen, unsigned threads,
                      unsigned tokens, unsigned pool, DWORD *pid) noexcept {
    return start(false, out, exe, path, key, pin, model, qwen, threads, tokens, pool, pid);
}
API_FN resident_begin(Operator **out, const wchar_t *exe, const wchar_t *path, const char *key,
                      const char *pin, const wchar_t *model, unsigned qwen, unsigned threads,
                      unsigned tokens, unsigned pool, DWORD *pid) noexcept {
    return start(true, out, exe, path, key, pin, model, qwen, threads, tokens, pool, pid);
}
// Additive ABI. Existing resident_start/resident_begin remain CPU only.
API_FN resident_cuda(Operator **out, const wchar_t *exe, const wchar_t *path, const char *key,
                     const char *pin, const wchar_t *model, unsigned qwen, unsigned threads,
                     unsigned tokens, unsigned pool, unsigned layers, unsigned pci, unsigned vram,
                     unsigned defer, DWORD *pid) noexcept {
    if (!layers || layers > 128 || !pci || defer > 1) return -1;
    return start(defer != 0, out, exe, path, key, pin, model, qwen, threads, tokens, pool,
                 pid, layers, pci, vram);
}
// Additive opt-in only. Existing CPU/CUDA exports retain startup-v1 defaults.
API_FN resident_longform_v1(Operator **out, const wchar_t *exe, const wchar_t *path, const char *key,
                     const char *pin, const wchar_t *model, unsigned qwen, unsigned threads,
                     unsigned tokens, unsigned pool, unsigned layers, unsigned pci, unsigned vram,
                     unsigned defer, unsigned context, unsigned generationMs, DWORD *pid) noexcept {
    if (!generationMs || defer > 1 || layers > 128 || (layers != 0) != (pci != 0)) return -1;
    return start(defer != 0, out, exe, path, key, pin, model, qwen, threads, tokens, pool,
                 pid, layers, pci, vram, context, generationMs);
}
#ifdef NANSHE_DEV_LOCAL_TEXT
API_FN resident_ap1_v1(Operator **out, const wchar_t *exe, const wchar_t *path, const char *key,
                     const char *pin, const wchar_t *model, unsigned qwen, unsigned threads,
                     unsigned tokens, unsigned pool, unsigned layers, unsigned pci, unsigned vram,
                     unsigned defer, unsigned context, unsigned generationMs, DWORD *pid) noexcept {
    if (qwen != 1 || !generationMs || defer > 1 || layers > 128 || (layers != 0) != (pci != 0)) return -1;
    return start(defer != 0, out, exe, path, key, pin, model, qwen, threads, tokens, pool,
                 pid, layers, pci, vram, context, generationMs, true);
}
API_FN resident_ap1_scan_v1(Operator **out, const wchar_t *exe, const wchar_t *path, const char *key,
                     const char *pin, const wchar_t *model, unsigned qwen, unsigned threads,
                     unsigned tokens, unsigned pool, unsigned layers, unsigned pci, unsigned vram,
                     unsigned defer, unsigned context, unsigned generationMs, DWORD *pid) noexcept {
    if (qwen != 1 || !generationMs || defer > 1 || layers > 128 || (layers != 0) != (pci != 0)) return -1;
    return start(defer != 0, out, exe, path, key, pin, model, qwen, threads, tokens, pool,
                 pid, layers, pci, vram, context, generationMs, true, true);
}
#endif
// Buffer length is either input length or output capacity. Never share
// ownership of a C++ object or a pending kernel buffer with Python.
API_FN resident_io(Operator *op, char action, unsigned char *data, unsigned size, unsigned ms) noexcept {
    return checked([&]() -> int {
        NSH_LOCAL_CHECK(op && data && size && size <= maxMessage && ms && ms <= 250000);
        if (op->connecting.valid()) {
            if (action == 'Q') {
                op->stopping.store(true);
                return 0;
            }
            NSH_LOCAL_CHECK(action == 'C');
            if (op->connecting.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                return 0;
            op->settle();
        }
        NSH_LOCAL_CHECK(!op->startupFailed);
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
#ifdef NANSHE_DEV_LOCAL_TEXT
        case 'A':
#endif
        case 'M':
        case 'N': {
            NSH_LOCAL_CHECK(!op->turn);
            NSH_LOCAL_CHECK((action == 'A') == op->attachments);
            NSH_LOCAL_CHECK(action == 'A' ? (size == 3 && std::equal(data, data + 3, "AP1")) :
                            action == 'N' || ((size == 2 || size == 3) && data[0] == 'N'));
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
        const bool interrupted = op->connecting.valid();
        op->stopping.store(true);
        try { op->settle(); } catch (...) { /* Require positive process retirement below. */ }
        if (op->startupFailed || interrupted) {
            // Wait for an observed exit rather than inferring success from a pipe close.
            op->child.disconnect();
            const auto process = op->child.process();
            NSH_LOCAL_CHECK(WaitForSingleObject(process, 12000) == WAIT_OBJECT_0);
            DWORD code = 0;
            NSH_LOCAL_CHECK(GetExitCodeProcess(process, &code) && code <= 255);
            op->child.retire(now() + 12000, code);
            return static_cast<int>(code);
        }
        op->child.disconnect();
        op->child.retire(now() + 12000);
        return 0;
    });
}
