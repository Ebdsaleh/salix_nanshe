#include "Reservations.h"
#include <iostream>
using namespace interop;
int main() {
    constexpr Id mb = Id{1} << 20;
    ModelPolicy p =
        options("granite", {"--pool-mib=192", "--pool-vram-mib=100", "--gpu-layers=2", "--lease-ms=10000"});
    auto roundtrip = options("granite", p.arguments(false));
    require(roundtrip.poolMiB == 192 && roundtrip.poolVramMiB == 100 && roundtrip.leaseMs == 10000);
    for (const auto &bad :
         {"--pool-mib=0", "--pool-vram-mib=1", "--lease-ms=249", "--lease-ms=30001", "--pool-mib=01"})
        require(attempt([&] { options("granite", {bad}); }) != Start::Ready);
    HostUse u;
    u.host.ram_available = 1800 * mb;
    u.host.ram_total = 2048 * mb;
    u.rss = 10 * mb;
    Ledger l;
    l.cost = {mb, mb, 2048, 2};
    l.vramBefore = 2048 * mb;
    l.vramTotal = 4096 * mb;
    l.deviceEstimate = 66 * mb;
    auto snapshot = Reservation::snapshot();
    require(snapshot.find("\"active\":0,") != std::string::npos);
    {
        Reservation a, b;
        require(a.sample(p, u, l) == Limit::None && a.valid());
        require(b.sample(p, u, l) == Limit::Device && !b.valid());
        l.buffers.device = true;
        l.buffers.device_total = 101 * mb;
        l.buffers.free_vram = 1500 * mb;
        require(a.sample(p, u, l) == Limit::Device && !a.valid());
    }
    require(Reservation::snapshot() == snapshot);
    {
        Reservation a, b;
        ModelPolicy cpu;
        cpu.poolMiB = 192;
        Ledger host;
        host.cost = l.cost;
        require(a.sample(cpu, u, host) == Limit::None && b.sample(cpu, u, host) == Limit::None);
        u.rss = 127 * mb;
        require(b.sample(cpu, u, host) == Limit::Buffers);
        u.rss = 10 * mb;
        u.host.ram_available = 480 * mb;
        require(a.sample(cpu, u, host) == Limit::Host);
    }
    require(Reservation::snapshot() == snapshot);
    std::cout << "PASS kernel-backed lease slots, policy roundtrip, synthetic RAM and device competition and "
                 "recovery\n";
}
