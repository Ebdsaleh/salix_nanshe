#include "Reservations.h"
#include <array>
#include <future>
#include <iostream>
#include <thread>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif
using namespace interop;
// Preserve the exact failing predicate in developer and native CTest output.
#define CHECK_POOL(expr)                                                                                     \
    do {                                                                                                     \
        if (!(expr))                                                                                         \
            throw std::runtime_error("pool assertion: " #expr);                                              \
    } while (false)
int main() try {
    constexpr Id mb = Id{1} << 20;
    ModelPolicy p = options("granite", {"--pool-mib=192", "--pool-vram-mib=100", "--gpu-layers=2",
                                        "--lease-ms=10000", "--pool-wait-ms=1750"});
    auto roundtrip = options("granite", p.arguments(false));
    CHECK_POOL(roundtrip.poolMiB == 192 && roundtrip.poolVramMiB == 100 && roundtrip.leaseMs == 10000 &&
               roundtrip.poolWaitMs == 1750);
    for (const auto &bad : {"--pool-mib=0", "--pool-vram-mib=1", "--lease-ms=249", "--lease-ms=30001",
                            "--pool-mib=01", "--pool-wait-ms=0", "--pool-wait-ms=5001", "--pool-wait-ms=01"})
        CHECK_POOL(attempt([&] { options("granite", {bad}); }) != Start::Ready);
    CHECK_POOL(attempt([] { options("fixture", {"--pool-wait-ms=5"}); }) != Start::Ready);
    CHECK_POOL(attempt([] { options("granite", {"--pool-wait-ms=1", "--pool-wait-ms=1"}); }) != Start::Ready);
    CHECK_POOL(pciKey("0000:AF:1f.7") && pciKey("0000:AF:1f.7") == pciKey("00000000:af:1F.7"));
    for (const auto *bad : {"0000:01:20.0", "0000:01:00.8", "00:01:00.0", "0000-01:00.0", "0000:0g:01.0",
                            "CUDA:0", "", "0000:11:11.1extra"})
        CHECK_POOL(!pciKey(bad));
    CHECK_POOL(!pciKey(nullptr));
    HostUse u;
    u.host.ram_available = 1800 * mb;
    u.host.ram_total = 2048 * mb;
    u.rss = 10 * mb;
    Ledger l;
    l.cost = {mb, mb, 2048, 2};
    l.vramBefore = 2048 * mb;
    l.vramTotal = 4096 * mb;
    l.deviceEstimate = 66 * mb;
    // Real reservation path, injected PCI sample (no claim of CUDA execution).
    {
        auto policy = p;
        policy.poolMiB = 512;
        policy.poolVramMiB = 136;
        Ledger first, second;
        first.context = first.requested = 2048;
        first.cost = {mb, 4 * mb, 2048, 2};
        second = first;
        Reservation a, b;
        const auto probe = [&] { return DeviceSample{2048 * mb, 4096 * mb, pciKey("0000:01:00.0")}; };
        a.acquire(policy, Startup{UINT64_MAX, {}}, first, probe);
        b.acquire(policy, Startup{UINT64_MAX, {}}, second, probe);
        CHECK_POOL(first.context == 2048 && second.context == 1024 && second.reduced);
        CHECK_POOL(*first.deviceEstimate + *second.deviceEstimate == 136 * mb);
        CHECK_POOL(a.valid() && b.valid());
        a.retireForReceipt(42);
        CHECK_POOL(a.consumeReceipt(42) && !a.consumeReceipt(42));
        CHECK_POOL(!a.valid() && b.valid() && a.sample(policy, u, first) == Limit::Buffers);
        b.retireForReceipt(43);
        CHECK_POOL(!b.consumeReceipt(44) && !b.consumeReceipt(43));
        // Transient PCI pressure must be retried without sticking a reduced
        // plan or switching to another device while waiting.
        for (bool changed : {false, true}) {
            Ledger trial;
            trial.context = trial.requested = 2048;
            trial.cost = {mb, 4 * mb, 2048, 2};
            unsigned calls = 0;
            Reservation next;
            const auto outcome = attempt([&] {
                next.acquire(policy, Startup{UINT64_MAX, {}}, trial, [&] {
                    auto sample = probe();
                    if (!calls++)
                        sample.available = mb;
                    else if (changed)
                        sample.key = pciKey("0000:02:00.0");
                    return sample;
                });
            });
            CHECK_POOL(calls == 2 && trial.context == 2048);
            CHECK_POOL(changed ? outcome == Start::DeviceBudget && !next.valid()
                               : outcome == Start::Ready && next.valid());
        }
        auto impossible = policy;
        impossible.poolVramMiB = 65;
        Reservation no;
        const auto refused = attempt([&] {
            no.acquire(impossible, Startup{UINT64_MAX, {}}, first, []() -> DeviceSample {
                throw std::runtime_error("impossible demand reached device probe");
            });
        });
        CHECK_POOL(refused == Start::DeviceBudget && !no.valid());
        std::cout << "PASS PCI headroom 2048 -> 1024, impossible device demand skipped before queue" << std::endl;
    }
    auto snapshot = Reservation::snapshot();
    CHECK_POOL(snapshot.find("\"active\":0,") != std::string::npos);
    {
        Reservation a, b;
        CHECK_POOL(a.sample(p, u, l) == Limit::None && a.valid());
#ifndef _WIN32
        const auto pid = fork();
        CHECK_POOL(pid >= 0);
        if (!pid) {
            if (a.valid() || a.sample(p, u, l) != Limit::Buffers || a.consumeReceipt(7))
                _exit(1);
            a.withdraw(u, {});
            a.retire();
            _exit(0);
        }
        int status = 0;
        CHECK_POOL(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
        CHECK_POOL(a.valid());
#endif
        CHECK_POOL(b.sample(p, u, l) == Limit::Device && !b.valid());
        l.buffers.device = true;
        l.buffers.device_total = 101 * mb;
        l.buffers.free_vram = 1500 * mb;
        CHECK_POOL(a.sample(p, u, l) == Limit::Device && !a.valid());
    }
    CHECK_POOL(Reservation::snapshot() == snapshot);
    {
        auto gpuPolicy = p;
        gpuPolicy.poolMiB = 512;
        Reservation a, b, same, unknown;
        auto one = l;
        one.buffers = {};
        one.deviceKey = pciKey("0000:01:00.0");
        auto two = one;
        two.deviceKey = pciKey("0000:02:00.0");
        CHECK_POOL(a.sample(gpuPolicy, u, one) == Limit::None);
        CHECK_POOL(b.sample(gpuPolicy, u, two) == Limit::None);
        CHECK_POOL(same.sample(gpuPolicy, u, one) == Limit::Device);
        auto ambiguous = one;
        ambiguous.deviceKey = 0;
        CHECK_POOL(unknown.sample(gpuPolicy, u, ambiguous) == Limit::Device);
        CHECK_POOL(a.sample(gpuPolicy, u, two) == Limit::Device && !a.valid());
        CHECK_POOL(!same.valid() && b.valid());
        std::cout << "PASS distinct PCI budgets, same-device refusal, unknown sharing and device switch veto "
                     "(simulated)\n";
    }
    CHECK_POOL(Reservation::snapshot() == snapshot);
    {
        Reservation a, b;
        ModelPolicy cpu;
        cpu.poolMiB = 192;
        Ledger host;
        host.cost = l.cost;
        CHECK_POOL(a.sample(cpu, u, host) == Limit::None && b.sample(cpu, u, host) == Limit::None);
        u.rss = 127 * mb;
        CHECK_POOL(b.sample(cpu, u, host) == Limit::Buffers);
        // A rejected worker is still resident. The snapshot must charge
        // 66 + 127 MiB and exclude new grants until its handle closes.
        CHECK_POOL(Reservation::snapshot().find("\"ram_reserved_bytes\":" + std::to_string(193 * mb) + ",") !=
                   std::string::npos);
        CHECK_POOL(!b.valid() && b.sample(cpu, u, host) == Limit::Buffers);
        CHECK_POOL(a.sample(cpu, u, host) == Limit::Buffers);
    }
    CHECK_POOL(Reservation::snapshot() == snapshot);
    {
        ModelPolicy cpu;
        Ledger host;
        host.cost = l.cost;
        Reservation a, b;
        u.rss = 10 * mb;
        CHECK_POOL(a.sample(cpu, u, host) == Limit::None);
        CHECK_POOL(b.sample(cpu, u, host) == Limit::None);
        u.host.ram_available = 480 * mb;
        CHECK_POOL(a.sample(cpu, u, host) == Limit::Host);
    }
    CHECK_POOL(Reservation::snapshot() == snapshot);
    {
        ModelPolicy cpu;
        Ledger host;
        host.cost = l.cost;
        u.host.ram_available = 1800 * mb;
        u.rss = 10 * mb;
        std::array<std::unique_ptr<Reservation>, 16> holders;
        for (auto &holder : holders) {
            holder = std::make_unique<Reservation>();
            CHECK_POOL(holder->sample(cpu, u, host) == Limit::None);
        }
        Reservation overflow;
        CHECK_POOL(overflow.sample(cpu, u, host) == Limit::Buffers);
        u.rss = 104 * mb;
        CHECK_POOL(!holders[1]->consumeReceipt(1)); // no authority before retirement
        CHECK_POOL(holders[1]->sample(cpu, u, host) == Limit::Buffers);
        holders[0]->withdraw(u, {});
        CHECK_POOL(!holders[0]->valid() && holders[0]->sample(cpu, u, host) == Limit::Buffers);
        CHECK_POOL(Reservation::snapshot().find(
                       "\"ram_reserved_bytes\":" + std::to_string((15 * 66 + 104) * mb) + ",") !=
                   std::string::npos);
        // Distinct handles in this process also contend, including on Windows.
        auto waiting = std::async(std::launch::async, [&] {
            ModelPolicy policy;
            policy.poolWaitMs = 3000;
            Ledger trial;
            trial.cost = l.cost;
            Reservation queued;
            queued.acquire(policy, Startup{UINT64_MAX, {}}, trial, {});
            return queued.valid();
        });
        bool observed = false;
        for (int i = 0; i < 150 && !observed; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            observed = Reservation::contention().find("\"waiting\":1,") != std::string::npos;
        }
        holders[0].reset();
        CHECK_POOL(observed && waiting.get());
        CHECK_POOL(Reservation::contention().find("\"waiting\":0,") != std::string::npos);
        std::cout << "PASS slot saturation, withdrawn debt held to retirement and queued reacquisition\n";
    }
    CHECK_POOL(Reservation::snapshot() == snapshot);
    {
        // Cancelled startup cannot acquire a kernel slot or become a waiter,
        // even if the pool is otherwise empty.
        ModelPolicy waiting;
        waiting.poolMiB = 192;
        waiting.poolWaitMs = 5000;
        Ledger trial;
        trial.initial = 10 * mb;
        trial.context = 2048;
        trial.requested = 2048;
        trial.cost = l.cost;
        Reservation cancelled;
        const auto outcome = attempt([&] {
            cancelled.acquire(waiting, Startup{UINT64_MAX, [] { return true; }}, trial, {});
        });
        CHECK_POOL(outcome == Start::Cancelled && !cancelled.valid());
        CHECK_POOL(Reservation::snapshot() == snapshot);
        CHECK_POOL(Reservation::contention().find("\"waiting\":0,") != std::string::npos);
        std::cout << "PASS cancelled admission owns no lease or waiter" << std::endl;
    }
    std::cout << "PASS kernel-backed lease slots, policy roundtrip, synthetic RAM and device competition and "
                 "recovery\n";
    return 0;
} catch (const std::exception &error) {
    std::cerr << "packet_pool failed: " << error.what() << std::endl;
    return 1;
} catch (const StartupError &error) {
    std::cerr << "packet_pool startup: " << reason(error.code) << std::endl;
    return 1;
} catch (...) {
    std::cerr << "packet_pool unexpected failure" << std::endl;
    return 1;
}
